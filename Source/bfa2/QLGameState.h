// Replicates the server's movement settings (every pmove_* value) so client prediction always uses
// the server's values (section 7.5 / 9), the measured server tick rate for the net graph, and the match
// (section 5): warmup, countdown, playing, intermission, limits, overtime and winner. The announcer plays
// the Quake Live voice lines from the player's Quake files (QLSound), silent without them.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameStateBase.h"
#include "QMoveSettings.h"
#include "QWeapons.h"
#include "QLGameState.generated.h"

UENUM()
enum class EQLMatchState : uint8
{
	Warmup,       // free play until the players are ready (g_doWarmup)
	Countdown,    // "Prepare to fight", 3 - 2 - 1
	Playing,
	Intermission, // scoreboard and winner, then a new warmup
};

UENUM()
enum class EQLAnnounce : uint8
{
	PrepareToFight, Three, Two, One, Fight,
	FiveMinutes, OneMinute, ThreeFrags, TwoFrags, OneFrag,
	SuddenDeath, Overtime,
	LeadTaken, LeadTied, LeadLost,
	YouWin, YouLose,
	Excellent, Impressive, Humiliation, Perfect, FirstFrag, Midair,
	RoundBegins, RoundOver,
	RedWinsRound, BlueWinsRound, RoundDraw, RedWins, BlueWins,
	RedLeads, BlueLeads, TeamsTied,
	Assist, Defense,
	Buzzer, // the end of a match (cg_buzzerSound)
	VoteNow, VotePassed, VoteFailed, // callvote (Quake Live's sound/vo/vote_*)
	Count
};

UENUM()
enum class EQLRoundPhase : uint8
{
	None,      // no round mode
	Countdown, // "Round N", 3 - 2 - 1, everyone frozen
	Fight,
	Over,      // the winner is announced, the next round follows
};

namespace QLAnnouncer
{
	// The voice line on this machine (2D).
	void Play(UWorld* World, EQLAnnounce Line);
	// The text shown with it ("FIGHT!", "Excellent"); empty for lines without text.
	FString Text(EQLAnnounce Line);
}

UCLASS()
class BFA2_API AQLGameState : public AGameStateBase
{
	GENERATED_BODY()

public:
	AQLGameState();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	// Client: the server's movement settings, once received.
	bool GetMoveSettings(QMove::MoveSettings& Out) const;
	// The server's rule: no footsteps (dmflags 32 or the PQL preset); on clients the replicated value.
	bool NoFootsteps() const { return bNoFootsteps; }
	bool GetWeaponSettings(QMove::WeaponSettings& Out) const;

	// Kill messages ("X was railed by Y"), shown in the kill feed for a few seconds.
	UFUNCTION(NetMulticast, Reliable)
	void MulticastObituary(const FString& Text);

	// A kill with its parts for HUDs that draw "killer [weapon] victim" (Quake Live HUD files); Weapon = the
	// weapon slot of the icon, 0 = none (the world, suicide); teams 0 none, 1 red, 2 blue.
	UFUNCTION(NetMulticast, Reliable)
	void MulticastKill(const FString& Text, const FString& Killer, const FString& Victim, uint8 Weapon, uint8 KillerTeam, uint8 VictimTeam);

	struct FObituary
	{
		FString Text;
		double Time = 0.0;
		FString Killer;
		FString Victim;  // empty: not a kill (a bot's taunt, "entered the game" ...)
		uint8 Weapon = 0;
		uint8 KillerTeam = 0;
		uint8 VictimTeam = 0;
	};
	const TArray<FObituary>& GetObituaries() const { return Obituaries; }

	float GetServerTickRate() const { return ServerTickRate; }

