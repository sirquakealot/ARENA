// Automated movement tests (section 50 A) against the pure C++ movement core.
// Prints measured vs expected values; exit code = number of failed checks.
//
// Tick rate: 7.8125 ms (128 Hz), the only tick rate of the game. The Quake III reference tests (1–8)
// additionally use Quake III's original 8 ms rhythm, only to prove the core matches Quake III.

#include "BoxWorld.h"
#include "QMoveNet.h"
#include "QPmove.h"
#include "QRules.h"
#include "QTickClock.h"
#include "QWeapons.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

using namespace QMove;
using namespace QTest;

namespace
{
	int GPassed = 0;
	int GFailed = 0;
	std::vector<std::string> GFailures;

	std::string Format(const char* Fmt, ...)
	{
		char Buffer[256];
		va_list Args;
		va_start(Args, Fmt);
		std::vsnprintf(Buffer, sizeof(Buffer), Fmt, Args);
		va_end(Args);
		return Buffer;
	}

	void Record(bool bOk, const std::string& Line)
	{
		std::printf("  %s %s\n", bOk ? "PASS" : "FAIL", Line.c_str());
		if (bOk)
		{
			++GPassed;
		}
		else
		{
			++GFailed;
			GFailures.push_back(Line);
		}
	}

}

void Check(const std::string& Name, double Measured, double Expected, double Tolerance, const char* Unit = "");
void CheckTrue(const std::string& Name, bool bCondition, const std::string& Detail = "");
void TestWeapons();
void TestItems();

void Check(const std::string& Name, double Measured, double Expected, double Tolerance, const char* Unit)
{
	const bool bOk = std::fabs(Measured - Expected) <= Tolerance;
	Record(bOk, Format("%-58s measured %9.3f  expected %9.3f +-%-6g %s", Name.c_str(), Measured, Expected, Tolerance, Unit));
}

void CheckTrue(const std::string& Name, bool bCondition, const std::string& Detail)
{
	Record(bCondition, Format("%-58s %s", Name.c_str(), Detail.c_str()));
}

namespace
{

	void Section(const char* Title)
	{
		std::printf("\n%s\n", Title);
	}

	constexpr double kTick128 = 1000.0 / 128.0;
	constexpr double kQuake3Ref = 8.0; // original Quake III frame (Quake III reference only)
	constexpr float kStandZ = 24.f + SurfaceEpsilon; // origin height of a player standing on z = 0

	const char* RateName(double TickMs) { return TickMs < 7.9 ? "128Hz" : "Q3 8ms ref"; }

	// Movement setups of the tests. The game itself offers only the presets VQL (default) and PQL.
	//  UserFactories: VQL + the pmove overrides of the user's factories (they arrive with the factory system)
	//  Q3Ref: exact Quake III values, only to prove the core reproduces Quake III (not selectable in the game)
	enum class Mode { VQL, PQL, UserFactories, Q3Ref };

	const char* ModeName(Mode M)
	{
		switch (M)
		{
		case Mode::VQL: return "VQL";
		case Mode::PQL: return "PQL";
		case Mode::UserFactories: return "VQL+factories";
		default: return "Q3ref";
		}
	}

	MoveSettings SettingsFor(Mode M)
	{
		MoveSettings S;
		ApplyPreset(M == Mode::PQL ? Preset::PQL : Preset::VQL, S);
		if (M == Mode::UserFactories)
		{
			// pmove_* of CTF PQL VAMP / CA PQL VAMP / Battle Royale
			S.AirControl = 1.f;
			S.JumpTimeDeltaMin = 50.f;
			S.RampJump = 1.f;
			S.WeaponRaiseTime = 0.f;
			S.WeaponDropTime = 0.f;
		}
		else if (M == Mode::Q3Ref)
		{
			S.JumpVelocity = 270.f;
			S.StepHeight = 18.f;
			S.AutoHop = 0.f;
			S.JumpTimeDeltaMin = 0.f;
			S.ChainJump = 0.f;
			S.StepJump = 0.f;
			S.RampJump = 0.f;
			S.AirSteps = 0.f;
			S.JumpVelocityMax = 0.f;
			S.WaterSwimScale = 0.5f;
			S.WaterWadeScale = -1.f;
			S.WeaponDropTime = 200.f;
			S.WeaponRaiseTime = 250.f;
			S.SnapVelocity = 1.f;
			S.JumpScalesWishSpeed = 1.f;
		}
		return S;
	}

	struct Sim
	{
		BoxWorld World;
		MoveSettings S;
		PlayerMoveState Ps;
		double TickMs;
		uint32_t Sequence = 0;
		StepOutput Out;

		Sim(Mode M, double InTickMs) : S(SettingsFor(M)), TickMs(InTickMs) {}

		void AddFloor(float TopZ = 0.f) { World.AddBox(Vec3(-100000.f, -100000.f, TopZ - 64.f), Vec3(100000.f, 100000.f, TopZ)); }

		void StandAt(float X, float Y, float FloorZ = 0.f, float SpeedX = 0.f)
		{
			Ps.Origin = Vec3(X, Y, FloorZ + kStandZ);
			Ps.Velocity = Vec3(SpeedX, 0.f, 0.f);
			Ps.GroundEntity = EntityWorld;
			Ps.bWalking = true;
			Ps.bGroundPlane = true;
		}
		void FloatAt(const Vec3& Origin, const Vec3& Velocity)
		{
			Ps.Origin = Origin;
			Ps.Velocity = Velocity;
			Ps.GroundEntity = EntityNone;
			Ps.bWalking = false;
			Ps.bGroundPlane = false;
		}

		UserCmd Cmd(int Forward, int Right, int UpMove, float Yaw, uint32_t Buttons = 0, int WeaponIndex = -1)
		{
			UserCmd C;
			C.Sequence = ++Sequence;
			C.Msec16 = MsecToCmd(TickMs);
			C.ForwardMove = static_cast<int8_t>(Forward);
			C.RightMove = static_cast<int8_t>(Right);
			C.UpMove = static_cast<int8_t>(UpMove);
			C.Angles[1] = AngleToShort(Yaw);
			C.Buttons = Buttons;
			C.Weapon = static_cast<uint8_t>(WeaponIndex < 0 ? Ps.Weapon : WeaponIndex);
			return C;
		}

		void Tick(const UserCmd& C)
		{
			Out.Reset();
			Step(Ps, C, S, World, &Out);
		}

		bool HasEvent(MoveEvent Type, float* Value = nullptr) const
		{
			for (int I = 0; I < Out.NumEvents; ++I)
			{
				if (Out.Events[I].Type == Type)
				{
					if (Value) { *Value = Out.Events[I].Value; }
					return true;
				}
			}
			return false;
		}

		float HSpeed() const { return Length2D(Ps.Velocity); }
		int Ticks(double Ms) const { return static_cast<int>(std::lround(Ms / TickMs)); }
		float FrameTime() const { return static_cast<float>(MsecToCmd(TickMs) / 16.0 / 1000.0); }
	};

	float VelocityYawDeg(const Vec3& V) { return RadToDeg(std::atan2(V.Y, V.X)); }

	// --------------------------------------------------------------------------------------------
	// Building blocks

	float SteadyGroundSpeed(Mode P, double TickMs, int Right, int UpMove)
	{
		Sim Sm(P, TickMs);
		Sm.AddFloor();
		Sm.StandAt(0.f, 0.f);
		for (int I = 0; I < Sm.Ticks(2000.0); ++I)
		{
			Sm.Tick(Sm.Cmd(127, Right, UpMove, 0.f));
		}
		return Sm.HSpeed();
	}

	double AccelerationTimeMs(Mode P, double TickMs)
	{
		Sim Sm(P, TickMs);
		Sm.AddFloor();
		Sm.StandAt(0.f, 0.f);
		for (int I = 1; I < 1000; ++I)
		{
			Sm.Tick(Sm.Cmd(127, 0, 0, 0.f));
			if (Sm.HSpeed() >= 320.f - 0.01f)
			{
				return I * Sm.TickMs;
			}
		}
		return -1.0;
	}

