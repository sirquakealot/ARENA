#include "QLGameMode.h"

#include "EngineUtils.h"
#include "GameFramework/GameSession.h"
#include "GameFramework/PlayerStart.h"
#include "GameFramework/PlayerState.h"
#include "HAL/IConsoleManager.h"
#include "QLBot.h"
#include "QLCombatComponent.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLDiag.h"
#include "QLMapDownload.h"
#include "QLGameState.h"
#include "QLHUD.h"
#include "QLMovementComponent.h"
#include "QLPawn.h"
#include "QLMapBase.h"
#include "QLFactories.h"
#include "QLFlag.h"
#include "QLItems.h"
#include "Kismet/GameplayStatics.h"
#include "QLPlayerController.h"
#include "QLPlayerState.h"
#include "QLChat.h"
#include "QLBspMap.h"
#include "QLQuakeSounds.h"
#include "QLConfig.h"
#include "QLQuakeFS.h"
#include "QLServerLog.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "TimerManager.h"

namespace
{
	const FName InitialSpawnTag(TEXT("Initial"));
	// CTF team spawns [red, blue][respawn, match start]
	const FName TeamSpawnTags[2][2] = { { FName(TEXT("RedSpawn")), FName(TEXT("RedStart")) }, { FName(TEXT("BlueSpawn")), FName(TEXT("BlueStart")) } };
	bool IsTeamSpawnTag(FName Tag)
	{
		return Tag == TeamSpawnTags[0][0] || Tag == TeamSpawnTags[0][1] || Tag == TeamSpawnTags[1][0] || Tag == TeamSpawnTags[1][1];
	}
	// Quake III CTF scoring
	constexpr float CaptureBonus = 5.f;
	constexpr float ReturnBonus = 1.f;
	constexpr float CarrierFragBonus = 2.f;
	constexpr float DefenseBonus = 1.f;
	constexpr float ReturnAssistBonus = 1.f;
	constexpr float CarrierFragAssistBonus = 2.f;
	constexpr double AssistSeconds = 10.0;
	constexpr double DefenseRadius = 1000.0; // Quake units around the own flag or carrier

	FString Obituary(const FString& Victim, const FString& Killer, EQLDeathCause Cause, bool bSelf)
	{
		if (bSelf)
		{
			switch (Cause)
			{
			case EQLDeathCause::Grenade:
			case EQLDeathCause::GrenadeSplash: return Victim + TEXT(" tripped on their own grenade");
			case EQLDeathCause::Rocket:
			case EQLDeathCause::RocketSplash: return Victim + TEXT(" blew up");
			case EQLDeathCause::Plasma:
			case EQLDeathCause::PlasmaSplash: return Victim + TEXT(" melted");
			default: return Victim + TEXT(" suicides");
			}
		}
		if (Killer.IsEmpty())
		{
			switch (Cause)
			{
			case EQLDeathCause::Falling: return Victim + TEXT(" cratered");
			case EQLDeathCause::Lava: return Victim + TEXT(" does a back flip into the lava");
			case EQLDeathCause::Slime: return Victim + TEXT(" melted");
			case EQLDeathCause::Void: return Victim + TEXT(" was in the wrong place");
			default: return Victim + TEXT(" died");
			}
		}
		switch (Cause)
		{
		case EQLDeathCause::Gauntlet: return Victim + TEXT(" was pummeled by ") + Killer;
		case EQLDeathCause::Machinegun: return Victim + TEXT(" was machinegunned by ") + Killer;
		case EQLDeathCause::Shotgun: return Victim + TEXT(" was gunned down by ") + Killer;
		case EQLDeathCause::Grenade: return Victim + TEXT(" ate ") + Killer + TEXT("'s grenade");
		case EQLDeathCause::GrenadeSplash: return Victim + TEXT(" was shredded by ") + Killer + TEXT("'s shrapnel");
		case EQLDeathCause::Rocket: return Victim + TEXT(" ate ") + Killer + TEXT("'s rocket");
		case EQLDeathCause::RocketSplash: return Victim + TEXT(" almost dodged ") + Killer + TEXT("'s rocket");
		case EQLDeathCause::Lightning: return Victim + TEXT(" was electrocuted by ") + Killer;
		case EQLDeathCause::Railgun: return Victim + TEXT(" was railed by ") + Killer;
		case EQLDeathCause::Plasma:
		case EQLDeathCause::PlasmaSplash: return Victim + TEXT(" was melted by ") + Killer + TEXT("'s plasmagun");
		case EQLDeathCause::Telefrag: return Victim + TEXT(" tried to invade ") + Killer + TEXT("'s personal space");
		case EQLDeathCause::Falling: return Victim + TEXT(" was knocked to their death by ") + Killer;
		case EQLDeathCause::Lava: return Victim + TEXT(" was pushed into the lava by ") + Killer;
		case EQLDeathCause::Slime: return Victim + TEXT(" was pushed into the slime by ") + Killer;
		case EQLDeathCause::Void: return Victim + TEXT(" was knocked into the void by ") + Killer;
		default: return Victim + TEXT(" was killed by ") + Killer;
		}
	}
}

AQLGameMode::AQLGameMode()
{
	DefaultPawnClass = AQLPawn::StaticClass();
	PlayerControllerClass = AQLPlayerController::StaticClass();
	HUDClass = AQLHUD::StaticClass();
	GameStateClass = AQLGameState::StaticClass();
	PlayerStateClass = AQLPlayerState::StaticClass();
}

void AQLGameMode::InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage)
{
	// "?factory=<id>" (map <map> <factory id>, or the server's start URL): its cvars before anything spawns
	const FString Factory = UGameplayStatics::ParseOption(Options, TEXT("factory"));
	if (!Factory.IsEmpty())
	{
		FQLFactories::Get().Apply(Factory);
	}
	Super::InitGame(MapName, Options, ErrorMessage);
	{
		const FString Bsp = UGameplayStatics::ParseOption(Options, TEXT("bsp"));
		QLDiag::Line(FString::Printf(TEXT("QLMAP %s   factory %s   air control %s"), Bsp.IsEmpty() ? *MapName : *Bsp, *FQLFactories::Get().GetCurrentId(),
			IConsoleManager::Get().FindConsoleVariable(TEXT("pmove_AirControl")) && IConsoleManager::Get().FindConsoleVariable(TEXT("pmove_AirControl"))->GetFloat() != 0.f ? TEXT("on") : TEXT("off")));
	}
}

void AQLGameMode::BeginPlay()
{
	Super::BeginPlay();
	if (AQLGameState* QLState = GetGameState<AQLGameState>())
	{
		const FQLFactory* Factory = FQLFactories::Get().Find(FQLFactories::Get().GetCurrentId());
		QLState->SetFactoryName(Factory ? FQLFactories::Get().DisplayName(*Factory) : FString(TEXT("Free For All")));
	}
	GetWorldTimerManager().SetTimer(PingTimer, this, &AQLGameMode::CheckPings, 1.f, true);
	QLServerLog::Begin(GetWorld()); // sv_perfLog: only the server software and dedicated servers
	GetWorldTimerManager().SetTimer(MatchTimer, this, &AQLGameMode::UpdateMatch, 0.05f, true);
	if (GetNetMode() == NM_ListenServer || GetNetMode() == NM_DedicatedServer)
	{
		// players without the current map fetch it from here (TCP on the game's port number)
		QLMapDownload::StartServer(GetWorld()->URL.Port);
	}
}

void AQLGameMode::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	QLServerLog::End(GetWorld());
	Super::EndPlay(EndPlayReason);
}

void AQLGameMode::PreLogin(const FString& Options, const FString& Address, const FUniqueNetIdRepl& UniqueId, FString& ErrorMessage)
{
	Super::PreLogin(Options, Address, UniqueId, ErrorMessage);
	const IConsoleVariable* Max = IConsoleManager::Get().FindConsoleVariable(TEXT("sv_maxclients"));
	int32 Humans = 0;
	for (const APlayerState* Player : GameState ? GameState->PlayerArray : TArray<TObjectPtr<APlayerState>>())
	{
		Humans += Player && !Player->IsABot() ? 1 : 0;
	}
	if (ErrorMessage.IsEmpty() && Max && Humans >= Max->GetInt())
	{
		ErrorMessage = TEXT("Server is full");
	}
	// another version of the game would predict with other data: turn it away with a clear reason
	if (ErrorMessage.IsEmpty() && FCString::Atoi(*UGameplayStatics::ParseOption(Options, TEXT("ver"))) != QLDiag::NetVersion)
	{
		const FString Theirs = UGameplayStatics::ParseOption(Options, TEXT("ver"));
		ErrorMessage = FString::Printf(TEXT("Different game version (server %d, you %s): server and players need the same release"), QLDiag::NetVersion,
			Theirs.IsEmpty() ? TEXT("older") : *Theirs);
		QLDiag::Line(FString::Printf(TEXT("QLJOIN refused %s: version %s, server %d"), *Address, Theirs.IsEmpty() ? TEXT("older") : *Theirs, QLDiag::NetVersion));
	}
	// g_password: a private server (the joining player's "password", sent as ?password= with the connect URL)
	const IConsoleVariable* Password = IConsoleManager::Get().FindConsoleVariable(TEXT("g_password"));
	if (ErrorMessage.IsEmpty() && Password && !Password->GetString().IsEmpty()
		&& UGameplayStatics::ParseOption(Options, TEXT("password")) != Password->GetString())
	{
		ErrorMessage = TEXT("Invalid password");
	}
}

void AQLGameMode::PostLogin(APlayerController* NewPlayer)
{
	Super::PostLogin(NewPlayer);
	if (AQLPlayerState* State = NewPlayer ? NewPlayer->GetPlayerState<AQLPlayerState>() : nullptr)
	{
		State->JoinTime = GetWorld()->GetTimeSeconds();
		if (!QLDiag::IsHiddenHost(NewPlayer))
		{
			QLDiag::Line(FString::Printf(TEXT("QLJOIN %s connected (%s)"), *State->GetPlayerName(), NewPlayer->GetNetConnection() ? *NewPlayer->GetNetConnection()->LowLevelGetRemoteAddress(true) : TEXT("local")));
		}
	}
}

bool AQLGameMode::IsSpotFree(const FVector& Location, const AActor* Ignore) const
{
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		if (*It == Ignore || It->GetQLMovement()->GetMoveState().Type != QMove::PmType::Normal)
		{
			continue;
		}
		if (FVector::Dist2D(It->GetActorLocation(), Location) < 64.0 * QL::UnitScale
			&& FMath::Abs(It->GetActorLocation().Z - Location.Z) < 96.0 * QL::UnitScale)
		{
			return false;
		}
	}
	return true;
}

void AQLGameMode::EnsureSpawnPoints()
{
	if (TActorIterator<APlayerStart>(GetWorld()))
	{
		return; // the map has player starts
	}
	// a map without player starts: use the spawn points of the (first) map built by code
	if (TActorIterator<AQLMapBase> It(GetWorld()); It)
	{
		const TArray<FTransform> Spots = It->GetSpawnTransforms();
		for (int32 I = 0; I < Spots.Num(); ++I)
		{
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			if (APlayerStart* Start = GetWorld()->SpawnActor<APlayerStart>(APlayerStart::StaticClass(), Spots[I], Params))
			{
				Start->PlayerStartTag = I == 0 ? InitialSpawnTag : NAME_None;
			}
		}
		// CTF: the team spawns, tagged (only used for their team in CTF)
		for (int32 T = 0; T < 2; ++T)
		{
			for (int32 bStart = 0; bStart < 2; ++bStart)
			{
				for (const FTransform& Spot : It->GetTeamSpawnTransforms(T == 0 ? EQLTeam::Red : EQLTeam::Blue, bStart == 1))
				{
					FActorSpawnParameters Params;
					Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
					if (APlayerStart* Start = GetWorld()->SpawnActor<APlayerStart>(APlayerStart::StaticClass(), Spot, Params))
					{
						Start->PlayerStartTag = TeamSpawnTags[T][bStart];
					}
				}
			}
		}
	}
}

APlayerStart* AQLGameMode::SelectSpawnPoint(const FVector* DiedAt, const AActor* Ignore, uint8 Team)
{
	EnsureSpawnPoints();
	TArray<APlayerStart*> All;
	TArray<APlayerStart*> TeamStarts[2]; // respawn, match start
	const bool bTeamSpawns = IsCaptureTheFlag() && (Team == 1 || Team == 2);
	for (TActorIterator<APlayerStart> It(GetWorld()); It; ++It)
	{
		const FName Tag = It->PlayerStartTag;
		if (!IsTeamSpawnTag(Tag))
		{
			All.Add(*It);
		}
		else if (bTeamSpawns)
		{
			for (int32 bStart = 0; bStart < 2; ++bStart)
			{
				if (Tag == TeamSpawnTags[Team - 1][bStart])
				{
					TeamStarts[bStart].Add(*It);
				}
			}
		}
	}
	// CTF: a random free spot of the team (Quake III); the start spots for the first spawn and the match start
	const int32 Wanted = (!DiedAt || bMatchStartSpawns) ? 1 : 0;
	TArray<APlayerStart*>& Own = TeamStarts[Wanted].Num() > 0 ? TeamStarts[Wanted] : TeamStarts[1 - Wanted];
	if (Own.Num() > 0)
	{
		TArray<APlayerStart*> FreeOwn;
		for (APlayerStart* Start : Own)
		{
			if (IsSpotFree(Start->GetActorLocation(), Ignore))
			{
				FreeOwn.Add(Start);
			}
		}
		return FreeOwn.Num() > 0 ? FreeOwn[FMath::RandRange(0, FreeOwn.Num() - 1)] : Own[FMath::RandRange(0, Own.Num() - 1)];
	}
	if (All.Num() == 0)
	{
		return nullptr;
	}
	if (!DiedAt)
	{
		// first spawn: a free initial spot if the map has one
		for (APlayerStart* Start : All)
		{
			if (Start->PlayerStartTag == InitialSpawnTag && IsSpotFree(Start->GetActorLocation(), Ignore))
			{
				return Start;
			}
		}
	}
	// the half of the spawn points furthest from where the player died (section 21)
	if (DiedAt)
	{
		const FVector From = *DiedAt;
		All.Sort([&From](const APlayerStart& A, const APlayerStart& B)
		{
			return FVector::DistSquared(A.GetActorLocation(), From) > FVector::DistSquared(B.GetActorLocation(), From);
		});
	}
	const int32 Half = DiedAt ? FMath::Max(1, (All.Num() + 1) / 2) : All.Num();
	TArray<APlayerStart*> Free;
	for (int32 I = 0; I < Half; ++I)
	{
		if (IsSpotFree(All[I]->GetActorLocation(), Ignore))
		{
			Free.Add(All[I]);
		}
	}
	if (Free.Num() == 0)
	{
		for (APlayerStart* Start : All)
		{
			if (IsSpotFree(Start->GetActorLocation(), Ignore))
			{
				Free.Add(Start);
			}
		}
	}
	if (Free.Num() > 0)
	{
		return Free[FMath::RandRange(0, Free.Num() - 1)];
	}
	return All[FMath::RandRange(0, Half - 1)]; // everything blocked: telefrag
}

