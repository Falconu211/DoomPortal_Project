#include "Portal/PortalGun/PortalGunComponent.h"

#include "DoomPortal_Project.h"
#include "Camera/PlayerCameraManager.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "Portal.h"
#include "Portal/PortalGun/PortalGunBlueprintBindings.h"
#include "Portal/PortalGun/PortalPlacement.h"
#include "UObject/ConstructorHelpers.h"
#include "UObject/UnrealType.h"

namespace
{
	/** Priority of the portal gun's mapping context; the player's own context sits above it. */
	constexpr int32 MappingContextPriority = 0;

	int32 ToIndex(EPortalGunSlot Slot)
	{
		return Slot == EPortalGunSlot::Primary ? 0 : 1;
	}

	EPortalGunSlot Opposite(EPortalGunSlot Slot)
	{
		return Slot == EPortalGunSlot::Primary ? EPortalGunSlot::Secondary : EPortalGunSlot::Primary;
	}
}

UPortalGunComponent::UPortalGunComponent()
{
	PrimaryComponentTick.bCanEverTick = false;

	// Defaults that make the component work as soon as it is added. If an asset is moved, its finder logs an error when this class loads; the
	// component also reports a missing asset when it plays.
	static ConstructorHelpers::FClassFinder<APortal> PortalFinder(TEXT("/Game/Portal/Blueprints/BP_Portal"));
	static ConstructorHelpers::FObjectFinder<UInputMappingContext> ContextFinder(TEXT("/Game/Portal/Input/IMC_PortalGun"));
	static ConstructorHelpers::FObjectFinder<UInputAction> PrimaryFinder(TEXT("/Game/Portal/Input/IA_PortalPrimary"));
	static ConstructorHelpers::FObjectFinder<UInputAction> SecondaryFinder(TEXT("/Game/Portal/Input/IA_PortalSecondary"));
	PortalClass = PortalFinder.Class;
	MappingContext = ContextFinder.Object;
	PrimaryAction = PrimaryFinder.Object;
	SecondaryAction = SecondaryFinder.Object;
}

bool UPortalGunComponent::FirePortal(EPortalGunSlot Slot, FVector Start, FVector Direction)
{
	// Only the camera's up is used: it orients a portal on a floor or ceiling. Without a player camera it stays zero.
	FVector CameraLocation, CameraForward, CameraUp = FVector::ZeroVector;
	GetCameraView(CameraLocation, CameraForward, CameraUp);
	return PlacePortal(Slot, Start, Direction, CameraUp);
}

bool UPortalGunComponent::PlacePortal(EPortalGunSlot Slot, const FVector& Start, const FVector& Direction, const FVector& CameraUp)
{
	UWorld* World = GetWorld();
	if (World == nullptr)
	{
		UE_LOG(LogDoomPortal, Error, TEXT("%s: the component has no world, so no portal can be placed."), *GetNameSafe(this));
		return false;
	}
	if (PortalClass == nullptr)
	{
		UE_LOG(LogDoomPortal, Error, TEXT("%s: PortalClass is not set, so no portal can be placed."), *GetNameSafe(this));
		return false;
	}

	TObjectPtr<APortal>& Own = Portals[ToIndex(Slot)];
	APortal* Other = Portals[ToIndex(Opposite(Slot))];
	if (!IsValid(Own))
	{
		Own = nullptr;
	}
	if (!IsValid(Other))
	{
		Other = nullptr;
	}

	// The gun's own portals and weapon never block the shot.
	const AActor* Ignored[] = { GetOwner(), Own.Get(), Other, WeaponActor.Get() };

	// The opening is sized by the class that will be spawned, so the check matches the portal that appears.
	const FVector2D PortalSize = GetDefault<APortal>(PortalClass)->PortalSize;
	FTransform Placement;
	const EPortalPlacementResult Result = FPortalPlacement::Evaluate(World, Start, Direction, MaxRange, PortalSize, Ignored, Other, CameraUp, Placement);
	if (Result != EPortalPlacementResult::Success)
	{
		UE_LOG(LogDoomPortal, Verbose, TEXT("%s: %s portal not placed: %s."), *GetNameSafe(GetOwner()), *UEnum::GetValueAsString(Slot), LexToString(Result));
		return false;
	}

	if (Own != nullptr)
	{
		Own->MovePortal(Placement);
	}
	else
	{
		FActorSpawnParameters Parameters;
		Parameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Own = World->SpawnActor<APortal>(PortalClass, Placement, Parameters);
		if (Own == nullptr)
		{
			UE_LOG(LogDoomPortal, Error, TEXT("%s: spawning %s failed."), *GetNameSafe(this), *GetNameSafe(PortalClass));
			return false;
		}
		Own->SetPortalColor(SlotColors[ToIndex(Slot)]);
	}

	if (Other != nullptr && Own->GetLinkedPortal() != Other)
	{
		Own->LinkTo(Other);
	}
	return true;
}

APortal* UPortalGunComponent::GetPortal(EPortalGunSlot Slot) const
{
	APortal* Portal = Portals[ToIndex(Slot)];
	return IsValid(Portal) ? Portal : nullptr;
}

void UPortalGunComponent::RegisterWeaponActor(AActor* Weapon)
{
	WeaponActor = Weapon;
}

AActor* UPortalGunComponent::GetRegisteredWeapon() const
{
	return WeaponActor.Get();
}