	// Match (set by the game mode on the server)
	EQLMatchState GetMatchState() const { return MatchState; }
	// server world time: end of the countdown / the timelimit (0 = none) / the intermission
	double GetPhaseEnd() const { return PhaseEnd; }
	double GetMatchStart() const { return MatchStart; }
	int32 GetFragLimit() const { return FragLimit; }
	int32 GetTimeLimit() const { return TimeLimit; }
	int32 GetOvertimePeriods() const { return OvertimePeriods; }
	bool IsSuddenDeath() const { return bSuddenDeath; }
	const FString& GetWinner() const { return Winner; }
	int32 GetReadyPlayers() const { return ReadyPlayers; }
	int32 GetNeededReady() const { return NeededReady; }
	void SetMatch(EQLMatchState InState, double InPhaseEnd, double InMatchStart);
	void SetLimits(int32 InFragLimit, int32 InTimeLimit) { FragLimit = InFragLimit; TimeLimit = InTimeLimit; }
	void SetOvertime(int32 Periods, bool bInSuddenDeath) { OvertimePeriods = Periods; bSuddenDeath = bInSuddenDeath; }
	void SetWinner(const FString& Name) { Winner = Name; }
	void SetReady(int32 Ready, int32 Needed) { ReadyPlayers = Ready; NeededReady = Needed; }
	// warmup: too few players for a match (FFA two, team modes one per team, a duel two), "waiting for players"
	bool IsWaitingForPlayers() const { return bWaitingForPlayers; }
	void SetWaitingForPlayers(bool bOn) { bWaitingForPlayers = bOn; }
	// callvote: what is voted on ("" = no vote), yes / no so far, when it ends (server world time)
	const FString& GetVoteText() const { return VoteText; }
	int32 GetVoteYes() const { return VoteYes; }
	int32 GetVoteNo() const { return VoteNo; }
	double GetVoteEnd() const { return VoteEnd; }
	void SetVote(const FString& Text, int32 Yes, int32 No, double End) { VoteText = Text; VoteYes = Yes; VoteNo = No; VoteEnd = End; }
	// Server: a vote ended ("vote passed" / "vote failed" for everyone)
	void SetVoteResult(bool bPassed);
	// Round modes (Battle Royale; Clan Arena later)
	bool IsRoundMode() const { return bRoundMode; }
	int32 GetRoundNumber() const { return RoundNumber; }
	EQLRoundPhase GetRoundPhase() const { return RoundPhase; }
	double GetRoundPhaseEnd() const { return RoundPhaseEnd; }
	int32 GetAlivePlayers() const { return AlivePlayers; }
	int32 GetWinRounds() const { return WinRounds; }
	// Team modes: round wins (Clan Arena) per team, players alive and their health + armor
	bool IsTeamMode() const { return bTeamMode; }
	int32 GetTeamScore(int32 Team) const { return Team == 1 ? RedScore : (Team == 2 ? BlueScore : 0); }
	int32 GetTeamAlive(int32 Team) const { return Team == 1 ? RedAlive : (Team == 2 ? BlueAlive : 0); }
	int32 GetTeamHealth(int32 Team) const { return Team == 1 ? RedHealth : (Team == 2 ? BlueHealth : 0); }
	void SetTeamMode(bool bOn) { bTeamMode = bOn; }
	// race (g_gametype 2): times instead of frags, players pass through each other
	bool IsRace() const { return bRace; }
	void SetRace(bool bOn) { bRace = bOn; }
	// Duel: two players, the rest in the queue (HUD: both scores)
	bool IsDuel() const { return bDuel; }
	void SetDuel(bool bOn) { bDuel = bOn; }
	void SetTeamScores(int32 Red, int32 Blue) { RedScore = Red; BlueScore = Blue; ForceNetUpdate(); }
	void SetTeamStatus(int32 AliveRed, int32 AliveBlue, int32 HealthRed, int32 HealthBlue)
	{
		RedAlive = AliveRed; BlueAlive = AliveBlue; RedHealth = HealthRed; BlueHealth = HealthBlue;
	}

	// Battle Royale last two: server time of the next penalty (0 = none)
	double GetLast2NextHit() const { return Last2NextHit; }
	void SetRoundMode(bool bOn, int32 InWinRounds) { bRoundMode = bOn; WinRounds = InWinRounds; }
	void SetRound(int32 Number, EQLRoundPhase Phase, double End) { RoundNumber = Number; RoundPhase = Phase; RoundPhaseEnd = End; ForceNetUpdate(); }
	void SetAlivePlayers(int32 Alive) { AlivePlayers = Alive; }
	void SetLast2NextHit(double Time) { Last2NextHit = Time; }

	// A line in the middle of everyone's screen ("Ranger wins the round").
	UFUNCTION(NetMulticast, Reliable)
	void MulticastCenterText(const FString& Text);

	const FString& GetFactoryName() const { return FactoryName; }
	void SetFactoryName(const FString& Name) { FactoryName = Name; }

