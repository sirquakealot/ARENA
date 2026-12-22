// Things the packaged Shipping game needs and the engine does not give it there: an own text log, a scripted run,
// a screenshot and a state report (tests of the package), the version the client and the server must share, and the
// server mode (-qlserver: the game hosts without window, sound and local player; a text console instead).

#pragma once

#include "CoreMinimal.h"

class UWorld;
class APlayerController;

namespace QLDiag
{
	// The version a client and a server must share: raise it whenever replicated data, RPCs or the movement change.
	constexpr int32 NetVersion = 13; // 13: open source release, no master server / server list (22.12.2026), 12: 12: g_teleportKeepAngle, game modes "ffa pql vamp" (21.11.),4: map download, 5: voice chat (17.11.), 6: projectiles through teleporters, death gore (18.11.), 7: portals out along the normal, dance (19.11.), 8: admin commands (19.11.), 9: taunt instead of dance, server map list, vote result, footstep rule, portal angle (20.11.), 10: forced spawn angles in the move state (20.11.), 11: pm_crouchLedge (20.11.)

	// -qlserver: this process is the server software (no window, no sound, the local player never joins the game).
	bool IsServerMode();
	// The server's own (hidden) local player: never listed, never counted.
	bool IsHiddenHost(const APlayerController* Player);

	// One line into the own log (-qllog=<file>, also in Shipping), the server console and the engine log.
	void Line(const FString& Text);
	// The same without the engine log (for lines the caller logs itself).
	void Echo(const FString& Text);

	// -qlexec="seconds:command;seconds:command": run through the local player's console, clock = process wide
	// (it goes on across map changes; Shipping has no -ExecCmds). True while a script was given.
	bool HasScript();
	void TickScript(APlayerController* Player);

	// A screenshot with the HUD / menu into <Saved>/Screenshots/<Name>.png (works in Shipping).
	void Screenshot(const FString& Name);
	// The state as text lines (through Line): build, files, map, factory, movement, HUD, picture settings, players.
	void Report(UWorld* World);

	// Server mode: the text console (typed lines run as console commands) and the start of the first map.
	void StartServer(APlayerController* MenuPlayer);
	void TickServer(UWorld* World);
	// The admin's "!rcon <command>": one line run like typed into the server console (a cvar alone shows its value,
	// status, quit); the lines it prints also go into OutLines.
	void Rcon(UWorld* World, const FString& Command, TArray<FString>& OutLines);
}

// A log line that also reaches the own log and the server console (match, chat, joins).
#define QL_ECHO_LOG(Format, ...) QLDiag::Line(FString::Printf(Format, ##__VA_ARGS__))
