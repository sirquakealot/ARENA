#include "QLGameState.h"

#include "QLMenuGameMode.h"

#include "GameFramework/PlayerController.h"
#include "GameFramework/WorldSettings.h"
#include "Net/UnrealNetwork.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLDiag.h"
#include "QLPlayerState.h"
#include "QLQuakeSounds.h"
#include "TimerManager.h"

AQLGameState::AQLGameState()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bTickEvenWhenPaused = true;
}

void AQLGameState::BeginPlay()
{
	Super::BeginPlay();
	// No frame rate cap means frames shorter than 0.5 ms; UE would stretch them to 0.5 ms
	// (MinUndilatedFrameTime) and the game clock (respawn, powerup and item timers) would run fast.
	if (AWorldSettings* Settings = GetWorldSettings())
	{
		Settings->MinUndilatedFrameTime = 0.f;
	}
}

void AQLGameState::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AQLGameState, MoveSettingsValues);
	DOREPLIFETIME(AQLGameState, WeaponSettingsValues);
	DOREPLIFETIME(AQLGameState, ServerTickRate);
	DOREPLIFETIME(AQLGameState, MatchState);
	DOREPLIFETIME(AQLGameState, PhaseEnd);
	DOREPLIFETIME(AQLGameState, MatchStart);
	DOREPLIFETIME(AQLGameState, FragLimit);
	DOREPLIFETIME(AQLGameState, TimeLimit);
	DOREPLIFETIME(AQLGameState, OvertimePeriods);
	DOREPLIFETIME(AQLGameState, bSuddenDeath);
	DOREPLIFETIME(AQLGameState, Winner);
	DOREPLIFETIME(AQLGameState, ReadyPlayers);
	DOREPLIFETIME(AQLGameState, NeededReady);
	DOREPLIFETIME(AQLGameState, bWaitingForPlayers);
	DOREPLIFETIME(AQLGameState, FactoryName);
	DOREPLIFETIME(AQLGameState, bRoundMode);
	DOREPLIFETIME(AQLGameState, RoundNumber);
	DOREPLIFETIME(AQLGameState, RoundPhase);
	DOREPLIFETIME(AQLGameState, RoundPhaseEnd);
	DOREPLIFETIME(AQLGameState, AlivePlayers);
	DOREPLIFETIME(AQLGameState, WinRounds);
	DOREPLIFETIME(AQLGameState, Last2NextHit);
	DOREPLIFETIME(AQLGameState, bTeamMode);
	DOREPLIFETIME(AQLGameState, bDuel);
	DOREPLIFETIME(AQLGameState, RedScore);
	DOREPLIFETIME(AQLGameState, BlueScore);
	DOREPLIFETIME(AQLGameState, RedAlive);
	DOREPLIFETIME(AQLGameState, BlueAlive);
	DOREPLIFETIME(AQLGameState, RedHealth);
	DOREPLIFETIME(AQLGameState, BlueHealth);
	DOREPLIFETIME(AQLGameState, VoteText);
	DOREPLIFETIME(AQLGameState, bRace);
	DOREPLIFETIME(AQLGameState, VoteYes);
	DOREPLIFETIME(AQLGameState, VoteNo);
	DOREPLIFETIME(AQLGameState, VoteEnd);
	DOREPLIFETIME(AQLGameState, VoteResult);
	DOREPLIFETIME(AQLGameState, bNoFootsteps);
}

void AQLGameState::SetMatch(EQLMatchState InState, double InPhaseEnd, double InMatchStart)
{
	MatchState = InState;
	PhaseEnd = InPhaseEnd;
	MatchStart = InMatchStart;
	ForceNetUpdate();
}

void AQLGameState::MulticastAnnounce_Implementation(EQLAnnounce Line)
{
	QLAnnouncer::Play(GetWorld(), Line);
	ShowAnnounceText(QLAnnouncer::Text(Line));
	if (GetNetMode() == NM_Client)
	{
		UE_LOG(LogQL, Display, TEXT("QLMATCH announce %s"), *UEnum::GetValueAsString(Line));
	}
}