AActor* AQLGameMode::ChoosePlayerStart_Implementation(AController* Player)
{
	const AQLPlayerState* State = Player ? Player->GetPlayerState<AQLPlayerState>() : nullptr;
	return SelectSpawnPoint(nullptr, Player ? Player->GetPawn() : nullptr, State ? static_cast<uint8>(State->Team) : 0);
}

void AQLGameMode::RespawnPlayer(AQLPawn* Pawn)
{
	// spectators (queue, sv_maxPing) come back only through the queue or "join"
	if (Pawn && AllowsRespawn() && !Pawn->GetQLMovement()->IsSpectator())
	{
		DoRespawn(Pawn);
	}
}

void AQLGameMode::DoRespawn(AQLPawn* Pawn)
{
	if (!Pawn)
	{
		return;
	}
	if (Pawn->IsDummy())
	{
		Pawn->SpawnAt(Pawn->GetDummyHome(), Pawn->GetDummyYaw());
	}
	else
	{
		const FVector DiedAt = Pawn->GetActorLocation();
		const APlayerStart* Start = SelectSpawnPoint(&DiedAt, Pawn, static_cast<uint8>(Pawn->GetTeam()));
		if (!Start)
		{
			return;
		}
		Pawn->SpawnAt(Start->GetActorLocation(), Start->GetActorRotation().Yaw);
	}
	const QMove::Vec3& Origin = Pawn->GetQLMovement()->GetMoveState().Origin;
	QL_ECHO_LOG(TEXT("QLSPAWN %s respawned at (%.0f %.0f %.0f) yaw %.0f"), *Pawn->GetDisplayName(), Origin.X, Origin.Y, Origin.Z, Pawn->GetQLMovement()->GetMoveState().ViewYaw);
	Pawn->GetCombat()->ServerTelefragOthers();
}

bool AQLGameMode::FindTeleportDestination(AQLPawn* Pawn, FVector& OutBoxCenter, float& OutYaw)
{
	const FVector From = Pawn->GetActorLocation();
	const APlayerStart* Start = SelectSpawnPoint(&From, Pawn);
	if (!Start)
	{
		return false;
	}
	OutBoxCenter = Start->GetActorLocation();
	OutYaw = Start->GetActorRotation().Yaw;
	return true;
}

void AQLGameMode::OnPlayerKilled(AQLPawn* Victim, AQLPawn* Attacker, EQLDeathCause Cause)
{
	if (!Victim)
	{
		return;
	}
	// race: a death (lava, a fall, kill) ends the run
	if (AQLPlayerState* Racer = StateOf(Victim))
	{
		Racer->RaceStart = 0.0;
		Racer->RaceNext = 0;
	}
	const bool bSelf = Attacker == Victim || (!Attacker && Cause == EQLDeathCause::Suicide);
	const AQLGameState* QLState = GetGameState<AQLGameState>();
	const bool bPlaying = QLState && QLState->GetMatchState() == EQLMatchState::Playing;
	if (AQLPlayerState* VictimState = StateOf(Victim))
	{
		++VictimState->Deaths;
	}
	// bots: memory, taunts
	if (AQLBotController* Bot = Cast<AQLBotController>(Victim->GetController()))
	{
		Bot->OnDied(Attacker);
	}
	if (AQLBotController* Bot = Attacker && Attacker != Victim ? Cast<AQLBotController>(Attacker->GetController()) : nullptr)
	{
		Bot->OnKilledSomeone(Victim);
	}
	// frags (section 6): +1 for the killer, -1 for suicides and deaths by the world (Battle Royale counts rounds);
	// the score moves with them (plus the damage points, OnDamage)
	const bool bTeamKill = Attacker && Attacker != Victim && Attacker->IsTeammate(Victim);
	if (bTeamKill)
	{
		// a teammate: -1 for the killer, no kill, no medal (Quake III)
		if (AQLPlayerState* State = StateOf(Attacker))
		{
			State->SetScore(State->GetScore() - 1.f);
			--State->Frags;
		}
	}
	else if (Attacker && Attacker != Victim)
	{
		if (AQLPlayerState* State = StateOf(Attacker))
		{
			if (!bBattleRoyale || !bPlaying)
			{
				State->SetScore(State->GetScore() + 1.f);
				++State->Frags;
			}
			++State->Kills;
			// medals (section 33)
			const double Now = GetWorld()->GetTimeSeconds();
			if (Now - State->LastKillTime <= 2.0)
			{
				AwardMedal(State, EQLMedal::Excellent, EQLAnnounce::Excellent);
			}
			State->LastKillTime = Now;
			if (Cause == EQLDeathCause::Gauntlet)
			{
				AwardMedal(State, EQLMedal::Humiliation, EQLAnnounce::Humiliation);
			}
			if (bPlaying && !bFirstFrag)
			{
				bFirstFrag = true;
				AwardMedal(State, EQLMedal::FirstFrag, EQLAnnounce::FirstFrag);
			}
		}
	}
	else if (AQLPlayerState* State = StateOf(Victim); State && !(bBattleRoyale && bPlaying))
	{
		State->SetScore(State->GetScore() - 1.f);
		--State->Frags;
	}
	if (IsCaptureTheFlag())
	{
		HandleFlagKill(Victim, bTeamKill || bSelf ? nullptr : Attacker);
	}
	const FString Text = Obituary(Victim->GetDisplayName(), (Attacker && !bSelf) ? Attacker->GetDisplayName() : FString(), Cause, bSelf);
	if (AQLGameState* QLGameState = GetGameState<AQLGameState>())
	{
		// the weapon icon of the kill feed (none for the world and suicides)
		uint8 Icon = 0;
		switch (Cause)
		{
		case EQLDeathCause::Gauntlet: Icon = 1; break;
		case EQLDeathCause::Machinegun: Icon = 2; break;
		case EQLDeathCause::Shotgun: Icon = 3; break;
		case EQLDeathCause::Grenade: case EQLDeathCause::GrenadeSplash: Icon = 4; break;
		case EQLDeathCause::Rocket: case EQLDeathCause::RocketSplash: Icon = 5; break;
		case EQLDeathCause::Lightning: Icon = 6; break;
		case EQLDeathCause::Railgun: Icon = 7; break;
		case EQLDeathCause::Plasma: case EQLDeathCause::PlasmaSplash: Icon = 8; break;
		default: break;
		}
		const bool bByOther = Attacker && !bSelf;
		QLGameState->MulticastKill(Text, bByOther ? Attacker->GetDisplayName() : FString(), Victim->GetDisplayName(), bByOther ? Icon : 0,
			bByOther ? static_cast<uint8>(Attacker->GetTeam()) : 0, static_cast<uint8>(Victim->GetTeam()));
	}
	if (!bPlaying)
	{
		return;
	}
	if (IsRoundMode())
	{
		HandleRoundKill(Victim, Attacker);
		return;
	}
	if (bTeamDeathmatch)
	{
		UpdateTeamScores(true);
		return;
	}
	if (IsCaptureTheFlag())
	{
		return; // only captures end a CTF match
	}

	// the limits (section 5): fraglimit, frags left, sudden death - by the frags (the score also counts damage)
	CheckLeadChanges();
	const TArray<AQLPlayerState*> Ranked = RankedByFrags();
	if (Ranked.Num() == 0)
	{
		return;
	}
	const int32 Leader = Ranked[0]->Frags;
	const bool bUniqueLeader = Ranked.Num() == 1 || Ranked[1]->Frags < Ranked[0]->Frags;
	const int32 FragLimit = QLState->GetFragLimit();
	if (FragLimit > 0 && Leader >= FragLimit)
	{
		EndMatch();
		return;
	}
	if (QLState->IsSuddenDeath() && bUniqueLeader)
	{
		EndMatch();
		return;
	}
	const int32 Left = FragLimit - Leader;
	if (FragLimit > 0 && Left >= 1 && Left <= 3 && Left < FragsLeftAnnounced)
	{
		FragsLeftAnnounced = Left;
		Announce(Left == 3 ? EQLAnnounce::ThreeFrags : (Left == 2 ? EQLAnnounce::TwoFrags : EQLAnnounce::OneFrag));
	}
}

// -------------------------------------------------------------------------------------------------
// Match flow

AQLPlayerState* AQLGameMode::StateOf(const AQLPawn* Pawn) const
{
	return Pawn ? Pawn->GetPlayerState<AQLPlayerState>() : nullptr;
}

TArray<AQLPlayerState*> AQLGameMode::RankedPlayers() const
{
	// players and bots (their player states belong to their controllers)
	TArray<AQLPlayerState*> Out;
	const AGameStateBase* Game = GetGameState<AGameStateBase>();
	if (!Game)
	{
		return Out;
	}
	for (APlayerState* Base : Game->PlayerArray)
	{
		AQLPlayerState* State = Cast<AQLPlayerState>(Base);
		const AController* Controller = State ? Cast<AController>(State->GetOwner()) : nullptr;
		const AQLPawn* Pawn = Controller ? Cast<AQLPawn>(Controller->GetPawn()) : nullptr;
		if (State && Controller && !(Pawn && Pawn->GetQLMovement()->IsSpectator()))
		{
			Out.Add(State);
		}
	}
	Out.Sort([](const AQLPlayerState& A, const AQLPlayerState& B) { return A.GetScore() > B.GetScore(); });
	return Out;
}

TArray<AQLPlayerState*> AQLGameMode::RankedByFrags() const
{
	// what decides the fraglimit, ties and the winner; Battle Royale goes by its score (the rounds won)
	TArray<AQLPlayerState*> Out = RankedPlayers();
	if (!bBattleRoyale)
	{
		Out.StableSort([](const AQLPlayerState& A, const AQLPlayerState& B) { return A.Frags > B.Frags; });
	}
	return Out;
}

bool AQLGameMode::AllowsRespawn() const
{
	// no respawns during the intermission, and none in a Battle Royale round (the dead watch until the next)
	const AQLGameState* QLState = GetGameState<AQLGameState>();
	if (!QLState)
	{
		return true;
	}
	return QLState->GetMatchState() != EQLMatchState::Intermission && !(IsRoundMode() && QLState->GetMatchState() == EQLMatchState::Playing);
}

void AQLGameMode::SetReady(APlayerController* Player, bool bReady)
{
	const AQLGameState* QLState = GetGameState<AQLGameState>();
	AQLPlayerState* State = Player ? Player->GetPlayerState<AQLPlayerState>() : nullptr;
	if (!State || !QLState || QLState->GetMatchState() != EQLMatchState::Warmup)
	{
		return;
	}
	State->bReady = bReady;
	State->ForceNetUpdate();
	if (AQLGameState* QLGameState = GetGameState<AQLGameState>())
	{
		QLGameState->MulticastObituary(FString::Printf(TEXT("%s is %s"), *State->GetPlayerName(), bReady ? TEXT("ready") : TEXT("not ready")));
	}
}

void AQLGameMode::Announce(EQLAnnounce Line)
{
	if (AQLGameState* QLState = GetGameState<AQLGameState>())
	{
		QLState->MulticastAnnounce(Line);
	}
}

void AQLGameMode::AnnounceTo(APlayerState* Player, EQLAnnounce Line)
{
	if (AQLPlayerController* Controller = Player ? Cast<AQLPlayerController>(Player->GetOwner()) : nullptr)
	{
		Controller->ClientAnnounce(Line);
	}
}

void AQLGameMode::AwardMedal(AQLPlayerState* Player, EQLMedal Medal, EQLAnnounce Line)
{
	// medals count in the match only, not in warmup
	const AQLGameState* QLState = GetGameState<AQLGameState>();
	if (!Player || !QLState || QLState->GetMatchState() != EQLMatchState::Playing)
	{
		return;
	}
	Player->AddMedal(Medal);
	Player->ForceNetUpdate();
	AnnounceTo(Player, Line);
	QL_ECHO_LOG(TEXT("QLMATCH medal %s for %s"), *QLAnnouncer::Text(Line), *Player->GetPlayerName());
}

void AQLGameMode::UpdateTeamScores(bool bCheckLimits)
{
	AQLGameState* QLState = GetGameState<AQLGameState>();
	if (!QLState)
	{
		return;
	}
	// Team Deathmatch: the team's frags (not the damage points of the scores)
	int32 Red = 0, Blue = 0;
	for (const AQLPlayerState* State : RankedPlayers())
	{
		Red += State->Team == EQLTeam::Red ? State->Frags : 0;
		Blue += State->Team == EQLTeam::Blue ? State->Frags : 0;
	}
	QLState->SetTeamScores(Red, Blue);
	if (!bCheckLimits)
	{
		return;
	}
	const int32 Lead = Red > Blue ? 1 : (Blue > Red ? -1 : 0);
	if (Lead != TeamLead)
	{
		QL_ECHO_LOG(TEXT("QLMATCH team scores: red %d - blue %d"), Red, Blue);
		TeamLead = Lead;
		Announce(Lead > 0 ? EQLAnnounce::RedLeads : (Lead < 0 ? EQLAnnounce::BlueLeads : EQLAnnounce::TeamsTied));
	}
	const int32 FragLimit = QLState->GetFragLimit();
	const int32 Top = FMath::Max(Red, Blue);
	const int32 Mercy = QLCvars::MercyLimit();
	if ((FragLimit > 0 && Top >= FragLimit) || (Mercy > 0 && FMath::Abs(Red - Blue) >= Mercy) || (QLState->IsSuddenDeath() && Red != Blue))
	{
		EndMatch();
		return;
	}
	const int32 Left = FragLimit - Top;
	if (FragLimit > 0 && Left >= 1 && Left <= 3 && Left < TeamFragsLeftAnnounced)
	{
		TeamFragsLeftAnnounced = Left;
		Announce(Left == 3 ? EQLAnnounce::ThreeFrags : (Left == 2 ? EQLAnnounce::TwoFrags : EQLAnnounce::OneFrag));
	}
}

bool AQLGameMode::IsCaptureTheFlag()
{
	return QLCvars::GameType() == 5 && !QLCvars::GetRules().bBattleRoyale;
}

void AQLGameMode::EnsureFlags()
{
	TArray<AQLFlag*> Existing;
	for (TActorIterator<AQLFlag> It(GetWorld()); It; ++It)
	{
		Existing.Add(*It);
	}
	if (!IsCaptureTheFlag())
	{
		for (AQLFlag* Flag : Existing)
		{
			Flag->Destroy(); // the factory changed away from CTF
		}
		return;
	}
	if (Existing.Num() > 0 || bNoFlagBases)
	{
		return;
	}
	for (TActorIterator<AQLMapBase> It(GetWorld()); It; ++It)
	{
		for (const EQLTeam Team : { EQLTeam::Red, EQLTeam::Blue })
		{
			FVector Location;
			float Yaw = 0.f;
			if (!It->GetFlagBase(Team, Location, Yaw))
			{
				continue;
			}
			const FTransform Place(FRotator(0.f, Yaw, 0.f), Location);
			if (AQLFlag* Flag = GetWorld()->SpawnActorDeferred<AQLFlag>(AQLFlag::StaticClass(), Place, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn))
			{
				Flag->Setup(Team, Location, Yaw);
				Flag->FinishSpawning(Place);
				Existing.Add(Flag);
			}
		}
	}
	if (Existing.Num() == 0)
	{
		bNoFlagBases = true;
		UE_LOG(LogQL, Warning, TEXT("CTF: this map has no flags (team_CTF_redflag / team_CTF_blueflag)"));
		return;
	}
	UE_LOG(LogQL, Display, TEXT("CTF: %d flags placed"), Existing.Num());
}