	double StoppingTimeMs(Mode P, double TickMs)
	{
		Sim Sm(P, TickMs);
		Sm.AddFloor();
		Sm.StandAt(0.f, 0.f);
		for (int I = 0; I < Sm.Ticks(2000.0); ++I)
		{
			Sm.Tick(Sm.Cmd(127, 0, 0, 0.f));
		}
		for (int I = 1; I < 1000; ++I)
		{
			Sm.Tick(Sm.Cmd(0, 0, 0, 0.f));
			if (Sm.HSpeed() == 0.f)
			{
				return I * Sm.TickMs;
			}
		}
		return -1.0;
	}

	struct JumpMeasure
	{
		float Apex = 0.f;
		double AirMs = 0.0;
		float Takeoff = 0.f;
	};

	// Jumps once (jump pressed for one tick) and follows the arc until landing.
	JumpMeasure MeasureJump(Sim& Sm, int Forward = 0, uint32_t Buttons = 0)
	{
		JumpMeasure M;
		const float StartZ = Sm.Ps.Origin.Z;
		float MaxZ = StartZ;
		Sm.Tick(Sm.Cmd(Forward, 0, 127, 0.f, Buttons));
		M.Takeoff = Sm.Ps.LastJumpVelocity;
		int AirTicks = 1;
		MaxZ = std::max(MaxZ, Sm.Ps.Origin.Z);
		for (int I = 0; I < 5000 && !Sm.Ps.OnGround(); ++I)
		{
			Sm.Tick(Sm.Cmd(Forward, 0, 0, 0.f, Buttons));
			MaxZ = std::max(MaxZ, Sm.Ps.Origin.Z);
			++AirTicks;
		}
		M.Apex = MaxZ - StartZ;
		M.AirMs = AirTicks * Sm.TickMs;
		return M;
	}

	// Scripted strafe jumping: W+A, optimal wish angle every tick (section 50 A test 7 / 15).
	std::vector<float> StrafeJumpSpeeds(Mode P, double TickMs, bool bAutoHop)
	{
		Sim Sm(P, TickMs);
		Sm.AddFloor();
		Sm.StandAt(0.f, 0.f, 0.f, 320.f);

		std::vector<float> Speeds;
		const float Ft = Sm.FrameTime();
		for (int I = 0; I < 100000 && Speeds.size() < 5; ++I)
		{
			const bool bOnGroundBefore = Sm.Ps.OnGround();
			const int UpMove = bAutoHop ? 127 : (bOnGroundBefore ? 127 : 0);

			const float WishSpeed = CmdScale(127, -127, UpMove, Sm.S.Speed, Sm.S.JumpScalesWishSpeed != 0.f) * 127.f * std::sqrt(2.f);
			const float AccelSpeed = Sm.S.AirAccel * Ft * WishSpeed;
			const float Speed = Sm.HSpeed();
			const float CosTheta = Speed > 0.f ? (WishSpeed - AccelSpeed) / Speed : 1.f;
			const float Theta = CosTheta >= 1.f ? 0.f : RadToDeg(std::acos(CosTheta));
			// W+A wishes 45 degrees left of the view
			const float ViewYaw = VelocityYawDeg(Sm.Ps.Velocity) - Theta + 45.f;

			Sm.Tick(Sm.Cmd(127, -127, UpMove, ViewYaw, bAutoHop ? Button::AutoHop : 0u));
			if (!bOnGroundBefore && Sm.Ps.OnGround())
			{
				Speeds.push_back(Sm.HSpeed());
			}
		}
		return Speeds;
	}

	// --------------------------------------------------------------------------------------------
	// Quake III reference (test only)

	void TestVq3Reference()
	{
		Section("Quake III reference (test only, not a game preset) - original 8 ms rhythm, velocity snapping on");
		const double T = kQuake3Ref;

		Check("1. ground speed W", SteadyGroundSpeed(Mode::Q3Ref, T, 0, 0), 320.0, 0.5, "u/s");
		Check("1. ground speed W+A", SteadyGroundSpeed(Mode::Q3Ref, T, -127, 0), 320.0, 1.0, "u/s");
		Check("2. crouched speed", SteadyGroundSpeed(Mode::Q3Ref, T, 0, -127), 80.0, 1.0, "u/s");
		Check("3. acceleration 0 -> 320", AccelerationTimeMs(Mode::Q3Ref, T), 152.0, T, "ms");
		Check("3. stopping 320 -> 0", StoppingTimeMs(Mode::Q3Ref, T), 352.0, T, "ms");

		{
			Sim Sm(Mode::Q3Ref, T);
			Sm.AddFloor();
			Sm.StandAt(0.f, 0.f);
			const JumpMeasure M = MeasureJump(Sm);
			Check("4. jump apex (snapping)", M.Apex, 48.53, 0.01, "u");
			Check("4. air time", M.AirMs, 720.0, T, "ms");
		}
		{
			Sim Sm(Mode::Q3Ref, T);
			Sm.S.SnapVelocity = 0.f;
			Sm.AddFloor();
			Sm.StandAt(0.f, 0.f);
			Check("4. jump apex without snapping (270^2/1600 = 45.5625)", MeasureJump(Sm).Apex, 45.56, 0.01, "u");
		}
		{
			Sim Sm(Mode::Q3Ref, kTick128);
			Sm.AddFloor();
			Sm.StandAt(0.f, 0.f);
			Check("4. jump apex at 128 Hz (the game tick)", MeasureJump(Sm).Apex, 47.42, 0.01, "u");
		}
	}

	void TestStep(Mode P, double TickMs, float Height, bool bExpectClimb)
	{
		Sim Sm(P, TickMs);
		Sm.AddFloor();
		Sm.World.AddBox(Vec3(64.f, -500.f, 0.f), Vec3(4000.f, 500.f, Height));
		Sm.StandAt(0.f, 0.f, 0.f, 320.f);
		float MinSpeed = 1e9f;
		for (int I = 0; I < Sm.Ticks(1000.0); ++I)
		{
			Sm.Tick(Sm.Cmd(127, 0, 0, 0.f));
			MinSpeed = std::min(MinSpeed, Sm.HSpeed());
		}
		const bool bClimbed = Sm.Ps.Origin.X > 64.f && Sm.Ps.Origin.Z > kStandZ + Height - 0.5f;
		const std::string Name = Format("%s step %.0f u %s (%s)", ModeName(P), Height, bExpectClimb ? "climbed" : "blocks", RateName(TickMs));
		if (bExpectClimb)
		{
			CheckTrue(Name, bClimbed, Format("x %.1f z %.2f, lowest speed %.2f u/s", Sm.Ps.Origin.X, Sm.Ps.Origin.Z, MinSpeed));
			Check(Name + " at full speed", MinSpeed, 320.0, P == Mode::Q3Ref ? 1.0 : 0.01, "u/s");
		}
		else
		{
			CheckTrue(Name, !bClimbed && Sm.Ps.Origin.X < 64.f, Format("x %.1f z %.2f", Sm.Ps.Origin.X, Sm.Ps.Origin.Z));
		}
	}

	void TestSlope(Mode P, double TickMs, float NormalZ, bool bExpectWalkable)
	{
		Sim Sm(P, TickMs);
		Sm.AddFloor();
		const float Angle = RadToDeg(std::acos(NormalZ));
		const float Height = 128.f;
		const float X0 = 100.f;
		const float X1 = X0 + Height / std::tan(DegToRad(Angle));
		Sm.World.AddRampX(X0, X1, -300.f, 300.f, 0.f, Angle);
		Sm.World.AddBox(Vec3(X1, -300.f, 0.f), Vec3(X1 + 2000.f, 300.f, Height));
		Sm.StandAt(0.f, 0.f, 0.f, 320.f);

		float MaxZ = 0.f;
		bool bWalkedOnSlope = false;
		for (int I = 0; I < Sm.Ticks(2000.0); ++I)
		{
			Sm.Tick(Sm.Cmd(127, 0, 0, 0.f));
			MaxZ = std::max(MaxZ, Sm.Ps.Origin.Z - kStandZ);
			if (Sm.Ps.bWalking && std::fabs(Sm.Ps.GroundNormal.Z - NormalZ) < 0.001f)
			{
				bWalkedOnSlope = true;
			}
		}
		const std::string Name = Format("6. slope normal Z %.2f (%.1f deg) %s", NormalZ, Angle, bExpectWalkable ? "walkable" : "too steep to walk up");
		if (bExpectWalkable)
		{
			CheckTrue(Name, bWalkedOnSlope && MaxZ > Height - 1.f, Format("walking on it, reached %.1f u", MaxZ));
		}
		else
		{
			// running into it pushes the player a bit up the plane, but it is never walked on and never climbed
			CheckTrue(Name, !bWalkedOnSlope && MaxZ < Height * 0.5f, Format("never walking on it, highest %.1f of %.0f u", MaxZ, Height));
		}
	}