void AQLGameState::MulticastFlagEvent_Implementation(uint8 Event, uint8 FlagTeam, APlayerState* By)
{
	UWorld* World = GetWorld();
	if (!World || World->GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	const APlayerController* Local = World->GetFirstPlayerController();
	const AQLPlayerState* Own = Local ? Local->GetPlayerState<AQLPlayerState>() : nullptr;
	const uint8 Mine = Own ? static_cast<uint8>(Own->Team) : 0;
	const bool bRedFlag = FlagTeam == 1;
	const bool bMyFlag = Mine != 0 && Mine == FlagTeam;
	const bool bSpectator = Mine == 0;
	const FString Name = By ? By->GetPlayerName() : FString();
	const TCHAR* FlagName = bRedFlag ? TEXT("RED") : TEXT("BLUE");
	const TCHAR* Effect = nullptr;
	const TCHAR* Voice = nullptr;
	FString Line;
	switch (Event)
	{
	case 0: // taken: the alarm for the team that lost it, the fanfare for the others
		Effect = bMyFlag ? TEXT("sound/teamplay/flagtaken_opponent.ogg") : TEXT("sound/teamplay/flagtaken_yourteam.ogg");
		Voice = (By && By == Own) ? TEXT("sound/vo/you_have_flag.ogg") : (bMyFlag ? TEXT("sound/vo/your_flag_taken.ogg")
			: (!bSpectator ? TEXT("sound/vo/enemy_flag_taken.ogg") : (bRedFlag ? TEXT("sound/vo/red_flag_taken.ogg") : TEXT("sound/vo/blue_flag_taken.ogg"))));
		Line = FString::Printf(TEXT("%s got the %s flag!"), *Name, FlagName);
		break;
	case 1:
		Line = FString::Printf(TEXT("%s lost the %s flag!"), *Name, FlagName);
		break;
	case 2:
		Effect = (bMyFlag || bSpectator) ? TEXT("sound/teamplay/flagreturn_yourteam.ogg") : TEXT("sound/teamplay/flagreturn_opponent.ogg");
		Voice = bMyFlag ? TEXT("sound/vo/your_flag_returned.ogg") : (!bSpectator ? TEXT("sound/vo/enemy_flag_returned.ogg")
			: (bRedFlag ? TEXT("sound/vo/red_flag_returned.ogg") : TEXT("sound/vo/blue_flag_returned.ogg")));
		Line = By ? FString::Printf(TEXT("%s returned the %s flag!"), *Name, FlagName) : FString::Printf(TEXT("The %s flag has returned!"), FlagName);
		break;
	case 3: // the flag's team is the one scored against
		Effect = bMyFlag ? TEXT("sound/teamplay/flagcapture_opponent.ogg") : TEXT("sound/teamplay/flagcapture_yourteam.ogg");
		Voice = bRedFlag ? TEXT("sound/vo/blue_scores.ogg") : TEXT("sound/vo/red_scores.ogg");
		Line = FString::Printf(TEXT("%s captured the %s flag!"), *Name, FlagName);
		break;
	default:
		break;
	}
	if (Effect)
	{
		QLSound::Play(World, Effect, FVector::ZeroVector, true, 1.f);
	}
	if (Voice)
	{
		// the voice after the sound (Quake III queues them)
		const FString VoicePath = Voice;
		FTimerHandle Handle;
		World->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, VoicePath]()
		{
			QLSound::Play(GetWorld(), VoicePath, FVector::ZeroVector, true, QLCvars::AnnouncerVolume());
		}), Effect ? 0.8f : 0.01f, false);
	}
	if (Event == 3 || (Event == 0 && By && By == Own))
	{
		ShowAnnounceText(Line);
	}
	if (GetNetMode() == NM_Client)
	{
		UE_LOG(LogQL, Display, TEXT("QLMATCH flag %s"), *Line);
	}
}

void AQLGameState::MulticastCenterText_Implementation(const FString& Text)
{
	ShowAnnounceText(Text);
	if (GetNetMode() == NM_Client)
	{
		UE_LOG(LogQL, Display, TEXT("QLMATCH center %s"), *Text);
	}
}

void AQLGameState::ShowAnnounceText(const FString& Text)
{
	if (!Text.IsEmpty())
	{
		AnnounceText = Text;
		AnnounceTime = FPlatformTime::Seconds();
	}
}

