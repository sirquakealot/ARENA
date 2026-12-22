// Dead bodies that stay where a player died (Quake III's body queue). When a dead player respawns (or goes to
// spectate), a copy of the body in its last death frame stays: cg_bodyTime seconds (Quake: 5), then it sinks into
// the floor for 1.5 s (Quake III: 1 unit every 100 ms) and is gone. A body lying in the air falls to the floor
// (gravity 800, no bounce). com_blood: explosions near a body damage it like Quake III's radius damage (it keeps
// the health the player died with) and it bursts into gibs at -40. At most 16 bodies, the oldest go first.
// Cosmetic and local: every machine leaves the bodies of the players it sees.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "QLCorpse.generated.h"

class UQLMeshComponent;
class UQLPlayerModelComponent;

UCLASS(NotPlaceable, Transient)
class BFA2_API AQLCorpse : public AActor
{
	GENERATED_BODY()

public:
	AQLCorpse();
	virtual void Tick(float DeltaSeconds) override;

	// Leaves the body of a player model as it is posed now. ModelTransform: where the model stood while the player
	// was dead (the model may have moved with the respawn already); OriginU / VelocityU: the dead player's origin
	// and velocity (Quake units); Health: the health the player died with. Null if nothing is left (cg_bodyTime 0).
	static AQLCorpse* Leave(UWorld* World, const UQLPlayerModelComponent* Model, const FTransform& ModelTransform, const FVector& OriginU,
		const FVector& VelocityU, bool bOnGround, int32 Health);

	// An explosion of this weapon at PosUE: every body in reach takes the weapon's splash damage (com_blood).
	static void Explosion(UWorld* World, const FVector& PosUE, uint8 Weapon);
	// A hitscan shot (machinegun, shotgun pellet, lightning, rail; Quake units) through the bodies lying around: the
	// nearest one before MaxDist bleeds and takes the damage (com_blood: bursts at -40). Its distance, or -1.
	static float Hitscan(UWorld* World, const FVector& StartU, const FVector& DirU, float MaxDist, float Damage);

private:
	UPROPERTY(Transient)
	TArray<TObjectPtr<UQLMeshComponent>> Parts;

	FVector Origin = FVector::ZeroVector;   // the dead player's origin (Quake units)
	FVector Velocity = FVector::ZeroVector; // Quake units per second
	bool bResting = false;
	bool bBurst = false;
	float Age = 0.f;
	int32 Health = 0;
	double Created = 0.0;

	void Burst();
};