void AQLGameMode::ResetFlags()
{
	for (TActorIterator<AQLFlag> It(GetWorld()); It; ++It)
	{
		It->ServerReturn();
	}
	for (int32 T = 0; T < 3; ++T)
	{
		FlagReturner[T] = nullptr;
		CarrierFragger[T] = nullptr;
		FlagReturnedAt[T] = -100.0;
		CarrierFraggedAt[T] = -100.0;
	}
}

bool AQLGameMode::FlagsActive() const
{
	const AQLGameState* QLState = GetGameState<AQLGameState>();
	return QLState && (QLState->GetMatchState() == EQLMatchState::Warmup || QLState->GetMatchState() == EQLMatchState::Playing);
}

void AQLGameMode::OnFlagTaken(AQLFlag* Flag, AQLPawn* By)
{
	AQLPlayerState* State = StateOf(By);
	if (AQLGameState* QLState = GetGameState<AQLGameState>())
	{
		QLState->MulticastFlagEvent(0, static_cast<uint8>(Flag->GetTeam()), State);
	}
	QL_ECHO_LOG(TEXT("QLMATCH flag: %s took the %s flag"), By ? *By->GetDisplayName() : TEXT("?"), Flag->GetTeam() == EQLTeam::Red ? TEXT("red") : TEXT("blue"));
}

void AQLGameMode::OnFlagReturned(AQLFlag* Flag, AQLPawn* By)
{
	const uint8 Team = static_cast<uint8>(Flag->GetTeam());
	AQLPlayerState* State = StateOf(By);
	if (State)
	{
		State->SetScore(State->GetScore() + ReturnBonus);
		FlagReturner[Team] = State;
		FlagReturnedAt[Team] = GetWorld()->GetTimeSeconds();
	}
	if (AQLGameState* QLState = GetGameState<AQLGameState>())
	{
		QLState->MulticastFlagEvent(2, Team, State);
	}
	QL_ECHO_LOG(TEXT("QLMATCH flag: the %s flag returned%s%s"), Team == 1 ? TEXT("red") : TEXT("blue"), By ? TEXT(" by ") : TEXT(""),
		By ? *By->GetDisplayName() : TEXT(""));
}

void AQLGameMode::OnFlagCaptured(AQLFlag* Flag, AQLPawn* By)
{
	AQLGameState* QLState = GetGameState<AQLGameState>();
	AQLPlayerState* State = StateOf(By);
	if (!QLState || !State)
	{
		return;
	}
	const uint8 Scorer = static_cast<uint8>(State->Team);
	const bool bPlaying = QLState->GetMatchState() == EQLMatchState::Playing;
	const double Now = GetWorld()->GetTimeSeconds();
	State->SetScore(State->GetScore() + CaptureBonus);
	if (bPlaying)
	{
		State->AddMedal(EQLMedal::Capture);
		State->ForceNetUpdate();
	}
	// assists: the teammate who returned the own flag or fragged the enemy carrier just before
	if (AQLPlayerState* Returner = FlagReturner[Scorer].Get(); Returner && Returner != State && Returner->Team == State->Team && Now - FlagReturnedAt[Scorer] <= AssistSeconds)
	{
		Returner->SetScore(Returner->GetScore() + ReturnAssistBonus);
		AwardMedal(Returner, EQLMedal::Assist, EQLAnnounce::Assist);
	}
	if (AQLPlayerState* Fragger = CarrierFragger[Scorer].Get(); Fragger && Fragger != State && Fragger->Team == State->Team && Now - CarrierFraggedAt[Scorer] <= AssistSeconds)
	{
		Fragger->SetScore(Fragger->GetScore() + CarrierFragAssistBonus);
		AwardMedal(Fragger, EQLMedal::Assist, EQLAnnounce::Assist);
	}
	FlagReturner[Scorer] = nullptr;
	CarrierFragger[Scorer] = nullptr;
	const int32 Red = QLState->GetTeamScore(1) + (Scorer == 1 ? 1 : 0);
	const int32 Blue = QLState->GetTeamScore(2) + (Scorer == 2 ? 1 : 0);
	QLState->SetTeamScores(Red, Blue);
	QLState->MulticastFlagEvent(3, static_cast<uint8>(Flag->GetTeam()), State);
	QL_ECHO_LOG(TEXT("QLMATCH flag: %s captured the %s flag, red %d - blue %d"), *State->GetPlayerName(),
		Flag->GetTeam() == EQLTeam::Red ? TEXT("red") : TEXT("blue"), Red, Blue);
	if (!bPlaying)
	{
		return;
	}
	const int32 CaptureLimit = QLCvars::CaptureLimit();
	const int32 Mercy = QLCvars::MercyLimit();
	if ((CaptureLimit > 0 && FMath::Max(Red, Blue) >= CaptureLimit) || (Mercy > 0 && FMath::Abs(Red - Blue) >= Mercy) || (QLState->IsSuddenDeath() && Red != Blue))
	{
		EndMatch();
	}
}

void AQLGameMode::HandleFlagKill(AQLPawn* Victim, AQLPawn* Attacker)
{
	AQLPlayerState* Killer = Attacker && Attacker != Victim ? StateOf(Attacker) : nullptr;
	const uint8 KillerTeam = Killer ? static_cast<uint8>(Killer->Team) : 0;
	const QMove::Vec3 VictimPos = QL::ToQuake(Victim->GetActorLocation());
	if (AQLFlag* Carried = AQLFlag::CarriedBy(Victim))
	{
		// the flag falls where the carrier died, tossed a little
		const QMove::Vec3 Velocity = Victim->GetQLMovement()->GetMoveState().Velocity;
		FVector Toss(Velocity.X * 0.5f, Velocity.Y * 0.5f, 0.f);
		Toss = Toss.GetClampedToMaxSize(300.0);
		Toss.Z = 250.0;
		Carried->ServerDrop(Victim->GetActorLocation(), Toss);
		if (AQLGameState* QLState = GetGameState<AQLGameState>())
		{
			QLState->MulticastFlagEvent(1, static_cast<uint8>(Carried->GetTeam()), StateOf(Victim));
		}
		QL_ECHO_LOG(TEXT("QLMATCH flag: %s dropped the %s flag"), *Victim->GetDisplayName(), Carried->GetTeam() == EQLTeam::Red ? TEXT("red") : TEXT("blue"));
		if (Killer && KillerTeam == static_cast<uint8>(Carried->GetTeam()))
		{
			Killer->SetScore(Killer->GetScore() + CarrierFragBonus);
			CarrierFragger[KillerTeam] = Killer;
			CarrierFraggedAt[KillerTeam] = GetWorld()->GetTimeSeconds();
		}
		return;
	}
	if (!Killer || KillerTeam == 0)
	{
		return;
	}
	// defense: an enemy fragged near the own flag or near the own carrier (the killer or the victim close to it)
	const QMove::Vec3 KillerPos = QL::ToQuake(Attacker->GetActorLocation());
	auto Near = [&](const FVector& Where)
	{
		const QMove::Vec3 Point = QL::ToQuake(Where);
		return QMove::Length(VictimPos - Point) < DefenseRadius || QMove::Length(KillerPos - Point) < DefenseRadius;
	};
	bool bDefense = false;
	if (const AQLFlag* OwnFlag = AQLFlag::Find(GetWorld(), static_cast<EQLTeam>(KillerTeam)); OwnFlag && OwnFlag->GetState() != EQLFlagState::Carried)
	{
		bDefense = Near(OwnFlag->GetActorLocation());
	}
	if (const AQLFlag* EnemyFlag = AQLFlag::Find(GetWorld(), KillerTeam == 1 ? EQLTeam::Blue : EQLTeam::Red); !bDefense && EnemyFlag)
	{
		const AQLPawn* OwnCarrier = EnemyFlag->GetCarrier();
		bDefense = OwnCarrier && OwnCarrier != Attacker && Near(OwnCarrier->GetActorLocation());
	}
	if (bDefense)
	{
		Killer->SetScore(Killer->GetScore() + DefenseBonus);
		AwardMedal(Killer, EQLMedal::Defense, EQLAnnounce::Defense);
	}
}

void AQLGameMode::CheckLeadChanges()
{
	// "You have taken the lead" / "You are tied for the lead" / "You have lost the lead" (FFA, section 33), by the frags
	const TArray<AQLPlayerState*> Ranked = RankedByFrags();
	if (Ranked.Num() < 2)
	{
		return;
	}
	const int32 Top = Ranked[0]->Frags;
	const int32 AtTop = Ranked.FilterByPredicate([Top](const AQLPlayerState* S) { return S->Frags == Top; }).Num();
	for (AQLPlayerState* State : Ranked)
	{
		const int32 Now = State->Frags < Top ? 0 : (AtTop > 1 ? 1 : 2);
		int32& Before = LeadState.FindOrAdd(State);
		if (Now != Before)
		{
			if (Now == 2) { AnnounceTo(State, EQLAnnounce::LeadTaken); }
			else if (Now == 1) { AnnounceTo(State, EQLAnnounce::LeadTied); }
			else if (Before == 2 || Before == 1) { AnnounceTo(State, EQLAnnounce::LeadLost); }
			Before = Now;
		}
	}
}

void AQLGameMode::UpdateMatch()
{
	const QLServerLog::FScope ServerTiming(QLServerLog::ESection::Game);
	QLDiag::TickServer(GetWorld());
	// the server software's own local player stays out of the game whatever happens (its pawn may be spawned after
	// HandleStartingNewPlayer ran)
	if (QLDiag::IsServerMode())
	{
		APlayerController* Host = GetWorld()->GetFirstPlayerController();
		if (QLDiag::IsHiddenHost(Host))
		{
			if (AQLPlayerState* HostState = Host->GetPlayerState<AQLPlayerState>())
			{
				HostState->Team = EQLTeam::None;
				if (GameState && GameState->PlayerArray.Contains(HostState))
				{
					GameState->RemovePlayerState(HostState);
					HostState->SetReplicates(false);
				}
			}
			if (AQLPawn* HostPawn = Cast<AQLPawn>(Host->GetPawn()); HostPawn && !HostPawn->GetQLMovement()->IsSpectator())
			{
				HostPawn->GetQLMovement()->SetSpectator(true);
				HostPawn->SetReplicates(false);
			}
		}
	}
	AQLGameState* QLState = GetGameState<AQLGameState>();
	if (!QLState)
	{
		return;
	}
	const FQLRules Rules = QLCvars::GetRules();
	const double Now = GetWorld()->GetTimeSeconds();
	UpdateVote(Now);
	EnsureFlags();
	if (QLState->IsRace() != (QLCvars::GameType() == 2))
	{
		QLState->SetRace(QLCvars::GameType() == 2);
	}
	if (QLState->IsRace())
	{
		UpdateRace(Now);
	}
	if (QLState->IsTeamMode() != QLCvars::IsTeamGameType())
	{
		QLState->SetTeamMode(QLCvars::IsTeamGameType());
	}
	if (QLState->IsDuel() != IsDuel())
	{
		QLState->SetDuel(IsDuel());
	}
	if (Now >= NextBotCheckSeconds)
	{
		NextBotCheckSeconds = Now + 1.0;
		UpdateBotCount();
	}
	if (IsDuel())
	{
		UpdateDuelists();
	}
	else if (DuelQueue.Num() > 0)
	{
		// no longer a duel: the queue plays again
		for (const TWeakObjectPtr<AQLPlayerState>& Queued : DuelQueue)
		{
			const AController* Controller = Queued.IsValid() ? Cast<AController>(Queued->GetOwner()) : nullptr;
			if (AQLPawn* Pawn = Controller ? Cast<AQLPawn>(Controller->GetPawn()) : nullptr)
			{
				Queued->bQueued = false;
				Queued->QueuePosition = 0;
				Pawn->GetQLMovement()->SetSpectator(false);
				DoRespawn(Pawn);
			}
		}
		DuelQueue.Reset();
	}
	if (QLState->GetFragLimit() != Rules.FragLimit || QLState->GetTimeLimit() != Rules.TimeLimit)
	{
		QLState->SetLimits(Rules.FragLimit, Rules.TimeLimit);
		// a new timelimit counts from the match start
		if (QLState->GetMatchState() == EQLMatchState::Playing && QLState->GetOvertimePeriods() == 0 && !QLState->IsSuddenDeath())
		{
			QLState->SetMatch(EQLMatchState::Playing, Rules.TimeLimit > 0 ? QLState->GetMatchStart() + Rules.TimeLimit * 60.0 : 0.0, QLState->GetMatchStart());
		}
	}

	switch (QLState->GetMatchState())
	{
	case EQLMatchState::Warmup:
	{
		// bots are always ready; the share of ready players counts the humans (bots alone start at once)
		const TArray<AQLPlayerState*> Players = RankedPlayers();
		for (AQLPlayerState* State : Players)
		{
			State->bReady |= State->IsABot();
		}
		const TArray<AQLPlayerState*> Humans = Players.FilterByPredicate([](const AQLPlayerState* S) { return !S->IsABot(); });
		const int32 Ready = Humans.FilterByPredicate([](const AQLPlayerState* S) { return S->bReady; }).Num();
		const int32 Needed = Humans.Num() > 0 ? FMath::Max(1, FMath::CeilToInt32(Rules.WarmupReadyPercent * Humans.Num())) : 0;
		if (QLState->GetReadyPlayers() != Ready || QLState->GetNeededReady() != Needed)
		{
			QLState->SetReady(Ready, Needed);
		}
		// like Quake Live: a match needs two players (bots count), team modes one on each team, a duel exactly two;
		// race is run alone
		int32 OnTeam[3] = { 0, 0, 0 };
		for (const AQLPlayerState* State : Players)
		{
			++OnTeam[FMath::Clamp(static_cast<int32>(State->Team), 0, 2)];
		}
		const bool bRace = QLCvars::GameType() == 2;
		const bool bEnough = bRace ? Players.Num() > 0
			: (QLState->IsTeamMode() ? OnTeam[1] > 0 && OnTeam[2] > 0 : Players.Num() >= 2);
		const bool bWaiting = !bEnough || (IsDuel() && Players.Num() != 2);
		if (QLState->IsWaitingForPlayers() != bWaiting)
		{
			QLState->SetWaitingForPlayers(bWaiting); // the HUD says "waiting for players" instead of "ready 1 / 1"
		}
		if (!bMenuBackdrop && bEnough && (!Rules.bDoWarmup || Ready >= Needed) && (!IsDuel() || Players.Num() == 2))
		{
			StartCountdown();
		}
		break;
	}
	case EQLMatchState::Countdown:
	{
		const int32 Left = FMath::CeilToInt32(QLState->GetPhaseEnd() - Now);
		if (Left != CountdownSecondShown && Left >= 1 && Left <= 3)
		{
			Announce(Left == 3 ? EQLAnnounce::Three : (Left == 2 ? EQLAnnounce::Two : EQLAnnounce::One));
		}
		CountdownSecondShown = Left;
		if (Now >= QLState->GetPhaseEnd())
		{
			StartMatch();
		}
		break;
	}
	case EQLMatchState::Playing:
	{
		if (IsRoundMode())
		{
			UpdateRounds(Now);
			break;
		}
		const double End = QLState->GetPhaseEnd();
		if (End <= 0.0 || QLState->IsSuddenDeath())
		{
			break;
		}
		const double Left = End - Now;
		if (QLState->GetOvertimePeriods() == 0)
		{
			if (!bFiveMinutesAnnounced && Left <= 300.0 && Left > 299.0 && QLState->GetTimeLimit() > 5)
			{
				bFiveMinutesAnnounced = true;
				Announce(EQLAnnounce::FiveMinutes);
			}
			if (!bOneMinuteAnnounced && Left <= 60.0 && Left > 59.0 && QLState->GetTimeLimit() > 1)
			{
				bOneMinuteAnnounced = true;
				Announce(EQLAnnounce::OneMinute);
			}
		}
		if (Left > 0.0)
		{
			break;
		}
		// the time is up: a single leader (team) wins; a tie goes to overtime or sudden death
		const TArray<AQLPlayerState*> Ranked = RankedByFrags();
		const bool bTeamScores = bTeamDeathmatch || IsCaptureTheFlag();
		const bool bTie = bTeamScores ? QLState->GetTeamScore(1) == QLState->GetTeamScore(2)
			: (Ranked.Num() > 1 && Ranked[0]->Frags == Ranked[1]->Frags);
		if (!bTie)
		{
			EndMatch();
		}
		else if (Rules.bOvertime)
		{
			QLState->SetOvertime(QLState->GetOvertimePeriods() + 1, false);
			QLState->SetMatch(EQLMatchState::Playing, End + 120.0, QLState->GetMatchStart());
			Announce(EQLAnnounce::Overtime);
			QL_ECHO_LOG(TEXT("QLMATCH tie at %d: overtime %d (2 minutes)"), bTeamScores ? QLState->GetTeamScore(1)
				: (Ranked.Num() > 0 ? Ranked[0]->Frags : 0), QLState->GetOvertimePeriods());
		}
		else
		{
			QLState->SetOvertime(QLState->GetOvertimePeriods(), true);
			QLState->ForceNetUpdate();
			Announce(EQLAnnounce::SuddenDeath);
			QL_ECHO_LOG(TEXT("QLMATCH tie at %d: sudden death"), bTeamScores ? QLState->GetTeamScore(1)
				: (Ranked.Num() > 0 ? Ranked[0]->Frags : 0));
		}
		break;
	}
	case EQLMatchState::Intermission:
		if (Now >= QLState->GetPhaseEnd())
		{
			// the next map of the rotation, or a new warmup on this one
			if (!RotateMap())
			{
				BackToWarmup();
			}
		}
		break;
	}
}

