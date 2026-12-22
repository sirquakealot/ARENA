// Weapon effects drawn with the Quake Live art from the player's Quake files (private testing, like the maps):
// sprites turned to the camera (explosions, plasma, impacts), beams (rail core and spiral, lightning), models
// (rocket, grenade, muzzle flashes) and smoke trails. The functions return false without the Quake files, and
// the placeholders in QLEffects take over. Sizes in Quake units, positions in UE space. Cosmetic and local.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "QLMd3.h"
#include "QLQuakeAssets.h"
#include "QLQuakeFx.generated.h"

class UMaterialInstanceDynamic;
class UPointLightComponent;
class UQLMeshComponent;
class USceneComponent;

UENUM()
enum class EQLQuakeFxKind : uint8
{
	Sprite, // a square facing the camera
	Beam,   // a strip between two points, turned to the camera
	Discs,  // many small squares (rail spiral), faced to the camera when created
	Model,  // an md3 model
	Mark,   // a square lying on a wall (bullet hole, burn mark)
};

// One effect with a lifetime, a color (for rgbGen entity / vertex layers) and an optional light.
UCLASS(NotPlaceable, Transient)
class BFA2_API AQLQuakeEffect : public AActor
{
	GENERATED_BODY()

public:
	AQLQuakeEffect();
	virtual void Tick(float DeltaSeconds) override;

	// A square of half size RadiusU at the actor, facing the camera, turned by Roll degrees.
	bool InitSprite(const FString& ShaderName, float RadiusU, float InRoll);
	// A strip from the actor to End, WidthU wide; the texture repeats every RepeatU along it (0 = stretched once).
	// Strips > 1: that many strips turned around the beam (the lightning bolt: 4, 45 degrees apart).
	bool InitBeam(const FString& ShaderName, const FVector& End, float WidthU, float RepeatU, int32 Strips = 1);
	// Squares of half size RadiusU at the given points (UE space).
	bool InitDiscs(const FString& ShaderName, const TArray<FVector>& Points, float RadiusU);
	// A model placed at the actor; ShaderOverride replaces its shaders (empty = the model's own).
	bool InitModel(const FString& ModelPath, const FString& ShaderOverride = FString(), float Scale = 1.f);
	// A mark of half size RadiusU on a wall with this normal: darkening (bDarken, Quake's GL_ZERO
	// GL_ONE_MINUS_SRC_COLOR) or blended with the image's alpha and the effect color.
	bool InitMark(const FString& ImagePath, bool bDarken, const FVector& Normal, float RadiusU, float InRoll);

	// Lifetime; the last FadeSeconds fade out (the color of additive layers, the alpha of blended ones).
	void SetLife(float Seconds, float InFadeSeconds);
	void ExtendLife(float Seconds) { Life = Age + Seconds; }
	void SetColor(const FLinearColor& InColor) { Color = InColor; }
	// A point light at the effect that fades over the lifetime.
	void SetLight(const FLinearColor& LightColor, float RadiusU, float Intensity);
	// Sprites: the half size grows to EndRadiusU over the lifetime.
	void SetGrowth(float EndRadiusU) { EndRadius = EndRadiusU; }
	// Beams: new end points.
	void SetBeam(const FVector& Start, const FVector& End);
	// Flies with this velocity (UE units / s), pulled down by Gravity (UE units / s^2).
	void SetMotion(const FVector& InVelocity, float InGravity)
	{
		Velocity = InVelocity;
		Gravity = InGravity;
	}
	// The first Seconds fade in.
	void SetFadeIn(float Seconds) { FadeInSeconds = Seconds; }
	// An impact mark that nothing changes from outside until it fades (not the shadow under a player): it ticks only
	// 4 times a second until shortly before its fade (performance).
	void SetStillMark() { bStillMark = true; }

	UPROPERTY()
	TObjectPtr<UQLMeshComponent> Mesh;

	UPROPERTY()
	TObjectPtr<UPointLightComponent> Light;

	UPROPERTY()
	TArray<TObjectPtr<UMaterialInstanceDynamic>> Materials;

private:
	bool AddShader(const FString& ShaderName, const TArray<FVector>& Vertices, const TArray<FVector2D>& UVs, const TArray<int32>& Indices);
	void UpdateBeam();
	void UpdateTint();
	// tcMod stretch of the first stretched layer at the effect's age (1 = none)
	float StretchNow() const;

