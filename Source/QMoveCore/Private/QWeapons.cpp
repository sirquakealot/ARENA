#include "QWeapons.h"

#include <algorithm>
#include <cmath>

namespace QMove
{
	const WeaponCvarBinding* GetWeaponCvarBindings(int& OutCount)
	{
		static const WeaponCvarBinding Bindings[] = {
			{ "g_damage_g", &WeaponSettings::DamageGauntlet, "Gauntlet damage per hit." },
			{ "g_damage_mg", &WeaponSettings::DamageMachinegun, "Machinegun damage per bullet." },
			{ "g_damage_sg", &WeaponSettings::DamageShotgun, "Shotgun damage per inner-ring pellet." },
			{ "g_damage_sg_outer", &WeaponSettings::DamageShotgunOuter, "Shotgun damage per outer-ring pellet." },
			{ "g_damage_gl", &WeaponSettings::DamageGrenade, "Grenade direct damage." },
			{ "g_damage_rl", &WeaponSettings::DamageRocket, "Rocket direct damage." },
			{ "g_damage_lg", &WeaponSettings::DamageLightning, "Lightning damage per 50 ms." },
			{ "g_damage_rg", &WeaponSettings::DamageRailgun, "Railgun damage." },
			{ "g_damage_pg", &WeaponSettings::DamagePlasma, "Plasma direct damage." },
			{ "g_splashdamage_gl", &WeaponSettings::SplashGrenade, "Grenade splash damage." },
			{ "g_splashradius_gl", &WeaponSettings::SplashRadiusGrenade, "Grenade splash radius (u)." },
			{ "g_splashdamage_rl", &WeaponSettings::SplashRocket, "Rocket splash damage." },
			{ "g_splashknockback_rl", &WeaponSettings::SplashKnockRocket,
				"Rocket splash value the knockback comes from (falls off like the damage). Quake Live: 100 like Quake III, while the damage is g_splashdamage_rl 84. 84 = knockback from the damage." },
			{ "g_splashradius_rl", &WeaponSettings::SplashRadiusRocket, "Rocket splash radius (u)." },
			{ "g_splashdamage_pg", &WeaponSettings::SplashPlasma, "Plasma splash damage." },
			{ "g_splashradius_pg", &WeaponSettings::SplashRadiusPlasma, "Plasma splash radius (u)." },
			{ "g_velocity_gl", &WeaponSettings::VelocityGrenade, "Grenade speed (u/s)." },
			{ "g_velocity_rl", &WeaponSettings::VelocityRocket, "Rocket speed (u/s)." },
			{ "g_velocity_pg", &WeaponSettings::VelocityPlasma, "Plasma speed (u/s)." },
			{ "g_knockback_g", &WeaponSettings::KnockGauntlet, "Gauntlet knockback factor." },
			{ "g_knockback_mg", &WeaponSettings::KnockMachinegun, "Machinegun knockback factor." },
			{ "g_knockback_sg", &WeaponSettings::KnockShotgun, "Shotgun knockback factor." },
			{ "g_knockback_gl", &WeaponSettings::KnockGrenade, "Grenade knockback factor." },
			{ "g_knockback_rl", &WeaponSettings::KnockRocket, "Rocket knockback factor on others." },
			{ "g_knockback_rl_self", &WeaponSettings::KnockRocketSelf, "Rocket knockback factor on yourself." },
			{ "g_knockback_lg", &WeaponSettings::KnockLightning, "Lightning knockback factor." },
			{ "g_knockback_rg", &WeaponSettings::KnockRailgun, "Railgun knockback factor." },
			{ "g_knockback_pg", &WeaponSettings::KnockPlasma, "Plasma knockback factor on others." },
			{ "g_knockback_pg_self", &WeaponSettings::KnockPlasmaSelf, "Plasma knockback factor on yourself." },
			{ "g_knockback", &WeaponSettings::Knockback, "Knockback strength (Quake g_knockback)." },
			{ "g_max_knockback", &WeaponSettings::MaxKnockback, "Knockback cap per hit." },
			{ "g_knockback_z", &WeaponSettings::KnockbackZ, "Extra upward offset of splash knockback on others (u)." },
			{ "g_knockback_z_self", &WeaponSettings::KnockbackZSelf, "Extra upward offset of splash knockback on the shooter (u, rocket jumps)." },
			{ "g_quadfactor", &WeaponSettings::QuadFactor, "Quad damage factor." },
			{ "g_rocketsplashOffset", &WeaponSettings::RocketSplashOffset, "Rocket explosion point along the flight (u, negative = back)." },
			{ "g_range_lg", &WeaponSettings::RangeLightning, "Lightning gun range (u)." },
			{ "g_spread_mg", &WeaponSettings::SpreadMachinegun, "Machinegun spread (u at 8192 u)." },
			{ "g_spread_sg", &WeaponSettings::SpreadShotgun, "Shotgun outer ring spread (u at 8192 u)." },
			{ "g_fuse_gl", &WeaponSettings::GrenadeFuseMs, "Grenade fuse (ms)." },
			{ "g_q3Splash", &WeaponSettings::Q3Splash, "1 = original Quake III splash damage and knockback for rocket, grenade and plasma (rocket splash 100 instead of 84, knockback factor 1 on everyone, explosion exactly at the impact); 0 = Quake Live (g_splashdamage_* / g_knockback_*)." },
			{ "g_projectileTeleport", &WeaponSettings::ProjectileTeleport, "1 = rockets, grenades and plasma fly through teleporters and come out at the destination (own; Quake: 0)." },
			{ "g_grenadeJumpPads", &WeaponSettings::GrenadeJumpPads, "1 = jump pads throw grenades like players (own; Quake: 0)." },
			{ "g_portalKeepAngle", &WeaponSettings::PortalKeepAngle, "1 = rockets, grenades and plasma leave a portal at the angle they flew in (like the game Portal); 0 = straight out of it." },
			{ "g_teleportKeepAngle", &WeaponSettings::TeleportKeepAngle, "1 = rockets, grenades and plasma leave a map teleporter at the angle they flew into it (up / down, left / right of its side); 0 = straight out in the destination's direction." },
		};
		OutCount = static_cast<int>(sizeof(Bindings) / sizeof(Bindings[0]));
		return Bindings;
	}

