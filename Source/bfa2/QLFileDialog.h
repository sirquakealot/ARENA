// Windows' own open dialogs (the editor's DesktopPlatform module is not in a packaged game): a folder (the Quake Live
// install) or config files (*.cfg). False when cancelled or not on Windows.

#pragma once

#include "CoreMinimal.h"

namespace QLFileDialog
{
	bool PickFolder(const FString& Title, FString& OutFolder);
	bool PickFiles(const FString& Title, const FString& FilterName, const FString& FilterPattern, TArray<FString>& OutFiles);
}
