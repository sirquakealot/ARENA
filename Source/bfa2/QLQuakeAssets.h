// Quake III / Quake Live assets at runtime: images (tga, jpg, png) as textures with mipmaps, the shader
// scripts (scripts/*.shader) as layers (one per image stage: blending, lightmap, tcMod scale / scroll /
// rotate, rgbGen wave, tcGen environment, animMap frames), and materials from the base materials in /Game/QL
// (Tools/CreateQuakeMapSupport.py). tcMod stretch is drawn by the effects (they scale the sprite or model);
// deforms and turbulence are left out.

#pragma once

#include "CoreMinimal.h"
#include "Engine/TextureDefines.h"
#include "UObject/StrongObjectPtr.h"

class UMaterialInstanceDynamic;
class UMaterialInterface;
class UTexture2D;

enum class EQ3Blend : uint8
{
	Opaque,
	Masked,      // alphaFunc
	Translucent, // blendFunc blend
	Additive,    // blendFunc add
	Modulate,    // blendFunc filter on top of other layers
	Count
};

// One image stage of a shader, drawn on top of the layers before it.
struct FQ3Layer
{
	FString Image;
	EQ3Blend Blend = EQ3Blend::Opaque;
	bool bLit = true;          // multiplied by the lightmap (stages before the shader's lightmap stage)
	bool bVertexColor = false; // rgbGen vertex
	// rgbGen identity / identityLighting: white. On a vertex lit face a stage the lightmap does not light ignores the
	// vertex light then (lamps, flares, the surfaces of fog volumes)
	bool bIdentity = false;
	bool bClamp = false;
	bool bEnvironment = false; // tcGen environment (reflection)
	// blendFunc GL_ZERO GL_ONE_MINUS_SRC_COLOR: darkens what is below by the image's brightness (drawn as black with the
	// brightness as opacity: below x (1 - image)), the floor decals and marks of Quake maps
	bool bDarken = false;
	FVector2f Scale = FVector2f(1.f, 1.f);
	FVector2f Scroll = FVector2f::ZeroVector; // per second
	float Rotate = 0.f;        // degrees per second
	// rgbGen wave: brightness = Base + Amp * f(Phase + time * Freq); WaveForm 0 sin, 1 triangle, 2 square,
	// 3 sawtooth, 4 inverse sawtooth (noise is drawn as a weak sine)
	float WaveBase = 1.f;
	float WaveAmp = 0.f;
	float WavePhase = 0.f;
	float WaveFreq = 0.f;
	uint8 WaveForm = 0;
	bool bAlphaWave = false;   // the wave is an alphaGen wave (effects fade their alpha with it)
	bool bEntityColor = false; // rgbGen / alphaGen entity or vertex: colored by the effect
	bool bLightingDiffuse = false; // rgbGen lightingDiffuse: models lit by the map's light grid (vertex colors)
	bool bPicmip = true;       // a map or model texture: r_picmip and r_textureMode apply (not with nopicmip)
	// animMap: the frames, switched AnimFps times a second (Image is the first one)
	TArray<FString> AnimFrames;
	float AnimFps = 0.f;
	// tcMod stretch <wave>: the image is drawn at the wave's size around its middle (0.6 = 60 %)
	bool bStretch = false;
	float StretchBase = 1.f;
	float StretchAmp = 0.f;
	float StretchPhase = 0.f;
	float StretchFreq = 0.f;
	uint8 StretchForm = 0;

	// The wave's value at shader time T (seconds), as the material draws it.
	float WaveAt(double T) const;
	// The size of the stretched image at time T (1 without tcMod stretch).
	float StretchAt(double T) const;
};

struct FQ3Shader
{
	FString Name;
	FString Image;            // base image (game path, extension may be wrong or missing)
	EQ3Blend Blend = EQ3Blend::Opaque;
	bool bLightmapped = true; // a $lightmap stage, or no script (implicit shader)
	bool bVertexColor = false; // rgbGen vertex
	bool bClamp = false;      // clampmap
	bool bSky = false;
	bool bNoDraw = false;
	bool bTwoSided = false;
	FString SkyBox;           // skyParms far box ("env/space1"), empty = none
	float CloudHeight = 0.f;  // skyParms cloud height of the cloud layers (the shader's stages), 0 = not given
	// fogparms ( r g b ) <distance>: a fog volume's color as Quake shows it (0..1, not linear) and the distance through
	// the fog (Quake units) at which it hides everything
	bool bFog = false;
	FLinearColor FogColor = FLinearColor::Black;
	float FogDistance = 0.f;
	bool bFromScript = false;
	bool bNoPicmip = false;   // nopicmip: always at full detail (effects, sprites)
	bool bPolygonOffset = false; // polygonOffset: a decal lying on another surface
	// deformVertexes wave <div> <func> <base> <amp> <phase> <freq>: the surface pushed out along its normal (Quake units)
	float WaveBase = 0.f, WaveAmp = 0.f, WavePhase = 0.f, WaveFreq = 0.f, WaveDiv = 0.f;
	// the map compiler's light settings (r_realism uses them): q3map_sun / q3map_sunExt <r> <g> <b> <intensity> <degrees>
	// <elevation> on a sky shader = where the map's sun stands (degrees in Quake's grid: 0 = +x, 90 = +y; elevation above
	// the horizon); q3map_surfacelight <value> = the surface glows into the map (lamps, light panels), in the color of
	// q3map_lightimage (or its own image)
	bool bSun = false;
	FLinearColor SunColor = FLinearColor::White;
	float SunIntensity = 0.f;
	float SunDegrees = 0.f;
	float SunElevation = 0.f;
	float SurfaceLight = 0.f;
	FString LightImage;
	// the layers in drawing order (Image, Blend, bLightmapped above describe the first one)
	TArray<FQ3Layer> Layers;
};