namespace QLAnnouncer
{
	void Play(UWorld* World, EQLAnnounce Line)
	{
		if (!World || World->GetNetMode() == NM_DedicatedServer)
		{
			return;
		}
		static const TCHAR* const Files[] = {
			TEXT("sound/vo/prepare_to_fight.ogg"), TEXT("sound/vo/three.ogg"), TEXT("sound/vo/two.ogg"), TEXT("sound/vo/one.ogg"), TEXT("sound/vo/fight.ogg"),
			TEXT("sound/vo/5_minute.ogg"), TEXT("sound/vo/1_minute.ogg"), TEXT("sound/vo/3_frags.ogg"), TEXT("sound/vo/2_frags.ogg"), TEXT("sound/vo/1_frag.ogg"),
			TEXT("sound/vo/sudden_death.ogg"), TEXT("sound/vo/overtime.ogg"),
			TEXT("sound/vo/lead_taken.ogg"), TEXT("sound/vo/lead_tied.ogg"), TEXT("sound/vo/lead_lost.ogg"),
			TEXT("sound/vo/you_win.ogg"), TEXT("sound/vo/you_lose.ogg"),
			TEXT("sound/vo/excellent1.ogg"), TEXT("sound/vo/impressive1.ogg"), TEXT("sound/vo/humiliation1.ogg"), TEXT("sound/vo/perfect.ogg"),
			TEXT("sound/vo/first_frag.ogg"), TEXT("sound/vo/midair1.ogg"),
			TEXT("sound/vo/round_begins_in.ogg"), TEXT("sound/vo/round_over.ogg"),
			TEXT("sound/vo/red_wins_round.ogg"), TEXT("sound/vo/blue_wins_round.ogg"), TEXT("sound/vo/round_draw.ogg"),
			TEXT("sound/vo/red_wins.ogg"), TEXT("sound/vo/blue_wins.ogg"),
			TEXT("sound/vo/red_leads.ogg"), TEXT("sound/vo/blue_leads.ogg"), TEXT("sound/vo/teams_tied.ogg"),
			TEXT("sound/vo/assist.ogg"), TEXT("sound/vo/defense.ogg"),
			TEXT("sound/world/buzzer.ogg"),
			TEXT("sound/vo/vote_now.ogg"), TEXT("sound/vo/vote_passed.ogg"), TEXT("sound/vo/vote_failed.ogg"),
		};
		static_assert(UE_ARRAY_COUNT(Files) == static_cast<int32>(EQLAnnounce::Count), "one file per announcer line");
		const int32 Index = static_cast<int32>(Line);
		// cg_buzzerSound, cg_playTeamVO and the cg_announcer* switches
		const bool bReward = Line == EQLAnnounce::Excellent || Line == EQLAnnounce::Impressive || Line == EQLAnnounce::Humiliation
			|| Line == EQLAnnounce::Perfect || Line == EQLAnnounce::FirstFrag || Line == EQLAnnounce::Midair || Line == EQLAnnounce::Assist || Line == EQLAnnounce::Defense;
		const bool bTie = Line == EQLAnnounce::LeadTied || Line == EQLAnnounce::TeamsTied;
		const bool bLead = Line == EQLAnnounce::LeadTaken || Line == EQLAnnounce::LeadLost || Line == EQLAnnounce::RedLeads || Line == EQLAnnounce::BlueLeads;
		if ((Line == EQLAnnounce::Buzzer && !QLCvars::BuzzerSound())
			|| ((Line == EQLAnnounce::RedLeads || Line == EQLAnnounce::BlueLeads || Line == EQLAnnounce::TeamsTied) && !QLCvars::PlayTeamVO())
			|| (Line != EQLAnnounce::Buzzer && QLCvars::Announcer() == 0) || (bReward && !QLCvars::AnnouncerRewardsVO())
			|| (bTie && !QLCvars::AnnouncerTiesVO()) || (bLead && !QLCvars::AnnouncerLeadsVO()))
		{
			return;
		}
		if (Index >= 0 && Index < UE_ARRAY_COUNT(Files))
		{
			// cg_announcer 2 / 3: Quake Live's female and evil voices (the normal file where one is missing)
			FString Path = Files[Index];
			const int32 Voice = QLCvars::Announcer();
			if (Voice >= 2 && Path.StartsWith(TEXT("sound/vo/")))
			{
				const FString Other = Path.Replace(TEXT("sound/vo/"), Voice == 2 ? TEXT("sound/vo_female/") : TEXT("sound/vo_evil/"));
				if (QLSound::Play(World, Other, FVector::ZeroVector, true, QLCvars::AnnouncerVolume()))
				{
					return;
				}
			}
			QLSound::Play(World, Path, FVector::ZeroVector, true, QLCvars::AnnouncerVolume());
		}
	}

