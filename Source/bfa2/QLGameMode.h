#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "QLGameMode.generated.h"

class APlayerController;
class APlayerStart;
class APlayerState;
class AQLPawn;
class AQLPlayerState;
enum class EQLDeathCause : uint8;
enum class EQLAnnounce : uint8;
enum class EQLTeam : uint8;
enum class EQLMedal : uint8;

UCLASS()
class BFA2_API AQLGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AQLGameMode();

	virtual void InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage) override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	// sv_maxclients: a full server turns new players away
	virtual void PreLogin(const FString& Options, const FString& Address, const FUniqueNetIdRepl& UniqueId, FString& ErrorMessage) override;
	virtual AActor* ChoosePlayerStart_Implementation(AController* Player) override;
	virtual void Logout(AController* Exiting) override;
	virtual void PostLogin(APlayerController* NewPlayer) override;
	virtual void ChangeName(AController* Other, const FString& S, bool bNameChange) override;
	// the player's own name from the login (?QLName=, the client's cvar "name"): no "renamed" when joining
	virtual FString InitNewPlayer(APlayerController* NewPlayerController, const FUniqueNetIdRepl& UniqueId, const FString& Options, const FString& Portal = TEXT("")) override;
	virtual void HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer) override;

	// Match flow (section 5): warmup -> countdown -> playing -> intermission -> warmup.
	// Warmup: "readyup" toggles the player's ready flag.
	void SetReady(APlayerController* Player, bool bReady);
	// Respawning is paused during the intermission.
	bool AllowsRespawn() const;

	// Statistics from the combat code (server): a shot, a shot that hit a player, damage, a railgun shot
	// (hit or miss, for "Impressive") and a rocket / grenade direct hit on a player in the air ("Midair").
	void OnShotFired(AQLPawn* Shooter);
	void OnShotHit(AQLPawn* Shooter);
	// ScoredAmount: the part that counts for the score points (no overkill), -1 = all of it
	void OnDamage(AQLPawn* Victim, AQLPawn* Attacker, int32 Amount, int32 ScoredAmount = -1);
	void OnRailShot(AQLPawn* Shooter, bool bHit);
	void OnMidair(AQLPawn* Shooter);
	void OnLeech(AQLPawn* Attacker, int32 Amount);

	// Team modes: put a player on a team ("team red|blue|auto|spec"); the queue / spectators with "spec".
	void ChangeTeam(APlayerController* Player, const FString& Team);

	// Capture the Flag (pass 11), called by the flags (server). Touches count in the warmup and the match.
	bool FlagsActive() const;
	void OnFlagTaken(class AQLFlag* Flag, AQLPawn* By);
	// By null: the flag returned by itself (time, void, the carrier left)
	void OnFlagReturned(class AQLFlag* Flag, AQLPawn* By);
	// Flag: the enemy flag By brought to the own one
	void OnFlagCaptured(class AQLFlag* Flag, AQLPawn* By);

	// Puts a player back into the game (after being moved to spectators) if the ping allows it.
	void RequestJoin(APlayerController* Player);

	// A player died (section 6, 21): score, obituary for everyone.
	void OnPlayerKilled(AQLPawn* Victim, AQLPawn* Attacker, EQLDeathCause Cause);

	// Respawn after death (section 21): a random spot among the half furthest from where the player
	// died, never an occupied one unless all are blocked (then telefrag). Dummies go back home.
	void RespawnPlayer(AQLPawn* Pawn);

	// sv_cheats: target dummies in a row in front of a player.
	void SpawnDummies(const FVector& EyeLocation, float Yaw, int32 Count);

	// Personal teleporter (section 18): a random spawn point away from the player (box center, yaw).
	bool FindTeleportDestination(AQLPawn* Pawn, FVector& OutBoxCenter, float& OutYaw);

	// Bots (pass 10): add one (skill 1-5; a personality by name or the next free one), remove one by name
	// ("all", or empty = the newest). Returns the bot / how many were removed.
	class AQLBotController* AddBot(int32 Skill, const FString& Name);
	int32 KickBot(const FString& Name);

