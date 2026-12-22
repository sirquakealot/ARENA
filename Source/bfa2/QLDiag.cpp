#include "QLDiag.h"

#include "Containers/Queue.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/Runnable.h"
#include "HAL/RunnableThread.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "QLCombatComponent.h"
#include "QLConfig.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLFactories.h"
#include "QLGameState.h"
#include "QLMovementComponent.h"
#include "QLOptions.h"
#include "QLPawn.h"
#include "QLPlayerState.h"
#include "QLQuakeFS.h"
#include "QLQuakeHud.h"
#include "QLServerLog.h"
#include "QMoveSettings.h"
#include "QPmove.h"
#include "UnrealClient.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <windows.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

namespace
{
	TAutoConsoleVariable<FString> CVarServerMap(TEXT("sv_map"), TEXT("campgrounds"),
		TEXT("Server software: the first map (server.cfg; -map=<name> on the command line wins)."));
	TAutoConsoleVariable<FString> CVarServerFactory(TEXT("sv_factory"), TEXT("pqlvamp"),
		TEXT("Server software: the game mode (factory id) of the first map (server.cfg; -factory=<id> wins)."));

	struct FState
	{
		bool bParsed = false;
		bool bServer = false;
		FString LogFile;
		FString CommandDir; // -qlcmddir: every *.cmd file in it is run line by line, then deleted (Linux service)
		double NextCommandScan = 0.0;
		FString Script;
		double ScriptStart = -1.0;
		int32 ScriptDone = 0;
		bool bConsole = false;
		TArray<FString>* Capture = nullptr; // Rcon: every echoed line also goes here
		bool bStartPending = false;
		double StartAt = 0.0;
		double NextStatus = 0.0;
		TQueue<FString, EQueueMode::Mpsc> Typed;
	};

	FState& State()
	{
		static FState S;
		if (!S.bParsed)
		{
			S.bParsed = true;
			S.bServer = FParse::Param(FCommandLine::Get(), TEXT("qlserver"));
			FParse::Value(FCommandLine::Get(), TEXT("qllog="), S.LogFile);
			FParse::Value(FCommandLine::Get(), TEXT("qlcmddir="), S.CommandDir);
			FParse::Value(FCommandLine::Get(), TEXT("qlexec="), S.Script, false);
			if (!S.LogFile.IsEmpty())
			{
				S.LogFile = FPaths::ConvertRelativePathToFull(S.LogFile);
				FFileHelper::SaveStringToFile(FString(), *S.LogFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
			}
		}
		return S;
	}

#if PLATFORM_WINDOWS
	// the server's text console: lines typed there are queued for the game thread
	class FConsoleReader : public FRunnable
	{
	public:
		virtual uint32 Run() override
		{
			const HANDLE In = ::GetStdHandle(STD_INPUT_HANDLE);
			WCHAR Buffer[1024];
			while (In && In != INVALID_HANDLE_VALUE)
			{
				DWORD Read = 0;
				if (!::ReadConsoleW(In, Buffer, 1023, &Read, nullptr) || Read == 0)
				{
					break; // no console (hidden test run)
				}
				Buffer[Read] = 0;
				State().Typed.Enqueue(FString(Buffer).TrimStartAndEnd());
			}
			return 0;
		}
	};
#endif

	void WriteConsole(const FString& Text)
	{
#if PLATFORM_WINDOWS
		if (State().bConsole)
		{
			const HANDLE Out = ::GetStdHandle(STD_OUTPUT_HANDLE);
			if (Out && Out != INVALID_HANDLE_VALUE)
			{
				const FString WithEnd = Text + TEXT("\r\n");
				DWORD Written = 0;
				::WriteConsoleW(Out, *WithEnd, WithEnd.Len(), &Written, nullptr);
			}
		}
#endif
	}

	// Quake color codes (^1 ...) have no place in a text console
	FString Plain(const FString& Text)
	{
		FString Out;
		Out.Reserve(Text.Len());
		for (int32 I = 0; I < Text.Len(); ++I)
		{
			if (Text[I] == TEXT('^') && I + 1 < Text.Len() && FChar::IsAlnum(Text[I + 1]))
			{
				++I;
				continue;
			}
			Out.AppendChar(Text[I]);
		}
		return Out;
	}

	FString CvarText(const TCHAR* Name)
	{
		const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name);
		return Var ? Var->GetString() : FString(TEXT("?"));
	}

