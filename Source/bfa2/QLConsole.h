// The console without the stray "^": Quake Live's toggle key on a German keyboard is a dead key, so Windows delivers
// its "^" with the next key typed (the engine only swallows the key press itself). The caret toggles the console, so it
// can never be typed on purpose there anyway.

#pragma once

#include "CoreMinimal.h"
#include "Engine/Console.h"
#include "QLConsole.generated.h"

UCLASS()
class UQLConsole : public UConsole
{
	GENERATED_BODY()

public:
	virtual bool InputChar(FInputDeviceId DeviceId, const FString& Unicode) override;
};