void AQLGameMode::StartCountdown()
{
	AQLGameState* QLState = GetGameState<AQLGameState>();
	const FQLRules Rules = QLCvars::GetRules();
	const double Now = GetWorld()->GetTimeSeconds();
	QLState->SetMatch(EQLMatchState::Countdown, Now + Rules.CountdownSeconds, 0.0);
	CountdownSecondShown = -1;
	if (Rules.CountdownSeconds >= 4.f)
	{
		Announce(EQLAnnounce::PrepareToFight);
	}
	QL_ECHO_LOG(TEXT("QLMATCH countdown %.0f s"), Rules.CountdownSeconds);
}

void AQLGameMode::StartMatch()
{
	AQLGameState* QLState = GetGameState<AQLGameState>();
	const FQLRules Rules = QLCvars::GetRules();
	const double Now = GetWorld()->GetTimeSeconds();
	QLState->SetLimits(Rules.FragLimit, Rules.TimeLimit);
	QLState->SetOvertime(0, false);
	QLState->SetWinner(FString());
	QLState->SetMatch(EQLMatchState::Playing, Rules.TimeLimit > 0 ? Now + Rules.TimeLimit * 60.0 : 0.0, Now);
	bFiveMinutesAnnounced = false;
	bOneMinuteAnnounced = false;
	FragsLeftAnnounced = 4;
	bFirstFrag = false;
	LeadState.Reset();
	for (AQLPlayerState* State : RankedPlayers())
	{
		State->ResetStats();
		State->JoinTime = Now;
	}
	bBattleRoyale = Rules.bBattleRoyale;
	bClanArena = !bBattleRoyale && QLCvars::GameType() == 4;
	bTeamDeathmatch = !bBattleRoyale && QLCvars::GameType() == 3;
	TeamLead = 0;
	TeamFragsLeftAnnounced = 4;
	RedRounds = 0;
	BlueRounds = 0;
	QLState->SetTeamScores(0, 0);
	QLState->SetTeamMode(QLCvars::IsTeamGameType());
	QLState->SetRoundMode(IsRoundMode(), bBattleRoyale ? Rules.BrWinRounds : Rules.RoundLimit);
	// team modes: everyone without a team joins the smaller one
	for (AQLPlayerState* State : RankedPlayers())
	{
		if (QLCvars::IsTeamGameType() && State->Team == EQLTeam::None)
		{
			State->Team = SmallerTeam();
		}
		else if (!QLCvars::IsTeamGameType())
		{
			State->Team = EQLTeam::None;
		}
	}
	if (bClanArena)
	{
		QLState->SetMatch(EQLMatchState::Playing, 0.0, Now);
		ResetPlayersAndItems();
		StartRound();
		QL_ECHO_LOG(TEXT("QLMATCH started: Clan Arena, first to %d rounds, %d s per round"), Rules.RoundLimit, Rules.RoundTimeLimit);
		return;
	}
	if (bBattleRoyale)
	{
		// rounds, no time or frag limit: first to br_winRounds round wins
		QLState->SetMatch(EQLMatchState::Playing, 0.0, Now);
		ResetPlayersAndItems();
		StartRound();
		QL_ECHO_LOG(TEXT("QLMATCH started: Battle Royale, first to %d rounds"), Rules.BrWinRounds);
		return;
	}
	ResetPlayersAndItems();
	// race has no match start to announce (it runs from the map load on, each run starts at the start line)
	if (QLCvars::GameType() != 2)
	{
		Announce(EQLAnnounce::Fight);
	}
	if (IsCaptureTheFlag())
	{
		QL_ECHO_LOG(TEXT("QLMATCH started: Capture the Flag, capturelimit %d, mercylimit %d, timelimit %d"), QLCvars::CaptureLimit(), QLCvars::MercyLimit(), Rules.TimeLimit);
	}
	else
	{
		QL_ECHO_LOG(TEXT("QLMATCH started: fraglimit %d, timelimit %d"), Rules.FragLimit, Rules.TimeLimit);
	}
}

void AQLGameMode::EndMatch()
{
	AQLGameState* QLState = GetGameState<AQLGameState>();
	Announce(EQLAnnounce::Buzzer);
	const double Now = GetWorld()->GetTimeSeconds();
	// the most frags win (Battle Royale: the most rounds)
	const TArray<AQLPlayerState*> Ranked = RankedByFrags();
	AQLPlayerState* Winner = Ranked.Num() > 0 ? Ranked[0] : nullptr;
	bool bDraw = Ranked.Num() > 1 && (bBattleRoyale ? Ranked[0]->GetScore() == Ranked[1]->GetScore() : Ranked[0]->Frags == Ranked[1]->Frags);
	QLState->SetWinner(bDraw || !Winner ? FString(TEXT("Draw")) : Winner->GetPlayerName());
	DuelLoser = (IsDuel() && !bDraw && Ranked.Num() > 1) ? Ranked[1] : nullptr;
	if (bClanArena || bTeamDeathmatch || IsCaptureTheFlag())
	{
		// team modes: the team decides (Clan Arena by rounds, Team Deathmatch by the frags, CTF by the captures)
		const int32 RedPoints = bClanArena ? RedRounds : QLState->GetTeamScore(1);
		const int32 BluePoints = bClanArena ? BlueRounds : QLState->GetTeamScore(2);
		const EQLTeam WinningTeam = RedPoints > BluePoints ? EQLTeam::Red : (BluePoints > RedPoints ? EQLTeam::Blue : EQLTeam::None);
		QLState->SetWinner(WinningTeam == EQLTeam::Red ? TEXT("Red team") : (WinningTeam == EQLTeam::Blue ? TEXT("Blue team") : TEXT("Draw")));
		QLState->SetMatch(EQLMatchState::Intermission, Now + 12.0, QLState->GetMatchStart());
		if (WinningTeam != EQLTeam::None)
		{
			Announce(WinningTeam == EQLTeam::Red ? EQLAnnounce::RedWins : EQLAnnounce::BlueWins);
		}
		for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
		{
			It->GetQLMovement()->SetFrozen(true);
		}
		for (AQLPlayerState* State : Ranked)
		{
			if (WinningTeam != EQLTeam::None && State->Team != EQLTeam::None)
			{
				AnnounceTo(State, State->Team == WinningTeam ? EQLAnnounce::YouWin : EQLAnnounce::YouLose);
			}
		}
		QL_ECHO_LOG(TEXT("QLMATCH ended after %.1f s: %s, red %d - blue %d"), Now - QLState->GetMatchStart(), *QLState->GetWinner(), RedPoints, BluePoints);
		return;
	}
	QLState->SetMatch(EQLMatchState::Intermission, Now + 12.0, QLState->GetMatchStart());
	// a win without dying is a perfect match
	if (Winner && !bDraw && Winner->Deaths == 0)
	{
		Winner->AddMedal(EQLMedal::Perfect);
	}
	for (AQLPlayerState* State : Ranked)
	{
		const bool bWon = State == Winner && !bDraw;
		AnnounceTo(State, bWon && State->Deaths == 0 ? EQLAnnounce::Perfect : (bWon ? EQLAnnounce::YouWin : EQLAnnounce::YouLose));
	}
	// everyone stands still for the scoreboard
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		It->GetQLMovement()->SetFrozen(true);
	}
	QL_ECHO_LOG(TEXT("QLMATCH ended after %.1f s: winner %s"), Now - QLState->GetMatchStart(), *QLState->GetWinner());
	for (int32 I = 0; I < Ranked.Num(); ++I)
	{
		const AQLPlayerState* S = Ranked[I];
		QL_ECHO_LOG(TEXT("QLMATCH  %d. %s: %d frags, %d kills, %d deaths, accuracy %d %%, damage %d / %d"), I + 1, *S->GetPlayerName(),
			FMath::RoundToInt32(S->GetScore()), S->Kills, S->Deaths, S->GetAccuracy(), S->DamageGiven, S->DamageTaken);
	}
}

void AQLGameMode::BackToWarmup()
{
	AQLGameState* QLState = GetGameState<AQLGameState>();
	QLState->SetMatch(EQLMatchState::Warmup, 0.0, 0.0);
	QLState->SetOvertime(0, false);
	QLState->SetRound(0, EQLRoundPhase::None, 0.0);
	QLState->SetLast2NextHit(0.0);
	bBattleRoyale = false;
	bClanArena = false;
	bTeamDeathmatch = false;
	ResetFlags();
	if (IsDuel() && DuelLoser.IsValid() && DuelQueue.Num() > 0)
	{
		QueuePlayer(DuelLoser.Get(), false);
	}
	DuelLoser = nullptr;
	// the queue is open again: everyone plays in the warmup (players and bots)
	for (APlayerState* Base : QLState->PlayerArray)
	{
		AQLPlayerState* State = Cast<AQLPlayerState>(Base);
		const AController* Controller = State ? Cast<AController>(State->GetOwner()) : nullptr;
		AQLPawn* Pawn = Controller ? Cast<AQLPawn>(Controller->GetPawn()) : nullptr;
		if (State && State->bQueued && Pawn && !IsDuel())
		{
			State->bQueued = false;
			Pawn->GetQLMovement()->SetSpectator(false);
		}
	}
	// everyone readies up again, also the queue (the duel loser was ready for the last match)
	for (APlayerState* Base : QLState->PlayerArray)
	{
		if (AQLPlayerState* State = Cast<AQLPlayerState>(Base))
		{
			State->bReady = false;
			State->ResetStats();
		}
	}
	ResetPlayersAndItems();
	QL_ECHO_LOG(TEXT("QLMATCH warmup"));
}

void AQLGameMode::ResetPlayersAndItems()
{
	ResetFlags();
	bMatchStartSpawns = true;
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		if (!It->GetQLMovement()->IsSpectator())
		{
			DoRespawn(*It);
		}
	}
	bMatchStartSpawns = false;
	TArray<AQLItem*> Items;
	for (TActorIterator<AQLItem> It(GetWorld()); It; ++It)
	{
		Items.Add(*It);
	}
	for (AQLItem* Item : Items)
	{
		Item->ServerResetForMatch();
	}
}

void AQLGameMode::OnShotFired(AQLPawn* Shooter)
{
	if (AQLPlayerState* State = StateOf(Shooter))
	{
		++State->Shots;
	}
}

void AQLGameMode::OnShotHit(AQLPawn* Shooter)
{
	if (AQLPlayerState* State = StateOf(Shooter))
	{
		++State->Hits;
	}
}

void AQLGameMode::OnDamage(AQLPawn* Victim, AQLPawn* Attacker, int32 Amount, int32 ScoredAmount)
{
	if (AQLPlayerState* State = StateOf(Victim))
	{
		State->DamageTaken += Amount;
	}
	if (AQLBotController* Bot = Victim ? Cast<AQLBotController>(Victim->GetController()) : nullptr)
	{
		Bot->OnDamaged(Attacker); // turns towards whoever hits it
	}
	if (Attacker && Attacker != Victim)
	{
		bLast2PlayerDamage = true; // Battle Royale: the last two fought this period
		if (AQLPlayerState* State = StateOf(Attacker))
		{
			State->DamageGiven += Amount;
			// Quake Live: +1 score for every 100 damage done to enemies, in every mode (the frags stay apart for the
			// limits); not in Battle Royale, whose score counts the rounds won
			const int32 Scored = ScoredAmount >= 0 ? ScoredAmount : Amount;
			if (!bBattleRoyale && Scored > 0 && !Attacker->IsTeammate(Victim))
			{
				State->DamagePointRest += Scored;
				const int32 Points = State->DamagePointRest / 100;
				if (Points > 0)
				{
					State->DamagePointRest -= Points * 100;
					State->SetScore(State->GetScore() + static_cast<float>(Points));
				}
			}
		}
	}
}

void AQLGameMode::OnLeech(AQLPawn* Attacker, int32 Amount)
{
	if (AQLPlayerState* State = StateOf(Attacker); State && Amount > 0)
	{
		State->Leeched += Amount;
	}
}

