#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "EngineUtils.h"
#include "PortalTestWorld.h"
#include "Portal/PortalGun/PortalGunComponent.h"

namespace PortalGunComponentTests
{
	using namespace PortalTestWorld;

	int32 CountPortals(const UWorld* World)
	{
		int32 Count = 0;
		for (TActorIterator<APortal> It(World); It; ++It)
		{
			++Count;
		}
		return Count;
	}

	/** Fires from the +X side at the wall (surface X = 0) at height 500. */
	bool FireAtWall(UPortalGunComponent* Gun, EPortalGunSlot Slot, float Y)
	{
		return Gun->FirePortal(Slot, FVector(500.f, Y, 500.f), FVector(-1.f, 0.f, 0.f));
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPortalGunComponentFireTest, "DoomPortal.PortalGun.Component.Fire", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FPortalGunComponentFireTest::RunTest(const FString& Parameters)
{
	using namespace PortalGunComponentTests;
	FTestWorld TestWorld;
	TestWorld.BeginPlay();
	TestWorld.SpawnBox(FVector(-50.f, 0.f, 500.f), FVector(100.f, 2000.f, 1000.f));
	TestWorld.SpawnBox(FVector(-50.f, 5000.f, 500.f), FVector(100.f, 1000.f, 1000.f), /*bTagged=*/false);

	AActor* Owner = TestWorld.World->SpawnActor<AActor>();
	UPortalGunComponent* Gun = NewObject<UPortalGunComponent>(Owner);
	Gun->RegisterComponent();
	if (!TestNotNull(TEXT("the default PortalClass is found"), Gun->PortalClass.Get()))
	{
		return false;
	}

	TestNull(TEXT("no portal before the first shot"), Gun->GetPortal(EPortalGunSlot::Primary));

	// First shot: one portal, not linked to anything.
	TestTrue(TEXT("first shot places"), FireAtWall(Gun, EPortalGunSlot::Primary, -300.f));
	APortal* First = Gun->GetPortal(EPortalGunSlot::Primary);
	if (!TestNotNull(TEXT("primary exists"), First))
	{
		return false;
	}
	TestNull(TEXT("secondary does not exist yet"), Gun->GetPortal(EPortalGunSlot::Secondary));
	TestNull(TEXT("a lone portal is not linked"), First->GetLinkedPortal());
	TestEqual(TEXT("one portal in the world"), CountPortals(TestWorld.World), 1);

	// Second shot: the pair is linked both ways.
	TestTrue(TEXT("second shot places"), FireAtWall(Gun, EPortalGunSlot::Secondary, 300.f));
	APortal* Second = Gun->GetPortal(EPortalGunSlot::Secondary);
	if (!TestNotNull(TEXT("secondary exists"), Second))
	{
		return false;
	}
	TestTrue(TEXT("primary links to secondary"), First->GetLinkedPortal() == Second);
	TestTrue(TEXT("secondary links to primary"), Second->GetLinkedPortal() == First);
	TestEqual(TEXT("two portals in the world"), CountPortals(TestWorld.World), 2);
	TestTrue(TEXT("the two slots have different colours"), First->PortalColor != Second->PortalColor);

	// Firing a slot again moves its portal; the count stays two.
	TestTrue(TEXT("firing the primary again places"), FireAtWall(Gun, EPortalGunSlot::Primary, -600.f));
	TestTrue(TEXT("the same primary portal moved"), Gun->GetPortal(EPortalGunSlot::Primary) == First);
	TestTrue(TEXT("it moved to the new spot"), FMath::IsNearlyEqual(First->GetActorLocation().Y, -600.f, 0.01f));
	TestEqual(TEXT("still two portals"), CountPortals(TestWorld.World), 2);
	TestTrue(TEXT("still linked"), First->GetLinkedPortal() == Second && Second->GetLinkedPortal() == First);

	// Shots that cannot be placed change nothing.
	const FVector FirstLocation = First->GetActorLocation();
	const FVector SecondLocation = Second->GetActorLocation();
	TestFalse(TEXT("a miss fails"), Gun->FirePortal(EPortalGunSlot::Primary, FVector(500.f, 0.f, 500.f), FVector(1.f, 0.f, 0.f)));
	TestFalse(TEXT("an untagged wall fails"), Gun->FirePortal(EPortalGunSlot::Primary, FVector(500.f, 5000.f, 500.f), FVector(-1.f, 0.f, 0.f)));
	TestFalse(TEXT("a spot overlapping the other portal fails"), FireAtWall(Gun, EPortalGunSlot::Primary, 320.f));
	TestFalse(TEXT("a zero direction fails"), Gun->FirePortal(EPortalGunSlot::Secondary, FVector(500.f, 0.f, 500.f), FVector::ZeroVector));
	TestTrue(TEXT("the primary did not move"), First->GetActorLocation().Equals(FirstLocation, 0.01f));
	TestTrue(TEXT("the secondary did not move"), Second->GetActorLocation().Equals(SecondLocation, 0.01f));
	TestEqual(TEXT("still two portals after the failures"), CountPortals(TestWorld.World), 2);

	// A portal destroyed from outside reads as absent and is replaced by the next shot.
	Second->Destroy();
	TestNull(TEXT("a destroyed portal reads as null"), Gun->GetPortal(EPortalGunSlot::Secondary));
	TestTrue(TEXT("the slot is filled again by the next shot"), FireAtWall(Gun, EPortalGunSlot::Secondary, 300.f));
	TestNotNull(TEXT("secondary exists again"), Gun->GetPortal(EPortalGunSlot::Secondary));
	TestTrue(TEXT("and is linked to the primary"), First->GetLinkedPortal() == Gun->GetPortal(EPortalGunSlot::Secondary));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
