// Bot navigation (pass 10): the graph built from the map reaches the items, and a simulated bot (the movement
// core driven by the path follower's commands, jump pads and teleporters as in the game) runs from a spawn
// point to every item. Maps (with Quake Live installed): campgrounds, bloodrun and aerowalk.
// Run: UnrealEditor-Cmd.exe bfa2.uproject -ExecCmds="Automation RunTests QL.Bots.Navigation;Quit" -unattended -nullrhi

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "QLBotNav.h"
#include "QLBspMap.h"
#include "QLCore.h"
#include "QLQuakeFS.h"
#include "QLTraceProvider.h"
#include "QLVolumes.h"
#include "QItems.h"
#include "QPmove.h"
#include "QRules.h"
#include "QWeapons.h"

namespace QLBotNavTest
{
	using QMove::Vec3;

	struct FTestWorld
	{
		UWorld* World = nullptr;
		AQLMapBase* Map = nullptr;

		explicit FTestWorld(const FString& Name)
		{
			World = UWorld::CreateWorld(EWorldType::Game, false);
			FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
			Context.SetCurrentWorld(World);
			World->InitializeActorsForPlay(FURL());
			{
				AQLBspMap* Bsp = World->SpawnActorDeferred<AQLBspMap>(AQLBspMap::StaticClass(), FTransform::Identity);
				Bsp->SetBspName(Name);
				Bsp->FinishSpawning(FTransform::Identity);
				Map = Bsp;
			}
			for (int32 I = 0; I < 3; ++I)
			{
				World->Tick(LEVELTICK_All, 1.f / 60.f);
			}
		}

		~FTestWorld()
		{
			GEngine->DestroyWorldContext(World);
			World->DestroyWorld(false);
		}
	};