class BFA2_API FQLQuakeAssets
{
public:
	static FQLQuakeAssets& Get();

	// The shader of that name; an implicit one (image = name, lightmapped, opaque) if no script defines it.
	FQ3Shader FindShader(const FString& Name);
	// Adds a shader of our own (effects built from Quake images); gone after Reset like the parsed ones.
	void AddShader(const FQ3Shader& Shader);

	// Image by game path; tries .tga, .png, .jpg like Quake. nullptr if missing. Picmip >= 0: a map or model
	// texture, halved that many times (r_picmip) and filtered by r_textureMode; -1 = full detail, smooth (HUD,
	// effects).
	UTexture2D* LoadQuakeImage(const FString& Path, bool bClamp = false, int32 Picmip = -1);
	// The image as black with its brightness as alpha: drawn translucent it darkens like Quake's
	// "blendFunc GL_ZERO GL_ONE_MINUS_SRC_COLOR" (bullet holes, burn marks). Clamped.
	UTexture2D* LoadDarkenImage(const FString& Path, bool bClamp = true);
	// BGRA8 pixels (top row first) as a texture with mipmaps.
	// bSRGB false: data, not color (normal maps, roughness)
	UTexture2D* CreateTexture(const TArray<FColor>& Pixels, int32 Width, int32 Height, bool bClamp, bool bMips, const FString& DebugName,
		TextureFilter Filter = TF_Default, TextureGroup Group = TEXTUREGROUP_World, bool bSRGB = true);
	UTexture2D* White();
	UTexture2D* Missing();

	// Material for a shader: Base = image, Lightmap = lightmap (white if none), Brightness scales the result.
	UMaterialInstanceDynamic* MakeMaterial(UObject* Outer, const FQ3Shader& Shader, UTexture2D* Lightmap, float Brightness);
	// Material for one layer (animation parameters included); the lightmap only if the layer is lit.
	// TimeOffset: the world time at which the shader's own time is 0 (effects pass the time they appear).
	UMaterialInstanceDynamic* MakeLayerMaterial(UObject* Outer, const FQ3Layer& Layer, UTexture2D* Lightmap, float Brightness, double TimeOffset = 0.0);
	UMaterialInterface* BaseMaterial(EQ3Blend Blend);
	// A plain see-through color (Color.A = opacity), unlit (debug views like cg_showHitboxes).
	UMaterialInstanceDynamic* MakeTranslucentColor(UObject* Outer, const FLinearColor& Color);

	// Drops cached textures and shaders (map change, fs_restart).
	void Reset();
	// Shaders from text in Quake's shader format (names a script defines already stay)
	void AddShaderText(const FString& Text);
	// The pixels of a Quake image (path without extension), decoded like for a texture; false if there is none
	bool ReadImagePixels(const FString& Path, TArray<FColor>& Pixels, int32& Width, int32& Height);
	// only the decoded images (a new map: the old one's textures may go)
	void ResetImages();

	// Switches the image of every material with animMap frames (registered by MakeLayerMaterial) by world time.
	void TickAnimatedMaterials();

private:
	struct FAnimatedMaterial
	{
		TWeakObjectPtr<UMaterialInstanceDynamic> Material;
		TArray<TStrongObjectPtr<UTexture2D>> Frames;
		float Fps = 0.f;
		double TimeOffset = 0.0;
		int32 Shown = 0;
	};
	TArray<FAnimatedMaterial> Animated;
	bool bAnimatorRegistered = false;

	bool DecodeImage(const FString& Base, TArray<FColor>& Pixels, int32& Width, int32& Height);
	void ParseShaderScripts();
	void ParseShaderText(const FString& Text);

	bool bShadersParsed = false;
	TMap<FString, FQ3Shader> Shaders;
	TMap<FString, TStrongObjectPtr<UTexture2D>> Images;
	TSet<FString> MissingImages;
	TStrongObjectPtr<UTexture2D> WhiteTexture;
	TStrongObjectPtr<UTexture2D> MissingTexture;
	TStrongObjectPtr<UMaterialInterface> Bases[static_cast<int32>(EQ3Blend::Count)];
};
