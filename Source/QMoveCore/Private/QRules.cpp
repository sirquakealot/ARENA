#include "QRules.h"

#include "QPmove.h"

#include <algorithm>
#include <cmath>

namespace QMove
{
	float KnockbackFromDamage(float Damage, float WeaponFactor, float MaxKnockback)
	{
		const float Knockback = Damage * WeaponFactor;
		return MaxKnockback > 0.f ? std::min(Knockback, MaxKnockback) : Knockback;
	}

	void ApplyKnockback(PlayerMoveState& State, Vec3 Dir, float Knockback, float GKnockback)
	{
		constexpr float Mass = 200.f;
		if (Knockback <= 0.f || Normalize(Dir) <= 0.f)
		{
			return;
		}
		State.Velocity += Dir * (GKnockback * Knockback / Mass);
		// lifted off the ground: a jump right after this still counts (QMove::Step, pm_splashJumpWindow)
		if (State.OnGround() && Dir.Z > 0.f)
		{
			State.KickoffTime = State.CommandTime;
		}

		// timer so the victim can't cancel the push right away
		if (State.PmTime <= 0.0)
		{
			State.PmTime = std::clamp(2.0 * static_cast<double>(Knockback), 50.0, 200.0);
			State.Flags |= PmFlag::TimeKnockback;
		}
	}

	float DistanceToBox(const Vec3& Point, const Vec3& BoxMin, const Vec3& BoxMax)
	{
		auto AxisGap = [](float P, float Lo, float Hi) { return P < Lo ? Lo - P : (P > Hi ? P - Hi : 0.f); };
		const Vec3 Gap(AxisGap(Point.X, BoxMin.X, BoxMax.X), AxisGap(Point.Y, BoxMin.Y, BoxMax.Y), AxisGap(Point.Z, BoxMin.Z, BoxMax.Z));
		return Length(Gap);
	}

	float SplashPoints(float SplashDamage, float Radius, float Dist)
	{
		if (Radius <= 0.f || Dist >= Radius)
		{
			return 0.f;
		}
		return SplashDamage * (1.f - Dist / Radius);
	}

	Vec3 SplashKnockbackDir(const Vec3& TargetOrigin, const Vec3& ExplosionPoint, float KnockbackZ)
	{
		Vec3 Dir = TargetOrigin - ExplosionPoint;
		Dir.Z += KnockbackZ;
		return Dir;
	}

	int SelfDamageToHealth(int Damage, uint32_t DmFlags)
	{
		if ((DmFlags & DmFlag::NoSelfDamage) || Damage <= 0)
		{
			return 0;
		}
		return std::max(1, static_cast<int>(static_cast<float>(Damage) * 0.5f));
	}

	Vec3 JumpPadLaunchVelocity(const Vec3& From, const Vec3& Target, float Gravity)
	{
		const float Height = std::max(Target.Z - From.Z, 1.f);
		const float Time = std::sqrt(2.f * Height / Gravity);
		Vec3 Flat(Target.X - From.X, Target.Y - From.Y, 0.f);
		const float Dist = Normalize(Flat);
		Vec3 Velocity = Flat * (Dist / Time);
		Velocity.Z = Time * Gravity;
		return Velocity;
	}

	void TeleportPlayer(PlayerMoveState& State, const Vec3& DestOrigin, float DestPitch, float DestYaw, float ExitSpeed, double HoldMs)
	{
		State.Origin = DestOrigin;
		State.Origin.Z += 1.f;

		Vec3 Facing;
		AngleVectors(DestPitch, DestYaw, &Facing, nullptr, nullptr);
		State.Velocity = Facing * ExitSpeed;

		State.PmTime = HoldMs;
		State.Flags |= PmFlag::TimeKnockback;
		State.GroundEntity = EntityNone;
		ForceViewAngles(State, DestPitch, DestYaw);
	}
}