	FString CvarList(std::initializer_list<const TCHAR*> Names)
	{
		FString Out;
		for (const TCHAR* Name : Names)
		{
			Out += FString::Printf(TEXT("%s%s %s"), Out.IsEmpty() ? TEXT("") : TEXT("   "), Name, *CvarText(Name));
		}
		return Out;
	}

	const TCHAR* TeamName(EQLTeam Team)
	{
		return Team == EQLTeam::Red ? TEXT("red") : (Team == EQLTeam::Blue ? TEXT("blue") : TEXT("-"));
	}

	// players: Quake Live's "players" (only the player lines: id, name, team)
	void PrintPlayers(UWorld* World, FOutputDevice& Ar)
	{
		const AQLGameState* Game = World ? World->GetGameState<AQLGameState>() : nullptr;
		if (!Game)
		{
			Ar.Log(TEXT("players: no game running"));
			return;
		}
		for (const APlayerState* Player : Game->PlayerArray)
		{
			if (const AQLPlayerState* QL = Cast<AQLPlayerState>(Player))
			{
				Ar.Log(FString::Printf(TEXT("  %-4d %-20s %-5s %s"), QL->GetPlayerId(), *Plain(QL->GetPlayerName()), TeamName(QL->Team), QL->IsABot() ? TEXT("bot") : TEXT("")));
			}
		}
	}

	// Ar: the console that typed it gets the lines too (the game's own console shows them; the server's echoes them)
	void PrintStatus(UWorld* World, FOutputDevice* Ar = nullptr)
	{
		auto Out = [Ar](const FString& Text)
		{
			QLDiag::Line(Text);
			if (Ar)
			{
				Ar->Log(Text);
			}
		};
		const AQLGameState* Game = World ? World->GetGameState<AQLGameState>() : nullptr;
		if (!Game)
		{
			Out(TEXT("status: no game running"));
			return;
		}
		static const TCHAR* const Phases[] = { TEXT("warmup"), TEXT("countdown"), TEXT("playing"), TEXT("intermission") };
		FString Map = World->URL.GetOption(TEXT("bsp="), nullptr);
		if (Map.IsEmpty())
		{
			Map = FPackageName::GetShortName(World->GetOutermost()->GetName());
		}
		Out(FString::Printf(TEXT("map %s   mode %s (%s)   %s   red %d : blue %d   round %d   port %d"), *Map, *Game->GetFactoryName(),
			*FQLFactories::Get().GetCurrentId(), Phases[FMath::Clamp(static_cast<int32>(Game->GetMatchState()), 0, 3)], Game->GetTeamScore(1), Game->GetTeamScore(2),
			Game->GetRoundNumber(), World->URL.Port));
		int32 Count = 0;
		for (const APlayerState* Player : Game->PlayerArray)
		{
			const AQLPlayerState* QL = Cast<AQLPlayerState>(Player);
			if (!QL)
			{
				continue;
			}
			++Count;
			Out(FString::Printf(TEXT("  #%-3d %-20s %-5s %s score %d  frags %d  deaths %d  dmg %d  leech %d  ping %d"), QL->GetPlayerId(), *Plain(QL->GetPlayerName()), TeamName(QL->Team),
				QL->IsABot() ? TEXT("bot  ") : TEXT("human"), FMath::RoundToInt32(QL->GetScore()), QL->Frags, QL->Deaths, QL->DamageGiven, QL->Leeched,
				FMath::RoundToInt32(QL->GetPingInMilliseconds())));
		}
		Out(FString::Printf(TEXT("  %d players"), Count));
	}
}

namespace
{
	void RunAndEcho(APlayerController* Player, const FString& Command, const TCHAR* Indent)
	{
		if (!Player)
		{
			return;
		}
		const FString Result = Player->ConsoleCommand(Command, false);
		TArray<FString> Lines;
		Result.ParseIntoArrayLines(Lines);
		for (const FString& L : Lines)
		{
			QLDiag::Echo(Indent + L);
		}
	}

