// HD texture packs for Quake maps (r_hdTextures): HD/hd_textures.txt maps a Quake shader name to a PBR material from
// HD/<pack>/<asset>/ (ambientCG CC0: *_Color, *_NormalDX, *_Roughness, *_Metalness, *_AmbientOcclusion, *_Opacity).
// The map keeps its own light (the lightmaps); the HD material (M_Q3HD, lit) adds the texture's relief, gloss and
// reflections. Shaders without an entry keep their Quake look. Read on map load.

#pragma once

#include "CoreMinimal.h"
#include "UObject/StrongObjectPtr.h"

class UMaterialInstanceDynamic;
struct FQ3Shader;
class UTexture2D;

struct FQLHDEntry
{
	FString Asset;               // folder under HD/, e.g. ambientcg/Concrete031
	FVector2f Scale = FVector2f(1.f, 1.f); // texture repeats per Quake texture repeat
	FLinearColor Tint = FLinearColor::White;
	float Relief = 1.f;          // how much the normal map's cavities darken the baked light
	float Diffuse = 0.1f;        // share lit by the scene lights (explosions, sky light)
	float Rough = 1.f;           // roughness scale
	bool bMasked = false;        // see-through where *_Opacity is dark (grates)
	float GenMetal = 0.f;        // r_ue5Graphics: the metalness of a set made from the Quake texture itself
	float Detail = 0.f;          // r_realism: strength of the fine tiling detail relief (0 = none)
	float NormalScale = 1.f;     // how steep the made relief is (r_realism: flatter, real sunlight made it harsh)
	bool bSoftRelief = false;    // r_realism: the relief made from larger shapes only (gravel glittered pixel by pixel)
};

class BFA2_API FQLHDTextures
{
public:
	static FQLHDTextures& Get();

	// r_hdTextures 1 and a pack with entries
	bool IsEnabled();
	const FQLHDEntry* Find(const FString& ShaderName);
	// r_ue5Graphics: an entry made from the shader's own Quake texture (relief and gloss from its brightness);
	// null if its image cannot be read
	const FQLHDEntry* Generated(const FQ3Shader& Shader);
	// the same for a model's texture (the gun in the hand: metal, MetalAmount)
	const FQLHDEntry* GeneratedImage(const FString& Image, float MetalAmount);
	// r_realism: the entry for a shader whose first layer is the surface (AQLBspMap::RealismSurface): its image and
	// tcMod scale, see-through when the layer is (grates), glossier when Quake gave it a reflection stage (bShiny)
	const FQLHDEntry* GeneratedRealism(const FQ3Shader& Shader, bool bShiny);
	// r_realism: a fine tiling relief (made once: noise of several sizes, as a normal map) for surfaces seen up close
	UTexture2D* DetailNormal();
	// the lit HD material for a map surface (null if the pack's images are missing)
	UMaterialInstanceDynamic* MakeMaterial(UObject* Outer, const FQLHDEntry& Entry, UTexture2D* Lightmap, float Brightness);
	// read the list and the images again (map change)
	void Reset();

private:
	struct FSet
	{
		TStrongObjectPtr<UTexture2D> Base;
		TStrongObjectPtr<UTexture2D> Normal;
		TStrongObjectPtr<UTexture2D> RMA;
		bool bOk = false;
	};
	bool bLoaded = false;
	TMap<FString, FQLHDEntry> Entries;
	TMap<FString, FQLHDEntry> GeneratedEntries;
	TMap<FString, FSet> Sets;
	// the parent materials (M_Q3UE5, M_Q3HD, M_Q3HDMasked) stay loaded: otherwise the garbage collection unloads one
	// as soon as no material uses it (e.g. M_Q3UE5 after switching away from the lightning gun) and the next use loads
	// it again synchronously - a hitch of about 100 ms
	TStrongObjectPtr<UMaterialInterface> Parents[4];
	TStrongObjectPtr<UTexture2D> Detail;
	UMaterialInterface* Parent(int32 Index);
	void Load();
	const FSet& GetSet(const FQLHDEntry& Entry);
};
