// Weapons, damage, death and respawn of a player (sections 11, 13–16, 19–22).
//
// Firing comes from the movement core (deterministic weapon timing). Per role:
//  - server: hitscan with capped lag compensation, authoritative projectiles, damage, knockback
//  - the shooter (client or host): muzzle flash, sound, tracers and its own projectiles immediately;
//    its own rocket/plasma/grenade knockback is predicted, so rocket jumps feel instant online
//  - everyone else: effects from server multicasts
// Projectiles of a player advance with that player's commands (128 Hz), exactly like its prediction.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "QMoveTypes.h"
#include "QWeapons.h"
#include "QLCombatComponent.generated.h"

class AQLPawn;
class AQLProjectileVisual;
class AQLQuakeEffect;
class UQLMovementComponent;

UENUM()
enum class EQLDeathCause : uint8
{
	Unknown,
	Gauntlet,
	Machinegun,
	Shotgun,
	Grenade,
	GrenadeSplash,
	Rocket,
	RocketSplash,
	Lightning,
	Railgun,
	Plasma,
	PlasmaSplash,
	Falling,
	Lava,
	Slime,
	Void,
	Telefrag,
	Suicide,
};

UCLASS(ClassGroup = (QL))
class BFA2_API UQLCombatComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UQLCombatComponent();

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	// this player's lightning beam as the others see it, every frame after its model was posed (S = the state it is drawn with)
	void FollowLightningBeam(const QMove::PlayerMoveState& S);

	int32 GetHealth() const { return Health; }
	int32 GetArmor() const { return Armor; }
	int32 GetMaxHealth() const { return MaxHealth; }
	bool IsDead() const { return bDead; }
	bool IsGibbed() const { return bGibbed; }
	float GetDamageFlash() const;
	float GetHitMarker() const;

	// Victim feedback (section 20): where the last hit came from (world direction towards the source,
	// alpha fades out over 1 s) and the visual view kick (cg_kickScale, never changes the aim).
	float GetDamageDirection(FVector& OutTowardsSource) const;
	FRotator GetViewKick() const;
	double GetSecondsSinceDeath() const;
	AQLPawn* GetKiller() const { return Killer.Get(); }
	const QMove::WeaponSettings& GetWeaponSettings() const { return Weapons; }

	// Automated network tests: own shots fired (first-time simulation) and hits the server confirmed.
	int32 GetTestShotsFired() const { return TestShotsFired; }
	int32 GetTestHitsConfirmed() const { return TestHitsConfirmed; }

	// Items (sections 16-18)
	uint8 GetHoldable() const { return HoldableItem; }
	// Seconds left of a powerup (bit index 0..5 of QMove::Powerup), 0 if not active.
	float GetPowerupSecondsLeft(int32 BitIndex) const;
	// The last pickup message on this machine ("Railgun", "Mega Health" ...) and how old it is.
	const FString& GetPickupText(double& OutAgeSeconds) const;
	// Server: a powerup for Seconds (stacks with the time left).
	void DropPowerups(const QMove::PlayerMoveState& S);
	void ServerAddPowerup(QMove::PlayerMoveState& S, uint32 Bit, double Seconds);

	static constexpr int32 NumPowerups = 6;

	// Server: health, armor, weapons and ammo for a fresh spawn.
	void ResetForSpawn(QMove::PlayerMoveState& S);

	// Called by the movement component around every simulated command.
	void BeforeStep(QMove::PlayerMoveState& S, const QMove::UserCmd& Cmd);
	void AfterStep(QMove::PlayerMoveState& S, const QMove::UserCmd& Cmd, const QMove::StepOutput& Out);
	void ReplayStep(QMove::PlayerMoveState& S, uint32 Sequence);
	void ForgetPredictionsUpTo(uint32 Sequence);
	void AdvanceProjectilesRealtime(double Ms);

	// Server
	// KnockDamage >= 0: the value the knockback is computed from instead of Damage (splash, QMove::SplashKnockbackBase).
	void ServerDamage(AQLPawn* Attacker, float Damage, const QMove::Vec3& Dir, float KnockFactor, bool bSplash, EQLDeathCause Cause, float KnockDamage = -1.f);
	void ServerKill(AQLPawn* Attacker, EQLDeathCause Cause);

	// Battle Royale's last-two rule: damage from the server that never kills (armor first, health down to 1).
	void ServerSlap(int32 Amount);
	void ServerGive(uint32 WeaponBits, uint32 PowerupBit);
	void ServerTelefragOthers();
	// Map logic (target_give): the items as if this player had picked them up (Quake's pickup rules, only kinds the
	// factory spawns); Count > 0 = a powerup's seconds. target_remove_powerups: all powerups gone.
	void ServerGiveItems(const TArray<struct FQLMapGive>& Items);
	void ServerRemovePowerups();
	// Test (testrace): a projectile of this weapon (QMove::Weapon) from this player explodes at Point, splash only.
	void TestExplosionAt(const QMove::Vec3& Point, uint8 Weapon);

	UFUNCTION(NetMulticast, Unreliable)
	void MulticastHitscan(uint8 Weapon, FVector_NetQuantize Start, uint16 Pitch, uint16 Yaw, uint32 Seed);

	UFUNCTION(NetMulticast, Reliable)
	void MulticastProjectile(uint32 Id, uint8 Weapon, FVector Pos, FVector Vel);

	UFUNCTION(NetMulticast, Reliable)
	void MulticastExplode(uint32 Id, uint8 Weapon, FVector Pos);

	// Cause: EQLDeathCause, Dir: the killing hit's direction (weapon gore of the XL gibs)
	UFUNCTION(NetMulticast, Reliable)
	void MulticastDeath(bool bGib, FVector_NetQuantize Pos, FVector_NetQuantize Vel, uint8 Cause, FVector_NetQuantizeNormal Dir);

	// Level 0..3 = health above 75 / 50 / 25 / below 25 % of the maximum (different pain sounds)
	UFUNCTION(NetMulticast, Unreliable)
	void MulticastPain(uint8 Level);

	// A hit this player made: the damage, where the target was (cg_damagePlum) and with what (EQLDeathCause)
	UFUNCTION(Client, Unreliable)
	void ClientHitConfirm(int32 Damage, FVector_NetQuantize Where, uint8 Cause);

	// This player fragged someone (the frag sound cg_killBeep, the frag message, the score plum).
	UFUNCTION(Client, Unreliable)
	void ClientFragConfirm(const FString& VictimName, FVector_NetQuantize Where, int32 NewScore);

	// Kind: 0 an enemy, 1 own damage (rocket jump), 2 a teammate, 3 the world (falling, lava); By: who (cg_drawAttacker)
	UFUNCTION(Client, Unreliable)
	void ClientDamaged(FVector_NetQuantizeNormal Dir, int32 Damage, uint8 Kind, APlayerState* By);

	// HUD (local player): rising damage numbers, the last frag, the last attacker
	struct FPlum
	{
		FVector Where = FVector::ZeroVector;
		int32 Value = 0;
		bool bScore = false;
		double Seconds = 0.0;
	};
	const TArray<FPlum>& GetPlums() const { return Plums; }
	const FString& GetLastFrag(double& OutSeconds) const { OutSeconds = LastFragSeconds; return LastFragName; }
	const FString& GetLastAttacker(double& OutSeconds) const { OutSeconds = LastAttackerSeconds; return LastAttackerName; }

	// The hit cue on the screen (Quake Live viewDamageBlend, cg_screenDamage*): 0..1 strength (fades in 0.5 s);
	// OutX / OutY = where the hit came from in the view (-1..1, plus = right / up), OutSize = 0..1 by the kick,
	// OutKind like ClientDamaged.
	float GetScreenDamage(float& OutX, float& OutY, float& OutSize, uint8& OutKind) const;
	// platform time of the last confirmed hit (crosshair hit styles)
	double GetLastHitSeconds() const { return HitMarkerTime; }

	UFUNCTION(Client, Reliable)
	void ClientDied(AQLPawn* InKiller);

