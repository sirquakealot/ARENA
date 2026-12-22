#include "QLBotNav.h"

#include "Algo/Reverse.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerStart.h"
#include "HAL/PlatformTime.h"
#include "QLCore.h"
#include "QLItems.h"
#include "QLMovers.h"
#include "QLVolumes.h"
#include "QLCvars.h"
#include "QPmove.h"
#include "QRules.h"
#include "QWeapons.h"

namespace
{
	using QMove::Vec3;

	const Vec3 BoxMins(-QMove::Box::HalfWidth, -QMove::Box::HalfWidth, QMove::Box::MinsZ);
	const Vec3 BoxMaxs(QMove::Box::HalfWidth, QMove::Box::HalfWidth, QMove::Box::MaxsZStanding);
	constexpr float SameFloor = 18.f;   // floors of one cell closer than this are one spot
	constexpr float MaxFall = 640.f;    // deeper drops are not used
	constexpr float RunSpeed = 320.f;
	constexpr int32 MaxNodes = 80000;
	constexpr int32 Directions[8][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 }, { 1, 1 }, { 1, -1 }, { -1, 1 }, { -1, -1 } };

	Vec3 ClipToPlane(const Vec3& V, const Vec3& N)
	{
		return V - N * (QMove::Dot(V, N) * QMove::Overclip);
	}

	struct FBuilder
	{
		const UQLWorldSubsystem* Volumes = nullptr;
		FQLTraceProvider Trace;
		QMove::MoveSettings Settings;
		QMove::WeaponSettings Weapons;
		TArray<int32> SeedNodes;   // where the flood started (spawns, items, teleporter exits)
		TArray<int32> ItemNodes;   // the items among them (rocket jump targets)
		TArray<int32> RocketTargets;
		TArray<FQLNavNode>& Nodes;
		TMap<FIntPoint, TArray<int32>>& Cells;
		TArray<TArray<FQLNavLink>> NodeLinks;
		TArray<int32> Open;

		FBuilder(TArray<FQLNavNode>& InNodes, TMap<FIntPoint, TArray<int32>>& InCells) : Nodes(InNodes), Cells(InCells) {}

		// the floor below a standing box, false if none (or too steep to stand on)
		bool Floor(const Vec3& From, float MaxDrop, Vec3& Out)
		{
			QMove::TraceResult T;
			Trace.Trace(T, From, From - Vec3(0.f, 0.f, MaxDrop), BoxMins, BoxMaxs);
			if (T.bStartSolid || T.Fraction >= 1.f || T.Normal.Z < QMove::MinWalkNormal)
			{
				return false;
			}
			Out = T.EndPos;
			return true;
		}

		// lava, slime, the void, or water up to the waist (no swimming yet)
		bool Hazard(const Vec3& Origin)
		{
			using namespace QMove::Contents;
			const uint32 Feet = Trace.PointContents(Origin + Vec3(0.f, 0.f, QMove::Box::MinsZ + 1.f));
			const uint32 Waist = Trace.PointContents(Origin);
			return ((Feet | Waist) & (Lava | Slime | Void)) != 0 || (Waist & Water) != 0;
		}

		const UQLTriggerComponent* TriggerAt(const Vec3& Origin) const
		{
			TArray<UQLTriggerComponent*> Touched;
			Volumes->FindTouchedTriggers(FBox(QL::ToUE(Origin + BoxMins), QL::ToUE(Origin + BoxMaxs)), Touched);
			return Touched.Num() > 0 ? Touched[0] : nullptr;
		}

		int32 AddOrFind(const Vec3& Origin)
		{
			TArray<int32>& InCell = Cells.FindOrAdd(FQLNavGraph::CellOf(Origin));
			for (const int32 Index : InCell)
			{
				if (FMath::Abs(Nodes[Index].Origin.Z - Origin.Z) < SameFloor)
				{
					return Index;
				}
			}
			if (Nodes.Num() >= MaxNodes)
			{
				return -1;
			}
			FQLNavNode Node;
			Node.Origin = Origin;
			Node.bTrigger = TriggerAt(Origin) != nullptr;
			const int32 Index = Nodes.Add(Node);
			NodeLinks.AddDefaulted();
			InCell.Add(Index);
			Open.Add(Index);
			return Index;
		}

		void AddLink(int32 From, const FQLNavLink& Link)
		{
			for (const FQLNavLink& Existing : NodeLinks[From])
			{
				if (Existing.To == Link.To)
				{
					return;
				}
			}
			NodeLinks[From].Add(Link);
		}

		// moves a standing box by Delta like the movement step on the ground: up walkable slopes and steps
		// (pmove_stepHeight), false at a wall; the end may hang over a drop (the caller finds the floor)
		bool Walk(const Vec3& From, const Vec3& Delta, Vec3& OutEnd)
		{
			Vec3 Pos = From;
			Vec3 Rem = Delta;
			for (int32 Iter = 0; Iter < 8 && QMove::Length2D(Rem) > 0.5f; ++Iter)
			{
				QMove::TraceResult T;
				Trace.Trace(T, Pos, Pos + Rem, BoxMins, BoxMaxs);
				if (T.bAllSolid)
				{
					return false;
				}
				Pos = T.EndPos;
				if (T.Fraction >= 1.f)
				{
					Rem = Vec3();
					break;
				}
				Rem = Rem * (1.f - T.Fraction);
				if (T.Normal.Z >= QMove::MinWalkNormal)
				{
					Rem = ClipToPlane(Rem, T.Normal); // up a ramp
					continue;
				}
				// a wall or a step: up by the step height, on, back down
				const Vec3 Flat(Rem.X, Rem.Y, 0.f);
				QMove::TraceResult Up, Forward, Down;
				Trace.Trace(Up, Pos, Pos + Vec3(0.f, 0.f, Settings.StepHeight), BoxMins, BoxMaxs);
				Trace.Trace(Forward, Up.EndPos, Up.EndPos + Flat, BoxMins, BoxMaxs);
				const float Want = QMove::Length2D(Flat);
				const float Got = QMove::Length2D(Forward.EndPos - Up.EndPos);
				if (Forward.bAllSolid || Got < 1.f)
				{
					return false;
				}
				Trace.Trace(Down, Forward.EndPos, Forward.EndPos - Vec3(0.f, 0.f, Settings.StepHeight), BoxMins, BoxMaxs);
				Pos = Down.EndPos;
				Rem = Flat * (1.f - Got / Want);
			}
			OutEnd = Pos;
			return true;
		}

		// Running from From along Dir (unit, flat) at Speed, with a jump on the first tick or off a ledge, simulated
		// with the movement step: where it lands. False if it lands nowhere safe.
		bool SimulateLeap(const Vec3& From, const Vec3& Dir, float Speed, bool bJump, Vec3& OutLanding, float& OutSeconds)
		{
			QMove::PlayerMoveState Ps;
			Ps.Origin = From;
			Ps.Velocity = Dir * Speed;
			Ps.GroundEntity = QMove::EntityWorld;
			Ps.bWalking = true;
			Ps.bGroundPlane = true;
			Ps.LastJumpTime = -1.0e6;
			const float Yaw = QMove::RadToDeg(std::atan2(Dir.Y, Dir.X));
			bool bAirborne = false;
			for (int32 Tick = 1; Tick <= 200; ++Tick)
			{
				QMove::UserCmd Cmd;
				Cmd.Msec16 = QMove::MsecToCmd(QL::TickMs);
				Cmd.Angles[1] = QMove::AngleToShort(Yaw);
				// keep the running speed of the variant (a slower run-up holds back)
				Cmd.ForwardMove = static_cast<int8>(FMath::Clamp(FMath::RoundToInt32(127.f * Speed / RunSpeed), 0, 127));
				Cmd.UpMove = (bJump && Tick == 1) ? 127 : 0;
				QMove::Step(Ps, Cmd, Settings, Trace, nullptr);
				if (!Ps.OnGround())
				{
					bAirborne = true;
					if (Ps.Origin.Z < From.Z - MaxFall || Hazard(Ps.Origin))
					{
						return false;
					}
					continue;
				}
				if (!bAirborne)
				{
					if (bJump || Tick > 64)
					{
						return false; // the jump did not leave the ground / never reached the ledge
					}
					continue; // still running to the edge
				}
				// landed: forward of the take-off, on a safe floor, not on a trigger
				if (QMove::Dot(Ps.Origin - From, Dir) < (bJump ? 24.f : 0.f) || Hazard(Ps.Origin) || TriggerAt(Ps.Origin))
				{
					return false;
				}
				OutLanding = Ps.Origin;
				OutSeconds = static_cast<float>(Tick * QL::TickMs / 1000.0);
				return true;
			}
			return false;
		}

		// A leap a bot can really make: it must also land at the same height when the run-up is slower or (a jump)
		// a little off to the side; bots never hit the perfect run-up. The landing node, or -1.
		int32 Leap(const Vec3& From, const Vec3& Dir, bool bJump, float& OutSeconds)
		{
			struct FVariant { float SpeedFactor; float YawOffset; };
			static const FVariant Variants[] = { { 1.f, 0.f }, { 0.8f, 0.f }, { 1.f, 7.f }, { 1.f, -7.f } };
			const int32 Count = bJump ? 4 : 2;
			Vec3 Main;
			float MainSeconds = 0.f;
			for (int32 V = 0; V < Count; ++V)
			{
				const float A = QMove::DegToRad(Variants[V].YawOffset);
				const Vec3 D(Dir.X * std::cos(A) - Dir.Y * std::sin(A), Dir.X * std::sin(A) + Dir.Y * std::cos(A), 0.f);
				Vec3 Landing;
				float Seconds = 0.f;
				if (!SimulateLeap(From, D, RunSpeed * Variants[V].SpeedFactor, bJump, Landing, Seconds))
				{
					return -1;
				}
				if (V == 0)
				{
					Main = Landing;
					MainSeconds = Seconds;
				}
				else if (FMath::Abs(Landing.Z - Main.Z) > 24.f)
				{
					return -1;
				}
			}
			OutSeconds = MainSeconds;
			return AddOrFind(Main);
		}
		// Is a jump worth simulating? A floor up to jump height above (in front of a wall), or one at about
		// the same height beyond a gap.
		bool JumpCandidate(const Vec3& From, const Vec3& Dir, bool bWall)
		{
			if (bWall)
			{
				QMove::TraceResult Up, Forward;
				Trace.Trace(Up, From, From + Vec3(0.f, 0.f, 64.f), BoxMins, BoxMaxs);
				if (Up.EndPos.Z - From.Z < 40.f)
				{
					return false;
				}
				Trace.Trace(Forward, Up.EndPos, Up.EndPos + Dir * 40.f, BoxMins, BoxMaxs);
				Vec3 Top;
				return Forward.Fraction >= 1.f && Floor(Forward.EndPos, 64.f, Top) && Top.Z - From.Z > Settings.StepHeight && Top.Z - From.Z < 66.f;
			}
			for (float Distance = 64.f; Distance <= 192.f; Distance += 32.f)
			{
				const Vec3 P = From + Dir * Distance + Vec3(0.f, 0.f, 8.f);
				QMove::TraceResult Clear;
				Trace.Trace(Clear, From + Vec3(0.f, 0.f, 8.f), P, BoxMins, BoxMaxs);
				if (Clear.Fraction < 1.f)
				{
					return false;
				}
				Vec3 Other;
				if (Floor(P, 48.f, Other) && FMath::Abs(Other.Z - From.Z) < 40.f && !Hazard(Other))
				{
					return true;
				}
			}
			return false;
		}

		void TryJump(int32 A, const Vec3& Dir, bool bWall)
		{
			const Vec3 From = Nodes[A].Origin;
			if (!JumpCandidate(From, Dir, bWall))
			{
				return;
			}
			float Seconds = 0.f;
			const int32 B = Leap(From, Dir, true, Seconds);
			if (B >= 0 && B != A && Nodes[B].Origin.Z > From.Z - 40.f)
			{
				FQLNavLink Link;
				Link.To = B;
				Link.Type = EQLNavLinkType::Jump;
				Link.Seconds = Seconds + 0.1f; // lining up for it
				AddLink(A, Link);
			}
		}

		// the eight neighbours of a standing spot: walk there and find the floor; at walls and drops, a jump
		void Expand(int32 A)
		{
			const Vec3 From = Nodes[A].Origin;
			const FIntPoint FromCell = FQLNavGraph::CellOf(From);
			for (const auto& D : Directions)
			{
				const Vec3 Dir = QMove::Normalized(Vec3(static_cast<float>(D[0]), static_cast<float>(D[1]), 0.f));
				Vec3 End, Landing;
				if (!Walk(From, Vec3(D[0] * FQLNavGraph::Spacing, D[1] * FQLNavGraph::Spacing, 0.f), End))
				{
					TryJump(A, Dir, true);
					continue;
				}
				if (!Floor(End, MaxFall, Landing))
				{
					Nodes[A].bEdge = true;
					TryJump(A, Dir, false);
					continue;
				}
				if (End.Z - Landing.Z > Settings.StepHeight + 2.f || Hazard(Landing))
				{
					TryJump(A, Dir, false); // a drop or a hazard ahead: maybe something to jump over to
				}
				if (Hazard(Landing))
				{
					Nodes[A].bEdge = true; // lava, slime or the void right next to it
					continue;
				}
				if (FQLNavGraph::CellOf(Landing) == FromCell)
				{
					continue;
				}
				// a jump pad or teleporter crossed on the way would throw the player elsewhere
				const UQLTriggerComponent* AtEnd = TriggerAt(Landing);
				const UQLTriggerComponent* OnTheWay = TriggerAt((From + Landing) * 0.5f);
				if (OnTheWay && OnTheWay != AtEnd)
				{
					continue;
				}
				const int32 B = AddOrFind(Landing);
				if (B < 0 || B == A)
				{
					continue;
				}
				FQLNavLink Link;
				Link.To = B;
				const float Fall = End.Z - Landing.Z;
				if (Fall > 2.f * Settings.StepHeight + 8.f)
				{
					// a long drop: a running player flies on while falling; where does it really land?
					float Seconds = 0.f;
					const int32 Real = Leap(From, Dir, false, Seconds);
					if (Real >= 0 && Real != A)
					{
						Link.To = Real;
						Link.Type = EQLNavLinkType::Drop;
						Link.Seconds = Seconds;
						AddLink(A, Link);
					}
					continue;
				}
				if (Fall > Settings.StepHeight + 2.f)
				{
					Link.Type = EQLNavLinkType::Drop;
					Link.Seconds = QMove::Length2D(Landing - From) / RunSpeed + FMath::Sqrt(2.f * Fall / Settings.Gravity);
				}
				else
				{
					Link.Type = EQLNavLinkType::Walk;
					Link.Seconds = QMove::Length(Landing - From) / RunSpeed;
				}
				AddLink(A, Link);
			}
		}

		// a spot on a jump pad or in a teleporter: fly (with the movement step) to where the player lands
		void ExpandTrigger(int32 A)
		{
			QMove::PlayerMoveState Ps;
			Ps.Origin = Nodes[A].Origin;
			EQLNavLinkType Type = EQLNavLinkType::JumpPad;
			bool bMoved = false;
			for (int32 Tick = 1; Tick <= 6 * 128; ++Tick)
			{
				QMove::UserCmd Cmd;
				Cmd.Msec16 = QMove::MsecToCmd(QL::TickMs);
				Cmd.Angles[0] = QMove::AngleToShort(Ps.ViewPitch);
				Cmd.Angles[1] = QMove::AngleToShort(Ps.ViewYaw);
				QMove::Step(Ps, Cmd, Settings, Trace, nullptr);
				// the triggers after the step, like the game
				TArray<UQLTriggerComponent*> Touched;
				Volumes->FindTouchedTriggers(FBox(QL::ToUE(Ps.Origin + Ps.Mins()), QL::ToUE(Ps.Origin + Ps.Maxs())), Touched);
				bool bInTrigger = false;
				for (const UQLTriggerComponent* Trigger : Touched)
				{
					bInTrigger = true;
					bMoved = true;
					if (Trigger->TriggerType == EQLTriggerType::JumpPad)
					{
						Ps.Velocity = QMove::JumpPadLaunchVelocity(QL::ToQuake(Trigger->GetTouchBox().GetCenter()), QL::ToQuake(Trigger->Target), Settings.Gravity);
					}
					else
					{
						QMove::TeleportPlayer(Ps, QL::ToQuake(Trigger->Target), Trigger->DestinationRotation.Pitch, Trigger->DestinationRotation.Yaw);
						if (Tick == 1)
						{
							Type = EQLNavLinkType::Teleport;
						}
						bInTrigger = false; // the destination is outside of it
						break;
					}
				}
				if (Ps.Type != QMove::PmType::Normal || Hazard(Ps.Origin))
				{
					return;
				}
				// back on the ground and in control again
				if (bMoved && !bInTrigger && Ps.OnGround())
				{
					const int32 B = AddOrFind(Ps.Origin);
					if (B >= 0 && B != A)
					{
						FQLNavLink Link;
						Link.To = B;
						Link.Type = Type;
						Link.Seconds = static_cast<float>(Tick * QL::TickMs / 1000.0);
						AddLink(A, Link);
					}
					return;
				}
			}
		}

		int32 AddSeed(const Vec3& Point)
		{
			static const float Offsets[5][2] = { { 0.f, 0.f }, { 16.f, 0.f }, { -16.f, 0.f }, { 0.f, 16.f }, { 0.f, -16.f } };
			for (const auto& O : Offsets)
			{
				Vec3 Spot;
				if (Floor(Point + Vec3(O[0], O[1], 8.f), 256.f, Spot) && !Hazard(Spot))
				{
					const int32 Node = AddOrFind(Spot);
					if (Node >= 0)
					{
						SeedNodes.AddUnique(Node);
					}
					return Node;
				}
			}
			return -1;
		}

		// After the flood: the items no spawn point leads to (up on ledges that need a rocket jump).
		void FindRocketTargets()
		{
			TArray<bool> Reached;
			Reached.Init(false, Nodes.Num());
			TArray<int32> Stack;
			for (const int32 Seed : SeedNodes)
			{
				if (!ItemNodes.Contains(Seed))
				{
					Reached[Seed] = true;
					Stack.Add(Seed);
				}
			}
			while (Stack.Num() > 0)
			{
				const int32 N = Stack.Pop(EAllowShrinking::No);
				for (const FQLNavLink& Link : NodeLinks[N])
				{
					if (!Reached[Link.To])
					{
						Reached[Link.To] = true;
						Stack.Add(Link.To);
					}
				}
			}
			for (const int32 Item : ItemNodes)
			{
				if (!Reached[Item])
				{
					RocketTargets.AddUnique(Item);
				}
			}
		}

		// Standing at From, facing Target (turned by YawOffset): jump and fire a rocket at the feet in the same
		// tick, then hold forward toward the target, like a bot does it. Where it lands.
		bool SimulateRocketJump(const Vec3& From, const Vec3& Target, float YawOffset, Vec3& OutLanding, float& OutSeconds)
		{
			QMove::PlayerMoveState Ps;
			Ps.Origin = From;
			Ps.GroundEntity = QMove::EntityWorld;
			Ps.bWalking = true;
			Ps.bGroundPlane = true;
			Ps.LastJumpTime = -1.0e6;
			Ps.ViewHeight = QMove::Box::ViewHeightStanding;
			Vec3 Flat = Target - From;
			Flat.Z = 0.f;
			QMove::Normalize(Flat);
			const float Yaw = QMove::RadToDeg(std::atan2(Flat.Y, Flat.X)) + YawOffset;
			const float Pitch = FQLBotPathFollower::RocketJumpPitch;
			float Direct = 0.f, Splash = 0.f, Radius = 0.f, Knock = 0.f, KnockSelf = 0.f;
			QMove::ProjectileValues(static_cast<uint8_t>(QMove::Weapon::RocketLauncher), Weapons, Direct, Splash, Radius, Knock, KnockSelf);
			QMove::Projectile Rocket;
			bool bRocket = false;
			// the rocket flies on with each tick; when it hits, the splash pushes the player like PredictSelfSplash
			auto StepRocket = [&](double Ms)
			{
				Vec3 Normal;
				const QMove::ProjectileEvent Event = QMove::StepProjectile(Rocket, Ms, Settings.Gravity, Trace, Weapons, &Normal);
				if (Event != QMove::ProjectileEvent::HitWorld && Event != QMove::ProjectileEvent::Expired)
				{
					return;
				}
				bRocket = false;
				const Vec3 Point = QMove::ExplosionPoint(Rocket, Weapons);
				const float Points = QMove::SplashPoints(QMove::SplashKnockbackBase(Rocket.Weapon, Weapons), Radius,
					QMove::DistanceToBox(Point, Ps.Origin + Ps.Mins(), Ps.Origin + Ps.Maxs()));
				if (Points > 0.f)
				{
					QMove::ApplyKnockback(Ps, QMove::SplashKnockbackDir(Ps.Origin, Point, Weapons.KnockbackZSelf),
						QMove::KnockbackFromDamage(Points, KnockSelf, Weapons.MaxKnockback), Weapons.Knockback);
				}
			};
			bool bAirborne = false;
			for (int32 Tick = 1; Tick <= 3 * 128; ++Tick)
			{
				QMove::UserCmd Cmd;
				Cmd.Msec16 = QMove::MsecToCmd(QL::TickMs);
				Cmd.Angles[0] = QMove::AngleToShort(Pitch);
				Cmd.Angles[1] = QMove::AngleToShort(Yaw);
				Cmd.ForwardMove = 127;
				Cmd.UpMove = Tick == 1 ? 127 : 0;
				QMove::Step(Ps, Cmd, Settings, Trace, nullptr);
				if (Tick == 1)
				{
					if (Ps.OnGround())
					{
						return false; // no jump from here
					}
					Vec3 Forward;
					QMove::AngleVectors(Pitch, Yaw, &Forward, nullptr, nullptr);
					Rocket = QMove::LaunchProjectile(static_cast<uint8_t>(QMove::Weapon::RocketLauncher), QMove::MuzzlePoint(Ps, Forward), Forward, Weapons, 1, 0);
					bRocket = true;
					StepRocket(QMove::ProjectilePrestepMs);
				}
				else if (bRocket)
				{
					StepRocket(QL::TickMs);
				}
				if (!Ps.OnGround())
				{
					bAirborne = true;
					if (Ps.Origin.Z < From.Z - MaxFall || Hazard(Ps.Origin))
					{
						return false;
					}
					continue;
				}
				if (!bAirborne || bRocket)
				{
					continue;
				}
				if (Hazard(Ps.Origin) || TriggerAt(Ps.Origin))
				{
					return false;
				}
				OutLanding = Ps.Origin;
				OutSeconds = static_cast<float>(Tick * QL::TickMs / 1000.0);
				return true;
			}
			return false;
		}

		// Rocket jumps up to an item no spawn point leads to: from the spots below it within reach of the push
		void TryRocketJumps(int32 TargetNode)
		{
			const Vec3 Target = Nodes[TargetNode].Origin;
			const FIntPoint Center = FQLNavGraph::CellOf(Target);
			TArray<TPair<float, int32>, TInlineAllocator<64>> Candidates;
			for (int32 X = -5; X <= 5; ++X)
			{
				for (int32 Y = -5; Y <= 5; ++Y)
				{
					if (const TArray<int32>* InCell = Cells.Find(Center + FIntPoint(X, Y)))
					{
						for (const int32 A : *InCell)
						{
							const Vec3& From = Nodes[A].Origin;
							const float Rise = Target.Z - From.Z;
							const float Away = QMove::Length2D(Target - From);
							if (Rise > 56.f && Rise < 300.f && Away < 168.f && !Nodes[A].bTrigger)
							{
								Candidates.Add(TPair<float, int32>(Away + FMath::Abs(Rise - 150.f) * 0.3f, A));
							}
						}
					}
				}
			}
			Candidates.Sort([](const TPair<float, int32>& L, const TPair<float, int32>& R) { return L.Key < R.Key; });
			int32 Made = 0;
			for (int32 I = 0; I < Candidates.Num() && I < 12 && Made < 2; ++I)
			{
				const int32 A = Candidates[I].Value;
				const Vec3 From = Nodes[A].Origin;
				// it must work a little off the line too (a bot is never exact)
				bool bOk = true;
				float Seconds = 0.f;
				for (const float Offset : { 0.f, 6.f, -6.f })
				{
					Vec3 Landing;
					float S = 0.f;
					if (!SimulateRocketJump(From, Target, Offset, Landing, S) || FMath::Abs(Landing.Z - Target.Z) > 18.f || QMove::Length2D(Landing - Target) > 96.f)
					{
						bOk = false;
						break;
					}
					Seconds = FMath::Max(Seconds, S);
				}
				if (bOk)
				{
					FQLNavLink Link;
					Link.To = TargetNode;
					Link.Type = EQLNavLinkType::RocketJump;
					Link.Seconds = Seconds + 1.f; // stopping, aiming down, the weapon
					AddLink(A, Link);
					++Made;
				}
			}
		}
	};
}

