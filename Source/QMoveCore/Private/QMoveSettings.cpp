#include "QMoveSettings.h"

#include <cctype>
#include <cstring>

namespace QMove
{
	float MoveSettings::ReloadFor(uint8_t WeaponIndex) const
	{
		switch (static_cast<Weapon>(WeaponIndex))
		{
		case Weapon::Gauntlet: return ReloadGauntlet;
		case Weapon::Machinegun: return ReloadMachinegun;
		case Weapon::Shotgun: return ReloadShotgun;
		case Weapon::GrenadeLauncher: return ReloadGrenade;
		case Weapon::RocketLauncher: return ReloadRocket;
		case Weapon::LightningGun: return ReloadLightning;
		case Weapon::Railgun: return ReloadRailgun;
		case Weapon::PlasmaGun: return ReloadPlasma;
		default: return 100.f;
		}
	}

	void ApplyPreset(Preset P, MoveSettings& S)
	{
		const bool bPql = P == Preset::PQL;
		auto Pick = [bPql](float Vql, float Pql) { return bPql ? Pql : Vql; };

		//                                                  VQL      PQL
		S.JumpVelocity = Pick(275.f, 275.f);
		S.StepHeight = Pick(22.f, 22.f);
		S.WalkAccel = Pick(10.f, 15.f);
		S.WalkFriction = Pick(6.f, 8.f);
		S.CircleStrafeFriction = Pick(6.f, 8.f);
		S.AirAccel = Pick(1.f, 1.f);
		S.AirStopAccel = Pick(1.f, 2.5f);
		S.StrafeAccel = Pick(1.f, 70.f);
		S.WishSpeed = Pick(400.f, 30.f);
		S.AirControl = Pick(0.f, 1.f);
		S.AutoHop = Pick(1.f, 1.f);
		S.JumpTimeDeltaMin = Pick(100.f, 100.f);
		S.ChainJump = Pick(1.f, 1.f);
		S.ChainJumpVelocity = Pick(110.f, 110.f);
		S.JumpVelocityTimeThreshold = Pick(500.f, 500.f);
		S.JumpVelocityTimeThresholdOffset = Pick(0.6f, 0.6f);
		S.JumpVelocityScaleAdd = Pick(0.4f, 0.4f);
		S.JumpVelocityMax = Pick(700.f, 700.f);
		S.StepJump = Pick(1.f, 1.f);
		S.StepJumpVelocity = Pick(48.f, 48.f);
		S.CrouchStepJump = Pick(0.f, 0.f);
		S.RampJump = Pick(0.f, 1.f);
		S.RampJumpScale = Pick(1.f, 1.f);
		S.AirSteps = Pick(1.f, 1.f);
		S.AirStepFriction = Pick(0.03f, 0.03f);
		S.CrouchSlide = Pick(0.f, 1.f);
		S.CrouchSlideTime = Pick(2000.f, 2000.f);
		S.CrouchSlideFriction = Pick(0.5f, 0.5f);
		S.DoubleJump = 0.f;
		S.BunnyHop = 0.f;
		S.NoPlayerClip = 0.f;
		S.WaterSwimScale = Pick(0.6f, 0.6f);
		S.WaterWadeScale = Pick(0.8f, 0.8f);
		S.WeaponDropTime = Pick(10.f, 10.f);
		S.WeaponRaiseTime = Pick(10.f, 10.f);
		S.SnapVelocity = 0.f;
		S.JumpScalesWishSpeed = 0.f;
	}

	const char* PresetName(Preset P)
	{
		return P == Preset::PQL ? "PQL" : "VQL";
	}

	bool ParsePreset(const char* Name, Preset& Out)
	{
		if (!Name)
		{
			return false;
		}
		char Upper[8] = {};
		for (int I = 0; I < 7 && Name[I]; ++I)
		{
			Upper[I] = static_cast<char>(std::toupper(static_cast<unsigned char>(Name[I])));
		}
		if (std::strcmp(Upper, "VQL") == 0) { Out = Preset::VQL; return true; }
		if (std::strcmp(Upper, "PQL") == 0) { Out = Preset::PQL; return true; }
		return false;
	}