protected:
	UPROPERTY(Replicated)
	int32 Health = 0;

	UPROPERTY(Replicated)
	int32 Armor = 0;

	UPROPERTY(Replicated)
	int32 MaxHealth = 100;

	UPROPERTY(Replicated)
	bool bDead = false;

	UPROPERTY(Replicated)
	bool bGibbed = false;

	UPROPERTY(Replicated)
	uint8 HoldableItem = 0;
	int32 PendingHitDamage = 0; // hits of this frame, one hit sound for all (ClientHitConfirm)

	// server world time when each powerup ends (GameState clock, for the HUD on clients)
	UPROPERTY(Replicated)
	double PowerupEnds[6] = {};

private:
	struct FLiveProjectile
	{
		QMove::Projectile Sim;
		TWeakObjectPtr<AQLProjectileVisual> Visual;
		bool bPredicted = false;   // the shooter's own copy on a client (no damage)
		bool bRemote = false;      // someone else's projectile on a client (visual only)
		bool bStopped = false;
		double LastStepSeconds = 0.0;
	};

	struct FImpulse
	{
		QMove::Vec3 Dir;
		float Knockback = 0.f;
	};

	struct FPredictedPickup
	{
		uint8 Item = 0;
		int32 DroppedAmmo = -1;
	};

	QMove::WeaponSettings Weapons;
	TArray<FLiveProjectile> Projectiles;
	// this player's lightning beam as the others see it (moved with every shot)
	TWeakObjectPtr<AQLQuakeEffect> LightningFx;
	int32 LightningFxStyle = 0; // the lightningBolt style LightningFx was made with
	int32 OthersLightningStyle() const;
	double LastLightningMark = 0.0;
	double LastLightningShot = -1000.0; // platform time of this player's last lightning shot (burst start sound)
	TMap<uint32, FImpulse> PredictedImpulses;
	TMap<uint32, TArray<FPredictedPickup>> PredictedPickups;
	uint32 PreviousButtons = 0;
	TArray<FPlum> Plums;
	double NextBubbleSeconds = 0.0; // cg_bubbleTrail
	void TintGrenade(class AQLProjectileVisual* Visual, uint8 Weapon) const;
	FString LastFragName;
	double LastFragSeconds = -1000.0;
	FString LastAttackerName;
	double LastAttackerSeconds = -1000.0;
	FString PickupText;
	double PickupTextSeconds = -1000.0;
	double NextRegenTick = 0.0;
	TWeakObjectPtr<AQLPawn> GauntletTarget;
	TWeakObjectPtr<AQLPawn> LastAttacker;
	TWeakObjectPtr<AQLPawn> Killer;
	double LastAttackTime = -1000.0;
	double DeathTime = 0.0;          // server: world time of the death (respawn rules)
	double DeathRealSeconds = 0.0;   // this machine: platform time of the death (HUD)
	FVector LastHitDir = FVector::ZeroVector; // server: direction of the last hit (UE), sent with the death
	double NextEnvironmentDamage = 0.0;
	double NextTickDown = 0.0;
	double DamageFlashTime = -1000.0;
	double HitMarkerTime = -1000.0;
	FVector DamageFrom = FVector::ZeroVector;
	FRotator KickAmount = FRotator::ZeroRotator;
	float ScreenDamageX = 0.f;
	float ScreenDamageY = 0.f;
	float ScreenDamageSize = 0.f;
	uint8 ScreenDamageKind = 0;
	double LastPainSound = -1000.0;
	float VampiricRemainder = 0.f;
	int32 TestShotsFired = 0;
	int32 TestHitsConfirmed = 0;

	AQLPawn* GetQLPawn() const;
	UQLMovementComponent* GetMovement() const;
	double Now() const;
	void RefreshWeaponSettings();

	void Fire(QMove::PlayerMoveState& S, const QMove::UserCmd& Cmd, uint8 Weapon);
	void FireHitscan(const QMove::PlayerMoveState& S, uint8 Weapon, const QMove::Vec3& Start, const QMove::Vec3* Dirs, const float* Damages,
		int32 Count, float Range, float Knock, int32 MaxHits, EQLDeathCause Cause, float Quad);
	void LaunchProjectile(QMove::PlayerMoveState& S, uint8 Weapon, const QMove::Vec3& Muzzle, const QMove::Vec3& Forward, uint32 Id);
	void TickOwnProjectiles(QMove::PlayerMoveState& S, uint32 Sequence);
	bool StepOne(FLiveProjectile& P, double Ms, QMove::PlayerMoveState* OwnerState, uint32 Sequence);
	// g_projectileTeleport / g_grenadeJumpPads: teleporters and jump pads the projectile flew into this step
	void ProjectileTriggers(FLiveProjectile& P, const QMove::Vec3& OldPos, float Gravity);
	void Explode(FLiveProjectile& P, AQLPawn* DirectHit, QMove::PlayerMoveState* OwnerState, uint32 Sequence);
	// returns how many other players took damage (accuracy)
	// Splash = damage at the center, SplashKnock = the value the knockback comes from (both after the quad factor).
	int32 RadiusDamage(const QMove::Vec3& Point, float Splash, float SplashKnock, float Radius, float Knock, float KnockSelf, AQLPawn* Ignore, EQLDeathCause Cause, float Quad);
	void PredictSelfSplash(QMove::PlayerMoveState& S, const QMove::Vec3& Point, float SplashKnock, float Radius, float KnockSelf, float Quad, uint32 Sequence);
	AQLPawn* TraceGauntlet(const QMove::PlayerMoveState& S, const QMove::Vec3& Forward) const;
	void DrawShotEffects(uint8 Weapon, const QMove::Vec3& Start, const QMove::Vec3& Forward, const QMove::Vec3& Right, const QMove::Vec3& Up, uint32 Seed, bool bOwnShot);
	void Heal(float Amount);
	void Die(AQLPawn* Attacker, EQLDeathCause Cause, bool bGib);
	void ServerTickRules();
	void ServerTickPowerups(QMove::PlayerMoveState& S);
	void TouchItems(QMove::PlayerMoveState& S, uint32 Sequence);
	void UseHoldable(QMove::PlayerMoveState& S);
	void DropWeapon(const QMove::PlayerMoveState& S);
	double ServerClockSeconds() const;
	void UpdateVisuals();
};
