// Weapons, projectiles and damage rules (sections 11, 13, 14, 20). Deterministic, engine-free:
// the server, the shooter's prediction and the tests run the same code.

#pragma once

#include "QMoveTypes.h"

namespace QMove
{
	// Quake Live default values; every field is a g_* cvar (factories override them).
	struct WeaponSettings
	{
		float DamageGauntlet = 50.f;   // g_damage_g
		float DamageMachinegun = 5.f;  // g_damage_mg
		float DamageShotgun = 5.f;     // g_damage_sg (inner and middle ring)
		float DamageShotgunOuter = 5.f;// g_damage_sg_outer (outer ring)
		float DamageGrenade = 100.f;   // g_damage_gl
		float DamageRocket = 100.f;    // g_damage_rl
		float DamageLightning = 7.f;   // g_damage_lg
		float DamageRailgun = 80.f;    // g_damage_rg
		float DamagePlasma = 20.f;     // g_damage_pg

		float SplashGrenade = 100.f;       // g_splashdamage_gl
		float SplashRadiusGrenade = 150.f; // g_splashradius_gl
		float SplashRocket = 84.f;         // g_splashdamage_rl
		float SplashKnockRocket = 100.f;   // g_splashknockback_rl: the splash value the rocket's knockback comes from
		float SplashRadiusRocket = 120.f;  // g_splashradius_rl
		float SplashPlasma = 15.f;         // g_splashdamage_pg
		float SplashRadiusPlasma = 20.f;   // g_splashradius_pg

		float VelocityGrenade = 700.f;  // g_velocity_gl
		float VelocityRocket = 1000.f;  // g_velocity_rl
		float VelocityPlasma = 2000.f;  // g_velocity_pg

		float KnockGauntlet = 1.f;      // g_knockback_g
		float KnockMachinegun = 1.f;    // g_knockback_mg
		float KnockShotgun = 1.f;       // g_knockback_sg
		float KnockGrenade = 1.1f;      // g_knockback_gl
		float KnockRocket = 0.9f;       // g_knockback_rl
		float KnockRocketSelf = 1.1f;   // g_knockback_rl_self
		float KnockLightning = 1.5f;    // g_knockback_lg
		float KnockRailgun = 0.85f;     // g_knockback_rg
		float KnockPlasma = 1.1f;       // g_knockback_pg
		float KnockPlasmaSelf = 1.3f;   // g_knockback_pg_self

		float Knockback = 1000.f;       // g_knockback
		float MaxKnockback = 120.f;     // g_max_knockback (Quake Live 120; Quake III 200)
		float KnockbackZ = 24.f;        // g_knockback_z (splash on others)
		float KnockbackZSelf = 24.f;    // g_knockback_z_self (splash on the shooter: rocket jumps)
		float QuadFactor = 3.f;         // g_quadfactor
		float RocketSplashOffset = -10.f; // g_rocketsplashOffset
		float Q3Splash = 0.f;           // g_q3Splash: 1 = Quake III splash (rocket 100 splash, knockback factor 1, no offset)

		float RangeLightning = 768.f;   // g_range_lg
		float SpreadMachinegun = 200.f; // g_spread_mg (Quake units at 8192 u, ~1.4 deg)
		float SpreadShotgun = 1000.f;   // g_spread_sg (outer ring at 8192 u; Quake Live 1000, Quake III 700)
		float GrenadeFuseMs = 2500.f;   // g_fuse_gl
		float ProjectileTeleport = 1.f; // g_projectileTeleport: rockets, grenades and plasma fly through teleporters (own; Quake: 0)
		float GrenadeJumpPads = 1.f;    // g_grenadeJumpPads: jump pads throw grenades like players (own; Quake: 0)
		float PortalKeepAngle = 1.f;    // g_portalKeepAngle: projectiles leave a portal at the angle they went in (own)
		float TeleportKeepAngle = 1.f;  // g_teleportKeepAngle: the same for the map's teleporters (own)
	};

