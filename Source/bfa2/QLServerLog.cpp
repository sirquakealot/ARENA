#include "QLServerLog.h"

#include "Engine/NetConnection.h"
#include "Engine/NetDriver.h"
#include "Engine/NetworkObjectList.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformMisc.h"
#include "Misc/CoreDelegates.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "UObject/UObjectGlobals.h"
#include "QLBot.h"
#include "QLCore.h"
#include "QLDiag.h"
#include "QLFactories.h"
#include "QLMovementComponent.h"
#include "QLPawn.h"
#include "QLQuakeFS.h"

namespace QLServerLog
{
	bool bActive = false;
}

namespace
{
	TAutoConsoleVariable<int32> CVarPerfLog(TEXT("sv_perfLog"), 1,
		TEXT("Server software / dedicated server: a performance log per map in baseq3/logs (perf_<date>_<time>_<map>.txt): server frames and hitches, where the time goes, network per player, memory; a summary at the end of the map. 0 = off. The newest 100 files are kept."));

	constexpr double IntervalSeconds = 10.0;
	constexpr double HitchMs = 25.0; // between two server frames: three 128 Hz ticks in which nobody's packets were looked at
	constexpr int32 KeepFiles = 100;
	constexpr int32 MaxHitchLines = 300; // per map (a broken server would fill the disk otherwise)
	constexpr int32 NumSections = static_cast<int32>(QLServerLog::ESection::Num);
	const TCHAR* const SectionNames[NumSections] = { TEXT("players"), TEXT("bots"), TEXT("bot nav"), TEXT("weapons"), TEXT("game") };

	double CyclesToMs(uint64 Cycles)
	{
		return FPlatformTime::ToMilliseconds64(Cycles);
	}

	FString PlainName(const FString& Text)
	{
		FString Out;
		for (int32 I = 0; I < Text.Len(); ++I)
		{
			if (Text[I] == TEXT('^') && I + 1 < Text.Len() && FChar::IsAlnum(Text[I + 1]))
			{
				++I;
				continue;
			}
			Out.AppendChar(Text[I]);
		}
		return Out.IsEmpty() ? FString(TEXT("?")) : Out;
	}

	// percentiles without keeping every frame: 0.05 ms steps up to 200 ms
	struct FHistogram
	{
		static constexpr double Step = 0.05;
		static constexpr int32 Buckets = 4000;
		TArray<uint32> Counts;
		uint64 Total = 0;
		double Sum = 0.0;
		double Max = 0.0;

		void Add(double Ms)
		{
			if (Counts.Num() == 0)
			{
				Counts.SetNumZeroed(Buckets + 1);
			}
			++Counts[FMath::Clamp(FMath::FloorToInt32(Ms / Step), 0, Buckets)];
			++Total;
			Sum += Ms;
			Max = FMath::Max(Max, Ms);
		}
		double Average() const { return Total > 0 ? Sum / static_cast<double>(Total) : 0.0; }
		double Percentile(double Fraction) const
		{
			if (Total == 0)
			{
				return 0.0;
			}
			const uint64 Want = FMath::Max<uint64>(1, static_cast<uint64>(FMath::CeilToDouble(Fraction * static_cast<double>(Total))));
			uint64 Seen = 0;
			for (int32 I = 0; I <= Buckets; ++I)
			{
				Seen += Counts[I];
				if (Seen >= Want)
				{
					return I == Buckets ? Max : FMath::Min((I + 1) * Step, Max);
				}
			}
			return Max;
		}
	};

	// one server frame, from the start of one world tick to the start of the next (GC and the sleep included)
	struct FFrame
	{
		uint64 Start = 0;
		uint64 PreActors = 0;
		uint64 PostActors = 0;
		uint64 End = 0;
		double SectionMs[NumSections] = {};
		double GcMs = 0.0;
		double GcInTickMs = 0.0; // the part of GcMs inside the world tick (after the actors): not counted as sending
		int32 Gcs = 0;
		int32 Spawned = 0;
	};

	// a sum, its count and the largest value
	struct FStat
	{
		double Sum = 0.0;
		double Max = 0.0;
		int64 Count = 0;
		void Add(double V)
		{
			Sum += V;
			Max = FMath::Max(Max, V);
			++Count;
		}
		double Average() const { return Count > 0 ? Sum / static_cast<double>(Count) : 0.0; }
	};

	struct FPlayerTotal
	{
		double FirstSeen = 0.0;
		double LastSeen = 0.0;
		FStat Ping, Jitter, LossIn, LossOut, InKB, OutKB;
		int64 Frames = 0;
		int64 SaturatedFrames = 0;
		int64 Processed = 0;
		int64 Rejected = 0;
		int64 Missing = 0;
		double LongestSilenceMs = 0.0;
	};