FIntPoint FQLNavGraph::CellOf(const QMove::Vec3& P)
{
	return FIntPoint(FMath::FloorToInt32(P.X / Spacing + 0.5f), FMath::FloorToInt32(P.Y / Spacing + 0.5f));
}

void FQLNavGraph::GatherSeeds(UWorld* World, TArray<QMove::Vec3>& OutSeeds)
{
	OutSeeds.Reset();
	if (!World)
	{
		return;
	}
	for (TActorIterator<APlayerStart> It(World); It; ++It)
	{
		OutSeeds.Add(QL::ToQuake(It->GetActorLocation()) - QL::BoxCenterOffset(QMove::Box::MaxsZStanding));
	}
	if (const UQLWorldSubsystem* Volumes = World->GetSubsystem<UQLWorldSubsystem>())
	{
		for (const TWeakObjectPtr<AQLItem>& Item : Volumes->GetItems())
		{
			if (Item.IsValid() && !Item->IsDropped())
			{
				OutSeeds.Add(Item->GetQuakeOrigin() + QMove::Vec3(0.f, 0.f, 16.f));
			}
		}
		for (const TWeakObjectPtr<UQLTriggerComponent>& Trigger : Volumes->GetTriggers())
		{
			if (Trigger.IsValid() && Trigger->TriggerType == EQLTriggerType::Teleporter)
			{
				OutSeeds.Add(QL::ToQuake(Trigger->Target));
			}
		}
	}
}

