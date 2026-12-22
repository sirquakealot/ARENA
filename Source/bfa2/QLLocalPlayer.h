// The local player: Quake's "exec <file>" runs Quake configs (QLConfig) instead of the engine's own exec, which
// would look for a file of engine console commands. Set as the engine's LocalPlayerClassName (DefaultEngine.ini).

#pragma once

#include "CoreMinimal.h"
#include "Engine/LocalPlayer.h"
#include "QLLocalPlayer.generated.h"

UCLASS()
class BFA2_API UQLLocalPlayer : public ULocalPlayer
{
	GENERATED_BODY()

public:
	virtual bool Exec(UWorld* InWorld, const TCHAR* Cmd, FOutputDevice& Ar) override;
	// "?ver=<n>": the server turns away a game of another version (QLDiag::NetVersion)
	virtual FString GetGameLoginOptions() const override;
};