	void TestVq3Collision()
	{
		Section("Quake III reference (test only) - steps, slopes, strafe jumping, CmdScale");
		TestStep(Mode::Q3Ref, kQuake3Ref, 16.f, true);
		TestStep(Mode::Q3Ref, kQuake3Ref, 18.f, true);
		TestStep(Mode::Q3Ref, kQuake3Ref, 19.f, false);
		TestSlope(Mode::Q3Ref, kQuake3Ref, 0.72f, true);
		TestSlope(Mode::Q3Ref, kQuake3Ref, 0.69f, false);

		const std::vector<float> Speeds = StrafeJumpSpeeds(Mode::Q3Ref, kQuake3Ref, false);
		const float Expected[5] = { 491.f, 635.f, 722.f, 816.f, 898.f };
		for (size_t I = 0; I < 5; ++I)
		{
			const float Measured = I < Speeds.size() ? Speeds[I] : 0.f;
			Check(Format("7. strafe jumping, speed after jump %zu (+-5%%)", I + 1), Measured, Expected[I], Expected[I] * 0.05, "u/s");
		}

		{
			Sim Sm(Mode::Q3Ref, kQuake3Ref);
			Sm.S.SnapVelocity = 0.f; // measure the raw acceleration
			Sm.FloatAt(Vec3(0.f, 0.f, 1000.f), Vec3());
			Sm.Tick(Sm.Cmd(127, -127, 127, 0.f));
			Check("8. CmdScale quirk: W+A+jump in the air -> wish speed", Sm.HSpeed() / (Sm.S.AirAccel * Sm.FrameTime()), 261.0, 1.0, "u/s");
		}
		std::printf("  SKIP 9. ioq3 reference harness (LICENSE MODE RELEASE: the ioq3 source is not used)\n");
	}

	// --------------------------------------------------------------------------------------------
	// VQL with the user's factory overrides