	// one line typed into the server console (or sent with rcon); false: the server shuts down
	bool RunConsoleLine(UWorld* World, APlayerController* Local, const FString& Typed)
	{
		if (Typed.IsEmpty() || !Local)
		{
			return true;
		}
		if (Typed.Equals(TEXT("quit"), ESearchCase::IgnoreCase) || Typed.Equals(TEXT("exit"), ESearchCase::IgnoreCase))
		{
			QLDiag::Echo(TEXT("server shuts down"));
			FPlatformMisc::RequestExit(false);
			return false;
		}
		if (Typed.Equals(TEXT("status"), ESearchCase::IgnoreCase))
		{
			PrintStatus(World);
			return true;
		}
		if (!Typed.Contains(TEXT(" ")))
		{
			if (const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*Typed))
			{
				QLDiag::Echo(FString::Printf(TEXT("\"%s\" is \"%s\"   %s"), *Typed, *Var->GetString(), Var->GetHelp()));
				return true;
			}
		}
		QLConfig::Exec(Typed, [Local](const FString& C) { RunAndEcho(Local, C, TEXT("")); });
		return true;
	}
}

namespace QLDiag
{
	bool IsServerMode()
	{
		return State().bServer;
	}

	bool IsHiddenHost(const APlayerController* Player)
	{
		return State().bServer && Player && Player->IsLocalController();
	}

