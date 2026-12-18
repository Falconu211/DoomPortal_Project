#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Portal.generated.h"

class UBoxComponent;
class UStaticMeshComponent;
class USceneCaptureComponent2D;
class UTextureRenderTarget2D;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UPrimitiveComponent;
class UPhysicsConstraintComponent;
class UCapsuleComponent;
class APawn;
class FPortalContactModifier;

/**
 * A stand-in for one mesh of an actor that is partway through a portal, placed at the linked portal.
 * The clone of the simulating root body is solid: it collides on the far side and passes what it receives back to the original.
 */
USTRUCT()
struct FPortalClone
{
	GENERATED_BODY()

	UPROPERTY()
	TWeakObjectPtr<AActor> Actor;

	UPROPERTY()
	TWeakObjectPtr<UStaticMeshComponent> Source;

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> Mesh;

	/** Fully free joint between the original and a solid clone. It constrains nothing; it only stops the two colliding. */
	UPROPERTY()
	TObjectPtr<UPhysicsConstraintComponent> NoCollisionLink;

	/** Simulating clone of the actor's root body (otherwise visual only). */
	bool bPhysics = false;
	/** Velocities given to the clone after the last sync; whatever changed them since came from contacts on the far side. */
	bool bHasBaseline = false;
	FVector LastLinearVelocity = FVector::ZeroVector;
	FVector LastAngularVelocity = FVector::ZeroVector;
};

/** Collision stand-in for the part of a pawn that is already through a portal, placed at the linked portal. */
USTRUCT()
struct FPortalPawnProxy
{
	GENERATED_BODY()

	UPROPERTY()
	TWeakObjectPtr<APawn> Pawn;

	UPROPERTY()
	TObjectPtr<UCapsuleComponent> Capsule;
};

/**
 * One end of a portal pair.
 *
 * The actor's +X axis points out of the surface it sits on. Looking into this portal shows
 * the view out of LinkedPortal, and anything crossing this portal's plane from the front
 * comes out of the front of LinkedPortal.
 *
 * Travellers are pawns, and actors whose root component simulates physics (items, props).
 * While a prop is partway through, its static meshes are also drawn at the linked portal (see UpdateClones),
 * so the part that has gone in comes out of the other side instead of vanishing into the wall.
 */
UCLASS()
class DOOMPORTAL_PROJECT_API APortal : public AActor
{
	GENERATED_BODY()

public:
	APortal();

	virtual void Tick(float DeltaSeconds) override;

	/** Pairs this portal with Other (and Other with this). Pass nullptr to unlink. */
	UFUNCTION(BlueprintCallable, Category = "Portal")
	void LinkTo(APortal* Other);

	UFUNCTION(BlueprintPure, Category = "Portal")
	APortal* GetLinkedPortal() const { return LinkedPortal; }

	/** Moves the portal and re-detects the surfaces behind it. */
	UFUNCTION(BlueprintCallable, Category = "Portal")
	void MovePortal(const FTransform& NewTransform);

	UFUNCTION(BlueprintCallable, Category = "Portal")
	void SetPortalColor(FLinearColor NewColor);

	/** Maps a world transform entering this portal to the matching transform leaving the linked portal. */
	FTransform ConvertTransformToLinked(const FTransform& WorldTransform) const;
	FVector ConvertDirectionToLinked(const FVector& WorldDirection) const;
	FRotator ConvertRotationToLinked(const FRotator& WorldRotation) const;