	void TestUser(double T)
	{
		Section(Format("VQL + the user's factory overrides (AirControl 1, RampJump 1, JumpTimeDeltaMin 50, weapon 0+0 ms) (%s)", RateName(T)).c_str());
		const Mode P = Mode::UserFactories;

		Check("10. ground speed W", SteadyGroundSpeed(P, T, 0, 0), 320.0, 0.01, "u/s");
		Check("10. ground speed W+A", SteadyGroundSpeed(P, T, -127, 0), 320.0, 0.01, "u/s");
		Check("10. crouched speed", SteadyGroundSpeed(P, T, 0, -127), 80.0, 0.01, "u/s");
		Check("10. acceleration 0 -> 320", AccelerationTimeMs(P, T), 152.0, T, "ms");
		Check("10. stopping 320 -> 0", StoppingTimeMs(P, T), 360.0, T, "ms");

		{
			Sim Sm(P, T);
			Sm.AddFloor();
			Sm.StandAt(0.f, 0.f);
			const JumpMeasure M = MeasureJump(Sm);
			Check("11. jump apex (275^2/1600 = 47.27)", M.Apex, 47.27, 0.01, "u");
			Check("11. air time", M.AirMs, 688.0, T, "ms");
		}

		TestStep(P, T, 22.f, true);
		TestStep(P, T, 23.f, false);

		// 13. auto hop
		{
			Sim Sm(P, T);
			Sm.AddFloor();
			Sm.StandAt(0.f, 0.f, 0.f, 320.f);
			int Jumps = 0;
			int LandTick = -100;
			bool bRejumpInFirstGroundTick = true;
			for (int I = 0; I < Sm.Ticks(3000.0); ++I)
			{
				const bool bWasOnGround = Sm.Ps.OnGround();
				Sm.Tick(Sm.Cmd(0, 0, 127, 0.f, Button::AutoHop));
				if (Sm.HasEvent(MoveEvent::Jump))
				{
					++Jumps;
					if (Jumps > 1 && I != LandTick + 1)
					{
						bRejumpInFirstGroundTick = false;
					}
				}
				if (!bWasOnGround && Sm.Ps.OnGround())
				{
					LandTick = I;
				}
			}
			CheckTrue("13. auto hop re-jumps in the first ground tick", Jumps >= 4 && bRejumpInFirstGroundTick, Format("%d jumps in 3 s", Jumps));
			Check("13. auto hop speed loss to friction", 320.0 - Sm.HSpeed(), 0.0, 0.001, "u/s");
		}
		{
			Sim Sm(P, T);
			Sm.AddFloor();
			Sm.StandAt(0.f, 0.f);
			int Jumps = 0;
			for (int I = 0; I < Sm.Ticks(2000.0); ++I)
			{
				Sm.Tick(Sm.Cmd(0, 0, 127, 0.f, 0u)); // cg_autohop 0: no AutoHop button
				Jumps += Sm.HasEvent(MoveEvent::Jump) ? 1 : 0;
			}
			CheckTrue("13. cg_autohop 0: holding jump does not re-jump", Jumps == 1, Format("%d jump(s) in 2 s", Jumps));
		}

		// 14. holding jump does not reduce air acceleration
		{
			Sim A(P, T), B(P, T);
			A.FloatAt(Vec3(0.f, 0.f, 1000.f), Vec3());
			B.FloatAt(Vec3(0.f, 0.f, 1000.f), Vec3());
			A.Tick(A.Cmd(127, -127, 127, 0.f));
			B.Tick(B.Cmd(127, -127, 0, 0.f));
			Check("14. air acceleration with jump held / without", A.HSpeed() / B.HSpeed(), 1.0, 1e-6);
		}

		// 15. strafe jumping with auto hop
		{
			const std::vector<float> Speeds = StrafeJumpSpeeds(P, T, true);
			const float Expected[5] = { 493.f, 619.f, 723.f, 815.f, 897.f };
			for (size_t I = 0; I < 5; ++I)
			{
				const float Measured = I < Speeds.size() ? Speeds[I] : 0.f;
				Check(Format("15. strafe jumping + auto hop, speed after jump %zu (+-5%%)", I + 1), Measured, Expected[I], Expected[I] * 0.05, "u/s");
			}
		}

		// 16. chain jump: land again after 200 ms (550 ms) and jump
		for (double After : { 200.0, 550.0 })
		{
			Sim Sm(P, T);
			Sm.AddFloor();
			Sm.StandAt(0.f, 0.f);
			Sm.Tick(Sm.Cmd(0, 0, 127, 0.f, Button::AutoHop));
			while (Sm.Ps.CommandTime - Sm.Ps.LastJumpTime < After)
			{
				Sm.Tick(Sm.Cmd(0, 0, 127, 0.f, Button::AutoHop));
			}
			// put the player on the ground again (as if landing on a ledge) and keep jump held
			Sm.StandAt(Sm.Ps.Origin.X, Sm.Ps.Origin.Y);
			const double Since = Sm.Ps.CommandTime + Sm.TickMs - Sm.Ps.LastJumpTime;
			const JumpMeasure M = MeasureJump(Sm, 0, Button::AutoHop);
			if (After < 300.0)
			{
				Check(Format("16. chain jump %.0f ms after the first: take-off velocity", Since), M.Takeoff, 385.0, 0.01, "u/s");
				Check("16. chain jump apex from the second take-off ((275+110)^2/1600)", M.Apex, 92.64, 0.02, "u");
			}
			else
			{
				Check(Format("16. jump %.0f ms after the first: no chain bonus", Since), M.Takeoff, 275.0, 0.01, "u/s");
			}
		}

		// 17. step jump
		{
			Sim Sm(P, T);
			Sm.AddFloor();
			Sm.World.AddBox(Vec3(64.f, -500.f, 0.f), Vec3(5000.f, 500.f, 16.f));
			Sm.StandAt(0.f, 0.f, 0.f, 320.f);
			bool bStepped = false;
			for (int I = 0; I < 200 && !bStepped; ++I)
			{
				Sm.Tick(Sm.Cmd(127, 0, 0, 0.f));
				bStepped = Sm.HasEvent(MoveEvent::Step);
			}
			const JumpMeasure M = MeasureJump(Sm, 127);
			CheckTrue("17. stepped up a 16 u stair", bStepped);
			Check("17. step jump take-off velocity (275 + 48)", M.Takeoff, 323.0, 0.01, "u/s");
			Check("17. step jump apex above the take-off point", M.Apex, 65.20, 0.02, "u");
		}

		// 18. ramp jump on a 30 degree ramp
		{
			Sim Sm(P, T);
			Sm.AddFloor();
			Sm.World.AddRampX(200.f, 600.f, -300.f, 300.f, 0.f, 30.f);
			Sm.StandAt(0.f, 0.f, 0.f, 320.f);
			float UpwardBefore = 0.f;
			for (int I = 0; I < 400; ++I)
			{
				if (Sm.Ps.bWalking && Sm.Ps.Origin.Z > kStandZ + 60.f)
				{
					break;
				}
				Sm.Tick(Sm.Cmd(127, 0, 0, 0.f));
				UpwardBefore = Sm.Ps.Velocity.Z;
			}
			Sm.Tick(Sm.Cmd(127, 0, 127, 0.f));
			Check(Format("18. ramp jump take-off = upward %.1f + 275", UpwardBefore), Sm.Ps.LastJumpVelocity, UpwardBefore + 275.f, 0.01, "u/s");
			CheckTrue("18. ramp jump bonus applied", (Sm.Ps.LastJumpBonus & JumpBonus::Ramp) && UpwardBefore > 150.f,
				Format("upward velocity on the ramp %.1f u/s", UpwardBefore));
		}

		// 19. pmove_JumpTimeDeltaMin under a low ceiling
		{
			Sim Sm(P, T);
			Sm.AddFloor();
			Sm.World.AddBox(Vec3(-500.f, -500.f, kStandZ + Box::MaxsZStanding + 0.5f), Vec3(500.f, 500.f, 200.f));
			Sm.StandAt(0.f, 0.f);
			std::vector<double> Times;
			for (int I = 0; I < Sm.Ticks(2000.0); ++I)
			{
				Sm.Tick(Sm.Cmd(0, 0, 127, 0.f, Button::AutoHop));
				if (Sm.HasEvent(MoveEvent::Jump))
				{
					Times.push_back(Sm.Ps.CommandTime);
				}
			}
			double MinGap = 1e9;
			for (size_t I = 1; I < Times.size(); ++I)
			{
				MinGap = std::min(MinGap, Times[I] - Times[I - 1]);
			}
			CheckTrue("19. jump starts never closer than 50 ms", Times.size() > 3 && MinGap >= 50.0,
				Format("%zu jumps, smallest gap %.2f ms", Times.size(), MinGap));
		}

		// 20. air control
		for (Mode Which : { Mode::UserFactories, Mode::VQL })
		{
			Sim Sm(Which, T);
			Sm.FloatAt(Vec3(0.f, 0.f, 1000.f), Vec3(500.f, 0.f, 0.f));
			Sm.Tick(Sm.Cmd(127, 0, 0, 35.f));
			const float Turn = VelocityYawDeg(Sm.Ps.Velocity);
			if (Which == Mode::UserFactories)
			{
				const float D = std::cos(DegToRad(35.f));
				const float K = 32.f * 150.f * D * D * Sm.FrameTime();
				const float ExpectedTurn = RadToDeg(std::atan2(K * std::sin(DegToRad(35.f)), 500.f + K * D));
				Check("20. air control turn per tick (W only, 500 u/s, 35 deg)", Turn, ExpectedTurn, 0.01, "deg");
				Check("20. air control turn rate (~200 deg/s)", Turn * 1000.0 / Sm.TickMs, 200.0, 12.0, "deg/s");
				Check("20. air control keeps the speed", Sm.HSpeed(), 500.0, 1.0, "u/s");
			}
			else
			{
				Check("20. VQL, same input: no turning", Turn, 0.0, 0.001, "deg");
			}
		}

		// 21. air steps: jump into a ledge whose top is ~20 u above the feet, > 22 u above the floor
		for (int AirSteps = 1; AirSteps >= 0; --AirSteps)
		{
			Sim Sm(P, T);
			Sm.S.AirSteps = static_cast<float>(AirSteps);
			Sm.AddFloor();
			Sm.World.AddBox(Vec3(82.f, -500.f, 0.f), Vec3(2000.f, 500.f, 60.f));
			Sm.StandAt(0.f, 0.f, 0.f, 320.f);
			Sm.Tick(Sm.Cmd(127, 0, 127, 0.f));
			float SpeedBefore = 0.f, SpeedAfter = -1.f, FeetAtContact = 0.f;
			bool bAirStep = false;
			for (int I = 0; I < 200; ++I)
			{
				const float Before = Sm.HSpeed();
				const float Feet = Sm.Ps.Origin.Z - 24.f;
				Sm.Tick(Sm.Cmd(127, 0, 0, 0.f));
				if (Sm.Out.ImpactSpeed > 0.f || Sm.HasEvent(MoveEvent::AirStep))
				{
					SpeedBefore = Before;
					SpeedAfter = Sm.HSpeed();
					FeetAtContact = Feet;
					bAirStep = Sm.HasEvent(MoveEvent::AirStep);
					break;
				}
			}
			for (int I = 0; I < 200; ++I)
			{
				Sm.Tick(Sm.Cmd(0, 0, 0, 0.f));
			}
			const bool bOnLedge = Sm.Ps.Origin.Z > 60.f + 23.f;
			if (AirSteps)
			{
				CheckTrue("21. air step onto a 60 u ledge while rising", bAirStep && bOnLedge,
					Format("feet at %.1f u when touching the edge", FeetAtContact));
				Check("21. air step keeps 97% of the horizontal speed", SpeedAfter / SpeedBefore, 0.97, 0.001);
			}
			else
			{
				CheckTrue("21. pmove_AirSteps 0: bumps into the edge", !bAirStep && !bOnLedge && SpeedAfter < 1.f,
					Format("speed after contact %.1f u/s", SpeedAfter));
			}
		}

		// 22. weapon switch time
		{
			Sim Sm(P, T);
			Sm.AddFloor();
			Sm.StandAt(0.f, 0.f);
			Sm.Ps.OwnedWeapons = 0xFF;
			Sm.Ps.Weapon = static_cast<uint8_t>(Weapon::Machinegun);
			for (int16_t& A : Sm.Ps.Ammo) { A = -1; }
			Sm.Tick(Sm.Cmd(0, 0, 0, 0.f, 0u, static_cast<int>(Weapon::Machinegun)));
			Sm.Tick(Sm.Cmd(0, 0, 0, 0.f, Button::Attack, static_cast<int>(Weapon::Railgun)));
			float Fired = 0.f;
			const bool bFired = Sm.HasEvent(MoveEvent::FireWeapon, &Fired);
			CheckTrue("22. weapon switch takes 0 ms (switch + fire in one tick)",
				bFired && static_cast<int>(Fired) == static_cast<int>(Weapon::Railgun), Format("fired weapon %d", static_cast<int>(Fired)));
		}
	}

	// --------------------------------------------------------------------------------------------
	// PQL preset

