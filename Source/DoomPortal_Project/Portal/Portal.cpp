#include "Portal.h"

#include "DoomPortal_Project.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/OverlapResult.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "SceneView.h"
#include "UnrealClient.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "PBDRigidsSolver.h"
#include "Physics/Experimental/PhysScene_Chaos.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/PhysicsConstraintComponent.h"
#include "PhysicsProxy/SingleParticlePhysicsProxy.h"
#include "Chaos/ContactModification.h"
#include "Chaos/ParticleHandle.h"
#include "Chaos/SimCallbackInput.h"
#include "Chaos/SimCallbackObject.h"
#include "UObject/ConstructorHelpers.h"

namespace PortalParams
{
	static const FName Texture(TEXT("PortalTexture"));
	static const FName Color(TEXT("PortalColor"));
	static const FName Active(TEXT("Active"));
}

namespace
{
	/** Half-depth of the trigger in front of and behind the surface. */
	constexpr float TriggerHalfDepth = 60.f;
	/** Shrinks the trigger sideways so a capsule brushing the frame doesn't start ignoring the wall. */
	constexpr float TriggerSideInset = 25.f;
}

/** Game thread -> physics thread data for one portal, written every frame that physics travellers are entering it. */
struct FPortalContactInput : public Chaos::FSimCallbackInput
{
	TArray<const IPhysicsProxyBase*, TInlineAllocator<4>> SurfaceProxies;
	TArray<const IPhysicsProxyBase*, TInlineAllocator<4>> TravellerProxies;
	TArray<const IPhysicsProxyBase*, TInlineAllocator<4>> FrameProxies;
	FTransform PortalTransform;
	/** Half extents of the passable rectangle (opening plus tolerance) on the portal's Y and Z axes. */
	FVector2D HalfSize = FVector2D::ZeroVector;

	void Reset()
	{
		SurfaceProxies.Reset();
		TravellerProxies.Reset();
		FrameProxies.Reset();
	}
};

/**
 * Disables contacts between a portal's travellers and the surfaces behind it, but only where the contact lies inside
 * the opening, so an item falls into the hole yet still bumps into the wall around it. Inside the wall, the portal's
 * frame boxes take the wall's place around the hole; they only touch the travellers.
 * Proxies are only compared, never dereferenced, so a stale pointer from the game thread is harmless.
 */
class FPortalContactModifier : public Chaos::TSimCallbackObject<FPortalContactInput, Chaos::FSimCallbackNoOutput, Chaos::ESimCallbackOptions::ContactModification>
{
public:
	virtual FName GetFNameForStatId() const override
	{
		static const FLazyName StatName(TEXT("PortalContactModifier"));
		return StatName;
	}

	virtual void OnContactModification_Internal(Chaos::FCollisionContactModifier& Modifier) override
	{
		const FPortalContactInput* Input = GetConsumerInput_Internal();
		if (!Input || Input->TravellerProxies.IsEmpty() || Input->SurfaceProxies.IsEmpty())
		{
			return;
		}

		for (Chaos::FContactPairModifier& Pair : Modifier)
		{
			const Chaos::TVec2<Chaos::FGeometryParticleHandle*> Particles = Pair.GetParticlePair();
			const IPhysicsProxyBase* Proxy0 = Particles[0] ? Particles[0]->PhysicsProxy() : nullptr;
			const IPhysicsProxyBase* Proxy1 = Particles[1] ? Particles[1]->PhysicsProxy() : nullptr;

			// The frame is only there for what is passing through; anything else (an object in the room behind a thin
			// wall, a traveller of a neighbouring portal) goes straight through it.
			const bool bFrame0 = Input->FrameProxies.Contains(Proxy0);
			if (bFrame0 || Input->FrameProxies.Contains(Proxy1))
			{
				if (!Input->TravellerProxies.Contains(bFrame0 ? Proxy1 : Proxy0))
				{
					Pair.Disable();
				}
				continue;
			}

			const bool bTravellerAgainstSurface =
				(Input->TravellerProxies.Contains(Proxy0) && Input->SurfaceProxies.Contains(Proxy1)) ||
				(Input->TravellerProxies.Contains(Proxy1) && Input->SurfaceProxies.Contains(Proxy0));
			if (!bTravellerAgainstSurface)
			{
				continue;
			}

			for (int32 Index = 0; Index < Pair.GetNumContacts(); ++Index)
			{
				const FVector Local = Input->PortalTransform.InverseTransformPositionNoScale(FVector(Pair.GetWorldContactLocation(Index)));
				if (FMath::Abs(Local.Y) <= Input->HalfSize.X && FMath::Abs(Local.Z) <= Input->HalfSize.Y)
				{
					Pair.SetContactPointDisabled(Index);
				}
			}
		}
	}
};

namespace
{
	const IPhysicsProxyBase* GetBodyProxy(const UPrimitiveComponent* Component)
	{
		const FBodyInstance* Body = Component ? Component->GetBodyInstance() : nullptr;
		return Body ? Body->GetPhysicsActor() : nullptr;
	}
}