FString AQLGameMode::InitNewPlayer(APlayerController* NewPlayerController, const FUniqueNetIdRepl& UniqueId, const FString& Options, const FString& Portal)
{
	const FString Error = Super::InitNewPlayer(NewPlayerController, UniqueId, Options, Portal);
	const FString Escaped = UGameplayStatics::ParseOption(Options, TEXT("QLName"));
	if (Error.IsEmpty() && NewPlayerController && !Escaped.IsEmpty())
	{
		// %XX back to the character (GetGameLoginOptions escaped ? = # % blanks and quotes)
		FString Name;
		for (int32 I = 0; I < Escaped.Len(); ++I)
		{
			if (Escaped[I] == TEXT('%') && I + 2 < Escaped.Len() && FChar::IsHexDigit(Escaped[I + 1]) && FChar::IsHexDigit(Escaped[I + 2]))
			{
				Name += static_cast<TCHAR>(FParse::HexNumber(*Escaped.Mid(I + 1, 2)));
				I += 2;
			}
			else
			{
				Name += Escaped[I];
			}
		}
		ChangeName(NewPlayerController, Name, false);
	}
	return Error;
}

void AQLGameMode::ChangeName(AController* Other, const FString& S, bool bNameChange)
{
	const FString Clean = S.Replace(TEXT("\n"), TEXT(" ")).Replace(TEXT("\r"), TEXT(" ")).TrimStartAndEnd().Left(36);
	if (!Other || !Other->PlayerState || QLChat::StripColors(Clean).TrimStartAndEnd().IsEmpty() || Clean == Other->PlayerState->GetPlayerName())
	{
		return;
	}
	const FString Old = Other->PlayerState->GetPlayerName();
	Super::ChangeName(Other, Clean, bNameChange);
	if (bNameChange && !QLDiag::IsHiddenHost(Cast<APlayerController>(Other)))
	{
		BroadcastMessage(FString::Printf(TEXT("%s^7 renamed to %s"), *Old, *Clean));
	}
}

EQLTeam AQLGameMode::SmallerTeam() const
{
	int32 Red = 0, Blue = 0;
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		Red += It->GetTeam() == EQLTeam::Red ? 1 : 0;
		Blue += It->GetTeam() == EQLTeam::Blue ? 1 : 0;
	}
	return Blue < Red ? EQLTeam::Blue : EQLTeam::Red;
}

void AQLGameMode::ChangeTeam(APlayerController* Player, const FString& Team)
{
	AQLPlayerState* State = Player ? Player->GetPlayerState<AQLPlayerState>() : nullptr;
	AQLPawn* Pawn = Player ? Cast<AQLPawn>(Player->GetPawn()) : nullptr;
	if (!State || !Pawn || QLDiag::IsHiddenHost(Player))
	{
		return;
	}
	const FString Name = Team.ToLower();
	if (Name == TEXT("spec") || Name == TEXT("s") || Name == TEXT("spectator"))
	{
		State->Team = EQLTeam::None;
		Pawn->GetQLMovement()->SetSpectator(true);
		return;
	}
	if (!QLCvars::IsTeamGameType())
	{
		// Quake Live's "team f" (free): back into the game from the spectators (a duel goes through its queue)
		if (IsDuel())
		{
			Player->ClientMessage(TEXT("team: duel players come in through the queue"));
			return;
		}
		RequestJoin(Player);
		return;
	}
	const EQLTeam Wanted = Name.StartsWith(TEXT("r")) ? EQLTeam::Red : (Name.StartsWith(TEXT("b")) ? EQLTeam::Blue : SmallerTeam());
	if (Wanted == State->Team && !Pawn->GetQLMovement()->IsSpectator())
	{
		return;
	}
	State->Team = Wanted;
	State->ForceNetUpdate();
	if (AQLGameState* QLState = GetGameState<AQLGameState>())
	{
		QLState->MulticastObituary(FString::Printf(TEXT("%s joined the %s team"), *State->GetPlayerName(), Wanted == EQLTeam::Red ? TEXT("red") : TEXT("blue")));
	}
	// a running round: watch until the next one; otherwise straight back in
	Pawn->GetQLMovement()->SetSpectator(false);
	if (IsRoundMode() && GetGameState<AQLGameState>()->GetMatchState() == EQLMatchState::Playing)
	{
		Pawn->GetCombat()->ServerKill(nullptr, EQLDeathCause::Suicide);
	}
	else
	{
		DoRespawn(Pawn);
	}
}

bool AQLGameMode::IsDuel()
{
	return QLCvars::GameType() == 1;
}

void AQLGameMode::QueuePlayer(AQLPlayerState* State, bool bFront)
{
	const AController* Controller = State ? Cast<AController>(State->GetOwner()) : nullptr;
	AQLPawn* Pawn = Controller ? Cast<AQLPawn>(Controller->GetPawn()) : nullptr;
	if (!State || !Pawn)
	{
		return;
	}
	DuelQueue.Remove(State);
	if (bFront)
	{
		DuelQueue.Insert(State, 0);
	}
	else
	{
		DuelQueue.Add(State);
	}
	State->bQueued = true;
	Pawn->GetQLMovement()->SetSpectator(true);
	QL_ECHO_LOG(TEXT("QLMATCH duel: %s waits in the queue"), *State->GetPlayerName());
}

void AQLGameMode::UpdateDuelists()
{
	AQLGameState* QLState = GetGameState<AQLGameState>();
	DuelQueue.RemoveAll([](const TWeakObjectPtr<AQLPlayerState>& S) { return !S.IsValid(); });
	TArray<AQLPlayerState*> Active;
	for (APlayerState* Base : QLState->PlayerArray)
	{
		AQLPlayerState* State = Cast<AQLPlayerState>(Base);
		const AController* Controller = State ? Cast<AController>(State->GetOwner()) : nullptr;
		const AQLPawn* Pawn = Controller ? Cast<AQLPawn>(Controller->GetPawn()) : nullptr;
		if (Pawn && !Pawn->GetQLMovement()->IsSpectator())
		{
			Active.Add(State);
		}
		else if (State && !State->bQueued && Pawn)
		{
			// a spectator for another reason (sv_maxPing, "team spec") is not in the queue
		}
	}
	const EQLMatchState Match = QLState->GetMatchState();
	// more than two: the newest wait
	while (Active.Num() > 2)
	{
		QueuePlayer(Active.Pop(), false);
	}
	// a duelist left the running match: the other one wins by forfeit
	if (Active.Num() < 2 && (Match == EQLMatchState::Playing || Match == EQLMatchState::Countdown))
	{
		if (Match == EQLMatchState::Playing && Active.Num() == 1)
		{
			QL_ECHO_LOG(TEXT("QLMATCH duel: forfeit"));
			EndMatch();
		}
		else if (Match == EQLMatchState::Countdown)
		{
			// back to the warmup; the players stay ready
			QLState->SetMatch(EQLMatchState::Warmup, 0.0, 0.0);
			QL_ECHO_LOG(TEXT("QLMATCH countdown stopped: a duelist is missing"));
		}
		return;
	}
	// in the warmup the next ones step in
	while (Active.Num() < 2 && DuelQueue.Num() > 0 && Match == EQLMatchState::Warmup)
	{
		AQLPlayerState* Next = DuelQueue[0].Get();
		DuelQueue.RemoveAt(0);
		const AController* Controller = Cast<AController>(Next->GetOwner());
		AQLPawn* Pawn = Controller ? Cast<AQLPawn>(Controller->GetPawn()) : nullptr;
		if (!Pawn)
		{
			continue;
		}
		Next->bQueued = false;
		Pawn->GetQLMovement()->SetSpectator(false);
		DoRespawn(Pawn);
		Active.Add(Next);
		QL_ECHO_LOG(TEXT("QLMATCH duel: %s steps in"), *Next->GetPlayerName());
	}
	for (int32 I = 0; I < DuelQueue.Num(); ++I)
	{
		DuelQueue[I]->QueuePosition = I + 1;
	}
	for (AQLPlayerState* State : Active)
	{
		State->QueuePosition = 0;
	}
}

void AQLGameMode::HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer)
{
	Super::HandleStartingNewPlayer_Implementation(NewPlayer);
	// the server software's own local player: never in the game, never listed, never counted (clients do not get it)
	if (QLDiag::IsHiddenHost(NewPlayer))
	{
		AQLPlayerState* HostState = NewPlayer->GetPlayerState<AQLPlayerState>();
		AQLPawn* HostPawn = Cast<AQLPawn>(NewPlayer->GetPawn());
		if (HostPawn)
		{
			HostPawn->GetQLMovement()->SetSpectator(true);
			HostPawn->SetReplicates(false);
		}
		if (HostState)
		{
			HostState->Team = EQLTeam::None;
			HostState->SetPlayerName(TEXT("server"));
			HostState->SetReplicates(false);
			if (GameState)
			{
				GameState->RemovePlayerState(HostState);
			}
		}
		return;
	}
	// Duel: two in the game, everyone else in the queue (UpdateDuelists moves them)
	// team modes: the new player joins the smaller team
	if (AQLPlayerState* NewState = NewPlayer ? NewPlayer->GetPlayerState<AQLPlayerState>() : nullptr; NewState && QLCvars::IsTeamGameType())
	{
		NewState->Team = SmallerTeam();
	}
	// Battle Royale: who joins during the match waits in the queue for the next round
	const AQLGameState* QLState = GetGameState<AQLGameState>();
	AQLPlayerState* State = NewPlayer ? NewPlayer->GetPlayerState<AQLPlayerState>() : nullptr;
	AQLPawn* Pawn = NewPlayer ? Cast<AQLPawn>(NewPlayer->GetPawn()) : nullptr;
	if (bBattleRoyale && QLState && QLState->GetMatchState() == EQLMatchState::Playing && State && Pawn)
	{
		State->bQueued = true;
		Pawn->GetQLMovement()->SetSpectator(true);
		NewPlayer->ClientMessage(TEXT("Battle Royale: you play from the next round on."));
	}
}

// -------------------------------------------------------------------------------------------------
// Battle Royale rounds

int32 AQLGameMode::CountAlive(AQLPawn** OutLast) const
{
	int32 Alive = 0;
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		const UQLMovementComponent* Movement = It->GetQLMovement();
		if (Movement->IsSpectator() || It->GetCombat()->IsDead())
		{
			continue;
		}
		++Alive;
		if (OutLast)
		{
			*OutLast = *It;
		}
	}
	return Alive;
}

void AQLGameMode::StartRound()
{
	AQLGameState* QLState = GetGameState<AQLGameState>();
	const FQLRules Rules = QLCvars::GetRules();
	const double Now = GetWorld()->GetTimeSeconds();
	const int32 Round = QLState->GetRoundNumber() + 1;
	// teamsize = the most active players; the others wait in the queue (join order)
	int32 Active = 0;
	for (APlayerState* Base : QLState->PlayerArray)
	{
		AQLPlayerState* State = Cast<AQLPlayerState>(Base);
		const AController* Controller = State ? Cast<AController>(State->GetOwner()) : nullptr;
		AQLPawn* Pawn = Controller ? Cast<AQLPawn>(Controller->GetPawn()) : nullptr;
		if (!Pawn || (Pawn->GetQLMovement()->IsSpectator() && !State->bQueued))
		{
			continue; // spectators for other reasons (sv_maxPing) stay out
		}
		const bool bPlays = bClanArena ? State->Team != EQLTeam::None : (Rules.TeamSize <= 0 || Active < Rules.TeamSize);
		State->bQueued = !bPlays;
		Pawn->GetQLMovement()->SetSpectator(!bPlays);
		Active += bPlays ? 1 : 0;
	}
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		if (!It->GetQLMovement()->IsSpectator())
		{
			DoRespawn(*It);
			It->GetQLMovement()->SetFrozen(true);
		}
	}
	Last2Period = -1;
	bLast2PlayerDamage = false;
	CountdownSecondShown = -1;
	QLState->SetLast2NextHit(0.0);
	QLState->SetAlivePlayers(CountAlive());
	// Clan Arena: g_roundWarmupDelay (Quake Live 10 s, frozen); Battle Royale: 3 s
	QLState->SetRound(Round, EQLRoundPhase::Countdown, Now + (bClanArena ? Rules.RoundWarmupDelayMs / 1000.0 : 3.0));
	QLState->MulticastCenterText(FString::Printf(TEXT("Round %d"), Round));
	Announce(EQLAnnounce::RoundBegins);
	QL_ECHO_LOG(TEXT("QLMATCH round %d: %d players"), Round, QLState->GetAlivePlayers());
}

void AQLGameMode::UpdateRounds(double Now)
{
	AQLGameState* QLState = GetGameState<AQLGameState>();
	switch (QLState->GetRoundPhase())
	{
	case EQLRoundPhase::Countdown:
	{
		const int32 Left = FMath::CeilToInt32(QLState->GetRoundPhaseEnd() - Now);
		if (Left != CountdownSecondShown && Left >= 1 && Left <= 3)
		{
			Announce(Left == 3 ? EQLAnnounce::Three : (Left == 2 ? EQLAnnounce::Two : EQLAnnounce::One));
		}
		CountdownSecondShown = Left;
		if (Now >= QLState->GetRoundPhaseEnd())
		{
			for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
			{
				It->GetQLMovement()->SetFrozen(false);
			}
			const int32 RoundTime = QLCvars::GetRules().RoundTimeLimit;
			QLState->SetRound(QLState->GetRoundNumber(), EQLRoundPhase::Fight, bClanArena && RoundTime > 0 ? Now + RoundTime : 0.0);
			Announce(EQLAnnounce::Fight);
			// a Battle Royale round of two: the last-two rule runs from the start
			if (bBattleRoyale && CountAlive() == 2)
			{
				Last2Period = 0;
				bLast2PlayerDamage = false;
				QLState->SetLast2NextHit(Now + QLCvars::GetRules().BrDamageDelay);
			}
		}
		break;
	}
	case EQLRoundPhase::Fight:
	{
		if (bClanArena)
		{
			UpdateTeamStatus();
			const int32 Red = QLState->GetTeamAlive(1);
			const int32 Blue = QLState->GetTeamAlive(2);
			if (Red == 0 || Blue == 0)
			{
				EndTeamRound(Red > 0 ? EQLTeam::Red : (Blue > 0 ? EQLTeam::Blue : EQLTeam::None)); // someone left the game
			}
			else if (QLState->GetRoundPhaseEnd() > 0.0 && Now >= QLState->GetRoundPhaseEnd())
			{
				// roundtimelimit (Quake Live): the team with more living players wins (g_roundDrawLivingCount 1), then the
				// one with more health + armor (g_roundDrawHealthCount 1), otherwise a draw
				const FQLRules Rules = QLCvars::GetRules();
				const int32 RedHealth = QLState->GetTeamHealth(1);
				const int32 BlueHealth = QLState->GetTeamHealth(2);
				EQLTeam Winner = EQLTeam::None;
				if (Rules.bRoundDrawLivingCount && Red != Blue)
				{
					Winner = Red > Blue ? EQLTeam::Red : EQLTeam::Blue;
				}
				else if (Rules.bRoundDrawHealthCount && RedHealth != BlueHealth)
				{
					Winner = RedHealth > BlueHealth ? EQLTeam::Red : EQLTeam::Blue;
				}
				EndTeamRound(Winner);
			}
			break;
		}
		AQLPawn* Last = nullptr;
		const int32 Alive = CountAlive(&Last);
		QLState->SetAlivePlayers(Alive);
		if (Alive <= 1)
		{
			EndRound(Last ? StateOf(Last) : nullptr); // someone left the game
			break;
		}
		UpdateLast2(Now);
		break;
	}
	case EQLRoundPhase::Over:
		if (Now >= QLState->GetRoundPhaseEnd())
		{
			const TArray<AQLPlayerState*> Ranked = RankedPlayers();
			if (bClanArena)
			{
				if (FMath::Max(RedRounds, BlueRounds) >= QLState->GetWinRounds())
				{
					EndMatch();
				}
				else
				{
					StartRound();
				}
			}
			else if (Ranked.Num() > 0 && Ranked[0]->GetScore() >= QLState->GetWinRounds())
			{
				EndMatch();
			}
			else
			{
				StartRound();
			}
		}
		break;
	default:
		break;
	}
}

