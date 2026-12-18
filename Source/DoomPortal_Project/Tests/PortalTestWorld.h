#pragma once

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/EngineBaseTypes.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Portal.h"

namespace PortalTestWorld
{
	const FName PortalableTag(TEXT("Portalable"));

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

		/** Starts play, so actors spawned from now on run BeginPlay. */
		void BeginPlay()
		{
			World->BeginPlay();
		}

		UWorld* World = nullptr;

	private:
		static UStaticMesh* LoadCube()
		{
			return LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		}
	};
}

#endif // WITH_DEV_AUTOMATION_TESTS