// a build in progress (time-sliced over frames)
struct FQLNavBuilder
{
	FBuilder B;
	int32 NextOpen = 0;
	bool bRocketPhase = false;
	int32 NextRocketTarget = 0;
	double WorkMs = 0.0;
	double StartSeconds = 0.0;
	TWeakObjectPtr<UWorld> World;
	struct FLift
	{
		int32 Bottom = -1;
		QMove::Vec3 Top;  // where a player stands at the top
		float Reach = 0.f; // the top node: the nearest standing spot this far around (the edge of the shaft)
		float Seconds = 0.f;
	};
	TArray<FLift> Lifts;

	FQLNavBuilder(TArray<FQLNavNode>& InNodes, TMap<FIntPoint, TArray<int32>>& InCells) : B(InNodes, InCells) {}
};

FQLNavGraph::FQLNavGraph() = default;
FQLNavGraph::~FQLNavGraph() = default;

int32 FQLNavGraph::Build(UWorld* World, const QMove::MoveSettings& Settings, const TArray<QMove::Vec3>& Seeds, const TArray<QMove::Vec3>* ItemSpots)
{
	if (!BeginBuild(World, Settings, Seeds, ItemSpots))
	{
		return 0;
	}
	ContinueBuild(1.0e12);
	return Nodes.Num();
}

