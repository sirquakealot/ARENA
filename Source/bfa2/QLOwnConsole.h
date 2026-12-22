// The game's own console for the packaged Shipping build, where the engine's console is compiled out (the launcher
// engine cannot build a Shipping target with ALLOW_CONSOLE_IN_SHIPPING). ~ / ^ toggles it (AQLPlayerController), Enter
// runs the line through the player like the engine console (configs, binds, cvars, commands), Up / Down walk the
// history, Tab completes cvar and command names. In other builds the engine console stays; "qlconsole" opens this one.

#pragma once

#include "CoreMinimal.h"

class APlayerController;

namespace QLOwnConsole
{
	// true where the engine has no console of its own (Shipping)
	bool IsNeeded();
	void Toggle(APlayerController* PC);
	bool IsOpen();
	// a line in the console's output (chat lines in their color: Quake's green for chat, cyan for team chat)
	void Print(const FString& Line, const FLinearColor& Color = FLinearColor(0.85f, 0.85f, 0.85f));
	// Shipping: ~ / ^ open and close it everywhere (game, menus), before any widget sees the key
	void InstallKeyHook();
}