protected:
	// the main menu's bot game behind the menu (AQLMenuGameMode): the warmup never ends (no match, no limits, no
	// map change) and bot_count adds nobody (the menu brings its own bots)
	bool bMenuBackdrop = false;

private:
	// bot_count: the bots it added itself (addbot ones are kept apart)
	TArray<TWeakObjectPtr<class AQLBotController>> FilledBots;
	int32 BotsAdded = 0;
	double NextBotCheckSeconds = 0.0;
	void UpdateBotCount();

	// last 10 ping samples per player (good connections first: sv_maxPing)
	TMap<TWeakObjectPtr<AController>, TArray<float>> PingSamples;
	FTimerHandle PingTimer;
	int32 NextDummyId = 1001;

	void CheckPings();

	FTimerHandle MatchTimer;
	int32 CountdownSecondShown = -1;
	bool bFiveMinutesAnnounced = false;
	bool bOneMinuteAnnounced = false;
	int32 FragsLeftAnnounced = 4;
	bool bFirstFrag = false;
	// 0 not leading, 1 tied for the lead, 2 leading (lead announcements)
	TMap<TWeakObjectPtr<APlayerState>, int32> LeadState;

	void UpdateMatch();

public:
	// Chat: to everyone, or to the own team in team modes (spectators chat among the spectators)
	void Chat(APlayerController* From, const FString& Text, bool bTeam);
	// Votes (g_allowVote): map, kick, fraglimit, timelimit, map_restart, nextmap; more than half of the players yes
	void CallVote(APlayerController* Caller, const FString& Args);
	void CastVote(APlayerController* Voter, bool bYes);
	// The server admin's commands from the chat (the key was checked already): map <map> [mode], kick <player | id>,
	// restart, nextmap, addbot [skill] [name], kickbots, rcon <server console command>
	void AdminCommand(APlayerController* Admin, const FString& Line);
	// "map <name> [mode words]" (Parts[0] "map"): the server's map command and the text shown; false: OutWhy says why
	bool MapCommand(const TArray<FString>& Parts, FString& OutCommand, FString& OutDisplay, FString& OutWhy) const;
	// Map rotation after a match: sv_mapRotation ("map|factory map ..."), else the lines of sv_mapPoolFile
	// (Quake Live's mappool format "map|factory", # comments) in the config folder; false = none, the same map goes on
	bool RotateMap();
	// a server message for everyone (Kind 2)
	void BroadcastMessage(const FString& Text);