bool FQLNavGraph::BeginBuild(UWorld* World, const QMove::MoveSettings& Settings, const TArray<QMove::Vec3>& Seeds, const TArray<QMove::Vec3>* ItemSpots)
{
	Builder.Reset();
	bReady = false;
	Nodes.Reset();
	Links.Reset();
	Cells.Reset();
	const UQLWorldSubsystem* Volumes = World ? World->GetSubsystem<UQLWorldSubsystem>() : nullptr;
	if (!Volumes)
	{
		return false;
	}
	NavTrace.Init(World, nullptr);
	NavTrace.SetNavigation();
	StepHeight = Settings.StepHeight;

	Builder = MakeUnique<FQLNavBuilder>(Nodes, Cells);
	Builder->World = World;
	Builder->StartSeconds = FPlatformTime::Seconds();
	FBuilder& B = Builder->B;
	B.Volumes = Volumes;
	B.Settings = Settings;
	QLCvars::ReadWeaponSettings(B.Weapons);
	B.Trace.Init(World, nullptr);
	B.Trace.SetNavigation();
	for (const QMove::Vec3& Seed : Seeds)
	{
		B.AddSeed(Seed);
	}
	// platforms: the graph sees them at the bottom; a link from there to the nearest spot at the top (FinishBuild)
	if (const FQLMovers* Movers = Volumes->GetMovers())
	{
		for (const FQLMovers::FMover& M : Movers->Movers)
		{
			if (M.Type != QLMover::EType::Plat)
			{
				continue;
			}
			const FVector Center = M.Bounds.GetCenter();
			const QMove::Vec3 Above(static_cast<float>(Center.X), static_cast<float>(Center.Y), static_cast<float>(M.Bounds.Max.Z + 30.0));
			FQLNavBuilder::FLift Lift;
			Lift.Bottom = B.AddSeed(Above + QMove::Vec3(0.f, 0.f, static_cast<float>(M.Pos1.Z)));
			Lift.Top = QMove::Vec3(Above.X, Above.Y, static_cast<float>(M.Bounds.Max.Z + M.Pos2.Z) - QMove::Box::MinsZ + QMove::SurfaceEpsilon);
			Lift.Reach = static_cast<float>(FMath::Max(M.Bounds.GetSize().X, M.Bounds.GetSize().Y) * 0.5 + 48.0);
			Lift.Seconds = static_cast<float>(M.Duration) + 0.5f;
			if (Lift.Bottom >= 0)
			{
				Builder->Lifts.Add(Lift);
				// the floor around the top: seeds, so the graph spreads there even if nothing else leads up
				const float Out = Lift.Reach - 24.f;
				for (const QMove::Vec3& Side : { QMove::Vec3(Out, 0.f, 0.f), QMove::Vec3(-Out, 0.f, 0.f), QMove::Vec3(0.f, Out, 0.f), QMove::Vec3(0.f, -Out, 0.f) })
				{
					B.AddSeed(Lift.Top + Side);
				}
			}
			else
			{
				UE_LOG(LogQL, Display, TEXT("Bot navigation: no standing spot on the platform at (%.0f %.0f %.0f)"), Center.X, Center.Y, M.Bounds.Max.Z + M.Pos1.Z);
			}
		}
	}
	TArray<QMove::Vec3> Spots;
	if (ItemSpots)
	{
		Spots = *ItemSpots;
	}
	else
	{
		for (const TWeakObjectPtr<AQLItem>& Item : Volumes->GetItems())
		{
			if (Item.IsValid())
			{
				Spots.Add(Item->GetQuakeOrigin());
			}
		}
	}
	for (const QMove::Vec3& Spot : Spots)
	{
		const int32 Node = B.AddSeed(Spot);
		if (Node >= 0)
		{
			B.ItemNodes.AddUnique(Node);
		}
	}
	return true;
}

