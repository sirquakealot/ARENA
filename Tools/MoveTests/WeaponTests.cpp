// Weapon, projectile and damage tests (sections 11, 13, 19, 20).

#include "BoxWorld.h"
#include "QRules.h"
#include "QWeapons.h"

#include <cmath>
#include <cstdio>
#include <string>

using namespace QMove;
using namespace QTest;

void Check(const std::string& Name, double Measured, double Expected, double Tolerance, const char* Unit = "");
void CheckTrue(const std::string& Name, bool bCondition, const std::string& Detail = "");

namespace
{
	float AngleBetweenDeg(const Vec3& A, const Vec3& B)
	{
		const float D = Dot(Normalized(A), Normalized(B));
		return RadToDeg(std::acos(D > 1.f ? 1.f : (D < -1.f ? -1.f : D)));
	}

	std::string Fmt(const char* F, double A, double B = 0.0)
	{
		char Buf[160];
		std::snprintf(Buf, sizeof(Buf), F, A, B);
		return Buf;
	}
}

void TestWeapons()
{
	std::printf("\nWeapons, projectiles, damage (Quake Live defaults)\n");
	const WeaponSettings W;
	Vec3 F, R, U;
	AngleVectors(0.f, 0.f, &F, &R, &U);

	// muzzle point: origin + view height + 14 u, whole units
	{
		PlayerMoveState S;
		S.Origin = Vec3(10.3f, 20.6f, 24.125f);
		S.ViewHeight = 26.f;
		const Vec3 M = MuzzlePoint(S, F);
		CheckTrue("muzzle point = origin + view height + 14 u, rounded", M.X == 24.f && M.Y == 21.f && M.Z == 50.f,
			Fmt("(%.1f ...) z %.1f", M.X, M.Z));
	}

	// shotgun: 20 pellets, fixed pattern
	{
		Vec3 Dirs[ShotgunPellets];
		ShotgunDirections(F, R, U, W.SpreadShotgun, Dirs);
		Vec3 Again[ShotgunPellets];
		ShotgunDirections(F, R, U, W.SpreadShotgun, Again);
		bool bSame = true;
		for (int I = 0; I < ShotgunPellets; ++I) { bSame = bSame && Length(Dirs[I] - Again[I]) == 0.f; }
		CheckTrue("shotgun: 20 pellets, identical pattern every shot", bSame, "");
		Check("shotgun inner ring angle (5 pellets)", AngleBetweenDeg(Dirs[0], F), RadToDeg(std::atan(W.SpreadShotgun * ShotgunInnerRing / HitscanRange)), 0.01, "deg");
		Check("shotgun middle ring angle (5 pellets)", AngleBetweenDeg(Dirs[5], F), RadToDeg(std::atan(W.SpreadShotgun * ShotgunMiddleRing / HitscanRange)), 0.01, "deg");
		Check("shotgun outer ring angle (10 pellets)", AngleBetweenDeg(Dirs[ShotgunInnerPellets], F), RadToDeg(std::atan(W.SpreadShotgun / HitscanRange)), 0.01, "deg");
		Check("shotgun outer ring = Quake Live spread 1000 at 8192 u", AngleBetweenDeg(Dirs[19], F), RadToDeg(std::atan(1000.f / 8192.f)), 0.01, "deg");
	}

	// machinegun: deterministic spread, at most ~1.4 degrees
	{
		float MaxAngle = 0.f;
		bool bDeterministic = true;
		for (uint32_t Seed = 1; Seed < 5000; ++Seed)
		{
			const Vec3 D = MachinegunDirection(F, R, U, W.SpreadMachinegun, Seed);
			MaxAngle = std::fmax(MaxAngle, AngleBetweenDeg(D, F));
			bDeterministic = bDeterministic && Length(D - MachinegunDirection(F, R, U, W.SpreadMachinegun, Seed)) == 0.f;
		}
		CheckTrue("machinegun spread is deterministic per seed", bDeterministic, "");
		CheckTrue("machinegun spread at most ~1.4 deg", MaxAngle <= 1.41f && MaxAngle > 1.0f, Fmt("largest %.3f deg of 5000 shots", MaxAngle));
	}

	// ray against the player box
	{
		float Dist = 0.f;
		const bool bHit = RayBox(Vec3(0, 0, 50), Vec3(1, 0, 0), 8192.f, Vec3(485, -15, 0), Vec3(515, 15, 56), Dist);
		Check("ray hits a player box at 485 u", bHit ? Dist : -1.0, 485.0, 0.001, "u");
		CheckTrue("ray passes above a box", !RayBox(Vec3(0, 0, 60), Vec3(1, 0, 0), 8192.f, Vec3(485, -15, 0), Vec3(515, 15, 56), Dist), "");
	}

	// Quake Live hit volumes (g_hitboxes): cylinder 1.0 / 1.1 times the box width, head sphere over the box
	{
		const Vec3 Min(485, -15, 0), Max(515, 15, 56);
		HitShape Q3; Q3.Type = 0;
		HitShape QL2009; QL2009.Type = 1;
		HitShape QL2011; QL2011.Type = 2;
		float Dist = 0.f;
		Check("cylinder 2009: straight on at 485 u", RayPlayer(Vec3(0, 0, 30), Vec3(1, 0, 0), 8192.f, Min, Max, QL2009, Dist) ? Dist : -1.0, 485.0, 0.01, "u");
		Check("cylinder 2011: straight on at 483.5 u", RayPlayer(Vec3(0, 0, 30), Vec3(1, 0, 0), 8192.f, Min, Max, QL2011, Dist) ? Dist : -1.0, 483.5, 0.01, "u");
		Check("cylinder 2009: 14 u off center", RayPlayer(Vec3(0, 14, 30), Vec3(1, 0, 0), 8192.f, Min, Max, QL2009, Dist) ? Dist : -1.0, 500.0 - std::sqrt(225.0 - 196.0), 0.01, "u");
		CheckTrue("box hits 15.5 u off center: no; 2009 cylinder: no", !RayPlayer(Vec3(0, 15.5f, 30), Vec3(1, 0, 0), 8192.f, Min, Max, Q3, Dist)
			&& !RayPlayer(Vec3(0, 15.5f, 30), Vec3(1, 0, 0), 8192.f, Min, Max, QL2009, Dist), "");
		Check("2011 cylinder hits 15.5 u off center", RayPlayer(Vec3(0, 15.5f, 30), Vec3(1, 0, 0), 8192.f, Min, Max, QL2011, Dist) ? Dist : -1.0,
			500.0 - std::sqrt(16.5 * 16.5 - 15.5 * 15.5), 0.01, "u");
		// diagonal past the corner: the box (1.41 times as wide that way) is hit, the cylinder is not
		const Vec3 Diag = Normalized(Vec3(1, 1, 0));
		const Vec3 From = Vec3(500, 0, 30) + Vec3(-Diag.Y, Diag.X, 0) * 18.f - Diag * 300.f;
		CheckTrue("diagonal 18 u off center: box yes, 2009 / 2011 cylinder no", RayPlayer(From, Diag, 8192.f, Min, Max, Q3, Dist)
			&& !RayPlayer(From, Diag, 8192.f, Min, Max, QL2009, Dist) && !RayPlayer(From, Diag, 8192.f, Min, Max, QL2011, Dist), "");
		// the head sticks out above the box
		CheckTrue("1 u above the box: the box misses", !RayPlayer(Vec3(0, 0, 57), Vec3(1, 0, 0), 8192.f, Min, Max, Q3, Dist), "");
		Check("1 u above the box: the 2009 head", RayPlayer(Vec3(0, 0, 57), Vec3(1, 0, 0), 8192.f, Min, Max, QL2009, Dist) ? Dist : -1.0,
			500.0 - std::sqrt(5.5 * 5.5 - 0.5 * 0.5), 0.01, "u");
		CheckTrue("8 u above the box: nothing", !RayPlayer(Vec3(0, 0, 64), Vec3(1, 0, 0), 8192.f, Min, Max, QL2011, Dist), "");
		Check("from above into the head", RayPlayer(Vec3(500, 0, 200), Vec3(0, 0, -1), 8192.f, Min, Max, QL2009, Dist) ? Dist : -1.0, 200.0 - 57.5 - 5.5, 0.01, "u");
	}

	// rocket: 1000 u/s, 50 ms prestep, explodes 10 u back from the wall
	{
		BoxWorld World;
		World.AddBox(Vec3(1000, -500, -500), Vec3(1100, 500, 500));
		Projectile P = LaunchProjectile(static_cast<uint8_t>(Weapon::RocketLauncher), Vec3(0, 0, 0), F, W, 1, 1);
		Vec3 N;
		StepProjectile(P, ProjectilePrestepMs, 800.f, World, W, &N);
		Check("rocket after the 50 ms prestep", P.Pos.X, 50.0, 0.001, "u");
		ProjectileEvent E = ProjectileEvent::Flying;
		int Ticks = 0;
		while (E == ProjectileEvent::Flying && Ticks < 1000)
		{
			E = StepProjectile(P, 1000.0 / 128.0, 800.f, World, W, &N);
			++Ticks;
		}
		CheckTrue("rocket explodes at the wall", E == ProjectileEvent::HitWorld && std::fabs(P.Pos.X - 1000.f) < 0.2f, Fmt("x %.3f", P.Pos.X));
		Check("rocket splash point 10 u back from the impact", ExplosionPoint(P, W).X, P.Pos.X - 10.0, 0.001, "u");
	}

	// g_q3Splash 1: Quake III splash values, knockback factor 1, explosion at the impact
	{
		float Direct, Splash, Radius, Knock, KnockSelf;
		ProjectileValues(static_cast<uint8_t>(Weapon::RocketLauncher), W, Direct, Splash, Radius, Knock, KnockSelf);
		CheckTrue("Quake Live rocket: splash 84 / 120 u, knockback 0.9 / self 1.1", Splash == 84.f && Radius == 120.f && Knock == 0.9f && KnockSelf == 1.1f,
			Fmt("splash %.0f, knockback %.2f", Splash, Knock));
		WeaponSettings Q3 = W;
		Q3.Q3Splash = 1.f;
		ProjectileValues(static_cast<uint8_t>(Weapon::RocketLauncher), Q3, Direct, Splash, Radius, Knock, KnockSelf);
		CheckTrue("g_q3Splash 1 rocket: 100 / 100 / 120 u, knockback 1 / self 1", Direct == 100.f && Splash == 100.f && Radius == 120.f && Knock == 1.f && KnockSelf == 1.f,
			Fmt("splash %.0f, knockback %.2f", Splash, Knock));
		ProjectileValues(static_cast<uint8_t>(Weapon::GrenadeLauncher), Q3, Direct, Splash, Radius, Knock, KnockSelf);
		CheckTrue("g_q3Splash 1 grenade: 100 / 100 / 150 u", Direct == 100.f && Splash == 100.f && Radius == 150.f && Knock == 1.f, "");
		ProjectileValues(static_cast<uint8_t>(Weapon::PlasmaGun), Q3, Direct, Splash, Radius, Knock, KnockSelf);
		CheckTrue("g_q3Splash 1 plasma: 20 / 15 / 20 u", Direct == 20.f && Splash == 15.f && Radius == 20.f && KnockSelf == 1.f, "");
		// Quake Live keeps Quake III's rocket push: knockback from 100 although the splash damage is 84
		Check("Quake Live rocket: splash knockback from 100 (g_splashknockback_rl)", SplashKnockbackBase(static_cast<uint8_t>(Weapon::RocketLauncher), W), 100.0, 0.0);
		Check("Quake Live grenade: splash knockback from its splash damage", SplashKnockbackBase(static_cast<uint8_t>(Weapon::GrenadeLauncher), W), W.SplashGrenade, 0.0);
		Check("Quake Live plasma: splash knockback from its splash damage", SplashKnockbackBase(static_cast<uint8_t>(Weapon::PlasmaGun), W), W.SplashPlasma, 0.0);
		Check("g_q3Splash 1 rocket: knockback from 100", SplashKnockbackBase(static_cast<uint8_t>(Weapon::RocketLauncher), Q3), 100.0, 0.0);
		Check("rocket at the own feet: 100 x 1.10 = 110 -> +550 u/s (110 % of Quake III's push)",
			KnockbackFromDamage(SplashKnockbackBase(static_cast<uint8_t>(Weapon::RocketLauncher), W), W.KnockRocketSelf, W.MaxKnockback) * W.Knockback / 200.f, 550.0, 0.01, "u/s");
		Check("g_max_knockback 120 (Quake Live): quad rocket jump capped at +600 u/s",
			KnockbackFromDamage(SplashKnockbackBase(static_cast<uint8_t>(Weapon::RocketLauncher), W) * W.QuadFactor, W.KnockRocketSelf, W.MaxKnockback) * W.Knockback / 200.f, 600.0, 0.01, "u/s");
		Projectile Rocket;
		Rocket.Weapon = static_cast<uint8_t>(Weapon::RocketLauncher);
		Rocket.Pos = Vec3(500.f, 0.f, 0.f);
		Rocket.Vel = Vec3(1000.f, 0.f, 0.f);
		Check("g_q3Splash 1: rocket explodes at the impact (no offset)", ExplosionPoint(Rocket, Q3).X, 500.0, 0.001, "u");
	}

	// grenade: upward tilt, 65 % bounce, rests below 40 u/s, 2.5 s fuse
	{
		BoxWorld World;
		World.AddBox(Vec3(-10000, -10000, -64), Vec3(10000, 10000, 0));
		Projectile P = LaunchProjectile(static_cast<uint8_t>(Weapon::GrenadeLauncher), Vec3(0, 0, 50), F, W, 2, 1);
		Check("grenade launch angle (direction z + 0.2)", RadToDeg(std::atan2(P.Vel.Z, P.Vel.X)), RadToDeg(std::atan2(0.2f, 1.f)), 0.01, "deg");
		Check("grenade launch speed", Length(P.Vel), 700.0, 0.01, "u/s");
		Vec3 N;
		float SpeedBefore = Length(P.Vel);
		float FirstBounceRatio = 0.f;
		ProjectileEvent E = ProjectileEvent::Flying;
		double TimeMs = 0.0;
		while (E != ProjectileEvent::Expired && TimeMs < 5000.0)
		{
			const Vec3 VelBefore = P.Vel;
			E = StepProjectile(P, 1000.0 / 128.0, 800.f, World, W, &N);
			TimeMs += 1000.0 / 128.0;
			if (E == ProjectileEvent::Bounced && FirstBounceRatio == 0.f)
			{
				SpeedBefore = Length(VelBefore);
				FirstBounceRatio = Length(P.Vel) / SpeedBefore;
			}
		}
		Check("grenade keeps ~65 % speed on the first bounce", FirstBounceRatio, 0.65, 0.03);
		CheckTrue("grenade comes to rest on the floor", P.bResting && P.Pos.Z < 2.f, Fmt("z %.2f", P.Pos.Z));
		Check("grenade fuse", TimeMs, 2500.0, 1000.0 / 128.0, "ms");
	}

	// damage rules (section 20) and vampiric examples (section 19)
	{
		DamageRequest Q;
		Q.Damage = 100.f;
		Q.Health = 100;
		Q.Armor = 100;
		DamageResult D = ComputeDamage(Q);
		CheckTrue("100 damage on 100 health / 100 armor: armor 66, health 34", D.ArmorLoss == 66 && D.HealthLoss == 34,
			Fmt("armor %.0f health %.0f", D.ArmorLoss, D.HealthLoss));
		Check("  vampiric 0.75 heal", 0.75 * EffectiveDamage(D, 100), 75.0, 0.001, "hp");

		Q = DamageRequest();
		Q.Damage = 80.f;
		Q.Health = 100;
		Check("80 rail on 100 health: vampiric 0.75 heal", 0.75 * EffectiveDamage(ComputeDamage(Q), 100), 60.0, 0.001, "hp");
		Q.Damage = 100.f;
		Q.Health = 30;
		Check("100 rocket on 30 health (no overkill): vampiric heal", 0.75 * EffectiveDamage(ComputeDamage(Q), 30), 22.5, 0.001, "hp");

		Q = DamageRequest();
		Q.Damage = 84.f;
		Q.bSelf = true;
		Q.bSplash = true;
		Q.Health = 125;
		Check("own rocket splash 84: self damage (halved)", ComputeDamage(Q).HealthLoss, 42.0, 0.0, "hp");
		Q.DmFlags = 60;
		CheckTrue("own rocket with dmflags 60: no self damage", ComputeDamage(Q).bBlocked, "");

		Q = DamageRequest();
		Q.Damage = 100.f;
		Q.bTeammate = true;
		CheckTrue("teammate, friendly fire off: no damage", ComputeDamage(Q).bBlocked, "");
		Q = DamageRequest();
		Q.Damage = 100.f;
		Q.bSplash = true;
		Q.bBattleSuit = true;
		CheckTrue("battle suit blocks splash damage", ComputeDamage(Q).bBlocked, "");

		Check("railgun knockback on the target (80 x 0.85 -> 68)", KnockbackFromDamage(W.DamageRailgun, W.KnockRailgun, W.MaxKnockback) * W.Knockback / 200.f,
			340.0, 0.01, "u/s");
		Check("quad rocket direct hit damage", W.DamageRocket * W.QuadFactor, 300.0, 0.0, "hp");
	}

	// lag compensation (section 9): rewind to what the shooter saw, capped at sv_maxRewind
	{
		const uint32_t Now = 1000000u * 16u;
		Check("rewind: shooter saw the others 60 ms ago", RewindMs(Now, Now - 60u * 16u, 100.0), 60.0, 0.0, "ms");
		Check("rewind: 180 ms is capped at sv_maxRewind 100", RewindMs(Now, Now - 180u * 16u, 100.0), 100.0, 0.0, "ms");
		Check("rewind: sv_maxRewind 0 turns it off", RewindMs(Now, Now - 60u * 16u, 0.0), 0.0, 0.0, "ms");
		Check("rewind: no view time = no rewind", RewindMs(Now, 0u, 100.0), 0.0, 0.0, "ms");
		Check("rewind: across the clock wrap", RewindMs(40u * 16u, 0u - 20u * 16u, 100.0), 60.0, 0.0, "ms");

		BoxHistory History;
		for (int I = 0; I <= 128; ++I)
		{
			// a target strafing at 320 u/s along +Y, one record per 128 Hz tick
			const float Y = 320.f * static_cast<float>(I) / 128.f;
			History.Record(I * 1000.0 / 128.0, Vec3(-15.f, Y - 15.f, -24.f), Vec3(15.f, Y + 15.f, 32.f), 1);
		}
		Vec3 Min, Max;
		History.At(500.0, Min, Max);
		Check("box history: position 500 ms back in time (interpolated)", (Min.Y + Max.Y) * 0.5, 160.0, 0.001, "u");
		History.At(5000.0, Min, Max);
		Check("box history: newer than the newest record = newest", (Min.Y + Max.Y) * 0.5, 320.0, 0.001, "u");
		History.Record(1008.0, Vec3(985.f, -15.f, -24.f), Vec3(1015.f, 15.f, 32.f), 2); // teleported
		History.At(1004.0, Min, Max);
		Check("box history: never interpolated across a teleport", (Min.Y + Max.Y) * 0.5, 320.0, 0.001, "u");
		for (int I = 0; I < 400; ++I)
		{
			History.Record(2000.0 + I, Vec3(), Vec3(), 2);
		}
		CheckTrue("box history keeps the last 256 records", History.Num() == BoxHistory::Capacity, "");
	}
}