	void TestPql(double T)
	{
		Section(Format("PQL preset (%s)", RateName(T)).c_str());
		Check("23. acceleration 0 -> 320", AccelerationTimeMs(Mode::PQL, T), 96.0, T, "ms");
		Check("23. stopping 320 -> 0", StoppingTimeMs(Mode::PQL, T), 272.0, T, "ms");

		// 24. sidestrafe: only D, optimal angle, 500 u/s
		for (Mode Which : { Mode::PQL, Mode::VQL })
		{
			Sim Sm(Which, T);
			Sm.FloatAt(Vec3(0.f, 0.f, 1000.f), Vec3(500.f, 0.f, 0.f));
			const float WishSpeed = std::min(320.f, Sm.S.WishSpeed);
			const float AccelSpeed = Sm.S.StrafeAccel * Sm.FrameTime() * WishSpeed;
			const float Theta = RadToDeg(std::acos(std::clamp((WishSpeed - AccelSpeed) / 500.f, -1.f, 1.f)));
			Sm.Tick(Sm.Cmd(0, 127, 0, Theta - 90.f)); // the right vector points Theta off the velocity
			const float Turn = VelocityYawDeg(Sm.Ps.Velocity);
			const double Expected = Which == Mode::PQL ? 1.9 : 0.23;
			Check(Format("24. %s sidestrafe turn per tick (only D, 500 u/s)", ModeName(Which)), Turn, Expected, Which == Mode::PQL ? 0.1 : 0.02, "deg");
			CheckTrue(Format("24. %s sidestrafe speed does not drop", ModeName(Which)), Sm.HSpeed() >= 500.f, Format("%.2f u/s", Sm.HSpeed()));
		}

		// 25. air stop: S against 400 u/s
		for (Mode Which : { Mode::PQL, Mode::VQL })
		{
			Sim Sm(Which, T);
			Sm.FloatAt(Vec3(0.f, 0.f, 1000.f), Vec3(400.f, 0.f, 0.f));
			Sm.Tick(Sm.Cmd(-127, 0, 0, 0.f));
			const double Expected = -(Sm.S.AirStopAccel * Sm.FrameTime() * 320.0);
			Check(Format("25. %s air stop per tick (AirStopAccel x frametime x 320)", ModeName(Which)),
				Sm.HSpeed() - 400.f, Expected, 0.01, "u/s");
		}

		// 26. crouch slide: half friction while faster than 320, for up to 2 s of slide time
		{
			Sim Sm(Mode::PQL, T);
			Sm.AddFloor();
			Sm.StandAt(0.f, 0.f, 0.f, 600.f);
			Sm.Ps.Flags |= PmFlag::Ducked;
			Sm.Tick(Sm.Cmd(0, 0, -127, 0.f));
			const double SlideDrop = 600.0 - Sm.HSpeed();
			const double FullDrop = 600.0 * Sm.S.WalkFriction * Sm.FrameTime();
			Check("26. crouch slide friction factor", SlideDrop / FullDrop, 0.5, 0.001);

			// keep it above 320 to use up the slide time
			int SlideTicks = 1;
			while (SlideTicks < 2000)
			{
				Sm.Ps.Velocity = Vec3(600.f, 0.f, 0.f);
				Sm.Tick(Sm.Cmd(0, 0, -127, 0.f));
				if (600.0 - Sm.HSpeed() > FullDrop * 0.75)
				{
					break;
				}
				++SlideTicks;
			}
			Check("26. crouch slide lasts pmove_CrouchSlideTime", SlideTicks * Sm.TickMs, 2000.0, Sm.TickMs, "ms");
		}
	}

	// --------------------------------------------------------------------------------------------
	// All presets: knockback, jump pad, teleporter, frame-rate independence