bool FQLNavGraph::ContinueBuild(double BudgetMs)
{
	if (!Builder.IsValid())
	{
		return bReady;
	}
	if (!Builder->World.IsValid())
	{
		Builder.Reset(); // the map went away
		return false;
	}
	const double Start = FPlatformTime::Seconds();
	FBuilder& B = Builder->B;
	// one node at a time (the jumps of a node take a fraction of a millisecond), until the budget is used
	while (Builder->NextOpen < B.Open.Num())
	{
		const int32 Node = B.Open[Builder->NextOpen++];
		if (Nodes[Node].bTrigger)
		{
			B.ExpandTrigger(Node);
		}
		else
		{
			B.Expand(Node);
		}
		if ((FPlatformTime::Seconds() - Start) * 1000.0 >= BudgetMs)
		{
			Builder->WorkMs += (FPlatformTime::Seconds() - Start) * 1000.0;
			return false;
		}
	}
	// then rocket jumps up to the items nothing else leads to
	if (!Builder->bRocketPhase)
	{
		Builder->bRocketPhase = true;
		B.FindRocketTargets();
	}
	while (Builder->NextRocketTarget < B.RocketTargets.Num())
	{
		B.TryRocketJumps(B.RocketTargets[Builder->NextRocketTarget++]);
		if ((FPlatformTime::Seconds() - Start) * 1000.0 >= BudgetMs)
		{
			Builder->WorkMs += (FPlatformTime::Seconds() - Start) * 1000.0;
			return false;
		}
	}
	Builder->WorkMs += (FPlatformTime::Seconds() - Start) * 1000.0;
	FinishBuild();
	return true;
}

void FQLNavGraph::FinishBuild()
{
	FBuilder& B = Builder->B;
	for (const FQLNavBuilder::FLift& Lift : Builder->Lifts)
	{
		// the nearest standing spot at the top (the platform there is a hole for the graph)
		int32 Top = -1;
		float Best = Lift.Reach;
		const FIntPoint Center = CellOf(Lift.Top);
		const int32 Radius = FMath::CeilToInt32(Lift.Reach / Spacing);
		for (int32 X = -Radius; X <= Radius; ++X)
		{
			for (int32 Y = -Radius; Y <= Radius; ++Y)
			{
				if (const TArray<int32>* InCell = Cells.Find(Center + FIntPoint(X, Y)))
				{
					for (const int32 Index : *InCell)
					{
						const float Dist = QMove::Length2D(Nodes[Index].Origin - Lift.Top);
						if (Dist < Best && FMath::Abs(Nodes[Index].Origin.Z - Lift.Top.Z) < 24.f)
						{
							Best = Dist;
							Top = Index;
						}
					}
				}
			}
		}
		if (Top >= 0)
		{
			B.NodeLinks[Lift.Bottom].Add(FQLNavLink{ Top, EQLNavLinkType::Lift, Lift.Seconds + Best / 320.f });
		}
		else
		{
			UE_LOG(LogQL, Display, TEXT("Bot navigation: no standing spot at the top of the platform at (%.0f %.0f %.0f)"), Lift.Top.X, Lift.Top.Y, Lift.Top.Z);
		}
	}
	// next to a deadly drop or lava: such spots cost more, so safer ways come first
	for (TArray<FQLNavLink>& NodeLinks : B.NodeLinks)
	{
		for (FQLNavLink& Link : NodeLinks)
		{
			Link.Seconds *= Nodes[Link.To].bEdge ? 2.5f : 1.f;
		}
	}

	// flat link array
	for (int32 I = 0; I < Nodes.Num(); ++I)
	{
		Nodes[I].FirstLink = Links.Num();
		Nodes[I].NumLinks = B.NodeLinks[I].Num();
		Links.Append(B.NodeLinks[I]);
	}
	BuildMs = Builder->WorkMs;
	const double Seconds = FPlatformTime::Seconds() - Builder->StartSeconds;
	Builder.Reset();
	bReady = true;
	UE_LOG(LogQL, Display, TEXT("Bot navigation: %d nodes, %d links (%d drops, %d jumps, %d jump pads, %d teleporters, %d lifts, %d rocket jumps), %.0f ms of work in %.1f s"), Nodes.Num(),
		Links.Num(), CountLinks(EQLNavLinkType::Drop), CountLinks(EQLNavLinkType::Jump), CountLinks(EQLNavLinkType::JumpPad), CountLinks(EQLNavLinkType::Teleport),
		CountLinks(EQLNavLinkType::Lift), CountLinks(EQLNavLinkType::RocketJump), BuildMs, Seconds);
}

int32 FQLNavGraph::CountLinks(EQLNavLinkType Type) const
{
	int32 Count = 0;
	for (const FQLNavLink& Link : Links)
	{
		Count += Link.Type == Type ? 1 : 0;
	}
	return Count;
}

int32 FQLNavGraph::FindNode(const QMove::Vec3& Origin, float MaxDistance) const
{
	const FIntPoint Center = CellOf(Origin);
	const int32 Radius = FMath::CeilToInt32(MaxDistance / Spacing);
	TArray<TPair<float, int32>, TInlineAllocator<32>> Candidates;
	for (int32 X = -Radius; X <= Radius; ++X)
	{
		for (int32 Y = -Radius; Y <= Radius; ++Y)
		{
			const TArray<int32>* InCell = Cells.Find(Center + FIntPoint(X, Y));
			if (!InCell)
			{
				continue;
			}
			for (const int32 Index : *InCell)
			{
				const QMove::Vec3 D = Nodes[Index].Origin - Origin;
				// a floor below the player counts more than one above (the player may be jumping)
				const float Dz = D.Z > 0.f ? D.Z * 2.f : -D.Z * 0.5f;
				const float Dist = FMath::Sqrt(D.X * D.X + D.Y * D.Y + Dz * Dz);
				if (Dist <= MaxDistance)
				{
					Candidates.Add(TPair<float, int32>(Dist, Index));
				}
			}
		}
	}
	Candidates.Sort([](const TPair<float, int32>& A, const TPair<float, int32>& B) { return A.Key < B.Key; });
	// the nearest one in sight (not behind a wall)
	for (int32 I = 0; I < FMath::Min(Candidates.Num(), 6); ++I)
	{
		QMove::TraceResult T;
		NavTrace.Trace(T, Origin, Nodes[Candidates[I].Value].Origin, QMove::Vec3(-4.f, -4.f, -4.f), QMove::Vec3(4.f, 4.f, 4.f));
		if (!T.bStartSolid && T.Fraction >= 1.f)
		{
			return Candidates[I].Value;
		}
	}
	return Candidates.Num() > 0 ? Candidates[0].Value : -1;
}

