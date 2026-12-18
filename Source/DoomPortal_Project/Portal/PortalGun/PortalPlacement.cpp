#include "Portal/PortalGun/PortalPlacement.h"

#include "DoomPortal_Project.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/EngineTypes.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Portal.h"
#include "CollisionQueryParams.h"
#include "WorldCollision.h"

namespace
{
	/** Shorter than this, a projected direction is too unreliable to orient the portal with. */
	constexpr float MinProjectedLength = 0.1f;

	/** Surfaces whose normal is this close to vertical are floors and ceilings; the rest are walls. */
	constexpr float FloorCeilingThreshold = 0.9f;

	/** Two boxes whose gap on an axis is within this many cm only touch; they do not overlap. */
	constexpr float TouchTolerance = 0.01f;

	/** Upper bound on probes along one side of the opening, so a tiny GridSpacing cannot flood the physics scene. */
	constexpr int32 MaxProbesPerAxis = 64;

	FCollisionQueryParams MakeQueryParams(TConstArrayView<const AActor*> IgnoredActors)
	{
		FCollisionQueryParams Params(SCENE_QUERY_STAT(PortalPlacement), false);
		for (const AActor* Actor : IgnoredActors)
		{
			if (Actor != nullptr)
			{
				Params.AddIgnoredActor(Actor);
			}
		}
		return Params;
	}

	/** The part of Vector that lies in the plane whose normal is PlaneNormal. Not normalised. */
	FVector ProjectOntoPlane(const FVector& Vector, const FVector& PlaneNormal)
	{
		return Vector - PlaneNormal * FVector::DotProduct(Vector, PlaneNormal);
	}

	/** Whether every fit probe across the opening lands on the same flat portalable surface as the aimed point. */
	bool OpeningFitsSurface(
		const UWorld* World,
		const FVector& SurfacePoint,
		const FQuat& Rotation,
		const FVector2D& PortalSize,
		const FCollisionQueryParams& QueryParams,
		const FPortalPlacementSettings& Settings)
	{
		const FVector Normal = Rotation.GetAxisX();
		const FVector Right = Rotation.GetAxisY();
		const FVector Up = Rotation.GetAxisZ();
		const float MinDot = FMath::Cos(FMath::DegreesToRadians(Settings.FitNormalToleranceDegrees));

		const float Spacing = FMath::Max(Settings.GridSpacing, 1.f);
		const int32 CountX = FMath::Clamp(FMath::CeilToInt(PortalSize.X / Spacing) + 1, 2, MaxProbesPerAxis);
		const int32 CountY = FMath::Clamp(FMath::CeilToInt(PortalSize.Y / Spacing) + 1, 2, MaxProbesPerAxis);

		for (int32 IndexY = 0; IndexY < CountY; ++IndexY)
		{
			const float Z = FMath::Lerp(-PortalSize.Y * 0.5f, PortalSize.Y * 0.5f, static_cast<float>(IndexY) / (CountY - 1));
			for (int32 IndexX = 0; IndexX < CountX; ++IndexX)
			{
				const float Y = FMath::Lerp(-PortalSize.X * 0.5f, PortalSize.X * 0.5f, static_cast<float>(IndexX) / (CountX - 1));
				const FVector OnPlane = SurfacePoint + Right * Y + Up * Z;

				FHitResult Hit;
				const bool bHit = World->LineTraceSingleByChannel(
					Hit, OnPlane + Normal * Settings.Probe, OnPlane - Normal * Settings.Probe, ECC_Visibility, QueryParams);
				if (!bHit || Hit.bStartPenetrating)
				{
					return false;
				}
				if (!FPortalPlacement::IsPortalableSurface(Hit.GetComponent(), Settings))
				{
					return false;
				}
				if (FVector::DotProduct(Hit.ImpactNormal.GetSafeNormal(), Normal) < MinDot)
				{
					return false;
				}
				if (FMath::Abs(FVector::DotProduct(Hit.ImpactPoint - SurfacePoint, Normal)) > Settings.FitPlaneTolerance)
				{
					return false;
				}
			}
		}
		return true;
	}