	struct WeaponCvarBinding
	{
		const char* Name;
		float WeaponSettings::* Field;
		const char* Help;
	};
	QMOVECORE_API const WeaponCvarBinding* GetWeaponCvarBindings(int& OutCount);

	// ---------------------------------------------------------------------------------------------
	// Hitscan

	constexpr float HitscanRange = 8192.f;
	constexpr float GauntletRange = 32.f;
	constexpr float MuzzleForward = 14.f;
	// Quake Live's fixed pattern (no randomness, no pellet in the center): 5 inner + 5 middle + 10 outer
	constexpr int ShotgunPellets = 20;
	constexpr int ShotgunInnerPellets = 10;  // inner + middle ring (g_damage_sg); the rest is the outer ring
	constexpr float ShotgunInnerRing = 1.f / 3.f;  // ring radius as a fraction of the spread
	constexpr float ShotgunMiddleRing = 2.f / 3.f;
	constexpr int RailgunMaxHits = 4;

	// origin + view height + 14 u along the aim, rounded to whole units (Quake III)
	QMOVECORE_API Vec3 MuzzlePoint(const PlayerMoveState& State, const Vec3& Forward);

	QMOVECORE_API void ShotgunDirections(const Vec3& Forward, const Vec3& Right, const Vec3& Up, float Spread, Vec3 Out[ShotgunPellets]);

	// Deterministic spread: the shooter's prediction and the server draw the same tracer.
	QMOVECORE_API Vec3 MachinegunDirection(const Vec3& Forward, const Vec3& Right, const Vec3& Up, float Spread, uint32_t Seed);

	// Ray against an axis-aligned box (absolute bounds). OutDist = entry distance (0 if the start is inside).
	QMOVECORE_API bool RayBox(const Vec3& Start, const Vec3& Dir, float MaxDist, const Vec3& BoxMin, const Vec3& BoxMax, float& OutDist);

	// The volumes a shot hits a player in (g_hitboxes), made from the player's movement box (which stays the Quake III
	// box for walking and touching):
	//   0 the Quake III box itself (axis aligned: 1 to 1.41 times as wide depending on the angle),
	//   1 Quake Live December 2009: an upright cylinder as wide as the box from every side, plus the head,
	//   2 Quake Live since March 2011: that cylinder 1.1 times as wide, plus the head.
	// The head is a sphere whose center sits HeadAbove units over the top of the box (it sticks out above the
	// cylinder like the model's head). Sizes measured on Quake Live's own hitbox pictures.
	struct HitShape
	{
		int Type = 2;
		float HeadRadius = 5.5f;
		float HeadAbove = 1.5f;
		float Scale() const { return Type == 2 ? 1.1f : 1.f; }
	};
	QMOVECORE_API bool RayCylinder(const Vec3& Start, const Vec3& Dir, float MaxDist, float CenterX, float CenterY, float Radius, float ZMin, float ZMax, float& OutDist);
	QMOVECORE_API bool RaySphere(const Vec3& Start, const Vec3& Dir, float MaxDist, const Vec3& Center, float Radius, float& OutDist);
	QMOVECORE_API bool RayPlayer(const Vec3& Start, const Vec3& Dir, float MaxDist, const Vec3& BoxMin, const Vec3& BoxMax, const HitShape& Shape, float& OutDist);

	// ---------------------------------------------------------------------------------------------
	// Lag compensation (section 9)

	// How far (ms) the server rewinds the other players for a hitscan shot: back to what the shooter saw
	// (ViewTime, server clock in 1/16 ms, wraps around), at most sv_maxRewind. ViewTime 0 = no rewind.
	QMOVECORE_API double RewindMs(uint32_t NowTime16, uint32_t ViewTime16, double MaxRewindMs);

	// The last ~2 s of a player's box as it was sent to the clients, stamped with the server clock (ms).
	struct QMOVECORE_API BoxHistory
	{
		static constexpr int Capacity = 256;

		struct Entry
		{
			double TimeMs = 0.0;
			Vec3 Min;
			Vec3 Max;
			uint8_t ResetCount = 0; // teleports and spawns are never interpolated across
		};

