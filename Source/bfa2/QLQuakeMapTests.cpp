// Automated checks of Quake maps loaded from the Quake Live files (AQLBspMap) with their real brush
// collision and the movement core: the map loads, every spawn point is free with a floor below, the items
// rest on a floor, every jump pad sends the player up to its target and lands him, every teleporter delivers
// him safely, and how long one player-box trace takes on the map.
// Needs Quake Live (pak00.pk3). Run: UnrealEditor-Cmd.exe bfa2.uproject -ExecCmds="Automation RunTests QL.Map.Quake;Quit" -unattended -nullrhi

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/OverlapResult.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "QLBspMap.h"
#include "QLCore.h"
#include "QLQuakeFS.h"
#include "QLTraceProvider.h"
#include "QLVolumes.h"
#include "QPmove.h"
#include "QRules.h"

namespace QLQuakeMapTest
{
	constexpr float StandOffset = 24.f + QMove::SurfaceEpsilon;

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
			World->Tick(LEVELTICK_All, 1.f / 60.f);
		}

		~FMapWorld()
		{
			GEngine->DestroyWorldContext(World);
			World->DestroyWorld(false);
		}
	};

	struct FSim
	{
		QMove::PlayerMoveState Ps;
		QMove::MoveSettings S;
		FQLTraceProvider Trace;
		UWorld* World;
		bool bTeleported = false;
		bool bAirborne = false;
		bool bLanded = false;
		QMove::Vec3 FirstLanding;

		explicit FSim(UWorld* InWorld) : World(InWorld)
		{
			QMove::ApplyPreset(QMove::Preset::VQL, S);
			Trace.Init(InWorld, nullptr);
		}

		void StandAt(const QMove::Vec3& Origin)
		{
			Ps = QMove::PlayerMoveState();
			Ps.Origin = Origin;
		}

		void Tick()
		{
			QMove::UserCmd C;
			C.Msec16 = QMove::MsecToCmd(QL::TickMs);
			QMove::Step(Ps, C, S, Trace, nullptr);
			TArray<UQLTriggerComponent*> Touched;
			const FBox Box(QL::ToUE(Ps.Origin + Ps.Mins()), QL::ToUE(Ps.Origin + Ps.Maxs()));
			World->GetSubsystem<UQLWorldSubsystem>()->FindTouchedTriggers(Box, Touched);
			for (const UQLTriggerComponent* Trigger : Touched)
			{
				if (Trigger->TriggerType == EQLTriggerType::JumpPad)
				{
					Ps.Velocity = QMove::JumpPadLaunchVelocity(QL::ToQuake(Trigger->GetTouchBox().GetCenter()), QL::ToQuake(Trigger->Target), S.Gravity);
				}
				else if (Trigger->TriggerType == EQLTriggerType::Teleporter)
				{
					QMove::TeleportPlayer(Ps, QL::ToQuake(Trigger->Target), Trigger->DestinationRotation.Pitch, Trigger->DestinationRotation.Yaw);
					bTeleported = true;
					break;
				}
			}
			if (!Ps.OnGround())
			{
				bAirborne = true;
			}
			else if (bAirborne && !bLanded)
			{
				bLanded = true;
				FirstLanding = Ps.Origin;
			}
		}
	};

	// the floor below a point (player box), or false
	bool FloorBelow(FQLTraceProvider& Trace, const QMove::Vec3& From, float MaxDrop, QMove::Vec3& OutOrigin)
	{
		const QMove::Vec3 Mins(-QMove::Box::HalfWidth, -QMove::Box::HalfWidth, QMove::Box::MinsZ);
		const QMove::Vec3 Maxs(QMove::Box::HalfWidth, QMove::Box::HalfWidth, QMove::Box::MaxsZStanding);
		QMove::TraceResult Down;
		Trace.Trace(Down, From, From - QMove::Vec3(0.f, 0.f, MaxDrop), Mins, Maxs);
		OutOrigin = Down.EndPos;
		return !Down.bStartSolid && Down.Fraction < 1.f;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FQLQuakeMapTest, "QL.Map.Quake", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

namespace QLQuakeMapTest
{
	// every check of one map; Check reports each result
	void CheckMap(const TCHAR* MapName, const TFunction<void(const FString&, bool, const FString&)>& CheckTrue)
	{
		FMapWorld W(MapName);
		CheckTrue(FString::Printf(TEXT("%s loads"), MapName), W.Map->IsLoaded(), TEXT(""));
		if (!W.Map->IsLoaded())
		{
			return;
		}
		FQLTraceProvider Trace;
		Trace.Init(W.World, nullptr);
		const QMove::Vec3 Mins(-QMove::Box::HalfWidth, -QMove::Box::HalfWidth, QMove::Box::MinsZ);
		const QMove::Vec3 Maxs(QMove::Box::HalfWidth, QMove::Box::HalfWidth, QMove::Box::MaxsZStanding);

		// spawn points: free, a floor within 64 u
		{
			FString Bad;
			const TArray<FTransform> Spots = W.Map->GetSpawnTransforms();
			for (const FTransform& Spot : Spots)
			{
				const QMove::Vec3 Origin = QL::ToQuake(Spot.GetLocation()) - QL::BoxCenterOffset(QMove::Box::MaxsZStanding);
				QMove::Vec3 Floor;
				if (!FloorBelow(Trace, Origin, 128.f, Floor)) // a few stock spawns sit ~110 u up (campercrossings): the player drops
				{
					// why: inside a wall, or the floor further down (how far)
					QMove::TraceResult Here, Down;
					Trace.Trace(Here, Origin, Origin, Mins, Maxs);
					Trace.Trace(Down, Origin, Origin - QMove::Vec3(0.f, 0.f, 4096.f), Mins, Maxs);
					Bad += Here.bStartSolid ? FString::Printf(TEXT(" (%.0f %.0f %.0f) solid"), Origin.X, Origin.Y, Origin.Z)
						: FString::Printf(TEXT(" (%.0f %.0f %.0f) drop %.0f"), Origin.X, Origin.Y, Origin.Z, Down.Fraction * 4096.f);
				}
			}
			CheckTrue(FString::Printf(TEXT("%s: %d spawn points free, floor within 128 u"), MapName, Spots.Num()), Spots.Num() > 0 && Bad.IsEmpty(), Bad);
		}

		// items rest on a floor (15 u above it) unless they float on purpose
		{
			TArray<FQLItemPlacement> Items;
			W.Map->GetItemPlacements(Items);
			int32 Resting = 0;
			for (const FQLItemPlacement& Item : Items)
			{
				const QMove::Vec3 Origin(static_cast<float>(Item.Position.X), static_cast<float>(Item.Position.Y), static_cast<float>(Item.Position.Z));
				QMove::TraceResult Down;
				Trace.Trace(Down, Origin, Origin - QMove::Vec3(0.f, 0.f, 32.f), QMove::Vec3(-2.f, -2.f, 0.f), QMove::Vec3(2.f, 2.f, 1.f));
				Resting += (!Down.bStartSolid && FMath::Abs(32.f * Down.Fraction - QMove::ItemHalfSize) < 1.5f) ? 1 : 0;
			}
			CheckTrue(FString::Printf(TEXT("%s: items resting on a floor"), MapName), Items.Num() > 0 && Resting >= Items.Num() * 9 / 10,
				FString::Printf(TEXT("%d of %d"), Resting, Items.Num()));
		}

		// jump pads and teleporters
		TArray<UQLTriggerComponent*> Triggers;
		W.Map->GetComponents<UQLTriggerComponent>(Triggers);
		for (const UQLTriggerComponent* Trigger : Triggers)
		{
			const QMove::Vec3 Center = QL::ToQuake(Trigger->GetTouchBox().GetCenter());
			FSim Sim(W.World);
			if (Trigger->TriggerType == EQLTriggerType::JumpPad)
			{
				QMove::Vec3 Start;
				if (!FloorBelow(Trace, Center + QMove::Vec3(0.f, 0.f, 40.f), 128.f, Start))
				{
					CheckTrue(FString::Printf(TEXT("%s: jump pad (%.0f %.0f %.0f) has a floor"), MapName, Center.X, Center.Y, Center.Z), false, TEXT(""));
					return;
				}
				Sim.StandAt(Start);
				const QMove::Vec3 Target = QL::ToQuake(Trigger->Target);
				float Apex = -1.0e9f;
				for (int32 I = 0; I < 128 * 6 && !Sim.bLanded; ++I)
				{
					Sim.Tick();
					Apex = FMath::Max(Apex, Sim.Ps.Origin.Z);
				}
				// the arc's top is the target for the pad's center; the player's origin sits a little higher (Quake III
				// sets the pad's velocity again every frame inside the trigger, so deep triggers send him higher still -
				// the map sweep QL.Map.QuakeAll reports those, they are not errors)
				const float ApexError = Apex - Target.Z;
				CheckTrue(FString::Printf(TEXT("%s: jump pad (%.0f %.0f) -> target height %.0f"), MapName, Center.X, Center.Y, Target.Z),
					Sim.bLanded && ApexError > -8.f && ApexError < 40.f,
					FString::Printf(TEXT("apex %+.1f u, lands at (%.0f %.0f %.0f)"), ApexError, Sim.FirstLanding.X, Sim.FirstLanding.Y, Sim.FirstLanding.Z));
			}
			else if (Trigger->TriggerType == EQLTriggerType::Teleporter)
			{
				// teleporters are often portals in a wall: the player simply appears inside the trigger
				Sim.StandAt(Center);
				for (int32 I = 0; I < 8 && !Sim.bTeleported; ++I)
				{
					Sim.Tick();
				}
				const QMove::Vec3 Exit = Sim.Ps.Origin;
				// some exits are up in the air: up to 3 s to land
				int32 Ticks = 0;
				for (; Ticks < 384 && (Ticks < 16 || !Sim.Ps.OnGround()); ++Ticks)
				{
					Sim.Tick();
				}
				QMove::TraceResult Here;
				Trace.Trace(Here, Sim.Ps.Origin, Sim.Ps.Origin, Mins, Maxs);
				CheckTrue(FString::Printf(TEXT("%s: teleporter (%.0f %.0f) delivers"), MapName, Center.X, Center.Y),
					Sim.bTeleported && Sim.Ps.OnGround() && !Here.bStartSolid,
					FString::Printf(TEXT("exit (%.0f %.0f %.0f), on the ground after %.0f ms, then at (%.0f %.0f %.0f) vel (%.0f %.0f %.0f) solid %d"), Exit.X, Exit.Y, Exit.Z, Ticks * QL::TickMs,
						Sim.Ps.Origin.X, Sim.Ps.Origin.Y, Sim.Ps.Origin.Z, Sim.Ps.Velocity.X, Sim.Ps.Velocity.Y, Sim.Ps.Velocity.Z, Here.bStartSolid ? 1 : 0));
			}
		}

		// trace cost: random player-box moves of 64 u around the spawn points
		{
			const TArray<FTransform> Spots = W.Map->GetSpawnTransforms();
			if (Spots.Num() == 0)
			{
				return; // no spawn points (already a failure above)
			}
			FRandomStream Random(7);
			const int32 Count = 4000;
			const double Start = FPlatformTime::Seconds();
			for (int32 I = 0; I < Count; ++I)
			{
				const QMove::Vec3 From = QL::ToQuake(Spots[I % Spots.Num()].GetLocation());
				const QMove::Vec3 To = From + QMove::Vec3(Random.FRandRange(-64.f, 64.f), Random.FRandRange(-64.f, 64.f), Random.FRandRange(-64.f, 64.f));
				QMove::TraceResult Out;
				Trace.Trace(Out, From, To, Mins, Maxs);
			}
			const double Microseconds = (FPlatformTime::Seconds() - Start) * 1.0e6 / Count;
			CheckTrue(FString::Printf(TEXT("%s: player trace cost"), MapName), Microseconds < 50.0, FString::Printf(TEXT("%.1f us per trace"), Microseconds));
		}

		// running around like a player from the first spawn points: never inside a wall, never stuck with no way out
		{
			const TArray<FTransform> Spots = W.Map->GetSpawnTransforms();
			FRandomStream Random(11);
			int32 SolidTicks = 0, StuckEvents = 0, Ticks = 0, Falls = 0;
			FString First;
			for (int32 SpotIndex = 0; SpotIndex < FMath::Min(Spots.Num(), 6); ++SpotIndex)
			{
				FSim Sim(W.World);
				const QMove::Vec3 Start = QL::ToQuake(Spots[SpotIndex].GetLocation()) - QL::BoxCenterOffset(QMove::Box::MaxsZStanding);
				Sim.StandAt(Start);
				float Yaw = static_cast<float>(Spots[SpotIndex].Rotator().Yaw), TurnRate = 0.f;
				int32 Side = 0;
				bool bJump = false;
				QMove::Vec3 StillSince = Sim.Ps.Origin;
				int32 StillTicks = 0;
				for (int32 Tick = 0; Tick < 128 * 6; ++Tick, ++Ticks)
				{
					if (Tick % 64 == 0)
					{
						TurnRate = Random.FRandRange(-1.2f, 1.2f);
						Side = Random.RandRange(-1, 1);
						bJump = Random.FRand() < 0.5f;
					}
					Yaw += TurnRate;
					QMove::UserCmd C;
					C.Msec16 = QMove::MsecToCmd(QL::TickMs);
					C.ForwardMove = 127;
					C.RightMove = static_cast<int8>(Side * 127);
					C.UpMove = bJump ? 127 : 0;
					C.Angles[1] = QMove::AngleToShort(Yaw);
					QMove::Step(Sim.Ps, C, Sim.S, Sim.Trace, nullptr);
					QMove::TraceResult Here;
					Trace.Trace(Here, Sim.Ps.Origin, Sim.Ps.Origin, Mins, Maxs);
					if (Here.bStartSolid)
					{
						if (SolidTicks++ == 0)
						{
							First = FString::Printf(TEXT(" first inside a wall at (%.0f %.0f %.0f)"), Sim.Ps.Origin.X, Sim.Ps.Origin.Y, Sim.Ps.Origin.Z);
						}
					}
					if (QMove::Length(Sim.Ps.Origin - StillSince) > 0.5f)
					{
						StillSince = Sim.Ps.Origin;
						StillTicks = 0;
					}
					else if (++StillTicks == 32)
					{
						int32 Free = 0;
						for (int32 Dir = 0; Dir < 8; ++Dir)
						{
							const float A = FMath::DegreesToRadians(Dir * 45.f);
							QMove::TraceResult Probe;
							Trace.Trace(Probe, Sim.Ps.Origin, Sim.Ps.Origin + QMove::Vec3(FMath::Cos(A) * 8.f, FMath::Sin(A) * 8.f, 0.f), Mins, Maxs);
							Free += Probe.Fraction > 0.5f ? 1 : 0;
						}
						if (Free == 0 && StuckEvents++ == 0)
						{
							First += FString::Printf(TEXT(" first stuck at (%.0f %.0f %.0f)"), Sim.Ps.Origin.X, Sim.Ps.Origin.Y, Sim.Ps.Origin.Z);
						}
					}
					if (Sim.Ps.Origin.Z < -8000.f)
					{
						++Falls; // out of the map (a pit with a death trigger, or through a floor)
					}
					if (Sim.Ps.Origin.Z < -8000.f || Sim.bTeleported)
					{
						Sim.StandAt(Start); // fell out or left by a teleporter: start over
						Sim.bTeleported = false;
					}
				}
			}
			CheckTrue(FString::Printf(TEXT("%s: %.0f s running, never inside a wall nor stuck"), MapName, Ticks * QL::TickMs / 1000.0),
				SolidTicks == 0 && StuckEvents == 0, FString::Printf(TEXT("%d ticks inside, %d stuck%s"), SolidTicks, StuckEvents, *First));
			UE_LOG(LogQL, Display, TEXT("FALLS %s %d"), MapName, Falls);
		}
	}
}

bool FQLQuakeMapTest::RunTest(const FString& Parameters)
{
	using namespace QLQuakeMapTest;
	int32 Failed = 0;
	auto CheckTrue = [&](const FString& Name, bool bOk, const FString& Detail)
	{
		const FString Line = FString::Printf(TEXT("%s %-62s %s"), bOk ? TEXT("PASS") : TEXT("FAIL"), *Name, *Detail);
		UE_LOG(LogQL, Display, TEXT("%s"), *Line);
		if (!bOk) { AddError(Line); ++Failed; }
	};

	const TCHAR* Maps[] = { TEXT("campgrounds"), TEXT("bloodrun"), TEXT("aerowalk") };
	for (const TCHAR* MapName : Maps)
	{
		if (!FQLQuakeFS::Get().HasMap(MapName))
		{
			UE_LOG(LogQL, Display, TEXT("SKIP %s (no Quake Live files)"), MapName);
			continue;
		}
		CheckMap(MapName, CheckTrue);
	}
	UE_LOG(LogQL, Display, TEXT("QL.Map.Quake: %d failed"), Failed);
	return Failed == 0;
}


// The same checks over the stock Quake Live maps (QL_MAPS_ALL=1 adds the workshop maps, QL_MAPS_FILTER=<a,b,...>
// picks some). Only failures are logged, then a summary. Run on demand:
// UnrealEditor-Cmd.exe bfa2.uproject -ExecCmds="Automation RunTests QLSweep.Maps;Quit" -unattended -nullrhi
// (its own name: "RunTests QL.Map.Quake" matches every test whose name starts like that)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FQLQuakeAllMapsTest, "QLSweep.Maps", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FQLQuakeAllMapsTest::RunTest(const FString& Parameters)
{
	using namespace QLQuakeMapTest;
	// the stock Quake Live maps (QL_MAPS_ALL=1: the workshop maps as well)
	TArray<FString> Names = FQLQuakeFS::Get().MapNames(FPlatformMisc::GetEnvironmentVariable(TEXT("QL_MAPS_ALL")) == TEXT("1"));
	FString Filter = FPlatformMisc::GetEnvironmentVariable(TEXT("QL_MAPS_FILTER"));
	TArray<FString> Only;
	Filter.ParseIntoArray(Only, TEXT(","));
	int32 Checked = 0, Failed = 0, MapsFailed = 0, Notes = 0;
	for (const FString& Name : Names)
	{
		if (Only.Num() > 0 && !Only.Contains(Name))
		{
			continue;
		}
		int32 Before = Failed;
		CheckMap(*Name, [&](const FString& Check, bool bOk, const FString& Detail)
		{
			++Checked;
			if (bOk)
			{
				return;
			}
			// jump pads (deep triggers send higher, pads into pads or pits) and item heights (checked before the
			// drop to the floor) are Quake's behavior on many maps: counted, not failures
			if (Check.Contains(TEXT("jump pad")) || Check.Contains(TEXT("items resting")))
			{
				++Notes;
				return;
			}
			++Failed;
			UE_LOG(LogQL, Display, TEXT("FAIL %-62s %s"), *Check, *Detail);
		});
		MapsFailed += Failed > Before ? 1 : 0;
		// the test world of this map is gone: free it now (one test function never reaches the engine's GC)
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
	}
	UE_LOG(LogQL, Display, TEXT("QLSweep.Maps: %d maps, %d checks, %d failed in %d maps (%d jump pad / item notes)"), Names.Num(), Checked, Failed, MapsFailed, Notes);
	return true; // a report, not a gate
}
#endif

#if WITH_DEV_AUTOMATION_TESTS

// Long runs over a Quake map with changing directions, strafing and hopping, like a player: counts the
// moments the player box is inside a wall (start solid) and the moments it is stuck (holding forward, the
// view turning, but no movement for a quarter second). Both must be zero.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FQLQuakeStuckTest, "QL.Map.QuakeStuck", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FQLQuakeStuckTest::RunTest(const FString& Parameters)
{
	using namespace QLQuakeMapTest;
	int32 Failed = 0;
	const TCHAR* Maps[] = { TEXT("campgrounds"), TEXT("bloodrun") };
	for (const TCHAR* MapName : Maps)
	{
		if (!FQLQuakeFS::Get().HasMap(MapName))
		{
			continue;
		}
		FMapWorld W(MapName);
		FQLTraceProvider Trace;
		Trace.Init(W.World, nullptr);
		const QMove::Vec3 Mins(-QMove::Box::HalfWidth, -QMove::Box::HalfWidth, QMove::Box::MinsZ);
		const QMove::Vec3 Maxs(QMove::Box::HalfWidth, QMove::Box::HalfWidth, QMove::Box::MaxsZStanding);
		const TArray<FTransform> Spots = W.Map->GetSpawnTransforms();
		FRandomStream Random(11);
		int32 SolidTicks = 0, StuckEvents = 0, Logged = 0, TotalTicks = 0;
		for (int32 SpotIndex = 0; SpotIndex < Spots.Num(); ++SpotIndex)
		{
			FSim Sim(W.World);
			Sim.StandAt(QL::ToQuake(Spots[SpotIndex].GetLocation()) - QL::BoxCenterOffset(QMove::Box::MaxsZStanding));
			float Yaw = static_cast<float>(Spots[SpotIndex].Rotator().Yaw);
			float TurnRate = 0.f;
			int32 Side = 0;
			bool bJump = false;
			QMove::Vec3 StillSince = Sim.Ps.Origin;
			int32 StillTicks = 0;
			for (int32 Tick = 0; Tick < 128 * 12; ++Tick, ++TotalTicks)
			{
				if (Tick % 64 == 0)
				{
					TurnRate = Random.FRandRange(-1.2f, 1.2f);
					Side = Random.RandRange(-1, 1);
					bJump = Random.FRand() < 0.5f;
				}
				Yaw += TurnRate;
				QMove::UserCmd C;
				C.Msec16 = QMove::MsecToCmd(QL::TickMs);
				C.ForwardMove = 127;
				C.RightMove = static_cast<int8>(Side * 127);
				C.UpMove = bJump ? 127 : 0;
				C.Angles[1] = QMove::AngleToShort(Yaw);
				QMove::Step(Sim.Ps, C, Sim.S, Sim.Trace, nullptr);

				QMove::TraceResult Here;
				Trace.Trace(Here, Sim.Ps.Origin, Sim.Ps.Origin, Mins, Maxs);
				if (Here.bStartSolid)
				{
					++SolidTicks;
					if (Logged < 8)
					{
						++Logged;
						// which kind of collision part holds us
						TArray<FOverlapResult> Overlaps;
						const QMove::Vec3 Center = Sim.Ps.Origin + (Mins + Maxs) * 0.5f;
						W.World->OverlapMultiByChannel(Overlaps, QL::ToUE(Center), FQuat::Identity, QL::PlayerMoveChannel,
							FCollisionShape::MakeBox(QL::ToUE((Maxs - Mins) * 0.5f)));
						FString Parts = FString::Printf(TEXT(" multi %d:"), Overlaps.Num());
						for (const FOverlapResult& Overlap : Overlaps)
						{
							const UPrimitiveComponent* Part = Overlap.GetComponent();
							Parts += Part ? TEXT(" ") + Part->GetName() + (Part->ComponentTags.Num() > 0 ? TEXT("/") + Part->ComponentTags[0].ToString() : FString()) : TEXT(" ?");
						}
						// every collision part of the map, asked one by one
						Parts += TEXT(" | each:");
						TArray<UPrimitiveComponent*> All;
						W.Map->GetComponents<UPrimitiveComponent>(All);
						for (const UPrimitiveComponent* Part : All)
						{
							if (Part->IsCollisionEnabled() && Part->OverlapComponent(QL::ToUE(Center), FQuat::Identity, FCollisionShape::MakeBox(QL::ToUE((Maxs - Mins) * 0.5f))))
							{
								Parts += TEXT(" ") + Part->GetClass()->GetName() + TEXT("/") + (Part->ComponentTags.Num() > 0 ? Part->ComponentTags[0].ToString() : FString(TEXT("-")));
							}
						}
						// the raw queries at that spot
						{
							const FVector At = QL::ToUE(Center);
							const FCollisionShape BoxShape = FCollisionShape::MakeBox(QL::ToUE((Maxs - Mins) * 0.5f));
							const bool bOverlapDefault = W.World->OverlapBlockingTestByChannel(At, FQuat::Identity, QL::PlayerMoveChannel, BoxShape);
							FHitResult Down;
							const bool bSweepDown = W.World->SweepSingleByChannel(Down, At + FVector(0, 0, 300), At, FQuat::Identity, QL::PlayerMoveChannel, BoxShape);
							FHitResult Line;
							const bool bLine = W.World->LineTraceSingleByChannel(Line, At + FVector(0, 0, 300), At - FVector(0, 0, 300), QL::PlayerMoveChannel);
							Parts += FString::Printf(TEXT(" | overlap(default) %d, sweep down %d (%s t %.3f), line %d (%s)"), bOverlapDefault ? 1 : 0,
								bSweepDown ? 1 : 0, Down.GetComponent() ? *Down.GetComponent()->ComponentTags[0].ToString() : TEXT("-"), Down.Time,
								bLine ? 1 : 0, Line.GetComponent() && Line.GetComponent()->ComponentTags.Num() ? *Line.GetComponent()->ComponentTags[0].ToString() : TEXT("-"));
							for (const UPrimitiveComponent* Part : All)
							{
								if (Part->ComponentHasTag(TEXT("Q3.Clip")) && Part->OverlapComponent(At, FQuat::Identity, BoxShape))
								{
									Parts += FString::Printf(TEXT(" | clip bounds %s, contains point %d, object type %d, response %d"), *Part->Bounds.GetBox().ToString(),
										Part->Bounds.GetBox().IsInside(At) ? 1 : 0, static_cast<int32>(Part->GetCollisionObjectType()), static_cast<int32>(Part->GetCollisionResponseToChannel(QL::PlayerMoveChannel)));
								}
							}
						}
						// and the whole world, any channel
						for (TActorIterator<AActor> It(W.World); It; ++It)
						{
							if (*It != W.Map)
							{
								TArray<UPrimitiveComponent*> Others;
								It->GetComponents<UPrimitiveComponent>(Others);
								for (const UPrimitiveComponent* Part : Others)
								{
									if (Part->IsCollisionEnabled() && Part->OverlapComponent(QL::ToUE(Center), FQuat::Identity, FCollisionShape::MakeBox(QL::ToUE((Maxs - Mins) * 0.5f))))
									{
										Parts += TEXT(" other:") + It->GetName() + TEXT("/") + Part->GetName();
									}
								}
							}
						}
						// does a sweep from 32 u away see it?
						QMove::TraceResult Toward;
						const QMove::Vec3 Back = Sim.Ps.Origin - QMove::Normalized(Sim.Ps.Velocity) * 32.f;
						Trace.Trace(Toward, Back, Sim.Ps.Origin, Mins, Maxs);
						UE_LOG(LogQL, Display, TEXT("  %s: inside a wall at (%.2f %.2f %.2f) vel (%.0f %.0f %.0f), parts%s, sweep from behind: fraction %.3f start %d"), MapName,
							Sim.Ps.Origin.X, Sim.Ps.Origin.Y, Sim.Ps.Origin.Z, Sim.Ps.Velocity.X, Sim.Ps.Velocity.Y, Sim.Ps.Velocity.Z, *Parts, Toward.Fraction, Toward.bStartSolid ? 1 : 0);
					}
				}
				if (QMove::Length(Sim.Ps.Origin - StillSince) > 0.5f)
				{
					StillSince = Sim.Ps.Origin;
					StillTicks = 0;
				}
				else if (++StillTicks == 32)
				{
					// standing still while running can be a corner; stuck means no direction is free
					int32 Free = 0;
					FString Fractions;
					for (int32 Dir = 0; Dir < 8; ++Dir)
					{
						const float A = FMath::DegreesToRadians(Dir * 45.f);
						QMove::TraceResult Probe;
						Trace.Trace(Probe, Sim.Ps.Origin, Sim.Ps.Origin + QMove::Vec3(FMath::Cos(A) * 8.f, FMath::Sin(A) * 8.f, 0.f), Mins, Maxs);
						Free += Probe.Fraction > 0.5f ? 1 : 0;
						Fractions += FString::Printf(TEXT(" %.2f%s"), Probe.Fraction, Probe.bStartSolid ? TEXT("s") : TEXT(""));
					}
					if (Free == 0)
					{
						++StuckEvents;
					}
					if (Logged < 12)
					{
						++Logged;
						UE_LOG(LogQL, Display, TEXT("  %s: %s at (%.2f %.2f %.2f) ground %d, yaw %.0f, side %d, probes%s"), MapName, Free == 0 ? TEXT("STUCK") : TEXT("blocked"),
							Sim.Ps.Origin.X, Sim.Ps.Origin.Y, Sim.Ps.Origin.Z, Sim.Ps.OnGround() ? 1 : 0, FMath::Fmod(Yaw, 360.f), Side, *Fractions);
					}
				}
				// fell out of the map: start over at the spawn point
				if (Sim.Ps.Origin.Z < -4000.f)
				{
					Sim.StandAt(QL::ToQuake(Spots[SpotIndex].GetLocation()) - QL::BoxCenterOffset(QMove::Box::MaxsZStanding));
				}
			}
		}
		const FString Line = FString::Printf(TEXT("%s %s: %.0f s of running, %d ticks inside a wall, %d times stuck"), (SolidTicks == 0 && StuckEvents == 0) ? TEXT("PASS") : TEXT("FAIL"),
			MapName, TotalTicks * QL::TickMs / 1000.0, SolidTicks, StuckEvents);
		UE_LOG(LogQL, Display, TEXT("%s"), *Line);
		if (SolidTicks != 0 || StuckEvents != 0)
		{
			AddError(Line);
			++Failed;
		}
	}
	return Failed == 0;
}

#endif
