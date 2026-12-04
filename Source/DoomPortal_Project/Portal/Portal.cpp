#include "Portal.h"

#include "DoomPortal_Project.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/BoxComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/OverlapResult.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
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
	TravelTrigger->SetCollisionProfileName(TEXT("Trigger"));
	TravelTrigger->SetGenerateOverlapEvents(true);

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

	TravelTrigger->OnComponentBeginOverlap.AddDynamic(this, &APortal::OnTriggerBeginOverlap);
	TravelTrigger->OnComponentEndOverlap.AddDynamic(this, &APortal::OnTriggerEndOverlap);

	// Anything already inside (e.g. the player pawn, which PIE spawns before level actors begin play) never sent a begin-overlap to us.
	TArray<UPrimitiveComponent*> AlreadyOverlapping;
	TravelTrigger->GetOverlappingComponents(AlreadyOverlapping);
	for (UPrimitiveComponent* Component : AlreadyOverlapping)
	{
		TryAddTraveller(Component ? Component->GetOwner() : nullptr, Component);
	}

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

	CheckTravellers();
	UpdateRenderTarget();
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

void APortal::UpdateRenderTarget()
{
	if (!GEngine || !GEngine->GameViewport)
	{
		return;
	}

	FVector2D ViewportSize;
	GEngine->GameViewport->GetViewportSize(ViewportSize);
	const int32 SizeX = FMath::Max(1, FMath::RoundToInt(ViewportSize.X * RenderScale));
	const int32 SizeY = FMath::Max(1, FMath::RoundToInt(ViewportSize.Y * RenderScale));
	if (ViewportSize.X < 1.f || ViewportSize.Y < 1.f)
	{
		return;
	}

	if (!RenderTarget)
	{
		RenderTarget = NewObject<UTextureRenderTarget2D>(this, TEXT("PortalRenderTarget"));
		// Linear HDR scene colour (before exposure/tonemapping): the main view exposes and tonemaps it once, like the rest of the frame.
		RenderTarget->RenderTargetFormat = RTF_RGBA16f;
		RenderTarget->ClearColor = FLinearColor::Black;
		RenderTarget->InitAutoFormat(SizeX, SizeY);
		RenderTarget->UpdateResourceImmediate(true);

		PortalCapture->TextureTarget = RenderTarget;
		if (SurfaceMID)
		{
			SurfaceMID->SetTextureParameterValue(PortalParams::Texture, RenderTarget);
		}
	}
	else if (RenderTarget->SizeX != SizeX || RenderTarget->SizeY != SizeY)
	{
		RenderTarget->ResizeTarget(SizeX, SizeY);
	}
}

void APortal::UpdateCapture()
{
	const APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	const APlayerCameraManager* CameraManager = PC ? PC->PlayerCameraManager.Get() : nullptr;
	if (!CameraManager || !LinkedPortal)
	{
		return;
	}

	// Place the capture where the player's camera would be if it stood behind the linked portal.
	const FTransform CameraTransform(CameraManager->GetCameraRotation(), CameraManager->GetCameraLocation());
	const FTransform CaptureTransform = ConvertTransformToLinked(CameraTransform);
	PortalCapture->SetWorldLocationAndRotation(CaptureTransform.GetLocation(), CaptureTransform.GetRotation());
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
		return;
	}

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

void APortal::OnTriggerBeginOverlap(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult)
{
	TryAddTraveller(OtherActor, OtherComp);
}

void APortal::TryAddTraveller(AActor* OtherActor, UPrimitiveComponent* OtherComp)
{
	if (!OtherActor || OtherActor == this || OtherActor->IsA<APortal>())
	{
		return;
	}

	// Only the actor's root body travels; ignore overlaps from its other components.
	if (OtherComp != OtherActor->GetRootComponent())
	{
		return;
	}

	const UPrimitiveComponent* RootPrimitive = Cast<UPrimitiveComponent>(OtherActor->GetRootComponent());
	const bool bCanTravel = OtherActor->IsA<APawn>() || (RootPrimitive && RootPrimitive->IsSimulatingPhysics());
	if (!bCanTravel)
	{
		return;
	}

	const bool bAlreadyTracked = Travellers.ContainsByPredicate([OtherActor](const FTraveller& T) { return T.Actor.Get() == OtherActor; });
	if (!bAlreadyTracked)
	{
		FTraveller& Traveller = Travellers.AddDefaulted_GetRef();
		Traveller.Actor = OtherActor;
		SetSurfaceCollisionIgnored(OtherActor, true);
		UE_LOG(LogDoomPortal, Verbose, TEXT("%s: %s entered (ignoring %d surface components)"), *GetName(), *OtherActor->GetName(), SurfaceComponents.Num());
	}
}

void APortal::OnTriggerEndOverlap(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex)
{
	if (!OtherActor || OtherComp != OtherActor->GetRootComponent())
	{
		return;
	}

	const int32 Removed = Travellers.RemoveAllSwap([OtherActor](const FTraveller& T) { return T.Actor.Get() == OtherActor; });
	if (Removed > 0)
	{
		SetSurfaceCollisionIgnored(OtherActor, false);
	}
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
	return Actor->GetActorLocation();
}

float APortal::GetSide(const FVector& Point) const
{
	return FVector::DotProduct(Point - GetActorLocation(), GetActorForwardVector());
}