APortal::APortal()
{
	PrimaryActorTick.bCanEverTick = true;
	// Cameras are updated between TG_PostPhysics and TG_PostUpdateWork, so here the camera is current for this frame.
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;

	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
	RootComponent = SceneRoot;

	PortalSurface = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("PortalSurface"));
	PortalSurface->SetupAttachment(SceneRoot);
	// The engine plane faces +Z; pitch -90 turns it to face the actor's +X.
	PortalSurface->SetRelativeRotation(FRotator(-90.f, 0.f, 0.f));
	PortalSurface->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	PortalSurface->SetCastShadow(false);
	PortalSurface->SetGenerateOverlapEvents(false);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> PlaneMesh(TEXT("/Engine/BasicShapes/Plane.Plane"));
	if (PlaneMesh.Succeeded())
	{
		PortalSurface->SetStaticMesh(PlaneMesh.Object);
	}

	TravelTrigger = CreateDefaultSubobject<UBoxComponent>(TEXT("TravelTrigger"));
	TravelTrigger->SetupAttachment(SceneRoot);
	// Only a shape: travellers are found by querying it every frame (see UpdateTravellers), not by overlap events.
	TravelTrigger->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	TravelTrigger->SetGenerateOverlapEvents(false);

	PortalCapture = CreateDefaultSubobject<USceneCaptureComponent2D>(TEXT("PortalCapture"));
	PortalCapture->SetupAttachment(SceneRoot);
	PortalCapture->bCaptureEveryFrame = false;
	PortalCapture->bCaptureOnMovement = false;
	PortalCapture->bAlwaysPersistRenderingState = true;
	PortalCapture->bEnableClipPlane = true;
	PortalCapture->CaptureSource = ESceneCaptureSource::SCS_SceneColorHDR;
	PortalCapture->ShowFlags.SetMotionBlur(false);

	UpdateSurfaceSize();
}

void APortal::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);

	UpdateSurfaceSize();
	if (PortalMaterial)
	{
		PortalSurface->SetMaterial(0, PortalMaterial);
	}
}

void APortal::BeginPlay()
{
	Super::BeginPlay();

	if (PortalMaterial)
	{
		SurfaceMID = UMaterialInstanceDynamic::Create(PortalMaterial, this);
		PortalSurface->SetMaterial(0, SurfaceMID);
	}
	SetPortalColor(PortalColor);

	FindSurfacesBehind();
	CreateFrame();
	RegisterContactModifier();

	// Re-link so a pair set up in the level is reciprocal even if only one side was filled in.
	LinkTo(LinkedPortal);
}

void APortal::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	for (const FTraveller& Traveller : Travellers)
	{
		SetSurfaceCollisionIgnored(Traveller.Actor.Get(), false);
	}
	Travellers.Reset();
	DestroyClones();
	UnregisterContactModifier();

	if (LinkedPortal && LinkedPortal->LinkedPortal == this)
	{
		LinkedPortal->LinkedPortal = nullptr;
		LinkedPortal->UpdateLinkState();
	}

	Super::EndPlay(EndPlayReason);
}

void APortal::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!LinkedPortal)
	{
		return;
	}

	UpdateTravellers();
	CheckTravellers();
	UpdateClones();
	PushContactModifierInput();
	UpdateCapture();
}

void APortal::LinkTo(APortal* Other)
{
	if (Other == this)
	{
		Other = nullptr;
	}

	APortal* OldLinked = LinkedPortal;
	if (OldLinked && OldLinked != Other && OldLinked->LinkedPortal == this)
	{
		OldLinked->LinkedPortal = nullptr;
		OldLinked->UpdateLinkState();
	}

	LinkedPortal = Other;

	if (Other)
	{
		APortal* OtherOld = Other->LinkedPortal;
		if (OtherOld && OtherOld != this && OtherOld->LinkedPortal == Other)
		{
			OtherOld->LinkedPortal = nullptr;
			OtherOld->UpdateLinkState();
		}
		Other->LinkedPortal = this;
		Other->UpdateLinkState();
	}

	UpdateLinkState();
}

void APortal::UpdateLinkState()
{
	const bool bLinked = LinkedPortal != nullptr;

	if (SurfaceMID)
	{
		SurfaceMID->SetScalarParameterValue(PortalParams::Active, bLinked ? 1.f : 0.f);
	}

	// Clones sit at the linked portal, so they are stale once the link changes; UpdateClones makes new ones.
	DestroyClones();

	PortalCapture->bCaptureEveryFrame = bLinked;
	PortalCapture->ClearHiddenComponents();
	if (bLinked)
	{
		// The far portal's own surface sits exactly on the clip plane; hide it so it can't block the view.
		PortalCapture->HideComponent(LinkedPortal->PortalSurface);
	}
}

void APortal::MovePortal(const FTransform& NewTransform)
{
	// Release whoever is inside before the trigger moves away from them.
	for (const FTraveller& Traveller : Travellers)
	{
		SetSurfaceCollisionIgnored(Traveller.Actor.Get(), false);
	}
	Travellers.Reset();
	SurfaceComponents.Reset();

	SetActorTransform(FTransform(NewTransform.GetRotation(), NewTransform.GetLocation()), false, nullptr, ETeleportType::TeleportPhysics);
	FindSurfacesBehind();

	// Overlaps that began during the move were tracked before the new surfaces were known.
	for (const FTraveller& Traveller : Travellers)
	{
		SetSurfaceCollisionIgnored(Traveller.Actor.Get(), true);
	}
	PushContactModifierInput();
}

void APortal::SetPortalColor(FLinearColor NewColor)
{
	PortalColor = NewColor;
	if (SurfaceMID)
	{
		SurfaceMID->SetVectorParameterValue(PortalParams::Color, PortalColor);
	}
}

FTransform APortal::ConvertTransformToLinked(const FTransform& WorldTransform) const
{
	if (!LinkedPortal)
	{
		return WorldTransform;
	}

	// Into this portal's space, turn around (in the front -> out the front), then out of the linked portal's space.
	static const FTransform TurnAround(FRotator(0.f, 180.f, 0.f));
	const FTransform Relative = WorldTransform.GetRelativeTransform(GetActorTransform());
	return Relative * TurnAround * LinkedPortal->GetActorTransform();
}

FVector APortal::ConvertDirectionToLinked(const FVector& WorldDirection) const
{
	if (!LinkedPortal)
	{
		return WorldDirection;
	}

	const FVector Local = GetActorTransform().InverseTransformVectorNoScale(WorldDirection);
	return LinkedPortal->GetActorTransform().TransformVectorNoScale(FVector(-Local.X, -Local.Y, Local.Z));
}