	/**
	 * Size of the portal opening in cm (width, height). The actor itself always stays at unit scale: scaling a placed
	 * portal resizes this instead, so the surface, trigger, frame and traversal checks all use the same opening.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal")
	FVector2D PortalSize = FVector2D(120.f, 200.f);

	/** Material for the portal surface. Expects texture param PortalTexture, vector param PortalColor and scalar param Active. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal")
	TObjectPtr<UMaterialInterface> PortalMaterial;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal")
	FLinearColor PortalColor = FLinearColor(0.f, 0.4f, 1.f);

	/** Render-target resolution relative to the viewport (1 = full resolution). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal", meta = (ClampMin = "0.25", ClampMax = "1.0"))
	float RenderScale = 1.f;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void OnConstruction(const FTransform& Transform) override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Portal")
	TObjectPtr<USceneComponent> SceneRoot;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Portal")
	TObjectPtr<UStaticMeshComponent> PortalSurface;

	/** Zone in which pawns start ignoring the surface behind the portal. A shape only: it is queried, it has no collision. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Portal")
	TObjectPtr<UBoxComponent> TravelTrigger;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Portal")
	TObjectPtr<USceneCaptureComponent2D> PortalCapture;

	/** Set in the level to pre-link placed portals. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal")
	TObjectPtr<APortal> LinkedPortal;

	/**
	 * Geometry directly behind the opening (a wall can be several meshes). Travellers pass through these
	 * inside the opening. Found automatically at BeginPlay.
	 */
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Transient, Category = "Portal")
	TArray<TObjectPtr<UPrimitiveComponent>> SurfaceComponents;

	/** How far behind the portal plane to look for the surfaces it sits on. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal")
	float SurfaceSearchDepth = 30.f;

	/**
	 * How far outside the opening a physics object may touch the surface and still pass through, in cm.
	 * Lets an item sliding along the floor enter a wall portal whose bottom edge sits slightly above the floor.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal", meta = (ClampMin = "0.0"))
	float PhysicsEdgeTolerance = 15.f;

	/**
	 * How far behind the plane the frame around the opening reaches, in cm. While a pawn or physics object is passing
	 * through, the frame stands in for the wall around the hole, so it can only go where the portal surface is.
	 * Should cover the deepest any part of an object gets before its centre crosses the plane (about half its size).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal", meta = (ClampMin = "1.0"))
	float FrameDepth = 150.f;

	/** Acceleration (cm/s^2) applied to a prop entering the portal so it can't rest on the boundary between the two portals. 0 disables it. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal", meta = (ClampMin = "0.0"))
	float PassForceAcceleration = 2500.f;

	/** The assist stops adding force once the prop moves faster than this along the travel direction (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal", meta = (ClampMin = "0.0"))
	float PassForceMaxSpeed = 400.f;

private:
	struct FTraveller
	{
		TWeakObjectPtr<AActor> Actor;
		/** Side of the plane last frame; 0 until the first check so an arrival can never bounce straight back. */
		float LastSide = 0.f;
		/** Physics-simulating prop (passes the surface via contact modification); otherwise a pawn (via its move-ignore list). */
		bool bPhysics = false;
		/** Has been in front of the plane while tracked, so it is entering rather than pressing on the back of a thin wall. */
		bool bEnteredFromFront = false;
		/** Came out of this portal; it is pushed out until clear of the plane instead of into it. */
		bool bArrived = false;
		/** Travel point at the last check, to catch a fast object that crossed the opening and left the trigger in one step. */
		FVector LastPoint = FVector::ZeroVector;
	};

	/** Syncs material, capture and hidden components with the current link. */
	void UpdateLinkState();
	/** Folds any actor scale into PortalSize and resets the scale to one. */
	void ApplyActorScaleToSize();
	void UpdateSurfaceSize();
	void FindSurfacesBehind();
	void UpdateRenderTarget(const FIntPoint& Size);
	/**
	 * Matches the capture to the player's view (pose mirrored through the portals, identical projection).
	 * Portal rendering is single-player only: there is one capture per portal, made from the first local player's view.
	 */
	void UpdateCapture();
	void CheckTravellers();
	/** AddForce on physics travellers: into the opening while entering, out of it while emerging, so they never stall on the plane. */
	void ApplyPassForce();
	/**
	 * Keeps a clone of each physics traveller that is crossing the plane, placed where it comes out of the linked portal.
	 * The part of the original behind this portal is hidden by this portal's surface and the part of the clone behind the
	 * linked portal by that one, so together they look like one object passing through. The clone also covers the cut,
	 * open side of the original that the linked portal's view (clipped at this portal's plane) would otherwise show.
	 *
	 * The root body's clone simulates without gravity or damping and only collides with things that push (players,
	 * other props), never with level geometry or with its own original. Each frame the linear velocity it gained from
	 * contacts is mapped back through the portals and added to the original, then the clone is snapped back onto the original's
	 * mirrored pose. Both halves therefore move as one rigid object.
	 */
	void UpdateClones();
	void DestroyClones();
	/** Keeps a capsule at the linked portal for each character crossing this one (see FPortalPawnProxy). */
	void UpdatePawnProxies();
	void DestroyClone(const FPortalClone& Clone);
	/** Adds the velocity a solid clone gained from contacts since the last sync to its original. */
	void ApplyCloneFeedback(FPortalClone& Clone);
	UStaticMeshComponent* CreateCloneMesh(UStaticMeshComponent* Source, const FTransform& WorldTransform, bool bPhysics);
	bool IsCrossingPlane(const AActor* Actor) const;
	void TeleportActor(AActor* Actor);
	void SetSurfaceCollisionIgnored(AActor* Actor, bool bIgnore) const;

	/** Starts and stops tracking pawns and physics props near the opening. */
	void UpdateTravellers();
	/** bArriving: it came out of this portal, so it counts as entering from the front wherever it is. */
	FTraveller& AddTraveller(AActor* Actor, bool bArriving = false);
	/** Marks the traveller as entering from the front; a pawn only starts ignoring the wall from then on. */
	void MarkEnteredFromFront(FTraveller& Traveller);
	/** Whether the traveller's travel point went from the front, through the opening, to Point since the last check. */
	bool CrossedOpeningSinceLastCheck(const FTraveller& Traveller, const FVector& Point) const;
	/** Called on the destination portal when an actor comes out of it, so it isn't pushed back out of the wall it emerges from. */
	void AddArrivingTraveller(AActor* Actor);
	/** Sends the surfaces and entering physics travellers to the physics thread for the next step. */
	void PushContactModifierInput();
	void RegisterContactModifier();
	void UnregisterContactModifier();
	/** Creates the four collision boxes lining the hole behind the opening (see FrameDepth). */
	void CreateFrame();
	/** Places the frame boxes around the current opening. */
	void UpdateFrameSize();
	void SetFrameActive(bool bActive);
	/** Lets every pawn not using this opening sweep through the active frame; travellers using it are still blocked. */
	void UpdateFramePawnIgnores();

	/** Point used to decide which side of the portal an actor is on (camera for the local player). */
	FVector GetTravelPoint(const AActor* Actor) const;
	float GetSide(const FVector& Point) const;
	/** Whether the actor's centre lies within the opening's width and height (at any depth). */
	bool IsInsideOpening(const AActor* Actor) const;

	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2D> RenderTarget;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> SurfaceMID;

	TArray<FTraveller> Travellers;

	UPROPERTY(Transient)
	TArray<FPortalClone> Clones;

	/**
	 * Collision boxes around the opening behind the plane: top, bottom, left, right. Solid only while a pawn or physics
	 * object is passing through; physically they only touch this portal's travellers.
	 */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UBoxComponent>> FrameBoxes;
	bool bFrameActive = false;

	/** Pawns that currently have the frame boxes in their move-ignore list. */
	TArray<TWeakObjectPtr<APawn>> FrameIgnoringPawns;

	/** The last input written to the contact modifier had something in it (an empty one must follow to clear it). */
	bool bContactInputSent = false;

	UPROPERTY(Transient)
	TArray<FPortalPawnProxy> PawnProxies;

	/** Physics-thread callback that lets physics travellers pass through SurfaceComponents inside the opening. Owned by the solver. */
	FPortalContactModifier* ContactModifier = nullptr;
};