	void TestShared(double T)
	{
		Section(Format("All presets (%s)", RateName(T)).c_str());

		// a slow landing that the 0.25 u ground probe catches before the move touches the floor (the spawn drop
		// of 9 u): the speed into the floor is lost like in a collision, it must not come back as a bounce or
		// as extra running speed
		for (const Mode P : { Mode::VQL, Mode::PQL })
		{
			Sim Sm(P, T);
			Sm.AddFloor();
			Sm.FloatAt(Vec3(0.f, 0.f, kStandZ + 0.06f), Vec3(0.f, 0.f, -118.9f));
			float Highest = 0.f;
			for (int I = 0; I < Sm.Ticks(1000.0); ++I)
			{
				Sm.Tick(Sm.Cmd(0, 0, 0, 0.f));
				Highest = std::max(Highest, Sm.Ps.Origin.Z - kStandZ);
			}
			Check(Format("31. %s landing caught by the ground probe: no bounce (highest point)", ModeName(P)), Highest, 0.06, 0.01, "u");
			Check(Format("31. %s ... and at rest on the floor", ModeName(P)), Sm.Ps.OnGround() && std::abs(Sm.Ps.Velocity.Z) < 0.5f ? 1.0 : 0.0, 1.0, 0.0);

			Sim Run(P, T);
			Run.AddFloor();
			Run.FloatAt(Vec3(0.f, 0.f, kStandZ + 0.06f), Vec3(320.f, 0.f, -200.f));
			float Fastest = 0.f;
			for (int I = 0; I < 4; ++I)
			{
				Run.Tick(Run.Cmd(127, 0, 0, 0.f));
				Fastest = std::max(Fastest, Run.HSpeed());
			}
			Check(Format("31. %s running landing: no speed from the fall", ModeName(P)), Fastest, 320.0, 0.01, "u/s");

			// a jump into a stair riser in the same tick (auto hop landing right in front of the stairs): the air step
			// over the edge must not eat the jump (the user's playtest: "in Quake I fly up the stairs, here I stop")
			Sim Stair(P, T);
			Stair.AddFloor();
			for (int I = 0; I < 6; ++I)
			{
				Stair.World.AddBox(Vec3(20.f + I * 32.f, -128.f, 0.f), Vec3(52.f + I * 32.f, 128.f, (I + 1) * 16.f));
			}
			Stair.StandAt(0.f, 0.f, 0.f, 600.f);
			Stair.Tick(Stair.Cmd(127, 0, 127, 0.f, Button::AutoHop));
			const float UpAfterJump = Stair.Ps.Velocity.Z;
			float Slowest = 1.0e9f;
			for (int I = 0; I < Stair.Ticks(300.0); ++I)
			{
				Stair.Tick(Stair.Cmd(127, 0, 127, 0.f, Button::AutoHop));
				Slowest = std::min(Slowest, Stair.HSpeed());
			}
			Check(Format("31. %s jump into a stair riser keeps the jump (upward speed after the tick)", ModeName(P)), UpAfterJump > 250.f ? 1.0 : 0.0, 1.0, 0.0);
			// each riser passed in the air costs pmove_AirStepFriction (3 %): 600 -> 500 u/s after five
			Check(Format("31. %s ... and keeps the speed over the stairs (> 450 u/s, only the air step friction)", ModeName(P)), Slowest > 450.f ? 1.0 : 0.0, 1.0, 0.0);
		}

		// 32. Quake Live's double jump at walls (measured in the user's eyetoeye demo with his factory movement): a jump
		// that runs into a wall while the floor is still within pmove_StepHeight (22) below jumps again on the jump key,
		// like off a step: take-off = the upward speed (ramp jump) + 275 + 48 (step bonus), no chain bonus. Hitting the
		// wall higher up (the floor more than a step below) or no wall: no second jump
		// Only out of shallow liquid (eyetoeye's 16 u lava): never at a dry wall (variant 3).
		for (int Variant = 0; Variant < 4; ++Variant) // 0 wall hit low, 1 wall hit high, 2 no wall, 3 dry wall hit low
		{
			Sim Sm(Mode::UserFactories, T);
			Sm.AddFloor();
			if (Variant != 3)
			{
				Sm.World.AddBox(Vec3(-4000.f, -4000.f, 0.f), Vec3(4000.f, 4000.f, 16.f), Contents::Lava);
			}
			if (Variant != 2)
			{
				const float Face = Variant == 1 ? 55.f : 25.f;
				Sm.World.AddBox(Vec3(Face, -1000.f, 0.f), Vec3(Face + 64.f, 1000.f, 200.f));
			}
			Sm.StandAt(0.f, 0.f, 0.f, 300.f);
			Sm.Tick(Sm.Cmd(127, 0, 127, 0.f, Button::AutoHop));
			const double FirstJump = Sm.Ps.LastJumpTime;
			while (Sm.Ps.CommandTime - FirstJump < 250.0 && Sm.Ps.LastJumpTime == FirstJump)
			{
				Sm.Tick(Sm.Cmd(127, 0, 127, 0.f, Button::AutoHop));
			}
			const bool bSecond = Sm.Ps.LastJumpTime > FirstJump;
			if (Variant == 0)
			{
				Check("32. double jump at a wall hit with the floor a step below: second jump", bSecond ? 1.0 : 0.0, 1.0, 0.0);
				Check("32. ... after pmove_JumpTimeDeltaMin (50 ms)", Sm.Ps.LastJumpTime - FirstJump, 50.0, 7.9, "ms");
				Check("32. ... take-off minus the kept upward speed = 275 + 48", Sm.Ps.LastJumpVelocity - Sm.Ps.LastJumpRampPart, 323.0, 0.01, "u/s");
				Check("32. ... the upward speed is kept (ramp jump)", Sm.Ps.LastJumpRampPart > 200.f ? 1.0 : 0.0, 1.0, 0.0);
				Check("32. ... no chain bonus", Sm.Ps.LastJumpChainPart, 0.0, 0.0);
			}
			else
			{
				Check(Format("32. no double jump %s", Variant == 1 ? "when the wall is hit with the floor more than a step below"
					: Variant == 2 ? "without a wall" : "at a dry wall"),
					bSecond ? 1.0 : 0.0, 0.0, 0.0);
			}
		}

		// 33. Quake Live's jump off a ledge reached by an air step while moving up (the third jump of the user's eyetoeye
		// demo, onto the platform's edge): the jump key jumps from the ledge with the step bonus and the upward speed.
		// Here the floor is 40 u below by then, so it is not the wall double jump of test 32
		{
			Sim Sm(Mode::UserFactories, T);
			Sm.AddFloor();
			Sm.World.AddBox(Vec3(76.f, -1000.f, 0.f), Vec3(300.f, 1000.f, 60.f));
			Sm.StandAt(0.f, 0.f, 0.f, 300.f);
			Sm.Tick(Sm.Cmd(127, 0, 127, 0.f, Button::AutoHop));
			const double FirstJump = Sm.Ps.LastJumpTime;
			bool bAirStep = false;
			while (Sm.Ps.CommandTime - FirstJump < 400.0 && Sm.Ps.LastJumpTime == FirstJump)
			{
				Sm.Tick(Sm.Cmd(127, 0, 127, 0.f, Button::AutoHop));
				bAirStep |= Sm.HasEvent(MoveEvent::AirStep);
			}
			Check("33. air step onto a ledge while moving up, then a jump from it", bAirStep && Sm.Ps.LastJumpTime > FirstJump ? 1.0 : 0.0, 1.0, 0.0);
			Check("33. ... with the step bonus and the upward speed kept", Sm.Ps.LastJumpVelocity - Sm.Ps.LastJumpRampPart, 323.0, 0.01, "u/s");
		}

		// The push comes from the real weapon values (QMove::WeaponSettings, SplashKnockbackBase, g_knockback_z_self):
		// Quake Live keeps Quake III's rocket push (100) although the splash damage is 84 -> 100 x 1.10 = 110 -> 550 u/s
		struct RocketCase
		{
			Mode P;
			const char* Name;
			WeaponSettings W;
			uint32_t DmFlags;
			float ExpectedPush;
			int ExpectedSelfDamage;
			float ExpectedWithJump;
		};
		WeaponSettings Q3W;
		Q3W.Q3Splash = 1.f;
		Q3W.MaxKnockback = 200.f;
		WeaponSettings UserW;
		UserW.KnockRocket = 1.1f;   // the user's (and Quake Live's PQL) factories
		UserW.KnockbackZ = 40.f;    // on others only; rocket jumps keep g_knockback_z_self 24
		UserW.MaxKnockback = 160.f;
		const RocketCase Cases[] = {
			{ Mode::Q3Ref, "Q3 reference", Q3W, 0u, 500.f, 50, 770.f },
			{ Mode::VQL, "VQL", WeaponSettings(), 0u, 550.f, 42, 825.f },
			{ Mode::UserFactories, "user factories", UserW, 60u, 550.f, 0, 825.f },
		};
		for (const RocketCase& C : Cases)
		{
			float Direct = 0.f, Splash = 0.f, Radius = 0.f, Knock = 0.f, KnockSelf = 0.f;
			ProjectileValues(static_cast<uint8_t>(Weapon::RocketLauncher), C.W, Direct, Splash, Radius, Knock, KnockSelf);
			const float KnockBase = SplashKnockbackBase(static_cast<uint8_t>(Weapon::RocketLauncher), C.W);
			for (int WithJump = 0; WithJump < 2; ++WithJump)
			{
				Sim Sm(C.P, T);
				Sm.AddFloor();
				Sm.StandAt(0.f, 0.f);
				if (WithJump)
				{
					Sm.Tick(Sm.Cmd(0, 0, 127, 0.f)); // the jump happens in the move, the explosion after it
				}
				const Vec3 Feet = Sm.Ps.Origin - Vec3(0.f, 0.f, 24.f);
				const float Dist = DistanceToBox(Feet, Sm.Ps.Origin + Sm.Ps.Mins(), Sm.Ps.Origin + Sm.Ps.Maxs());
				const float Points = SplashPoints(Splash, Radius, Dist);
				const float Knockback = KnockbackFromDamage(SplashPoints(KnockBase, Radius, Dist), KnockSelf, C.W.MaxKnockback);
				const float Before = Sm.Ps.Velocity.Z;
				ApplyKnockback(Sm.Ps, SplashKnockbackDir(Sm.Ps.Origin, Feet, C.W.KnockbackZSelf), Knockback, C.W.Knockback);
				if (WithJump)
				{
					// take-off velocity + push (the value after the tick is one tick of gravity lower)
					const float Push = Sm.Ps.Velocity.Z - Before;
					Check(Format("27. %s rocket at own feet + jump in the same tick", C.Name), Sm.Ps.LastJumpVelocity + Push, C.ExpectedWithJump, 0.01, "u/s");
				}
				else
				{
					Check(Format("27. %s rocket at own feet: upward push", C.Name), Sm.Ps.Velocity.Z - Before, C.ExpectedPush, 0.01, "u/s");
					Check(Format("27. %s rocket at own feet: self damage", C.Name),
						SelfDamageToHealth(static_cast<int>(Points), C.DmFlags), C.ExpectedSelfDamage, 0.0, "hp");
				}
			}
		}

		// 27b. jump a moment after firing at the own feet (pm_splashJumpWindow 25 ms): in Quake Live the rocket explodes
		// with the next 40 Hz server frame, so a jump in the next 25 ms still came first; here it is a late jump
		for (const Mode P : { Mode::VQL, Mode::PQL })
		{
			auto Apex = [&](int JumpTick)
			{
				Sim Sm(P, T);
				Sm.AddFloor();
				Sm.StandAt(0.f, 0.f);
				const float Start = Sm.Ps.Origin.Z;
				for (int I = 0; I < 3; ++I)
				{
					Sm.Tick(Sm.Cmd(0, 0, 0, 0.f)); // standing, jump released
				}
				// the rocket at the feet goes off at the end of this tick (jump in the same tick when JumpTick is 0)
				Sm.Tick(Sm.Cmd(0, 0, JumpTick == 0 ? 127 : 0, 0.f));
				const WeaponSettings W;
				const Vec3 Feet = Sm.Ps.Origin - Vec3(0.f, 0.f, 24.f);
				const float Points = SplashPoints(SplashKnockbackBase(static_cast<uint8_t>(Weapon::RocketLauncher), W), W.SplashRadiusRocket,
					DistanceToBox(Feet, Sm.Ps.Origin + Sm.Ps.Mins(), Sm.Ps.Origin + Sm.Ps.Maxs()));
				ApplyKnockback(Sm.Ps, SplashKnockbackDir(Sm.Ps.Origin, Feet, W.KnockbackZSelf), KnockbackFromDamage(Points, W.KnockRocketSelf, W.MaxKnockback), W.Knockback);
				float Highest = Sm.Ps.Origin.Z;
				for (int I = 1; I < 400; ++I)
				{
					Sm.Tick(Sm.Cmd(0, 0, (JumpTick > 0 && I >= JumpTick) ? 127 : 0, 0.f));
					Highest = std::max(Highest, Sm.Ps.Origin.Z);
					if (Sm.Ps.Velocity.Z < 0.f && Sm.Ps.OnGround())
					{
						break;
					}
				}
				return Highest - Start;
			};
			const float Together = Apex(0);
			CheckTrue(Format("27b. %s rocket at the feet + jump in the same tick: apex (825^2 / 1600 = 425 u)", ModeName(P)), Together > 410.f && Together < 440.f,
				Format("%.1f u", Together));
			for (int Late = 1; Late <= 3; ++Late)
			{
				const float Height = Apex(Late);
				CheckTrue(Format("27b. %s jump %d tick(s) after the explosion still counts (apex within 15 u of together)", ModeName(P), Late),
					std::abs(Height - Together) < 15.f, Format("%.1f u", Height));
			}
			const float TooLate = Apex(5);
			CheckTrue(Format("27b. %s jump 5 ticks (39 ms) after: too late, only the push (550^2 / 1600 = 189 u)", ModeName(P)), TooLate > 170.f && TooLate < 200.f,
				Format("%.1f u", TooLate));
		}

		// 28. jump pad
		{
			Sim Sm(Mode::UserFactories, T);
			Sm.AddFloor();
			Sm.StandAt(0.f, 0.f);
			const Vec3 Target = Sm.Ps.Origin + Vec3(640.f, 256.f, 300.f);
			Sm.Ps.Velocity = JumpPadLaunchVelocity(Sm.Ps.Origin, Target, Sm.S.Gravity);
			Sm.Ps.GroundEntity = EntityNone;
			float Closest = Length(Sm.Ps.Origin - Target);
			for (int I = 0; I < 1000 && Sm.Ps.Velocity.Z > -100.f; ++I)
			{
				Sm.Tick(Sm.Cmd(0, 0, 0, 0.f));
				Closest = std::min(Closest, Length(Sm.Ps.Origin - Target));
			}
			Check("28. jump pad: closest distance to the target (top of the arc)", Closest, 0.0, 4.0, "u");
		}

		// 29. teleporter
		{
			Sim Sm(Mode::UserFactories, T);
			Sm.AddFloor();
			Sm.StandAt(0.f, 0.f);
			TeleportPlayer(Sm.Ps, Vec3(1000.f, 500.f, kStandZ), 0.f, 90.f);
			Check("29. teleporter exit speed", Sm.HSpeed(), 400.0, 0.01, "u/s");
			Check("29. teleporter exit direction (yaw)", VelocityYawDeg(Sm.Ps.Velocity), 90.0, 0.01, "deg");
			Check("29. teleporter view yaw", Sm.Ps.ViewYaw, 90.0, 0.0, "deg");
			CheckTrue("29. teleporter 160 ms timer active", Sm.Ps.PmTime == 160.0 && (Sm.Ps.Flags & PmFlag::TimeKnockback));
		}

		// 30. frame-rate independence: identical positions at any render frame rate
		{
			const int TotalTicks = static_cast<int>(std::lround(3000.0 / T));
			auto Script = [](int TickIndex, float& Yaw, int& Up)
			{
				Yaw = 40.f * std::sin(static_cast<float>(TickIndex) * 0.05f);
				Up = (TickIndex % 90) < 3 ? 127 : 0;
			};
			std::vector<Vec3> Results;
			const double Fps[] = { 30.0, 60.0, 144.0, 240.0, 500.0, 1000.0 };
			for (double F : Fps)
			{
				Sim Sm(Mode::UserFactories, T);
				Sm.AddFloor();
				Sm.World.AddBox(Vec3(300.f, -400.f, 0.f), Vec3(500.f, 400.f, 16.f));
				Sm.StandAt(0.f, 0.f);
				FixedTickClock Clock;
				Clock.SetTickRate(1000.0 / T);
				int Done = 0;
				while (Done < TotalTicks)
				{
					const int Due = Clock.Advance(1000.0 / F);
					for (int I = 0; I < Due && Done < TotalTicks; ++I, ++Done)
					{
						float Yaw;
						int Up;
						Script(Done, Yaw, Up);
						Sm.Tick(Sm.Cmd(127, -127, Up, Yaw));
					}
				}
				Results.push_back(Sm.Ps.Origin);
			}
			float Worst = 0.f;
			for (const Vec3& R : Results)
			{
				Worst = std::max(Worst, Length(R - Results[0]));
			}
			Check("30. same positions at 30/60/144/240/500/1000 fps", Worst, 0.0, 0.01, "u");
		}
	}