	Vec3 MuzzlePoint(const PlayerMoveState& State, const Vec3& Forward)
	{
		Vec3 Muzzle = State.Origin;
		Muzzle.Z += State.ViewHeight;
		Muzzle += Forward * MuzzleForward;
		Muzzle.X = std::nearbyint(Muzzle.X);
		Muzzle.Y = std::nearbyint(Muzzle.Y);
		Muzzle.Z = std::nearbyint(Muzzle.Z);
		return Muzzle;
	}

	void ShotgunDirections(const Vec3& Forward, const Vec3& Right, const Vec3& Up, float Spread, Vec3 Out[ShotgunPellets])
	{
		// Quake Live: three rings around the crosshair, none in the center. Inner ring 5 pellets (a pentagon
		// pointing up), middle ring 5 turned by half a step between them, outer ring 10 between those.
		int N = 0;
		auto Ring = [&](int Count, float Radius, float FirstDeg)
		{
			for (int I = 0; I < Count; ++I)
			{
				const float A = DegToRad(FirstDeg + 360.f * static_cast<float>(I) / static_cast<float>(Count));
				Out[N++] = Normalized(Forward * HitscanRange + Right * (std::cos(A) * Spread * Radius) + Up * (std::sin(A) * Spread * Radius));
			}
		};
		Ring(5, ShotgunInnerRing, 90.f);
		Ring(5, ShotgunMiddleRing, 126.f);
		Ring(10, 1.f, 108.f);
	}

