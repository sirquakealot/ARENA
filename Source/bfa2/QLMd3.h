// Quake III / Quake Live models (.md3, read from the public file format description): surfaces with
// their shader names, texture coordinates and vertex frames, plus tags (attachment points like tag_weapon).
// Models come from the Quake files (QLQuakeFS) and are cached; AddMd3 turns one frame into mesh sections.

#pragma once

#include "CoreMinimal.h"

class UObject;
class UQLMeshComponent;
struct FQ3Layer;
struct FQLModelLight;

struct FQLMd3Surface
{
	FString Name;
	FString Shader;
	TArray<int32> Indices;
	TArray<FVector2f> UVs;
	// per frame: positions and normals (Quake III axes, units)
	TArray<TArray<FVector3f>> Positions;
	TArray<TArray<FVector3f>> Normals;
};

struct FQLMd3Tag
{
	FString Name;
	FVector3f Origin = FVector3f::ZeroVector;
	FVector3f Axis[3] = { FVector3f::XAxisVector, FVector3f::YAxisVector, FVector3f::ZAxisVector };
};

// A mesh section made from one surface of an animated model (QLMd3::UpdateFrame moves it).
struct FQLMd3Section
{
	int32 Section = 0;
	int32 Surface = 0;
	float Lift = 0.f; // shader layer offset along the normal (Quake units)
	bool bLit = false; // rgbGen lightingDiffuse (or a model without a shader script): lit by the light grid
	FQuat Rotation = FQuat::Identity; // static models: the placement's rotation (model space -> mesh space)
	int32 Frame = 0;  // static models: the frame drawn
	bool bEntityColor = false; // rgbGen entity: colored by the player's color (bright skins: cg_enemyUpperColor ...)
	bool bHeadTexture = false; // the layer's image is a head texture (*_h): head color also on the neck
};

struct FQLMd3
{
	int32 NumFrames = 0;
	TArray<FBox3f> FrameBounds;           // Quake III axes
	TArray<TArray<FQLMd3Tag>> Tags;       // per frame
	TArray<FQLMd3Surface> Surfaces;

	// The tag of that name in a frame, or null.
	const FQLMd3Tag* FindTag(const FString& TagName, int32 Frame = 0) const;

	// Cached load by game path ("models/powerups/armor/armor_red.md3"); null if missing or broken.
	static TSharedPtr<const FQLMd3> Load(const FString& GamePath);
	static void ResetCache();
};

namespace QLMd3
{
	// Adds frame Frame of the model as sections to Mesh (one per surface), placed by Transform (game Quake
	// units -> mesh space; the y mirror of Quake III is applied first). Materials from the model's shaders,
	// unlit, Brightness like Quake map surfaces. Returns the number of sections added.
	// ShaderOverride replaces the shaders of all surfaces (Quake's custom shader, e.g. an explosion on a model),
	// TimeOffset is the world time at which the shader animations start, OutLayers gets each section's layer.
	int32 AddToMesh(UQLMeshComponent* Mesh, const FQLMd3& Model, int32 Frame, const FTransform& Transform, UObject* MaterialOuter, float Brightness,
		const FString& ShaderOverride = FString(), double TimeOffset = 0.0, TArray<FQ3Layer>* OutLayers = nullptr, TArray<FQLMd3Section>* OutSections = nullptr);

	// Lights the sections that use the light grid (FQLMd3Section::bLit) of a static model added by AddToMesh:
	// vertex colors from Light for the mesh's current world rotation.
	void ApplyLight(UQLMeshComponent* Mesh, const FQLMd3& Model, const TArray<FQLMd3Section>& Sections, const FQLModelLight& Light);

	// Quake III model space (y left) -> game space (y right)
	inline FVector FromQ3(const FVector3f& P) { return FVector(P.X, -P.Y, P.Z); }

	// A tag as a transform in game space (Quake units): where an attached model sits on its parent.
	BFA2_API FTransform TagTransform(const FQLMd3Tag& Tag);

	// The "surface,shader" lines of a .skin file (surface names lower case); empty if there is none.
	TMap<FString, FString> LoadSkin(const FString& GamePath);

	// An animated model: like AddToMesh at frame 0 (model space, no transform), the shader of each surface
	// from the skin (surfaces the skin leaves empty are not drawn); OutSections for UpdateFrame.
	int32 AddAnimated(UQLMeshComponent* Mesh, const FQLMd3& Model, const TMap<FString, FString>& Skin, UObject* MaterialOuter,
		float Brightness, TArray<FQLMd3Section>& OutSections);

	// Moves the sections to frame A blended toward frame B by Lerp (0..1); with a Light, the lit sections get
	// their vertex colors for the mesh's world rotation too.
	void UpdateFrame(UQLMeshComponent* Mesh, const FQLMd3& Model, const TArray<FQLMd3Section>& Sections, int32 A, int32 B, float Lerp,
		const FQLModelLight* Light = nullptr);

	// A tag blended between two frames, in game space (Quake units); false if the model has no such tag.
	bool LerpTag(const FQLMd3& Model, const FString& TagName, int32 A, int32 B, float Lerp, FTransform& Out);
}
