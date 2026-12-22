// Quake III / Quake Live map files (IBSP version 46 and 47), read from the public file format description.
// Quake Live's version 47 has the same lumps as 46 plus an advertisement lump, which is ignored.
// All values stay in Quake III world coordinates (x forward, y left, z up); AQLBspMap converts them.

#pragma once

#include "CoreMinimal.h"

namespace Q3Bsp
{
	// contents and surface flags of the map compiler
	namespace Contents
	{
		enum : int32
		{
			Solid = 1,
			Lava = 8,
			Slime = 16,
			Water = 32,
			Fog = 64,
			PlayerClip = 0x10000,
			Trigger = 0x40000000,
		};
	}

	namespace Surf
	{
		enum : int32
		{
			NoDamage = 0x1,
			Slick = 0x2,
			Sky = 0x4,
			NoDraw = 0x80,
			Hint = 0x100,
			Skip = 0x200,
			MetalSteps = 0x1000,
			NoSteps = 0x2000,
			NonSolid = 0x4000,
		};
	}

	enum class EFaceType : int32
	{
		Polygon = 1,
		Patch = 2,
		Mesh = 3,
		Billboard = 4,
	};
}

struct FQ3BspTexture
{
	FString Name;
	int32 Flags = 0;
	int32 Contents = 0;
};

struct FQ3BspPlane
{
	FVector3f Normal = FVector3f::ZeroVector;
	float Dist = 0.f;
};

struct FQ3BspModel
{
	FVector3f Mins = FVector3f::ZeroVector;
	FVector3f Maxs = FVector3f::ZeroVector;
	int32 FirstFace = 0;
	int32 NumFaces = 0;
	int32 FirstBrush = 0;
	int32 NumBrushes = 0;
};

struct FQ3BspBrush
{
	int32 FirstSide = 0;
	int32 NumSides = 0;
	int32 Texture = 0;
};

struct FQ3BspBrushSide
{
	int32 Plane = 0;
	int32 Texture = 0;
};

struct FQ3BspVertex
{
	FVector3f Position = FVector3f::ZeroVector;
	FVector2f TexCoord = FVector2f::ZeroVector;
	FVector2f LightmapCoord = FVector2f::ZeroVector;
	FVector3f Normal = FVector3f::ZeroVector;
	FColor Color = FColor::White;

	FQ3BspVertex operator*(float S) const;
	FQ3BspVertex operator+(const FQ3BspVertex& O) const;
};

// A fog volume: the brush it fills, drawn with the shader's fogparms; the visible side is the face it is seen
// through (its top, -1 = none)
struct FQ3BspFog
{
	FString Shader;
	int32 Brush = -1;
	int32 VisibleSide = -1;
};

struct FQ3BspFace
{
	int32 Texture = 0;
	int32 Fog = -1;      // the fog volume the face lies in, -1 = none
	int32 Type = 0;
	int32 FirstVertex = 0;
	int32 NumVertices = 0;
	int32 FirstMeshVert = 0;
	int32 NumMeshVerts = 0;
	int32 Lightmap = -1; // < 0: lit by the vertex colors
	FVector3f Normal = FVector3f::ZeroVector;
	int32 PatchWidth = 0;
	int32 PatchHeight = 0;
};

struct FQ3BspEntity
{
	TMap<FString, FString> Keys; // keys lower case

	const FString& Get(const TCHAR* Key) const;
	bool Has(const TCHAR* Key) const { return Keys.Contains(Key); }
	FVector Origin() const;     // Quake III world coordinates
	float Angle() const;        // "angle", or the yaw of "angles"
	int32 Int(const TCHAR* Key, int32 Default) const;
	int32 ModelIndex() const;   // "*N" -> N, otherwise -1
};

class BFA2_API FQ3BspFile
{
public:
	bool Parse(const TArray<uint8>& Data, FString& OutError);

	// Triangles of a patch face (biquadratic Bezier patches, Level steps per 3x3 piece). With a Tolerance (u),
	// each piece gets only as many steps (up to Level) as its curvature needs: flat pieces become 2 triangles.
	void TessellatePatch(const FQ3BspFace& Face, int32 Level, TArray<FQ3BspVertex>& OutVertices, TArray<int32>& OutIndices, float Tolerance = 0.f) const;

	// Corner points of a brush (intersections of its planes that lie inside all of them).
	bool BrushPoints(const FQ3BspBrush& Brush, TArray<FVector>& OutPoints) const;

	int32 Version = 0;
	TArray<FQ3BspEntity> Entities;
	TArray<FQ3BspTexture> Textures;
	TArray<FQ3BspPlane> Planes;
	TArray<FQ3BspModel> Models;
	TArray<FQ3BspBrush> Brushes;
	TArray<FQ3BspBrushSide> BrushSides;
	TArray<FQ3BspFog> Fogs;
	TArray<FQ3BspVertex> Vertices;
	TArray<int32> MeshVerts;
	TArray<FQ3BspFace> Faces;
	TArray<TArray<uint8>> Lightmaps; // 128 x 128 RGB each
	TArray<uint8> LightGrid;         // 8 bytes per cell: ambient RGB, directed RGB, longitude, latitude (0..255 = 0..360 deg)

	static constexpr int32 LightmapSize = 128;

private:
	void ParseEntities(const FString& Text);
};
