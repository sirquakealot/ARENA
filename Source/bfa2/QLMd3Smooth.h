// r_lodBias -3: smoother Quake Live models, made on this PC from the player's own Quake files (nothing is shipped).
// Every triangle becomes four. The corners stay exactly where they are; the new points sit on the curve that the
// model's own vertex normals describe (the edge curve of PN triangles), so silhouettes get rounder while the shape,
// every animation frame and the tags stay Quake Live's. Hard edges (one point with different normals on its two
// sides) follow the edge's own curve instead, so weapon edges stay sharp. The same rule is used for every frame.

#pragma once

#include "CoreMinimal.h"

struct FQLMd3;

namespace QLMd3Smooth
{
	// The model with every surface subdivided Levels times (4^Levels the triangles, all frames, the same tags
	// and frame bounds). bHardSurface (weapons): bends only where the model is really round, boxes stay flat.
	BFA2_API TSharedPtr<FQLMd3> Subdivide(const FQLMd3& In, int32 Levels = 1, bool bHardSurface = false);
}