namespace
{
	struct FOpenEntry
	{
		float Score = 0.f;
		int32 Node = -1;
	};
	struct FOpenLess
	{
		bool operator()(const FOpenEntry& A, const FOpenEntry& B) const { return A.Score < B.Score; }
	};
}

bool FQLNavGraph::FindPath(int32 From, int32 To, TArray<int32>& OutPath, float* OutSeconds, bool bRocketJumps) const
{
	OutPath.Reset();
	if (!Nodes.IsValidIndex(From) || !Nodes.IsValidIndex(To))
	{
		return false;
	}
	TArray<float> Cost;
	TArray<int32> Parent;
	Cost.Init(-1.f, Nodes.Num());
	Parent.Init(-1, Nodes.Num());
	TArray<FOpenEntry> Open;
	const QMove::Vec3 Goal = Nodes[To].Origin;
	// optimistic: nothing is faster than about 1000 u/s (jump pads; teleporters make it a little greedy)
	auto Heuristic = [this, &Goal](int32 N) { return QMove::Length(Nodes[N].Origin - Goal) / 1000.f; };
	Cost[From] = 0.f;
	Open.HeapPush(FOpenEntry{ Heuristic(From), From }, FOpenLess());
	while (Open.Num() > 0)
	{
		FOpenEntry Top;
		Open.HeapPop(Top, FOpenLess(), EAllowShrinking::No);
		if (Top.Node == To)
		{
			break;
		}
		const float Here = Cost[Top.Node];
		if (Top.Score > Here + Heuristic(Top.Node) + 1.e-4f)
		{
			continue; // an outdated entry
		}
		for (const FQLNavLink& Link : GetLinks(Top.Node))
		{
			if (Link.Type == EQLNavLinkType::RocketJump && !bRocketJumps)
			{
				continue;
			}
			const float New = Here + Link.Seconds;
			if (Cost[Link.To] < 0.f || New < Cost[Link.To])
			{
				Cost[Link.To] = New;
				Parent[Link.To] = Top.Node;
				Open.HeapPush(FOpenEntry{ New + Heuristic(Link.To), Link.To }, FOpenLess());
			}
		}
	}
	if (Cost[To] < 0.f)
	{
		return false;
	}
	for (int32 N = To; N != -1; N = Parent[N])
	{
		OutPath.Add(N);
		if (N == From)
		{
			break;
		}
	}
	Algo::Reverse(OutPath);
	if (OutSeconds)
	{
		*OutSeconds = Cost[To];
	}
	return true;
}

bool FQLNavGraph::CanRunStraight(const QMove::Vec3& From, const QMove::Vec3& To) const
{
	const QMove::Vec3 Delta = To - From;
	const float Length = QMove::Length2D(Delta);
	if (Length < 1.f)
	{
		return true;
	}
	// nothing in the way higher than a step (a box that starts at step height above the feet)
	const QMove::Vec3 HighMins(BoxMins.X, BoxMins.Y, BoxMins.Z + StepHeight);
	QMove::TraceResult Clear;
	NavTrace.Trace(Clear, From, To, HighMins, BoxMaxs);
	if (Clear.bStartSolid || Clear.Fraction < 1.f)
	{
		return false;
	}
	// a floor every 16 u, never more than a step up or down from the one before (no holes, no drops)
	const int32 Samples = FMath::CeilToInt32(Length / 16.f);
	float LastFloor = From.Z;
	for (int32 I = 1; I <= Samples; ++I)
	{
		const QMove::Vec3 P = From + Delta * (static_cast<float>(I) / Samples);
		QMove::TraceResult Down;
		NavTrace.Trace(Down, P + QMove::Vec3(0.f, 0.f, StepHeight), P - QMove::Vec3(0.f, 0.f, StepHeight + 8.f), BoxMins, BoxMaxs);
		if (Down.bStartSolid || Down.Fraction >= 1.f || Down.Normal.Z < QMove::MinWalkNormal || FMath::Abs(Down.EndPos.Z - LastFloor) > StepHeight)
		{
			return false;
		}
		// no lava, slime or void on the way
		using namespace QMove::Contents;
		if (NavTrace.PointContents(Down.EndPos + QMove::Vec3(0.f, 0.f, QMove::Box::MinsZ + 1.f)) & (Lava | Slime | Void))
		{
			return false;
		}
		LastFloor = Down.EndPos.Z;
	}
	return true;
}

void FQLNavGraph::TravelTimes(int32 From, TArray<float>& OutSeconds, bool bRocketJumps) const
{
	OutSeconds.Init(-1.f, Nodes.Num());
	if (!Nodes.IsValidIndex(From))
	{
		return;
	}
	TArray<FOpenEntry> Open;
	OutSeconds[From] = 0.f;
	Open.HeapPush(FOpenEntry{ 0.f, From }, FOpenLess());
	while (Open.Num() > 0)
	{
		FOpenEntry Top;
		Open.HeapPop(Top, FOpenLess(), EAllowShrinking::No);
		if (Top.Score > OutSeconds[Top.Node] + 1.e-4f)
		{
			continue;
		}
		for (const FQLNavLink& Link : GetLinks(Top.Node))
		{
			if (Link.Type == EQLNavLinkType::RocketJump && !bRocketJumps)
			{
				continue;
			}
			const float New = Top.Score + Link.Seconds;
			if (OutSeconds[Link.To] < 0.f || New < OutSeconds[Link.To])
			{
				OutSeconds[Link.To] = New;
				Open.HeapPush(FOpenEntry{ New, Link.To }, FOpenLess());
			}
		}
	}
}

// -------------------------------------------------------------------------------------------------
// Path follower

void FQLBotPathFollower::SetPath(const FQLNavGraph* InGraph, const TArray<int32>& InPath, const QMove::Vec3& InFinalPoint, double NowMs)
{
	Graph = InGraph;
	Path = InPath;
	FinalPoint = InFinalPoint;
	Next = 0;
	Status = Path.Num() > 0 ? EStatus::Moving : EStatus::Idle;
	ProgressCheckMs = NowMs;
	ProgressBest = 1.0e9f;
	JumpUntilMs = 0.0;
	LastShortcutMs = -1.0e9;
	JumpIndex = -1;
	JumpPhase = 0;
	bRocketJumpNow = false;
	RocketWaitSinceMs = -1.0;
	SteerPoint = Path.Num() > 0 ? Graph->GetNode(Path[0]).Origin : FinalPoint;
}

bool FQLBotPathFollower::IsRocketJumpAhead() const
{
	for (int32 K = Next; K <= Next + 2 && K < Path.Num(); ++K)
	{
		if (LinkTypeInto(K) == EQLNavLinkType::RocketJump)
		{
			return true;
		}
	}
	return false;
}

EQLNavLinkType FQLBotPathFollower::LinkTypeInto(int32 PathIndex) const
{
	if (PathIndex <= 0 || PathIndex >= Path.Num())
	{
		return EQLNavLinkType::Walk;
	}
	for (const FQLNavLink& Link : Graph->GetLinks(Path[PathIndex - 1]))
	{
		if (Link.To == Path[PathIndex])
		{
			return Link.Type;
		}
	}
	return EQLNavLinkType::Walk;
}

