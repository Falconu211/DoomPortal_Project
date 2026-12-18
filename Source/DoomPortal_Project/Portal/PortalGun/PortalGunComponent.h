#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "PortalGunComponent.generated.h"

class AController;
class APawn;
class APlayerController;
class APortal;
class UEnhancedInputComponent;
class UInputAction;
class UInputMappingContext;
class UFunction;
struct FInputActionValue;

/** The two portals of a gun: the first one fired, and the second. */
UENUM(BlueprintType)
enum class EPortalGunSlot : uint8
{
	Primary,
	Secondary,
};

/**
 * Places a linked pair of portals where the owner aims. At most one portal exists per slot: firing a slot again moves its portal.
 * Where a portal may go is decided by FPortalPlacement; a shot that cannot be placed changes nothing.
 *
 * Attach it to a pawn. It binds the second-fire input itself (right mouse button), so the owner needs no input code.
 * The first-fire input comes from the weapon (BP_Weapon_PortalGun calls FirePortal), or from this component when bBindPrimaryInput is set.
 */
UCLASS(ClassGroup = (Portal), meta = (BlueprintSpawnableComponent))
class DOOMPORTAL_PROJECT_API UPortalGunComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UPortalGunComponent();

	/**
	 * Places (or moves) the portal of Slot where the line from Start along Direction hits.
	 * Returns false, changing nothing, when it cannot be placed.
	 */
	UFUNCTION(BlueprintCallable, Category = "Portal Gun")
	bool FirePortal(EPortalGunSlot Slot, FVector Start, FVector Direction);

	/** The portal in Slot, or nullptr if none exists. */
	UFUNCTION(BlueprintPure, Category = "Portal Gun")
	APortal* GetPortal(EPortalGunSlot Slot) const;

	/**
	 * Tells the component which weapon actor is the portal gun, so the second-fire input only works while the player holds it.
	 * Called by BP_Weapon_PortalGun.
	 */
	UFUNCTION(BlueprintCallable, Category = "Portal Gun")
	void RegisterWeaponActor(AActor* Weapon);

	/** The weapon actor registered by RegisterWeaponActor, or nullptr if none (or it was destroyed). */
	UFUNCTION(BlueprintPure, Category = "Portal Gun")
	AActor* GetRegisteredWeapon() const;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal Gun")
	TSubclassOf<APortal> PortalClass;

	/** How far a shot reaches, in cm. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal Gun", meta = (ClampMin = "1.0"))
	float MaxRange = 10000.f;

	/** Colour of each slot's portal, to tell the pair apart. Index 0 is Primary, 1 is Secondary. */
	UPROPERTY(EditAnywhere, Category = "Portal Gun")
	FLinearColor SlotColors[2] = { FLinearColor(0.f, 0.4f, 1.f), FLinearColor(1.f, 0.45f, 0.f) };

	/**
	 * Also binds the first-fire input (left mouse button) and skips the check that the portal gun is the held weapon.
	 * For actors that have no weapon, such as the test pawn.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal Gun|Input")
	bool bBindPrimaryInput = false;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal Gun|Input")
	TObjectPtr<UInputMappingContext> MappingContext;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal Gun|Input")
	TObjectPtr<UInputAction> PrimaryAction;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal Gun|Input")
	TObjectPtr<UInputAction> SecondaryAction;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	UFUNCTION()
	void HandleControllerChanged(APawn* Pawn, AController* OldController, AController* NewController);

	void HandlePrimaryInput(const FInputActionValue& Value);
	void HandleSecondaryInput(const FInputActionValue& Value);

	/** Starts listening to the owner's controller (see HandleControllerChanged). */
	void AttachInput(AController* Controller);
	void DetachInput();

	/** FirePortal with the camera's up given: places or moves the portal of Slot, links the pair. */
	bool PlacePortal(EPortalGunSlot Slot, const FVector& Start, const FVector& Direction, const FVector& CameraUp);

	/** Fires Slot from the owner's camera. */
	void FireFromCamera(EPortalGunSlot Slot);
	bool IsPortalGunSelected() const;
	/** Camera position, facing and up for the owner's controller; false when there is no player camera. */
	bool GetCameraView(FVector& OutLocation, FVector& OutForward, FVector& OutUp) const;

	/** Portals are indexed by slot. A destroyed portal reads as null. */
	UPROPERTY(Transient)
	TObjectPtr<APortal> Portals[2];

	UPROPERTY(Transient)
	TWeakObjectPtr<AActor> WeaponActor;

	UPROPERTY(Transient)
	TObjectPtr<UEnhancedInputComponent> InputComponent;

	UPROPERTY(Transient)
	TWeakObjectPtr<APlayerController> BoundController;

	/** The owner's GetCurrentWeapon, found at BeginPlay; null if the owner has none. */
	TWeakObjectPtr<UFunction> GetCurrentWeaponFunction;

	/** The second-fire input is only bound when the held-weapon check can work (or is not needed). */
	bool bInputUsable = false;
};