FRotator APortal::ConvertRotationToLinked(const FRotator& WorldRotation) const
{
	if (!LinkedPortal)
	{
		return WorldRotation;
	}

	static const FQuat TurnAround(FVector::UpVector, UE_PI);
	const FQuat Local = GetActorQuat().Inverse() * WorldRotation.Quaternion();
	return (LinkedPortal->GetActorQuat() * TurnAround * Local).Rotator();
}

void APortal::UpdateSurfaceSize()
{
	// After the -90 pitch the plane's local X is vertical and local Y is horizontal; the mesh is 100x100.
	PortalSurface->SetRelativeScale3D(FVector(PortalSize.Y / 100.f, PortalSize.X / 100.f, 1.f));
	TravelTrigger->SetBoxExtent(FVector(
		TriggerHalfDepth,
		FMath::Max(PortalSize.X * 0.5f - TriggerSideInset, 10.f),
		FMath::Max(PortalSize.Y * 0.5f, 10.f)));
	UpdateFrameSize();
}

void APortal::CreateFrame()
{
	if (!FrameBoxes.IsEmpty())
	{
		return;
	}
	for (int32 Index = 0; Index < 4; ++Index)
	{
		UBoxComponent* Box = NewObject<UBoxComponent>(this, NAME_None, RF_Transient);
		Box->SetupAttachment(SceneRoot);
		Box->SetMobility(EComponentMobility::Movable);
		Box->SetHiddenInGame(true);
		Box->SetCanEverAffectNavigation(false);
		Box->SetGenerateOverlapEvents(false);
		// Keep the physics body for the whole game so turning collision on and off only changes its filter.
		Box->bAlwaysCreatePhysicsState = true;
		// WorldStatic like the wall it stands in for, so portal clones (which ignore level geometry) pass through it.
		// Blocks pawns too: a character crossing ignores the wall, so the frame is what keeps its capsule in the opening.
		Box->SetCollisionObjectType(ECC_WorldStatic);
		Box->SetCollisionResponseToAllChannels(ECR_Block);
		Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
		Box->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
		Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Box->RegisterComponent();
		FrameBoxes.Add(Box);
	}
	bFrameActive = false;
	UpdateFrameSize();
}

void APortal::UpdateFrameSize()
{
	if (FrameBoxes.Num() != 4)
	{
		return;
	}
	// Thick enough to cover the strip PhysicsEdgeTolerance opens in the wall beside the opening, and to stop a fast object.
	const float Thickness = FMath::Max(PhysicsEdgeTolerance + 10.f, 40.f);
	const float HalfDepth = FrameDepth * 0.5f;
	// The inner faces sit a hair outside the surface's edges. Exactly on them, the bottom frame's front edge would be level
	// with a floor running up to a floor-level portal and trip objects sliding in.
	constexpr float EdgeClearance = 3.f;
	const float HalfWidth = PortalSize.X * 0.5f + EdgeClearance;
	const float HalfHeight = PortalSize.Y * 0.5f + EdgeClearance;

	// Behind the plane (actor -X), inner faces on the edges of the portal surface, front faces flush with the wall.
	const FVector Locations[4] = {
		FVector(-HalfDepth, 0.f, HalfHeight + Thickness * 0.5f),
		FVector(-HalfDepth, 0.f, -HalfHeight - Thickness * 0.5f),
		FVector(-HalfDepth, -HalfWidth - Thickness * 0.5f, 0.f),
		FVector(-HalfDepth, HalfWidth + Thickness * 0.5f, 0.f)};
	const FVector Extents[4] = {
		FVector(HalfDepth, HalfWidth + Thickness, Thickness * 0.5f),
		FVector(HalfDepth, HalfWidth + Thickness, Thickness * 0.5f),
		FVector(HalfDepth, Thickness * 0.5f, HalfHeight),
		FVector(HalfDepth, Thickness * 0.5f, HalfHeight)};
	for (int32 Index = 0; Index < 4; ++Index)
	{
		FrameBoxes[Index]->SetRelativeLocation(Locations[Index]);
		FrameBoxes[Index]->SetBoxExtent(Extents[Index]);
	}
}

void APortal::SetFrameActive(bool bActive)
{
	if (bFrameActive == bActive)
	{
		return;
	}
	bFrameActive = bActive;
	for (UBoxComponent* Box : FrameBoxes)
	{
		if (Box)
		{
			// Characters move by sweeping, so the frame needs query collision as well as physics.
			Box->SetCollisionEnabled(bActive ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::NoCollision);
		}
	}
}

void APortal::FindSurfacesBehind()
{
	SurfaceComponents.Reset();

	const UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	// A slab just behind the opening, starting slightly in front so a surface flush with the plane is included.
	constexpr float FrontMargin = 5.f;
	const float Depth = SurfaceSearchDepth + FrontMargin;
	const FVector Center = GetActorLocation() + GetActorForwardVector() * (FrontMargin - Depth * 0.5f);
	const FCollisionShape Slab = FCollisionShape::MakeBox(FVector(Depth * 0.5f, PortalSize.X * 0.5f, PortalSize.Y * 0.5f));

	FCollisionQueryParams Params(SCENE_QUERY_STAT(PortalSurface), /*bTraceComplex*/ false, this);
	FCollisionObjectQueryParams ObjectTypes;
	ObjectTypes.AddObjectTypesToQuery(ECC_WorldStatic);
	ObjectTypes.AddObjectTypesToQuery(ECC_WorldDynamic);

	TArray<FOverlapResult> Overlaps;
	World->OverlapMultiByObjectType(Overlaps, Center, GetActorQuat(), ObjectTypes, Slab, Params);

	// Geometry that also reaches in front of the portal (the floor under a wall portal, a side wall) is what travellers
	// stand on or walk beside, not what they pass into. Ignoring it would drop them through the floor.
	constexpr float FrontSlabDepth = 40.f;
	const FVector FrontCenter = GetActorLocation() + GetActorForwardVector() * (FrontMargin + FrontSlabDepth * 0.5f);
	const FCollisionShape FrontSlab = FCollisionShape::MakeBox(FVector(FrontSlabDepth * 0.5f, PortalSize.X * 0.5f, PortalSize.Y * 0.5f));
	TArray<FOverlapResult> FrontOverlaps;
	World->OverlapMultiByObjectType(FrontOverlaps, FrontCenter, GetActorQuat(), ObjectTypes, FrontSlab, Params);
	TSet<const UPrimitiveComponent*> InFront;
	for (const FOverlapResult& Overlap : FrontOverlaps)
	{
		InFront.Add(Overlap.GetComponent());
	}

	for (const FOverlapResult& Overlap : Overlaps)
	{
		UPrimitiveComponent* Component = Overlap.GetComponent();
		// Only geometry that would actually stop a pawn; skip triggers, pawns and things that move on their own.
		if (Component
			&& !InFront.Contains(Component)
			&& !Cast<APortal>(Component->GetOwner())
			&& Component->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Block
			&& !Cast<APawn>(Component->GetOwner())
			&& !Component->IsSimulatingPhysics())
		{
			SurfaceComponents.AddUnique(Component);
		}
	}

	if (SurfaceComponents.IsEmpty())
	{
		UE_LOG(LogDoomPortal, Warning, TEXT("%s: no surface found behind the portal; it is free-standing."), *GetName());
	}
}