	void Echo(const FString& Text)
	{
		FState& S = State();
		const FString Clean = Plain(Text);
		QLServerLog::Note(Clean); // joins, leaves, the match flow: context for the performance log
		if (S.Capture)
		{
			S.Capture->Add(Clean);
		}
		if (!S.LogFile.IsEmpty())
		{
			const FString Stamped = FDateTime::Now().ToString(TEXT("%H:%M:%S")) + TEXT("  ") + Clean + TEXT("\r\n");
			FFileHelper::SaveStringToFile(Stamped, *S.LogFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), FILEWRITE_Append);
		}
		if (S.bConsole)
		{
			WriteConsole(FDateTime::Now().ToString(TEXT("%H:%M:%S")) + TEXT("  ") + Clean);
		}
	}

	void Line(const FString& Text)
	{
		UE_LOG(LogQL, Display, TEXT("%s"), *Text);
		Echo(Text);
	}

	bool HasScript()
	{
		return !State().Script.IsEmpty();
	}

	void TickScript(APlayerController* Player)
	{
		FState& S = State();
		if (S.Script.IsEmpty() || !Player)
		{
			return;
		}
		const double Now = FPlatformTime::Seconds();
		if (S.ScriptStart < 0.0)
		{
			S.ScriptStart = Now;
		}
		TArray<FString> Steps;
		S.Script.ParseIntoArray(Steps, TEXT(";"));
		while (S.ScriptDone < Steps.Num())
		{
			FString When, Command;
			if (!Steps[S.ScriptDone].Split(TEXT(":"), &When, &Command) || Now - S.ScriptStart < FCString::Atod(*When))
			{
				break;
			}
			++S.ScriptDone;
			Command.TrimStartAndEndInline();
			Line(FString::Printf(TEXT("QLEXEC %.1f s: %s"), Now - S.ScriptStart, *Command));
			if (Command.Equals(TEXT("quit"), ESearchCase::IgnoreCase))
			{
				FPlatformMisc::RequestExit(false);
				return;
			}
			// through the Quake config interpreter: cvar values may hold "|" (sv_mapRotation "a|ca b|ca"), which the
			// engine console would take as a command separator; everything else goes on to the console
			QLConfig::Exec(Command, [Player](const FString& C) { RunAndEcho(Player, C, TEXT("   ")); });
			// a cvar alone: its value (the engine prints that only into its own log)
			if (!Command.Contains(TEXT(" ")))
			{
				if (const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*Command))
				{
					Echo(FString::Printf(TEXT("   %s = \"%s\""), *Command, *Var->GetString()));
				}
			}
		}
	}

	void Screenshot(const FString& Name)
	{
		const FString File = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Screenshots") / (Name.IsEmpty() ? FString(TEXT("shot")) : Name) + TEXT(".png"));
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(File), true);
		FScreenshotRequest::RequestScreenshot(File, true, false);
		Line(FString::Printf(TEXT("QLSHOT %s"), *File));
	}

	void Report(UWorld* World)
	{
#if UE_BUILD_SHIPPING
		const TCHAR* Build = TEXT("Shipping");
#elif WITH_EDITOR
		const TCHAR* Build = TEXT("Editor");
#else
		const TCHAR* Build = TEXT("Development");
#endif
		Line(FString::Printf(TEXT("QLREPORT build %s   net version %d   server mode %d   files %s   quake files %s"), Build, NetVersion, IsServerMode() ? 1 : 0,
			*FQLQuakeFS::ProjectBaseDir(), FQLQuakeFS::Get().HasQuakeLiveFiles() ? TEXT("yes") : TEXT("NO")));
		for (const FString& Path : FQLQuakeFS::Get().GetSearchPaths())
		{
			Line(TEXT("QLREPORT   path ") + Path);
		}
		const AQLGameState* Game = World ? World->GetGameState<AQLGameState>() : nullptr;
		FString Map = World ? World->URL.GetOption(TEXT("bsp="), nullptr) : FString();
		if (Map.IsEmpty() && World)
		{
			Map = FPackageName::GetShortName(World->GetOutermost()->GetName());
		}
		static const TCHAR* const NetModes[] = { TEXT("standalone"), TEXT("dedicated"), TEXT("listen"), TEXT("client") };
		Line(FString::Printf(TEXT("QLREPORT map %s   net %s   factory %s (%s)   match state %d   red %d blue %d   round %d"), *Map,
			World ? NetModes[FMath::Clamp(static_cast<int32>(World->GetNetMode()), 0, 3)] : TEXT("-"), *FQLFactories::Get().GetCurrentId(),
			Game ? *Game->GetFactoryName() : TEXT("-"), Game ? static_cast<int32>(Game->GetMatchState()) : -1, Game ? Game->GetTeamScore(1) : 0, Game ? Game->GetTeamScore(2) : 0,
			Game ? Game->GetRoundNumber() : 0));
		Line(TEXT("QLREPORT cvars ") + CvarList({ TEXT("pm_preset"), TEXT("g_gametype"), TEXT("pmove_AirControl"), TEXT("pmove_StrafeAccel"), TEXT("pmove_WishSpeed"),
			TEXT("pmove_AirStopAccel"), TEXT("pmove_RampJump"), TEXT("pmove_JumpTimeDeltaMin"), TEXT("g_vampiricDamage"), TEXT("g_startingHealth"), TEXT("roundlimit"),
			TEXT("dmflags") }));
		// what the local player's movement really runs with (server: the cvars, client: the server's replicated values)
		const APlayerController* Local = World ? World->GetFirstPlayerController() : nullptr;
		const AQLPawn* Own = Local ? Cast<AQLPawn>(Local->GetPawn()) : nullptr;
		if (Own && Own->GetQLMovement())
		{
			const QMove::MoveSettings& M = Own->GetQLMovement()->GetSettings();
			Line(FString::Printf(TEXT("QLREPORT movement %s   air control %g   strafe accel %g   wish speed %g   air stop accel %g   ramp jump %g   jump delta %g   spectator %d"),
				M.AirControl != 0.f ? TEXT("PQL") : TEXT("VQL"), M.AirControl, M.StrafeAccel, M.WishSpeed, M.AirStopAccel, M.RampJump, M.JumpTimeDeltaMin,
				Own->GetQLMovement()->IsSpectator() ? 1 : 0));
			Line(FString::Printf(TEXT("QLREPORT prediction corrections %d   last error %.3f u"), Own->GetQLMovement()->GetCorrections(), Own->GetQLMovement()->GetLastCorrectionError()));
		}
		else
		{
			Line(TEXT("QLREPORT movement: no own pawn"));
		}
		QMove::MoveSettings Replicated;
		if (Game && Game->GetMoveSettings(Replicated))
		{
			Line(FString::Printf(TEXT("QLREPORT game state movement: air control %g   strafe accel %g   wish speed %g"), Replicated.AirControl, Replicated.StrafeAccel,
				Replicated.WishSpeed));
		}
		Line(FString::Printf(TEXT("QLREPORT hud cg_hudFiles \"%s\"   %s"), *CvarText(TEXT("cg_hudFiles")), *FQLQuakeHud::Get().Describe()));
		Line(TEXT("QLREPORT picture ") + CvarList({ TEXT("r_picmip"), TEXT("r_vertexLight"), TEXT("r_bloom"), TEXT("r_quality"), TEXT("r_renderScale"), TEXT("r_antiAlias"),
			TEXT("r_gamma"), TEXT("r_exposure"), TEXT("r_fastSky"), TEXT("r_hdWeaponTextures"), TEXT("r_fullscreen"), TEXT("com_maxfps") }));
		Line(TEXT("QLREPORT engine ") + CvarList({ TEXT("r.ScreenPercentage"), TEXT("sg.ResolutionQuality"), TEXT("r.AntiAliasingMethod"), TEXT("r.MaterialQualityLevel"),
			TEXT("r.MaxAnisotropy"), TEXT("r.BloomQuality"), TEXT("r.Streaming.PoolSize"), TEXT("t.MaxFPS") }));
		if (GEngine && GEngine->GameViewport && GEngine->GameViewport->Viewport)
		{
			const FIntPoint Size = GEngine->GameViewport->Viewport->GetSizeXY();
			Line(FString::Printf(TEXT("QLREPORT viewport %d x %d"), Size.X, Size.Y));
		}
		if (Game)
		{
			for (const APlayerState* Player : Game->PlayerArray)
			{
				const AQLPlayerState* QL = Cast<AQLPlayerState>(Player);
				if (!QL)
				{
					continue;
				}
				const AQLPawn* Pawn = Cast<AQLPawn>(QL->GetPawn());
				Line(FString::Printf(TEXT("QLREPORT   player %-16s team %-4s %s health %d  score %d  frags %d  dmg %d"), *Plain(QL->GetPlayerName()), TeamName(QL->Team),
					QL->IsABot() ? TEXT("bot") : TEXT("human"), Pawn && Pawn->GetCombat() ? Pawn->GetCombat()->GetHealth() : -1, FMath::RoundToInt32(QL->GetScore()),
					QL->Frags, QL->DamageGiven));
			}
		}
		Line(TEXT("QLREPORT end"));
	}

	void StartServer(APlayerController* MenuPlayer)
	{
		FState& S = State();
#if PLATFORM_WINDOWS
		if (!S.bConsole && !FParse::Param(FCommandLine::Get(), TEXT("qlnoconsole")))
		{
			::AllocConsole(); // fails when the process already has one, which is fine
			::SetConsoleTitleW(TEXT("ARENA Server"));
			S.bConsole = true;
			FRunnableThread::Create(new FConsoleReader(), TEXT("QLServerConsole"));
		}
#endif
		Echo(TEXT("ARENA server - 128 tick. Commands: status, map <name> [factory], addbot, bot_count <n>, kick <name>, say <text>, quit; any cvar."));
		// the server's own defaults (user 23.11.: "Projektile und Granaten auf Jumppad standardmaessig aus auf Server"): a
		// player's own game keeps them on; server.cfg can turn them on again (factories do not touch them)
		for (const TCHAR* Off : { TEXT("g_projectileTeleport"), TEXT("g_grenadeJumpPads") })
		{
			if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Off))
			{
				Var->Set(TEXT("0"), ECVF_SetByConsole);
			}
		}
		// server.cfg in baseq3: name, password, slots, bots, first map and mode, rotation, the server's rules
		const FString Config = FQLQuakeFS::ProjectBaseDir() / TEXT("server.cfg");
		if (FPaths::FileExists(Config))
		{
			QLConfig::ExecFile(TEXT("server.cfg"), [MenuPlayer](const FString& Command) { if (MenuPlayer) { MenuPlayer->ConsoleCommand(Command, false); } });
			Echo(TEXT("server.cfg read: ") + Config);
		}
		else
		{
			Echo(TEXT("no server.cfg in ") + FQLQuakeFS::ProjectBaseDir() + TEXT(" (defaults are used)"));
		}
		// nothing is drawn: without a cap the loop would spin one core at thousands of frames a second
		if (IConsoleVariable* MaxFps = IConsoleManager::Get().FindConsoleVariable(TEXT("com_maxfps")); MaxFps && MaxFps->GetInt() <= 0)
		{
			MaxFps->Set(TEXT("256"), ECVF_SetByConsole);
		}
		if (!FQLQuakeFS::Get().HasQuakeLiveFiles())
		{
			Echo(TEXT("!! Quake Live files not found: copy pak00.pk3 into ") + FQLQuakeFS::ProjectBaseDir() + TEXT(" and start the server again."));
		}
		S.bStartPending = true;
		S.StartAt = FPlatformTime::Seconds() + 0.5;
	}

	void TickServer(UWorld* World)
	{
		FState& S = State();
		if (!S.bServer || !World)
		{
			return;
		}
		APlayerController* Local = World->GetFirstPlayerController();
		if (S.bStartPending && Local && FPlatformTime::Seconds() >= S.StartAt)
		{
			S.bStartPending = false;
			FString Map = CVarServerMap.GetValueOnGameThread().TrimStartAndEnd();
			FString Factory = CVarServerFactory.GetValueOnGameThread().TrimStartAndEnd();
			FParse::Value(FCommandLine::Get(), TEXT("map="), Map);
			FParse::Value(FCommandLine::Get(), TEXT("factory="), Factory);
			Echo(FString::Printf(TEXT("starting %s with %s (sv_hostname \"%s\", %s slots%s)"), *Map, *Factory, *CvarText(TEXT("sv_hostname")), *CvarText(TEXT("sv_maxclients")),
				CvarText(TEXT("g_password")).IsEmpty() ? TEXT("") : TEXT(", private")));
			Local->ConsoleCommand(FString::Printf(TEXT("startserver %s %s"), *Map, *Factory), false);
		}
		// command files (arenactl cmd <n> "<line>" on Linux): sorted by name, run, deleted
		if (!S.CommandDir.IsEmpty() && FPlatformTime::Seconds() >= S.NextCommandScan)
		{
			S.NextCommandScan = FPlatformTime::Seconds() + 0.5;
			TArray<FString> Files;
			IFileManager::Get().FindFiles(Files, *(S.CommandDir / TEXT("*.cmd")), true, false);
			Files.Sort();
			for (const FString& File : Files)
			{
				const FString Full = S.CommandDir / File;
				FString Text;
				if (FFileHelper::LoadFileToString(Text, *Full) && IFileManager::Get().Delete(*Full))
				{
					TArray<FString> Lines;
					Text.ParseIntoArrayLines(Lines);
					for (const FString& L : Lines)
					{
						Echo(TEXT("] ") + L.TrimStartAndEnd());
						S.Typed.Enqueue(L.TrimStartAndEnd());
					}
				}
			}
		}
		FString Typed;
		while (S.Typed.Dequeue(Typed))
		{
			if (!RunConsoleLine(World, Local, Typed))
			{
				return;
			}
		}
	}

	void Rcon(UWorld* World, const FString& Command, TArray<FString>& OutLines)
	{
		Echo(TEXT("rcon: ") + Command);
		FState& S = State();
		TArray<FString>* Before = S.Capture;
		S.Capture = &OutLines;
		RunConsoleLine(World, World ? World->GetFirstPlayerController() : nullptr, Command.TrimStartAndEnd());
		S.Capture = Before;
	}
}