void AQLGameMode::HandleRoundKill(AQLPawn* Victim, AQLPawn* Attacker)
{
	AQLGameState* QLState = GetGameState<AQLGameState>();
	if (QLState->GetRoundPhase() != EQLRoundPhase::Fight)
	{
		return;
	}
	if (bClanArena)
	{
		// the last team standing wins the round
		UpdateTeamStatus();
		const int32 Red = QLState->GetTeamAlive(1);
		const int32 Blue = QLState->GetTeamAlive(2);
		if (Red == 0 || Blue == 0)
		{
			EndTeamRound(Red > 0 ? EQLTeam::Red : (Blue > 0 ? EQLTeam::Blue : EQLTeam::None));
		}
		return;
	}
	AQLPawn* Last = nullptr;
	const int32 Alive = CountAlive(&Last);
	QLState->SetAlivePlayers(Alive);
	if (Alive == 2 && Last2Period < 0)
	{
		// the last-two rule starts: a penalty every br_damageDelay seconds against camping
		const FQLRules Rules = QLCvars::GetRules();
		Last2Period = 0;
		bLast2PlayerDamage = false;
		QLState->SetLast2NextHit(GetWorld()->GetTimeSeconds() + Rules.BrDamageDelay);
		QLState->MulticastCenterText(TEXT("Last two!"));
	}
	if (Alive <= 1)
	{
		// the killer of the second-to-last player wins the round; if that player died another way, the survivor
		AQLPlayerState* Winner = (Attacker && Attacker != Victim) ? StateOf(Attacker) : (Last ? StateOf(Last) : nullptr);
		EndRound(Winner);
	}
}

void AQLGameMode::UpdateTeamStatus()
{
	int32 Alive[3] = { 0, 0, 0 };
	int32 Health[3] = { 0, 0, 0 };
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		const int32 Team = static_cast<int32>(It->GetTeam());
		if (Team < 1 || Team > 2 || It->GetQLMovement()->IsSpectator() || It->GetCombat()->IsDead())
		{
			continue;
		}
		++Alive[Team];
		Health[Team] += FMath::Max(0, It->GetCombat()->GetHealth()) + FMath::Max(0, It->GetCombat()->GetArmor());
	}
	if (AQLGameState* QLState = GetGameState<AQLGameState>())
	{
		QLState->SetTeamStatus(Alive[1], Alive[2], Health[1], Health[2]);
		QLState->SetAlivePlayers(Alive[1] + Alive[2]);
	}
}

void AQLGameMode::EndTeamRound(EQLTeam Winner)
{
	AQLGameState* QLState = GetGameState<AQLGameState>();
	RedRounds += Winner == EQLTeam::Red ? 1 : 0;
	BlueRounds += Winner == EQLTeam::Blue ? 1 : 0;
	QLState->SetTeamScores(RedRounds, BlueRounds);
	Announce(Winner == EQLTeam::Red ? EQLAnnounce::RedWinsRound : (Winner == EQLTeam::Blue ? EQLAnnounce::BlueWinsRound : EQLAnnounce::RoundDraw));
	QLState->SetRound(QLState->GetRoundNumber(), EQLRoundPhase::Over, GetWorld()->GetTimeSeconds() + 3.0);
	QL_ECHO_LOG(TEXT("QLMATCH round %d: %s, red %d - blue %d"), QLState->GetRoundNumber(),
		Winner == EQLTeam::Red ? TEXT("red wins") : (Winner == EQLTeam::Blue ? TEXT("blue wins") : TEXT("draw")), RedRounds, BlueRounds);
}

void AQLGameMode::EndRound(AQLPlayerState* Winner)
{
	AQLGameState* QLState = GetGameState<AQLGameState>();
	if (Winner)
	{
		Winner->SetScore(Winner->GetScore() + 1.f);
		Winner->ForceNetUpdate();
		QLState->MulticastCenterText(FString::Printf(TEXT("%s wins the round"), *Winner->GetPlayerName()));
	}
	else
	{
		QLState->MulticastCenterText(TEXT("Round draw"));
	}
	Announce(EQLAnnounce::RoundOver);
	QLState->SetLast2NextHit(0.0);
	Last2Period = -1;
	QLState->SetRound(QLState->GetRoundNumber(), EQLRoundPhase::Over, GetWorld()->GetTimeSeconds() + 3.0);
	QL_ECHO_LOG(TEXT("QLMATCH round %d won by %s"), QLState->GetRoundNumber(), Winner ? *Winner->GetPlayerName() : TEXT("nobody"));
}

void AQLGameMode::UpdateLast2(double Now)
{
	AQLGameState* QLState = GetGameState<AQLGameState>();
	const double Next = QLState->GetLast2NextHit();
	if (Last2Period < 0 || Next <= 0.0 || Now < Next)
	{
		return;
	}
	const FQLRules Rules = QLCvars::GetRules();
	++Last2Period;
	// the first br_slapAfterPeriods periods hit only if the two did not fight, the next br_halfTimePeriods
	// always, after that every br_damageDelay / 2 seconds
	const bool bHit = Last2Period > Rules.BrSlapAfterPeriods || !bLast2PlayerDamage;
	if (bHit)
	{
		for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
		{
			if (!It->GetQLMovement()->IsSpectator() && !It->GetCombat()->IsDead())
			{
				It->GetCombat()->ServerSlap(Rules.BrLast2Damage);
			}
		}
		QLState->MulticastCenterText(FString::Printf(TEXT("Last two: %d damage each"), Rules.BrLast2Damage));
		QL_ECHO_LOG(TEXT("QLMATCH last two: penalty %d (period %d)"), Rules.BrLast2Damage, Last2Period);
	}
	const bool bHalf = Last2Period >= Rules.BrSlapAfterPeriods + Rules.BrHalfTimePeriods;
	QLState->SetLast2NextHit(Now + (bHalf ? Rules.BrDamageDelay * 0.5 : Rules.BrDamageDelay));
	bLast2PlayerDamage = false;
}

void AQLGameMode::OnRailShot(AQLPawn* Shooter, bool bHit)
{
	AQLPlayerState* State = StateOf(Shooter);
	if (!State)
	{
		return;
	}
	// two railgun hits in a row: "Impressive"
	State->RailStreak = bHit ? State->RailStreak + 1 : 0;
	if (State->RailStreak >= 2)
	{
		State->RailStreak = 0;
		AwardMedal(State, EQLMedal::Impressive, EQLAnnounce::Impressive);
	}
}

void AQLGameMode::OnMidair(AQLPawn* Shooter)
{
	AwardMedal(StateOf(Shooter), EQLMedal::Midair, EQLAnnounce::Midair);
}

void AQLGameMode::SpawnDummies(const FVector& EyeLocation, float Yaw, int32 Count)
{
	const FVector Forward = FRotator(0.f, Yaw, 0.f).Vector();
	const FVector Right = FRotator(0.f, Yaw + 90.f, 0.f).Vector();
	for (int32 I = 0; I < FMath::Clamp(Count, 1, 8); ++I)
	{
		// a row 384 u ahead, 96 u apart, on the floor below the eye (box center 4 u above the origin)
		const double Side = (I - (Count - 1) * 0.5) * 96.0;
		FVector Home = EyeLocation + (Forward * 384.0 + Right * Side) * QL::UnitScale;
		FHitResult Hit;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(QLDummyFloor), false);
		for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
		{
			Params.AddIgnoredActor(*It);
		}
		if (GetWorld()->LineTraceSingleByChannel(Hit, Home, Home - FVector(0.0, 0.0, 2048.0 * QL::UnitScale), ECC_Visibility, Params))
		{
			Home = Hit.ImpactPoint + FVector(0.0, 0.0, (28.0 + 0.5) * QL::UnitScale);
		}
		FActorSpawnParameters SpawnParams;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AQLPawn* Dummy = GetWorld()->SpawnActor<AQLPawn>(AQLPawn::StaticClass(), FTransform(Home), SpawnParams);
		if (!Dummy)
		{
			continue;
		}
		const float FaceYaw = Yaw + 180.f;
		Dummy->MakeDummy(NextDummyId++, Home, FaceYaw);
		if (QLCvars::IsTeamGameType())
		{
			// team modes: the dummies play against the team of whoever spawned them
			EQLTeam Spawner = EQLTeam::Red;
			for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
			{
				if (!It->IsDummy() && FVector::Dist(It->GetActorLocation(), EyeLocation) < 200.0 * QL::UnitScale)
				{
					Spawner = It->GetTeam();
				}
			}
			Dummy->SetDummyTeam(Spawner == EQLTeam::Blue ? EQLTeam::Red : EQLTeam::Blue);
		}
		Dummy->SpawnAt(Home, FaceYaw);
		UE_LOG(LogQL, Display, TEXT("%s spawned"), *Dummy->GetDisplayName());
	}
}

// -------------------------------------------------------------------------------------------------
// Bots (pass 10)

AQLBotController* AQLGameMode::AddBot(int32 Skill, const FString& WantedName)
{
	UWorld* World = GetWorld();
	AQLGameState* QLState = GetGameState<AQLGameState>();
	if (!World || !QLState)
	{
		return nullptr;
	}
	// the named personality, else the first one not in the game yet
	TSet<FString> Taken;
	for (const APlayerState* State : QLState->PlayerArray)
	{
		Taken.Add(State->GetPlayerName());
	}
	int32 Profile = -1;
	for (int32 I = 0; I < AQLBotController::NumProfiles() && Profile < 0; ++I)
	{
		const FString Name = AQLBotController::GetProfile(I).Name;
		if (!WantedName.IsEmpty() ? Name.Equals(WantedName, ESearchCase::IgnoreCase) : !Taken.Contains(Name))
		{
			Profile = I;
		}
	}
	if (Profile < 0)
	{
		Profile = BotsAdded % AQLBotController::NumProfiles();
	}
	++BotsAdded;
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AQLBotController* Bot = World->SpawnActor<AQLBotController>(AQLBotController::StaticClass(), Params);
	if (Bot)
	{
		Bot->InitPlayerState(); // a player state like a human's (scoreboard, teams, match)
	}
	AQLPlayerState* State = Bot ? Bot->GetPlayerState<AQLPlayerState>() : nullptr;
	if (!State)
	{
		if (Bot)
		{
			Bot->Destroy();
		}
		return nullptr;
	}
	// its own player id like a human's (entity ids, spectator order, team leader); bots got 0 each otherwise
	if (GameSession && State->GetPlayerId() == 0)
	{
		State->SetPlayerId(GameSession->GetNextPlayerID());
	}
	Bot->Setup(Profile, Skill);
	FString Name = AQLBotController::GetProfile(Profile).Name;
	for (int32 Suffix = 2; Taken.Contains(Name); ++Suffix)
	{
		Name = FString::Printf(TEXT("%s%d"), AQLBotController::GetProfile(Profile).Name, Suffix);
	}
	State->SetPlayerName(Name);
	State->SetIsABot(true);
	State->JoinTime = World->GetTimeSeconds();
	if (QLCvars::IsTeamGameType())
	{
		State->Team = SmallerTeam();
	}
	RestartPlayer(Bot);
	// Battle Royale: who joins during the match waits for the next round
	AQLPawn* Pawn = Cast<AQLPawn>(Bot->GetPawn());
	if (bBattleRoyale && QLState->GetMatchState() == EQLMatchState::Playing && Pawn)
	{
		State->bQueued = true;
		Pawn->GetQLMovement()->SetSpectator(true);
	}
	QLState->MulticastObituary(FString::Printf(TEXT("%s (bot, skill %d) entered the game"), *Name, Bot->GetSkill()));
	UE_LOG(LogQL, Display, TEXT("Bot %s added, skill %d"), *Name, Bot->GetSkill());
	return Bot;
}

int32 AQLGameMode::KickBot(const FString& Name)
{
	TArray<AQLBotController*> Bots;
	for (TActorIterator<AQLBotController> It(GetWorld()); It; ++It)
	{
		const FString BotName = It->PlayerState ? It->PlayerState->GetPlayerName() : FString();
		if (Name.Equals(TEXT("all"), ESearchCase::IgnoreCase) || Name.IsEmpty() || BotName.Equals(Name, ESearchCase::IgnoreCase))
		{
			Bots.Add(*It);
		}
	}
	if (Name.IsEmpty() && Bots.Num() > 1)
	{
		Bots.RemoveAt(0, Bots.Num() - 1); // the newest
	}
	for (AQLBotController* Bot : Bots)
	{
		UE_LOG(LogQL, Display, TEXT("Bot %s removed"), Bot->PlayerState ? *Bot->PlayerState->GetPlayerName() : TEXT("?"));
		FilledBots.Remove(Bot);
		if (APawn* Pawn = Bot->GetPawn())
		{
			Pawn->Destroy();
		}
		Bot->Destroy(); // logs out and removes its player state
	}
	return Bots.Num();
}

void AQLGameMode::UpdateBotCount()
{
	// bot_count: the bots the server keeps (on top of the ones added with addbot)
	if (bMenuBackdrop)
	{
		return;
	}
	FilledBots.RemoveAll([](const TWeakObjectPtr<AQLBotController>& Bot) { return !Bot.IsValid(); });
	const int32 Wanted = QLCvars::BotCount();
	if (FilledBots.Num() < Wanted)
	{
		if (AQLBotController* Bot = AddBot(QLCvars::BotSkill(), FString()))
		{
			FilledBots.Add(Bot);
		}
	}
	else if (FilledBots.Num() > Wanted && FilledBots.Last().IsValid())
	{
		KickBot(FilledBots.Last()->PlayerState ? FilledBots.Last()->PlayerState->GetPlayerName() : FString());
	}
}

void AQLGameMode::Logout(AController* Exiting)
{
	if (const APlayerController* Leaving = Cast<APlayerController>(Exiting); Leaving && Leaving->PlayerState && !QLDiag::IsHiddenHost(Leaving))
	{
		QLDiag::Line(FString::Printf(TEXT("QLJOIN %s disconnected"), *Leaving->PlayerState->GetPlayerName()));
	}
	PingSamples.Remove(Exiting);
	Super::Logout(Exiting);
}

float AQLGameMode::AveragePing(AController* Player) const
{
	const TArray<float>* Samples = PingSamples.Find(Player);
	if (!Samples || Samples->Num() == 0)
	{
		return 0.f;
	}
	float Sum = 0.f;
	for (const float P : *Samples)
	{
		Sum += P;
	}
	return Sum / Samples->Num();
}

