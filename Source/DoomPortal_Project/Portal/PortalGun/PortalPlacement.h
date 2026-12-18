#pragma once

#include "CoreMinimal.h"

class AActor;
class APortal;
class UPrimitiveComponent;
class UWorld;

/** Result of FPortalPlacement::Evaluate: success, or the first reason the portal cannot be placed. */
enum class EPortalPlacementResult : uint8
{
	Success,
	/** The sight line hit nothing within range, the direction was zero, or there was no world. */
	NoHit,
	/** The first thing hit is not a portalable surface. */
	NotPortalable,
	/** The sight line started inside geometry. */
	Penetrating,
	/** The opening would hang over an edge, a corner, a step, or something standing in front of the surface. */
	DoesNotFit,
	/** The opening would overlap the other portal's opening. */
	OverlapsPortal,
};

const TCHAR* LexToString(EPortalPlacementResult Result);

/** Tunable values of the placement check. The defaults are the ones the portal gun uses. */
struct FPortalPlacementSettings
{
	/** Tag (on the component or its actor) that marks a surface a portal may be placed on. */
	FName PortalableTag = TEXT("Portalable");

	/** How far in front of the surface the portal sits, in cm (prevents z-fighting). */
	float PlacementOffset = 0.5f;

	/** Each fit probe runs from this far in front of the surface to this far behind it, in cm. */
	float Probe = 5.f;

	/** Largest distance between neighbouring probe points across the opening, in cm. */
	float GridSpacing = 20.f;

	/** A probe's surface normal may differ from the aimed surface's by this many degrees. */
	float FitNormalToleranceDegrees = 3.f;

	/** A probe's hit point may be this far from the aimed surface's plane, in cm. */
	float FitPlaneTolerance = 1.f;

	/** The clearance box in front of the opening spans this distance range from the surface, in cm. */
	float FrontClearanceNear = 2.f;
	float FrontClearanceFar = 20.f;

	/** The clearance box is this much smaller than the opening on each side, in cm. */
	float FrontClearanceShrink = 1.f;

	/** Thickness of the box standing in for the other portal's opening, in cm. */
	float PortalThickness = 4.f;
};

/**
 * Decides whether, and where, a portal can be placed by a shot. Stateless: it knows nothing of the gun or the player.
 * Placement is never corrected; a position that does not fit is a failure.
 */
struct FPortalPlacement
{
	/**
	 * @param Start,Direction     Sight line (Direction need not be normalised).
	 * @param MaxRange            Length of the sight line in cm.
	 * @param PortalSize          Opening size (width, height) in cm.
	 * @param IgnoredActors       Actors every query here passes through (the shooter and the gun's portals).
	 * @param OtherPortal         The portal the new opening must not overlap, or nullptr. Never the one being moved. It is ignored by the queries too.
	 * @param CameraUp            Up of the shooter's camera. Orients a portal on a floor or ceiling when the shooter looks along the normal. May be zero.
	 * @param OutTransform        The portal's transform (+X out of the surface, scale one). Written only on Success.
	 */
	static EPortalPlacementResult Evaluate(
		const UWorld* World,
		const FVector& Start,
		const FVector& Direction,
		float MaxRange,
		const FVector2D& PortalSize,
		TConstArrayView<const AActor*> IgnoredActors,
		const APortal* OtherPortal,
		const FVector& CameraUp,
		FTransform& OutTransform,
		const FPortalPlacementSettings& Settings = FPortalPlacementSettings());

	/** Whether a portal may sit on this component: tagged, not a pawn, not simulating physics, and Static. */
	static bool IsPortalableSurface(const UPrimitiveComponent* Component, const FPortalPlacementSettings& Settings = FPortalPlacementSettings());

	/** Rotation with +X along SurfaceNormal and +Z as close to the preferred up directions as the surface allows. */
	static FQuat MakeOrientation(const FVector& SurfaceNormal, const FVector& ViewDirection, const FVector& CameraUp);

	/**
	 * Whether two oriented boxes overlap, by the separating axis test. Boxes that only touch do not overlap.
	 * @param HalfExtentA,HalfExtentB  Half sizes along each box's own X, Y, Z.
	 */
	static bool OrientedBoxesOverlap(const FTransform& A, const FVector& HalfExtentA, const FTransform& B, const FVector& HalfExtentB);
};
