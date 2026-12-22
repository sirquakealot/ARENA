#include "QLMenuGameMode.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/HUD.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "HAL/IConsoleManager.h"
#include "QLBot.h"
#include "QLBspMap.h"
#include "QLCore.h"
#include "QLDiag.h"
#include "QLFactories.h"
#include "QLPlayerState.h"
#include "QLMapBase.h"
#include "QLMenu.h"
#include "QLQuakeFS.h"
#include "QLTraceProvider.h"

namespace
{
	TAutoConsoleVariable<FString> CVarMenuMap(TEXT("ui_menuMap"), TEXT("campgrounds"),
		TEXT("The Quake map the camera flies through behind the main menu (empty = a dark background)."));
	TAutoConsoleVariable<float> CVarMenuFlightSpeed(TEXT("ui_menuFlightSpeed"), 210.f,
		TEXT("Speed of the camera flight behind the main menu (units per second)."));
	TAutoConsoleVariable<int32> CVarMenuBots(TEXT("ui_menuBots"), 10,
		TEXT("Bots fighting a silent, endless free for all behind the main menu (nightmare skill, random models; 0 = none). From the next time the menu opens."));
	constexpr int32 MenuBotSkill = 5; // nightmare, the strongest

	constexpr double EyeAboveFloor = 64.0;   // Quake units: a little above a player's eyes
	constexpr double MinStep = 128.0;        // waypoints closer than this are merged
	constexpr double MaxStep = 1400.0;       // the farthest the camera flies to the next waypoint
	constexpr double LookAhead = 520.0;      // the camera looks at the point this far ahead on the curve

	QMove::Vec3 ToVec3(const FVector& V)
	{
		return QMove::Vec3(static_cast<float>(V.X), static_cast<float>(V.Y), static_cast<float>(V.Z));
	}

	// free flight between two points (Quake units): a small box, so the camera never grazes a wall
	bool Clear(FQLTraceProvider& Trace, const FVector& A, const FVector& B)
	{
		QMove::TraceResult Result;
		Trace.Trace(Result, ToVec3(A), ToVec3(B), QMove::Vec3(-6.f, -6.f, -6.f), QMove::Vec3(6.f, 6.f, 6.f));
		return !Result.bStartSolid && !Result.bAllSolid && Result.Fraction >= 1.f;
	}

	// Catmull-Rom through P1..P2 (P0 / P3 the neighbours)
	FVector CatmullRom(const FVector& P0, const FVector& P1, const FVector& P2, const FVector& P3, double T)
	{
		const double T2 = T * T;
		const double T3 = T2 * T;
		return 0.5 * ((2.0 * P1) + (-P0 + P2) * T + (2.0 * P0 - 5.0 * P1 + 4.0 * P2 - P3) * T2 + (-P0 + 3.0 * P1 - 3.0 * P2 + P3) * T3);
	}
}

AQLMenuGameMode::AQLMenuGameMode()
{
	// the bots get AQLGameMode's pawns; the menu's own player is a plain controller without a body and without a HUD
	PlayerControllerClass = APlayerController::StaticClass();
	HUDClass = AHUD::StaticClass();
	PrimaryActorTick.bCanEverTick = true;
}

bool AQLMenuGameMode::IsMenuWorld(const UWorld* World)
{
	const AGameModeBase* Mode = World ? World->GetAuthGameMode() : nullptr;
	return Mode && Mode->IsA<AQLMenuGameMode>();
}

void AQLMenuGameMode::InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage)
{
	// not AQLGameMode's: no factory from the URL, no QLMAP line (the menu is no server)
	AGameModeBase::InitGame(MapName, Options, ErrorMessage);
	const FString MenuMap = CVarMenuMap.GetValueOnGameThread().TrimStartAndEnd();
	bMenuBackdrop = GetNetMode() != NM_DedicatedServer && !QLDiag::IsServerMode() && !MenuMap.IsEmpty() && FQLQuakeFS::Get().HasMap(MenuMap);
	bBotGame = bMenuBackdrop && CVarMenuBots.GetValueOnGameThread() > 0;
	if (bBotGame)
	{
		// a free for all whatever the last game was (its items, no teams); that mode comes back when the menu closes
		FactoryBefore = FQLFactories::Get().GetCurrentId();
		bFactorySwitched = FQLFactories::Get().Apply(TEXT("ffa"));
	}
}