void AQLGameMode::CheckPings()
{
	const int32 MaxPing = QLCvars::MaxPing();
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		APlayerController* Player = It->Get();
		if (!Player || Player->IsLocalController() || !Player->PlayerState)
		{
			continue; // the host has no ping
		}
		TArray<float>& Samples = PingSamples.FindOrAdd(Player);
		Samples.Add(Player->PlayerState->GetPingInMilliseconds());
		if (Samples.Num() > 10)
		{
			Samples.RemoveAt(0);
		}
		AQLPawn* QLPawn = Cast<AQLPawn>(Player->GetPawn());
		if (MaxPing <= 0 || Samples.Num() < 10 || !QLPawn || QLPawn->GetQLMovement()->IsSpectator())
		{
			continue;
		}
		const float Average = AveragePing(Player);
		if (Average >= MaxPing)
		{
			QLPawn->GetQLMovement()->SetSpectator(true);
			Player->ClientMessage(FString::Printf(TEXT("Moved to spectators: your ping %.0f ms is at or above sv_maxPing %d. Type 'join' to try again."), Average, MaxPing));
			UE_LOG(LogQL, Display, TEXT("Player %d moved to spectators (ping %.0f ms >= %d)"), QLPawn->GetEntityId(), Average, MaxPing);
		}
	}
}

void AQLGameMode::RequestJoin(APlayerController* Player)
{
	if (QLDiag::IsHiddenHost(Player))
	{
		return; // the server software's own player never plays
	}
	AQLPawn* QLPawn = Player ? Cast<AQLPawn>(Player->GetPawn()) : nullptr;
	if (!QLPawn || !QLPawn->GetQLMovement()->IsSpectator())
	{
		return;
	}
	const int32 MaxPing = QLCvars::MaxPing();
	const float Average = AveragePing(Player);
	if (MaxPing > 0 && Average >= MaxPing)
	{
		Player->ClientMessage(FString::Printf(TEXT("Your ping %.0f ms is still at or above sv_maxPing %d."), Average, MaxPing));
		return;
	}
	if (QLCvars::IsTeamGameType())
	{
		ChangeTeam(Player, TEXT("auto")); // team modes: "join" picks the smaller team
		return;
	}
	QLPawn->GetQLMovement()->SetSpectator(false);
	RespawnPlayer(QLPawn);
}

// -------------------------------------------------------------------------------------------------
// Chat, votes, map rotation

void AQLGameMode::BroadcastMessage(const FString& Text)
{
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		if (AQLPlayerController* PC = Cast<AQLPlayerController>(It->Get()))
		{
			PC->ClientChat(Text, 2);
		}
	}
	QL_ECHO_LOG(TEXT("QLCHAT server: %s"), *Text);
}

void AQLGameMode::Chat(APlayerController* From, const FString& Text, bool bTeam)
{
	const AQLPlayerState* Sender = From ? From->GetPlayerState<AQLPlayerState>() : nullptr;
	FString Clean = Text.Replace(TEXT("\n"), TEXT(" ")).Replace(TEXT("\r"), TEXT(" ")).TrimStartAndEnd().Left(150);
	if (!Sender || Clean.IsEmpty())
	{
		return;
	}
	const AQLGameState* QLState = GetGameState<AQLGameState>();
	const bool bSpectator = Sender->bQueued;
	// say_team only means something in team modes (and among the spectators)
	const bool bTeamOnly = bTeam && ((QLState && QLState->IsTeamMode()) || bSpectator);
	// team chat names where the sender is, like Quake: the map's nearest target_location ("(name) (Rail Room): ...")
	FString Where;
	if (bTeamOnly && !bSpectator && From->GetPawn())
	{
		for (TActorIterator<AQLBspMap> It(GetWorld()); It && Where.IsEmpty(); ++It)
		{
			Where = It->LocationName(QL::ToQuake(From->GetPawn()->GetActorLocation()));
		}
	}
	const FString Line = !bTeamOnly ? FString::Printf(TEXT("%s^7: ^2%s"), *Sender->GetPlayerName(), *Clean)
		: Where.IsEmpty() ? FString::Printf(TEXT("(%s^7): ^5%s"), *Sender->GetPlayerName(), *Clean)
		: FString::Printf(TEXT("(%s^7) (%s^7): ^5%s"), *Sender->GetPlayerName(), *Where, *Clean);
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		AQLPlayerController* PC = Cast<AQLPlayerController>(It->Get());
		const AQLPlayerState* Receiver = PC ? PC->GetPlayerState<AQLPlayerState>() : nullptr;
		if (!PC || !Receiver)
		{
			continue;
		}
		if (bTeamOnly)
		{
			const bool bReceiverSpec = Receiver->bQueued;
			if (bSpectator ? !bReceiverSpec : (bReceiverSpec || Receiver->Team != Sender->Team))
			{
				continue;
			}
		}
		PC->ClientChat(Line, bTeamOnly ? 1 : 0);
	}
	QL_ECHO_LOG(TEXT("QLCHAT %s%s: %s"), bTeamOnly ? TEXT("(team) ") : TEXT(""), *QLChat::StripColors(Sender->GetPlayerName()), *Clean);
}

namespace
{
	// players who may vote: humans (bots don't)
	int32 CountVoters(UWorld* World)
	{
		int32 Count = 0;
		for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
		{
			const APlayerController* PC = It->Get();
			// not the bots and not the server software's own hidden player (alone, the caller's yes passes the vote)
			Count += PC && PC->PlayerState && !PC->PlayerState->IsABot() && !QLDiag::IsHiddenHost(PC) ? 1 : 0;
		}
		return FMath::Max(Count, 1);
	}

	// a player by (part of) the name, without colors and case; null if none or more than one
	APlayerController* FindPlayer(UWorld* World, const FString& Name)
	{
		const FString Wanted = QLChat::StripColors(Name).ToLower();
		APlayerController* Exact = nullptr;
		APlayerController* Partial = nullptr;
		int32 Partials = 0;
		for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
		{
			APlayerController* PC = It->Get();
			if (!PC || !PC->PlayerState)
			{
				continue;
			}
			const FString Have = QLChat::StripColors(PC->PlayerState->GetPlayerName()).ToLower();
			if (Have == Wanted)
			{
				Exact = PC;
			}
			else if (Have.Contains(Wanted))
			{
				Partial = PC;
				++Partials;
			}
		}
		return Exact ? Exact : (Partials == 1 ? Partial : nullptr);
	}
}

