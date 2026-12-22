// Quake movement core: basic types. Plain C++ — no engine headers, so the same code builds into
// the game module and into the standalone test runner (Tools/MoveTests).
//
// Units: Quake units (u), u/s, milliseconds. Axes: UE convention — X forward, Y right, Z up.
// Angles: degrees, pitch > 0 looks up, yaw > 0 turns right (clockwise seen from above).

#pragma once

#include <cmath>
#include <cstdint>

// Inside UE, UBT defines QMOVECORE_API as DLLEXPORT / DLLIMPORT; this module does not include engine
// headers, so provide those (identical to UE's definitions). The test runner defines QMOVECORE_API empty.
#if defined(_MSC_VER)
	#ifndef DLLEXPORT
		#define DLLEXPORT __declspec(dllexport)
	#endif
	#ifndef DLLIMPORT
		#define DLLIMPORT __declspec(dllimport)
	#endif
#else
	#ifndef DLLEXPORT
		#define DLLEXPORT __attribute__((visibility("default")))
	#endif
	#ifndef DLLIMPORT
		#define DLLIMPORT __attribute__((visibility("default")))
	#endif
#endif

#ifndef QMOVECORE_API
#define QMOVECORE_API
#endif

namespace QMove
{
	struct Vec3
	{
		float X = 0.f;
		float Y = 0.f;
		float Z = 0.f;

		constexpr Vec3() = default;
		constexpr Vec3(float InX, float InY, float InZ) : X(InX), Y(InY), Z(InZ) {}

		constexpr Vec3 operator+(const Vec3& B) const { return Vec3(X + B.X, Y + B.Y, Z + B.Z); }
		constexpr Vec3 operator-(const Vec3& B) const { return Vec3(X - B.X, Y - B.Y, Z - B.Z); }
		constexpr Vec3 operator-() const { return Vec3(-X, -Y, -Z); }
		constexpr Vec3 operator*(float S) const { return Vec3(X * S, Y * S, Z * S); }
		Vec3& operator+=(const Vec3& B) { X += B.X; Y += B.Y; Z += B.Z; return *this; }
		Vec3& operator-=(const Vec3& B) { X -= B.X; Y -= B.Y; Z -= B.Z; return *this; }
		Vec3& operator*=(float S) { X *= S; Y *= S; Z *= S; return *this; }
	};

	inline float Dot(const Vec3& A, const Vec3& B) { return A.X * B.X + A.Y * B.Y + A.Z * B.Z; }
	inline Vec3 Cross(const Vec3& A, const Vec3& B)
	{
		return Vec3(A.Y * B.Z - A.Z * B.Y, A.Z * B.X - A.X * B.Z, A.X * B.Y - A.Y * B.X);
	}
	inline float Length(const Vec3& V) { return std::sqrt(Dot(V, V)); }
	inline float Length2D(const Vec3& V) { return std::sqrt(V.X * V.X + V.Y * V.Y); }

	// Normalizes in place and returns the previous length. A zero vector stays zero.
	inline float Normalize(Vec3& V)
	{
		const float Len = Length(V);
		if (Len > 0.f)
		{
			V *= 1.f / Len;
		}
		return Len;
	}
	inline Vec3 Normalized(Vec3 V)
	{
		Normalize(V);
		return V;
	}

	constexpr float kPi = 3.14159265358979323846f;
	inline float DegToRad(float Degrees) { return Degrees * (kPi / 180.f); }
	inline float RadToDeg(float Radians) { return Radians * (180.f / kPi); }

	// View angles travel as 16-bit values (360 / 65536 degrees per step) so that client and server
	// run the movement with exactly the same angles.
	inline uint16_t AngleToShort(float Degrees)
	{
		return static_cast<uint16_t>(static_cast<int32_t>(std::lround(Degrees * (65536.f / 360.f))) & 0xFFFF);
	}
	inline float ShortToAngle(uint16_t Value) { return static_cast<float>(Value) * (360.f / 65536.f); }