void AQLMenuGameMode::BeginPlay()
{
	if (!bBotGame)
	{
		// the server software, no Quake Live files or ui_menuBots 0: no game behind the menu (no match timers)
		AGameModeBase::BeginPlay();
	}
	else
	{
		Super::BeginPlay();
	}
	if (!bMenuBackdrop)
	{
		return;
	}
	const FString MapName = CVarMenuMap.GetValueOnGameThread().TrimStartAndEnd();
	Backdrop = GetWorld()->SpawnActorDeferred<AQLBspMap>(AQLBspMap::StaticClass(), FTransform::Identity);
	Backdrop->SetBspName(MapName);
	Backdrop->FinishSpawning(FTransform::Identity);
	Camera = GetWorld()->SpawnActor<ACameraActor>(FVector::ZeroVector, FRotator::ZeroRotator);
	if (Camera)
	{
		Camera->GetCameraComponent()->SetFieldOfView(95.f);
		Camera->GetCameraComponent()->bConstrainAspectRatio = false;
	}
}

void AQLMenuGameMode::BuildFlight()
{
	bFlightReady = true;
	Runs.Reset();
	// the waypoints (Quake units, at eye height): the spawn points and the items, the open places of an arena
	TArray<FVector> Points;
	for (const FTransform& Spot : Backdrop->GetSpawnTransforms())
	{
		// the spawn transform is the standing box's center (4 u above the origin)
		Points.Add(Spot.GetLocation() / QL::UnitScale + FVector(0.0, 0.0, EyeAboveFloor - 4.0));
	}
	TArray<FQLItemPlacement> Items;
	Backdrop->GetItemPlacements(Items);
	for (const FQLItemPlacement& Item : Items)
	{
		Points.Add(Item.Position + FVector(0.0, 0.0, EyeAboveFloor - QMove::ItemHalfSize));
	}
	TArray<FVector> Waypoints;
	for (const FVector& P : Points)
	{
		if (!Waypoints.ContainsByPredicate([&P](const FVector& W) { return FVector::Dist(W, P) < MinStep; }))
		{
			Waypoints.Add(P);
		}
	}
	if (Waypoints.Num() < 2)
	{
		return;
	}
	FQLTraceProvider Trace;
	Trace.Init(GetWorld(), nullptr);
	Trace.SetWorldOnly();
	// which waypoints see each other (the camera can fly straight from one to the other)
	const int32 N = Waypoints.Num();
	TArray<TArray<int32>> Links;
	Links.SetNum(N);
	for (int32 A = 0; A < N; ++A)
	{
		for (int32 B = A + 1; B < N; ++B)
		{
			if (FVector::Dist(Waypoints[A], Waypoints[B]) < MaxStep && Clear(Trace, Waypoints[A], Waypoints[B]))
			{
				Links[A].Add(B);
				Links[B].Add(A);
			}
		}
	}
	// the tour: always on to the nearest waypoint not seen yet, over the ones already flown past when none is in sight
	// (shortest way through the links); a cut only where the map is really apart, and at the end back to the start
	TArray<bool> Visited;
	Visited.Init(false, N);
	TArray<TArray<FVector>> Stretches;
	int32 Current = 0;
	Visited[0] = true;
	Stretches.AddDefaulted_GetRef().Add(Waypoints[0]);
	auto WayTo = [&](int32 From, TFunctionRef<bool(int32)> IsGoal, TArray<int32>& OutPath)
	{
		// Dijkstra over the links (N is small)
		TArray<double> Cost;
		Cost.Init(TNumericLimits<double>::Max(), N);
		TArray<int32> Prev;
		Prev.Init(INDEX_NONE, N);
		TArray<bool> Done;
		Done.Init(false, N);
		Cost[From] = 0.0;
		for (;;)
		{
			int32 U = INDEX_NONE;
			for (int32 I = 0; I < N; ++I)
			{
				if (!Done[I] && Cost[I] < TNumericLimits<double>::Max() && (U == INDEX_NONE || Cost[I] < Cost[U]))
				{
					U = I;
				}
			}
			if (U == INDEX_NONE)
			{
				return false;
			}
			Done[U] = true;
			if (U != From && IsGoal(U))
			{
				OutPath.Reset();
				for (int32 V = U; V != From; V = Prev[V])
				{
					OutPath.Insert(V, 0);
				}
				return true;
			}
			for (const int32 V : Links[U])
			{
				const double C = Cost[U] + FVector::Dist(Waypoints[U], Waypoints[V]);
				if (C < Cost[V])
				{
					Cost[V] = C;
					Prev[V] = U;
				}
			}
		}
	};
	TArray<int32> Path;
	for (;;)
	{
		if (WayTo(Current, [&Visited](int32 I) { return !Visited[I]; }, Path))
		{
			for (const int32 V : Path)
			{
				Stretches.Last().Add(Waypoints[V]);
				Visited[V] = true;
			}
			Current = Path.Last();
			continue;
		}
		// nothing new reachable from here: a cut to the nearest waypoint left (a part of the map apart from the rest)
		int32 Next = INDEX_NONE;
		double Nearest = TNumericLimits<double>::Max();
		for (int32 I = 0; I < N; ++I)
		{
			const double D = FVector::Dist(Waypoints[Current], Waypoints[I]);
			if (!Visited[I] && D < Nearest)
			{
				Nearest = D;
				Next = I;
			}
		}
		if (Next == INDEX_NONE)
		{
			break; // every waypoint visited
		}
		Visited[Next] = true;
		Stretches.AddDefaulted_GetRef().Add(Waypoints[Next]);
		Current = Next;
	}
	// back to the start, so the flight goes round without a cut when the map allows it
	if (Stretches.Num() == 1 && WayTo(Current, [](int32 I) { return I == 0; }, Path))
	{
		for (const int32 V : Path)
		{
			Stretches.Last().Add(Waypoints[V]);
		}
	}
	// each stretch as a smooth curve (a piece that would touch a wall stays straight), measured by its length
	for (const TArray<FVector>& Stretch : Stretches)
	{
		if (Stretch.Num() < 2)
		{
			continue;
		}
		FFlightRun& Run = Runs.AddDefaulted_GetRef();
		for (int32 S = 0; S + 1 < Stretch.Num(); ++S)
		{
			const FVector& P0 = Stretch[FMath::Max(S - 1, 0)];
			const FVector& P1 = Stretch[S];
			const FVector& P2 = Stretch[S + 1];
			const FVector& P3 = Stretch[FMath::Min(S + 2, Stretch.Num() - 1)];
			constexpr int32 Steps = 16;
			TArray<FVector> Piece;
			bool bCurveClear = true;
			for (int32 K = 0; K < Steps; ++K)
			{
				Piece.Add(CatmullRom(P0, P1, P2, P3, static_cast<double>(K) / Steps));
				if (K > 0 && !Clear(Trace, Piece[K - 1], Piece[K]))
				{
					bCurveClear = false;
				}
			}
			if (!bCurveClear || !Clear(Trace, Piece.Last(), P2))
			{
				Piece.Reset();
				for (int32 K = 0; K < Steps; ++K)
				{
					Piece.Add(FMath::Lerp(P1, P2, static_cast<double>(K) / Steps));
				}
			}
			Run.Points.Append(Piece);
		}
		Run.Points.Add(Stretch.Last());
		for (FVector& P : Run.Points)
		{
			P *= QL::UnitScale; // to UE space (the map lies at the origin)
		}
		Run.Distance.SetNum(Run.Points.Num());
		Run.Distance[0] = 0.0;
		for (int32 I = 1; I < Run.Points.Num(); ++I)
		{
			Run.Distance[I] = Run.Distance[I - 1] + FVector::Dist(Run.Points[I - 1], Run.Points[I]);
		}
	}
	// only the longest stretch (the short ones are left out): it starts over at its end
	Runs.Sort([](const FFlightRun& A, const FFlightRun& B) { return A.Distance.Last() > B.Distance.Last(); });
	const int32 StretchesFound = Runs.Num();
	if (Runs.Num() > 1)
	{
		Runs.SetNum(1);
	}
	RunIndex = 0;
	RunDistance = 0.0;
	bSnapView = true;
	UE_LOG(LogQL, Display, TEXT("Menu camera flight: %d waypoints, %d stretches, only the longest flown: %.0f u"), Waypoints.Num(), StretchesFound,
		Runs.Num() > 0 ? Runs[0].Distance.Last() / QL::UnitScale : 0.0);
}