void AQLGameMode::CallVote(APlayerController* Caller, const FString& Args)
{
	AQLPlayerController* PC = Cast<AQLPlayerController>(Caller);
	AQLGameState* QLState = GetGameState<AQLGameState>();
	if (!PC || !QLState)
	{
		return;
	}
	auto Refuse = [PC](const FString& Why) { PC->ClientChat(Why, 2); };
	if (!QLCvars::AllowVote())
	{
		Refuse(TEXT("Voting is not allowed on this server."));
		return;
	}
	if (!VoteCommand.IsEmpty())
	{
		Refuse(TEXT("A vote is already in progress."));
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	if (Now - VoteCalledAt < QLCvars::VoteDelay())
	{
		Refuse(FString::Printf(TEXT("Wait %d s before the next vote."), FMath::CeilToInt32(QLCvars::VoteDelay() - (Now - VoteCalledAt))));
		return;
	}
	TArray<FString> Parts;
	Args.ParseIntoArrayWS(Parts);
	const FString What = Parts.Num() > 0 ? Parts[0].ToLower() : FString();
	FString Command, Display;
	if (What == TEXT("map") && Parts.Num() >= 2)
	{
		FString Why;
		if (!MapCommand(Parts, Command, Display, Why))
		{
			Refuse(Why);
			return;
		}
	}
	else if (What == TEXT("kick") && Parts.Num() >= 2)
	{
		const FString Name = Args.Mid(Args.Find(Parts[1]));
		APlayerController* Target = FindPlayer(GetWorld(), Name);
		if (!Target)
		{
			Refuse(FString::Printf(TEXT("No (single) player called %s."), *Name));
			return;
		}
		Command = FString::Printf(TEXT("#kick %s"), *Target->PlayerState->GetPlayerName());
		Display = FString::Printf(TEXT("kick %s"), *QLChat::StripColors(Target->PlayerState->GetPlayerName()));
	}
	else if ((What == TEXT("fraglimit") || What == TEXT("timelimit")) && Parts.Num() >= 2 && Parts[1].IsNumeric())
	{
		const int32 Value = FMath::Clamp(FCString::Atoi(*Parts[1]), 0, What == TEXT("fraglimit") ? 999 : 120);
		Command = FString::Printf(TEXT("%s %d"), *What, Value);
		Display = Command;
	}
	else if (What == TEXT("map_restart"))
	{
		Command = TEXT("#map_restart");
		Display = TEXT("map_restart");
	}
	else if (What == TEXT("nextmap"))
	{
		Command = TEXT("#nextmap");
		Display = TEXT("nextmap");
	}
	else
	{
		Refuse(TEXT("callvote map <name> [factory] | kick <player> | fraglimit <n> | timelimit <min> | map_restart | nextmap"));
		return;
	}
	VoteCommand = Command;
	VoteEndTime = Now + QLCvars::VoteTime();
	VoteCalledAt = Now;
	VoteBallots.Reset();
	VoteBallots.Add(PC, true); // the caller votes yes
	QLState->SetVote(Display, 1, 0, VoteEndTime);
	QLState->ForceNetUpdate();
	BroadcastMessage(FString::Printf(TEXT("%s^7 called a vote: %s"), *PC->PlayerState->GetPlayerName(), *Display));
	if (GetNetMode() != NM_DedicatedServer)
	{
		QLAnnouncer::Play(GetWorld(), EQLAnnounce::VoteNow); // the listen server's own player (clients: OnRep_Vote)
	}
	UpdateVote(Now);
}

void AQLGameMode::CastVote(APlayerController* Voter, bool bYes)
{
	AQLPlayerController* PC = Cast<AQLPlayerController>(Voter);
	if (!PC)
	{
		return;
	}
	if (VoteCommand.IsEmpty())
	{
		PC->ClientChat(TEXT("No vote in progress."), 2);
		return;
	}
	if (VoteBallots.Contains(PC))
	{
		PC->ClientChat(TEXT("Vote already cast."), 2);
		return;
	}
	VoteBallots.Add(PC, bYes);
	PC->ClientChat(TEXT("Vote cast."), 2);
	UpdateVote(GetWorld()->GetTimeSeconds());
}

bool AQLGameMode::MapCommand(const TArray<FString>& Parts, FString& OutCommand, FString& OutDisplay, FString& OutWhy) const
{
	if (Parts.Num() < 2)
	{
		OutWhy = TEXT("map <name> [mode]");
		return false;
	}
	const FString Map = Parts[1].ToLower();
	if (!FQLQuakeFS::Get().HasMap(Map))
	{
		OutWhy = FString::Printf(TEXT("No map %s on this server."), *Map);
		return false;
	}
	// everything after the map is the game mode ("cv map evolution ca vamp")
	FString Factory = FQLFactories::Get().GetCurrentId();
	if (Parts.Num() >= 3)
	{
		const FQLFactory* Found = FQLFactories::Get().Resolve(FString::Join(TArray<FString>(Parts.GetData() + 2, Parts.Num() - 2), TEXT(" ")), &OutWhy);
		if (!Found)
		{
			return false;
		}
		Factory = Found->Id;
	}
	OutCommand = Factory.IsEmpty() ? FString::Printf(TEXT("map %s"), *Map) : FString::Printf(TEXT("map %s %s"), *Map, *Factory);
	OutDisplay = Parts.Num() >= 3 ? FString::Printf(TEXT("map %s %s"), *Map, *Factory) : FString::Printf(TEXT("map %s"), *Map);
	return true;
}

void AQLGameMode::AdminCommand(APlayerController* Admin, const FString& Line)
{
	AQLPlayerController* PC = Cast<AQLPlayerController>(Admin);
	if (!PC)
	{
		return;
	}
	auto Reply = [PC](const FString& Text) { PC->ClientChat(Text, 2); };
	const FString AdminName = PC->PlayerState ? PC->PlayerState->GetPlayerName() : FString(TEXT("admin"));
	auto Announce = [this, &AdminName](const FString& Text) { BroadcastMessage(FString::Printf(TEXT("%s^7 (admin): %s"), *AdminName, *Text)); };
	TArray<FString> Parts;
	Line.ParseIntoArrayWS(Parts);
	const FString What = Parts.Num() > 0 ? Parts[0].ToLower() : FString();
	// the words after the command, as typed
	const FString Rest = Parts.Num() > 1 ? Line.TrimStart().Mid(Parts[0].Len()).TrimStartAndEnd() : FString();
	QL_ECHO_LOG(TEXT("QLCHAT admin %s: %s"), *QLChat::StripColors(AdminName), *Line);

	if (What == TEXT("map") && Parts.Num() >= 2)
	{
		FString Command, Display, Why;
		if (!MapCommand(Parts, Command, Display, Why))
		{
			Reply(Why);
			return;
		}
		Announce(Display);
		GEngine->Exec(GetWorld(), *Command);
	}
	else if (What == TEXT("kick") && !Rest.IsEmpty())
	{
		// a player by id (status, scoreboard) or by (part of) the name; a bot by its name
		APlayerController* Target = nullptr;
		FString List;
		for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
		{
			APlayerController* Other = It->Get();
			if (!Other || !Other->PlayerState || QLDiag::IsHiddenHost(Other))
			{
				continue;
			}
			List += FString::Printf(TEXT("  %d %s"), Other->PlayerState->GetPlayerId(), *QLChat::StripColors(Other->PlayerState->GetPlayerName()));
			if (Rest.IsNumeric() && Other->PlayerState->GetPlayerId() == FCString::Atoi(*Rest))
			{
				Target = Other;
			}
		}
		if (!Target && !Rest.IsNumeric())
		{
			Target = FindPlayer(GetWorld(), Rest);
		}
		if (!Target)
		{
			if (!Rest.IsNumeric() && KickBot(Rest) > 0)
			{
				Announce(FString::Printf(TEXT("kick %s"), *Rest));
				return;
			}
			Reply(FString::Printf(TEXT("!kick <player id | name>: no (single) player %s.%s"), *Rest, *List));
			return;
		}
		if (QLDiag::IsHiddenHost(Target) || (GetNetMode() != NM_DedicatedServer && Target->IsLocalController()))
		{
			Reply(TEXT("The host cannot be kicked."));
			return;
		}
		Announce(FString::Printf(TEXT("kick %s"), *QLChat::StripColors(Target->PlayerState->GetPlayerName())));
		if (GameSession)
		{
			GameSession->KickPlayer(Target, FText::FromString(TEXT("Kicked by the admin.")));
		}
	}
	else if (What == TEXT("restart"))
	{
		Announce(TEXT("restart"));
		BackToWarmup();
	}
	else if (What == TEXT("nextmap"))
	{
		if (RotateMap())
		{
			Announce(TEXT("nextmap"));
		}
		else
		{
			Reply(TEXT("No map rotation on this server (sv_mapRotation / sv_mapPoolFile)."));
		}
	}
	else if (What == TEXT("addbot"))
	{
		// a number is the skill, a word the name (like the console's addbot)
		int32 Skill = QLCvars::BotSkill();
		FString Name;
		for (int32 I = 1; I < Parts.Num(); ++I)
		{
			if (Parts[I].IsNumeric())
			{
				Skill = FMath::Clamp(FCString::Atoi(*Parts[I]), 1, 5);
			}
			else
			{
				Name = Parts[I];
			}
		}
		AQLBotController* Bot = AddBot(Skill, Name);
		if (!Bot)
		{
			Reply(TEXT("!addbot: no bot could be added."));
			return;
		}
		Announce(FString::Printf(TEXT("addbot %s (skill %d)"), Bot->PlayerState ? *QLChat::StripColors(Bot->PlayerState->GetPlayerName()) : *Name, Skill));
	}
	else if (What == TEXT("kickbots"))
	{
		// every bot, and bot_count 0 so the server does not fill them up again
		if (IConsoleVariable* BotCount = IConsoleManager::Get().FindConsoleVariable(TEXT("bot_count")))
		{
			BotCount->Set(TEXT("0"), ECVF_SetByConsole);
		}
		const int32 Kicked = KickBot(TEXT("all"));
		Announce(FString::Printf(TEXT("kickbots (%d removed, bot_count 0)"), Kicked));
	}
	else if (What == TEXT("rcon") && !Rest.IsEmpty())
	{
		// like typed into the server console; what it prints comes back to the admin
		TArray<FString> Lines;
		QLDiag::Rcon(GetWorld(), Rest, Lines);
		Reply(TEXT("rcon: ") + Rest);
		const int32 Shown = FMath::Min(Lines.Num(), 40);
		for (int32 I = 0; I < Shown; ++I)
		{
			Reply(TEXT("  ") + Lines[I]);
		}
		if (Lines.Num() > Shown)
		{
			Reply(FString::Printf(TEXT("  ... %d more lines in the server log"), Lines.Num() - Shown));
		}
	}
	else
	{
		Reply(TEXT("Admin: !map <map> [mode] | !kick <player id | name> | !restart | !nextmap | !addbot [skill] [name] | !kickbots | !rcon <command>"));
	}
}

void AQLGameMode::UpdateVote(double Now)
{
	AQLGameState* QLState = GetGameState<AQLGameState>();
	if (VoteCommand.IsEmpty() || !QLState)
	{
		return;
	}
	int32 Yes = 0, No = 0;
	for (const TPair<TWeakObjectPtr<APlayerController>, bool>& Ballot : VoteBallots)
	{
		if (Ballot.Key.IsValid())
		{
			(Ballot.Value ? Yes : No) += 1;
		}
	}
	if (Yes != QLState->GetVoteYes() || No != QLState->GetVoteNo())
	{
		QLState->SetVote(QLState->GetVoteText(), Yes, No, VoteEndTime);
		QLState->ForceNetUpdate();
	}
	// like Quake: passed with more than half of all players, failed when that can no longer happen or the time is up
	const int32 Voters = CountVoters(GetWorld());
	if (Yes * 2 > Voters)
	{
		EndVote(true);
	}
	else if (No * 2 >= Voters || Now >= VoteEndTime)
	{
		EndVote(false);
	}
}

void AQLGameMode::EndVote(bool bPassed)
{
	const FString Command = VoteCommand;
	VoteCommand.Reset();
	VoteBallots.Reset();
	if (AQLGameState* QLState = GetGameState<AQLGameState>())
	{
		QLState->SetVote(FString(), 0, 0, 0.0);
		QLState->ForceNetUpdate();
	}
	BroadcastMessage(bPassed ? TEXT("Vote passed.") : TEXT("Vote failed."));
	if (AQLGameState* QLState = GetGameState<AQLGameState>())
	{
		QLState->SetVoteResult(bPassed); // "vote passed" / "vote failed" on every machine
	}
	if (!bPassed)
	{
		return;
	}
	QL_ECHO_LOG(TEXT("QLCHAT vote runs: %s"), *Command);
	if (Command.StartsWith(TEXT("#kick ")))
	{
		if (APlayerController* Target = FindPlayer(GetWorld(), Command.Mid(6)))
		{
			if (GameSession && (GetNetMode() == NM_DedicatedServer || !Target->IsLocalController())) // never the listen server's host
			{
				GameSession->KickPlayer(Target, FText::FromString(TEXT("Kicked by vote.")));
			}
		}
	}
	else if (Command == TEXT("#map_restart"))
	{
		BackToWarmup();
	}
	else if (Command == TEXT("#nextmap"))
	{
		if (!RotateMap())
		{
			BroadcastMessage(TEXT("No map rotation on this server (sv_mapRotation / sv_mapPoolFile)."));
		}
	}
	else
	{
		// map, fraglimit, timelimit: the console commands of the server
		GEngine->Exec(GetWorld(), *Command);
	}
}

bool AQLGameMode::RotateMap()
{
	if (bMapChangeStarted)
	{
		return true;
	}
	// the entries: "map" or "map|factory"
	TArray<FString> Entries;
	const FString Rotation = QLCvars::MapRotation();
	if (!Rotation.IsEmpty())
	{
		Rotation.ParseIntoArrayWS(Entries);
	}
	else
	{
		const FString File = QLCvars::MapPoolFile();
		FString Text;
		if (!File.IsEmpty() && FFileHelper::LoadFileToString(Text, *FPaths::Combine(QLConfig::ConfigDir(), File)))
		{
			TArray<FString> Lines;
			Text.ParseIntoArrayLines(Lines);
			for (const FString& Raw : Lines)
			{
				const FString Line = Raw.TrimStartAndEnd();
				if (!Line.IsEmpty() && !Line.StartsWith(TEXT("#")) && !Line.StartsWith(TEXT("//")))
				{
					Entries.Add(Line);
				}
			}
		}
	}
	if (Entries.Num() == 0)
	{
		return false;
	}
	const FString Current = FString(GetWorld()->URL.GetOption(TEXT("bsp="), TEXT(""))).ToLower();
	int32 Index = -1;
	for (int32 I = 0; I < Entries.Num(); ++I)
	{
		FString Map, Factory;
		if (!Entries[I].Split(TEXT("|"), &Map, &Factory))
		{
			Map = Entries[I];
		}
		if (Map.ToLower() == Current)
		{
			Index = I;
			break;
		}
	}
	// the next entry whose map this server has (a pool may list workshop maps that are not installed here)
	FString Map, Factory;
	for (int32 Step = 1; Step <= Entries.Num(); ++Step)
	{
		const FString Next = Entries[(Index + Step) % Entries.Num()];
		if (!Next.Split(TEXT("|"), &Map, &Factory))
		{
			Map = Next;
			Factory = FQLFactories::Get().GetCurrentId();
		}
		Map.TrimStartAndEndInline();
		Factory.TrimStartAndEndInline();
		if (FQLQuakeFS::Get().HasMap(Map) || FPackageName::DoesPackageExist(FString::Printf(TEXT("/Game/Maps/%s"), *Map)))
		{
			break;
		}
		QL_ECHO_LOG(TEXT("QLMATCH rotation: map %s is not installed, skipped"), *Map);
		Map.Reset();
	}
	if (Map.IsEmpty())
	{
		return false;
	}
	if (Entries.Num() == 1 && Map.ToLower() == Current && Factory == FQLFactories::Get().GetCurrentId())
	{
		return false; // only this map: a new warmup here
	}
	bMapChangeStarted = true;
	BroadcastMessage(FString::Printf(TEXT("Next map: %s"), *Map));
	GEngine->Exec(GetWorld(), *(Factory.IsEmpty() ? FString::Printf(TEXT("map %s"), *Map) : FString::Printf(TEXT("map %s %s"), *Map, *Factory)));
	return true;
}

void AQLGameMode::FinishRace(AQLPlayerState* State, double Now)
{
	const double Ms = (Now - State->RaceStart) * 1000.0;
	const bool bBest = State->RaceBest <= 0.0 || Ms < State->RaceBest;
	State->RaceLast = Ms;
	if (bBest)
	{
		State->RaceBest = Ms;
	}
	State->RaceStart = 0.0;
	State->RaceNext = 0;
	State->ForceNetUpdate();
	const int32 Whole = FMath::FloorToInt32(Ms / 1000.0);
	BroadcastMessage(FString::Printf(TEXT("%s^7 finished in ^3%d:%02d.%03d%s"), *State->GetPlayerName(), Whole / 60, Whole % 60,
		FMath::FloorToInt32(FMath::Fmod(Ms, 1000.0)), bBest ? TEXT(" ^2(personal best)") : TEXT("")));
}

void AQLGameMode::UpdateTimerRace(const AQLBspMap* Map, double Now)
{
	// defrag timers: inside the start trigger the clock starts over (it runs from leaving it), every checkpoint counts
	// once, the finish stops it; RaceNext = 1 + the checkpoints passed (the HUD's "n / checkpoints + 1")
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		AQLPawn* Pawn = *It;
		AQLPlayerState* State = StateOf(Pawn);
		const UQLMovementComponent* Movement = Pawn->GetQLMovement();
		if (!State || !Movement || Movement->GetMoveState().Type != QMove::PmType::Normal || (Pawn->GetCombat() && Pawn->GetCombat()->IsDead()))
		{
			continue;
		}
		const QMove::Vec3 O = Movement->GetMoveState().Origin;
		const FBox Player(FVector(O.X - 15.0, O.Y - 15.0, O.Z - 24.0), FVector(O.X + 15.0, O.Y + 15.0, O.Z + 32.0));
		TSet<int32>& Done = RaceCheckpointsDone.FindOrAdd(State);
		for (const AQLBspMap::FRaceVolume& Volume : Map->GetRaceVolumes())
		{
			if (!Volume.Box.Intersect(Player))
			{
				continue;
			}
			if (Volume.Kind == 0)
			{
				State->RaceStart = Now;
				State->RaceNext = 1;
				Done.Reset();
			}
			else if (State->RaceStart > 0.0 && Volume.Kind == 1 && !Done.Contains(Volume.Checkpoint))
			{
				Done.Add(Volume.Checkpoint);
				State->RaceNext = 1 + Done.Num();
			}
			else if (State->RaceStart > 0.0 && Volume.Kind == 2)
			{
				FinishRace(State, Now);
				Done.Reset();
				break;
			}
		}
	}
}

void AQLGameMode::UpdateRace(double Now)
{
	TActorIterator<AQLBspMap> First(GetWorld());
	const AQLBspMap* Map = First ? *First : nullptr;
	if (Map && Map->GetRacePoints().Num() < 2 && Map->GetRaceStageCount() > 0)
	{
		UpdateTimerRace(Map, Now);
		return;
	}
	const TArray<FVector>* Points = Map ? &Map->GetRacePoints() : nullptr;
	if (!Points || Points->Num() < 2)
	{
		return;
	}
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		AQLPawn* Pawn = *It;
		AQLPlayerState* State = StateOf(Pawn);
		const UQLMovementComponent* Movement = Pawn->GetQLMovement();
		if (!State || !Movement || Movement->GetMoveState().Type != QMove::PmType::Normal || (Pawn->GetCombat() && Pawn->GetCombat()->IsDead()))
		{
			continue;
		}
		const QMove::Vec3 O = Movement->GetMoveState().Origin;
		const FVector At(O.X, O.Y, O.Z);
		auto Near = [&](int32 Index) { return FVector::DistSquared(At, (*Points)[Index]) < FMath::Square(RacePointRadius); };
		if (Near(0))
		{
			// at the start: the clock runs from when the player leaves it (touching it again starts over)
			State->RaceStart = Now;
			State->RaceNext = 1;
			continue;
		}
		if (State->RaceStart <= 0.0 || State->RaceNext <= 0 || State->RaceNext >= Points->Num() || !Near(State->RaceNext))
		{
			continue;
		}
		if (++State->RaceNext < Points->Num())
		{
			continue; // a checkpoint
		}
		FinishRace(State, Now); // the finish
	}
}

namespace
{
	// test: "testrace" (offline) checks the race rules on the local player: a dummy spawned into the player (no
	// telefrag in race), the dummy's rocket at the player's feet (no push in race), the player's own rocket (pushes)
	FAutoConsoleCommandWithWorldAndArgs TestRaceCommand(TEXT("testrace"), TEXT("Test: telefrag and rocket pushes between players (race: none)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			AQLGameMode* GameMode = World ? World->GetAuthGameMode<AQLGameMode>() : nullptr;
			APlayerController* Player = World ? World->GetFirstPlayerController() : nullptr;
			AQLPawn* Pawn = Player ? Cast<AQLPawn>(Player->GetPawn()) : nullptr;
			if (!GameMode || !Pawn || Pawn->GetQLMovement()->IsSpectator() || Pawn->GetCombat()->IsDead())
			{
				UE_LOG(LogQL, Display, TEXT("QLTEST race: needs a living local player on the server"));
				return;
			}
			const QMove::PlayerMoveState& S = Pawn->GetQLMovement()->GetMoveState();
			const QMove::Vec3 Feet = S.Origin + QMove::Vec3(0.f, 0.f, QMove::Box::MinsZ + 1.f);
			GameMode->SpawnDummies(QL::ToUE(S.Origin + QMove::Vec3(0.f, 0.f, S.ViewHeight)), S.ViewYaw, 1);
			AQLPawn* Dummy = nullptr;
			for (TActorIterator<AQLPawn> It(World); It; ++It)
			{
				Dummy = It->IsDummy() ? *It : Dummy; // the newest one comes last
			}
			if (!Dummy)
			{
				UE_LOG(LogQL, Display, TEXT("QLTEST race: no dummy"));
				return;
			}
			// the dummy respawns right inside the player
			Dummy->SpawnAt(Pawn->GetActorLocation(), S.ViewYaw);
			Dummy->GetCombat()->ServerTelefragOthers();
			const bool bAlive = !Pawn->GetCombat()->IsDead();
			float OtherPush = -1.f, OwnPush = -1.f;
			if (bAlive)
			{
				const QMove::Vec3 Before = S.Velocity;
				Dummy->GetCombat()->TestExplosionAt(Feet, static_cast<uint8>(QMove::Weapon::RocketLauncher));
				OtherPush = QMove::Length(S.Velocity - Before);
				const QMove::Vec3 Mid = S.Velocity;
				Pawn->GetCombat()->TestExplosionAt(Feet, static_cast<uint8>(QMove::Weapon::RocketLauncher));
				OwnPush = QMove::Length(S.Velocity - Mid);
			}
			const AQLGameState* State = World->GetGameState<AQLGameState>();
			const bool bRace = State && State->IsRace();
			const bool bPass = bRace ? (bAlive && OtherPush == 0.f && OwnPush > 100.f) : !bAlive;
			UE_LOG(LogQL, Display, TEXT("QLTEST race %s: %s - player %s after the dummy spawned into it, the dummy's rocket pushed %.0f u/s, the own rocket %.0f u/s"),
				bRace ? TEXT("on") : TEXT("off"), bPass ? TEXT("PASS") : TEXT("FAIL"), bAlive ? TEXT("alive") : TEXT("telefragged"), OtherPush, OwnPush);
		}));
}