	Vec3 MachinegunDirection(const Vec3& Forward, const Vec3& Right, const Vec3& Up, float Spread, uint32_t Seed)
	{
		uint32_t S = Seed * 2654435761u + 0x9E3779B9u;
		auto Next = [&S]()
		{
			S ^= S << 13;
			S ^= S >> 17;
			S ^= S << 5;
			return static_cast<float>(S & 0xFFFFFF) / 16777216.f;
		};
		const float R = Next() * 2.f * kPi;
		const float U = std::sin(R) * (Next() * 2.f - 1.f) * Spread * 16.f;
		const float V = std::cos(R) * (Next() * 2.f - 1.f) * Spread * 16.f;
		return Normalized(Forward * (HitscanRange * 16.f) + Right * V + Up * U);
	}

	bool RayBox(const Vec3& Start, const Vec3& Dir, float MaxDist, const Vec3& BoxMin, const Vec3& BoxMax, float& OutDist)
	{
		float Enter = 0.f;
		float Exit = MaxDist;
		const float S[3] = { Start.X, Start.Y, Start.Z };
		const float D[3] = { Dir.X, Dir.Y, Dir.Z };
		const float Lo[3] = { BoxMin.X, BoxMin.Y, BoxMin.Z };
		const float Hi[3] = { BoxMax.X, BoxMax.Y, BoxMax.Z };
		for (int Axis = 0; Axis < 3; ++Axis)
		{
			if (std::fabs(D[Axis]) < 1e-8f)
			{
				if (S[Axis] < Lo[Axis] || S[Axis] > Hi[Axis])
				{
					return false;
				}
				continue;
			}
			float T0 = (Lo[Axis] - S[Axis]) / D[Axis];
			float T1 = (Hi[Axis] - S[Axis]) / D[Axis];
			if (T0 > T1)
			{
				std::swap(T0, T1);
			}
			Enter = std::max(Enter, T0);
			Exit = std::min(Exit, T1);
			if (Enter > Exit)
			{
				return false;
			}
		}
		OutDist = Enter;
		return true;
	}

	bool RayCylinder(const Vec3& Start, const Vec3& Dir, float MaxDist, float CenterX, float CenterY, float Radius, float ZMin, float ZMax, float& OutDist)
	{
		float Enter = 0.f;
		float Exit = MaxDist;
		// the height
		if (std::fabs(Dir.Z) < 1e-8f)
		{
			if (Start.Z < ZMin || Start.Z > ZMax)
			{
				return false;
			}
		}
		else
		{
			float T0 = (ZMin - Start.Z) / Dir.Z;
			float T1 = (ZMax - Start.Z) / Dir.Z;
			if (T0 > T1)
			{
				std::swap(T0, T1);
			}
			Enter = std::max(Enter, T0);
			Exit = std::min(Exit, T1);
		}
		// the circle seen from above
		const float Dx = Start.X - CenterX;
		const float Dy = Start.Y - CenterY;
		const float A = Dir.X * Dir.X + Dir.Y * Dir.Y;
		const float C = Dx * Dx + Dy * Dy - Radius * Radius;
		if (A < 1e-8f)
		{
			if (C > 0.f)
			{
				return false; // straight up or down beside the cylinder
			}
		}
		else
		{
			const float B = 2.f * (Dx * Dir.X + Dy * Dir.Y);
			const float Disc = B * B - 4.f * A * C;
			if (Disc < 0.f)
			{
				return false;
			}
			const float Root = std::sqrt(Disc);
			Enter = std::max(Enter, (-B - Root) / (2.f * A));
			Exit = std::min(Exit, (-B + Root) / (2.f * A));
		}
		if (Enter > Exit)
		{
			return false;
		}
		OutDist = Enter;
		return true;
	}