	struct FHitch
	{
		double At = 0.0;
		double Ms = 0.0;
		FString What;
	};

	struct FLog
	{
		TWeakObjectPtr<UWorld> World;
		FString File;
		FString Map;
		double StartSeconds = 0.0;
		FString Pending; // written with the next interval line

		FFrame Frame;
		bool bHaveFrame = false;
		uint64 GcStart = 0;
		TArray<FString> FrameNotes; // match lines of the running frame (context of a hitch)
		TArray<TPair<FName, int32>> FrameSpawns; // actor classes spawned in the running frame
		FDelegateHandle SpawnHandle;

		// the running interval
		double IntervalStart = 0.0;
		int64 Frames = 0;
		FStat FrameMs, WorkMs, RecvMs, ActorMs, SendMs;
		double SectionMs[NumSections] = {};
		int32 Gcs = 0;
		double GcMs = 0.0;
		double GcMax = 0.0;
		int32 Hitches = 0;
		TMap<TWeakObjectPtr<UNetConnection>, TPair<int32, int32>> Saturation; // frames, saturated frames

		// the whole map
		FHistogram FrameHist, WorkHist;
		double TotalRecv = 0.0, TotalActors = 0.0, TotalSend = 0.0;
		double TotalSection[NumSections] = {};
		int32 TotalGcs = 0;
		double TotalGcMs = 0.0;
		double TotalGcMax = 0.0;
		int32 TotalHitches = 0;
		TArray<FHitch> WorstHitches; // the 10 longest
		FStat NetIn, NetOut, Memory;
		double MemoryStart = 0.0;
		int32 MaxHumans = 0;
		int32 MaxBots = 0;
		TMap<FString, FPlayerTotal> Players;
	};

	TUniquePtr<FLog> ActiveLog;
	FDelegateHandle TickStartHandle, PreActorHandle, PostActorHandle, TickEndHandle, PreGcHandle, PostGcHandle, PreExitHandle;

	double Elapsed(const FLog& L)
	{
		return FPlatformTime::Seconds() - L.StartSeconds;
	}

	FString Clock(double Seconds)
	{
		const int32 Total = FMath::Max(0, FMath::FloorToInt32(Seconds));
		return FString::Printf(TEXT("%02d:%02d"), Total / 60, Total % 60);
	}