void APortal::UpdateRenderTarget(const FIntPoint& Size)
{
	if (!RenderTarget)
	{
		RenderTarget = NewObject<UTextureRenderTarget2D>(this, TEXT("PortalRenderTarget"));
		// Linear HDR scene colour (before exposure/tonemapping): the main view exposes and tonemaps it once, like the rest of the frame.
		RenderTarget->RenderTargetFormat = RTF_RGBA16f;
		RenderTarget->ClearColor = FLinearColor::Black;
		RenderTarget->InitAutoFormat(Size.X, Size.Y);
		RenderTarget->UpdateResourceImmediate(true);

		PortalCapture->TextureTarget = RenderTarget;
		if (SurfaceMID)
		{
			SurfaceMID->SetTextureParameterValue(PortalParams::Texture, RenderTarget);
		}
	}
	else if (RenderTarget->SizeX != Size.X || RenderTarget->SizeY != Size.Y)
	{
		RenderTarget->ResizeTarget(Size.X, Size.Y);
	}
}

void APortal::UpdateCapture()
{
	const APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	const APlayerCameraManager* CameraManager = PC ? PC->PlayerCameraManager.Get() : nullptr;
	const ULocalPlayer* LocalPlayer = PC ? PC->GetLocalPlayer() : nullptr;
	FViewport* Viewport = LocalPlayer && LocalPlayer->ViewportClient ? LocalPlayer->ViewportClient->Viewport : nullptr;
	if (!CameraManager || !Viewport || !LinkedPortal)
	{
		return;
	}

	// Copy the main view's projection rather than rebuilding it from the FOV angle. How the FOV maps onto the screen
	// depends on the viewport's aspect ratio and the aspect-ratio axis constraint (by default the vertical FOV is kept),
	// so a capture built from FOVAngle alone is zoomed relative to the screen whenever the viewport isn't 16:9, and the
	// portal then shows what lies outside the linked portal's opening.
	FSceneViewProjectionData ProjectionData;
	if (!LocalPlayer->GetProjectionData(Viewport, ProjectionData))
	{
		return;
	}
	const FIntPoint ViewSize = ProjectionData.GetConstrainedViewRect().Size();
	if (ViewSize.X < 1 || ViewSize.Y < 1)
	{
		return;
	}
	// The surface material samples the texture by viewport UV, so it must have the view's aspect ratio.
	UpdateRenderTarget(FIntPoint(
		FMath::Max(1, FMath::RoundToInt(ViewSize.X * RenderScale)),
		FMath::Max(1, FMath::RoundToInt(ViewSize.Y * RenderScale))));

	// Place the capture where the player's camera would be if it stood behind the linked portal.
	const FTransform CameraTransform(CameraManager->GetCameraRotation(), ProjectionData.ViewOrigin);
	const FTransform CaptureTransform = ConvertTransformToLinked(CameraTransform);
	PortalCapture->SetWorldLocationAndRotation(CaptureTransform.GetLocation(), CaptureTransform.GetRotation());
	PortalCapture->bUseCustomProjectionMatrix = true;
	PortalCapture->CustomProjectionMatrix = ProjectionData.ProjectionMatrix;
	PortalCapture->FOVAngle = CameraManager->GetFOVAngle();

	// Only render what is in front of the linked portal, not the wall it sits in.
	PortalCapture->ClipPlaneBase = LinkedPortal->GetActorLocation();
	PortalCapture->ClipPlaneNormal = LinkedPortal->GetActorForwardVector();
}

void APortal::CheckTravellers()
{
	TArray<AActor*, TInlineAllocator<4>> ToTeleport;

	for (int32 Index = Travellers.Num() - 1; Index >= 0; --Index)
	{
		FTraveller& Traveller = Travellers[Index];
		AActor* Actor = Traveller.Actor.Get();
		if (!Actor)
		{
			Travellers.RemoveAtSwap(Index);
			continue;
		}

		const float Side = GetSide(GetTravelPoint(Actor));
		if (Side > 0.f)
		{
			Traveller.bEnteredFromFront = true;
		}
		if (Traveller.LastSide > 0.f && Side <= 0.f)
		{
			ToTeleport.Add(Actor);
		}
		Traveller.LastSide = Side;
	}

	// Teleporting fires overlap events that edit Travellers on both portals, so do it outside the loop.
	for (AActor* Actor : ToTeleport)
	{
		TeleportActor(Actor);
	}
}