	const CvarBinding* GetCvarBindings(int& OutCount)
	{
		static const CvarBinding Bindings[] = {
			{ "g_speed", &MoveSettings::Speed, false, "Ground speed (u/s)." },
			{ "g_gravity", &MoveSettings::Gravity, false, "Gravity (u/s^2)." },
			{ "pm_stopspeed", &MoveSettings::StopSpeed, false, "Friction control speed." },
			{ "pm_duckScale", &MoveSettings::DuckScale, false, "Crouched speed factor." },
			{ "pm_wateraccelerate", &MoveSettings::WaterAccelerate, false, "Swim acceleration." },
			{ "pm_waterfriction", &MoveSettings::WaterFriction, false, "Water friction per water level." },
			{ "pm_flyaccelerate", &MoveSettings::FlyAccelerate, false, "Flight powerup acceleration." },
			{ "pm_flightfriction", &MoveSettings::FlightFriction, false, "Flight powerup friction." },
			{ "pm_spectatorfriction", &MoveSettings::SpectatorFriction, false, "Spectator friction." },

			{ "pmove_JumpVelocity", &MoveSettings::JumpVelocity, true, "Jump velocity (u/s)." },
			{ "pmove_StepHeight", &MoveSettings::StepHeight, true, "Highest step climbed without jumping (u)." },
			{ "pmove_WalkAccel", &MoveSettings::WalkAccel, true, "Ground acceleration." },
			{ "pmove_WalkFriction", &MoveSettings::WalkFriction, true, "Ground friction." },
			{ "pmove_CircleStrafeFriction", &MoveSettings::CircleStrafeFriction, true, "Ground friction while forward and strafe are held." },
			{ "pmove_AirAccel", &MoveSettings::AirAccel, true, "Air acceleration." },
			{ "pmove_AirStopAccel", &MoveSettings::AirStopAccel, true, "Air acceleration against the current velocity." },
			{ "pmove_StrafeAccel", &MoveSettings::StrafeAccel, true, "Air acceleration with only strafe held." },
			{ "pmove_WishSpeed", &MoveSettings::WishSpeed, true, "Wish speed cap with only strafe held." },
			{ "pmove_AirControl", &MoveSettings::AirControl, true, "Air control (1 = on)." },
			{ "pmove_AutoHop", &MoveSettings::AutoHop, true, "Server allows auto hop (clients choose with cg_autohop)." },
			{ "pmove_JumpTimeDeltaMin", &MoveSettings::JumpTimeDeltaMin, true, "Minimum ms between two jump starts." },
			{ "pmove_ChainJump", &MoveSettings::ChainJump, true, "Chain jumps (1 = on)." },
			{ "pmove_ChainJumpVelocity", &MoveSettings::ChainJumpVelocity, true, "Chain jump bonus (u/s)." },
			{ "pmove_JumpVelocityTimeThreshold", &MoveSettings::JumpVelocityTimeThreshold, true, "Chain jump window (ms)." },
			{ "pmove_JumpVelocityTimeThresholdOffset", &MoveSettings::JumpVelocityTimeThresholdOffset, true, "Part of the chain window with the full bonus." },
			{ "pmove_JumpVelocityScaleAdd", &MoveSettings::JumpVelocityScaleAdd, true, "Quake Live compatibility (bonus = ChainJumpVelocity)." },
			{ "pmove_JumpVelocityMax", &MoveSettings::JumpVelocityMax, true, "Jump velocity cap (u/s, 0 = none)." },
			{ "pmove_StepJump", &MoveSettings::StepJump, true, "Step jumps (1 = on)." },
			{ "pmove_StepJumpVelocity", &MoveSettings::StepJumpVelocity, true, "Step jump bonus (u/s)." },
			{ "pmove_CrouchStepJump", &MoveSettings::CrouchStepJump, true, "Step jumps while crouched." },
			{ "pmove_RampJump", &MoveSettings::RampJump, true, "Ramp jumps (1 = on)." },
			{ "pmove_RampJumpScale", &MoveSettings::RampJumpScale, true, "Share of the upward velocity kept by a ramp jump." },
			{ "pmove_AirSteps", &MoveSettings::AirSteps, true, "Step up onto edges while airborne." },
			{ "pmove_AirStepFriction", &MoveSettings::AirStepFriction, true, "Horizontal speed lost per air step." },
			{ "pmove_CrouchSlide", &MoveSettings::CrouchSlide, true, "Crouch slide (1 = on)." },
			{ "pmove_CrouchSlideTime", &MoveSettings::CrouchSlideTime, true, "Maximum crouch slide time (ms)." },
			{ "pmove_CrouchSlideFriction", &MoveSettings::CrouchSlideFriction, true, "Friction factor while crouch sliding." },
			{ "pmove_DoubleJump", &MoveSettings::DoubleJump, true, "Quake Live compatibility (off in every preset)." },
			{ "pmove_BunnyHop", &MoveSettings::BunnyHop, true, "Quake Live compatibility (off in every preset)." },
			{ "pmove_noPlayerClip", &MoveSettings::NoPlayerClip, true, "Players pass through each other." },
			{ "pmove_WaterSwimScale", &MoveSettings::WaterSwimScale, true, "Swim speed factor." },
			{ "pmove_WaterWadeScale", &MoveSettings::WaterWadeScale, true, "Wading speed factor (< 0 = Quake III formula)." },
			{ "pmove_WeaponDropTime", &MoveSettings::WeaponDropTime, true, "Weapon lowering time (ms)." },
			{ "pmove_WeaponRaiseTime", &MoveSettings::WeaponRaiseTime, true, "Weapon raising time (ms)." },
			{ "pm_stepJumpWindow", &MoveSettings::StepJumpWindow, false, "Step jump window after stepping up (ms)." },
			{ "pm_splashJumpWindow", &MoveSettings::SplashJumpWindow, false,
				"A jump this many ms after a splash (rocket jump) lifted you off the ground still counts, like Quake Live's 40 Hz projectiles (0 = off)." },
			{ "pm_wallDoubleJump", &MoveSettings::WallDoubleJump, false,
				"Quake Live's double jump: moving up in the air into a wall while walkable ground is at most pmove_StepHeight below, the jump key jumps again like off a step (step jump bonus, ramp jumps keep the upward speed, no chain bonus). 0 = off." },
			{ "pm_wallDoubleJumpLiquid", &MoveSettings::WallDoubleJumpLiquid, false,
				"pm_wallDoubleJump only while the feet are in liquid or at most this many units above its surface (Quake Live: out of the eyetoeye lava, never at dry walls). 0 = at any wall." },
			{ "pm_crouchLedge", &MoveSettings::CrouchLedge, false,
				"Own: in the air with crouch and forward held against a ledge whose top is at most pm_crouchLedgeHeight above your feet, you climb onto it (the legs drawn in). 0 = off, like Quake." },
			{ "pm_crouchLedgeHeight", &MoveSettings::CrouchLedgeHeight, false, "pm_crouchLedge: the highest ledge top above the feet (u; 16 for the legs + 18 step = 34)." },
			{ "pm_jumpScalesWishSpeed", &MoveSettings::JumpScalesWishSpeed, false,
				"Quake III: holding jump in the air lowers the wish speed (forward + jump 71 %, forward + strafe + jump 82 %), so held jumps (auto hop) accelerate slower than taps. 0 = off (VQL and PQL)." },

			{ "weapon_reload_gauntlet", &MoveSettings::ReloadGauntlet, false, "Gauntlet refire (ms)." },
			{ "weapon_reload_mg", &MoveSettings::ReloadMachinegun, false, "Machinegun refire (ms)." },
			{ "weapon_reload_sg", &MoveSettings::ReloadShotgun, false, "Shotgun refire (ms)." },
			{ "weapon_reload_gl", &MoveSettings::ReloadGrenade, false, "Grenade launcher refire (ms)." },
			{ "weapon_reload_rl", &MoveSettings::ReloadRocket, false, "Rocket launcher refire (ms)." },
			{ "weapon_reload_lg", &MoveSettings::ReloadLightning, false, "Lightning gun refire (ms)." },
			{ "weapon_reload_rg", &MoveSettings::ReloadRailgun, false, "Railgun refire (ms)." },
			{ "weapon_reload_pg", &MoveSettings::ReloadPlasma, false, "Plasma gun refire (ms)." },
		};
		OutCount = static_cast<int>(sizeof(Bindings) / sizeof(Bindings[0]));
		return Bindings;
	}
}