float FQLBotPathFollower::StraightRunAhead(const QMove::Vec3& Pos, QMove::Vec3& OutPoint) const
{
	if (!Graph || Next >= Path.Num())
	{
		return 0.f;
	}
	QMove::Vec3 Dir = Graph->GetNode(Path[Next]).Origin - Pos;
	Dir.Z = 0.f;
	if (QMove::Normalize(Dir) < 1.f)
	{
		return 0.f;
	}
	// the last node of the plain walk that stays within 25 degrees of the first direction (up to ~700 u)
	int32 Last = -1;
	for (int32 K = Next; K < Path.Num() && K < Next + 24; ++K)
	{
		if (LinkTypeInto(K) != EQLNavLinkType::Walk || Graph->GetNode(Path[K]).bTrigger || Graph->GetNode(Path[K]).bEdge)
		{
			break;
		}
		QMove::Vec3 To = Graph->GetNode(Path[K]).Origin - Pos;
		To.Z = 0.f;
		const float Length = QMove::Normalize(To);
		if (Length > 32.f && QMove::Dot(To, Dir) < 0.906f)
		{
			break;
		}
		Last = K;
	}
	if (Last < 0)
	{
		return 0.f;
	}
	// the straight run must be safe (a floor all the way, no wall, no drop); else try the halfway node
	for (int32 Try = 0; Try < 2 && Last >= Next; ++Try)
	{
		const QMove::Vec3& End = Graph->GetNode(Path[Last]).Origin;
		if (Graph->CanRunStraight(Pos, End))
		{
			OutPoint = End;
			return QMove::Length2D(End - Pos);
		}
		Last = Next + (Last - Next) / 2;
	}
	return 0.f;
}