void APortal::TeleportActor(AActor* Actor)
{
	if (!LinkedPortal || !Actor)
	{
		return;
	}

	const FTransform NewTransform = ConvertTransformToLinked(Actor->GetActorTransform());
	UE_LOG(LogDoomPortal, Log, TEXT("%s: teleporting %s to %s"), *GetName(), *Actor->GetName(), *LinkedPortal->GetName());

	if (ACharacter* Character = Cast<ACharacter>(Actor))
	{
		// Keep the capsule upright; the view direction is carried by the control rotation below.
		FRotator NewActorRotation = NewTransform.Rotator();
		NewActorRotation.Pitch = 0.f;
		NewActorRotation.Roll = 0.f;

		UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
		const FVector NewVelocity = Movement ? ConvertDirectionToLinked(Movement->Velocity) : FVector::ZeroVector;

		Character->SetActorLocationAndRotation(NewTransform.GetLocation(), NewActorRotation, false, nullptr, ETeleportType::TeleportPhysics);
		if (Movement)
		{
			Movement->Velocity = NewVelocity;
		}

		if (AController* Controller = Character->GetController())
		{
			FRotator NewControlRotation = ConvertRotationToLinked(Controller->GetControlRotation());
			NewControlRotation.Roll = 0.f;
			Controller->SetControlRotation(NewControlRotation);

			// The camera was already updated this frame; refresh it so the frame isn't rendered from the old side.
			if (APlayerController* PC = Cast<APlayerController>(Controller))
			{
				if (PC->PlayerCameraManager)
				{
					PC->PlayerCameraManager->UpdateCamera(0.f);
				}
			}
		}
	}
	else
	{
		UPrimitiveComponent* RootPrimitive = Cast<UPrimitiveComponent>(Actor->GetRootComponent());
		const bool bSimulating = RootPrimitive && RootPrimitive->IsSimulatingPhysics();
		const FVector NewLinearVelocity = bSimulating ? ConvertDirectionToLinked(RootPrimitive->GetPhysicsLinearVelocity()) : FVector::ZeroVector;
		const FVector NewAngularVelocity = bSimulating ? ConvertDirectionToLinked(RootPrimitive->GetPhysicsAngularVelocityInDegrees()) : FVector::ZeroVector;

		Actor->SetActorTransform(NewTransform, false, nullptr, ETeleportType::TeleportPhysics);

		if (bSimulating)
		{
			RootPrimitive->SetPhysicsLinearVelocity(NewLinearVelocity);
			RootPrimitive->SetPhysicsAngularVelocityInDegrees(NewAngularVelocity);
		}
	}

	// Hand it over now: it comes out partly inside the linked portal's wall, and that portal may already have ticked this frame.
	const int32 Removed = Travellers.RemoveAllSwap([Actor](const FTraveller& T) { return T.Actor.Get() == Actor; });
	if (Removed > 0)
	{
		SetSurfaceCollisionIgnored(Actor, false);
	}
	PushContactModifierInput();
	LinkedPortal->AddArrivingTraveller(Actor);
	// The linked portal may already have ticked this frame; show the part still behind it right away.
	LinkedPortal->UpdateClones();
}

void APortal::UpdateClones()
{
	TArray<AActor*, TInlineAllocator<4>> Crossing;
	if (LinkedPortal)
	{
		for (const FTraveller& Traveller : Travellers)
		{
			AActor* Actor = Traveller.Actor.Get();
			if (Actor && Traveller.bPhysics && Traveller.bEnteredFromFront && IsCrossingPlane(Actor))
			{
				Crossing.AddUnique(Actor);
			}
		}
	}

	for (int32 Index = Clones.Num() - 1; Index >= 0; --Index)
	{
		const FPortalClone& Clone = Clones[Index];
		if (!Clone.Mesh || !Clone.Source.IsValid() || !Crossing.Contains(Clone.Actor.Get()))
		{
			DestroyClone(Clone);
			Clones.RemoveAtSwap(Index);
		}
	}

	for (AActor* Actor : Crossing)
	{
		TInlineComponentArray<UStaticMeshComponent*> Sources(Actor);
		for (UStaticMeshComponent* Source : Sources)
		{
			if (!Source->GetStaticMesh())
			{
				continue;
			}

			const FTransform CloneTransform = ConvertTransformToLinked(Source->GetComponentTransform());
			FPortalClone* Clone = Clones.FindByPredicate([Source](const FPortalClone& C) { return C.Source.Get() == Source; });
			if (!Clone)
			{
				Clone = &Clones.AddDefaulted_GetRef();
				Clone->Actor = Actor;
				Clone->Source = Source;
				Clone->bPhysics = Source == Actor->GetRootComponent() && Source->IsSimulatingPhysics();
				Clone->Mesh = CreateCloneMesh(Source, CloneTransform, Clone->bPhysics);
				if (Clone->bPhysics)
				{
					// The original and its clone share one pose through the portals; they must never collide with each
					// other, or with portals close together they shove each other apart and the shove is fed back into
					// the original every frame. A joint with every axis free is the engine's way of disabling collision
					// between two bodies on every physics step (contact modification only covers steps it has input for).
					UPhysicsConstraintComponent* Link = NewObject<UPhysicsConstraintComponent>(this, NAME_None, RF_Transient);
					FConstraintInstance& Constraint = Link->ConstraintInstance;
					Constraint.SetLinearXLimit(LCM_Free, 0.f);
					Constraint.SetLinearYLimit(LCM_Free, 0.f);
					Constraint.SetLinearZLimit(LCM_Free, 0.f);
					Constraint.SetAngularSwing1Limit(ACM_Free, 0.f);
					Constraint.SetAngularSwing2Limit(ACM_Free, 0.f);
					Constraint.SetAngularTwistLimit(ACM_Free, 0.f);
					Constraint.ProfileInstance.bDisableCollision = true;
					Constraint.ProfileInstance.bEnableProjection = false;
					Link->SetUsingAbsoluteLocation(true);
					Link->SetUsingAbsoluteRotation(true);
					Link->SetWorldLocation(Source->GetComponentLocation());
					Link->RegisterComponent();
					Link->SetConstrainedComponents(Source, NAME_None, Clone->Mesh, NAME_None);
					Clone->NoCollisionLink = Link;
				}
			}
			UStaticMeshComponent* Mesh = Clone->Mesh;

			if (Clone->bPhysics)
			{
				// Hand what happened to the clone on the far side back to the original, as if both were one body.
				// Only the push, not the spin: the clone touches no floor, so a shove near its top would turn into a
				// rotation that nothing on its side resists, and the original would be tipped over a frame later.
				if (Clone->bHasBaseline && Mesh->IsSimulatingPhysics() && Mesh->RigidBodyIsAwake())
				{
					const FVector LinearChange = Mesh->GetPhysicsLinearVelocity() - Clone->LastLinearVelocity;
					if (!LinearChange.IsNearlyZero(0.5f))
					{
						Source->SetPhysicsLinearVelocity(LinkedPortal->ConvertDirectionToLinked(LinearChange), /*bAddToCurrent*/ true);
					}
				}

				// Keep both halves awake while the object is partway through. Waking lags the game thread by a physics
				// step, so a clone allowed to sleep would report zero velocity just after a push and cancel it.
				Source->WakeRigidBody();
				Mesh->SetWorldTransform(CloneTransform, false, nullptr, ETeleportType::TeleportPhysics);
				Clone->LastLinearVelocity = ConvertDirectionToLinked(Source->GetPhysicsLinearVelocity());
				Clone->LastAngularVelocity = ConvertDirectionToLinked(Source->GetPhysicsAngularVelocityInDegrees());
				Mesh->SetPhysicsLinearVelocity(Clone->LastLinearVelocity);
				Mesh->SetPhysicsAngularVelocityInDegrees(Clone->LastAngularVelocity);
				Mesh->WakeRigidBody();
				Clone->bHasBaseline = true;
			}
			else
			{
				Mesh->SetWorldTransform(CloneTransform);
				// A visual clone simply follows: its mesh may be swapped at runtime.
				if (Mesh->GetStaticMesh() != Source->GetStaticMesh())
				{
					Mesh->SetStaticMesh(Source->GetStaticMesh());
				}
			}

			for (int32 Slot = 0; Slot < Source->GetNumMaterials(); ++Slot)
			{
				UMaterialInterface* Material = Source->GetMaterial(Slot);
				if (Mesh->GetMaterial(Slot) != Material)
				{
					Mesh->SetMaterial(Slot, Material);
				}
			}
			Mesh->SetCastShadow(Source->CastShadow);
			Mesh->SetVisibility(Source->IsVisible() && !Source->bHiddenInGame && !Actor->IsHidden());
		}
	}

	UpdatePawnProxies();
}