namespace
{
	// empty space: nothing to hit, no liquid
	class FFreeSpace : public QMove::ITraceProvider
	{
	public:
		virtual void Trace(QMove::TraceResult& Out, const QMove::Vec3&, const QMove::Vec3& End, const QMove::Vec3&, const QMove::Vec3&) override
		{
			Out = QMove::TraceResult();
			Out.EndPos = End;
		}
		virtual uint32_t PointContents(const QMove::Vec3&) override { return 0; }
	};

	// flying at 400 u/s, holding only forward while the view turns 90 degrees in half a second:
	// how far the flight direction turns with it (Quake Live's air control steers it, without it it barely turns)
	float AirTurn(const QMove::MoveSettings& Settings, float& OutSpeed)
	{
		FFreeSpace Space;
		QMove::PlayerMoveState S;
		S.Origin = QMove::Vec3(0.f, 0.f, 10000.f);
		S.Velocity = QMove::Vec3(400.f, 0.f, 0.f);
		const int32 Ticks = 64;
		for (int32 I = 0; I < Ticks; ++I)
		{
			QMove::UserCmd Cmd;
			Cmd.Sequence = I + 1;
			Cmd.Msec16 = QMove::MsecToCmd(QL::TickMs);
			Cmd.Angles[1] = QMove::AngleToShort(90.f * (I + 1) / Ticks);
			Cmd.ForwardMove = 127;
			QMove::Step(S, Cmd, Settings, Space);
		}
		OutSpeed = FMath::Sqrt(S.Velocity.X * S.Velocity.X + S.Velocity.Y * S.Velocity.Y);
		return FMath::RadiansToDegrees(FMath::Atan2(S.Velocity.Y, S.Velocity.X));
	}

