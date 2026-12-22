// Movement settings = every pmove_* / pm_* cvar of section 7.5, plus the weapon timing cvars the
// movement step needs. All values are floats like Quake cvars (flags: 0 = off, anything else = on).

#pragma once

#include "QMoveTypes.h"

namespace QMove
{
	// The game offers only these two presets (user requirement). The user's factories add their own
	// pmove_* overrides on top (section 3).
	enum class Preset : uint8_t
	{
		VQL, // Quake Live default (game default)
		PQL, // Quake Live promode ("Turbo")
	};

	struct MoveSettings
	{
		// Core constants (all presets)
		float Speed = 320.f;             // g_speed
		float Gravity = 800.f;           // g_gravity
		float StopSpeed = 100.f;         // pm_stopspeed
		float DuckScale = 0.25f;         // pm_duckScale
		float WaterAccelerate = 4.f;     // pm_wateraccelerate
		float WaterFriction = 1.f;       // pm_waterfriction
		float FlyAccelerate = 8.f;       // pm_flyaccelerate
		float FlightFriction = 3.f;      // pm_flightfriction
		float SpectatorFriction = 5.f;   // pm_spectatorfriction

		// pmove_* (initialized to preset VQL)
		float JumpVelocity = 275.f;
		float StepHeight = 22.f;
		float WalkAccel = 10.f;
		float WalkFriction = 6.f;
		float CircleStrafeFriction = 6.f;
		float AirAccel = 1.f;
		float AirStopAccel = 1.f;
		float StrafeAccel = 1.f;
		float WishSpeed = 400.f;
		float AirControl = 0.f;
		float AutoHop = 1.f;
		float JumpTimeDeltaMin = 100.f;
		float ChainJump = 1.f;
		float ChainJumpVelocity = 110.f;
		float JumpVelocityTimeThreshold = 500.f;
		float JumpVelocityTimeThresholdOffset = 0.6f;
		float JumpVelocityScaleAdd = 0.4f;   // kept for factory compatibility; the bonus uses ChainJumpVelocity
		float JumpVelocityMax = 700.f;       // 0 = no cap
		float StepJump = 1.f;
		float StepJumpVelocity = 48.f;
		float CrouchStepJump = 0.f;
		float RampJump = 0.f;
		float RampJumpScale = 1.f;
		float AirSteps = 1.f;
		float AirStepFriction = 0.03f;
		float CrouchSlide = 0.f;
		float CrouchSlideTime = 2000.f;
		float CrouchSlideFriction = 0.5f;
		float DoubleJump = 0.f;              // off in every preset (no behavior while 0)
		float BunnyHop = 0.f;                // off in every preset (no behavior while 0)
		float NoPlayerClip = 0.f;            // players pass through each other (AQLPawn::UpdateRaceCollision)
		float WaterSwimScale = 0.6f;
		float WaterWadeScale = 0.8f;         // < 0 = Quake III wading formula (Quake III reference in the tests)
		float WeaponDropTime = 10.f;         // ms
		float WeaponRaiseTime = 10.f;        // ms

		// Quake III quirks: off for VQL and PQL. The test runner's Quake III reference turns them on to prove the
		// core reproduces Quake III exactly. Snapping is no console variable; pm_jumpScalesWishSpeed is one for
		// comparisons (players report that Quake Live also accelerates slower in the air while jump is held).
		float SnapVelocity = 0.f;            // round velocity to integers every tick
		float CrouchLedge = 1.f;             // pm_crouchLedge: crouch + forward in the air against a ledge climbs onto it (own)
		float CrouchLedgeHeight = 34.f;      // pm_crouchLedgeHeight: how far above the feet its top may be (16 legs + 18 step)
		float JumpScalesWishSpeed = 0.f;     // pm_jumpScalesWishSpeed: held jump lowers the wish speed

		float StepJumpWindow = 50.f;         // pm_stepJumpWindow (ms)
		float SplashJumpWindow = 25.f;       // pm_splashJumpWindow (ms): a jump this soon after a splash lifted you still counts
		float WallDoubleJump = 1.f;          // pm_wallDoubleJump: jump again at a wall while the ground is within pmove_StepHeight below
		float WallDoubleJumpLiquid = 4.f;    // pm_wallDoubleJumpLiquid: ... and liquid at most this far below the feet (0 = any wall)

		// weapon_reload_* (ms) and haste
		float ReloadGauntlet = 400.f;
		float ReloadMachinegun = 100.f;
		float ReloadShotgun = 1000.f;
		float ReloadGrenade = 800.f;
		float ReloadRocket = 800.f;
		float ReloadLightning = 50.f;
		float ReloadRailgun = 1500.f;
		float ReloadPlasma = 100.f;
		float HasteFactor = 1.3f;

		QMOVECORE_API float ReloadFor(uint8_t WeaponIndex) const;
	};

	// Sets the columns of the preset table (section 7.5). Core constants and reload times are left alone.
	QMOVECORE_API void ApplyPreset(Preset P, MoveSettings& Settings);
	QMOVECORE_API const char* PresetName(Preset P);
	QMOVECORE_API bool ParsePreset(const char* Name, Preset& Out);

	// Cvar name <-> settings field, used by the game to register console variables and by factories.
	struct CvarBinding
	{
		const char* Name;
		float MoveSettings::* Field;
		bool bPresetValue; // part of the pm_preset table
		const char* Help;
	};
	QMOVECORE_API const CvarBinding* GetCvarBindings(int& OutCount);
}
