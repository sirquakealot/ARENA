// The server's performance log (sv_perfLog, user 23.11.: "fuer den Server eine Art Log, damit du dir den ansehen kannst
// nach einem Spiel, was man noch optimieren kann"). Only the server software (-qlserver) and dedicated servers write it:
// one text file per map in baseq3/logs (perf_<date>_<time>_<map>.txt), every 10 s a line with the server's frames
// (rate, gaps, work and where it went: receiving, the players' commands, bots, weapons, game, sending), garbage
// collection, network and memory, and a line per player (ping, jitter, packet loss, bandwidth, send limit, commands that
// never arrived or came too fast, the longest gap between their packets). Hitches (more than 25 ms between two frames)
// are written with what that frame did; joins, leaves and the match flow stand in between. At the end of the map a
// summary with percentiles, the worst hitches, every player and short hints.

#pragma once

#include "CoreMinimal.h"
#include "HAL/PlatformTime.h"

class UWorld;

namespace QLServerLog
{
	// the parts of the server's work measured on their own (QLServerLog::FScope)
	enum class ESection : uint8
	{
		Players, // the remote players' commands (movement, firing, hits) and their per-frame server side
		Bots,    // the bots' brains and commands
		BotNav,  // building the bots' navigation graph (after a map load)
		Weapons, // the combat components' per-frame rules (regeneration, powerups, projectiles without commands)
		Game,    // the match: rules, rounds, votes, rotation, server console
		Num
	};

	// AQLGameMode::BeginPlay / EndPlay: a file for the map that runs (nothing on clients, offline or a player's own host)
	void Begin(UWorld* World);
	void End(UWorld* World);

	// a line of the match (QLDiag::Echo: joins, leaves, match start / end, rounds, votes) as context in the timeline
	void Note(const FString& Line);

	extern bool bActive;
	inline bool IsActive() { return bActive; }
	void AddTime(ESection Section, uint64 Cycles);

	// times a section while the log runs (two clock reads, nothing otherwise)
	struct FScope
	{
		explicit FScope(ESection InSection) : Section(InSection), Start(bActive ? FPlatformTime::Cycles64() : 0) {}
		~FScope()
		{
			if (Start != 0)
			{
				AddTime(Section, FPlatformTime::Cycles64() - Start);
			}
		}
		FScope(const FScope&) = delete;
		FScope& operator=(const FScope&) = delete;

	private:
		ESection Section;
		uint64 Start;
	};
}
