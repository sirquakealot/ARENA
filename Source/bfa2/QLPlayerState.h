// Per-player match statistics for the scoreboard (section 35) and the medals (section 33): the engine's Score is the
// scoreboard's (Quake Live: frags plus 1 for every 100 damage done to enemies; Battle Royale: the rounds won), Frags
// decide the fraglimit, ties and winners; kills, deaths, damage given / taken, shots and hits (accuracy), medals and
// the warmup ready flag are replicated to everyone.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerState.h"
#include "QLPlayerState.generated.h"

UENUM()
enum class EQLMedal : uint8
{
	Excellent,   // two kills within 2 seconds
	Impressive,  // two railgun hits in a row
	Humiliation, // gauntlet kill
	Perfect,     // won the match without dying
	FirstFrag,   // the first kill of the match
	Midair,      // rocket or grenade direct hit on a player in the air
	Capture,     // CTF: captured the enemy flag
	Assist,      // CTF: returned the own flag or fragged the enemy carrier shortly before a teammate's capture
	Defense,     // CTF: fragged an enemy near the own flag or the own carrier
	Count
};

UENUM()
enum class EQLTeam : uint8
{
	None, // free for all, or not on a team yet
	Red,
	Blue,
};

UCLASS()
class BFA2_API AQLPlayerState : public APlayerState
{
	GENERATED_BODY()

public:
	AQLPlayerState();
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	// Server: everything back to zero (match start).
	void ResetStats();

	int32 GetMedalCount(EQLMedal Medal) const { return Medals.IsValidIndex(static_cast<int32>(Medal)) ? Medals[static_cast<int32>(Medal)] : 0; }
	void AddMedal(EQLMedal Medal);
	// hits per shot in percent (0 without shots)
	int32 GetAccuracy() const { return Shots > 0 ? FMath::RoundToInt(100.f * Hits / Shots) : 0; }

	// kills minus suicides and team kills (fraglimit, ties, winners, the team frags of Team Deathmatch)
	UPROPERTY(Replicated)
	int32 Frags = 0;

	UPROPERTY(Replicated)
	int32 Kills = 0;

	UPROPERTY(Replicated)
	int32 Deaths = 0;

	UPROPERTY(Replicated)
	int32 DamageGiven = 0;

	UPROPERTY(Replicated)
	int32 DamageTaken = 0;

	// shots fired and shots that hit a player (accuracy)
	UPROPERTY(Replicated)
	int32 Shots = 0;

	UPROPERTY(Replicated)
	int32 Hits = 0;

	// health won back by vampiric damage
	UPROPERTY(Replicated)
	int32 Leeched = 0;

	UPROPERTY(Replicated)
	TArray<int32> Medals;

	// warmup: ready to start ("readyup", F3)
	UPROPERTY(Replicated)
	bool bReady = false;

	// server world time when the player joined the match (time on the scoreboard)
	UPROPERTY(Replicated)
	double JoinTime = 0.0;

	// Duel: place in the queue (1 = next), 0 = playing
	UPROPERTY(Replicated)
	int32 QueuePosition = 0;

	// team modes (tdm, ca, ctf)
	UPROPERTY(Replicated)
	EQLTeam Team = EQLTeam::None;

	// the player's rail colors (color1 core, color2 spiral; Quake Live's color bar 1-26), everyone sees them
	UPROPERTY(Replicated)
	uint8 RailColor1 = 7;

	UPROPERTY(Replicated)
	uint8 RailColor2 = 25;

	// race: the best and the last time (ms, 0 = none), the running run's start (server world time, 0 = not running) and
	// the next checkpoint
	UPROPERTY(Replicated)
	double RaceBest = 0.0;

	UPROPERTY(Replicated)
	double RaceLast = 0.0;

	UPROPERTY(Replicated)
	double RaceStart = 0.0;

	UPROPERTY(Replicated)
	int32 RaceNext = 0;

	// the player's own model ("model", "keel" or "keel/bright"); the others see it unless they force one
	UPROPERTY(Replicated)
	FString Model;

	// the portal gun (given by the server admin): the railgun shoots portals (QLPortal)
	UPROPERTY(Replicated)
	bool bPortalGun = false;
	uint8 NextPortal = 0; // server: which of the two portals the next shot moves

	// Battle Royale: waiting in the queue for the next round (a spectator until then)
	UPROPERTY(Replicated)
	bool bQueued = false;

	// server only: medal bookkeeping, the damage toward the next score point
	double LastKillTime = -100.0;
	int32 RailStreak = 0;
	int32 DamagePointRest = 0;
};
