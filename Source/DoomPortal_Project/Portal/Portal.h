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

/**
 * One end of a portal pair.
 *
 * The actor's +X axis points out of the surface it sits on. Looking into this portal shows
 * the view out of LinkedPortal, and anything crossing this portal's plane from the front
 * comes out of the front of LinkedPortal.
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

	/** Size of the portal opening in cm (width, height). */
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

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Portal")
	TObjectPtr<UBoxComponent> TravelTrigger;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Portal")
	TObjectPtr<USceneCaptureComponent2D> PortalCapture;

	/** Set in the level to pre-link placed portals. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal")
	TObjectPtr<APortal> LinkedPortal;

	/**
	 * Geometry directly behind the opening (a wall can be several meshes). Travellers stop colliding with these
	 * while inside the trigger. Found automatically at BeginPlay.
	 */
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Transient, Category = "Portal")
	TArray<TObjectPtr<UPrimitiveComponent>> SurfaceComponents;

	/** How far behind the portal plane to look for the surfaces it sits on. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal")
	float SurfaceSearchDepth = 30.f;

private:
	struct FTraveller
	{
		TWeakObjectPtr<AActor> Actor;
		/** Side of the plane last frame; 0 until the first check so an arrival can never bounce straight back. */
		float LastSide = 0.f;
	};

	UFUNCTION()
	void OnTriggerBeginOverlap(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult);

	UFUNCTION()
	void OnTriggerEndOverlap(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex);

	/** Syncs material, capture and hidden components with the current link. */
	void UpdateLinkState();
	void UpdateSurfaceSize();
	void FindSurfacesBehind();
	/** Starts tracking OtherActor if it is something that can travel and OtherComp is its root body. */
	void TryAddTraveller(AActor* OtherActor, UPrimitiveComponent* OtherComp);
	void UpdateRenderTarget();
	void UpdateCapture();
	void CheckTravellers();
	void TeleportActor(AActor* Actor);
	void SetSurfaceCollisionIgnored(AActor* Actor, bool bIgnore) const;

	/** Point used to decide which side of the portal an actor is on (camera for the local player). */
	FVector GetTravelPoint(const AActor* Actor) const;
	float GetSide(const FVector& Point) const;

	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2D> RenderTarget;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> SurfaceMID;

	TArray<FTraveller> Travellers;
};
