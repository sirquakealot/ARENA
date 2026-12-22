// Quake-style collision for Quake maps: box traces against the map's convex brushes, plane by plane.
// The box is swept against each brush expanded by the box extents; the move stops 0.125 u in front of the
// plane it enters through, a box that starts inside a brush reports start solid (and all solid if it cannot
// get out). The result carries the exact brush plane and the surface flags of that side, like Quake.
// Curved surfaces (patches) are added as thin facet brushes with bevel planes. Maps built by code (the island)
// add axis-aligned box brushes and a height-field terrain (FQLHeightField) traced as Quake terrain brushes.
// Game Quake units (UE axes); a uniform grid finds the brushes near a trace. Game thread only (mutable caches).

#pragma once

#include "CoreMinimal.h"

struct FQLBrushPlane
{
	FVector Normal = FVector::ZeroVector;
	double Dist = 0.0;
	uint32 SurfaceFlags = 0; // QMove::Surface flags of this side
};

struct FQLBrushHit
{
	double Fraction = 1.0;
	FVector Normal = FVector::ZeroVector;
	uint32 SurfaceFlags = 0;
	bool bStartSolid = false;
	bool bAllSolid = false;
};

// A terrain: heights on a regular grid, solid from the surface down to Bottom. Every grid square is split along
// its (0,0)-(1,1) diagonal into triangle A (P00, P10, P11) and triangle B (P00, P11, P01); each triangle is traced
// like a Quake terrain brush: a prism with the triangle on top, vertical sides, a flat bottom and bevel planes.
// The prisms are made on the fly (a small cache keeps the recent ones), so a huge terrain only stores its heights.
struct FQLHeightField
{
	FVector2D Origin = FVector2D::ZeroVector; // grid point (0, 0), game Quake units
	double Spacing = 256.0;
	int32 NumX = 0; // grid points
	int32 NumY = 0;
	TArray<float> Heights; // NumX * NumY, index Y * NumX + X
	double Bottom = -4096.0;
	uint32 SurfaceFlags = 0;
	uint32 Contents = 1; // QMove::Contents::Solid

	float H(int32 X, int32 Y) const { return Heights[Y * NumX + X]; }
	bool IsValid() const { return NumX >= 2 && NumY >= 2 && Heights.Num() == NumX * NumY && Spacing > 0.0; }
	// The surface height under (X, Y) on the same triangles the trace uses; false outside the grid.
	bool HeightAt(double X, double Y, double& OutZ) const;
};

class BFA2_API FQLBrushCollision
{
public:
	// Contents of a brush (QMove::Contents: Solid, PlayerClip, ...).
	void AddBrush(const TArray<FQLBrushPlane>& Planes, const FBox& Bounds, uint32 Contents);
	// An axis-aligned box brush (six planes, needs no bevels).
	void AddBoxBrush(const FBox& Box, uint32 Contents, uint32 SurfaceFlags = 0);
	// A thin brush behind a triangle (front = the side its normal points to), with bevels.
	void AddFacet(const FVector& A, const FVector& B, const FVector& C, const FVector& FrontNormal, double Thickness, uint32 SurfaceFlags, uint32 Contents);
	// The terrain (one per collision set), traced together with the brushes.
	void SetHeightField(FQLHeightField&& Field);
	const FQLHeightField* GetHeightField() const { return Terrain.IsValid() ? &Terrain : nullptr; }
	// Builds the grid; call once after adding.
	void Finish();

	// Sweeps the box [Mins, Maxs] from Start to End against brushes whose contents match Mask.
	void Trace(FQLBrushHit& Out, const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs, uint32 Mask) const;
	// Contents of all brushes containing the point.
	uint32 PointContents(const FVector& Point) const;

	int32 NumBrushes() const { return Brushes.Num(); }
	int32 NumPlanes() const { return Planes.Num(); }

	static constexpr double SurfaceEpsilon = 0.125;

private:
	struct FBrush
	{
		int32 FirstPlane = 0;
		int32 NumPlanes = 0;
		FBox Bounds;
		uint32 Contents = 0;
		// a facet of a curved surface (patch), BackPlane = the plane of its back side. Like Quake's patch collision a
		// facet only blocks a box coming in from outside through its front: never "start solid" (a box that slipped
		// into the thin facet at a seam between two facets just moves on) and never from behind
		int32 BackPlane = -1;
	};

	void TraceBrush(FQLBrushHit& Out, const FBrush& Brush, const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs, bool bPoint) const;
	// One convex brush given by its planes; BackPlane = index (into P) of a facet's back side, or -1.
	static void TraceConvex(FQLBrushHit& Out, const FQLBrushPlane* P, int32 NumPlanes, int32 BackPlane, const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs, bool bPoint);
	void TraceBrushes(FQLBrushHit& Out, const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs, uint32 Mask, bool bPoint) const;
	void TraceTerrain(FQLBrushHit& Out, const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs, bool bPoint) const;
	void CellsFor(const FBox& Box, FIntVector& OutMin, FIntVector& OutMax) const;
	int32 CellIndex(int32 X, int32 Y, int32 Z) const { return (Z * GridSize.Y + Y) * GridSize.X + X; }

	TArray<FQLBrushPlane> Planes;
	TArray<FBrush> Brushes;

	// terrain: heights, the highest point of each grid square, and a direct-mapped cache of triangle prisms
	FQLHeightField Terrain;
	TArray<float> TerrainCellMax;
	static constexpr int32 MaxPrismPlanes = 32;
	struct FPrism
	{
		int64 Triangle = -1; // (square index) * 2 + (0 = A, 1 = B)
		int32 NumPlanes = 0;
		FBox Bounds = FBox(ForceInit);
		FQLBrushPlane Planes[MaxPrismPlanes];
	};
	static constexpr int32 PrismCacheSize = 4096; // power of two
	mutable TArray<FPrism> PrismCache;
	const FPrism& GetPrism(int32 CellX, int32 CellY, int32 Half) const;

	// uniform grid of brush indices: 128 u cells, larger ones on maps too big for 512 cells per axis
	static constexpr double BaseCellSize = 128.0;
	FVector CellSize = FVector(BaseCellSize);
	FVector GridOrigin = FVector::ZeroVector;
	FIntVector GridSize = FIntVector::ZeroValue;
	TArray<int32> CellStart; // per cell: first entry in CellBrushes (size = cells + 1)
	TArray<int32> CellBrushes;
	TArray<int32> Huge;      // brushes too big for the grid (tested always)
	mutable TArray<uint32> Stamp;
	mutable uint32 StampCounter = 0;
};
