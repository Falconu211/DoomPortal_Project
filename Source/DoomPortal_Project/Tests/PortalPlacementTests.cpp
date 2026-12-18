#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Engine/EngineBaseTypes.h"
#include "Portal.h"
#include "Portal/PortalGun/PortalPlacement.h"

namespace PortalPlacementTests
{
	const FName PortalableTag(TEXT("Portalable"));
	const FVector2D DefaultSize(120.f, 200.f);
	constexpr float MaxRange = 10000.f;

	/** A throwaway game world with a physics scene. */
	class FTestWorld
	{
	public:
		FTestWorld()
		{
			const FName WorldName = MakeUniqueObjectName(nullptr, UWorld::StaticClass(), NAME_None, EUniqueObjectNameOptions::GloballyUnique);
			FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
			World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
			World->AddToRoot();
			Context.SetCurrentWorld(World);
			World->InitializeActorsForPlay(FURL());
		}

		~FTestWorld()
		{
			World->RemoveFromRoot();
			GEngine->DestroyWorldContext(World);
			World->DestroyWorld(false);
		}

		FTestWorld(const FTestWorld&) = delete;
		FTestWorld& operator=(const FTestWorld&) = delete;

		/** A solid box of the given size in cm, centred at Center. Static unless asked otherwise. */
		AStaticMeshActor* SpawnBox(const FVector& Center, const FVector& SizeCm, bool bTagged = true, EComponentMobility::Type Mobility = EComponentMobility::Static, bool bSimulate = false, const FQuat& Rotation = FQuat::Identity)
		{
			const FTransform Transform(Rotation, Center, SizeCm / 100.f);
			AStaticMeshActor* Actor = World->SpawnActorDeferred<AStaticMeshActor>(AStaticMeshActor::StaticClass(), Transform);
			UStaticMeshComponent* Mesh = Actor->GetStaticMeshComponent();
			Mesh->SetMobility(EComponentMobility::Movable);
			Mesh->SetStaticMesh(LoadCube());
			Mesh->SetMobility(Mobility);
			if (bTagged)
			{
				Actor->Tags.Add(PortalableTag);
			}
			if (bSimulate)
			{
				Mesh->SetSimulatePhysics(true);
			}
			Actor->FinishSpawning(Transform);
			return Actor;
		}

		/** A pawn whose only body is a static box. */
		APawn* SpawnPawnBox(const FVector& Center, const FVector& SizeCm)
		{
			const FTransform Transform(FQuat::Identity, Center, SizeCm / 100.f);
			APawn* Pawn = World->SpawnActorDeferred<APawn>(APawn::StaticClass(), Transform);
			UStaticMeshComponent* Mesh = NewObject<UStaticMeshComponent>(Pawn);
			Mesh->SetStaticMesh(LoadCube());
			Mesh->SetMobility(EComponentMobility::Static);
			Mesh->SetWorldTransform(Transform);
			Pawn->SetRootComponent(Mesh);
			Pawn->AddOwnedComponent(Mesh);
			Pawn->Tags.Add(PortalableTag);
			Pawn->FinishSpawning(Transform);
			Mesh->RegisterComponent();
			return Pawn;
		}

		APortal* SpawnPortal(const FTransform& Transform, const FVector2D& Size)
		{
			APortal* Portal = World->SpawnActorDeferred<APortal>(APortal::StaticClass(), Transform);
			Portal->PortalSize = Size;
			Portal->FinishSpawning(Transform);
			return Portal;
		}

		UWorld* World = nullptr;

	private:
		static UStaticMesh* LoadCube()
		{
			return LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		}
	};

	/** Reports the expected and the actual result by name, which TestEqual cannot do for an enum class. */
	void ExpectResult(FAutomationTestBase& Test, const TCHAR* What, EPortalPlacementResult Actual, EPortalPlacementResult Expected)
	{
		if (Actual != Expected)
		{
			Test.AddError(FString::Printf(TEXT("%s: expected %s, got %s"), What, LexToString(Expected), LexToString(Actual)));
		}
	}