	bool RaySphere(const Vec3& Start, const Vec3& Dir, float MaxDist, const Vec3& Center, float Radius, float& OutDist)
	{
		const Vec3 D = Start - Center;
		const float A = Dir.X * Dir.X + Dir.Y * Dir.Y + Dir.Z * Dir.Z;
		const float B = 2.f * (D.X * Dir.X + D.Y * Dir.Y + D.Z * Dir.Z);
		const float C = D.X * D.X + D.Y * D.Y + D.Z * D.Z - Radius * Radius;
		if (A < 1e-8f)
		{
			return false;
		}
		const float Disc = B * B - 4.f * A * C;
		if (Disc < 0.f)
		{
			return false;
		}
		const float Root = std::sqrt(Disc);
		const float Enter = std::max(0.f, (-B - Root) / (2.f * A));
		const float Exit = std::min(MaxDist, (-B + Root) / (2.f * A));
		if (Enter > Exit)
		{
			return false;
		}
		OutDist = Enter;
		return true;
	}

	bool RayPlayer(const Vec3& Start, const Vec3& Dir, float MaxDist, const Vec3& BoxMin, const Vec3& BoxMax, const HitShape& Shape, float& OutDist)
	{
		if (Shape.Type <= 0)
		{
			return RayBox(Start, Dir, MaxDist, BoxMin, BoxMax, OutDist);
		}
		const float CenterX = (BoxMin.X + BoxMax.X) * 0.5f;
		const float CenterY = (BoxMin.Y + BoxMax.Y) * 0.5f;
		const float Radius = (BoxMax.X - BoxMin.X) * 0.5f * Shape.Scale();
		float Best = MaxDist;
		bool bHit = false;
		float Dist = 0.f;
		if (RayCylinder(Start, Dir, Best, CenterX, CenterY, Radius, BoxMin.Z, BoxMax.Z, Dist))
		{
			Best = Dist;
			bHit = true;
		}
		if (Shape.HeadRadius > 0.f
			&& RaySphere(Start, Dir, Best, Vec3(CenterX, CenterY, BoxMax.Z + Shape.HeadAbove), Shape.HeadRadius * Shape.Scale(), Dist) && Dist <= Best)
		{
			Best = Dist;
			bHit = true;
		}
		if (bHit)
		{
			OutDist = Best;
		}
		return bHit;
	}

	double RewindMs(uint32_t NowTime16, uint32_t ViewTime16, double MaxRewindMs)
	{
		if (ViewTime16 == 0)
		{
			return 0.0;
		}
		const double Behind = static_cast<double>(static_cast<int32_t>(NowTime16 - ViewTime16)) / 16.0;
		return std::clamp(Behind, 0.0, std::max(MaxRewindMs, 0.0));
	}

	void BoxHistory::Record(double TimeMs, const Vec3& Min, const Vec3& Max, uint8_t ResetCount)
	{
		if (Count > 0 && FromNewest(0).TimeMs >= TimeMs)
		{
			// same server frame (or a clock step back): the newest state replaces it
			Entry& Newest = Entries[(Head - 1 + Capacity) % Capacity];
			Newest = Entry{ Newest.TimeMs, Min, Max, ResetCount };
			return;
		}
		Entries[Head] = Entry{ TimeMs, Min, Max, ResetCount };
		Head = (Head + 1) % Capacity;
		Count = std::min(Count + 1, Capacity);
	}

	bool BoxHistory::At(double TimeMs, Vec3& OutMin, Vec3& OutMax) const
	{
		if (Count == 0)
		{
			return false;
		}
		const Entry* Newer = &FromNewest(0);
		if (TimeMs >= Newer->TimeMs)
		{
			OutMin = Newer->Min;
			OutMax = Newer->Max;
			return true;
		}
		for (int I = 1; I < Count; ++I)
		{
			const Entry& Older = FromNewest(I);
			if (Older.TimeMs <= TimeMs)
			{
				if (Older.ResetCount != Newer->ResetCount)
				{
					// teleported at the newer record: until then the player was still at the old place
					OutMin = Older.Min;
					OutMax = Older.Max;
					return true;
				}
				const float Alpha = static_cast<float>((TimeMs - Older.TimeMs) / std::max(Newer->TimeMs - Older.TimeMs, 1e-6));
				OutMin = Older.Min + (Newer->Min - Older.Min) * Alpha;
				OutMax = Older.Max + (Newer->Max - Older.Max) * Alpha;
				return true;
			}
			Newer = &Older;
		}
		OutMin = Newer->Min; // older than everything recorded
		OutMax = Newer->Max;
		return true;
	}