UStaticMeshComponent* APortal::CreateCloneMesh(UStaticMeshComponent* Source, const FTransform& WorldTransform, bool bPhysics)
{
	UStaticMeshComponent* Mesh = NewObject<UStaticMeshComponent>(this, NAME_None, RF_Transient);
	Mesh->SetMobility(EComponentMobility::Movable);
	Mesh->SetUsingAbsoluteLocation(true);
	Mesh->SetUsingAbsoluteRotation(true);
	Mesh->SetUsingAbsoluteScale(true);
	Mesh->SetWorldTransform(WorldTransform);
	Mesh->SetStaticMesh(Source->GetStaticMesh());
	Mesh->SetGenerateOverlapEvents(false);
	Mesh->SetCanEverAffectNavigation(false);

	if (bPhysics)
	{
		// Collide like the original, but leave gravity and damping to it: the clone only adds what contacts do to it.
		Mesh->SetCollisionProfileName(Source->GetCollisionProfileName());
		Mesh->SetCollisionObjectType(Source->GetCollisionObjectType());
		Mesh->SetCollisionResponseToChannels(Source->GetCollisionResponseToChannels());
		// Only things that can push (players, other props) touch the clone. Level geometry is left to the original:
		// a clone resting on the floor would hold the object up a second time and make it bounce, and the clone starts
		// inside the wall behind the linked portal anyway.
		Mesh->SetCollisionResponseToChannel(ECC_WorldStatic, ECR_Ignore);
		Mesh->SetCollisionResponseToChannel(ECC_WorldDynamic, ECR_Ignore);
		Mesh->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		Mesh->BodyInstance.bSimulatePhysics = true;
		Mesh->BodyInstance.SetEnableGravity(false);
		Mesh->BodyInstance.LinearDamping = 0.f;
		Mesh->BodyInstance.AngularDamping = 0.f;
	}
	else
	{
		Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}

	Mesh->RegisterComponent();
	if (bPhysics)
	{
		// Same response to a push as the original.
		Mesh->SetMassOverrideInKg(NAME_None, Source->GetMass(), true);
		if (UPhysicalMaterial* PhysMaterial = Source->BodyInstance.GetPhysMaterialOverride())
		{
			Mesh->SetPhysMaterialOverride(PhysMaterial);
		}
	}
	return Mesh;
}

void APortal::DestroyClones()
{
	for (const FPortalClone& Clone : Clones)
	{
		DestroyClone(Clone);
	}
	Clones.Reset();

	for (const FPortalPawnProxy& Proxy : PawnProxies)
	{
		if (Proxy.Capsule)
		{
			Proxy.Capsule->DestroyComponent();
		}
	}
	PawnProxies.Reset();
}