void UPortalGunComponent::BeginPlay()
{
	Super::BeginPlay();

	APawn* Pawn = Cast<APawn>(GetOwner());
	if (Pawn == nullptr)
	{
		return;
	}

	if (!bBindPrimaryInput)
	{
		UFunction* Function = Pawn->FindFunction(FName(PortalGunBlueprintBindings::GetCurrentWeaponFunction));
		if (Function == nullptr)
		{
			UE_LOG(LogDoomPortal, Error, TEXT("%s: %s has no function '%s', so the right mouse button is disabled."),
				*GetNameSafe(this), *GetNameSafe(Pawn), PortalGunBlueprintBindings::GetCurrentWeaponFunction);
			return;
		}
		GetCurrentWeaponFunction = Function;
	}
	bInputUsable = true;

	Pawn->ReceiveControllerChangedDelegate.AddDynamic(this, &UPortalGunComponent::HandleControllerChanged);
	if (Pawn->GetController() != nullptr)
	{
		AttachInput(Pawn->GetController());
	}
}

void UPortalGunComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (APawn* Pawn = Cast<APawn>(GetOwner()))
	{
		Pawn->ReceiveControllerChangedDelegate.RemoveDynamic(this, &UPortalGunComponent::HandleControllerChanged);
	}
	DetachInput();

	// The portals are left to the level.
	Super::EndPlay(EndPlayReason);
}

void UPortalGunComponent::HandleControllerChanged(APawn* Pawn, AController* OldController, AController* NewController)
{
	DetachInput();
	AttachInput(NewController);
}

void UPortalGunComponent::HandlePrimaryInput(const FInputActionValue& Value)
{
	FireFromCamera(EPortalGunSlot::Primary);
}

void UPortalGunComponent::HandleSecondaryInput(const FInputActionValue& Value)
{
	FireFromCamera(EPortalGunSlot::Secondary);
}

void UPortalGunComponent::AttachInput(AController* Controller)
{
	APlayerController* PlayerController = Cast<APlayerController>(Controller);
	if (PlayerController == nullptr || !bInputUsable)
	{
		return;
	}
	if (SecondaryAction == nullptr || MappingContext == nullptr || (bBindPrimaryInput && PrimaryAction == nullptr))
	{
		UE_LOG(LogDoomPortal, Error, TEXT("%s: the input assets are not set, so the portal gun has no input."), *GetNameSafe(this));
		return;
	}

	// The component makes its own input component, so the owner's is never touched. Started fires once per press: holding the button must not keep moving the portal.
	InputComponent = NewObject<UEnhancedInputComponent>(this);
	InputComponent->BindAction(SecondaryAction, ETriggerEvent::Started, this, &UPortalGunComponent::HandleSecondaryInput);
	if (bBindPrimaryInput)
	{
		InputComponent->BindAction(PrimaryAction, ETriggerEvent::Started, this, &UPortalGunComponent::HandlePrimaryInput);
	}
	PlayerController->PushInputComponent(InputComponent);

	if (UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PlayerController->GetLocalPlayer()))
	{
		Subsystem->AddMappingContext(MappingContext, MappingContextPriority);
	}
	BoundController = PlayerController;
}

void UPortalGunComponent::DetachInput()
{
	APlayerController* PlayerController = BoundController.Get();
	if (PlayerController != nullptr)
	{
		if (InputComponent != nullptr)
		{
			PlayerController->PopInputComponent(InputComponent);
		}
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PlayerController->GetLocalPlayer()))
		{
			if (MappingContext != nullptr)
			{
				Subsystem->RemoveMappingContext(MappingContext);
			}
		}
	}
	InputComponent = nullptr;
	BoundController = nullptr;
}

void UPortalGunComponent::FireFromCamera(EPortalGunSlot Slot)
{
	if (!IsPortalGunSelected())
	{
		return;
	}
	FVector Location, Forward, Up;
	if (GetCameraView(Location, Forward, Up))
	{
		PlacePortal(Slot, Location, Forward, Up);
	}
}

bool UPortalGunComponent::IsPortalGunSelected() const
{
	if (bBindPrimaryInput)
	{
		return true;
	}
	UFunction* Function = GetCurrentWeaponFunction.Get();
	AActor* Owner = GetOwner();
	if (Function == nullptr || Owner == nullptr || !WeaponActor.IsValid())
	{
		return false;
	}

	FStructOnScope Parameters(Function);
	Owner->ProcessEvent(Function, Parameters.GetStructMemory());
	for (TFieldIterator<FObjectProperty> It(Function); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_OutParm))
		{
			return It->GetObjectPropertyValue_InContainer(Parameters.GetStructMemory()) == WeaponActor.Get();
		}
	}
	return false;
}

bool UPortalGunComponent::GetCameraView(FVector& OutLocation, FVector& OutForward, FVector& OutUp) const
{
	const APawn* Pawn = Cast<APawn>(GetOwner());
	const APlayerController* PlayerController = Pawn != nullptr ? Cast<APlayerController>(Pawn->GetController()) : nullptr;
	if (PlayerController == nullptr || PlayerController->PlayerCameraManager == nullptr)
	{
		return false;
	}
	const FRotator Rotation = PlayerController->PlayerCameraManager->GetCameraRotation();
	OutLocation = PlayerController->PlayerCameraManager->GetCameraLocation();
	OutForward = Rotation.Vector();
	OutUp = FRotationMatrix(Rotation).GetUnitAxis(EAxis::Z);
	return true;
}