	// Announcer line for everyone.
	UFUNCTION(NetMulticast, Reliable)
	void MulticastAnnounce(EQLAnnounce Line);

	// CTF (pass 11): a flag was taken (0), dropped (1), returned (2) or captured (3). Each machine plays the
	// sound and the voice for its own team (your team / the enemy, red / blue for spectators) and shows the line.
	// FlagTeam: whose flag (1 red, 2 blue); By: the player (null: the flag returned by itself).
	UFUNCTION(NetMulticast, Reliable)
	void MulticastFlagEvent(uint8 Event, uint8 FlagTeam, APlayerState* By);

	// The last announcement text and when it came (HUD, center of the screen).
	const FString& GetAnnounceText(double& OutTime) const { OutTime = AnnounceTime; return AnnounceText; }
	void ShowAnnounceText(const FString& Text);

protected:
	// values in the order of QMove::GetCvarBindings (same binary on server and clients)
	UPROPERTY(Replicated)
	TArray<float> MoveSettingsValues;

	UPROPERTY(Replicated)
	TArray<float> WeaponSettingsValues;

	UPROPERTY(Replicated)
	float ServerTickRate = 0.f;

	UPROPERTY(Replicated)
	EQLMatchState MatchState = EQLMatchState::Warmup;

	UPROPERTY(Replicated)
	double PhaseEnd = 0.0;

	UPROPERTY(Replicated)
	double MatchStart = 0.0;

	UPROPERTY(Replicated)
	int32 FragLimit = 0;

	UPROPERTY(Replicated)
	int32 TimeLimit = 0;

	UPROPERTY(Replicated)
	int32 OvertimePeriods = 0;

	UPROPERTY(Replicated)
	bool bSuddenDeath = false;

	UPROPERTY(Replicated)
	FString Winner;

	UPROPERTY(Replicated)
	int32 ReadyPlayers = 0;

	UPROPERTY(Replicated)
	int32 NeededReady = 0;

	UPROPERTY(Replicated)
	bool bWaitingForPlayers = false;

	// the factory's name (HUD, scoreboard)
	UPROPERTY(Replicated)
	FString FactoryName;

	UPROPERTY(Replicated)
	bool bRoundMode = false;

	UPROPERTY(Replicated)
	int32 RoundNumber = 0;

	UPROPERTY(Replicated)
	EQLRoundPhase RoundPhase = EQLRoundPhase::None;

	UPROPERTY(Replicated)
	double RoundPhaseEnd = 0.0;

	UPROPERTY(Replicated)
	int32 AlivePlayers = 0;

	UPROPERTY(Replicated)
	int32 WinRounds = 0;

	UPROPERTY(Replicated)
	double Last2NextHit = 0.0;

	UPROPERTY(Replicated)
	bool bTeamMode = false;

	UPROPERTY(Replicated)
	bool bDuel = false;

	UPROPERTY(Replicated)
	int32 RedScore = 0;

	UPROPERTY(Replicated)
	int32 BlueScore = 0;

	UPROPERTY(Replicated)
	int32 RedAlive = 0;

	UPROPERTY(Replicated)
	int32 BlueAlive = 0;

	UPROPERTY(Replicated)
	int32 RedHealth = 0;

	UPROPERTY(Replicated)
	int32 BlueHealth = 0;

	UPROPERTY(Replicated)
	bool bRace = false;

	UPROPERTY(ReplicatedUsing = OnRep_Vote)
	FString VoteText;

	UPROPERTY(Replicated)
	int32 VoteYes = 0;

	UPROPERTY(Replicated)
	int32 VoteNo = 0;

	UPROPERTY(Replicated)
	double VoteEnd = 0.0;

	UFUNCTION()
	void OnRep_Vote();

	UPROPERTY(Replicated)
	bool bNoFootsteps = false;

	// how the last vote ended: bit 0 passed, the rest counts the votes ("vote passed" / "vote failed" on every machine)
	UPROPERTY(ReplicatedUsing = OnRep_VoteResult)
	uint8 VoteResult = 0;

	UFUNCTION()
	void OnRep_VoteResult();

private:
	FString LastVoteHeard;
	bool bVoteResultSeen = false;
	TArray<FObituary> Obituaries;
	FString AnnounceText;
	double AnnounceTime = -100.0;
	int32 FramesThisSecond = 0;
	int32 LogCounter = 0;
	double SecondStart = 0.0;
};
