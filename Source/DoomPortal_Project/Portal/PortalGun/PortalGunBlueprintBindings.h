#pragma once

#include "CoreMinimal.h"

/**
 * Names of Blueprint members the portal gun calls from C++. They are gathered here so a rename shows up in one place,
 * and an automation test (added with the player change) checks that each still exists on the player.
 */
namespace PortalGunBlueprintBindings
{
	/** BP_PlayerCharacter function returning the weapon actor the player is holding. */
	inline constexpr const TCHAR* GetCurrentWeaponFunction = TEXT("GetCurrentWeapon");
}