	// Maps any angle to [-180, 180).
	inline float NormalizeAngle180(float Degrees)
	{
		float A = std::fmod(Degrees + 180.f, 360.f);
		if (A < 0.f)
		{
			A += 360.f;
		}
		return A - 180.f;
	}

	inline void AngleVectors(float PitchDeg, float YawDeg, Vec3* Forward, Vec3* Right, Vec3* Up)
	{
		const float P = DegToRad(PitchDeg);
		const float Yw = DegToRad(YawDeg);
		const float SP = std::sin(P), CP = std::cos(P);
		const float SY = std::sin(Yw), CY = std::cos(Yw);
		if (Forward) { *Forward = Vec3(CP * CY, CP * SY, SP); }
		if (Right) { *Right = Vec3(-SY, CY, 0.f); }
		if (Up) { *Up = Vec3(-SP * CY, -SP * SY, CP); }
	}

	// ---------------------------------------------------------------------------------------------
	// Constants (section 7.5)

	namespace Box
	{
		constexpr float HalfWidth = 15.f;
		constexpr float MinsZ = -24.f;
		constexpr float MaxsZStanding = 32.f;
		constexpr float MaxsZCrouched = 16.f;
		constexpr float MaxsZDead = -8.f;
		constexpr float ViewHeightStanding = 26.f;
		constexpr float ViewHeightCrouched = 12.f;
		constexpr float ViewHeightDead = -16.f;
	}

	constexpr float MinWalkNormal = 0.7f;
	constexpr float Overclip = 1.001f;
	constexpr float GroundProbeDistance = 0.25f;
	constexpr float SurfaceEpsilon = 0.125f;
	constexpr int MaxClipPlanes = 5;
	constexpr int MaxBumps = 4;

	constexpr int32_t EntityNone = -1;
	constexpr int32_t EntityWorld = 0;

	namespace Contents
	{
		enum : uint32_t
		{
			Solid = 1u << 0,
			Lava = 1u << 3,
			Slime = 1u << 4,
			Water = 1u << 5,
			PlayerClip = 1u << 16,
			Void = 1u << 31,
			Liquid = Lava | Slime | Water,
		};
	}

	namespace Surface
	{
		enum : uint32_t
		{
			Slick = 1u << 0,
			NoDamage = 1u << 1,
			MetalSteps = 1u << 2,
			EnergySteps = 1u << 3,
			NoSteps = 1u << 4,
		};
	}

	// ---------------------------------------------------------------------------------------------
	// Collision interface (section 7.9)

	struct TraceResult
	{
		float Fraction = 1.f;
		Vec3 EndPos;
		Vec3 Normal;
		bool bStartSolid = false;
		bool bAllSolid = false;
		int32_t Entity = EntityNone;
		uint32_t SurfaceFlags = 0;
	};

	class ITraceProvider
	{
	public:
		virtual ~ITraceProvider() = default;

		// Sweeps the axis-aligned box [Mins, Maxs] (relative to the origin) from Start to End.
		// The end position stays SurfaceEpsilon in front of the hit surface. Start == End is a position test.
		virtual void Trace(TraceResult& Out, const Vec3& Start, const Vec3& End, const Vec3& Mins, const Vec3& Maxs) = 0;

		// Contents bits (QMove::Contents) at a point.
		virtual uint32_t PointContents(const Vec3& Point) = 0;
	};

	// ---------------------------------------------------------------------------------------------
	// Input (section 7.4)

	namespace Button
	{
		enum : uint32_t
		{
			Attack = 1u << 0,
			UseItem = 1u << 1,
			Walk = 1u << 2,
			Gesture = 1u << 3,
			AutoHop = 1u << 4, // the client's cg_autohop choice; only effective when the server allows pmove_AutoHop
		};
	}