	/** Whether any static object stands in the space just in front of the opening (steps, pillars that fall between probes). */
	bool FrontIsBlocked(
		const UWorld* World,
		const FVector& SurfacePoint,
		const FQuat& Rotation,
		const FVector2D& PortalSize,
		const FCollisionQueryParams& QueryParams,
		const FPortalPlacementSettings& Settings)
	{
		const float HalfDepth = (Settings.FrontClearanceFar - Settings.FrontClearanceNear) * 0.5f;
		const FVector Center = SurfacePoint + Rotation.GetAxisX() * (Settings.FrontClearanceNear + HalfDepth);
		const FVector HalfExtent(
			HalfDepth,
			FMath::Max(PortalSize.X * 0.5f - Settings.FrontClearanceShrink, 0.f),
			FMath::Max(PortalSize.Y * 0.5f - Settings.FrontClearanceShrink, 0.f));

		return World->OverlapAnyTestByObjectType(
			Center, Rotation, FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionShape::MakeBox(HalfExtent), QueryParams);
	}
}

const TCHAR* LexToString(EPortalPlacementResult Result)
{
	switch (Result)
	{
	case EPortalPlacementResult::Success: return TEXT("Success");
	case EPortalPlacementResult::NoHit: return TEXT("NoHit");
	case EPortalPlacementResult::NotPortalable: return TEXT("NotPortalable");
	case EPortalPlacementResult::Penetrating: return TEXT("Penetrating");
	case EPortalPlacementResult::DoesNotFit: return TEXT("DoesNotFit");
	case EPortalPlacementResult::OverlapsPortal: return TEXT("OverlapsPortal");
	}
	return TEXT("Unknown");
}

EPortalPlacementResult FPortalPlacement::Evaluate(
	const UWorld* World,
	const FVector& Start,
	const FVector& Direction,
	float MaxRange,
	const FVector2D& PortalSize,
	TConstArrayView<const AActor*> IgnoredActors,
	const APortal* OtherPortal,
	const FVector& CameraUp,
	FTransform& OutTransform,
	const FPortalPlacementSettings& Settings)
{
	const FVector ViewDirection = Direction.GetSafeNormal();
	if (World == nullptr || ViewDirection.IsNearlyZero() || MaxRange <= 0.f)
	{
		return EPortalPlacementResult::NoHit;
	}

	// 1. Sight line. Nothing past the first thing hit is considered.
	// The other portal never blocks: its frame is solid to the world while it is in use, and it is compared by shape below.
	TArray<const AActor*, TInlineAllocator<4>> AllIgnored(IgnoredActors);
	AllIgnored.Add(OtherPortal);
	const FCollisionQueryParams QueryParams = MakeQueryParams(AllIgnored);
	FHitResult Hit;
	const bool bHit = World->LineTraceSingleByChannel(Hit, Start, Start + ViewDirection * MaxRange, ECC_Visibility, QueryParams);
	if (!bHit)
	{
		return EPortalPlacementResult::NoHit;
	}
	if (Hit.bStartPenetrating)
	{
		return EPortalPlacementResult::Penetrating;
	}

	// 2. Surface kind.
	if (!IsPortalableSurface(Hit.GetComponent(), Settings))
	{
		return EPortalPlacementResult::NotPortalable;
	}

	// 3. Orientation and position.
	const FVector Normal = Hit.ImpactNormal.GetSafeNormal();
	const FQuat Rotation = MakeOrientation(Normal, ViewDirection, CameraUp);
	const FVector SurfacePoint = Hit.ImpactPoint;

	// 4. Overhang and overlap.
	if (!OpeningFitsSurface(World, SurfacePoint, Rotation, PortalSize, QueryParams, Settings)
		|| FrontIsBlocked(World, SurfacePoint, Rotation, PortalSize, QueryParams, Settings))
	{
		return EPortalPlacementResult::DoesNotFit;
	}

	const FTransform Placed(Rotation, SurfacePoint + Normal * Settings.PlacementOffset);
	if (OtherPortal != nullptr)
	{
		const FVector NewExtent(Settings.PortalThickness * 0.5f, PortalSize.X * 0.5f, PortalSize.Y * 0.5f);
		const FVector OtherExtent(Settings.PortalThickness * 0.5f, OtherPortal->PortalSize.X * 0.5f, OtherPortal->PortalSize.Y * 0.5f);
		const FTransform OtherTransform(OtherPortal->GetActorQuat(), OtherPortal->GetActorLocation());
		if (OrientedBoxesOverlap(Placed, NewExtent, OtherTransform, OtherExtent))
		{
			return EPortalPlacementResult::OverlapsPortal;
		}
	}

	OutTransform = Placed;
	return EPortalPlacementResult::Success;
}