	void ProjectileValues(uint8_t WeaponIndex, const WeaponSettings& W, float& Direct, float& Splash, float& Radius, float& Knock, float& KnockSelf)
	{
		switch (static_cast<QMove::Weapon>(WeaponIndex))
		{
		case Weapon::GrenadeLauncher:
			Direct = W.DamageGrenade; Splash = W.SplashGrenade; Radius = W.SplashRadiusGrenade; Knock = W.KnockGrenade; KnockSelf = W.KnockGrenade;
			break;
		case Weapon::PlasmaGun:
			Direct = W.DamagePlasma; Splash = W.SplashPlasma; Radius = W.SplashRadiusPlasma; Knock = W.KnockPlasma; KnockSelf = W.KnockPlasmaSelf;
			break;
		default:
			Direct = W.DamageRocket; Splash = W.SplashRocket; Radius = W.SplashRadiusRocket; Knock = W.KnockRocket; KnockSelf = W.KnockRocketSelf;
			break;
		}
		if (W.Q3Splash != 0.f)
		{
			// Quake III Arena: rocket 100 / 100 / 120, grenade 100 / 100 / 150, plasma 20 / 15 / 20 (direct / splash /
			// radius); the knockback is the damage itself for everyone, the shooter included
			switch (static_cast<QMove::Weapon>(WeaponIndex))
			{
			case Weapon::GrenadeLauncher: Direct = 100.f; Splash = 100.f; Radius = 150.f; break;
			case Weapon::PlasmaGun: Direct = 20.f; Splash = 15.f; Radius = 20.f; break;
			default: Direct = 100.f; Splash = 100.f; Radius = 120.f; break;
			}
			Knock = 1.f;
			KnockSelf = 1.f;
		}
	}

	float SplashKnockbackBase(uint8_t WeaponIndex, const WeaponSettings& W)
	{
		const bool bQ3 = W.Q3Splash != 0.f;
		switch (static_cast<QMove::Weapon>(WeaponIndex))
		{
		case Weapon::GrenadeLauncher: return bQ3 ? 100.f : W.SplashGrenade;
		case Weapon::PlasmaGun: return bQ3 ? 15.f : W.SplashPlasma;
		default: return bQ3 ? 100.f : W.SplashKnockRocket;
		}
	}

	Projectile LaunchProjectile(uint8_t WeaponIndex, const Vec3& Muzzle, const Vec3& Forward, const WeaponSettings& W, uint32_t Id, int32_t Owner)
	{
		Projectile P;
		P.Id = Id;
		P.Weapon = WeaponIndex;
		P.Owner = Owner;
		P.Pos = Muzzle;
		Vec3 Dir = Forward;
		float Speed = W.VelocityRocket;
		if (WeaponIndex == static_cast<uint8_t>(Weapon::GrenadeLauncher))
		{
			Dir.Z += 0.2f; // grenades leave with an upward tilt
			Normalize(Dir);
			Speed = W.VelocityGrenade;
		}
		else if (WeaponIndex == static_cast<uint8_t>(Weapon::PlasmaGun))
		{
			Speed = W.VelocityPlasma;
		}
		P.Vel = Dir * Speed;
		return P;
	}