		void Record(double TimeMs, const Vec3& Min, const Vec3& Max, uint8_t ResetCount);
		void Clear() { Count = 0; Head = 0; }
		int Num() const { return Count; }

		// The box at TimeMs: interpolated between the two neighbouring records, the oldest / newest one
		// outside the recorded range. False if nothing was recorded.
		bool At(double TimeMs, Vec3& OutMin, Vec3& OutMax) const;

	private:
		Entry Entries[Capacity];
		int Head = 0;  // next write position
		int Count = 0;

		const Entry& FromNewest(int Index) const { return Entries[(Head - 1 - Index + Capacity * 2) % Capacity]; }
	};

	// ---------------------------------------------------------------------------------------------
	// Projectiles (points; rockets and plasma fly straight, grenades with gravity and bounces)

	constexpr double ProjectilePrestepMs = 50.0;
	constexpr double RocketLifetimeMs = 15000.0;
	constexpr double PlasmaLifetimeMs = 10000.0;
	constexpr float GrenadeBounceKeep = 0.65f;
	constexpr float GrenadeRestSpeed = 40.f;

	struct Projectile
	{
		uint32_t Id = 0;
		uint8_t Weapon = 0;
		int32_t Owner = EntityNone;
		Vec3 Pos;
		Vec3 Vel;
		double AgeMs = 0.0;
		bool bResting = false;
	};

	enum class ProjectileEvent : uint8_t
	{
		Flying,
		Bounced,
		HitWorld,  // explode at Pos
		Expired,   // explode at Pos (grenade fuse, lifetime)
	};

	QMOVECORE_API Projectile LaunchProjectile(uint8_t WeaponIndex, const Vec3& Muzzle, const Vec3& Forward, const WeaponSettings& W, uint32_t Id, int32_t Owner);

	// Advances by Ms against the world (point traces). Bounces happen inside; OutNormal = surface hit.
	QMOVECORE_API ProjectileEvent StepProjectile(Projectile& P, double Ms, float Gravity, ITraceProvider& World, const WeaponSettings& W, Vec3* OutNormal);

	// Splash and knockback values of a projectile weapon.
	QMOVECORE_API void ProjectileValues(uint8_t WeaponIndex, const WeaponSettings& W, float& Direct, float& Splash, float& Radius, float& Knock, float& KnockSelf);

	// The splash value the knockback is computed from (scaled by distance like the damage). Quake Live lowered the
	// rocket's splash damage to 84 but kept Quake III's push: 90 % of it on others and 110 % on the shooter
	// (g_knockback_rl 0.9 / _self 1.1 of 100, g_splashknockback_rl). Grenades and plasma push with their damage.
	QMOVECORE_API float SplashKnockbackBase(uint8_t WeaponIndex, const WeaponSettings& W);

	// Where the splash is centered: rockets explode 10 u back along their flight (g_rocketsplashOffset).
	QMOVECORE_API Vec3 ExplosionPoint(const Projectile& P, const WeaponSettings& W);

	// ---------------------------------------------------------------------------------------------
	// Damage rules (section 20, Quake III order)

	struct DamageRequest
	{
		float Damage = 0.f;       // after the attacker's quad factor
		bool bSelf = false;
		bool bTeammate = false;
		bool bFriendlyFire = false;
		bool bSplash = false;
		bool bFalling = false;
		bool bBattleSuit = false;
		uint32_t DmFlags = 0;
		int Health = 0;
		int Armor = 0;
	};

	struct DamageResult
	{
		int HealthLoss = 0;   // may exceed the remaining health (overkill)
		int ArmorLoss = 0;
		bool bBlocked = false;
	};

	QMOVECORE_API DamageResult ComputeDamage(const DamageRequest& Request);

	// Effective damage for vampiric healing: armor absorbed + health removed down to 0 (no overkill).
	QMOVECORE_API int EffectiveDamage(const DamageResult& Result, int HealthBefore);
}
