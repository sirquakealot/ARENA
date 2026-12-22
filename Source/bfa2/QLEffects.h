// Placeholder visuals and sounds built from engine basic shapes, point lights and synthesized audio
// (real art and audio come with pass 12). Everything here is cosmetic and local to each machine.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "QItems.h"
#include "QMoveTypes.h"
#include "QLEffects.generated.h"

class UPointLightComponent;
class UQLMeshComponent;
class UStaticMeshComponent;

UENUM()
enum class EQLEffectStyle : uint8
{
	Fade,    // light and size shrink to zero
	Grow,    // explosion: grows, light fades
	Physics, // gib: simulated physics, then disappears
};

UCLASS(NotPlaceable, Transient)
class BFA2_API AQLEffectActor : public AActor
{
	GENERATED_BODY()

public:
	AQLEffectActor();
	virtual void Tick(float DeltaSeconds) override;

	void Setup(EQLEffectStyle InStyle, float InLife, const FLinearColor& Color, float LightRadius, float LightIntensity);

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> Mesh;

	UPROPERTY()
	TObjectPtr<UPointLightComponent> Light;

private:
	EQLEffectStyle Style = EQLEffectStyle::Fade;
	float Life = 0.1f;
	float Age = 0.f;
	FVector BaseScale = FVector::OneVector;
	float BaseIntensity = 0.f;
};

// A projectile in flight (visual only; the simulation lives in UQLCombatComponent). With the Quake files:
// the Quake Live rocket / grenade model or the plasma sprite and a smoke trail (QLQuakeFx).
UCLASS(NotPlaceable, Transient)
class BFA2_API AQLProjectileVisual : public AActor
{
	GENERATED_BODY()

public:
	AQLProjectileVisual();
	virtual void Tick(float DeltaSeconds) override;
	void Setup(uint8 InWeapon);
	// cg_grenadeEnemyColor ...: tints the Quake model (white = its own colors)
	void SetTint(const FLinearColor& Color);
	// Test (testfx flyN): fly from A to B in Seconds, then start over at A.
	void SetTestFlight(const FVector& A, const FVector& B, float Seconds);

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> Mesh;

	UPROPERTY()
	TObjectPtr<UPointLightComponent> Light;

	UPROPERTY()
	TObjectPtr<UQLMeshComponent> QuakeLook;

private:
	uint8 Weapon = 0;
	bool bQuakeSprite = false;
	float Age = 0.f;
	FVector TestFrom = FVector::ZeroVector;
	FVector TestTo = FVector::ZeroVector;
	float TestSeconds = 0.f;
};

// The flight sounds of projectiles (rockets hiss, plasma balls hum), merged like Quake III mixes the same loop of
// all entities into one: one voice per sound, at the source nearest to the camera, instead of a voice per ball
// (ten plasma balls a second each with its own hum were far too loud). One per world.
UCLASS(NotPlaceable, Transient)
class BFA2_API AQLLoopMerger : public AActor
{
	GENERATED_BODY()

public:
	AQLLoopMerger();
	virtual void Tick(float DeltaSeconds) override;

	// A source of this looping sound until it is destroyed.
	static void AddSource(USceneComponent* Source, const FString& GamePath);

private:
	struct FLoop
	{
		FString Path;
		TArray<TWeakObjectPtr<USceneComponent>> Sources;
		TWeakObjectPtr<class UAudioComponent> Audio;
	};
	TArray<FLoop> Loops;
};

enum class EQLSound : uint8
{
	FireGauntlet, FireMachinegun, FireShotgun, FireGrenade, FireRocket, FireLightning, FireRailgun, FirePlasma,
	Explosion, HitBeep, NoAmmo, Pain, Death, Gib, Bounce, Teleport, JumpPad, Pickup, PowerupPickup, ItemRespawn, Count
};

namespace QLFx
{
	// positions in UE space (cm), sizes in Quake units
	void Beam(UWorld* World, const FVector& Start, const FVector& End, const FLinearColor& Color, float RadiusU, float Life);
	void Flash(UWorld* World, const FVector& Pos, const FLinearColor& Color, float SizeU, float LightRadiusU, float Life);
	// Weapon picks the Quake Live explosion (rocket, grenade, plasma); the placeholder without the Quake files.
	void Explosion(UWorld* World, const FVector& Pos, float RadiusU, uint8 Weapon = 0);
	void Gibs(UWorld* World, const FVector& Pos, const FVector& Velocity);
	FLinearColor WeaponColor(uint8 Weapon);

	void Sound(UWorld* World, EQLSound Type, const FVector& Pos, bool b2D = false, float Pitch = 1.f);
	// Quake Live sounds (from the player's Quake Live files) with the placeholder as fallback
	void PickupSound(UWorld* World, QMove::ItemId Item, const FVector& Pos, bool b2D);
	void PainSound(UWorld* World, uint8 Level, const FVector& Pos, const FString& Model = TEXT("sarge"));
	// a sound of the player's model (sound/player/<model>/<name>), sarge's if the model has none; false if neither
	bool PlayerSound(UWorld* World, const FString& Model, const TCHAR* Name, const FVector& Pos, bool b2D);
	// cg_hitBeep (only for the player at this machine)
	void HitSound(UWorld* World, int32 Damage, const FVector& Pos);
	// cg_killBeep / s_killBeepVolume: the sound of an own frag
	void KillBeep(UWorld* World, const FVector& Pos);
	void MoveSound(UWorld* World, QMove::MoveEvent Event, uint32 Surface, const FVector& Pos, bool b2D, const FString& Model = TEXT("sarge"),
		const FString& Footsteps = FString());
	UStaticMesh* BasicMesh(const TCHAR* Name);
	UMaterialInterface* ColorMaterial(UObject* Outer, const FLinearColor& Color);
}
