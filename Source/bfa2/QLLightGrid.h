// Light for models (players, weapons, items, gibs) from a Quake map's light grid, the BSP's lightvols: every
// cell of a 64 x 64 x 128 u grid (worldspawn "gridsize") holds an ambient color, a directed color and the
// direction the directed light comes from. Like Quake III's rgbGen lightingDiffuse, a vertex gets
// ambient + directed * max(0, normal . direction), blended between the 8 cells around the model (cells inside
// walls are left out). The colors go into the vertex colors, which the Quake materials multiply with.
// Maps without a grid (our own arenas) get a soft light from above.

#pragma once

#include "CoreMinimal.h"

class FQ3BspFile;
class UQLMeshComponent;
class UWorld;

struct FQLModelLight
{
	FVector Ambient = FVector(160.0);   // 0..255 per channel
	FVector Directed = FVector(90.0);
	FVector Dir = FVector(0.3, 0.2, 0.93).GetSafeNormal(); // UE space, toward the light
};

class BFA2_API FQLLightGrid
{
public:
	static FQLLightGrid& Get();

	// From a loaded map; ColorShift = the lightmap brightness shift (r_mapOverBrightBits - r_overBrightBits).
	void Build(const FQ3BspFile& Bsp, int32 ColorShift);
	void Clear();
	bool IsValid() const { return Cells.Num() > 0; }

	// The light at a point (UE space), r_ambientScale included.
	FQLModelLight Sample(const FVector& PositionUE) const;

	// The vertex color for a normal (UE space).
	static FColor Shade(const FQLModelLight& Light, const FVector& NormalUE);

private:
	FVector Origin = FVector::ZeroVector; // Quake units
	FVector Size = FVector(64.0, 64.0, 128.0);
	FIntVector Bounds = FIntVector::ZeroValue;
	TArray<uint8> Cells;                  // 8 bytes per cell, color shifted
};