FVector AQLMenuGameMode::SampleRun(const FFlightRun& Run, double At) const
{
	At = FMath::Clamp(At, 0.0, Run.Distance.Last());
	int32 Lo = 0;
	int32 Hi = Run.Distance.Num() - 1;
	while (Hi - Lo > 1)
	{
		const int32 Mid = (Lo + Hi) / 2;
		(Run.Distance[Mid] <= At ? Lo : Hi) = Mid;
	}
	const double Span = Run.Distance[Hi] - Run.Distance[Lo];
	return FMath::Lerp(Run.Points[Lo], Run.Points[Hi], Span > 0.0 ? (At - Run.Distance[Lo]) / Span : 0.0);
}

void AQLMenuGameMode::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	// the mode of the game before the menu again (the next map without a factory plays it, as before)
	if (bFactorySwitched)
	{
		bFactorySwitched = false;
		FQLFactories::Get().Restore(FactoryBefore);
	}
	Super::EndPlay(EndPlayReason);
}

void AQLMenuGameMode::AddMenuBot()
{
	if (MenuModels.Num() == 0)
	{
		// every player model in the Quake files (a folder with a lower.md3), in a random order
		for (const FString& Path : FQLQuakeFS::Get().List(TEXT("models/players"), TEXT("/lower.md3")))
		{
			TArray<FString> Parts;
			Path.ParseIntoArray(Parts, TEXT("/"));
			if (Parts.Num() == 4)
			{
				MenuModels.AddUnique(Parts[2].ToLower());
			}
		}
		for (int32 I = MenuModels.Num() - 1; I > 0; --I)
		{
			MenuModels.Swap(I, FMath::RandRange(0, I));
		}
	}
	AQLBotController* Bot = AddBot(MenuBotSkill, FString());
	AQLPlayerState* State = Bot ? Bot->GetPlayerState<AQLPlayerState>() : nullptr;
	if (State && MenuModels.Num() > 0)
	{
		State->Model = MenuModels[MenuBotsAdded % MenuModels.Num()];
	}
	++MenuBotsAdded;
}

void AQLMenuGameMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	// the packaged game's scripted test runs and the server software start from this level
	QLDiag::TickScript(GetWorld()->GetFirstPlayerController());
	QLDiag::TickServer(GetWorld());
	if (!Backdrop || !Camera || !Backdrop->IsLoaded())
	{
		return;
	}
	// the bots join one after the other once the map stands (spawn points, items)
	const double Now = GetWorld()->GetTimeSeconds();
	if (bBotGame && MenuBotsAdded < FMath::Clamp(CVarMenuBots.GetValueOnGameThread(), 0, 16) && Now >= NextMenuBot)
	{
		NextMenuBot = Now + 0.2;
		AddMenuBot();
	}
	// the local player logs in before BeginPlay made the camera: look through it from the first tick on
	if (APlayerController* PC = GetWorld()->GetFirstPlayerController())
	{
		if (PC->GetViewTarget() != Camera)
		{
			PC->SetViewTarget(Camera);
		}
	}
	if (!bFlightReady)
	{
		BuildFlight();
	}
	if (Runs.Num() == 0)
	{
		return;
	}
	const FFlightRun* Run = &Runs[RunIndex];
	RunDistance += FMath::Clamp(static_cast<double>(DeltaSeconds), 0.0, 0.1) * CVarMenuFlightSpeed.GetValueOnGameThread() * QL::UnitScale;
	if (RunDistance >= Run->Distance.Last())
	{
		// the end of the stretch: it starts over
		RunIndex = (RunIndex + 1) % Runs.Num();
		Run = &Runs[RunIndex];
		RunDistance = 0.0;
		bSnapView = true;
	}
	const FVector Position = SampleRun(*Run, RunDistance);
	FVector Ahead = SampleRun(*Run, RunDistance + LookAhead * QL::UnitScale);
	if (FVector::DistSquared(Ahead, Position) < 1.0)
	{
		Ahead = Position + Camera->GetActorForwardVector();
	}
	FRotator Wanted = (Ahead - Position).Rotation();
	Wanted.Pitch = FMath::Clamp(Wanted.Pitch, -20.0, 15.0);
	Wanted.Roll = 0.0;
	const FRotator View = bSnapView ? Wanted : FMath::RInterpTo(Camera->GetActorRotation(), Wanted, DeltaSeconds, 1.3f);
	bSnapView = false;
	Camera->SetActorLocationAndRotation(Position, View);
}

void AQLMenuGameMode::HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer)
{
	// the menu's player only watches: no body, and not one of the players of the bots' game
	if (NewPlayer && NewPlayer->PlayerState)
	{
		NewPlayer->PlayerState->SetIsOnlyASpectator(true);
		if (GameState)
		{
			GameState->RemovePlayerState(NewPlayer->PlayerState);
		}
	}
}

void AQLMenuGameMode::Logout(AController* Exiting)
{
	AGameModeBase::Logout(Exiting); // not AQLGameMode's: nobody left a game
}

void AQLMenuGameMode::PostLogin(APlayerController* NewPlayer)
{
	AGameModeBase::PostLogin(NewPlayer); // not AQLGameMode's: the menu's player joins no game
	if (NewPlayer && NewPlayer->IsLocalController())
	{
		if (QLDiag::IsServerMode())
		{
			// the server software: no menu, straight to the first map (server.cfg, -map= / -factory=)
			QLDiag::StartServer(NewPlayer);
			return;
		}
		QLMenu::OpenFrontEnd(NewPlayer);
	}
}
