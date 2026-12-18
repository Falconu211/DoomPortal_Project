#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "PortalTestWorld.h"
#include "Portal/PortalGun/PortalGunBlueprintBindings.h"
#include "Portal/PortalGun/PortalGunComponent.h"
#include "UObject/UnrealType.h"

namespace
{
	const TCHAR* const PlayerClassPath = TEXT("/Game/Player/Blueprints/BP_PlayerCharacter.BP_PlayerCharacter_C");
	const TCHAR* const WeaponClassPath = TEXT("/Game/Player/Weapons/BP_Weapon_PortalGun.BP_Weapon_PortalGun_C");
	const TCHAR* const WeaponBaseClassPath = TEXT("/Game/Player/Weapons/BP_WeaponBase.BP_WeaponBase_C");
}

// The names the component calls on the player must still exist, so a rename breaks this test and not the game.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPortalGunPlayerBindingTest, "DoomPortal.PortalGun.Blueprint.PlayerBinding", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FPortalGunPlayerBindingTest::RunTest(const FString& Parameters)
{
	UClass* PlayerClass = LoadClass<AActor>(nullptr, PlayerClassPath);
	if (!TestNotNull(TEXT("BP_PlayerCharacter loads"), PlayerClass))
	{
		return false;
	}
	UFunction* Function = PlayerClass->FindFunctionByName(FName(PortalGunBlueprintBindings::GetCurrentWeaponFunction));
	if (!TestNotNull(TEXT("BP_PlayerCharacter has GetCurrentWeapon"), Function))
	{
		return false;
	}
	bool bReturnsActor = false;
	for (TFieldIterator<FObjectProperty> It(Function); It; ++It)
	{
		bReturnsActor |= It->HasAnyPropertyFlags(CPF_OutParm) && It->PropertyClass != nullptr && It->PropertyClass->IsChildOf(AActor::StaticClass());
	}
	TestTrue(TEXT("GetCurrentWeapon returns an actor"), bReturnsActor);
	return true;
}

// BP_Weapon_PortalGun: TryFire places the primary portal through the owner's component, and BeginPlay registers the weapon with it.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPortalGunWeaponTest, "DoomPortal.PortalGun.Blueprint.Weapon", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FPortalGunWeaponTest::RunTest(const FString& Parameters)
{
	using namespace PortalTestWorld;

	UClass* WeaponClass = LoadClass<AActor>(nullptr, WeaponClassPath);
	UClass* WeaponBaseClass = LoadClass<AActor>(nullptr, WeaponBaseClassPath);
	if (!TestNotNull(TEXT("BP_Weapon_PortalGun loads"), WeaponClass) || !TestNotNull(TEXT("BP_WeaponBase loads"), WeaponBaseClass))
	{
		return false;
	}
	TestTrue(TEXT("the weapon is a BP_WeaponBase, so the player can hold it"), WeaponClass->IsChildOf(WeaponBaseClass));

	FTestWorld TestWorld;
	TestWorld.BeginPlay();
	TestWorld.SpawnBox(FVector(-50.f, 0.f, 500.f), FVector(100.f, 2000.f, 1000.f));

	AActor* Owner = TestWorld.World->SpawnActor<AActor>();
	UPortalGunComponent* Gun = NewObject<UPortalGunComponent>(Owner);
	Gun->RegisterComponent();

	FActorSpawnParameters SpawnParameters;
	SpawnParameters.Owner = Owner;
	AActor* Weapon = TestWorld.World->SpawnActor<AActor>(WeaponClass, FTransform::Identity, SpawnParameters);
	if (!TestNotNull(TEXT("the weapon spawns"), Weapon))
	{
		return false;
	}

	UFunction* TryFire = Weapon->FindFunction(TEXT("TryFire"));
	if (!TestNotNull(TEXT("the weapon has TryFire"), TryFire))
	{
		return false;
	}
	FStructOnScope Params(TryFire);
	const auto SetVector = [&](const TCHAR* Name, const FVector& Value)
	{
		FStructProperty* Property = FindFProperty<FStructProperty>(TryFire, Name);
		const bool bIsVector = Property != nullptr && Property->Struct == TBaseStructure<FVector>::Get();
		if (bIsVector)
		{
			*Property->ContainerPtrToValuePtr<FVector>(Params.GetStructMemory()) = Value;
		}
		return bIsVector;
	};
	FObjectProperty* ShooterProperty = FindFProperty<FObjectProperty>(TryFire, TEXT("Shooter"));
	if (!TestTrue(TEXT("TryFire takes Start, Direction and Shooter"), SetVector(TEXT("Start"), FVector(500.f, 0.f, 500.f)) && SetVector(TEXT("Direction"), FVector(-1.f, 0.f, 0.f)) && ShooterProperty != nullptr))
	{
		return false;
	}
	ShooterProperty->SetObjectPropertyValue_InContainer(Params.GetStructMemory(), Owner);

	Weapon->ProcessEvent(TryFire, Params.GetStructMemory());

	bool bFired = false;
	for (TFieldIterator<FBoolProperty> It(TryFire); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_OutParm))
		{
			bFired = It->GetPropertyValue_InContainer(Params.GetStructMemory());
		}
	}
	TestTrue(TEXT("TryFire returns true"), bFired);
	// The bare test world does not always start play for actors spawned into it, so start it here: BeginPlay is what is under test.
	if (!Weapon->HasActorBegunPlay())
	{
		Weapon->DispatchBeginPlay();
	}
	TestTrue(TEXT("the weapon has begun play"), Weapon->HasActorBegunPlay());
	TestEqual(TEXT("BeginPlay registered the weapon with the owner's component"), Gun->GetRegisteredWeapon(), Weapon);
	APortal* Primary = Gun->GetPortal(EPortalGunSlot::Primary);
	if (!TestNotNull(TEXT("TryFire placed the primary portal"), Primary))
	{
		return false;
	}
	const FVector PrimaryLocation = Primary->GetActorLocation();
	TestNull(TEXT("and only the primary"), Gun->GetPortal(EPortalGunSlot::Secondary));

	// A shooter without the component cannot fire, and the primary portal stays where it was.
	AActor* Bare = TestWorld.World->SpawnActor<AActor>();
	ShooterProperty->SetObjectPropertyValue_InContainer(Params.GetStructMemory(), Bare);
	Weapon->ProcessEvent(TryFire, Params.GetStructMemory());
	for (TFieldIterator<FBoolProperty> It(TryFire); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_OutParm))
		{
			TestFalse(TEXT("TryFire is false without a component on the shooter"), It->GetPropertyValue_InContainer(Params.GetStructMemory()));
		}
	}
	TestEqual(TEXT("the primary portal was not replaced"), Gun->GetPortal(EPortalGunSlot::Primary), Primary);
	TestTrue(TEXT("and was not moved"), Primary->GetActorLocation().Equals(PrimaryLocation, 0.01f));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