private:
	FString VoteCommand;   // run when the vote passes
	bool bMapChangeStarted = false; // the next map is on its way (a server travel takes a few frames)
	double VoteEndTime = 0.0;
	double VoteCalledAt = -100.0;
	TMap<TWeakObjectPtr<APlayerController>, bool> VoteBallots;
	void UpdateVote(double Now);
	// race: checkpoints touched by the players (within RacePointRadius), times
	void UpdateRace(double Now);
	// race on a map with defrag timers (target_startTimer / target_checkpoint / target_stopTimer)
	void UpdateTimerRace(const class AQLBspMap* Map, double Now);
	void FinishRace(AQLPlayerState* State, double Now);
	TMap<TWeakObjectPtr<AQLPlayerState>, TSet<int32>> RaceCheckpointsDone;
	static constexpr double RacePointRadius = 96.0;
	void EndVote(bool bPassed);

	// Battle Royale (section 3): last man standing rounds, the queue, the last-two rule
	bool bBattleRoyale = false;
	// Clan Arena (section 5): team rounds, last team standing, roundtimelimit decided by health + armor
	bool bClanArena = false;
	int32 RedRounds = 0;
	int32 BlueRounds = 0;
	bool IsRoundMode() const { return bBattleRoyale || bClanArena; }

	// Team Deathmatch (pass 11): the team score is the sum of its players' frags (a teamkill costs the killer a
	// frag); fraglimit and mercylimit on the team scores, the leading team wins at the time limit
	bool bTeamDeathmatch = false;
	int32 TeamLead = 0; // 1 red leads, -1 blue leads, 0 tied (for the announcer)
	int32 TeamFragsLeftAnnounced = 4;
	void UpdateTeamScores(bool bCheckLimits);

	// Capture the Flag (g_gametype 5): the team score counts the captures; capturelimit, mercylimit, a tie at the
	// time limit goes to overtime / sudden death. Assists: who returned the team's flag or fragged the enemy
	// carrier in the 10 s before a teammate's capture (index = team 1 red, 2 blue).
	static bool IsCaptureTheFlag();
	bool bNoFlagBases = false;
	TWeakObjectPtr<AQLPlayerState> FlagReturner[3];
	double FlagReturnedAt[3] = { -100.0, -100.0, -100.0 };
	TWeakObjectPtr<AQLPlayerState> CarrierFragger[3];
	double CarrierFraggedAt[3] = { -100.0, -100.0, -100.0 };
	// the flags exist in CTF only (spawned at the map's bases), all back home at a new match
	void EnsureFlags();
	void ResetFlags();
	// a carrier died: the flag falls; bonuses for fragging the carrier and for defending
	void HandleFlagKill(AQLPawn* Victim, AQLPawn* Attacker);
	// respawns at the match start use the CTF team start spots
	bool bMatchStartSpawns = false;

	// Duel (pass 9): two players in the game, the others wait in the queue (front = next); after a match the
	// loser goes to the back; a duelist leaving during the match loses by forfeit
	TArray<TWeakObjectPtr<AQLPlayerState>> DuelQueue;
	TWeakObjectPtr<AQLPlayerState> DuelLoser;
	static bool IsDuel();
	void UpdateDuelists();
	void QueuePlayer(AQLPlayerState* State, bool bFront);
	void EndTeamRound(EQLTeam Winner);
	void UpdateTeamStatus();
	// team modes: the team with fewer players (red on a tie)
	EQLTeam SmallerTeam() const;
	int32 Last2Period = -1;
	bool bLast2PlayerDamage = false;
	void StartRound();
	void EndRound(AQLPlayerState* Winner);
	void UpdateRounds(double Now);
	void UpdateLast2(double Now);
	void HandleRoundKill(AQLPawn* Victim, AQLPawn* Attacker);
	// players (and dummies) taking part in the round that are still alive
	int32 CountAlive(AQLPawn** OutLast = nullptr) const;
	// respawn without the checks of RespawnPlayer (round starts, match start)
	void DoRespawn(AQLPawn* Pawn);
	void StartCountdown();
	void StartMatch();
	void EndMatch();
	void BackToWarmup();
	// everyone back to a spawn point with the starting loadout, items as at the map start
	void ResetPlayersAndItems();
	void Announce(EQLAnnounce Line);
	void AnnounceTo(APlayerState* Player, EQLAnnounce Line);
	void AwardMedal(AQLPlayerState* Player, EQLMedal Medal, EQLAnnounce Line);
	void CheckLeadChanges();
	// match players (controllers with a player state, not spectating), highest score first
	TArray<AQLPlayerState*> RankedPlayers() const;
	// the same, most frags first (fraglimit, ties, winners; Battle Royale: by score = rounds won)
	TArray<AQLPlayerState*> RankedByFrags() const;
	AQLPlayerState* StateOf(const AQLPawn* Pawn) const;
	float AveragePing(AController* Player) const;
	bool IsSpotFree(const FVector& Location, const AActor* Ignore) const;
	void EnsureSpawnPoints();
	// Team (1 red, 2 blue) in CTF: a free spot of the team's spawns (start spots for the first spawn and the match start)
	APlayerStart* SelectSpawnPoint(const FVector* DiedAt, const AActor* Ignore, uint8 Team = 0);
};