	FString Text(EQLAnnounce Line)
	{
		switch (Line)
		{
		case EQLAnnounce::Three: return TEXT("3");
		case EQLAnnounce::Two: return TEXT("2");
		case EQLAnnounce::One: return TEXT("1");
		case EQLAnnounce::Fight: return TEXT("FIGHT!");
		case EQLAnnounce::FiveMinutes: return TEXT("5 minutes remaining");
		case EQLAnnounce::OneMinute: return TEXT("1 minute remaining");
		case EQLAnnounce::ThreeFrags: return TEXT("3 frags left");
		case EQLAnnounce::TwoFrags: return TEXT("2 frags left");
		case EQLAnnounce::OneFrag: return TEXT("1 frag left");
		case EQLAnnounce::SuddenDeath: return TEXT("Sudden Death");
		case EQLAnnounce::Overtime: return TEXT("Overtime");
		case EQLAnnounce::LeadTaken: return TEXT("You have taken the lead");
		case EQLAnnounce::LeadTied: return TEXT("You are tied for the lead");
		case EQLAnnounce::LeadLost: return TEXT("You have lost the lead");
		case EQLAnnounce::YouWin: return TEXT("You win");
		case EQLAnnounce::YouLose: return TEXT("You lose");
		case EQLAnnounce::Excellent: return TEXT("Excellent");
		case EQLAnnounce::Impressive: return TEXT("Impressive");
		case EQLAnnounce::Humiliation: return TEXT("Humiliation");
		case EQLAnnounce::Perfect: return TEXT("Perfect");
		case EQLAnnounce::FirstFrag: return TEXT("First Frag");
		case EQLAnnounce::Midair: return TEXT("Midair");
		case EQLAnnounce::RedWinsRound: return TEXT("Red team wins the round");
		case EQLAnnounce::BlueWinsRound: return TEXT("Blue team wins the round");
		case EQLAnnounce::RoundDraw: return TEXT("Round draw");
		case EQLAnnounce::RedWins: return TEXT("Red team wins");
		case EQLAnnounce::BlueWins: return TEXT("Blue team wins");
		case EQLAnnounce::RedLeads: return TEXT("Red team leads");
		case EQLAnnounce::BlueLeads: return TEXT("Blue team leads");
		case EQLAnnounce::TeamsTied: return TEXT("Teams are tied");
		case EQLAnnounce::Assist: return TEXT("Assist");
		case EQLAnnounce::Defense: return TEXT("Defense");
		default: return FString();
		}
	}
}

void AQLGameState::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!HasAuthority())
	{
		return;
	}

	// movement settings: send again whenever a cvar changes (console, pm_preset, factories later)
	QMove::MoveSettings Settings;
	QLCvars::ReadMoveSettings(Settings);
	int32 Count = 0;
	const QMove::CvarBinding* Bindings = QMove::GetCvarBindings(Count);
	TArray<float> Values;
	Values.SetNumUninitialized(Count);
	for (int32 I = 0; I < Count; ++I)
	{
		Values[I] = Settings.*(Bindings[I].Field);
	}
	if (Values != MoveSettingsValues)
	{
		MoveSettingsValues = MoveTemp(Values);
	}
	// dmflags 32 / PQL: no footsteps - the clients only know the server's rule from here (their own pm_preset and
	// dmflags are not the server's: a VQL client heard its own steps on a PQL server)
	bNoFootsteps = QLCvars::NoFootsteps();

	QMove::WeaponSettings Weapons;
	QLCvars::ReadWeaponSettings(Weapons);
	const QMove::WeaponCvarBinding* WeaponBindings = QMove::GetWeaponCvarBindings(Count);
	TArray<float> WeaponValues;
	WeaponValues.SetNumUninitialized(Count);
	for (int32 I = 0; I < Count; ++I)
	{
		WeaponValues[I] = Weapons.*(WeaponBindings[I].Field);
	}
	if (WeaponValues != WeaponSettingsValues)
	{
		WeaponSettingsValues = MoveTemp(WeaponValues);
	}

	// measured server frame rate (= tick rate on a dedicated server)
	++FramesThisSecond;
	const double Now = FPlatformTime::Seconds();
	if (SecondStart == 0.0)
	{
		SecondStart = Now;
	}
	else if (Now - SecondStart >= 1.0)
	{
		ServerTickRate = static_cast<float>(FramesThisSecond / (Now - SecondStart));
		FramesThisSecond = 0;
		SecondStart = Now;
		if (GetNetMode() == NM_DedicatedServer && ++LogCounter % 10 == 0)
		{
			UE_LOG(LogQL, Display, TEXT("QLNET server tick rate %.1f Hz, players %d"), ServerTickRate, PlayerArray.Num());
		}
	}
}

