// Chat input like Quake Live's messagemode (T) / messagemode2 (Y): a "say:" / "say_team:" line at the bottom left;
// Enter sends it (say / say_team), Escape cancels. The messages themselves go through the server
// (AQLPlayerController::ServerSay -> AQLGameMode::Chat) and are drawn by the HUD.

#pragma once

#include "CoreMinimal.h"

class APlayerController;

namespace QLChat
{
	void OpenInput(APlayerController* PC, bool bTeam);
	void CloseInput();
	bool IsTyping();
	// Quake color codes (^1 ...) out of a text
	FString StripColors(const FString& Text);
}