	enum class Weapon : uint8_t
	{
		None = 0,
		Gauntlet,
		Machinegun,
		Shotgun,
		GrenadeLauncher,
		RocketLauncher,
		LightningGun,
		Railgun,
		PlasmaGun,
	};
	constexpr int NumWeaponSlots = 9; // index = Weapon value, 0 unused

	// Bit for g_startingWeapons / owned weapons: 1 gauntlet, 2 machinegun, ... 128 plasma gun.
	constexpr uint32_t WeaponBit(int WeaponIndex) { return WeaponIndex > 0 ? (1u << (WeaponIndex - 1)) : 0u; }

	struct UserCmd
	{
		uint32_t Sequence = 0;
		uint16_t Msec16 = 125;       // duration in 1/16 ms: 125 = 7.8125 ms (128 Hz), 128 = 8 ms (125 Hz)
		uint16_t Angles[3] = { 0, 0, 0 }; // pitch, yaw, roll (AngleToShort)
		int8_t ForwardMove = 0;      // -127..127
		int8_t RightMove = 0;        // -127..127, > 0 = right
		int8_t UpMove = 0;           // -127..127, > 0 = jump, < 0 = crouch
		uint8_t Weapon = 0;          // requested weapon
		uint32_t Buttons = 0;
		uint32_t ViewTime = 0;       // server clock (1/16 ms, wraps) of the other players the client showed; 0 = none.
		                             // Only for hitscan lag compensation; the movement step never reads it.

		double Msec() const { return Msec16 / 16.0; }
	};

	inline uint16_t MsecToCmd(double Ms)
	{
		const double Units = std::floor(Ms * 16.0 + 0.5);
		return static_cast<uint16_t>(Units < 0.0 ? 0.0 : (Units > 65535.0 ? 65535.0 : Units));
	}

	// ---------------------------------------------------------------------------------------------
	// Player state

	enum class PmType : uint8_t
	{
		Normal,
		Noclip,
		Spectator,
		Dead,
		Freeze,
	};

	namespace PmFlag
	{
		enum : uint32_t
		{
			Ducked = 1u << 0,
			JumpHeld = 1u << 1,
			BackwardsJump = 1u << 2,
			BackwardsRun = 1u << 3,
			TimeLand = 1u << 4,
			TimeKnockback = 1u << 5, // also used for the teleporter hold (section 12)
			TimeWaterJump = 1u << 6,
			Respawned = 1u << 7,     // jumping and firing blocked until attack and use are released
			AllTimes = TimeLand | TimeKnockback | TimeWaterJump,
		};
	}

	namespace Powerup
	{
		enum : uint32_t
		{
			Haste = 1u << 0,
			Flight = 1u << 1,
			Quad = 1u << 2,
			BattleSuit = 1u << 3,
			Regeneration = 1u << 4,
			Invisibility = 1u << 5,
		};
	}

	namespace JumpBonus
	{
		enum : uint8_t
		{
			Ramp = 1u << 0,
			Chain = 1u << 1,
			Step = 1u << 2,
		};
	}

	namespace WeaponState
	{
		enum : uint8_t
		{
			Ready,
			Raising,
			Dropping,
			Firing,
		};
	}

	struct PlayerMoveState
	{
		Vec3 Origin;
		Vec3 Velocity;
		float ViewPitch = 0.f;
		float ViewYaw = 0.f;

		PmType Type = PmType::Normal;
		uint32_t Flags = 0;
		uint32_t Powerups = 0;

		double CommandTime = 0.0;       // simulated ms
		double PmTime = 0.0;            // remaining ms of the knockback / landing / water jump timer
		double LastJumpTime = -1.0e9;   // CommandTime when the last jump started
		double LastStepTime = -1.0e9;   // CommandTime of the last step up (> 2 u)
		double KickoffTime = -1.0e9;    // CommandTime when a splash lifted the player off the ground (late jump window)
		double CrouchSlideUsed = 0.0;   // ms of crouch slide used (recharges while not sliding)