	/** Evaluates a shot with the default portal size and no ignored actors. */
	EPortalPlacementResult Shoot(
		const FTestWorld& TestWorld,
		const FVector& Start,
		const FVector& Direction,
		FTransform& OutTransform,
		const APortal* Other = nullptr,
		const FVector& CameraUp = FVector::ZeroVector,
		TConstArrayView<const AActor*> Ignored = TConstArrayView<const AActor*>())
	{
		return FPortalPlacement::Evaluate(TestWorld.World, Start, Direction, MaxRange, DefaultSize, Ignored, Other, CameraUp, OutTransform);
	}

	/** Shoots from the +X side straight at the -X direction, at (Y, Z) of a wall whose surface is the plane X = 0. */
	EPortalPlacementResult ShootWall(const FTestWorld& TestWorld, float Y, float Z, FTransform& OutTransform, const APortal* Other = nullptr)
	{
		return Shoot(TestWorld, FVector(500.f, Y, Z), FVector(-1.f, 0.f, 0.f), OutTransform, Other);
	}

	/** A wall with its front surface on X = 0, centred on (0, Y, 500): 1000 wide, 1000 tall, 100 thick. */
	AStaticMeshActor* SpawnWall(FTestWorld& TestWorld, float Y, bool bTagged = true, EComponentMobility::Type Mobility = EComponentMobility::Static, bool bSimulate = false)
	{
		return TestWorld.SpawnBox(FVector(-50.f, Y, 500.f), FVector(100.f, 1000.f, 1000.f), bTagged, Mobility, bSimulate);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPortalPlacementWallTest, "DoomPortal.PortalGun.Placement.Wall", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FPortalPlacementWallTest::RunTest(const FString& Parameters)
{
	using namespace PortalPlacementTests;
	FTestWorld TestWorld;
	SpawnWall(TestWorld, 0.f);
	FTransform Transform;

	// Head-on shot: the portal sits 0.5cm off the wall, facing out, upright.
	ExpectResult(*this, TEXT("head-on shot places"), ShootWall(TestWorld, 0.f, 500.f, Transform), EPortalPlacementResult::Success);
	TestTrue(TEXT("location is the hit point plus the offset"), Transform.GetLocation().Equals(FVector(0.5f, 0.f, 500.f), 0.01f));
	TestTrue(TEXT("+X points out of the wall"), Transform.GetRotation().GetAxisX().Equals(FVector::ForwardVector, 0.001f));
	TestTrue(TEXT("+Z is the world up"), Transform.GetRotation().GetAxisZ().Equals(FVector::UpVector, 0.001f));
	TestTrue(TEXT("scale is one"), Transform.GetScale3D().Equals(FVector::OneVector));

	// Aimed from above at an angle: still upright on a wall.
	ExpectResult(*this, TEXT("angled shot places"), Shoot(TestWorld, FVector(500.f, 0.f, 800.f), FVector(-1.f, 0.f, -0.3f), Transform), EPortalPlacementResult::Success);
	TestTrue(TEXT("angled shot is still upright"), Transform.GetRotation().GetAxisZ().Equals(FVector::UpVector, 0.001f));
	TestTrue(TEXT("angled shot lands on the wall plane"), FMath::IsNearlyEqual(Transform.GetLocation().X, 0.5f, 0.01f));

	// Nothing to hit.
	ExpectResult(*this, TEXT("shot away from the wall misses"), Shoot(TestWorld, FVector(500.f, 0.f, 500.f), FVector(1.f, 0.f, 0.f), Transform), EPortalPlacementResult::NoHit);
	ExpectResult(*this, TEXT("a zero direction misses"), Shoot(TestWorld, FVector(500.f, 0.f, 500.f), FVector::ZeroVector, Transform), EPortalPlacementResult::NoHit);
	ExpectResult(*this, TEXT("out of range misses"), FPortalPlacement::Evaluate(TestWorld.World, FVector(500.f, 0.f, 500.f), FVector(-1.f, 0.f, 0.f), 100.f, DefaultSize, {}, nullptr, FVector::ZeroVector, Transform), EPortalPlacementResult::NoHit);

	// Starting inside the wall.
	ExpectResult(*this, TEXT("a shot from inside the wall is penetrating"), Shoot(TestWorld, FVector(-50.f, 0.f, 500.f), FVector(-1.f, 0.f, 0.f), Transform), EPortalPlacementResult::Penetrating);

	// A failed shot leaves the output alone.
	const FTransform Untouched(FQuat::Identity, FVector(1.f, 2.f, 3.f));
	Transform = Untouched;
	Shoot(TestWorld, FVector(500.f, 0.f, 500.f), FVector(1.f, 0.f, 0.f), Transform);
	TestTrue(TEXT("output is not written on failure"), Transform.Equals(Untouched));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPortalPlacementSurfaceKindTest, "DoomPortal.PortalGun.Placement.SurfaceKind", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FPortalPlacementSurfaceKindTest::RunTest(const FString& Parameters)
{
	using namespace PortalPlacementTests;
	FTestWorld TestWorld;
	FTransform Transform;
	constexpr float Spacing = 2000.f;

	// Each case gets its own wall, far from the others.
	SpawnWall(TestWorld, 0 * Spacing, /*bTagged=*/false);
	ExpectResult(*this, TEXT("untagged wall"), ShootWall(TestWorld, 0 * Spacing, 500.f, Transform), EPortalPlacementResult::NotPortalable);

	AStaticMeshActor* ComponentTagged = SpawnWall(TestWorld, 1 * Spacing, /*bTagged=*/false);
	ComponentTagged->GetStaticMeshComponent()->ComponentTags.Add(PortalableTag);
	ExpectResult(*this, TEXT("component tag is enough"), ShootWall(TestWorld, 1 * Spacing, 500.f, Transform), EPortalPlacementResult::Success);

	SpawnWall(TestWorld, 2 * Spacing);
	ExpectResult(*this, TEXT("actor tag is enough"), ShootWall(TestWorld, 2 * Spacing, 500.f, Transform), EPortalPlacementResult::Success);

	// An untagged thing in front of a tagged wall: the first thing hit decides.
	SpawnWall(TestWorld, 3 * Spacing);
	AStaticMeshActor* Blocker = TestWorld.SpawnBox(FVector(100.f, 3 * Spacing, 500.f), FVector(50.f, 400.f, 400.f), /*bTagged=*/false);
	ExpectResult(*this, TEXT("untagged object in front"), ShootWall(TestWorld, 3 * Spacing, 500.f, Transform), EPortalPlacementResult::NotPortalable);
	const AActor* Ignored[] = { Blocker };
	ExpectResult(*this, TEXT("an ignored object is passed through"), Shoot(TestWorld, FVector(500.f, 3 * Spacing, 500.f), FVector(-1.f, 0.f, 0.f), Transform, nullptr, FVector::ZeroVector, Ignored), EPortalPlacementResult::Success);

	// Things that move are never surfaces, tag or not.
	TestWorld.SpawnPawnBox(FVector(-50.f, 4 * Spacing, 500.f), FVector(100.f, 1000.f, 1000.f));
	ExpectResult(*this, TEXT("tagged pawn"), ShootWall(TestWorld, 4 * Spacing, 500.f, Transform), EPortalPlacementResult::NotPortalable);

	SpawnWall(TestWorld, 5 * Spacing, /*bTagged=*/true, EComponentMobility::Movable);
	ExpectResult(*this, TEXT("tagged movable mesh"), ShootWall(TestWorld, 5 * Spacing, 500.f, Transform), EPortalPlacementResult::NotPortalable);

	SpawnWall(TestWorld, 6 * Spacing, /*bTagged=*/true, EComponentMobility::Stationary);
	ExpectResult(*this, TEXT("tagged stationary mesh"), ShootWall(TestWorld, 6 * Spacing, 500.f, Transform), EPortalPlacementResult::NotPortalable);

	AStaticMeshActor* Simulating = SpawnWall(TestWorld, 7 * Spacing, /*bTagged=*/true, EComponentMobility::Movable, /*bSimulate=*/true);
	TestTrue(TEXT("the simulating box is simulating"), Simulating->GetStaticMeshComponent()->IsSimulatingPhysics());
	ExpectResult(*this, TEXT("tagged simulating mesh"), ShootWall(TestWorld, 7 * Spacing - 10.f, 500.f, Transform), EPortalPlacementResult::NotPortalable);

	TestFalse(TEXT("a null component is not a surface"), FPortalPlacement::IsPortalableSurface(nullptr));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPortalPlacementFitTest, "DoomPortal.PortalGun.Placement.Fit", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FPortalPlacementFitTest::RunTest(const FString& Parameters)
{
	using namespace PortalPlacementTests;
	FTestWorld TestWorld;
	FTransform Transform;
	constexpr float Spacing = 2000.f;

	// Wall 0: plain, to show where the edges are (it spans Y -500..500).
	SpawnWall(TestWorld, 0 * Spacing);
	ExpectResult(*this, TEXT("centre of the wall"), ShootWall(TestWorld, 0 * Spacing, 500.f, Transform), EPortalPlacementResult::Success);
	ExpectResult(*this, TEXT("just inside the side edge"), ShootWall(TestWorld, 0 * Spacing + 430.f, 500.f, Transform), EPortalPlacementResult::Success);
	ExpectResult(*this, TEXT("opening hangs past the side edge"), ShootWall(TestWorld, 0 * Spacing + 460.f, 500.f, Transform), EPortalPlacementResult::DoesNotFit);
	ExpectResult(*this, TEXT("opening hangs past the top edge"), ShootWall(TestWorld, 0 * Spacing, 950.f, Transform), EPortalPlacementResult::DoesNotFit);
	ExpectResult(*this, TEXT("opening hangs past the bottom edge"), ShootWall(TestWorld, 0 * Spacing, 50.f, Transform), EPortalPlacementResult::DoesNotFit);

	// A face smaller than the opening.
	TestWorld.SpawnBox(FVector(-50.f, 1 * Spacing, 500.f), FVector(100.f, 100.f, 1000.f));
	ExpectResult(*this, TEXT("face narrower than the opening"), ShootWall(TestWorld, 1 * Spacing, 500.f, Transform), EPortalPlacementResult::DoesNotFit);

	// Inside corner: a thick wall juts out from the main wall, 50cm to the right of the aim.
	SpawnWall(TestWorld, 2 * Spacing);
	TestWorld.SpawnBox(FVector(250.f, 2 * Spacing + 100.f, 500.f), FVector(500.f, 100.f, 1000.f));
	ExpectResult(*this, TEXT("opening reaches into a corner"), ShootWall(TestWorld, 2 * Spacing, 500.f, Transform), EPortalPlacementResult::DoesNotFit);
	ExpectResult(*this, TEXT("opening clear of the corner"), ShootWall(TestWorld, 2 * Spacing - 100.f, 500.f, Transform), EPortalPlacementResult::Success);

	// Step: a low ledge on the face, 10cm proud, covering part of the opening.
	SpawnWall(TestWorld, 3 * Spacing);
	TestWorld.SpawnBox(FVector(5.f, 3 * Spacing + 45.f, 500.f), FVector(10.f, 90.f, 1000.f));
	ExpectResult(*this, TEXT("opening over a step"), ShootWall(TestWorld, 3 * Spacing, 500.f, Transform), EPortalPlacementResult::DoesNotFit);

	// A thin pillar that falls between the probe points is caught by the clearance box.
	SpawnWall(TestWorld, 4 * Spacing);
	TestWorld.SpawnBox(FVector(5.f, 4 * Spacing + 10.f, 500.f), FVector(10.f, 4.f, 1000.f));
	ExpectResult(*this, TEXT("opening over a thin pillar"), ShootWall(TestWorld, 4 * Spacing, 500.f, Transform), EPortalPlacementResult::DoesNotFit);

	// Something standing in front but clear of the opening does not matter.
	SpawnWall(TestWorld, 5 * Spacing);
	TestWorld.SpawnBox(FVector(10.f, 5 * Spacing + 300.f, 500.f), FVector(20.f, 100.f, 1000.f));
	ExpectResult(*this, TEXT("object beside the opening"), ShootWall(TestWorld, 5 * Spacing, 500.f, Transform), EPortalPlacementResult::Success);

	// A ridge in the surface.
	TestWorld.SpawnBox(FVector(-50.f, 6 * Spacing - 300.f, 500.f), FVector(100.f, 600.f, 1000.f));
	// The right half's face is 5cm proud of the left half's, so a ridge runs through the opening.
	TestWorld.SpawnBox(FVector(-45.f, 6 * Spacing + 300.f, 500.f), FVector(100.f, 600.f, 1000.f));
	ExpectResult(*this, TEXT("opening across a ridge"), ShootWall(TestWorld, 6 * Spacing, 500.f, Transform), EPortalPlacementResult::DoesNotFit);

	// The probe checks on their own: all three stay below the clearance box (2cm), so only the probes can reject them. A ledge covers the right of the aim.
	SpawnWall(TestWorld, 7 * Spacing);
	TestWorld.SpawnBox(FVector(0.75f, 7 * Spacing + 30.f, 500.f), FVector(1.5f, 60.f, 1000.f));
	ExpectResult(*this, TEXT("face 1.5cm proud (plane tolerance)"), ShootWall(TestWorld, 7 * Spacing - 10.f, 500.f, Transform), EPortalPlacementResult::DoesNotFit);

	SpawnWall(TestWorld, 8 * Spacing);
	TestWorld.SpawnBox(FVector(0.25f, 8 * Spacing + 30.f, 500.f), FVector(0.5f, 60.f, 1000.f));
	ExpectResult(*this, TEXT("face 0.5cm proud is within tolerance"), ShootWall(TestWorld, 8 * Spacing - 10.f, 500.f, Transform), EPortalPlacementResult::Success);

	SpawnWall(TestWorld, 9 * Spacing);
	TestWorld.SpawnBox(FVector(0.f, 9 * Spacing, 500.f), FVector(1.f, 6.f, 1000.f), true, EComponentMobility::Static, false, FQuat(FVector::UpVector, FMath::DegreesToRadians(10.f)));
	ExpectResult(*this, TEXT("slanted plate (normal tolerance)"), ShootWall(TestWorld, 9 * Spacing, 500.f, Transform), EPortalPlacementResult::DoesNotFit);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPortalPlacementFloorCeilingTest, "DoomPortal.PortalGun.Placement.FloorCeiling", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FPortalPlacementFloorCeilingTest::RunTest(const FString& Parameters)
{
	using namespace PortalPlacementTests;
	FTestWorld TestWorld;
	FTransform Transform;

	// Floor: top surface at Z = 0. Ceiling: underside at Z = 600.
	TestWorld.SpawnBox(FVector(0.f, 0.f, -50.f), FVector(2000.f, 2000.f, 100.f));
	TestWorld.SpawnBox(FVector(0.f, 0.f, 650.f), FVector(2000.f, 2000.f, 100.f));

	// Looking down at an angle: the portal's up is the way the camera faces.
	ExpectResult(*this, TEXT("floor, angled shot"), Shoot(TestWorld, FVector(-300.f, 0.f, 300.f), FVector(1.f, 0.f, -1.f), Transform), EPortalPlacementResult::Success);
	TestTrue(TEXT("floor: +X points up out of the floor"), Transform.GetRotation().GetAxisX().Equals(FVector::UpVector, 0.001f));
	TestTrue(TEXT("floor: +Z points the way the camera faces"), Transform.GetRotation().GetAxisZ().Equals(FVector::ForwardVector, 0.001f));
	TestTrue(TEXT("floor: location is on the floor plus the offset"), FMath::IsNearlyEqual(Transform.GetLocation().Z, 0.5f, 0.01f));

	// Looking straight down: the camera's up takes over.
	ExpectResult(*this, TEXT("floor, straight down"), Shoot(TestWorld, FVector(0.f, 0.f, 300.f), FVector(0.f, 0.f, -1.f), Transform, nullptr, FVector(0.f, 1.f, 0.f)), EPortalPlacementResult::Success);
	TestTrue(TEXT("floor, straight down: +Z is the camera's up"), Transform.GetRotation().GetAxisZ().Equals(FVector(0.f, 1.f, 0.f), 0.001f));

	// Straight down with no usable camera up: the world's +X.
	ExpectResult(*this, TEXT("floor, straight down, no camera up"), Shoot(TestWorld, FVector(0.f, 0.f, 300.f), FVector(0.f, 0.f, -1.f), Transform), EPortalPlacementResult::Success);
	TestTrue(TEXT("floor, no camera up: +Z falls back to world +X"), Transform.GetRotation().GetAxisZ().Equals(FVector::ForwardVector, 0.001f));

	// Ceiling.
	ExpectResult(*this, TEXT("ceiling, angled shot"), Shoot(TestWorld, FVector(-300.f, 0.f, 300.f), FVector(1.f, 0.f, 1.f), Transform), EPortalPlacementResult::Success);
	TestTrue(TEXT("ceiling: +X points down out of the ceiling"), Transform.GetRotation().GetAxisX().Equals(-FVector::UpVector, 0.001f));
	TestTrue(TEXT("ceiling: +Z points the way the camera faces"), Transform.GetRotation().GetAxisZ().Equals(FVector::ForwardVector, 0.001f));
	TestTrue(TEXT("ceiling: location is under the ceiling by the offset"), FMath::IsNearlyEqual(Transform.GetLocation().Z, 599.5f, 0.01f));

	// The frame is right-handed for any shot (no mirrored portal).
	const FQuat Rotation = Transform.GetRotation();
	TestTrue(TEXT("axes are right-handed"), FVector::CrossProduct(Rotation.GetAxisX(), Rotation.GetAxisY()).Equals(Rotation.GetAxisZ(), 0.001f));
	TestTrue(TEXT("+X and +Z are perpendicular"), FMath::IsNearlyZero(FVector::DotProduct(Rotation.GetAxisX(), Rotation.GetAxisZ()), 0.001f));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPortalPlacementOtherPortalTest, "DoomPortal.PortalGun.Placement.OtherPortal", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FPortalPlacementOtherPortalTest::RunTest(const FString& Parameters)
{
	using namespace PortalPlacementTests;
	FTestWorld TestWorld;
	SpawnWall(TestWorld, 0.f);
	FTransform Transform;

	// Another portal already on the wall at Y = 0 (120 wide).
	APortal* Other = TestWorld.SpawnPortal(FTransform(FQuat::Identity, FVector(0.5f, 0.f, 500.f)), DefaultSize);
	if (!TestNotNull(TEXT("the other portal spawned"), Other))
	{
		return false;
	}
	ExpectResult(*this, TEXT("opening exactly on the other"), ShootWall(TestWorld, 0.f, 500.f, Transform, Other), EPortalPlacementResult::OverlapsPortal);
	ExpectResult(*this, TEXT("opening half over the other"), ShootWall(TestWorld, 80.f, 500.f, Transform, Other), EPortalPlacementResult::OverlapsPortal);
	ExpectResult(*this, TEXT("opening touching the other's edge"), ShootWall(TestWorld, 120.f, 500.f, Transform, Other), EPortalPlacementResult::Success);
	ExpectResult(*this, TEXT("opening clear of the other"), ShootWall(TestWorld, 200.f, 500.f, Transform, Other), EPortalPlacementResult::Success);
	ExpectResult(*this, TEXT("opening above the other, overlapping in height"), ShootWall(TestWorld, 0.f, 650.f, Transform, Other), EPortalPlacementResult::OverlapsPortal);
	ExpectResult(*this, TEXT("no other portal: the same spot is fine"), ShootWall(TestWorld, 0.f, 500.f, Transform, nullptr), EPortalPlacementResult::Success);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPortalPlacementBoxOverlapTest, "DoomPortal.PortalGun.Placement.BoxOverlap", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FPortalPlacementBoxOverlapTest::RunTest(const FString& Parameters)
{
	const FVector Half(2.f, 60.f, 100.f);
	const FTransform Origin(FQuat::Identity, FVector::ZeroVector);
	const auto Overlap = [&](const FTransform& Other, const FVector& OtherHalf)
	{
		return FPortalPlacement::OrientedBoxesOverlap(Origin, Half, Other, OtherHalf);
	};

	TestFalse(TEXT("far apart"), Overlap(FTransform(FQuat::Identity, FVector(0.f, 500.f, 0.f)), Half));
	TestFalse(TEXT("side by side, small gap"), Overlap(FTransform(FQuat::Identity, FVector(0.f, 121.f, 0.f)), Half));
	TestFalse(TEXT("side by side, touching"), Overlap(FTransform(FQuat::Identity, FVector(0.f, 120.f, 0.f)), Half));
	TestTrue(TEXT("side by side, overlapping"), Overlap(FTransform(FQuat::Identity, FVector(0.f, 119.f, 0.f)), Half));
	TestTrue(TEXT("identical"), Overlap(Origin, Half));
	TestFalse(TEXT("stacked in front, clear"), Overlap(FTransform(FQuat::Identity, FVector(5.f, 0.f, 0.f)), Half));
	TestTrue(TEXT("stacked in front, overlapping"), Overlap(FTransform(FQuat::Identity, FVector(3.f, 0.f, 0.f)), Half));

	// Perpendicular: B is turned 90 degrees about Z, so it stands across A like a wall meeting a floor.
	const FQuat Turned(FVector::UpVector, UE_HALF_PI);
	TestTrue(TEXT("perpendicular, crossing"), Overlap(FTransform(Turned, FVector(0.f, 0.f, 0.f)), Half));
	TestTrue(TEXT("perpendicular, meeting at the edge, overlapping"), Overlap(FTransform(Turned, FVector(0.f, 61.f, 0.f)), Half));
	TestFalse(TEXT("perpendicular, face touching A's edge"), Overlap(FTransform(Turned, FVector(0.f, 62.f, 0.f)), Half));
	TestFalse(TEXT("perpendicular, clear"), Overlap(FTransform(Turned, FVector(0.f, 100.f, 0.f)), Half));

	// Tilted 45 degrees: the boxes are separated along the face axis of the upright one.
	const FQuat Tilted(FVector::UpVector, UE_PI / 4.f);
	const FVector Cube(10.f, 10.f, 10.f);
	TestFalse(TEXT("tilted cubes, apart along a face axis"), FPortalPlacement::OrientedBoxesOverlap(FTransform(FQuat::Identity), Cube, FTransform(Tilted, FVector(25.f, 0.f, 0.f)), Cube));
	TestTrue(TEXT("tilted cubes, overlapping along a face axis"), FPortalPlacement::OrientedBoxesOverlap(FTransform(FQuat::Identity), Cube, FTransform(Tilted, FVector(22.f, 0.f, 0.f)), Cube));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