	EQLQuakeFxKind Kind = EQLQuakeFxKind::Sprite;
	TArray<FQ3Layer> Layers; // one per mesh section
	float Age = 0.f;
	float Life = 1.f;
	float FadeSeconds = 0.f;
	int32 Ticks = 0;
	FLinearColor Color = FLinearColor::White;
	float Radius = 8.f;
	float EndRadius = -1.f;
	float Roll = 0.f;
	FVector BeamEnd = FVector::ZeroVector;
	float BeamWidth = 4.f;
	float BeamRepeat = 0.f;
	int32 BeamStrips = 1;
	float LightIntensity = 0.f;
	FVector Velocity = FVector::ZeroVector;
	float Gravity = 0.f;
	float FadeInSeconds = 0.f;
	bool bStillMark = false;
};

// Smoke puffs left behind a moving actor (rocket, grenade), all in one mesh. Ends after the last puff faded.
UCLASS(NotPlaceable, Transient)
class BFA2_API AQLQuakeTrail : public AActor
{
	GENERATED_BODY()

public:
	AQLQuakeTrail();
	virtual void Tick(float DeltaSeconds) override;

	// A puff every Interval seconds along the source's path; each grows from StartRadiusU to EndRadiusU and
	// fades from Alpha to 0 over PuffLife seconds.
	bool Init(AActor* InSource, const FString& ShaderName, float InInterval, float InPuffLife, float StartRadiusU, float EndRadiusU, float InAlpha);

	UPROPERTY()
	TObjectPtr<UQLMeshComponent> Mesh;

	UPROPERTY()
	TArray<TObjectPtr<UMaterialInstanceDynamic>> Materials;

private:
	struct FPuff
	{
		FVector Pos;
		double Birth = 0.0;
		float Roll = 0.f;
	};
	TWeakObjectPtr<AActor> Source;
	TArray<FPuff> Puffs;
	FVector LastSourcePos = FVector::ZeroVector;
	double LastSourceTime = 0.0;
	double NextPuff = 0.0;
	float Interval = 0.05f;
	float PuffLife = 1.f;
	float StartRadius = 8.f;
	float EndRadius = 16.f;
	float Alpha = 0.33f;
	int32 NumLayers = 0;
	int32 BuiltPuffs = -1;
};

// A gib: a Quake model that flies with gravity (800 u/s^2), tumbles, bounces off walls and floors (0.6 of the
// speed, a sound and a blood stain), leaves a blood trail and rests on the floor until it disappears.
UCLASS(NotPlaceable, Transient)
class BFA2_API AQLQuakeGib : public AActor
{
	GENERATED_BODY()

public:
	AQLQuakeGib();
	virtual void Tick(float DeltaSeconds) override;

	// Velocity in Quake units per second; the bounce sounds are "%d" patterns with First..Last variants.
	bool Init(const FString& ModelPath, const FVector& VelocityU, const FString& BounceSound, int32 SoundFirst, int32 SoundLast, bool bBlood);
	// how long it stays (gibs 5-8 s, shells cg_brassTime)
	void SetLifeSeconds(float Seconds) { Life = Seconds; }

	UPROPERTY()
	TObjectPtr<UQLMeshComponent> Mesh;

private:
	TSharedPtr<const FQLMd3> Model;
	TArray<FQLMd3Section> Sections;
	FVector Velocity = FVector::ZeroVector; // Quake units per second
	FRotator Spin = FRotator::ZeroRotator;  // degrees per second
	FString BouncePattern;
	int32 BounceFirst = 1;
	int32 BounceLast = 1;
	bool bBleeds = true;
	bool bResting = false;
	float Age = 0.f;
	float Life = 6.f;
	float NextTrail = 0.f;
	float LastBounceSound = -1.f;
};

namespace QLQuakeFx
{
	// The Quake Live effect shaders are there (the player's Quake files).
	bool Available();

	// Quake III gibs (the gibs DLC from the workshop if it is there, else Quake Live's own) flying from Pos with
	// the player's velocity (UE units / s). False without the Quake files.
	bool Gibs(UWorld* World, const FVector& Pos, const FVector& VelocityUE);