	void Append(FLog& L, const FString& Text)
	{
		FFileHelper::SaveStringToFile(Text, *L.File, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), FILEWRITE_Append);
	}

	double MemoryMB()
	{
		return static_cast<double>(FPlatformMemory::GetStats().UsedPhysical) / (1024.0 * 1024.0);
	}

	FString CvarText(const TCHAR* Name)
	{
		const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name);
		return Var ? Var->GetString() : FString(TEXT("-"));
	}

	// the phases of a frame's world tick: receive (packets, the players' commands), actors (every tick), send (replication;
	// a garbage collection that ran inside the tick is taken out of it)
	struct FPhases
	{
		double Work = 0.0;
		double Recv = 0.0;
		double Actors = 0.0;
		double Send = 0.0;
		explicit FPhases(const FFrame& F)
		{
			Work = F.End > F.Start ? CyclesToMs(F.End - F.Start) : 0.0;
			Recv = F.PreActors > F.Start ? CyclesToMs(F.PreActors - F.Start) : 0.0;
			Actors = F.PostActors > F.PreActors && F.PreActors > 0 ? CyclesToMs(F.PostActors - F.PreActors) : 0.0;
			Send = F.End > F.PostActors && F.PostActors > 0 ? FMath::Max(0.0, CyclesToMs(F.End - F.PostActors) - F.GcInTickMs) : 0.0;
		}
	};

	// what one frame did, for a hitch line
	FString DescribeFrame(const FFrame& F, const TArray<TPair<FName, int32>>& Spawns)
	{
		const FPhases P(F);
		FString Out = FString::Printf(TEXT("world tick %.1f ms (receive %.1f, actors %.1f, send %.1f)"), P.Work, P.Recv, P.Actors, P.Send);
		FString Parts;
		double Measured = 0.0;
		for (int32 S = 0; S < NumSections; ++S)
		{
			Measured += F.SectionMs[S];
			if (F.SectionMs[S] >= 0.1)
			{
				Parts += FString::Printf(TEXT("%s%s %.1f"), Parts.IsEmpty() ? TEXT("") : TEXT(", "), SectionNames[S], F.SectionMs[S]);
			}
		}
		// the rest of receive + actors that no section covers (other actors, spawning, the engine's own work)
		const double Rest = P.Recv + P.Actors - Measured;
		if (Rest >= 1.0)
		{
			Parts += FString::Printf(TEXT("%sunmeasured %.1f"), Parts.IsEmpty() ? TEXT("") : TEXT(", "), Rest);
		}
		if (!Parts.IsEmpty())
		{
			Out += TEXT(" [") + Parts + TEXT("]");
		}
		if (F.Gcs > 0)
		{
			Out += FString::Printf(TEXT(", garbage collection %.1f ms"), F.GcMs);
		}
		if (F.Spawned > 0)
		{
			TArray<TPair<FName, int32>> Sorted = Spawns;
			Sorted.Sort([](const TPair<FName, int32>& A, const TPair<FName, int32>& B) { return A.Value > B.Value; });
			FString Classes;
			for (int32 I = 0; I < Sorted.Num() && I < 6; ++I)
			{
				Classes += FString::Printf(TEXT("%s%s %d"), Classes.IsEmpty() ? TEXT("") : TEXT(", "), *Sorted[I].Key.ToString(), Sorted[I].Value);
			}
			Out += FString::Printf(TEXT(", %d actors spawned (%s)"), F.Spawned, *Classes);
		}
		return Out;
	}

	// the frame that just ended (from its start to now)
	void FinishFrame(FLog& L, uint64 Now)
	{
		const FFrame& F = L.Frame;
		const double FrameMs = CyclesToMs(Now - F.Start);
		const FPhases P(F);
		const double Work = P.Work, Recv = P.Recv, Actors = P.Actors, Send = P.Send;
		++L.Frames;
		L.FrameMs.Add(FrameMs);
		L.WorkMs.Add(Work);
		L.RecvMs.Add(Recv);
		L.ActorMs.Add(Actors);
		L.SendMs.Add(Send);
		L.FrameHist.Add(FrameMs);
		L.WorkHist.Add(Work);
		L.TotalRecv += Recv;
		L.TotalActors += Actors;
		L.TotalSend += Send;
		for (int32 S = 0; S < NumSections; ++S)
		{
			L.SectionMs[S] += F.SectionMs[S];
			L.TotalSection[S] += F.SectionMs[S];
		}
		L.Gcs += F.Gcs;
		L.GcMs += F.GcMs;
		L.GcMax = FMath::Max(L.GcMax, F.GcMs);
		L.TotalGcs += F.Gcs;
		L.TotalGcMs += F.GcMs;
		L.TotalGcMax = FMath::Max(L.TotalGcMax, F.GcMs);

		if (FrameMs > HitchMs)
		{
			++L.Hitches;
			++L.TotalHitches;
			const double At = Elapsed(L) - FrameMs / 1000.0;
			FString What = DescribeFrame(F, L.FrameSpawns);
			if (L.FrameNotes.Num() > 0)
			{
				What += TEXT("; during it: ") + FString::Join(L.FrameNotes, TEXT(" | "));
			}
			if (At < 15.0)
			{
				What += TEXT(" (map start)");
			}
			if (L.TotalHitches <= MaxHitchLines)
			{
				L.Pending += FString::Printf(TEXT("  !! %s  HITCH %.1f ms between two frames: %s\n"), *Clock(At), FrameMs, *What);
			}
			L.WorstHitches.Add(FHitch{ At, FrameMs, What });
			L.WorstHitches.Sort([](const FHitch& A, const FHitch& B) { return A.Ms > B.Ms; });
			if (L.WorstHitches.Num() > 10)
			{
				L.WorstHitches.SetNum(10);
			}
		}
		L.FrameNotes.Reset();
		L.FrameSpawns.Reset();
	}

	void CountPlayers(UWorld* World, int32& OutHumans, int32& OutBots)
	{
		OutHumans = 0;
		OutBots = 0;
		for (FConstControllerIterator It = World->GetControllerIterator(); It; ++It)
		{
			const AController* C = It->Get();
			if (Cast<AQLBotController>(C))
			{
				++OutBots;
			}
			else if (const APlayerController* PC = Cast<APlayerController>(C); PC && !QLDiag::IsHiddenHost(PC))
			{
				++OutHumans;
			}
		}
	}

	void WriteInterval(FLog& L, UWorld* World)
	{
		const double Now = FPlatformTime::Seconds();
		const double Seconds = FMath::Max(Now - L.IntervalStart, 0.001);
		int32 Humans = 0, Bots = 0;
		CountPlayers(World, Humans, Bots);
		L.MaxHumans = FMath::Max(L.MaxHumans, Humans);
		L.MaxBots = FMath::Max(L.MaxBots, Bots);

		UNetDriver* Driver = World->GetNetDriver();
		double InKB = 0.0, OutKB = 0.0;
		int32 Replicated = 0;
		if (Driver)
		{
			for (const UNetConnection* Conn : Driver->ClientConnections)
			{
				if (Conn)
				{
					InKB += Conn->InBytesPerSecond / 1024.0;
					OutKB += Conn->OutBytesPerSecond / 1024.0;
				}
			}
			Replicated = Driver->GetNetworkObjectList().GetActiveObjects().Num();
		}
		const double Memory = MemoryMB();
		L.Memory.Add(Memory);
		if (Humans > 0)
		{
			L.NetIn.Add(InKB);
			L.NetOut.Add(OutKB);
		}
		const double Frames = static_cast<double>(FMath::Max<int64>(L.Frames, 1));
		FString Text = L.Pending;
		L.Pending.Reset();
		Text += FString::Printf(TEXT("%s %4d %4d %6.1f %7.2f %7.1f %7.2f %7.1f %6.2f %6.2f %6.2f |"), *Clock(Now - L.StartSeconds), Humans, Bots,
			L.Frames / Seconds, L.FrameMs.Average(), L.FrameMs.Max, L.WorkMs.Average(), L.WorkMs.Max, L.RecvMs.Average(), L.ActorMs.Average(), L.SendMs.Average());
		for (int32 S = 0; S < NumSections; ++S)
		{
			Text += FString::Printf(TEXT(" %6.3f"), L.SectionMs[S] / Frames);
		}
		Text += FString::Printf(TEXT(" | %3d %6.1f | %7.1f %7.1f %5d %6d %7.0f %4d\n"), L.Gcs, L.GcMax, InKB, OutKB, Replicated, World->GetActorCount(), Memory, L.Hitches);

		// the players behind their connections
		if (Driver)
		{
			for (UNetConnection* Conn : Driver->ClientConnections)
			{
				APlayerController* PC = Conn ? Conn->PlayerController.Get() : nullptr;
				const APlayerState* PS = PC ? PC->PlayerState.Get() : nullptr;
				if (!PS)
				{
					continue;
				}
				const FString Name = PlainName(PS->GetPlayerName());
				FPlayerTotal& T = L.Players.FindOrAdd(Name);
				if (T.LastSeen <= 0.0)
				{
					T.FirstSeen = Now - L.StartSeconds;
				}
				T.LastSeen = Now - L.StartSeconds;
				const double Ping = PS->GetPingInMilliseconds();
				const double Jitter = Conn->GetAverageJitterInMS();
				const double LossIn = Conn->GetInLossPercentage().GetAvgLossPercentage() * 100.0;
				const double LossOut = Conn->GetOutLossPercentage().GetAvgLossPercentage() * 100.0;
				const double PlayerIn = Conn->InBytesPerSecond / 1024.0;
				const double PlayerOut = Conn->OutBytesPerSecond / 1024.0;
				T.Ping.Add(Ping);
				T.Jitter.Add(Jitter);
				T.LossIn.Add(LossIn);
				T.LossOut.Add(LossOut);
				T.InKB.Add(PlayerIn);
				T.OutKB.Add(PlayerOut);
				const TPair<int32, int32>* Sat = L.Saturation.Find(Conn);
				const int32 SatFrames = Sat ? Sat->Key : 0;
				const int32 SatHit = Sat ? Sat->Value : 0;
				T.Frames += SatFrames;
				T.SaturatedFrames += SatHit;
				UQLMovementComponent::FServerCommandStats Cmds;
				if (const AQLPawn* Pawn = Cast<AQLPawn>(PC->GetPawn()); Pawn && Pawn->GetQLMovement())
				{
					Cmds = Pawn->GetQLMovement()->TakeServerCommandStats();
				}
				T.Processed += Cmds.Processed;
				T.Rejected += Cmds.Rejected;
				T.Missing += Cmds.Missing;
				T.LongestSilenceMs = FMath::Max(T.LongestSilenceMs, Cmds.LongestSilenceMs);
				Text += FString::Printf(TEXT("        %-20s ping %4.0f  jitter %5.1f  loss in %4.1f %% out %4.1f %%  in %6.1f KB/s  out %6.1f KB/s  send limit %4.1f %%  cmds %5.1f/s  missing %3d  too fast %3d  longest gap %4.0f ms\n"),
					*Name.Left(20), Ping, Jitter, LossIn, LossOut, PlayerIn, PlayerOut, SatFrames > 0 ? 100.0 * SatHit / SatFrames : 0.0, Cmds.Processed / Seconds, Cmds.Missing,
					Cmds.Rejected, Cmds.LongestSilenceMs);
			}
		}
		Append(L, Text);

		L.IntervalStart = Now;
		L.Frames = 0;
		L.FrameMs = FStat();
		L.WorkMs = FStat();
		L.RecvMs = FStat();
		L.ActorMs = FStat();
		L.SendMs = FStat();
		for (double& S : L.SectionMs)
		{
			S = 0.0;
		}
		L.Gcs = 0;
		L.GcMs = 0.0;
		L.GcMax = 0.0;
		L.Hitches = 0;
		L.Saturation.Reset();
	}

	void OnTickStart(UWorld* World, ELevelTick, float)
	{
		FLog* L = ActiveLog.Get();
		if (!L || World != L->World.Get())
		{
			return;
		}
		const uint64 Now = FPlatformTime::Cycles64();
		if (L->bHaveFrame)
		{
			FinishFrame(*L, Now);
		}
		L->Frame = FFrame();
		L->Frame.Start = Now;
		L->bHaveFrame = true;
		if (FPlatformTime::Seconds() - L->IntervalStart >= IntervalSeconds)
		{
			WriteInterval(*L, World);
		}
	}

	void OnPreActorTick(UWorld* World, ELevelTick, float)
	{
		if (FLog* L = ActiveLog.Get(); L && World == L->World.Get())
		{
			L->Frame.PreActors = FPlatformTime::Cycles64();
		}
	}

	void OnPostActorTick(UWorld* World, ELevelTick, float)
	{
		FLog* L = ActiveLog.Get();
		if (!L || World != L->World.Get())
		{
			return;
		}
		L->Frame.PostActors = FPlatformTime::Cycles64();
		// before the send: a connection that is not ready gets nothing new this frame (its rate limit is reached)
		if (const UNetDriver* Driver = World->GetNetDriver())
		{
			for (UNetConnection* Conn : Driver->ClientConnections)
			{
				if (Conn && Conn->PlayerController)
				{
					TPair<int32, int32>& Sat = L->Saturation.FindOrAdd(Conn);
					++Sat.Key;
					Sat.Value += Conn->IsNetReady() ? 0 : 1;
				}
			}
		}
	}

	void OnTickEnd(UWorld* World, ELevelTick, float)
	{
		if (FLog* L = ActiveLog.Get(); L && World == L->World.Get())
		{
			L->Frame.End = FPlatformTime::Cycles64();
		}
	}

	void OnPreGarbageCollect()
	{
		if (FLog* L = ActiveLog.Get())
		{
			L->GcStart = FPlatformTime::Cycles64();
		}
	}

	void OnPostGarbageCollect()
	{
		if (FLog* L = ActiveLog.Get(); L && L->GcStart != 0)
		{
			const double Ms = CyclesToMs(FPlatformTime::Cycles64() - L->GcStart);
			L->Frame.GcMs += Ms;
			if (L->Frame.PostActors != 0 && L->Frame.End == 0)
			{
				L->Frame.GcInTickMs += Ms; // UWorld::Tick collects after the actors
			}
			++L->Frame.Gcs;
			L->GcStart = 0;
		}
	}

	void OnActorSpawned(AActor* Actor)
	{
		FLog* L = ActiveLog.Get();
		if (!L || !Actor)
		{
			return;
		}
		++L->Frame.Spawned;
		const FName Class = Actor->GetClass()->GetFName();
		for (TPair<FName, int32>& Entry : L->FrameSpawns)
		{
			if (Entry.Key == Class)
			{
				++Entry.Value;
				return;
			}
		}
		L->FrameSpawns.Add(TPair<FName, int32>(Class, 1));
	}

	void DeleteOldFiles(const FString& Folder)
	{
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *(Folder / TEXT("perf_*.txt")), true, false);
		Files.Sort(); // the date is in the name: oldest first
		for (int32 I = 0; I + KeepFiles - 1 < Files.Num(); ++I)
		{
			IFileManager::Get().Delete(*(Folder / Files[I]));
		}
	}

	void WriteSummary(FLog& L)
	{
		const double Minutes = Elapsed(L) / 60.0;
		const double Frames = static_cast<double>(FMath::Max<uint64>(L.FrameHist.Total, 1));
		FString T;
		T += FString::Printf(TEXT("\n=== summary: %s, %.1f minutes, at most %d players and %d bots ===\n"), *L.Map, Minutes, L.MaxHumans, L.MaxBots);
		T += FString::Printf(TEXT("server frames   %llu, %.1f per second\n"), L.FrameHist.Total, L.FrameHist.Total / FMath::Max(Elapsed(L), 0.001));
		T += FString::Printf(TEXT("frame gaps ms   average %.2f   p50 %.2f   p95 %.2f   p99 %.2f   p99.9 %.2f   max %.1f   hitches over %.0f ms: %d\n"), L.FrameHist.Average(),
			L.FrameHist.Percentile(0.5), L.FrameHist.Percentile(0.95), L.FrameHist.Percentile(0.99), L.FrameHist.Percentile(0.999), L.FrameHist.Max, HitchMs, L.TotalHitches);
		T += FString::Printf(TEXT("work ms/frame   average %.3f   p50 %.2f   p95 %.2f   p99 %.2f   p99.9 %.2f   max %.1f   (receive %.3f, actors %.3f, send %.3f)\n"),
			L.WorkHist.Average(), L.WorkHist.Percentile(0.5), L.WorkHist.Percentile(0.95), L.WorkHist.Percentile(0.99), L.WorkHist.Percentile(0.999), L.WorkHist.Max,
			L.TotalRecv / Frames, L.TotalActors / Frames, L.TotalSend / Frames);
		FString Parts;
		for (int32 S = 0; S < NumSections; ++S)
		{
			Parts += FString::Printf(TEXT("%s%s %.3f"), Parts.IsEmpty() ? TEXT("") : TEXT(", "), SectionNames[S], L.TotalSection[S] / Frames);
		}
		T += TEXT("of that ms/frame ") + Parts + TEXT("\n");
		T += FString::Printf(TEXT("garbage coll.   %d times, %.1f ms on average, longest %.1f ms\n"), L.TotalGcs, L.TotalGcs > 0 ? L.TotalGcMs / L.TotalGcs : 0.0, L.TotalGcMax);
		T += FString::Printf(TEXT("network         with players: in %.1f KB/s, out %.1f KB/s on average, out at most %.1f KB/s\n"), L.NetIn.Average(), L.NetOut.Average(), L.NetOut.Max);
		T += FString::Printf(TEXT("memory          %.0f MB at the start, %.0f MB at the end, at most %.0f MB\n"), L.MemoryStart, MemoryMB(), L.Memory.Max);
		if (L.WorstHitches.Num() > 0)
		{
			T += TEXT("worst hitches\n");
			for (const FHitch& H : L.WorstHitches)
			{
				T += FString::Printf(TEXT("  %s  %.1f ms: %s\n"), *Clock(H.At), H.Ms, *H.What);
			}
		}
		TArray<FString> Hints;
		if (L.Players.Num() > 0)
		{
			T += TEXT("players\n");
			for (const TPair<FString, FPlayerTotal>& P : L.Players)
			{
				const FPlayerTotal& Pl = P.Value;
				const double SatPercent = Pl.Frames > 0 ? 100.0 * Pl.SaturatedFrames / Pl.Frames : 0.0;
				T += FString::Printf(TEXT("  %-20s %s - %s  ping %.0f (max %.0f)  jitter %.1f  loss in %.1f %% (max %.1f) out %.1f %% (max %.1f)  out %.1f KB/s (max %.1f)  send limit %.1f %%  commands %lld  missing %lld  too fast %lld  longest gap %.0f ms\n"),
					*P.Key.Left(20), *Clock(Pl.FirstSeen), *Clock(Pl.LastSeen), Pl.Ping.Average(), Pl.Ping.Max, Pl.Jitter.Average(), Pl.LossIn.Average(), Pl.LossIn.Max, Pl.LossOut.Average(),
					Pl.LossOut.Max, Pl.OutKB.Average(), Pl.OutKB.Max, SatPercent, Pl.Processed, Pl.Missing, Pl.Rejected, Pl.LongestSilenceMs);
				if (Pl.LossIn.Average() > 1.0 || Pl.LossOut.Average() > 1.0)
				{
					Hints.Add(FString::Printf(TEXT("%s loses packets (in %.1f %%, out %.1f %%): the line or route of this player, not the server"), *P.Key, Pl.LossIn.Average(), Pl.LossOut.Average()));
				}
				if (SatPercent > 2.0)
				{
					Hints.Add(FString::Printf(TEXT("%s: the server reached the send limit in %.1f %% of the frames (updates held back): more rate or less data"), *P.Key, SatPercent));
				}
				if (Pl.Missing > 0)
				{
					Hints.Add(FString::Printf(TEXT("%s: %lld commands never arrived (all copies lost; those moments of movement are gone)"), *P.Key, Pl.Missing));
				}
				if (Pl.Rejected > 50)
				{
					Hints.Add(FString::Printf(TEXT("%s: %lld commands came faster than real time (clock drift or bursts after a stall)"), *P.Key, Pl.Rejected));
				}
			}
		}
		if (L.FrameHist.Percentile(0.99) > 12.0)
		{
			Hints.Add(FString::Printf(TEXT("uneven server frames: 1 %% of the gaps are longer than %.1f ms"), L.FrameHist.Percentile(0.99)));
		}
		if (L.TotalGcMax > 20.0)
		{
			Hints.Add(FString::Printf(TEXT("garbage collection stalls the server up to %.1f ms"), L.TotalGcMax));
		}
		if (MemoryMB() - L.MemoryStart > 200.0)
		{
			Hints.Add(FString::Printf(TEXT("memory grew by %.0f MB during the map"), MemoryMB() - L.MemoryStart));
		}
		T += TEXT("hints\n");
		if (Hints.Num() == 0)
		{
			Hints.Add(TEXT("nothing stands out"));
		}
		for (const FString& H : Hints)
		{
			T += TEXT("  - ") + H + TEXT("\n");
		}
		Append(L, T);
	}

	void Unregister()
	{
		FWorldDelegates::OnWorldTickStart.Remove(TickStartHandle);
		FWorldDelegates::OnWorldPreActorTick.Remove(PreActorHandle);
		FWorldDelegates::OnWorldPostActorTick.Remove(PostActorHandle);
		FWorldDelegates::OnWorldTickEnd.Remove(TickEndHandle);
		FCoreUObjectDelegates::GetPreGarbageCollectDelegate().Remove(PreGcHandle);
		FCoreUObjectDelegates::GetPostGarbageCollect().Remove(PostGcHandle);
		FCoreDelegates::OnPreExit.Remove(PreExitHandle);
	}
}

