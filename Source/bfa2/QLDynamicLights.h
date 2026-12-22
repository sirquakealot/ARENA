// Quake's dynamic lights on the map walls (r_dynamicLight 2): the up to 8 point lights nearest to the view
// (explosions, projectiles, muzzle flashes, powerup glows) are written to /Game/QL/MPC_QLLights every frame;
// the opaque and masked Quake materials add the texture lit by them to the lightmapped color.

#pragma once

#include "CoreMinimal.h"

class UWorld;

namespace QLDynamicLights
{
	// Once per rendered frame from the local view.
	void Update(UWorld* World, const FVector& ViewLocation);
}