	ProjectileEvent StepProjectile(Projectile& P, double Ms, float Gravity, ITraceProvider& World, const WeaponSettings& W, Vec3* OutNormal)
	{
		const bool bGrenade = P.Weapon == static_cast<uint8_t>(Weapon::GrenadeLauncher);
		P.AgeMs += Ms;
		const double Lifetime = bGrenade ? static_cast<double>(W.GrenadeFuseMs)
			: (P.Weapon == static_cast<uint8_t>(Weapon::PlasmaGun) ? PlasmaLifetimeMs : RocketLifetimeMs);

		if (!P.bResting)
		{
			const float Dt = static_cast<float>(Ms * 0.001);
			Vec3 End = P.Pos + P.Vel * Dt;
			Vec3 NewVel = P.Vel;
			if (bGrenade)
			{
				End.Z -= 0.5f * Gravity * Dt * Dt;
				NewVel.Z -= Gravity * Dt;
			}

			TraceResult Hit;
			World.Trace(Hit, P.Pos, End, Vec3(), Vec3());
			if (Hit.bStartSolid || Hit.Fraction < 1.f)
			{
				const Vec3 N = Hit.bStartSolid ? -Normalized(P.Vel) : Hit.Normal;
				if (OutNormal)
				{
					*OutNormal = N;
				}
				if (!bGrenade || Hit.bStartSolid)
				{
					P.Pos = Hit.bStartSolid ? P.Pos : Hit.EndPos;
					return ProjectileEvent::HitWorld;
				}
				// grenade: reflect the velocity it had at the impact, keep 65 %, rest on floors when slow
				Vec3 ImpactVel = P.Vel;
				ImpactVel.Z -= Gravity * Dt * Hit.Fraction;
				const float D = Dot(ImpactVel, N);
				Vec3 Reflected = (ImpactVel - N * (2.f * D)) * GrenadeBounceKeep;
				P.Pos = Hit.EndPos + N; // 1 u off the surface
				if (N.Z > 0.2f && Length(Reflected) < GrenadeRestSpeed)
				{
					P.Vel = Vec3();
					P.bResting = true;
				}
				else
				{
					P.Vel = Reflected;
				}
				return P.AgeMs >= Lifetime ? ProjectileEvent::Expired : ProjectileEvent::Bounced;
			}
			P.Pos = End;
			P.Vel = NewVel;
		}
		return P.AgeMs >= Lifetime ? ProjectileEvent::Expired : ProjectileEvent::Flying;
	}

	Vec3 ExplosionPoint(const Projectile& P, const WeaponSettings& W)
	{
		if (P.Weapon == static_cast<uint8_t>(Weapon::RocketLauncher) && Length(P.Vel) > 0.f && W.Q3Splash == 0.f)
		{
			return P.Pos + Normalized(P.Vel) * W.RocketSplashOffset;
		}
		return P.Pos;
	}

	DamageResult ComputeDamage(const DamageRequest& Request)
	{
		DamageResult R;
		float Damage = Request.Damage;

		// 3. teammates with friendly fire off take no damage (knockback was already applied)
		if (Request.bTeammate && !Request.bSelf && !Request.bFriendlyFire)
		{
			R.bBlocked = true;
			return R;
		}
		// 4. battle suit: no splash or falling damage, everything else halved
		if (Request.bBattleSuit)
		{
			if (Request.bSplash || Request.bFalling)
			{
				R.bBlocked = true;
				return R;
			}
			Damage *= 0.5f;
		}
		int Take = static_cast<int>(Damage);
		bool bNoHealth = false;
		bool bNoArmor = false;
		// 5. self damage is halved; dmflags 4 = no health loss, 16 = no armor loss
		if (Request.bSelf)
		{
			Take = static_cast<int>(static_cast<float>(Take) * 0.5f);
			bNoHealth = (Request.DmFlags & 4u) != 0;
			bNoArmor = (Request.DmFlags & 16u) != 0;
			if (bNoHealth && bNoArmor)
			{
				R.bBlocked = true;
				return R;
			}
		}
		// 6. at least 1
		Take = std::max(Take, 1);
		// 7. armor absorbs ceil(66 %), at most what is left
		int Save = 0;
		if (!bNoArmor && Request.Armor > 0)
		{
			Save = std::min(static_cast<int>(std::ceil(0.66f * static_cast<float>(Take))), Request.Armor);
		}
		R.ArmorLoss = Save;
		// 8. the rest hits health
		R.HealthLoss = bNoHealth ? 0 : Take - Save;
		return R;
	}

	int EffectiveDamage(const DamageResult& Result, int HealthBefore)
	{
		return Result.ArmorLoss + std::min(Result.HealthLoss, std::max(HealthBefore, 0));
	}
}