namespace QLServerLog
{
	void Begin(UWorld* World)
	{
		if (!World || CVarPerfLog.GetValueOnGameThread() == 0)
		{
			return;
		}
		const ENetMode Mode = World->GetNetMode();
		if (!(Mode == NM_DedicatedServer || (Mode == NM_ListenServer && QLDiag::IsServerMode())))
		{
			return; // clients, offline and a player's own host write nothing
		}
		if (ActiveLog)
		{
			End(ActiveLog->World.Get());
		}
		FString Map = World->URL.GetOption(TEXT("bsp="), nullptr);
		if (Map.IsEmpty())
		{
			Map = FPackageName::GetShortName(World->GetOutermost()->GetName());
		}
		const FString Folder = FQLQuakeFS::ProjectBaseDir() / TEXT("logs");
		IFileManager::Get().MakeDirectory(*Folder, true);
		DeleteOldFiles(Folder);

		ActiveLog = MakeUnique<FLog>();
		FLog& L = *ActiveLog;
		L.World = World;
		L.Map = Map;
		L.File = FPaths::ConvertRelativePathToFull(Folder / FString::Printf(TEXT("perf_%s_%s.txt"), *FDateTime::Now().ToString(TEXT("%Y-%m-%d_%H-%M-%S")), *Map));
		L.StartSeconds = FPlatformTime::Seconds();
		L.IntervalStart = L.StartSeconds;
		L.MemoryStart = MemoryMB();

#if UE_BUILD_SHIPPING
		const TCHAR* Build = TEXT("Shipping");
#elif WITH_EDITOR
		const TCHAR* Build = TEXT("Editor");
#else
		const TCHAR* Build = TEXT("Development");
#endif
		const FQLFactory* Factory = FQLFactories::Get().Find(FQLFactories::Get().GetCurrentId());
		const UNetDriver* Driver = World->GetNetDriver();
		FString Head;
		Head += TEXT("ARENA server performance log (sv_perfLog)\n");
		Head += FString::Printf(TEXT("started    %s\n"), *FDateTime::Now().ToString(TEXT("%Y-%m-%d %H:%M:%S")));
		Head += FString::Printf(TEXT("game       net version %d, %s build, %s, %s\n"), QLDiag::NetVersion, Build, Mode == NM_DedicatedServer ? TEXT("dedicated server") : TEXT("server software (-qlserver)"),
			*FPlatformMisc::GetOSVersion());
		Head += FString::Printf(TEXT("machine    %s, %d cores / %d threads, %u GB RAM\n"), *FPlatformMisc::GetCPUBrand().TrimStartAndEnd(), FPlatformMisc::NumberOfCores(),
			FPlatformMisc::NumberOfCoresIncludingHyperthreads(), FPlatformMemory::GetConstants().TotalPhysicalGB);
		Head += FString::Printf(TEXT("map        %s   mode %s (%s)   port %d\n"), *Map, *FQLFactories::Get().GetCurrentId(), Factory ? *FQLFactories::Get().DisplayName(*Factory) : TEXT("-"),
			World->URL.Port);
		Head += FString::Printf(TEXT("settings   NetServerMaxTickRate %d   com_maxfps %s   sv_maxclients %s   bot_count %s   pm_preset %s   sv_maxRewind %s   sv_maxCmdBufferMs %s\n"),
			Driver ? Driver->GetNetServerMaxTickRate() : 0, *CvarText(TEXT("com_maxfps")), *CvarText(TEXT("sv_maxclients")), *CvarText(TEXT("bot_count")),
			*CvarText(TEXT("pm_preset")), *CvarText(TEXT("sv_maxRewind")), *CvarText(TEXT("sv_maxCmdBufferMs")));
		Head += TEXT("\nEvery 10 s: time (map clock), humans, bots, server frames per second, frame gap avg / max (ms, from one frame's start to the next:\n");
		Head += TEXT("the server reads packets once per frame), work per frame avg / max (the world tick) and its parts receive / actors / send (ms),\n");
		Head += TEXT("(garbage collection not in send), then ms per frame for players (their commands) / bots / bot nav / weapons / game,\n");
		Head += TEXT("garbage collections and the longest (ms),\n");
		Head += TEXT("network in / out (KB/s, all players), replicated actors, all actors, memory (MB), hitches (gaps over 25 ms).\n");
		Head += TEXT("Under it one line per player: ping, jitter (ms), packet loss, bandwidth, frames in which the send limit held updates back,\n");
		Head += TEXT("commands per second (128 = full), commands that never arrived, came too fast, and the longest gap between their packets.\n");
		Head += TEXT("Lines with !! are hitches with what that frame did; joins, leaves and the match flow stand in between.\n\n");
		Head += TEXT(" time  hum  bot    fps gap.avg gap.max wrk.avg wrk.max   recv actors   send | players   bots  botnav weapons  game |  gc gc.max |   in KB  out KB  repl actors  mem MB hitch\n");
		Append(L, Head);

		Unregister();
		TickStartHandle = FWorldDelegates::OnWorldTickStart.AddStatic(&OnTickStart);
		PreActorHandle = FWorldDelegates::OnWorldPreActorTick.AddStatic(&OnPreActorTick);
		PostActorHandle = FWorldDelegates::OnWorldPostActorTick.AddStatic(&OnPostActorTick);
		TickEndHandle = FWorldDelegates::OnWorldTickEnd.AddStatic(&OnTickEnd);
		PreGcHandle = FCoreUObjectDelegates::GetPreGarbageCollectDelegate().AddStatic(&OnPreGarbageCollect);
		PostGcHandle = FCoreUObjectDelegates::GetPostGarbageCollect().AddStatic(&OnPostGarbageCollect);
		PreExitHandle = FCoreDelegates::OnPreExit.AddLambda([]() { End(ActiveLog ? ActiveLog->World.Get() : nullptr); });
		L.SpawnHandle = World->AddOnActorSpawnedHandler(FOnActorSpawned::FDelegate::CreateStatic(&OnActorSpawned));
		bActive = true;
		QLDiag::Line(TEXT("QLPERF performance log: ") + L.File);
	}

