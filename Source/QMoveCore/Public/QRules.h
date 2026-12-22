// Deterministic game-rule math shared by server, prediction and tests:
// knockback and splash (section 11), jump pads and teleporters (section 12).

#pragma once

#include "QMoveTypes.h"

namespace QMove
{
	// knockback = damage x weapon factor, capped at g_max_knockback.
	QMOVECORE_API float KnockbackFromDamage(float Damage, float WeaponFactor, float MaxKnockback);

	// velocity += normalize(Dir) x g_knockback x knockback / 200, plus the knockback timer
	// (clamp(2 x knockback, 50, 200) ms) if no timer is running.
	QMOVECORE_API void ApplyKnockback(PlayerMoveState& State, Vec3 Dir, float Knockback, float GKnockback = 1000.f);

	// Distance from a point to the nearest point of an axis-aligned box (absolute bounds).
	QMOVECORE_API float DistanceToBox(const Vec3& Point, const Vec3& BoxMin, const Vec3& BoxMax);

	// Linear splash falloff: SplashDamage x (1 - Dist / Radius), 0 outside the radius.
	QMOVECORE_API float SplashPoints(float SplashDamage, float Radius, float Dist);

	// Splash push direction: (target origin - explosion point) + (0, 0, g_knockback_z).
	QMOVECORE_API Vec3 SplashKnockbackDir(const Vec3& TargetOrigin, const Vec3& ExplosionPoint, float KnockbackZ);

	// Health damage a player deals to himself: halved (at least 1); dmflags 4 = none.
	QMOVECORE_API int SelfDamageToHealth(int Damage, uint32_t DmFlags);

	// Launch velocity that puts the top of the arc exactly at Target (Quake III jump pad).
	QMOVECORE_API Vec3 JumpPadLaunchVelocity(const Vec3& From, const Vec3& Target, float Gravity);

	// Places the player 1 u above the destination, sets the view, exit speed along the facing
	// and a knockback-type hold timer (section 12).
	QMOVECORE_API void TeleportPlayer(PlayerMoveState& State, const Vec3& DestOrigin, float DestPitch, float DestYaw,
		float ExitSpeed = 400.f, double HoldMs = 160.0);

	namespace DmFlag
	{
		enum : uint32_t
		{
			NoSelfDamage = 4,
			NoFallingDamage = 8,
			NoSelfArmorDamage = 16,
			NoFootsteps = 32,
		};
	}
}