	void TestSanity()
	{
		Section("Sanity (axes, corners)");
		{
			Sim Sm(Mode::UserFactories, kTick128);
			Sm.AddFloor();
			Sm.StandAt(0.f, 0.f);
			for (int I = 0; I < 20; ++I)
			{
				Sm.Tick(Sm.Cmd(0, 127, 0, 0.f));
			}
			CheckTrue("holding strafe-right moves right (+Y)", Sm.Ps.Velocity.Y > 100.f && std::fabs(Sm.Ps.Velocity.X) < 0.01f,
				Format("velocity (%.1f, %.1f)", Sm.Ps.Velocity.X, Sm.Ps.Velocity.Y));
		}
		{
			// run diagonally into an inner 90 degree corner: must stop cleanly, no jitter, no NaN
			Sim Sm(Mode::UserFactories, kTick128);
			Sm.AddFloor();
			Sm.World.AddBox(Vec3(200.f, -500.f, 0.f), Vec3(300.f, 500.f, 128.f));
			Sm.World.AddBox(Vec3(-500.f, 200.f, 0.f), Vec3(300.f, 300.f, 128.f));
			Sm.StandAt(0.f, 0.f);
			for (int I = 0; I < 256; ++I)
			{
				Sm.Tick(Sm.Cmd(127, 0, 0, 45.f));
			}
			const Vec3 O = Sm.Ps.Origin;
			const bool bFinite = std::isfinite(O.X) && std::isfinite(O.Y) && std::isfinite(O.Z);
			CheckTrue("inner corner: stops in the corner", bFinite && O.X > 184.f && O.X < 185.f && O.Y > 184.f && O.Y < 185.f,
				Format("origin (%.3f, %.3f)", O.X, O.Y));
		}
		{
			// run into a (nearly vertical, non-axial) wall at 30 degrees: slide along it
			Sim Sm(Mode::UserFactories, kTick128);
			Sm.AddFloor();
			Sm.World.AddRampX(100.f, 400.f, -500.f, 500.f, 0.f, 89.f);
			Sm.StandAt(0.f, 0.f);
			for (int I = 0; I < 128; ++I)
			{
				Sm.Tick(Sm.Cmd(127, 0, 0, 30.f));
			}
			CheckTrue("slides along a wall hit at 30 degrees", Sm.Ps.Velocity.Y > 100.f, Format("velocity (%.1f, %.1f)", Sm.Ps.Velocity.X, Sm.Ps.Velocity.Y));
		}
	}