bool FPortalPlacement::IsPortalableSurface(const UPrimitiveComponent* Component, const FPortalPlacementSettings& Settings)
{
	if (Component == nullptr)
	{
		return false;
	}
	const AActor* Owner = Component->GetOwner();
	const bool bTagged = Component->ComponentHasTag(Settings.PortalableTag) || (Owner != nullptr && Owner->ActorHasTag(Settings.PortalableTag));
	if (!bTagged)
	{
		return false;
	}
	if (Owner != nullptr && Owner->IsA<APawn>())
	{
		return false;
	}
	return !Component->IsSimulatingPhysics() && Component->Mobility == EComponentMobility::Static;
}

FQuat FPortalPlacement::MakeOrientation(const FVector& InSurfaceNormal, const FVector& ViewDirection, const FVector& CameraUp)
{
	const FVector SurfaceNormal = InSurfaceNormal.GetSafeNormal();
	FVector Up;
	if (FMath::Abs(SurfaceNormal.Z) < FloorCeilingThreshold)
	{
		// Wall: the world's up, flattened onto the wall.
		Up = ProjectOntoPlane(FVector::UpVector, SurfaceNormal).GetSafeNormal();
	}
	else
	{
		// Floor or ceiling: the way the camera faces, then the camera's up, then a fixed axis.
		const FVector Candidates[] = { ViewDirection, CameraUp, FVector::ForwardVector };
		Up = FVector::ZeroVector;
		for (const FVector& Candidate : Candidates)
		{
			const FVector Projected = ProjectOntoPlane(Candidate, SurfaceNormal);
			if (Projected.Size() >= MinProjectedLength)
			{
				Up = Projected.GetSafeNormal();
				break;
			}
		}
		// The last candidate is a fixed axis, and a floor or ceiling normal is within 26 degrees of vertical,
		// so its projection is never shorter than MinProjectedLength: Up is always set by here.
	}
	return FRotationMatrix::MakeFromXZ(SurfaceNormal, Up).ToQuat();
}

bool FPortalPlacement::OrientedBoxesOverlap(const FTransform& A, const FVector& HalfExtentA, const FTransform& B, const FVector& HalfExtentB)
{
	const FVector AxesA[3] = { A.GetRotation().GetAxisX(), A.GetRotation().GetAxisY(), A.GetRotation().GetAxisZ() };
	const FVector AxesB[3] = { B.GetRotation().GetAxisX(), B.GetRotation().GetAxisY(), B.GetRotation().GetAxisZ() };
	const double ExtentA[3] = { HalfExtentA.X, HalfExtentA.Y, HalfExtentA.Z };
	const double ExtentB[3] = { HalfExtentB.X, HalfExtentB.Y, HalfExtentB.Z };
	const FVector Offset = B.GetLocation() - A.GetLocation();

	// A box's radius along an axis is the sum of each of its half extents projected onto that axis.
	const auto IsSeparatedOn = [&](const FVector& Axis)
	{
		const double Length = Axis.Size();
		if (Length < UE_KINDA_SMALL_NUMBER)
		{
			// Parallel edges give a zero cross product; the face axes already cover that case.
			return false;
		}
		const FVector Unit = Axis / Length;
		double RadiusA = 0.0;
		double RadiusB = 0.0;
		for (int32 Index = 0; Index < 3; ++Index)
		{
			RadiusA += ExtentA[Index] * FMath::Abs(FVector::DotProduct(AxesA[Index], Unit));
			RadiusB += ExtentB[Index] * FMath::Abs(FVector::DotProduct(AxesB[Index], Unit));
		}
		return FMath::Abs(FVector::DotProduct(Offset, Unit)) >= RadiusA + RadiusB - TouchTolerance;
	};

	for (int32 Index = 0; Index < 3; ++Index)
	{
		if (IsSeparatedOn(AxesA[Index]) || IsSeparatedOn(AxesB[Index]))
		{
			return false;
		}
	}
	for (int32 IndexA = 0; IndexA < 3; ++IndexA)
	{
		for (int32 IndexB = 0; IndexB < 3; ++IndexB)
		{
			if (IsSeparatedOn(FVector::CrossProduct(AxesA[IndexA], AxesB[IndexB])))
			{
				return false;
			}
		}
	}
	return true;
}
