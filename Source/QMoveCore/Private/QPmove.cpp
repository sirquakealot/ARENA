// Movement step. Implemented from the specification in sections 7.6–7.8 of the build prompt
// (LICENSE MODE RELEASE: no Quake III source code was used).

#include "QPmove.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace QMove
{
	namespace
	{
		constexpr float kAirControlBase = 32.f;     // air control strength: k = 32 x 150 x d^2 x frametime
		constexpr float kAirControlScale = 150.f;
		constexpr float kKickOffSpeed = 10.f;       // moving away from the ground faster than this = airborne
		constexpr float kHardLandingSpeed = -200.f; // landing faster than this starts the landing timer
		constexpr double kLandingTimerMs = 250.0;
		constexpr float kSinkSpeed = 60.f;
		constexpr float kWaterJumpForward = 200.f;
		constexpr float kWaterJumpUp = 350.f;
		constexpr double kWaterJumpTimerMs = 2000.0;
		constexpr double kNoAmmoDelayMs = 500.0;
		constexpr float kDeadFriction = 20.f;
		constexpr float kNoclipFrictionScale = 1.5f;
		constexpr float kStepEventMin = 2.f;        // smaller raises are not steps
		constexpr float kMaxPitch = 90.f;

		bool IsOn(float Value) { return Value != 0.f; }

		// Removes the part of V that points into the plane; the overbounce pushes slightly away from it.
		Vec3 ClipToPlane(const Vec3& V, const Vec3& Normal, float Overbounce)
		{
			float Backoff = Dot(V, Normal);
			Backoff = (Backoff < 0.f) ? Backoff * Overbounce : Backoff / Overbounce;
			return V - Normal * Backoff;
		}

		class Mover
		{
		public:
			Mover(PlayerMoveState& InState, const UserCmd& InCmd, const MoveSettings& InSettings, ITraceProvider& InTrace,
				StepOutput* InOut, bool bInPartial)
				: Ps(InState), Cmd(InCmd), S(InSettings), Tr(InTrace), Out(InOut), bPartial(bInPartial)
			{
			}

			void Run();

		private:
			PlayerMoveState& Ps;
			UserCmd Cmd; // working copy: jump handling may clear upmove for this tick
			const MoveSettings& S;
			ITraceProvider& Tr;
			StepOutput* Out;
			const bool bPartial;

			double Msec = 0.0;
			float FrameTime = 0.f;
			float SpeedLimit = 320.f;
			Vec3 Forward, Right, Up;
			Vec3 PrevOrigin, PrevVelocity;
			TraceResult Ground;
			bool bCrouchSliding = false;
			// this command's move ran into a wall with the ground within a step below, or stepped up onto a ledge while
			// moving up: the jump key may jump (Run, step 6b)
			bool bWallJumpChance = false;

			void Event(MoveEvent Type, float Value = 0.f)
			{
				// a partial tick (the view between two ticks) reports only its steps up: the view eases them at once
				if (Out && (!bPartial || Type == MoveEvent::Step))
				{
					Out->AddEvent(Type, Value, Ps.GroundSurface);
				}
			}
			void Touch(int32_t Entity)
			{
				if (Out && !bPartial)
				{
					Out->AddTouch(Entity);
				}
			}
			void BoxTrace(TraceResult& Result, const Vec3& From, const Vec3& To)
			{
				Tr.Trace(Result, From, To, Ps.Mins(), Ps.Maxs());
			}

			void SetAirborne(bool bKeepGroundPlane)
			{
				Ps.GroundEntity = EntityNone;
				Ps.bGroundPlane = bKeepGroundPlane;
				Ps.bWalking = false;
			}

			float WishScale() const;
			void Accelerate(const Vec3& WishDir, float WishSpeed, float Accel);
			void ApplyFriction();
			void CapWishSpeedInWater(float& WishSpeed) const;

			void UpdateWaterLevel();
			bool LiquidNearFeet(const Vec3& Origin);
			void UpdateCrouch();
			void TraceGround();
			bool UnstickFromSolid();
			void LandImpact();
			void DropTimers();

			bool TryJump(bool bLate = false, bool bChain = true);
			void MoveWalk();
			void MoveAir();
			void TryLedgeClimb();
			void AirControl(const Vec3& WishDir);
			void MoveWater();
			bool TryWaterJump();
			void MoveWaterJump();
			void MoveFly();
			void MoveNoclip();
			void MoveDeadFriction();

			bool SlideMove(bool bGravity);
			bool ResolveClipPlanes(const Vec3* Planes, int NumPlanes, Vec3& EndVelocity);
			void StepSlideMove(bool bGravity);

			void UpdateWeapon();
			void BeginWeaponChange(int WeaponIndex);
			void FinishWeaponChange();
			void UpdateFootsteps();
			void WaterEvents(uint8_t PreviousLevel);
		};

		// -----------------------------------------------------------------------------------------
		// Tick (7.6)

		void Mover::Run()
		{
			Msec = Cmd.Msec();
			Msec = std::min(Msec, 200.0);
			Msec = bPartial ? std::max(Msec, 0.0) : std::max(Msec, 1.0);
			if (Msec <= 0.0)
			{
				return;
			}
			FrameTime = static_cast<float>(Msec * 0.001);
			Ps.CommandTime += Msec;

			SpeedLimit = S.Speed * ((Ps.Powerups & Powerup::Haste) ? S.HasteFactor : 1.f);

			// After respawning, jumping and firing stay blocked until attack and use are released.
			if (Ps.Type != PmType::Dead && !(Cmd.Buttons & (Button::Attack | Button::UseItem)))
			{
				Ps.Flags &= ~PmFlag::Respawned;
			}
			// Running players can't use the walk button for silent footsteps.
			if (std::abs(Cmd.ForwardMove) > 64 || std::abs(Cmd.RightMove) > 64)
			{
				Cmd.Buttons &= ~Button::Walk;
			}

			PrevOrigin = Ps.Origin;
			PrevVelocity = Ps.Velocity;

			// 1. view angles
			Ps.ViewPitch = std::clamp(NormalizeAngle180(ShortToAngle(Cmd.Angles[0])), -kMaxPitch, kMaxPitch);
			Ps.ViewYaw = ShortToAngle(Cmd.Angles[1]);
			AngleVectors(Ps.ViewPitch, Ps.ViewYaw, &Forward, &Right, &Up);

			if (Cmd.UpMove < 10)
			{
				Ps.Flags &= ~PmFlag::JumpHeld;
			}
			if (Ps.Type == PmType::Dead)
			{
				Cmd.ForwardMove = 0;
				Cmd.RightMove = 0;
				Cmd.UpMove = 0;
			}
			if (Cmd.ForwardMove < 0)
			{
				Ps.Flags |= PmFlag::BackwardsRun;
			}
			else if (Cmd.ForwardMove > 0 || (Cmd.ForwardMove == 0 && Cmd.RightMove != 0))
			{
				Ps.Flags &= ~PmFlag::BackwardsRun;
			}

			if (Ps.Type == PmType::Noclip)
			{
				MoveNoclip();
				DropTimers();
				return;
			}
			if (Ps.Type == PmType::Spectator)
			{
				UpdateCrouch();
				MoveFly();
				DropTimers();
				return;
			}
			if (Ps.Type == PmType::Freeze)
			{
				return;
			}

			// 2.–5.
			const uint8_t PreviousWaterLevel = Ps.WaterLevel;
			UpdateWaterLevel();
			UpdateCrouch();
			TraceGround();
			if (Ps.Type == PmType::Dead)
			{
				MoveDeadFriction();
			}
			DropTimers();

			// 5b. Quake Live runs projectiles at 40 Hz: a splash that just lifted the player off the ground (rocket at the
			// own feet) comes there only after the commands of the next 25 ms, so a jump pressed right after firing still
			// counts. Here own projectiles move with every 128 Hz command: the late jump keeps that window.
			if (!Ps.bWalking && Ps.Type == PmType::Normal && Ps.WaterLevel <= 1 && S.SplashJumpWindow > 0.f
				&& Ps.CommandTime - Ps.KickoffTime <= static_cast<double>(S.SplashJumpWindow) && Ps.LastJumpTime < Ps.KickoffTime)
			{
				TryJump(true);
			}

			// 6. choose the move
			if (Ps.Powerups & Powerup::Flight)
			{
				MoveFly();
			}
			else if (Ps.Flags & PmFlag::TimeWaterJump)
			{
				MoveWaterJump();
			}
			else if (Ps.WaterLevel > 1)
			{
				MoveWater();
			}
			else if (Ps.bWalking)
			{
				MoveWalk();
			}
			else
			{
				MoveAir();
			}

			// 6b. Quake Live's double jump at walls (StepSlideMove found the wall and the ground a step below): the jump
			// key jumps again as off a step - step jump bonus, no chain bonus, ramp jumps keep the upward speed.
			// Measured in Quake Live (the user's eyetoeye demo, PQL, 6 jumps): vz before + 275 + 48, every time.
			if (bWallJumpChance && Ps.Type == PmType::Normal && !Ps.bWalking)
			{
				const double StepBefore = Ps.LastStepTime;
				Ps.LastStepTime = Ps.CommandTime;
				if (!TryJump(false, false))
				{
					Ps.LastStepTime = StepBefore;
				}
			}

			// crouch slide time recharges while not sliding
			if (!bCrouchSliding)
			{
				Ps.CrouchSlideUsed = std::max(0.0, Ps.CrouchSlideUsed - Msec);
			}

			// 7.–9.
			TraceGround();
			UpdateWaterLevel();
			UpdateWeapon();
			UpdateFootsteps();
			WaterEvents(PreviousWaterLevel);

			if (IsOn(S.SnapVelocity) && !bPartial)
			{
				Ps.Velocity.X = std::nearbyint(Ps.Velocity.X);
				Ps.Velocity.Y = std::nearbyint(Ps.Velocity.Y);
				Ps.Velocity.Z = std::nearbyint(Ps.Velocity.Z);
			}
		}

		// -----------------------------------------------------------------------------------------
		// Shared formulas (7.7)

		float Mover::WishScale() const
		{
			return CmdScale(Cmd.ForwardMove, Cmd.RightMove, Cmd.UpMove, SpeedLimit, IsOn(S.JumpScalesWishSpeed));
		}

		void Mover::Accelerate(const Vec3& WishDir, float WishSpeed, float Accel)
		{
			const float Current = Dot(Ps.Velocity, WishDir);
			const float Add = WishSpeed - Current;
			if (Add <= 0.f)
			{
				return;
			}
			const float AccelSpeed = std::min(Accel * FrameTime * WishSpeed, Add);
			Ps.Velocity += WishDir * AccelSpeed;
		}

		void Mover::ApplyFriction()
		{
			Vec3 Planar = Ps.Velocity;
			if (Ps.bWalking)
			{
				Planar.Z = 0.f; // slopes don't count
			}
			const float Speed = Length(Planar);
			if (Speed < 1.f)
			{
				Ps.Velocity.X = 0.f;
				Ps.Velocity.Y = 0.f;
				return;
			}

			float Drop = 0.f;
			if (Ps.WaterLevel <= 1 && Ps.bWalking && !(Ps.GroundSurface & Surface::Slick) && !(Ps.Flags & PmFlag::TimeKnockback))
			{
				float Friction = (Cmd.ForwardMove != 0 && Cmd.RightMove != 0) ? S.CircleStrafeFriction : S.WalkFriction;
				if (IsOn(S.CrouchSlide) && (Ps.Flags & PmFlag::Ducked) && Speed > S.Speed && Ps.CrouchSlideUsed < S.CrouchSlideTime)
				{
					Friction *= S.CrouchSlideFriction;
					bCrouchSliding = true;
					Ps.CrouchSlideUsed += Msec;
				}
				const float Control = Speed < S.StopSpeed ? S.StopSpeed : Speed;
				Drop += Control * Friction * FrameTime;
			}
			if (Ps.WaterLevel > 0)
			{
				Drop += Speed * S.WaterFriction * static_cast<float>(Ps.WaterLevel) * FrameTime;
			}
			if (Ps.Powerups & Powerup::Flight)
			{
				Drop += Speed * S.FlightFriction * FrameTime;
			}
			if (Ps.Type == PmType::Spectator)
			{
				Drop += Speed * S.SpectatorFriction * FrameTime;
			}

			const float NewSpeed = std::max(Speed - Drop, 0.f) / Speed;
			Ps.Velocity *= NewSpeed;
		}

		void Mover::CapWishSpeedInWater(float& WishSpeed) const
		{
			if (Ps.WaterLevel == 0)
			{
				return;
			}
			float Factor;
			if (S.WaterWadeScale < 0.f)
			{
				// Quake III: linear between full speed and swim speed over the three water levels
				Factor = 1.f - (1.f - S.WaterSwimScale) * (static_cast<float>(Ps.WaterLevel) / 3.f);
			}
			else
			{
				Factor = Ps.WaterLevel >= 3 ? S.WaterSwimScale : S.WaterWadeScale;
			}
			WishSpeed = std::min(WishSpeed, SpeedLimit * Factor);
		}

		// -----------------------------------------------------------------------------------------
		// Water, crouch, ground

		void Mover::UpdateWaterLevel()
		{
			Ps.WaterLevel = 0;
			Ps.WaterType = 0;

			Vec3 Point = Ps.Origin;
			Point.Z = Ps.Origin.Z + Box::MinsZ + 1.f;
			const uint32_t FeetContents = Tr.PointContents(Point);
			if (!(FeetContents & Contents::Liquid))
			{
				return;
			}
			const float EyeSample = Ps.ViewHeight - Box::MinsZ;
			const float WaistSample = EyeSample * 0.5f;

			Ps.WaterType = FeetContents;
			Ps.WaterLevel = 1;
			Point.Z = Ps.Origin.Z + Box::MinsZ + WaistSample;
			if (Tr.PointContents(Point) & Contents::Liquid)
			{
				Ps.WaterLevel = 2;
				Point.Z = Ps.Origin.Z + Box::MinsZ + EyeSample;
				if (Tr.PointContents(Point) & Contents::Liquid)
				{
					Ps.WaterLevel = 3;
				}
			}
		}

		// pm_wallDoubleJump: liquid at the feet or at most pm_wallDoubleJumpLiquid below them (0 = no liquid needed)
		bool Mover::LiquidNearFeet(const Vec3& Origin)
		{
			if (S.WallDoubleJumpLiquid <= 0.f)
			{
				return true;
			}
			Vec3 Point = Origin;
			const float Feet = Origin.Z + Box::MinsZ;
			for (float Below = -1.f; Below <= S.WallDoubleJumpLiquid; Below += 1.f)
			{
				Point.Z = Feet - Below;
				if (Tr.PointContents(Point) & Contents::Liquid)
				{
					return true;
				}
			}
			return false;
		}

		void Mover::UpdateCrouch()
		{
			if (Ps.Type == PmType::Dead)
			{
				Ps.BoxMaxsZ = Box::MaxsZDead;
				Ps.ViewHeight = Box::ViewHeightDead;
				return;
			}

			if (Cmd.UpMove < 0)
			{
				Ps.Flags |= PmFlag::Ducked;
			}
			else if (Ps.Flags & PmFlag::Ducked)
			{
				// stand up only if the tall box fits
				TraceResult Test;
				Tr.Trace(Test, Ps.Origin, Ps.Origin, Ps.Mins(), Vec3(Box::HalfWidth, Box::HalfWidth, Box::MaxsZStanding));
				if (!Test.bAllSolid)
				{
					Ps.Flags &= ~PmFlag::Ducked;
				}
			}

			const bool bDucked = (Ps.Flags & PmFlag::Ducked) != 0;
			Ps.BoxMaxsZ = bDucked ? Box::MaxsZCrouched : Box::MaxsZStanding;
			Ps.ViewHeight = bDucked ? Box::ViewHeightCrouched : Box::ViewHeightStanding;
		}

		void Mover::TraceGround()
		{
			Vec3 Below = Ps.Origin;
			Below.Z -= GroundProbeDistance;
			BoxTrace(Ground, Ps.Origin, Below);

			if (Ground.bAllSolid && !UnstickFromSolid())
			{
				return;
			}

			if (Ground.Fraction == 1.f)
			{
				SetAirborne(false);
				return;
			}

			Ps.GroundNormal = Ground.Normal;
			Ps.GroundSurface = Ground.SurfaceFlags;

			// kicked off the ground (rocket jumps, ramp launches)
			if (Ps.Velocity.Z > 0.f && Dot(Ps.Velocity, Ground.Normal) > kKickOffSpeed)
			{
				SetAirborne(false);
				return;
			}

			// too steep: touching a ground plane, but not walking (sliding)
			if (Ground.Normal.Z < MinWalkNormal)
			{
				SetAirborne(true);
				return;
			}

			Ps.bGroundPlane = true;
			Ps.bWalking = true;

			if (Ps.Flags & PmFlag::TimeWaterJump)
			{
				Ps.Flags &= ~PmFlag::AllTimes;
				Ps.PmTime = 0.0;
			}

			if (Ps.GroundEntity == EntityNone)
			{
				LandImpact();
				if (PrevVelocity.Z < kHardLandingSpeed)
				{
					Ps.Flags |= PmFlag::TimeLand;
					Ps.PmTime = kLandingTimerMs;
				}
				// The ground probe can find the floor before the move touched it (a slow fall ends less than
				// 0.25 u above it). The speed into the floor is lost as in a collision; otherwise the walk move
				// would turn it along the floor into a bounce or extra running speed.
				if (Dot(Ps.Velocity, Ground.Normal) < 0.f)
				{
					Ps.Velocity = ClipToPlane(Ps.Velocity, Ground.Normal, Overclip);
				}
			}

			Ps.GroundEntity = Ground.Entity == EntityNone ? EntityWorld : Ground.Entity;
			Touch(Ground.Entity);
		}

		// The box starts inside something: nudge the origin by up to 1 u per axis to a free spot.
		bool Mover::UnstickFromSolid()
		{
			static const int Order[3] = { 0, 1, -1 };
			for (int KIndex : { 1, 0, 2 })
			{
				for (int IIndex = 0; IIndex < 3; ++IIndex)
				{
					for (int JIndex = 0; JIndex < 3; ++JIndex)
					{
						const Vec3 Nudge(static_cast<float>(Order[IIndex]), static_cast<float>(Order[JIndex]), static_cast<float>(Order[KIndex]));
						if (Nudge.X == 0.f && Nudge.Y == 0.f && Nudge.Z == 0.f)
						{
							continue;
						}
						const Vec3 Candidate = Ps.Origin + Nudge;
						TraceResult Test;
						BoxTrace(Test, Candidate, Candidate);
						if (!Test.bAllSolid)
						{
							Ps.Origin = Candidate;
							Vec3 Below = Candidate;
							Below.Z -= GroundProbeDistance;
							BoxTrace(Ground, Candidate, Below);
							return true;
						}
					}
				}
			}
			SetAirborne(false);
			return false;
		}

		void Mover::LandImpact()
		{
			// exact vertical impact speed from the ballistic equation over this tick
			const float Dist = Ps.Origin.Z - PrevOrigin.Z;
			const float Vel = PrevVelocity.Z;
			const float Acc = -S.Gravity;
			const float A = Acc * 0.5f;
			const float B = Vel;
			const float C = -Dist;
			const float Den = B * B - 4.f * A * C;
			if (Den < 0.f || A == 0.f)
			{
				return;
			}
			const float T = (-B - std::sqrt(Den)) / (2.f * A);
			float Delta = Vel + T * Acc;
			Delta = Delta * Delta * 0.0001f;

			if (Ps.Flags & PmFlag::Ducked)
			{
				Delta *= 2.f;
			}
			if (Ps.WaterLevel == 3)
			{
				return;
			}
			if (Ps.WaterLevel == 2)
			{
				Delta *= 0.25f;
			}
			else if (Ps.WaterLevel == 1)
			{
				Delta *= 0.5f;
			}
			if (Delta < 1.f)
			{
				return;
			}

			Ps.LastFallDelta = Delta;
			if (!(Ground.SurfaceFlags & Surface::NoDamage))
			{
				if (Delta > 60.f) { Event(MoveEvent::FallFar, Delta); }
				else if (Delta > 40.f) { Event(MoveEvent::FallMedium, Delta); }
				else if (Delta > 7.f) { Event(MoveEvent::FallShort, Delta); }
				else { Event(MoveEvent::Footstep); }
			}
			Ps.BobCycle = 0;
		}

		void Mover::DropTimers()
		{
			if (Ps.PmTime > 0.0)
			{
				if (Msec >= Ps.PmTime)
				{
					Ps.Flags &= ~PmFlag::AllTimes;
					Ps.PmTime = 0.0;
				}
				else
				{
					Ps.PmTime -= Msec;
				}
			}
		}

		// -----------------------------------------------------------------------------------------
		// Jump (7.7 core + 7.8 Quake Live rules)

		bool Mover::TryJump(bool bLate, bool bChain)
		{
			if (Ps.Flags & PmFlag::Respawned)
			{
				return false;
			}
			if (Cmd.UpMove < 10)
			{
				return false;
			}

			const bool bAutoHop = IsOn(S.AutoHop) && (Cmd.Buttons & Button::AutoHop);
			if ((Ps.Flags & PmFlag::JumpHeld) && !bAutoHop)
			{
				Cmd.UpMove = 0; // holding jump must not slow down running
				return false;
			}
			if (S.JumpTimeDeltaMin > 0.f && Ps.CommandTime - Ps.LastJumpTime < static_cast<double>(S.JumpTimeDeltaMin))
			{
				Cmd.UpMove = 0;
				return false;
			}

			if (!bLate)
			{
				SetAirborne(false);
			}
			Ps.Flags |= PmFlag::JumpHeld;

			const double SincePrevious = Ps.CommandTime - Ps.LastJumpTime;
			float Velocity = S.JumpVelocity;
			uint8_t Bonus = 0;
			float RampPart = 0.f, ChainPart = 0.f, StepPart = 0.f;

			// a late jump came before the splash in Quake Live: no ramp part from the splash's upward speed
			if (!bLate && IsOn(S.RampJump) && Ps.Velocity.Z > 0.f)
			{
				RampPart = Ps.Velocity.Z * S.RampJumpScale;
				Velocity = RampPart + S.JumpVelocity;
				Bonus |= JumpBonus::Ramp;
			}
			if (bChain && IsOn(S.ChainJump) && S.JumpVelocityTimeThreshold > 0.f && SincePrevious < static_cast<double>(S.JumpVelocityTimeThreshold))
			{
				// full bonus in the first part of the window, then a linear fade to 0 at its end
				const float Fraction = static_cast<float>(SincePrevious / static_cast<double>(S.JumpVelocityTimeThreshold));
				const float FullPart = std::clamp(S.JumpVelocityTimeThresholdOffset, 0.f, 1.f);
				float Scale = 1.f;
				if (Fraction > FullPart)
				{
					Scale = FullPart < 1.f ? 1.f - (Fraction - FullPart) / (1.f - FullPart) : 0.f;
				}
				ChainPart = S.ChainJumpVelocity * std::clamp(Scale, 0.f, 1.f);
				if (ChainPart > 0.f)
				{
					Velocity += ChainPart;
					Bonus |= JumpBonus::Chain;
				}
			}
			if (IsOn(S.StepJump) && Ps.CommandTime - Ps.LastStepTime <= static_cast<double>(S.StepJumpWindow)
				&& (!(Ps.Flags & PmFlag::Ducked) || IsOn(S.CrouchStepJump)))
			{
				StepPart = S.StepJumpVelocity;
				Velocity += StepPart;
				Bonus |= JumpBonus::Step;
			}
			if (S.JumpVelocityMax > 0.f)
			{
				Velocity = std::min(Velocity, S.JumpVelocityMax);
			}

			// a late jump adds to the splash's push (there the jump came first, the push added to it)
			Ps.Velocity.Z = bLate ? Ps.Velocity.Z + Velocity : Velocity;
			Ps.LastJumpTime = Ps.CommandTime;
			Ps.KickoffTime = -1.0e9;
			Ps.LastJumpBonus = Bonus;
			Ps.LastJumpRampPart = RampPart;
			Ps.LastJumpChainPart = ChainPart;
			Ps.LastJumpStepPart = StepPart;
			Ps.LastJumpVelocity = Velocity;

			if (Cmd.ForwardMove < 0)
			{
				Ps.Flags |= PmFlag::BackwardsJump;
			}
			else
			{
				Ps.Flags &= ~PmFlag::BackwardsJump;
			}
			Event(MoveEvent::Jump, Velocity);
			return true;
		}

		// -----------------------------------------------------------------------------------------
		// Moves

		void Mover::MoveWalk()
		{
			if (Ps.WaterLevel > 2 && Dot(Forward, Ground.Normal) > 0.f)
			{
				MoveWater(); // swimming away from the ground
				return;
			}
			if (TryJump())
			{
				// no ground friction on a jump tick
				if (Ps.WaterLevel > 1)
				{
					MoveWater();
				}
				else
				{
					MoveAir();
				}
				return;
			}

			ApplyFriction();

			const float Scale = WishScale();
			Vec3 FlatForward = Forward;
			Vec3 FlatRight = Right;
			FlatForward.Z = 0.f;
			FlatRight.Z = 0.f;
			FlatForward = ClipToPlane(FlatForward, Ground.Normal, Overclip);
			FlatRight = ClipToPlane(FlatRight, Ground.Normal, Overclip);
			Normalize(FlatForward);
			Normalize(FlatRight);

			Vec3 WishDir = FlatForward * static_cast<float>(Cmd.ForwardMove) + FlatRight * static_cast<float>(Cmd.RightMove);
			float WishSpeed = Normalize(WishDir) * Scale;

			if ((Ps.Flags & PmFlag::Ducked) && WishSpeed > SpeedLimit * S.DuckScale)
			{
				WishSpeed = SpeedLimit * S.DuckScale;
			}
			CapWishSpeedInWater(WishSpeed);

			const bool bNoControl = (Ground.SurfaceFlags & Surface::Slick) || (Ps.Flags & PmFlag::TimeKnockback);
			Accelerate(WishDir, WishSpeed, bNoControl ? S.AirAccel : S.WalkAccel);
			if (bNoControl)
			{
				Ps.Velocity.Z -= S.Gravity * FrameTime;
			}

			// follow the ground plane without losing speed on slopes
			const float Speed = Length(Ps.Velocity);
			Ps.Velocity = ClipToPlane(Ps.Velocity, Ground.Normal, Overclip);
			Normalize(Ps.Velocity);
			Ps.Velocity *= Speed;

			if (Ps.Velocity.X == 0.f && Ps.Velocity.Y == 0.f)
			{
				return;
			}
			StepSlideMove(false);
		}

		void Mover::MoveAir()
		{
			ApplyFriction();

			const float Scale = WishScale();
			Vec3 FlatForward = Forward;
			Vec3 FlatRight = Right;
			FlatForward.Z = 0.f;
			FlatRight.Z = 0.f;
			Normalize(FlatForward);
			Normalize(FlatRight);

			Vec3 WishDir = FlatForward * static_cast<float>(Cmd.ForwardMove) + FlatRight * static_cast<float>(Cmd.RightMove);
			WishDir.Z = 0.f;
			float WishSpeed = Normalize(WishDir) * Scale;
			const float UncappedWishSpeed = WishSpeed;

			float Accel = Dot(Ps.Velocity, WishDir) < 0.f ? S.AirStopAccel : S.AirAccel;
			if (Cmd.ForwardMove == 0 && Cmd.RightMove != 0)
			{
				WishSpeed = std::min(WishSpeed, S.WishSpeed);
				Accel = S.StrafeAccel;
			}
			Accelerate(WishDir, WishSpeed, Accel);

			if (IsOn(S.AirControl) && Cmd.ForwardMove != 0 && Cmd.RightMove == 0 && UncappedWishSpeed > 0.f)
			{
				AirControl(WishDir);
			}

			// a too-steep ground plane: slide along it
			if (Ps.bGroundPlane)
			{
				Ps.Velocity = ClipToPlane(Ps.Velocity, Ground.Normal, Overclip);
			}

			StepSlideMove(true);
			TryLedgeClimb();
		}

		// pm_crouchLedge (own, not Quake): in the air with crouch and forward held, right against a wall whose top is at
		// most pm_crouchLedgeHeight above the feet - the player climbs onto it (the legs drawn in), the rise stops there
		void Mover::TryLedgeClimb()
		{
			if (!IsOn(S.CrouchLedge) || Ps.bWalking || Ps.Type != PmType::Normal || Cmd.UpMove >= 0 || Cmd.ForwardMove <= 0 || Ps.WaterLevel >= 2)
			{
				return;
			}
			Vec3 Ahead = Forward;
			Ahead.Z = 0.f;
			if (Normalize(Ahead) < 0.5f)
			{
				return;
			}
			// a steep wall right in front
			TraceResult Wall;
			BoxTrace(Wall, Ps.Origin, Ps.Origin + Ahead * 4.f);
			if (Wall.bStartSolid || Wall.Fraction >= 1.f || Wall.Normal.Z >= MinWalkNormal)
			{
				return;
			}
			// up, over the edge (at least 4 u onto it) and down onto its top
			const float Height = std::max(S.CrouchLedgeHeight, 0.f);
			TraceResult Rise;
			BoxTrace(Rise, Ps.Origin, Ps.Origin + Vec3(0.f, 0.f, Height));
			if (Rise.bAllSolid)
			{
				return;
			}
			TraceResult Over;
			BoxTrace(Over, Rise.EndPos, Rise.EndPos + Ahead * 8.f);
			if (Over.bAllSolid || Over.Fraction < 0.5f)
			{
				return;
			}
			TraceResult Down;
			BoxTrace(Down, Over.EndPos, Over.EndPos - Vec3(0.f, 0.f, Height));
			if (Down.bAllSolid || Down.bStartSolid || Down.Fraction >= 1.f || Down.Normal.Z < MinWalkNormal || Down.EndPos.Z <= Ps.Origin.Z + 1.f)
			{
				return;
			}
			const float Raised = Down.EndPos.Z - Ps.Origin.Z;
			Ps.Origin = Down.EndPos;
			Ps.Velocity.Z = std::min(Ps.Velocity.Z, 0.f); // on the ledge: no more rising
			Event(MoveEvent::Step, Raised);
		}

		// Turns the horizontal velocity toward the wish direction without changing the speed.
		void Mover::AirControl(const Vec3& WishDir)
		{
			const float ZSpeed = Ps.Velocity.Z;
			Ps.Velocity.Z = 0.f;
			Vec3 Dir = Ps.Velocity;
			const float Speed = Normalize(Dir);
			if (Speed > 0.f)
			{
				const float D = Dot(Dir, WishDir);
				if (D > 0.f)
				{
					const float K = kAirControlBase * kAirControlScale * D * D * FrameTime;
					Dir = Dir * Speed + WishDir * K;
					Normalize(Dir);
				}
				Ps.Velocity = Dir * Speed;
			}
			Ps.Velocity.Z = ZSpeed;
		}

		void Mover::MoveWater()
		{
			if (TryWaterJump())
			{
				MoveWaterJump();
				return;
			}

			ApplyFriction();

			const float Scale = CmdScale(Cmd.ForwardMove, Cmd.RightMove, Cmd.UpMove, SpeedLimit, true);
			Vec3 WishVel;
			if (Scale == 0.f)
			{
				WishVel = Vec3(0.f, 0.f, -kSinkSpeed);
			}
			else
			{
				WishVel = Forward * (Scale * static_cast<float>(Cmd.ForwardMove)) + Right * (Scale * static_cast<float>(Cmd.RightMove));
				WishVel.Z += Scale * static_cast<float>(Cmd.UpMove);
			}
			Vec3 WishDir = WishVel;
			float WishSpeed = Normalize(WishDir);
			WishSpeed = std::min(WishSpeed, SpeedLimit * S.WaterSwimScale);

			Accelerate(WishDir, WishSpeed, S.WaterAccelerate);

			// go up underwater slopes easily
			if (Ps.bGroundPlane && Dot(Ps.Velocity, Ground.Normal) < 0.f)
			{
				const float Speed = Length(Ps.Velocity);
				Ps.Velocity = ClipToPlane(Ps.Velocity, Ground.Normal, Overclip);
				Normalize(Ps.Velocity);
				Ps.Velocity *= Speed;
			}

			SlideMove(false);
		}

		bool Mover::TryWaterJump()
		{
			if (Ps.PmTime > 0.0 || Ps.WaterLevel != 2)
			{
				return false;
			}
			Vec3 Flat = Forward;
			Flat.Z = 0.f;
			Normalize(Flat);

			Vec3 Spot = Ps.Origin + Flat * 30.f;
			Spot.Z += 4.f;
			if (!(Tr.PointContents(Spot) & Contents::Solid))
			{
				return false;
			}
			Spot.Z += 16.f;
			if (Tr.PointContents(Spot) != 0)
			{
				return false;
			}

			Ps.Velocity = Flat * kWaterJumpForward;
			Ps.Velocity.Z = kWaterJumpUp;
			Ps.Flags |= PmFlag::TimeWaterJump;
			Ps.PmTime = kWaterJumpTimerMs;
			return true;
		}

		void Mover::MoveWaterJump()
		{
			StepSlideMove(true);
			Ps.Velocity.Z -= S.Gravity * FrameTime;
			if (Ps.Velocity.Z < 0.f)
			{
				Ps.Flags &= ~PmFlag::AllTimes;
				Ps.PmTime = 0.0;
			}
		}

		void Mover::MoveFly()
		{
			ApplyFriction();

			const float Scale = CmdScale(Cmd.ForwardMove, Cmd.RightMove, Cmd.UpMove, SpeedLimit, true);
			Vec3 WishVel;
			if (Scale != 0.f)
			{
				WishVel = Forward * (Scale * static_cast<float>(Cmd.ForwardMove)) + Right * (Scale * static_cast<float>(Cmd.RightMove));
				WishVel.Z += Scale * static_cast<float>(Cmd.UpMove);
			}
			Vec3 WishDir = WishVel;
			const float WishSpeed = Normalize(WishDir);

			Accelerate(WishDir, WishSpeed, S.FlyAccelerate);
			StepSlideMove(false);
		}

		void Mover::MoveNoclip()
		{
			Ps.ViewHeight = Box::ViewHeightStanding;

			const float Speed = Length(Ps.Velocity);
			if (Speed < 1.f)
			{
				Ps.Velocity = Vec3();
			}
			else
			{
				const float Control = Speed < S.StopSpeed ? S.StopSpeed : Speed;
				const float Drop = Control * S.WalkFriction * kNoclipFrictionScale * FrameTime;
				Ps.Velocity *= std::max(Speed - Drop, 0.f) / Speed;
			}

			const float Scale = CmdScale(Cmd.ForwardMove, Cmd.RightMove, Cmd.UpMove, SpeedLimit, true);
			Vec3 WishDir = Forward * static_cast<float>(Cmd.ForwardMove) + Right * static_cast<float>(Cmd.RightMove);
			WishDir.Z += static_cast<float>(Cmd.UpMove);
			const float WishSpeed = Normalize(WishDir) * Scale;

			Accelerate(WishDir, WishSpeed, S.WalkAccel);
			Ps.Origin += Ps.Velocity * FrameTime;
		}

		void Mover::MoveDeadFriction()
		{
			if (!Ps.bWalking)
			{
				return;
			}
			const float Speed = Length(Ps.Velocity) - kDeadFriction;
			if (Speed <= 0.f)
			{
				Ps.Velocity = Vec3();
			}
			else
			{
				Normalize(Ps.Velocity);
				Ps.Velocity *= Speed;
			}
		}

		// -----------------------------------------------------------------------------------------
		// Collision response (7.7 SlideMove / StepSlideMove)

		bool Mover::SlideMove(bool bGravity)
		{
			Vec3 Planes[MaxClipPlanes];
			int NumPlanes = 0;

			Vec3 PreSlideVelocity = Ps.Velocity;
			Vec3 EndVelocity = Ps.Velocity;
			if (bGravity)
			{
				EndVelocity.Z -= S.Gravity * FrameTime;
				Ps.Velocity.Z = (Ps.Velocity.Z + EndVelocity.Z) * 0.5f; // move with the average vertical speed
				PreSlideVelocity.Z = EndVelocity.Z;                       // a running timer keeps gravity
				if (Ps.bGroundPlane)
				{
					Ps.Velocity = ClipToPlane(Ps.Velocity, Ground.Normal, Overclip);
				}
			}

			float TimeLeft = FrameTime;

			// never turn against the ground plane or back against the original velocity
			if (Ps.bGroundPlane)
			{
				Planes[NumPlanes++] = Ground.Normal;
			}
			Planes[NumPlanes++] = Normalized(Ps.Velocity);

			int Bump = 0;
			for (; Bump < MaxBumps; ++Bump)
			{
				const Vec3 Target = Ps.Origin + Ps.Velocity * TimeLeft;
				TraceResult Hit;
				BoxTrace(Hit, Ps.Origin, Target);

				if (Hit.bAllSolid)
				{
					Ps.Velocity.Z = 0.f; // trapped: don't build up falling speed
					return true;
				}
				if (Hit.Fraction > 0.f)
				{
					Ps.Origin = Hit.EndPos;
				}
				if (Hit.Fraction == 1.f)
				{
					break;
				}

				Touch(Hit.Entity);
				Ps.LastHitNormal = Hit.Normal;
				if (Out && !bPartial)
				{
					Out->ImpactSpeed = std::max(Out->ImpactSpeed, -Dot(Ps.Velocity, Hit.Normal));
				}
				TimeLeft -= TimeLeft * Hit.Fraction;

				if (NumPlanes >= MaxClipPlanes)
				{
					Ps.Velocity = Vec3();
					return true;
				}

				// the same plane again: push the velocity out along it (epsilon issues on non-axial planes)
				bool bKnownPlane = false;
				for (int I = 0; I < NumPlanes; ++I)
				{
					if (Dot(Hit.Normal, Planes[I]) > 0.99f)
					{
						Ps.Velocity += Hit.Normal;
						bKnownPlane = true;
						break;
					}
				}
				if (bKnownPlane)
				{
					continue;
				}

				Planes[NumPlanes++] = Hit.Normal;
				if (!ResolveClipPlanes(Planes, NumPlanes, EndVelocity))
				{
					return true;
				}
			}

			if (bGravity)
			{
				Ps.Velocity = EndVelocity;
			}
			// quirk kept from Quake III: while a timer runs, collisions don't change the velocity
			if (Ps.PmTime > 0.0)
			{
				Ps.Velocity = PreSlideVelocity;
			}
			return Bump != 0;
		}

		// Makes the velocity parallel to every clip plane it runs into. Returns false when it stops dead.
		bool Mover::ResolveClipPlanes(const Vec3* Planes, int NumPlanes, Vec3& EndVelocity)
		{
			for (int I = 0; I < NumPlanes; ++I)
			{
				if (Dot(Ps.Velocity, Planes[I]) >= 0.1f)
				{
					continue; // not moving into this plane
				}

				Vec3 Clipped = ClipToPlane(Ps.Velocity, Planes[I], Overclip);
				Vec3 EndClipped = ClipToPlane(EndVelocity, Planes[I], Overclip);

				for (int J = 0; J < NumPlanes; ++J)
				{
					if (J == I || Dot(Clipped, Planes[J]) >= 0.1f)
					{
						continue;
					}
					Clipped = ClipToPlane(Clipped, Planes[J], Overclip);
					EndClipped = ClipToPlane(EndClipped, Planes[J], Overclip);

					if (Dot(Clipped, Planes[I]) >= 0.f)
					{
						continue; // no longer runs into the first plane
					}

					// slide along the crease of both planes
					Vec3 Crease = Cross(Planes[I], Planes[J]);
					Normalize(Crease);
					Clipped = Crease * Dot(Crease, Ps.Velocity);
					EndClipped = Crease * Dot(Crease, EndVelocity);

					for (int K = 0; K < NumPlanes; ++K)
					{
						if (K != I && K != J && Dot(Clipped, Planes[K]) < 0.1f)
						{
							Ps.Velocity = Vec3(); // three planes: stop dead
							return false;
						}
					}
				}

				Ps.Velocity = Clipped;
				EndVelocity = EndClipped;
				return true;
			}
			return true;
		}

		void Mover::StepSlideMove(bool bGravity)
		{
			const Vec3 StartOrigin = Ps.Origin;
			const Vec3 StartVelocity = Ps.Velocity;
			const bool bAirborne = !Ps.bWalking;

			if (!SlideMove(bGravity))
			{
				return; // got there on the first try
			}
			const float UnsteppedZ = Ps.Origin.Z;

			// Quake Live's double jump (pm_wallDoubleJump): airborne and moving up, the move runs into a wall while
			// walkable ground is at most pmove_StepHeight below the start - Quake III's condition for stepping up while
			// moving up. Quake Live lets the jump key jump again there, like off a step (Run, step 6b).
			// Measured in the user's demo: only with the feet in the liquid or up to ~2 u above its surface (6 u and more:
			// nothing); never at dry walls (pm_wallDoubleJumpLiquid).
			if (bAirborne && bGravity && StartVelocity.Z > 0.f && IsOn(S.WallDoubleJump) && IsOn(S.StepJump)
				&& std::abs(Ps.LastHitNormal.Z) < MinWalkNormal && LiquidNearFeet(StartOrigin))
			{
				Vec3 Below = StartOrigin;
				Below.Z -= S.StepHeight;
				TraceResult Down;
				BoxTrace(Down, StartOrigin, Below);
				bWallJumpChance |= Down.Fraction < 1.f && Down.Normal.Z >= MinWalkNormal;
			}

			// Quake III never steps up while moving upward unless walkable ground is right below.
			// pmove_AirSteps 1 drops that rule (7.8).
			if (!IsOn(S.AirSteps))
			{
				Vec3 Below = StartOrigin;
				Below.Z -= S.StepHeight;
				TraceResult Down;
				BoxTrace(Down, StartOrigin, Below);
				if (Ps.Velocity.Z > 0.f && (Down.Fraction == 1.f || Down.Normal.Z < MinWalkNormal))
				{
					return;
				}
			}

			Vec3 Above = StartOrigin;
			Above.Z += S.StepHeight;
			TraceResult UpTrace;
			BoxTrace(UpTrace, StartOrigin, Above);
			if (UpTrace.bAllSolid)
			{
				return; // can't step up
			}
			const float Raise = UpTrace.EndPos.Z - StartOrigin.Z;

			// slide again from the raised position with the original velocity, then put the box down
			Ps.Origin = UpTrace.EndPos;
			Ps.Velocity = StartVelocity;
			SlideMove(bGravity);

			Vec3 Below = Ps.Origin;
			Below.Z -= Raise;
			TraceResult Down;
			BoxTrace(Down, Ps.Origin, Below);
			if (!Down.bAllSolid)
			{
				Ps.Origin = Down.EndPos;
			}
			// An air step while moving up (a jump into a stair) keeps the upward speed: the jump goes on from the
			// step (Quake Live stair jumps). Clipping it against the step top would kill the jump on the spot and
			// leave the player running up the stairs with ground friction.
			const bool bRisingAirStep = bAirborne && bGravity && Ps.Velocity.Z > 0.f && IsOn(S.AirSteps);
			if (Down.Fraction < 1.f && !bRisingAirStep)
			{
				Ps.Velocity = ClipToPlane(Ps.Velocity, Down.Normal, Overclip);
			}

			const float Raised = Ps.Origin.Z - UnsteppedZ;
			if (Raised > kStepEventMin)
			{
				Ps.LastStepTime = Ps.CommandTime;
				const bool bLandedOnStep = Down.Fraction < 1.f && Down.Normal.Z >= MinWalkNormal;
				if (bAirborne && bGravity && bLandedOnStep && IsOn(S.AirSteps))
				{
					const float Keep = 1.f - S.AirStepFriction;
					Ps.Velocity.X *= Keep;
					Ps.Velocity.Y *= Keep;
					Event(MoveEvent::AirStep, Raised);
					// Quake Live: an air step onto a ledge while moving up lets the jump key jump from it (the user's
					// eyetoeye demo: up the platform's edge at vz 380, jump at once, 700 = the cap)
					bWallJumpChance |= bRisingAirStep && IsOn(S.WallDoubleJump) && IsOn(S.StepJump);
				}
				Event(MoveEvent::Step, Raised);
			}
		}

		// -----------------------------------------------------------------------------------------
		// Weapons, footsteps, water events

		void Mover::UpdateWeapon()
		{
			if (Ps.Flags & PmFlag::Respawned)
			{
				return;
			}
			if (Ps.Type == PmType::Dead)
			{
				Ps.Weapon = 0;
				return;
			}
			if (Ps.Type != PmType::Normal)
			{
				return;
			}

			if (Ps.WeaponTime > 0.0)
			{
				Ps.WeaponTime -= Msec;
			}

			// can't switch while firing, but again while lowering or raising
			if ((Ps.WeaponTime <= 0.0 || Ps.WeaponStateValue != WeaponState::Firing) && Ps.Weapon != Cmd.Weapon)
			{
				BeginWeaponChange(Cmd.Weapon);
			}
			if (Ps.WeaponTime > 0.0)
			{
				return;
			}

			// One phase change per tick (Quake III), except that a phase of 0 ms ends in the same tick.
			// With pmove_WeaponDropTime 0 + pmove_WeaponRaiseTime 0 the new weapon fires in the switch tick.
			if (Ps.WeaponStateValue == WeaponState::Dropping)
			{
				const bool bEmptyDrop = S.WeaponDropTime <= 0.f;
				FinishWeaponChange();
				if (!bEmptyDrop || Ps.WeaponTime > 0.0)
				{
					return;
				}
			}
			if (Ps.WeaponStateValue == WeaponState::Raising)
			{
				Ps.WeaponStateValue = WeaponState::Ready;
				if (S.WeaponRaiseTime > 0.f)
				{
					return;
				}
			}

			if (!(Cmd.Buttons & Button::Attack))
			{
				Ps.WeaponTime = 0.0;
				Ps.WeaponStateValue = WeaponState::Ready;
				return;
			}
			if (Ps.Weapon == 0)
			{
				return;
			}
			if (Ps.Weapon == static_cast<uint8_t>(Weapon::Gauntlet) && !Ps.bGauntletHit)
			{
				// the gauntlet only fires when it actually hits something
				Ps.WeaponTime = 0.0;
				Ps.WeaponStateValue = WeaponState::Ready;
				return;
			}

			Ps.WeaponStateValue = WeaponState::Firing;
			int16_t& Ammo = Ps.Ammo[Ps.Weapon];
			if (Ammo == 0)
			{
				Event(MoveEvent::NoAmmo);
				Ps.WeaponTime += kNoAmmoDelayMs;
				return;
			}
			if (Ammo > 0)
			{
				--Ammo;
			}

			Event(MoveEvent::FireWeapon, static_cast<float>(Ps.Weapon));
			double Refire = S.ReloadFor(Ps.Weapon);
			if (Ps.Powerups & Powerup::Haste)
			{
				Refire /= S.HasteFactor;
			}
			Ps.WeaponTime += Refire;
		}

		void Mover::BeginWeaponChange(int WeaponIndex)
		{
			if (WeaponIndex <= 0 || WeaponIndex >= NumWeaponSlots || !(Ps.OwnedWeapons & WeaponBit(WeaponIndex)))
			{
				return;
			}
			if (Ps.WeaponStateValue == WeaponState::Dropping)
			{
				return;
			}
			Event(MoveEvent::ChangeWeapon, static_cast<float>(WeaponIndex));
			Ps.WeaponStateValue = WeaponState::Dropping;
			Ps.WeaponTime += S.WeaponDropTime;
		}

		void Mover::FinishWeaponChange()
		{
			int WeaponIndex = Cmd.Weapon;
			if (WeaponIndex <= 0 || WeaponIndex >= NumWeaponSlots || !(Ps.OwnedWeapons & WeaponBit(WeaponIndex)))
			{
				WeaponIndex = 0;
			}
			Ps.Weapon = static_cast<uint8_t>(WeaponIndex);
			Ps.WeaponStateValue = WeaponState::Raising;
			Ps.WeaponTime += S.WeaponRaiseTime;
		}

		void Mover::UpdateFootsteps()
		{
			if (!Ps.OnGround() || (Cmd.ForwardMove == 0 && Cmd.RightMove == 0))
			{
				return;
			}
			float BobMove = 0.4f;
			if (Ps.Flags & PmFlag::Ducked)
			{
				BobMove = 0.5f;
			}
			else if (Cmd.Buttons & Button::Walk)
			{
				BobMove = 0.3f;
			}
			const int32_t Old = Ps.BobCycle;
			Ps.BobCycle = static_cast<int32_t>(static_cast<double>(Old) + BobMove * Msec) & 255;

			// two footsteps per cycle: whenever the cycle passes 64 or 192
			if (((Old + 64) ^ (Ps.BobCycle + 64)) & 128)
			{
				if (Ps.WaterLevel == 0)
				{
					if (!(Cmd.Buttons & Button::Walk) && !(Ps.GroundSurface & Surface::NoSteps))
					{
						Event(MoveEvent::Footstep);
					}
				}
				else if (Ps.WaterLevel == 1)
				{
					Event(MoveEvent::FootSplash);
				}
				else if (Ps.WaterLevel == 2)
				{
					Event(MoveEvent::Swim);
				}
			}
		}

		void Mover::WaterEvents(uint8_t PreviousLevel)
		{
			if (PreviousLevel == 0 && Ps.WaterLevel != 0) { Event(MoveEvent::WaterEnter); }
			if (PreviousLevel != 0 && Ps.WaterLevel == 0) { Event(MoveEvent::WaterLeave); }
			if (PreviousLevel != 3 && Ps.WaterLevel == 3) { Event(MoveEvent::WaterUnder); }
			if (PreviousLevel == 3 && Ps.WaterLevel != 3) { Event(MoveEvent::WaterClear); }
		}
	}

	// ---------------------------------------------------------------------------------------------

	float CmdScale(int ForwardMove, int RightMove, int UpMove, float Speed, bool bCountJump)
	{
		if (!bCountJump && UpMove > 0)
		{
			UpMove = 0; // VQL and PQL: holding jump does not lower the wish speed (pm_jumpScalesWishSpeed 0)
		}
		const int Max = std::max({ std::abs(ForwardMove), std::abs(RightMove), std::abs(UpMove) });
		if (Max == 0)
		{
			return 0.f;
		}
		const float Total = std::sqrt(static_cast<float>(ForwardMove * ForwardMove + RightMove * RightMove + UpMove * UpMove));
		return Speed * static_cast<float>(Max) / (127.f * Total);
	}

	void Step(PlayerMoveState& State, const UserCmd& Cmd, const MoveSettings& Settings, ITraceProvider& Trace,
		StepOutput* Out, const StepOptions& Options)
	{
		Mover M(State, Cmd, Settings, Trace, Out, Options.bPartial);
		M.Run();
	}

	void RunCommand(PlayerMoveState& State, const UserCmd& Cmd, const MoveSettings& Settings, ITraceProvider& Trace,
		StepOutput* Out, double MaxStepMs)
	{
		const int MaxPiece = std::max(16, static_cast<int>(MaxStepMs * 16.0)); // in 1/16 ms
		int Remaining = Cmd.Msec16;
		UserCmd Piece = Cmd;
		while (Remaining > 0)
		{
			const int Units = std::min(Remaining, MaxPiece);
			Piece.Msec16 = static_cast<uint16_t>(Units);
			Step(State, Piece, Settings, Trace, Out);
			Remaining -= Units;
			if (State.Flags & PmFlag::JumpHeld)
			{
				Piece.UpMove = 20;
			}
		}
	}

	void ForceViewAngles(PlayerMoveState& State, float PitchDeg, float YawDeg)
	{
		State.ViewPitch = PitchDeg;
		State.ViewYaw = YawDeg;
		State.ForcedPitch = PitchDeg;
		State.ForcedYaw = YawDeg;
		++State.AngleResetCount;
	}
}