	void End(UWorld* World)
	{
		if (!ActiveLog || (World && ActiveLog->World.Get() && World != ActiveLog->World.Get()))
		{
			return;
		}
		bActive = false;
		Unregister();
		TUniquePtr<FLog> Finished = MoveTemp(ActiveLog);
		FLog& L = *Finished;
		if (UWorld* LogWorld = L.World.Get())
		{
			LogWorld->RemoveOnActorSpawnedHandler(L.SpawnHandle);
			if (L.bHaveFrame)
			{
				FinishFrame(L, FPlatformTime::Cycles64());
			}
			WriteInterval(L, LogWorld);
		}
		else if (!L.Pending.IsEmpty())
		{
			Append(L, L.Pending);
		}
		WriteSummary(L);
		QLDiag::Line(FString::Printf(TEXT("QLPERF %s: %.1f min, frame gap p99 %.2f ms / max %.1f ms, work p99 %.2f ms, %d hitches -> %s"), *L.Map, Elapsed(L) / 60.0,
			L.FrameHist.Percentile(0.99), L.FrameHist.Max, L.WorkHist.Percentile(0.99), L.TotalHitches, *L.File));
	}

	void Note(const FString& Line)
	{
		FLog* L = ActiveLog.Get();
		if (!L || !bActive)
		{
			return;
		}
		// joins / leaves, the match flow and votes; not the medals, scoreboard lines, chat or spawns
		const bool bWanted = Line.StartsWith(TEXT("QLJOIN")) || Line.StartsWith(TEXT("QLCHAT vote")) || Line.StartsWith(TEXT("QLCHAT admin"))
			|| (Line.StartsWith(TEXT("QLMATCH ")) && !Line.StartsWith(TEXT("QLMATCH medal")) && !Line.StartsWith(TEXT("QLMATCH  ")));
		if (!bWanted)
		{
			return;
		}
		L->Pending += FString::Printf(TEXT("  -- %s  %s\n"), *Clock(Elapsed(*L)), *Line);
		L->FrameNotes.Add(Line);
	}

	void AddTime(ESection Section, uint64 Cycles)
	{
		if (FLog* L = ActiveLog.Get())
		{
			L->Frame.SectionMs[static_cast<int32>(Section)] += CyclesToMs(Cycles);
		}
	}
}