	// a bot (movement core + path follower) runs from Start to the item; false with the reason
	bool RunTo(UWorld* World, const FQLNavGraph& Graph, const Vec3& Start, const Vec3& Item, int32 ItemNode, float LimitSeconds, float& OutSeconds, FString& OutWhy,
		bool bVerbose = false, bool bRocketJumps = false)
	{
		// a rocket jump like the bot does it: the rocket at the feet, its splash pushes like PredictSelfSplash
		QMove::WeaponSettings Weapons;
		QMove::Projectile Rocket;
		bool bRocket = false;
		int32 RocketJumps = 0;
		QMove::MoveSettings S;
		QMove::ApplyPreset(QMove::Preset::VQL, S);
		FQLTraceProvider Trace;
		Trace.Init(World, nullptr);
		const UQLWorldSubsystem* Volumes = World->GetSubsystem<UQLWorldSubsystem>();
		QMove::PlayerMoveState Ps;
		Ps.Origin = Start;
		FQLBotPathFollower Follower;
		int32 Plans = 0;
		auto Plan = [&](double NowMs)
		{
			const int32 From = Graph.FindNode(Ps.Origin);
			TArray<int32> Path;
			if (From < 0 || !Graph.FindPath(From, ItemNode, Path, nullptr, bRocketJumps))
			{
				return false;
			}
			Follower.SetPath(&Graph, Path, Item, NowMs);
			++Plans;
			if (bVerbose)
			{
				FString Nodes;
				for (int32 I = 0; I < Path.Num(); ++I)
				{
					const Vec3& O = Graph.GetNode(Path[I]).Origin;
					int32 Type = 0;
					if (I > 0)
					{
						for (const FQLNavLink& L : Graph.GetLinks(Path[I - 1]))
						{
							Type = L.To == Path[I] ? static_cast<int32>(L.Type) : Type;
						}
					}
					Nodes += FString::Printf(TEXT(" %d:(%.0f %.0f %.0f)%s%s"), I, O.X, O.Y, O.Z, Type == 1 ? TEXT("D") : Type == 2 ? TEXT("P") : Type == 3 ? TEXT("T") : Type == 4 ? TEXT("J") : Type == 5 ? TEXT("R") : TEXT(""),
						Graph.GetNode(Path[I]).bTrigger ? TEXT("*") : TEXT(""));
				}
				UE_LOG(LogQL, Display, TEXT("  plan %d at %.2f s from (%.0f %.0f %.0f):%s"), Plans, NowMs / 1000.0, Ps.Origin.X, Ps.Origin.Y, Ps.Origin.Z, *Nodes);
			}
			return true;
		};
		if (!Plan(0.0))
		{
			OutWhy = TEXT("no path");
			return false;
		}
		const int32 MaxTicks = FMath::CeilToInt32(LimitSeconds * 1000.0 / QL::TickMs);
		for (int32 Tick = 0; Tick < MaxTicks; ++Tick)
		{
			const double Now = Tick * QL::TickMs;
			float Yaw = 0.f;
			int8 Forward = 0, Right = 0, Up = 0;
			const FQLBotPathFollower::EStatus Status = Follower.Update(Ps, Now, Yaw, Forward, Right, Up);
			if (bVerbose && (Tick % 32 == 0 || Status != FQLBotPathFollower::EStatus::Moving))
			{
				const Vec3& Steer = Follower.GetSteerPoint();
				UE_LOG(LogQL, Display, TEXT("  %.2f s: at (%.0f %.0f %.0f) v (%.0f %.0f %.0f) %s, steer (%.0f %.0f %.0f), status %d, fwd %d up %d"), Now / 1000.0,
					Ps.Origin.X, Ps.Origin.Y, Ps.Origin.Z, Ps.Velocity.X, Ps.Velocity.Y, Ps.Velocity.Z, Ps.OnGround() ? TEXT("ground") : TEXT("air"),
					Steer.X, Steer.Y, Steer.Z, static_cast<int32>(Status), Forward, Up);
			}
			if (Status == FQLBotPathFollower::EStatus::Stuck || Status == FQLBotPathFollower::EStatus::Lost)
			{
				if (Plans >= 5 || !Plan(Now))
				{
					OutWhy = FString::Printf(TEXT("%s at (%.0f %.0f %.0f)"), Status == FQLBotPathFollower::EStatus::Stuck ? TEXT("stuck") : TEXT("lost"),
						Ps.Origin.X, Ps.Origin.Y, Ps.Origin.Z);
					return false;
				}
				continue;
			}
			QMove::UserCmd Cmd;
			Cmd.Msec16 = QMove::MsecToCmd(QL::TickMs);
			Cmd.Angles[1] = QMove::AngleToShort(Yaw);
			Cmd.ForwardMove = Forward;
			Cmd.RightMove = Right;
			Cmd.UpMove = Up;
			const bool bFireRocket = Follower.WantsRocketJump();
			if (bFireRocket)
			{
				Cmd.Angles[0] = QMove::AngleToShort(FQLBotPathFollower::RocketJumpPitch);
				Cmd.ForwardMove = 127;
				Cmd.UpMove = 127;
			}
			QMove::Step(Ps, Cmd, S, Trace, nullptr);
			auto StepRocket = [&](double Ms)
			{
				Vec3 Normal;
				const QMove::ProjectileEvent Event = QMove::StepProjectile(Rocket, Ms, S.Gravity, Trace, Weapons, &Normal);
				if (Event == QMove::ProjectileEvent::HitWorld || Event == QMove::ProjectileEvent::Expired)
				{
					bRocket = false;
					float Direct = 0.f, Splash = 0.f, Radius = 0.f, Knock = 0.f, KnockSelf = 0.f;
					QMove::ProjectileValues(Rocket.Weapon, Weapons, Direct, Splash, Radius, Knock, KnockSelf);
					const Vec3 Point = QMove::ExplosionPoint(Rocket, Weapons);
					const float Points = QMove::SplashPoints(QMove::SplashKnockbackBase(Rocket.Weapon, Weapons), Radius,
						QMove::DistanceToBox(Point, Ps.Origin + Ps.Mins(), Ps.Origin + Ps.Maxs()));
					QMove::ApplyKnockback(Ps, QMove::SplashKnockbackDir(Ps.Origin, Point, Weapons.KnockbackZSelf), QMove::KnockbackFromDamage(Points, KnockSelf, Weapons.MaxKnockback), Weapons.Knockback);
				}
			};
			if (bFireRocket && !Ps.OnGround())
			{
				Vec3 F;
				QMove::AngleVectors(FQLBotPathFollower::RocketJumpPitch, Yaw, &F, nullptr, nullptr);
				Rocket = QMove::LaunchProjectile(static_cast<uint8_t>(QMove::Weapon::RocketLauncher), QMove::MuzzlePoint(Ps, F), F, Weapons, 1, 0);
				bRocket = true;
				++RocketJumps;
				StepRocket(QMove::ProjectilePrestepMs);
			}
			else if (bRocket)
			{
				StepRocket(QL::TickMs);
			}
			TArray<UQLTriggerComponent*> Touched;
			Volumes->FindTouchedTriggers(FBox(QL::ToUE(Ps.Origin + Ps.Mins()), QL::ToUE(Ps.Origin + Ps.Maxs())), Touched);
			for (const UQLTriggerComponent* Trigger : Touched)
			{
				if (Trigger->TriggerType == EQLTriggerType::JumpPad)
				{
					Ps.Velocity = QMove::JumpPadLaunchVelocity(QL::ToQuake(Trigger->GetTouchBox().GetCenter()), QL::ToQuake(Trigger->Target), S.Gravity);
				}
				else
				{
					QMove::TeleportPlayer(Ps, QL::ToQuake(Trigger->Target), Trigger->DestinationRotation.Pitch, Trigger->DestinationRotation.Yaw);
					break;
				}
			}
			if (QMove::PlayerTouchesItem(Ps.Origin + Ps.Mins(), Ps.Origin + Ps.Maxs(), Item))
			{
				OutSeconds = static_cast<float>(Now / 1000.0);
				if (bRocketJumps)
				{
					OutWhy = FString::Printf(TEXT("%d rocket jump(s)"), RocketJumps);
				}
				return true;
			}
			if (Trace.PointContents(Ps.Origin) & (QMove::Contents::Void | QMove::Contents::Lava | QMove::Contents::Slime))
			{
				OutWhy = FString::Printf(TEXT("fell into a hazard at (%.0f %.0f %.0f)"), Ps.Origin.X, Ps.Origin.Y, Ps.Origin.Z);
				return false;
			}
		}
		OutWhy = FString::Printf(TEXT("too slow, at (%.0f %.0f %.0f)"), Ps.Origin.X, Ps.Origin.Y, Ps.Origin.Z);
		return false;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FQLBotNavigationTest, "QL.Bots.Navigation", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FQLBotNavigationTest::RunTest(const FString& Parameters)
{
	using namespace QLBotNavTest;
	auto CheckTrue = [&](const FString& Name, bool bOk, const FString& Detail)
	{
		const FString Line = FString::Printf(TEXT("%s %-62s %s"), bOk ? TEXT("PASS") : TEXT("FAIL"), *Name, *Detail);
		UE_LOG(LogQL, Display, TEXT("%s"), *Line);
		if (!bOk)
		{
			AddError(Line);
		}
	};

	const TCHAR* Maps[] = { TEXT("campgrounds"), TEXT("bloodrun"), TEXT("aerowalk") };
	for (const TCHAR* MapName : Maps)
	{
		if (!FQLQuakeFS::Get().HasMap(MapName))
		{
			UE_LOG(LogQL, Display, TEXT("SKIP %s (no Quake Live files)"), MapName);
			continue;
		}
		FTestWorld W(MapName);
		if (const AQLBspMap* Bsp = Cast<AQLBspMap>(W.Map); Bsp && !Bsp->IsLoaded())
		{
			CheckTrue(FString::Printf(TEXT("%s loads"), MapName), false, TEXT(""));
			continue;
		}

		// seeds: spawn points, items, teleporter exits
		TArray<Vec3> Spawns;
		for (const FTransform& Spot : W.Map->GetSpawnTransforms())
		{
			Spawns.Add(QL::ToQuake(Spot.GetLocation()) - QL::BoxCenterOffset(QMove::Box::MaxsZStanding));
		}
		TArray<FQLItemPlacement> Items;
		W.Map->GetItemPlacements(Items);
		TArray<Vec3> Seeds = Spawns;
		for (const FQLItemPlacement& Item : Items)
		{
			Seeds.Add(Vec3(static_cast<float>(Item.Position.X), static_cast<float>(Item.Position.Y), static_cast<float>(Item.Position.Z) + 16.f));
		}
		TArray<UQLTriggerComponent*> Triggers;
		W.Map->GetComponents<UQLTriggerComponent>(Triggers);
		for (const UQLTriggerComponent* Trigger : Triggers)
		{
			if (Trigger->TriggerType == EQLTriggerType::Teleporter)
			{
				Seeds.Add(QL::ToQuake(Trigger->Target));
			}
		}

		QMove::MoveSettings Settings;
		QMove::ApplyPreset(QMove::Preset::VQL, Settings);
		TArray<Vec3> ItemSpots;
		for (const FQLItemPlacement& Item : Items)
		{
			ItemSpots.Add(Vec3(static_cast<float>(Item.Position.X), static_cast<float>(Item.Position.Y), static_cast<float>(Item.Position.Z) + 16.f));
		}
		FQLNavGraph Graph;
		Graph.Build(W.World, Settings, Seeds, &ItemSpots);
		CheckTrue(FString::Printf(TEXT("%s: navigation graph"), MapName), Graph.NumNodes() > 100,
			FString::Printf(TEXT("%d nodes, %d links (%d drops, %d jumps, %d jump pads, %d teleporters), %.0f ms"), Graph.NumNodes(), Graph.NumLinks(),
				Graph.CountLinks(EQLNavLinkType::Drop), Graph.CountLinks(EQLNavLinkType::Jump), Graph.CountLinks(EQLNavLinkType::JumpPad), Graph.CountLinks(EQLNavLinkType::Teleport), Graph.GetBuildMs()));
		if (Spawns.Num() == 0 || Items.Num() == 0)
		{
			continue;
		}

		// every item: its node, reachable from the first spawn point?
		const int32 SpawnNode = Graph.FindNode(Spawns[0]);
		TArray<float> Times;
		Graph.TravelTimes(SpawnNode, Times);
		TArray<int32> ItemNodes;
		int32 Reachable = 0;
		FString Unreachable;
		for (const FQLItemPlacement& Item : Items)
		{
			// the item floats 15 u above the floor, a standing player's origin is 24 u above it
			const Vec3 Stand(static_cast<float>(Item.Position.X), static_cast<float>(Item.Position.Y), static_cast<float>(Item.Position.Z) + 9.125f);
			const int32 Node = Graph.FindNode(Stand);
			ItemNodes.Add(Node);
			if (Node >= 0 && Times[Node] >= 0.f)
			{
				++Reachable;
			}
			else
			{
				Unreachable += FString::Printf(TEXT(" %s(%.0f %.0f %.0f)"), UTF8_TO_TCHAR(QMove::GetItemDef(Item.Item).ShortName), Item.Position.X, Item.Position.Y, Item.Position.Z);
			}
		}
		CheckTrue(FString::Printf(TEXT("%s: items reachable from a spawn point"), MapName), Reachable * 10 >= Items.Num() * 9,
			FString::Printf(TEXT("%d of %d%s"), Reachable, Items.Num(), *Unreachable));

		// a bot runs from a spawn point to every reachable item
		int32 Tried = 0, Reached = 0, Detailed = 0;
		float Slowest = 0.f;
		FString Failures;
		for (int32 I = 0; I < Items.Num(); ++I)
		{
			const int32 Node = ItemNodes[I];
			if (Node < 0 || Times[Node] < 0.f)
			{
				continue;
			}
			const Vec3& Start = Spawns[I % Spawns.Num()];
			const int32 StartNode = Graph.FindNode(Start);
			TArray<int32> Path;
			float Expected = 0.f;
			if (StartNode < 0 || !Graph.FindPath(StartNode, Node, Path, &Expected))
			{
				continue; // this spawn point is in another part of the map
			}
			++Tried;
			const Vec3 ItemPos(static_cast<float>(Items[I].Position.X), static_cast<float>(Items[I].Position.Y), static_cast<float>(Items[I].Position.Z));
			float Seconds = 0.f;
			FString Why;
			if (RunTo(W.World, Graph, Start, ItemPos, Node, Expected * 2.f + 6.f, Seconds, Why))
			{
				++Reached;
				Slowest = FMath::Max(Slowest, Seconds);
			}
			else
			{
				if (++Detailed <= 3)
				{
					// the first failure once more with the path and the run
					UE_LOG(LogQL, Display, TEXT("  %s: run to %s (%.0f %.0f %.0f) in detail"), MapName, UTF8_TO_TCHAR(QMove::GetItemDef(Items[I].Item).ShortName), ItemPos.X, ItemPos.Y, ItemPos.Z);
					FString Ignored;
					RunTo(W.World, Graph, Start, ItemPos, Node, Expected * 2.f + 6.f, Seconds, Ignored, true);
				}
				Failures += FString::Printf(TEXT("\n      %s (%.0f %.0f %.0f) from spawn %d: %s"), UTF8_TO_TCHAR(QMove::GetItemDef(Items[I].Item).ShortName),
					ItemPos.X, ItemPos.Y, ItemPos.Z, I % Spawns.Num(), *Why);
			}
		}
		CheckTrue(FString::Printf(TEXT("%s: a bot runs from a spawn point to each item"), MapName), Tried > 0 && Reached * 10 >= Tried * 9,
			FString::Printf(TEXT("%d of %d, slowest %.1f s%s"), Reached, Tried, Slowest, *Failures));

		// skilled bots (skill 4-5) may rocket jump: the items only that reaches, run with the rocket jumps
		TArray<float> RocketTimes;
		Graph.TravelTimes(SpawnNode, RocketTimes, true);
		int32 OnlyByRocket = 0, RocketReached = 0;
		FString RocketRuns;
		for (int32 I = 0; I < Items.Num(); ++I)
		{
			const int32 Node = ItemNodes[I];
			if (Node < 0 || Times[Node] >= 0.f || RocketTimes[Node] < 0.f)
			{
				continue;
			}
			++OnlyByRocket;
			const Vec3 ItemPos(static_cast<float>(Items[I].Position.X), static_cast<float>(Items[I].Position.Y), static_cast<float>(Items[I].Position.Z));
			float Seconds = 0.f;
			FString Why;
			const bool bOk = RunTo(W.World, Graph, Spawns[0], ItemPos, Node, RocketTimes[Node] * 2.f + 8.f, Seconds, Why, false, true);
			RocketReached += bOk ? 1 : 0;
			RocketRuns += FString::Printf(TEXT(" %s %s (%s)"), UTF8_TO_TCHAR(QMove::GetItemDef(Items[I].Item).ShortName), bOk ? TEXT("reached") : TEXT("missed"), *Why);
		}
		CheckTrue(FString::Printf(TEXT("%s: rocket jumps (skill 4-5) to items nothing else reaches"), MapName), RocketReached == OnlyByRocket,
			FString::Printf(TEXT("%d rocket jump links, %d of %d items reached%s"), Graph.CountLinks(EQLNavLinkType::RocketJump), RocketReached, OnlyByRocket, *RocketRuns));
	}
	return true;
}

// The bots' navigation graph on every stock Quake Live map (QL_MAPS_FILTER=a,b picks some): it builds, and the items
// are reachable from a spawn point. Only failures are logged, then a summary. Run on demand:
// UnrealEditor-Cmd.exe bfa2.uproject -ExecCmds="Automation RunTests QLSweep.Bots;Quit" -unattended -nullrhi
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FQLBotSweepTest, "QLSweep.Bots", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FQLBotSweepTest::RunTest(const FString& Parameters)
{
	using namespace QLBotNavTest;
	TArray<FString> Only;
	FPlatformMisc::GetEnvironmentVariable(TEXT("QL_MAPS_FILTER")).ParseIntoArray(Only, TEXT(","));
	int32 Maps = 0, Failed = 0;
	double TotalMs = 0.0;
	for (const FString& Name : FQLQuakeFS::Get().MapNames(false))
	{
		if (Only.Num() > 0 && !Only.Contains(Name))
		{
			continue;
		}
		++Maps;
		{
			FTestWorld W(*Name);
			const AQLBspMap* Bsp = Cast<AQLBspMap>(W.Map);
			if (!Bsp || !Bsp->IsLoaded())
			{
				++Failed;
				UE_LOG(LogQL, Display, TEXT("FAIL %s: does not load"), *Name);
				continue;
			}
			TArray<Vec3> Spawns, Seeds, ItemSpots;
			for (const FTransform& Spot : W.Map->GetSpawnTransforms())
			{
				Spawns.Add(QL::ToQuake(Spot.GetLocation()) - QL::BoxCenterOffset(QMove::Box::MaxsZStanding));
			}
			Seeds = Spawns;
			TArray<FQLItemPlacement> Items;
			W.Map->GetItemPlacements(Items);
			for (const FQLItemPlacement& Item : Items)
			{
				const Vec3 Spot(static_cast<float>(Item.Position.X), static_cast<float>(Item.Position.Y), static_cast<float>(Item.Position.Z) + 16.f);
				Seeds.Add(Spot);
				ItemSpots.Add(Spot);
			}
			TArray<UQLTriggerComponent*> Triggers;
			W.Map->GetComponents<UQLTriggerComponent>(Triggers);
			for (const UQLTriggerComponent* Trigger : Triggers)
			{
				if (Trigger->TriggerType == EQLTriggerType::Teleporter)
				{
					Seeds.Add(QL::ToQuake(Trigger->Target));
				}
			}
			QMove::MoveSettings Settings;
			QMove::ApplyPreset(QMove::Preset::VQL, Settings);
			FQLNavGraph Graph;
			Graph.Build(W.World, Settings, Seeds, &ItemSpots);
			TotalMs += Graph.GetBuildMs();
			int32 Reachable = 0;
			FString Unreachable;
			if (Spawns.Num() > 0 && Graph.NumNodes() > 0)
			{
				// from any spawn point (maps with separated bases: the best of them)
				TArray<float> Best;
				for (int32 S = 0; S < FMath::Min(Spawns.Num(), 4); ++S)
				{
					TArray<float> Times;
					Graph.TravelTimes(Graph.FindNode(Spawns[S]), Times);
					if (Best.Num() == 0)
					{
						Best = Times;
					}
					for (int32 N = 0; N < Times.Num() && N < Best.Num(); ++N)
					{
						if (Times[N] >= 0.f && (Best[N] < 0.f || Times[N] < Best[N]))
						{
							Best[N] = Times[N];
						}
					}
				}
				for (const FQLItemPlacement& Item : Items)
				{
					const Vec3 Stand(static_cast<float>(Item.Position.X), static_cast<float>(Item.Position.Y), static_cast<float>(Item.Position.Z) + 9.125f);
					const int32 Node = Graph.FindNode(Stand);
					if (Node >= 0 && Node < Best.Num() && Best[Node] >= 0.f)
					{
						++Reachable;
					}
					else if (Unreachable.Len() < 200)
					{
						Unreachable += FString::Printf(TEXT(" %s(%.0f %.0f %.0f)"), UTF8_TO_TCHAR(QMove::GetItemDef(Item.Item).ShortName), Item.Position.X, Item.Position.Y, Item.Position.Z);
					}
				}
			}
			const bool bGraph = Graph.NumNodes() > 100;
			const bool bItems = Items.Num() == 0 || Reachable * 10 >= Items.Num() * 8;
			if (!bGraph || !bItems)
			{
				++Failed;
				UE_LOG(LogQL, Display, TEXT("FAIL %s: %d nodes (%d jump pads, %d teleporters, %d jumps, %d drops), %d of %d items reachable from a spawn point,%s %.0f ms"), *Name,
					Graph.NumNodes(), Graph.CountLinks(EQLNavLinkType::JumpPad), Graph.CountLinks(EQLNavLinkType::Teleport), Graph.CountLinks(EQLNavLinkType::Jump),
					Graph.CountLinks(EQLNavLinkType::Drop), Reachable, Items.Num(), *Unreachable, Graph.GetBuildMs());
			}
		}
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
	}
	UE_LOG(LogQL, Display, TEXT("QLSweep.Bots: %d maps, %d failed, graphs built in %.1f s"), Maps, Failed, TotalMs / 1000.0);
	return true; // a report, not a gate
}

#endif