void APortal::UpdatePawnProxies()
{
	TArray<ACharacter*, TInlineAllocator<2>> Crossing;
	if (LinkedPortal)
	{
		for (const FTraveller& Traveller : Travellers)
		{
			ACharacter* Character = Cast<ACharacter>(Traveller.Actor.Get());
			if (Character && !Traveller.bPhysics && Traveller.bEnteredFromFront && IsCrossingPlane(Character))
			{
				Crossing.AddUnique(Character);
			}
		}
	}

	for (int32 Index = PawnProxies.Num() - 1; Index >= 0; --Index)
	{
		const FPortalPawnProxy& Proxy = PawnProxies[Index];
		if (!Proxy.Capsule || !Crossing.Contains(Cast<ACharacter>(Proxy.Pawn.Get())))
		{
			if (Proxy.Capsule)
			{
				Proxy.Capsule->DestroyComponent();
			}
			PawnProxies.RemoveAtSwap(Index);
		}
	}

	for (ACharacter* Character : Crossing)
	{
		const UCapsuleComponent* Source = Character->GetCapsuleComponent();
		const FTransform ProxyTransform = ConvertTransformToLinked(Source->GetComponentTransform());

		FPortalPawnProxy* Proxy = PawnProxies.FindByPredicate([Character](const FPortalPawnProxy& P) { return P.Pawn.Get() == Character; });
		if (!Proxy)
		{
			// An invisible, immovable stand-in for the part of the pawn already through the portal. It only touches
			// physics props, shoving them out of the way, so the pawn never comes out of the linked portal inside a prop
			// that is still sitting in front of it (it would be pushed straight back through).
			UCapsuleComponent* Capsule = NewObject<UCapsuleComponent>(this, NAME_None, RF_Transient);
			Capsule->SetUsingAbsoluteLocation(true);
			Capsule->SetUsingAbsoluteRotation(true);
			Capsule->SetUsingAbsoluteScale(true);
			Capsule->SetWorldTransform(ProxyTransform);
			Capsule->SetCapsuleSize(Source->GetUnscaledCapsuleRadius(), Source->GetUnscaledCapsuleHalfHeight());
			Capsule->SetCollisionObjectType(ECC_Pawn);
			Capsule->SetCollisionResponseToAllChannels(ECR_Ignore);
			Capsule->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Block);
			Capsule->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
			Capsule->SetGenerateOverlapEvents(false);
			Capsule->SetCanEverAffectNavigation(false);
			Capsule->RegisterComponent();

			Proxy = &PawnProxies.AddDefaulted_GetRef();
			Proxy->Pawn = Character;
			Proxy->Capsule = Capsule;
		}
		else
		{
			// Moved, not teleported: the physics engine sees a kinematic body moving and pushes props along with it.
			Proxy->Capsule->SetWorldLocationAndRotation(ProxyTransform.GetLocation(), ProxyTransform.GetRotation());
		}
	}
}

void APortal::DestroyClone(const FPortalClone& Clone)
{
	// The joint first, so it never refers to a body that is already gone.
	if (Clone.NoCollisionLink)
	{
		Clone.NoCollisionLink->DestroyComponent();
	}
	if (Clone.Mesh)
	{
		Clone.Mesh->DestroyComponent();
	}
}

bool APortal::IsCrossingPlane(const AActor* Actor) const
{
	const UPrimitiveComponent* RootPrimitive = Cast<UPrimitiveComponent>(Actor->GetRootComponent());
	if (!RootPrimitive)
	{
		return false;
	}

	// Part of the bounds lies behind the plane, i.e. some of the actor has gone into the portal.
	const FBoxSphereBounds& Bounds = RootPrimitive->Bounds;
	const FVector Normal = GetActorForwardVector();
	const float ExtentAlongNormal = FVector::DotProduct(Bounds.BoxExtent, Normal.GetAbs());
	return GetSide(Bounds.Origin) - ExtentAlongNormal < 0.f;
}

void APortal::SetSurfaceCollisionIgnored(AActor* Actor, bool bIgnore) const
{
	UPrimitiveComponent* RootPrimitive = Actor ? Cast<UPrimitiveComponent>(Actor->GetRootComponent()) : nullptr;
	if (!RootPrimitive)
	{
		return;
	}

	for (UPrimitiveComponent* Surface : SurfaceComponents)
	{
		if (Surface)
		{
			RootPrimitive->IgnoreComponentWhenMoving(Surface, bIgnore);
		}
	}
}

FVector APortal::GetTravelPoint(const AActor* Actor) const
{
	// For the player, use the camera so the view never pokes through the wall before the teleport.
	if (const APawn* Pawn = Cast<APawn>(Actor))
	{
		if (const APlayerController* PC = Cast<APlayerController>(Pawn->GetController()))
		{
			if (PC->PlayerCameraManager)
			{
				return PC->PlayerCameraManager->GetCameraLocation();
			}
		}
	}
	// A prop's pivot can sit on a corner; the centre of its bounds is where it really is.
	if (const UPrimitiveComponent* RootPrimitive = Cast<UPrimitiveComponent>(Actor->GetRootComponent()))
	{
		return RootPrimitive->Bounds.Origin;
	}
	return Actor->GetActorLocation();
}

bool APortal::IsInsideOpening(const AActor* Actor) const
{
	// A prop whose centre is beside the opening can't go through it. Without this, a prop entering one of two portals
	// placed close together also overlaps the neighbour's box and would be cloned and teleported by both.
	const FVector Local = GetActorTransform().InverseTransformPositionNoScale(GetTravelPoint(Actor));
	return FMath::Abs(Local.Y) <= PortalSize.X * 0.5f && FMath::Abs(Local.Z) <= PortalSize.Y * 0.5f;
}

float APortal::GetSide(const FVector& Point) const
{
	return FVector::DotProduct(Point - GetActorLocation(), GetActorForwardVector());
}