FQLBotPathFollower::EStatus FQLBotPathFollower::Update(const QMove::PlayerMoveState& S, double NowMs, float& OutYaw, int8& OutForward, int8& OutRight, int8& OutUp)
{
	OutForward = 0;
	OutRight = 0;
	OutUp = 0;
	OutYaw = S.ViewYaw;
	if (!Graph || Path.Num() == 0 || Status == EStatus::Stuck || Status == EStatus::Lost)
	{
		return Status == EStatus::Moving ? EStatus::Idle : Status;
	}
	const QMove::Vec3 Pos = S.Origin;
	const bool bGround = S.OnGround();

	// on the ground near one of the next nodes (also after a jump pad flight or a teleport): go on from there
	if (bGround)
	{
		for (int32 K = FMath::Min(Next + 3, Path.Num() - 1); K >= Next; --K)
		{
			const QMove::Vec3& Node = Graph->GetNode(Path[K]).Origin;
			const EQLNavLinkType Into = LinkTypeInto(K);
			const float Reach = (Into == EQLNavLinkType::JumpPad || Into == EQLNavLinkType::Teleport) ? 96.f
				: (Into == EQLNavLinkType::Jump || Into == EQLNavLinkType::Drop || Into == EQLNavLinkType::RocketJump) ? 80.f
				: Into == EQLNavLinkType::Lift ? 48.f : 20.f;
			if (QMove::Length2D(Node - Pos) < Reach && FMath::Abs(Node.Z - Pos.Z) < 40.f && !Graph->GetNode(Path[K]).bTrigger)
			{
				Next = K + 1;
				ProgressBest = 1.0e9f;
				break;
			}
		}
	}
	// thrown by a jump pad (or through a teleporter): the landing node is next
	if (Next < Path.Num() && Graph->GetNode(Path[Next]).bTrigger && Next + 1 < Path.Num())
	{
		const QMove::Vec3& Pad = Graph->GetNode(Path[Next]).Origin;
		if ((!bGround && S.Velocity.Z > 150.f) || QMove::Length2D(Pad - Pos) > 400.f)
		{
			Next = Next + 1;
			ProgressBest = 1.0e9f;
		}
	}

	// a straight run to a node further on, where it is safe (cuts the corners of the 32 u grid)
	if (bGround && Next < Path.Num() && NowMs - LastShortcutMs > 100.0)
	{
		LastShortcutMs = NowMs;
		for (int32 K = FMath::Min(Next + 8, Path.Num() - 1); K > Next; --K)
		{
			// only nodes near the bot (repeated shortcuts must not run away from it)
			if (QMove::Length2D(Graph->GetNode(Path[K]).Origin - Pos) > 256.f)
			{
				continue;
			}
			bool bPlain = true;
			for (int32 J = Next; J <= K && bPlain; ++J)
			{
				bPlain = LinkTypeInto(J) == EQLNavLinkType::Walk && !Graph->GetNode(Path[J]).bTrigger;
			}
			if (bPlain && Graph->CanRunStraight(Pos, Graph->GetNode(Path[K]).Origin))
			{
				Next = K;
				ProgressBest = 1.0e9f; // a new point to run at: measure the progress from here
				ProgressCheckMs = NowMs;
				break;
			}
		}
	}

	if (Next >= Path.Num())
	{
		Status = EStatus::Arrived;
		SteerPoint = FinalPoint;
	}
	else
	{
		SteerPoint = Graph->GetNode(Path[Next]).Origin;
		// fell off or was pushed far away from the path (a long drop or jump ahead may start far from its landing)
		const EQLNavLinkType Into = LinkTypeInto(Next);
		const bool bFlying = Into == EQLNavLinkType::JumpPad || Into == EQLNavLinkType::Teleport || Into == EQLNavLinkType::Lift;
		const float Away = QMove::Length2D(SteerPoint - Pos);
		float MaxAway = 400.f;
		if ((Into == EQLNavLinkType::Drop || Into == EQLNavLinkType::Jump) && Next > 0)
		{
			MaxAway = FMath::Max(MaxAway, QMove::Length2D(SteerPoint - Graph->GetNode(Path[Next - 1]).Origin) + 150.f);
		}
		const bool bRocket = Into == EQLNavLinkType::RocketJump;
		if (bGround && !bFlying && !bRocket && (Away > MaxAway || SteerPoint.Z - Pos.Z > FMath::Max(120.f, 0.9f * Away + 40.f)))
		{
			Status = EStatus::Lost;
			return Status;
		}
	}

	// a jump ahead (the next node is its take-off, or its landing is next): come to the take-off from straight
	// behind it at running speed, as the graph tested the jump (+-7 degrees). Phase 0: to a run-up point behind
	// the take-off; 1: straight through the take-off, jumping there; 2: in the air.
	bool bJumpNow = false;
	int32 J = -1;
	if (Next > 0 && Next < Path.Num() && LinkTypeInto(Next) == EQLNavLinkType::Jump)
	{
		J = Next;
	}
	else if (Next + 1 < Path.Num() && LinkTypeInto(Next + 1) == EQLNavLinkType::Jump)
	{
		J = Next + 1;
	}
	if (J != JumpIndex)
	{
		JumpIndex = J;
		JumpPhase = 0;
	}
	// jumped, but back on the ground without reaching the landing: try again from the run-up
	if (J >= 0 && bGround && JumpPhase == 2 && NowMs - JumpStartMs > 150.0)
	{
		JumpPhase = 0;
	}
	if (J >= 0 && bGround && JumpPhase < 2)
	{
		const QMove::Vec3& TakeOff = Graph->GetNode(Path[J - 1]).Origin;
		const QMove::Vec3& Landing = Graph->GetNode(Path[J]).Origin;
		QMove::Vec3 JumpDir = Landing - TakeOff;
		JumpDir.Z = 0.f;
		QMove::Normalize(JumpDir);
		QMove::Vec3 RunUp = TakeOff - JumpDir * 64.f;
		if (!Graph->CanRunStraight(TakeOff, RunUp))
		{
			RunUp = TakeOff - JumpDir * 32.f;
		}
		const bool bRunUpOk = Graph->CanRunStraight(TakeOff, RunUp);
		QMove::Vec3 Rel = Pos - TakeOff;
		Rel.Z = 0.f;
		const float Along = QMove::Dot(Rel, JumpDir);
		const float Side = QMove::Length2D(Rel - JumpDir * Along);
		const QMove::Vec3 Flat(S.Velocity.X, S.Velocity.Y, 0.f);
		const float Speed = QMove::Length2D(Flat);
		const bool bLinedUp = Speed > 250.f && QMove::Dot(Flat, JumpDir) > 0.99f * Speed;
		const uint8 PhaseBefore = JumpPhase;
		if (JumpPhase == 0)
		{
			// already on the line behind the take-off: go; otherwise to the run-up point first
			if (!bRunUpOk || (Side < 8.f && Along < -12.f && Along > -96.f))
			{
				JumpPhase = 1;
			}
			else if (QMove::Length2D(RunUp - Pos) < 12.f)
			{
				JumpPhase = 1;
			}
			else
			{
				SteerPoint = RunUp;
			}
		}
		if (JumpPhase == 1)
		{
			SteerPoint = Landing;
			if (QMove::Length2D(TakeOff - Pos) < 24.f && bLinedUp)
			{
				bJumpNow = true;
				JumpPhase = 2;
				JumpStartMs = NowMs;
				Next = J; // in the air: towards the landing (pressing back towards the take-off would brake)
				SteerPoint = Landing;
			}
			else if (bRunUpOk && (Along > 8.f || (Along > -24.f && Speed < 150.f)))
			{
				JumpPhase = 0; // past the take-off without a jump, or too slow there: run up again
				SteerPoint = RunUp;
			}
		}
		if (JumpPhase != PhaseBefore)
		{
			ProgressBest = 1.0e9f;
			ProgressCheckMs = NowMs;
		}
	}
	// a rocket jump ahead: walk onto its take-off and stand still there, facing the landing; the caller then jumps
	// and fires down (WantsRocketJump). In the air: hold forward toward the landing, as the graph simulated it.
	bRocketJumpNow = false;
	bool bRocketStand = false;
	int32 R = -1;
	if (Next > 0 && Next < Path.Num() && LinkTypeInto(Next) == EQLNavLinkType::RocketJump)
	{
		R = Next;
	}
	else if (Next + 1 < Path.Num() && LinkTypeInto(Next + 1) == EQLNavLinkType::RocketJump)
	{
		R = Next + 1;
	}
	float RocketForward = -1.f;
	if (R >= 0 && bGround)
	{
		const QMove::Vec3& TakeOff = Graph->GetNode(Path[R - 1]).Origin;
		const float FromTakeOff = QMove::Length2D(TakeOff - Pos);
		if (FromTakeOff < 12.f && QMove::Length2D(S.Velocity) < 60.f)
		{
			if (RocketWaitSinceMs < 0.0)
			{
				RocketWaitSinceMs = NowMs;
			}
			if (NowMs - RocketWaitSinceMs > 3000.0)
			{
				Status = EStatus::Stuck; // never got to fire (no rocket launcher, no health): plan again
				return Status;
			}
			Next = R;
			SteerPoint = Graph->GetNode(Path[R]).Origin;
			bRocketJumpNow = true;
			bRocketStand = true;
			ProgressCheckMs = NowMs; // waiting here is no lack of progress
		}
		else
		{
			// to the take-off, slowing down at the end so the bot stops on it
			RocketWaitSinceMs = -1.0;
			Next = R - 1;
			SteerPoint = TakeOff;
			RocketForward = FromTakeOff > 64.f ? 127.f : (FromTakeOff > 12.f ? 40.f : 0.f);
		}
	}
	else if (R < 0)
	{
		RocketWaitSinceMs = -1.0;
	}

	// a lift ahead: onto the middle of the platform at the bottom, then stand still while it goes up
	bool bLiftStand = false;
	if (Next > 0 && Next < Path.Num() && LinkTypeInto(Next) == EQLNavLinkType::Lift)
	{
		const QMove::Vec3& Bottom = Graph->GetNode(Path[Next - 1]).Origin;
		const QMove::Vec3& Top = Graph->GetNode(Path[Next]).Origin;
		if (Pos.Z > Top.Z - 12.f)
		{
			LiftWaitSinceMs = -1.0; // up: off the platform onto the spot at the top
		}
		else if (QMove::Length2D(Bottom - Pos) < 24.f)
		{
			if (LiftWaitSinceMs < 0.0)
			{
				LiftWaitSinceMs = NowMs;
			}
			if (NowMs - LiftWaitSinceMs > 6000.0 && Pos.Z < Bottom.Z + 8.f)
			{
				Status = EStatus::Stuck; // the platform does not come: plan again
				return Status;
			}
			bLiftStand = true;
			ProgressCheckMs = NowMs; // riding is progress
		}
		else
		{
			LiftWaitSinceMs = -1.0;
			SteerPoint = Bottom;
		}
	}
	else
	{
		LiftWaitSinceMs = -1.0;
	}

	const QMove::Vec3 To = SteerPoint - Pos;
	const float Distance = QMove::Length2D(To);
	if (bLiftStand)
	{
		return Status;
	}
	if (bRocketStand)
	{
		OutYaw = QMove::RadToDeg(std::atan2(To.Y, To.X));
		return Status;
	}
	if (Distance > 2.f)
	{
		OutYaw = QMove::RadToDeg(std::atan2(To.Y, To.X));
		OutForward = (Status == EStatus::Arrived && Distance < 8.f) ? 0 : 127;
		if (RocketForward >= 0.f)
		{
			OutForward = static_cast<int8>(RocketForward);
		}
		// a sharp turn onto a spot at a deadly edge: slow down first (momentum would carry over the edge)
		const float Speed = QMove::Length2D(S.Velocity);
		if (bGround && Next < Path.Num() && Graph->GetNode(Path[Next]).bEdge && Speed > 200.f
			&& (S.Velocity.X * To.X + S.Velocity.Y * To.Y) < 0.85f * Speed * Distance)
		{
			OutForward = 0;
		}
	}
	if (bJumpNow)
	{
		OutUp = 127;
	}
	// a jump pad flight: no input, exactly like the flight the graph simulated (pressing towards the landing
	// spot would brake in the air and fall short)
	// A lift (a pad that shoots straight up onto a ledge, basesiege) is the exception: near the top it steers onto
	// the ledge, otherwise it falls back onto the pad again and again.
	const bool bPadFlight = !bGround && Next < Path.Num() && LinkTypeInto(Next) == EQLNavLinkType::JumpPad;
	const bool bLiftTop = bPadFlight && QMove::Length2D(S.Velocity) < 100.f && S.Velocity.Z < 150.f;
	if (bPadFlight && !bLiftTop)
	{
		OutForward = 0;
	}

	// no progress towards the point for a while: jump once, then give up (the caller plans again); flights
	// along the path count as progress, hops on the spot do not
	const EQLNavLinkType Current = Next < Path.Num() ? LinkTypeInto(Next) : EQLNavLinkType::Walk;
	const bool bPathFlight = !bGround && Current != EQLNavLinkType::Walk && NowMs > JumpUntilMs + 400.0 && !bLiftTop;
	if (Distance < ProgressBest - 16.f || bPathFlight)
	{
		ProgressBest = FMath::Min(ProgressBest, Distance);
		ProgressCheckMs = NowMs;
	}
	else if (NowMs - ProgressCheckMs > 700.0 && Status != EStatus::Arrived)
	{
		if (JumpUntilMs < ProgressCheckMs)
		{
			JumpUntilMs = NowMs + 250.0;
			ProgressCheckMs = NowMs;
			ProgressBest = Distance;
		}
		else
		{
			Status = EStatus::Stuck;
			return Status;
		}
	}
	if (NowMs < JumpUntilMs)
	{
		OutUp = 127;
	}
	return Status;
}