	// testaircontrol: the check above with the values the local player's movement really runs with (on a client the
	// server's), next to the two presets
	FAutoConsoleCommandWithWorld CmdAir(TEXT("testaircontrol"), TEXT("Test: does holding forward and turning steer the flight (air control) with the movement values in use?"),
		FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
		{
			const APlayerController* Local = World ? World->GetFirstPlayerController() : nullptr;
			const AQLPawn* Own = Local ? Cast<AQLPawn>(Local->GetPawn()) : nullptr;
			if (!Own || !Own->GetQLMovement())
			{
				QLDiag::Line(TEXT("QLAIR no own pawn"));
				return;
			}
			QMove::MoveSettings Vql, Pql;
			QMove::ApplyPreset(QMove::Preset::VQL, Vql);
			QMove::ApplyPreset(QMove::Preset::PQL, Pql);
			float SpeedNow = 0.f, SpeedVql = 0.f, SpeedPql = 0.f;
			const float Now = AirTurn(Own->GetQLMovement()->GetSettings(), SpeedNow);
			const float RefVql = AirTurn(Vql, SpeedVql);
			const float RefPql = AirTurn(Pql, SpeedPql);
			QLDiag::Line(FString::Printf(TEXT("QLAIR flight turned %.1f of 90 degrees at %.0f u/s (VQL preset %.1f at %.0f, PQL preset %.1f at %.0f): air control %s"), Now, SpeedNow,
				RefVql, SpeedVql, RefPql, SpeedPql, FMath::Abs(Now - RefPql) < 2.f && Now > RefVql + 20.f ? TEXT("WORKS") : TEXT("OFF")));
		}));

	// testspot x y z yaw pitch [1]: the local player to this spot (Quake units; 1 = standing with the weapon, else flying)
	FAutoConsoleCommandWithWorldAndArgs CmdSpot(TEXT("testspot"), TEXT("Test: testspot x y z yaw pitch [1] puts the local player there (screenshots at a fixed place)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			const APlayerController* Local = World ? World->GetFirstPlayerController() : nullptr;
			AQLPawn* Own = Local ? Cast<AQLPawn>(Local->GetPawn()) : nullptr;
			if (!Own || !Own->GetQLMovement() || Args.Num() < 5)
			{
				return;
			}
			Own->GetQLMovement()->TestSpot(FVector(FCString::Atof(*Args[0]), FCString::Atof(*Args[1]), FCString::Atof(*Args[2])), FCString::Atof(*Args[3]),
				FCString::Atof(*Args[4]), Args.Num() > 5 && FCString::Atoi(*Args[5]) != 0);
		}));

	// testreset <physics|rules|game|video>: the "Standard" button of that options page
	FAutoConsoleCommandWithWorldAndArgs CmdReset(TEXT("testreset"), TEXT("Test: testreset <physics|rules|game|video> = the Standard button of that options page."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld*)
		{
			const FString Name = Args.Num() > 0 ? Args[0].ToLower() : FString();
			QLOptions::ResetPage(Name == TEXT("rules") ? EQLOptionPage::Rules : (Name == TEXT("game") ? EQLOptionPage::Game : (Name == TEXT("video") ? EQLOptionPage::Video : EQLOptionPage::Physics)));
			QLDiag::Line(TEXT("QLRESET page ") + Name);
		}));

	FAutoConsoleCommandWithWorld CmdReport(TEXT("testreport"), TEXT("Test: writes the game's state (files, factory, movement, HUD, picture, players) into the log."),
		FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World) { QLDiag::Report(World); }));

	FAutoConsoleCommandWithWorldAndArgs CmdShot(TEXT("qlshot"), TEXT("qlshot [name]: a screenshot with HUD and menu into Saved/Screenshots/<name>.png (also in the packaged game)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld*) { QLDiag::Screenshot(Args.Num() > 0 ? Args[0] : FString()); }));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice CmdStatus(TEXT("status"), TEXT("The map, the mode, the score and every player with the id (give portalgun <id>, !kick <id>)."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>&, UWorld* World, FOutputDevice& Ar) { PrintStatus(World, &Ar); }));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice CmdPlayers(TEXT("players"), TEXT("Every player with the id, like Quake Live's players (give portalgun <id>, !kick <id>)."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>&, UWorld* World, FOutputDevice& Ar) { PrintPlayers(World, Ar); }));
}
