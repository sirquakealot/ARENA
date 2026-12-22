// The in-game menu (Escape, or a key bound to "togglemenu"): Weiterspielen, Optionen (the pages Spiel, Video and
// Tasten: every option of QLOptions with its explanation and cvar, keys bound by clicking), Config laden (exec,
// e.g. the player's Quake Live repconfig.cfg) and Beenden. Slate widgets over the game viewport; the game keeps
// running underneath (online it has to).

#pragma once

#include "CoreMinimal.h"

class APlayerController;

namespace QLMenu
{
	void Toggle(APlayerController* PC);
	void Open(APlayerController* PC);
	// the main menu of the start level (QLMenuGameMode): Multiplayer (join / start a server), Optionen, Beenden and
	// the menu music (cg_menuMusic); Escape does not close it
	void OpenFrontEnd(APlayerController* PC);
	// why the last join failed (shown in the main menu), and clearing it
	const FString& LastConnectError();
	void ClearConnectError();
	void Close();
	bool IsOpen();
	// Online: the maps the server has (AQLPlayerController::ClientServerMaps); the Call Vote window shows these
	void SetServerMaps(const TArray<FString>& Maps);
}