	// Network encoding (section 9): a client that restarts from the server's encoded state and replays
	// the same commands must end up bit-identical.
	void TestNetEncoding()
	{
		Section("Network encoding: state and command round trip, replay from a decoded state (128Hz)");
		Sim A(Mode::PQL, kTick128);
		A.AddFloor();
		A.World.AddBox(Vec3(300.f, -400.f, 0.f), Vec3(500.f, 400.f, 16.f));
		A.StandAt(0.f, 0.f);
		auto CmdFor = [&A](int I)
		{
			const int Up = (I % 70) < 2 ? 127 : 0;
			return A.Cmd(127, (I / 40) % 2 ? 127 : -127, Up, 30.f * std::sin(I * 0.03f), Button::AutoHop);
		};
		for (int I = 0; I < 300; ++I) { A.Tick(CmdFor(I)); }

		uint8_t Bytes[MaxStateBytes];
		const size_t Size = WriteState(A.Ps, Bytes, sizeof(Bytes));
		PlayerMoveState Decoded;
		const bool bRead = ReadState(Decoded, Bytes, Size);
		CheckTrue("state encodes and decodes", Size > 0 && bRead && SameSimulationState(A.Ps, Decoded), Format("%zu bytes", Size));

		Sim B(Mode::PQL, kTick128);
		B.AddFloor();
		B.World.AddBox(Vec3(300.f, -400.f, 0.f), Vec3(500.f, 400.f, 16.f));
		B.Ps = Decoded;
		bool bSame = true;
		for (int I = 300; I < 900; ++I)
		{
			UserCmd C = CmdFor(I);
			C.ViewTime = 0x9E3779B9u + static_cast<uint32_t>(I); // lag-compensation clock travels along
			uint8_t CmdData[CmdBytes];
			UserCmd Received;
			const bool bCmdOk = WriteCmd(C, CmdData, sizeof(CmdData)) == CmdBytes && ReadCmd(Received, CmdData, CmdBytes)
				&& Received.ViewTime == C.ViewTime;
			A.Tick(C);
			B.Tick(Received);
			bSame = bSame && bCmdOk && SameSimulationState(A.Ps, B.Ps);
		}
		CheckTrue("replay from the decoded state stays bit-identical (600 ticks)", bSame,
			Format("origin A (%.3f %.3f %.3f) B (%.3f %.3f %.3f)", A.Ps.Origin.X, A.Ps.Origin.Y, A.Ps.Origin.Z, B.Ps.Origin.X, B.Ps.Origin.Y, B.Ps.Origin.Z));
	}

	// Highest ledge one jump reaches (W held, jump pressed once), trying every take-off distance.
	// Informational values for the calibration checklist (7.11), no pass/fail.
	int HighestLedge(Mode P, float StartSpeed)
	{
		int Best = 0;
		for (int Height = 20; Height <= 140; ++Height)
		{
			bool bReached = false;
			for (int Gap = 0; Gap <= 320 && !bReached; Gap += 2)
			{
				Sim Sm(P, kTick128);
				Sm.AddFloor();
				const float Face = 15.f + SurfaceEpsilon + static_cast<float>(Gap);
				Sm.World.AddBox(Vec3(Face, -500.f, 0.f), Vec3(Face + 500.f, 500.f, static_cast<float>(Height)));
				Sm.StandAt(0.f, 0.f, 0.f, StartSpeed);
				Sm.Tick(Sm.Cmd(127, 0, 127, 0.f));
				for (int I = 0; I < 160; ++I)
				{
					Sm.Tick(Sm.Cmd(127, 0, 0, 0.f));
				}
				bReached = Sm.Ps.OnGround() && Sm.Ps.Origin.Z > Height + 23.f;
			}
			if (!bReached)
			{
				break;
			}
			Best = Height;
		}
		return Best;
	}

	// Diagnosis: bunny hopping at high speed into the test map's staircase (12 x 16 u high, 32 u deep, top at 192 u)
	void ReportStairHop()
	{
		Section("Diagnosis: bunny hop at 600 u/s into the 16 u staircase (W + jump held, auto hop)");
		for (Mode P : { Mode::VQL, Mode::PQL })
		{
			Sim Sm(P, kTick128);
			Sm.AddFloor();
			for (int I = 0; I < 12; ++I)
			{
				Sm.World.AddBox(Vec3(1600.f + I * 32.f, -828.f, 0.f), Vec3(1632.f + I * 32.f, -572.f, (I + 1) * 16.f));
			}
			Sm.World.AddBox(Vec3(1984.f, -828.f, 0.f), Vec3(2240.f, -572.f, 192.f));
			Sm.FloatAt(Vec3(1300.f, -700.f, kStandZ + 30.f), Vec3(600.f, 0.f, 60.f));
			std::printf("  %s:\n", ModeName(P));
			bool bPrinted = false;
			for (int I = 0; I < Sm.Ticks(2500.0); ++I)
			{
				Sm.Tick(Sm.Cmd(127, 0, 127, 0.f, Button::AutoHop));
				const bool bNear = Sm.Ps.Origin.X > 1540.f;
				if (bNear && (I % 4 == 0 || Sm.Out.NumEvents > 0))
				{
					std::string Events;
					for (int E = 0; E < Sm.Out.NumEvents; ++E)
					{
						Events += Format(" ev%d(%.1f)", static_cast<int>(Sm.Out.Events[E].Type), Sm.Out.Events[E].Value);
					}
					std::printf("    t %4.0f ms  x %7.1f  z %6.1f  vx %6.1f  vz %6.1f  %s%s\n", I * Sm.TickMs, Sm.Ps.Origin.X, Sm.Ps.Origin.Z - kStandZ,
						Sm.Ps.Velocity.X, Sm.Ps.Velocity.Z, Sm.Ps.OnGround() ? "ground" : "air   ", Events.c_str());
					bPrinted = true;
				}
				if (Sm.Ps.Origin.X > 2240.f || (bPrinted && I * Sm.TickMs > 2000.0))
				{
					break;
				}
			}
		}
	}

	void ReportRiserJump()
	{
		Section("Diagnosis: jump into a stair riser at 600 u/s (6 steps of 16 u, 32 deep, from x 20)");
		Sim Stair(Mode::VQL, kTick128);
		Stair.AddFloor();
		for (int I = 0; I < 6; ++I)
		{
			Stair.World.AddBox(Vec3(20.f + I * 32.f, -128.f, 0.f), Vec3(52.f + I * 32.f, 128.f, (I + 1) * 16.f));
		}
		Stair.StandAt(0.f, 0.f, 0.f, 600.f);
		for (int I = 0; I < Stair.Ticks(400.0); ++I)
		{
			Stair.Tick(Stair.Cmd(127, 0, 127, 0.f, Button::AutoHop));
			std::string Events;
			for (int E = 0; E < Stair.Out.NumEvents; ++E)
			{
				Events += Format(" ev%d(%.1f)", static_cast<int>(Stair.Out.Events[E].Type), Stair.Out.Events[E].Value);
			}
			if (I < 12 || I % 4 == 0 || Stair.Out.NumEvents > 0)
			{
				std::printf("    t %4.0f ms  x %6.1f  z %6.1f  vx %6.1f  vz %6.1f  %s  n(%.2f %.2f %.2f)%s\n", (I + 1) * Stair.TickMs, Stair.Ps.Origin.X, Stair.Ps.Origin.Z - kStandZ,
					Stair.Ps.Velocity.X, Stair.Ps.Velocity.Z, Stair.Ps.OnGround() ? "ground" : "air   ", Stair.Ps.LastHitNormal.X, Stair.Ps.LastHitNormal.Y,
					Stair.Ps.LastHitNormal.Z, Events.c_str());
			}
		}
	}

	void ReportLedges()
	{
		Section("Calibration info (7.11): highest ledge reached by one jump with W held (128 Hz)");
		for (Mode P : { Mode::VQL, Mode::PQL, Mode::UserFactories })
		{
			std::printf("  INFO %-4s standing jump (from the wall): %3d u   running jump (320 u/s): %3d u\n",
				ModeName(P), HighestLedge(P, 0.f), HighestLedge(P, 320.f));
		}
	}
}

int main()
{
	std::printf("Quake movement core - automated movement tests (section 50 A)\n");
	std::printf("Game presets: VQL (default) and PQL. Tick 128 Hz\n");

	TestVq3Reference();
	TestVq3Collision();
	TestUser(kTick128);
	TestPql(kTick128);
	TestShared(kTick128);
	TestSanity();
	TestNetEncoding();
	TestWeapons();
	TestItems();
	ReportLedges();
	ReportStairHop();
	ReportRiserJump();

	std::printf("\n%d passed, %d failed\n", GPassed, GFailed);
	for (const std::string& F : GFailures)
	{
		std::printf("  FAILED: %s\n", F.c_str());
	}
	return GFailed;
}