		int32_t GroundEntity = EntityNone;
		Vec3 GroundNormal = Vec3(0.f, 0.f, 1.f);
		uint32_t GroundSurface = 0;
		bool bWalking = false;
		bool bGroundPlane = false;

		uint8_t WaterLevel = 0;
		uint32_t WaterType = 0;

		float BoxMaxsZ = Box::MaxsZStanding;
		float ViewHeight = Box::ViewHeightStanding;

		// Weapon timing (section 14); set by game code, advanced by the movement step.
		uint8_t Weapon = 0;
		uint8_t WeaponStateValue = WeaponState::Ready;
		double WeaponTime = 0.0;
		uint32_t OwnedWeapons = 0;
		int16_t Ammo[NumWeaponSlots] = {}; // -1 = infinite
		bool bGauntletHit = false;         // game code: the gauntlet would hit something this tick

		int32_t BobCycle = 0;
		uint8_t AngleResetCount = 0;       // changes when the server forces new view angles (teleport, spawn)
		float ForcedPitch = 0.f;           // the angles of the last reset: the next commands still carry the old view
		float ForcedYaw = 0.f;             // and overwrite ViewPitch / ViewYaw, so the client takes these

		// Diagnostics for the debug overlay
		uint8_t LastJumpBonus = 0;
		float LastJumpRampPart = 0.f;
		float LastJumpChainPart = 0.f;
		float LastJumpStepPart = 0.f;
		float LastJumpVelocity = 0.f;
		float LastFallDelta = 0.f;
		Vec3 LastHitNormal;

		bool OnGround() const { return GroundEntity != EntityNone; }
		Vec3 Mins() const { return Vec3(-Box::HalfWidth, -Box::HalfWidth, Box::MinsZ); }
		Vec3 Maxs() const { return Vec3(Box::HalfWidth, Box::HalfWidth, BoxMaxsZ); }
	};

	// ---------------------------------------------------------------------------------------------
	// Events produced by a movement step (sounds, camera, game logic)

	enum class MoveEvent : uint8_t
	{
		None,
		Footstep,
		FootSplash,
		Swim,
		Jump,
		Step,       // Value = height
		AirStep,    // Value = height
		FallShort,  // Value = fall delta
		FallMedium,
		FallFar,
		WaterEnter,
		WaterLeave,
		WaterUnder,
		WaterClear,
		ChangeWeapon,
		FireWeapon, // Value = weapon
		NoAmmo,
		UseNothing, // +use without a holdable item (Quake III's EV_USE_ITEM0: sound/items/use_nothing); added by the game
	};

	struct EventRecord
	{
		MoveEvent Type = MoveEvent::None;
		float Value = 0.f;
		uint32_t Surface = 0;
	};

	struct StepOutput
	{
		static constexpr int MaxEvents = 16;
		static constexpr int MaxTouched = 8;

		EventRecord Events[MaxEvents];
		int NumEvents = 0;
		int32_t Touched[MaxTouched] = {};
		int NumTouched = 0;
		float ImpactSpeed = 0.f;

		void Reset()
		{
			NumEvents = 0;
			NumTouched = 0;
			ImpactSpeed = 0.f;
		}
		void AddEvent(MoveEvent Type, float Value, uint32_t SurfaceFlags)
		{
			if (NumEvents < MaxEvents)
			{
				Events[NumEvents++] = EventRecord{ Type, Value, SurfaceFlags };
			}
		}
		void AddTouch(int32_t Entity)
		{
			if (Entity == EntityNone || Entity == EntityWorld)
			{
				return;
			}
			for (int I = 0; I < NumTouched; ++I)
			{
				if (Touched[I] == Entity)
				{
					return;
				}
			}
			if (NumTouched < MaxTouched)
			{
				Touched[NumTouched++] = Entity;
			}
		}
	};
}