	// Rocket, grenade or plasma explosion (with light), Quake Live's.
	bool Explosion(UWorld* World, uint8 Weapon, const FVector& Pos);
	// Machinegun bullet / shotgun pellet hitting something: the bullet flash model on a wall (Normal), a sprite
	// on players (zero Normal).
	bool BulletImpact(UWorld* World, const FVector& Pos, const FVector& Normal);
	// cg_impactSparks: little sparks where a non-explosive shot hits a player (lifetime, size and rise from the cvars)
	void HitSparks(UWorld* World, const FVector& Pos);
	// A sprite puff of a Quake shader (smoke, haste puffs, bubbles): radius growing to EndRadius, moving, fading.
	void Puff(UWorld* World, const FVector& Pos, const TCHAR* Shader, float RadiusU, float EndRadiusU, float Life, const FVector& VelocityU, float Alpha = 1.f);
	// cg_brassTime: an ejected shell (Quake III's machinegun shell model) that flies, bounces and lies there
	void Brass(UWorld* World, const FVector& Pos, const FVector& VelocityU);
	// cg_shadows: the blob shadow mark (gfx/damage/shadow), moved by its owner every frame
	class AQLQuakeEffect* Shadow(UWorld* World);
	// Where the lightning beam ends (cg_lightningImpact): the crackle model on a wall, a sprite on players.
	bool LightningImpact(UWorld* World, const FVector& Pos, const FVector& Normal);
	// Blood spray where a player is hit (cg_blood; the gibs DLC's bloodSpray sprites).
	bool Blood(UWorld* World, const FVector& Pos);
	// A blood stain on a wall (gibs hitting it); RadiusU 0 = Quake's 10-16 u.
	bool BloodMark(UWorld* World, const FVector& Pos, const FVector& Normal, float RadiusU = 0.f);
	// The gibs DLC's images with Quake III's shaders that Quake Live's scripts lack ("dlc_gibs/bloodexplosion":
	// the 5-frame burst, "dlc_gibs/bloodtrail": the gib trail). False without the DLC.
	bool DlcShader(const TCHAR* Name);
	// cg_gibStyle 2: a pool of blood on the floor under a dead body
	void BloodPool(UWorld* World, const FVector& Pos);
	// Blood stains thrown onto the walls and the floor around Pos (Count traces up to RangeU)
	void BloodSplatter(UWorld* World, const FVector& Pos, int32 Count, float RangeU);
	// Dead bodies by weapon (cg_gibStyle 2): flames on a burning body, rising smoke, electric crackle, dripping blood -
	// each for Seconds at the body
	void BodyFlames(UWorld* World, const FVector& Pos, float Seconds);
	void BodySmoke(UWorld* World, const FVector& Pos, float Seconds);
	void BodyCrackle(UWorld* World, const FVector& Pos, float Seconds);
	void BodyBleed(UWorld* World, const FVector& Pos, float Seconds);
	// Rail core (and spiral with cg_railStyle 2) in the player's rail color for cg_railTrailTime, and the ring
	// where it hits (bImpact; on a wall with ImpactNormal, zero = a player).
	// Color: the core (color1), DiscColor: the spiral / discs (color2)
	bool RailTrail(UWorld* World, const FVector& Start, const FVector& End, const FLinearColor& Color, bool bImpact, const FVector& ImpactNormal,
		const FLinearColor& DiscColor = FLinearColor(-1.f, 0.f, 0.f));
	// The lightning beam (lightningBolt1..5: Style, 0 = cg_lightningStyle) for Life seconds; the caller may move it with SetBeam.
	AQLQuakeEffect* LightningBeam(UWorld* World, const FVector& Start, const FVector& End, float Life, int32 Style = 0);
	// Marks on walls (10 s, the oldest go beyond 256): after a hitscan hit (Normal from the trace) or around
	// an explosion (the nearest surface within 32 u).
	bool ImpactMark(UWorld* World, uint8 Weapon, const FVector& Pos, const FVector& Normal, const FLinearColor& Color);
	bool ExplosionMark(UWorld* World, uint8 Weapon, const FVector& Pos);
	// Muzzle flash model at Pos pointing along Forward, with its light (players seen from outside).
	bool MuzzleFlash(UWorld* World, uint8 Weapon, const FVector& Pos, const FVector& Forward);
	// Light color of a weapon's muzzle flash.
	FLinearColor FlashLightColor(uint8 Weapon);

	// The flying look of a projectile under Parent: rocket / grenade model or plasma sprite, plus the smoke
	// trail. Returns the mesh (null without the Quake files); bSprite = turn it to the camera every frame.
	UQLMeshComponent* AddProjectileLook(AActor* Owner, USceneComponent* Parent, uint8 Weapon, bool& bSprite);

	// Rotation that turns a square in the local YZ plane (normal +X) to the camera, rolled by Roll degrees.
	FQuat FacingCamera(const UWorld* World, float Roll);
	// False only if a sphere (UE units) is certainly outside the picture of this machine's camera: a cone around the
	// whole picture of the last rendered view plus 20 degrees for the turn until the next one (a 5000 deg/s flick at
	// 250 fps). Walls are not taken into account. Without a camera always true. For skipping work on things nobody
	// sees (performance, user 23.11.).
	bool MaybeInView(const UWorld* World, const FVector& Center, double Radius);
	bool CameraView(const UWorld* World, FVector& Location, FRotator& Rotation);
	// Brightness for unlit effects (exposure compensation like the maps).
	float Brightness();
}
