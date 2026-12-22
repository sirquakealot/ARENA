// Doors and platforms of Quake maps (QLMovers): a platform lifts a player standing on it to the top and comes back
// down after he left; a door opens for a player near it, blocks traces while closed, closes again, and turns back
// when it would close on a player. Needs Quake Live (pak00.pk3).
// Run: UnrealEditor-Cmd.exe bfa2.uproject -ExecCmds="Automation RunTests QL.Map.Movers;Quit" -unattended -nullrhi

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "QLBspMap.h"
#include "QLCore.h"
#include "QLMovers.h"
#include "QLTraceProvider.h"
#include "QPmove.h"
#include "QRules.h"

namespace QLMoverTest
{
	struct FMapWorld
	{
		UWorld* World = nullptr;
		AQLBspMap* Map = nullptr;

		explicit FMapWorld(const FString& Name)
		{
			World = UWorld::CreateWorld(EWorldType::Game, false);
			FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
			Context.SetCurrentWorld(World);
			World->InitializeActorsForPlay(FURL());
			Map = World->SpawnActorDeferred<AQLBspMap>(AQLBspMap::StaticClass(), FTransform::Identity);
			Map->SetBspName(Name);
			Map->FinishSpawning(FTransform::Identity);
		}

		~FMapWorld()
		{
			GEngine->DestroyWorldContext(World);
			World->DestroyWorld(false);
		}
	};