bool AQLGameState::GetWeaponSettings(QMove::WeaponSettings& Out) const
{
	int32 Count = 0;
	const QMove::WeaponCvarBinding* Bindings = QMove::GetWeaponCvarBindings(Count);
	if (WeaponSettingsValues.Num() != Count)
	{
		return false;
	}
	for (int32 I = 0; I < Count; ++I)
	{
		Out.*(Bindings[I].Field) = WeaponSettingsValues[I];
	}
	return true;
}

void AQLGameState::MulticastKill_Implementation(const FString& Text, const FString& Killer, const FString& Victim, uint8 Weapon, uint8 KillerTeam, uint8 VictimTeam)
{
	FObituary Entry;
	Entry.Text = Text;
	Entry.Time = FPlatformTime::Seconds();
	Entry.Killer = Killer;
	Entry.Victim = Victim;
	Entry.Weapon = Weapon;
	Entry.KillerTeam = KillerTeam;
	Entry.VictimTeam = VictimTeam;
	Obituaries.Add(Entry);
	if (Obituaries.Num() > 6)
	{
		Obituaries.RemoveAt(0);
	}
	if (!AQLMenuGameMode::IsMenuWorld(GetWorld()))
	{
		QLDiag::Line(Text);
	}
}

void AQLGameState::MulticastObituary_Implementation(const FString& Text)
{
	Obituaries.Add(FObituary{ Text, FPlatformTime::Seconds() });
	if (Obituaries.Num() > 6)
	{
		Obituaries.RemoveAt(0);
	}
	if (!AQLMenuGameMode::IsMenuWorld(GetWorld()))
	{
		QLDiag::Line(Text);
	}
}

bool AQLGameState::GetMoveSettings(QMove::MoveSettings& Out) const
{
	int32 Count = 0;
	const QMove::CvarBinding* Bindings = QMove::GetCvarBindings(Count);
	if (MoveSettingsValues.Num() != Count)
	{
		return false;
	}
	for (int32 I = 0; I < Count; ++I)
	{
		Out.*(Bindings[I].Field) = MoveSettingsValues[I];
	}
	return true;
}

void AQLGameState::OnRep_Vote()
{
	// Quake Live's "vote now" when a new vote is called (the file is sound/vo/vote_now.ogg: the old path
	// sound/feedback/vote_now.wav does not exist, so nobody heard a vote)
	if (!VoteText.IsEmpty() && VoteText != LastVoteHeard)
	{
		QLAnnouncer::Play(GetWorld(), EQLAnnounce::VoteNow);
	}
	LastVoteHeard = VoteText;
}

void AQLGameState::SetVoteResult(bool bPassed)
{
	VoteResult = static_cast<uint8>((((VoteResult >> 1) + 1) << 1) | (bPassed ? 1 : 0));
	if (GetNetMode() != NM_DedicatedServer)
	{
		OnRep_VoteResult(); // the listen server's own player (the hidden host of the server software hears nothing)
	}
}

void AQLGameState::OnRep_VoteResult()
{
	// "vote passed" / "vote failed" (not for the state a joining player gets)
	if (bVoteResultSeen)
	{
		QLAnnouncer::Play(GetWorld(), (VoteResult & 1) ? EQLAnnounce::VotePassed : EQLAnnounce::VoteFailed);
	}
	bVoteResultSeen = true;
}