void APortal::UpdateTravellers()
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	// Queried every frame instead of using overlap events: loose props rarely generate overlap events, and a pawn that
	// spawns inside the zone before this portal begins play never sends one.
	FCollisionQueryParams Params(SCENE_QUERY_STAT(PortalTravellers), /*bTraceComplex*/ false, this);
	TSet<AActor*, DefaultKeyFuncs<AActor*>, TInlineSetAllocator<8>> Found;

	auto Collect = [&](const FVector& HalfExtent, bool bPawns)
	{
		TArray<FOverlapResult> Overlaps;
		World->OverlapMultiByObjectType(Overlaps, GetActorLocation(), GetActorQuat(), FCollisionObjectQueryParams::AllDynamicObjects,
			FCollisionShape::MakeBox(HalfExtent), Params);
		for (const FOverlapResult& Overlap : Overlaps)
		{
			UPrimitiveComponent* Component = Overlap.GetComponent();
			AActor* Actor = Overlap.GetActor();
			// Only the actor's root body travels; ignore its other components.
			if (!Component || !Actor || Component != Actor->GetRootComponent() || Actor->IsA<APortal>())
			{
				continue;
			}
			if (bPawns ? Actor->IsA<APawn>() : (Component->IsSimulatingPhysics() && !Actor->IsA<APawn>() && IsInsideOpening(Actor)))
			{
				Found.Add(Actor);
			}
		}
	};
	// Pawns use the narrowed TravelTrigger box so a capsule brushing the frame doesn't start ignoring the wall;
	// physics props use the whole opening, since contacts are only let through inside it anyway.
	Collect(TravelTrigger->GetUnscaledBoxExtent(), true);
	Collect(FVector(TriggerHalfDepth, PortalSize.X * 0.5f, PortalSize.Y * 0.5f), false);

	for (int32 Index = Travellers.Num() - 1; Index >= 0; --Index)
	{
		AActor* Actor = Travellers[Index].Actor.Get();
		if (!Found.Contains(Actor))
		{
			SetSurfaceCollisionIgnored(Actor, false);
			Travellers.RemoveAtSwap(Index);
		}
	}

	for (AActor* Actor : Found)
	{
		const bool bAlreadyTracked = Travellers.ContainsByPredicate([Actor](const FTraveller& T) { return T.Actor.Get() == Actor; });
		if (!bAlreadyTracked)
		{
			AddTraveller(Actor);
			UE_LOG(LogDoomPortal, Verbose, TEXT("%s: %s entered (%d surface components)"), *GetName(), *Actor->GetName(), SurfaceComponents.Num());
		}
	}
}

APortal::FTraveller& APortal::AddTraveller(AActor* Actor)
{
	FTraveller& Traveller = Travellers.AddDefaulted_GetRef();
	Traveller.Actor = Actor;
	Traveller.bPhysics = !Actor->IsA<APawn>();
	// Pawns sweep, so they skip the surfaces via the move-ignore list; physics props via contact modification.
	if (!Traveller.bPhysics)
	{
		SetSurfaceCollisionIgnored(Actor, true);
	}
	return Traveller;
}

void APortal::AddArrivingTraveller(AActor* Actor)
{
	FTraveller* Existing = Travellers.FindByPredicate([Actor](const FTraveller& T) { return T.Actor.Get() == Actor; });
	FTraveller& Traveller = Existing ? *Existing : AddTraveller(Actor);
	Traveller.LastSide = 0.f;
	Traveller.bEnteredFromFront = true;
	PushContactModifierInput();
}

void APortal::PushContactModifierInput()
{
	if (!ContactModifier || !LinkedPortal)
	{
		SetFrameActive(false);
		return;
	}

	TArray<const IPhysicsProxyBase*, TInlineAllocator<4>> TravellerProxies;
	bool bPawnCrossing = false;
	if (!SurfaceComponents.IsEmpty())
	{
		for (const FTraveller& Traveller : Travellers)
		{
			const AActor* Actor = Traveller.Actor.Get();
			if (!Traveller.bEnteredFromFront || !Actor)
			{
				continue;
			}
			if (!Traveller.bPhysics)
			{
				bPawnCrossing = true;
			}
			else if (const IPhysicsProxyBase* Proxy = GetBodyProxy(Cast<UPrimitiveComponent>(Actor->GetRootComponent())))
			{
				TravellerProxies.Add(Proxy);
			}
		}
	}

	// The frame is only solid while something is passing through, so it is never an invisible wall the rest of the time.
	SetFrameActive(bPawnCrossing || !TravellerProxies.IsEmpty());

	// With nothing to let through, send nothing: a step without input modifies no contacts.
	if (TravellerProxies.IsEmpty())
	{
		return;
	}

	// The producer input is reused until physics consumes it, so this can be rewritten several times a frame.
	FPortalContactInput* Input = ContactModifier->GetProducerInputData_External();
	Input->Reset();
	Input->TravellerProxies = MoveTemp(TravellerProxies);
	for (const UPrimitiveComponent* Surface : SurfaceComponents)
	{
		if (const IPhysicsProxyBase* Proxy = GetBodyProxy(Surface))
		{
			Input->SurfaceProxies.Add(Proxy);
		}
	}
	for (const UBoxComponent* Box : FrameBoxes)
	{
		if (const IPhysicsProxyBase* Proxy = GetBodyProxy(Box))
		{
			Input->FrameProxies.Add(Proxy);
		}
	}
	Input->PortalTransform = FTransform(GetActorQuat(), GetActorLocation());
	Input->HalfSize = PortalSize * 0.5f + FVector2D(PhysicsEdgeTolerance);
}

void APortal::RegisterContactModifier()
{
	FPhysScene* Scene = GetWorld() ? GetWorld()->GetPhysicsScene() : nullptr;
	Chaos::FPhysicsSolver* Solver = Scene ? Scene->GetSolver() : nullptr;
	if (Solver && !ContactModifier)
	{
		ContactModifier = Solver->CreateAndRegisterSimCallbackObject_External<FPortalContactModifier>();
	}
}

void APortal::UnregisterContactModifier()
{
	if (!ContactModifier)
	{
		return;
	}

	FPhysScene* Scene = GetWorld() ? GetWorld()->GetPhysicsScene() : nullptr;
	if (Chaos::FPhysicsSolver* Solver = Scene ? Scene->GetSolver() : nullptr)
	{
		Solver->UnregisterAndFreeSimCallbackObject_External(ContactModifier);
	}
	ContactModifier = nullptr;
}