	FQLMovers::FPlayerBox BoxOf(const QMove::PlayerMoveState& S)
	{
		FQLMovers::FPlayerBox Box;
		const QMove::Vec3 Lo = S.Origin + S.Mins();
		const QMove::Vec3 Hi = S.Origin + S.Maxs();
		Box.Min = FVector(Lo.X, Lo.Y, Lo.Z);
		Box.Max = FVector(Hi.X, Hi.Y, Hi.Z);
		Box.GroundEntity = S.GroundEntity;
		return Box;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FQLMoverTest, "QL.Map.Movers", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FQLMoverTest::RunTest(const FString& Parameters)
{
	using namespace QLMoverTest;
	using QLMover::EPhase;
	using QLMover::EType;
	constexpr double Dt = 1.0 / 128.0;

	// --- a platform (theedge): ride it up, step off, it goes down again
	{
		FMapWorld W(TEXT("theedge"));
		FQLMovers* Movers = W.Map->GetMovers();
		int32 Plat = -1;
		for (int32 I = 0; Movers && I < Movers->Movers.Num(); ++I)
		{
			if (Movers->Movers[I].Type == EType::Plat)
			{
				Plat = I;
				break;
			}
		}
		TestTrue(TEXT("theedge has a platform"), Plat >= 0);
		if (Plat >= 0)
		{
			const FQLMovers::FMover& M = Movers->Movers[Plat];
			const int32 Entity = QLMover::EntityBase + Plat;
			QMove::MoveSettings Settings;
			QMove::ApplyPreset(QMove::Preset::VQL, Settings);
			FQLTraceProvider Trace;
			Trace.Init(W.World, nullptr);
			QMove::PlayerMoveState Ps;
			const FVector Center = M.Bounds.GetCenter();
			const double Bottom = M.Bounds.Max.Z + M.Pos1.Z;
			Ps.Origin = QMove::Vec3(static_cast<float>(Center.X), static_cast<float>(Center.Y), static_cast<float>(Bottom + 24.0 + 1.0));
			FVector LastOffset = M.Offset;
			double Time = 0.0;
			auto Run = [&](double Seconds, bool bOnPlat)
			{
				for (double End = Time + Seconds; Time < End; Time += Dt)
				{
					TArray<FQLMovers::FPlayerBox> Players;
					if (bOnPlat)
					{
						Players.Add(BoxOf(Ps));
					}
					Movers->ServerTick(Time, Players);
					Movers->UpdatePositions(Time);
					if (!bOnPlat)
					{
						continue;
					}
					// carried like UQLMovementComponent::CarryWithMover
					if (Ps.GroundEntity == Entity)
					{
						const FVector Moved = M.Offset - LastOffset;
						Ps.Origin = Ps.Origin + QMove::Vec3(static_cast<float>(Moved.X), static_cast<float>(Moved.Y), static_cast<float>(Moved.Z));
					}
					LastOffset = M.Offset;
					QMove::UserCmd Cmd;
					Cmd.Msec16 = QMove::MsecToCmd(QL::TickMs);
					QMove::Step(Ps, Cmd, Settings, Trace, nullptr);
				}
			};
			Run(0.1, true);
			TestEqual(TEXT("theedge: standing on the platform"), Ps.GroundEntity, Entity);
			Run(M.Duration + 0.5, true);
			TestEqual(TEXT("theedge: the platform is up"), static_cast<int32>(M.State), static_cast<int32>(EPhase::Pos2));
			const double Top = M.Bounds.Max.Z + 24.0;
			AddInfo(FString::Printf(TEXT("theedge platform at (%.0f %.0f): bottom %.1f, top %.1f, player at %.2f, ground %d, %.2f s up"), Center.X, Center.Y, Bottom,
				M.Bounds.Max.Z, Ps.Origin.Z - 24.f, Ps.GroundEntity, M.Duration));
			TestTrue(TEXT("theedge: the player rode up with it"), FMath::Abs(Ps.Origin.Z - Top) < 1.0 && Ps.GroundEntity == Entity);
			Run(M.Wait + M.Duration + 0.5, false);
			TestEqual(TEXT("theedge: the platform is down again"), static_cast<int32>(M.State), static_cast<int32>(EPhase::Pos1));
		}
	}

	// --- an auto door: opens for a player near it, closed it blocks, it turns back on a player in the doorway
	bool bDoorTested = false;
	for (const TCHAR* Name : { TEXT("arcanecitadel"), TEXT("bloodlust"), TEXT("elder"), TEXT("newcerberon"), TEXT("grimdungeons") })
	{
		FMapWorld W(Name);
		FQLMovers* Movers = W.Map->GetMovers();
		const FQLMovers::FTrigger* Trigger = nullptr;
		for (int32 I = 0; Movers && I < Movers->Triggers.Num(); ++I)
		{
			const FQLMovers::FTrigger& T = Movers->Triggers[I];
			if (T.Door >= 0 && Movers->Movers[T.Door].Team < 0 && Movers->Movers[T.Door].Pos1.IsZero())
			{
				Trigger = &T;
				break;
			}
		}
		if (!Trigger)
		{
			continue;
		}
		bDoorTested = true;
		const int32 Door = Trigger->Door;
		const FQLMovers::FMover& M = Movers->Movers[Door];
		FQLTraceProvider Trace;
		Trace.Init(W.World, nullptr);
		Movers->UpdatePositions(0.0);

		// through the closed door along its thin axis
		const FVector Size = M.Bounds.GetSize();
		const int32 Thin = Size.X <= Size.Y && Size.X <= Size.Z ? 0 : (Size.Y <= Size.Z ? 1 : 2);
		FVector From = M.Bounds.GetCenter(), To = From;
		From[Thin] = M.Bounds.Min[Thin] - 4.0;
		To[Thin] = M.Bounds.Max[Thin] + 4.0;
		auto Through = [&]()
		{
			QMove::TraceResult Out;
			Trace.Trace(Out, QMove::Vec3(static_cast<float>(From.X), static_cast<float>(From.Y), static_cast<float>(From.Z)),
				QMove::Vec3(static_cast<float>(To.X), static_cast<float>(To.Y), static_cast<float>(To.Z)), QMove::Vec3(), QMove::Vec3());
			return Out;
		};
		const QMove::TraceResult Closed = Through();
		TestTrue(FString::Printf(TEXT("%s: the closed door blocks"), Name), Closed.Fraction < 1.f && Closed.Entity == QLMover::EntityBase + Door);

		// a player at the edge of the trigger
		FQLMovers::FPlayerBox Near;
		FVector At = Trigger->Box.GetCenter();
		At[Thin] = Trigger->Box.Min[Thin] + 20.0;
		Near.Min = At - FVector(15.0, 15.0, 24.0);
		Near.Max = At + FVector(15.0, 15.0, 32.0);
		double Time = 0.0;
		auto Run = [&](double Seconds, const TArray<FQLMovers::FPlayerBox>& Players)
		{
			for (double End = Time + Seconds; Time < End; Time += Dt)
			{
				Movers->ServerTick(Time, Players);
				Movers->UpdatePositions(Time);
			}
		};
		Run(M.Duration + 0.2, { Near });
		TestEqual(FString::Printf(TEXT("%s: the door opened"), Name), static_cast<int32>(M.State), static_cast<int32>(EPhase::Pos2));
		const QMove::TraceResult Open = Through();
		TestTrue(FString::Printf(TEXT("%s: the open door is out of the way"), Name), Open.Entity != QLMover::EntityBase + Door);
		Run(M.Wait + M.Duration + 0.3, {});
		TestEqual(FString::Printf(TEXT("%s: the door closed again"), Name), static_cast<int32>(M.State), static_cast<int32>(EPhase::Pos1));

		// someone in the doorway (not touching triggers, so only the blocking can keep it open)
		Run(M.Duration + 0.2, { Near });
		FQLMovers::FPlayerBox Inside;
		const FVector Mid = M.Bounds.GetCenter();
		Inside.Min = Mid - FVector(15.0, 15.0, 24.0);
		Inside.Max = Mid + FVector(15.0, 15.0, 32.0);
		Inside.bTouchesTriggers = false;
		bool bEverClosed = false;
		for (double End = Time + M.Wait + M.Duration * 3.0; Time < End; Time += Dt)
		{
			Movers->ServerTick(Time, { Inside });
			Movers->UpdatePositions(Time);
			bEverClosed |= M.State == EPhase::Pos1;
		}
		TestFalse(FString::Printf(TEXT("%s: the door never closes on a player"), Name), bEverClosed);
		AddInfo(FString::Printf(TEXT("%s door %d at (%.0f %.0f %.0f), thin axis %d: travel %.0f u in %.2f s, wait %.1f s"), Name, Door, Mid.X, Mid.Y, Mid.Z, Thin,
			M.Pos2.Size(), M.Duration, M.Wait));
		break;
	}
	TestTrue(TEXT("a map with an auto door"), bDoorTested);

	// --- a part with an origin brush is where the map has it (theedge's fans, stored relative to their origin)
	{
		FMapWorld W(TEXT("theedge"));
		FQLTraceProvider Trace;
		Trace.Init(W.World, nullptr);
		QMove::TraceResult Down;
		Trace.Trace(Down, QMove::Vec3(244.f, 580.f, 480.f), QMove::Vec3(244.f, 580.f, 440.f), QMove::Vec3(), QMove::Vec3());
		AddInfo(FString::Printf(TEXT("theedge fan at (244 580): hit at z %.2f"), Down.EndPos.Z));
		TestTrue(TEXT("theedge: the fan's collision is at its origin brush"), Down.Fraction < 1.f && Down.EndPos.Z > 450.f && Down.EndPos.Z < 460.f);
		const FQLMovers* Movers = W.Map->GetMovers();
		int32 Turning = 0;
		for (int32 I = 0; Movers && I < Movers->Movers.Num(); ++I)
		{
			Turning += Movers->Movers[I].Type == EType::Rotating ? 1 : 0;
		}
		TestEqual(TEXT("theedge: 4 turning parts"), Turning, 4);
	}

	// --- trains (industrialrevolution): along their path_corners
	{
		FMapWorld W(TEXT("industrialrevolution"));
		FQLMovers* Movers = W.Map->GetMovers();
		int32 Trains = 0, Moving = 0, Pendulums = 0;
		for (int32 I = 0; Movers && I < Movers->Movers.Num(); ++I)
		{
			const FQLMovers::FMover& M = Movers->Movers[I];
			Pendulums += M.Type == EType::Pendulum ? 1 : 0;
			if (M.Type != EType::Train)
			{
				continue;
			}
			++Trains;
			// at its first corner at the start, somewhere else later
			const FVector A = Movers->OffsetAt(I, 0.0);
			bool bMoved = false;
			for (double T = 0.5; T < M.Period && !bMoved; T += 0.5)
			{
				bMoved = !Movers->OffsetAt(I, T).Equals(A, 1.0);
			}
			Moving += bMoved ? 1 : 0;
			TestTrue(TEXT("industrialrevolution: a train starts at its first corner"), A.Equals(M.Stops[0].Offset, 0.01));
			if (M.bLoop)
			{
				TestTrue(TEXT("industrialrevolution: a looping train is back after one round"), Movers->OffsetAt(I, M.Period + 0.001).Equals(A, 1.0));
			}
		}
		AddInfo(FString::Printf(TEXT("industrialrevolution: %d trains (%d move), %d pendulums"), Trains, Moving, Pendulums));
		TestTrue(TEXT("industrialrevolution: trains move"), Trains > 0 && Moving == Trains);
	}

	// --- a door that opens when shot (pillbox: health 1, opens downwards)
	{
		FMapWorld W(TEXT("pillbox"));
		FQLMovers* Movers = W.Map->GetMovers();
		int32 Door = -1;
		for (int32 I = 0; Movers && I < Movers->Movers.Num(); ++I)
		{
			if (Movers->Movers[I].Health > 0.0 && Movers->Movers[I].TargetName.IsEmpty())
			{
				Door = I;
				break;
			}
		}
		TestTrue(TEXT("pillbox has a door that opens when shot"), Door >= 0);
		if (Door >= 0)
		{
			const FQLMovers::FMover& M = Movers->Movers[Door];
			double Time = 0.0;
			auto Run = [&](double Seconds)
			{
				for (double End = Time + Seconds; Time < End; Time += Dt)
				{
					Movers->ServerTick(Time, {});
					Movers->UpdatePositions(Time);
				}
			};
			Run(0.5);
			TestEqual(TEXT("pillbox: the door stays shut without a shot"), static_cast<int32>(M.State), static_cast<int32>(EPhase::Pos1));
			Movers->Damage(M.Bounds.GetCenter() + FVector(0.0, 0.0, M.Bounds.GetExtent().Z + 1.0), 0.0, 10.0); // a bullet on its top
			Run(M.Duration + 0.3);
			TestEqual(TEXT("pillbox: the shot door opened"), static_cast<int32>(M.State), static_cast<int32>(EPhase::Pos2));
		}
	}
	return true;
}

#endif
