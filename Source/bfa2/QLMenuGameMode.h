// The main menu level (/Game/Maps/MainMenu, the game's start map): the main menu (QLMenu::OpenFrontEnd: Multiplayer,
// Options, Quit) with the menu music (baseq3/music). Behind it a Quake map (ui_menuMap, default campgrounds) with a
// camera flying through it at head height: from spawn point to item to spawn point, always to the nearest one it can
// see, on a smooth curve, looking ahead. Only the longest such stretch is flown; at its end it starts over.
// On the map runs a free for all of ui_menuBots bots (default 10, nightmare skill, random player models) that never
// ends (an endless warmup: no limits, no map change); nothing of it is heard, only the music plays. The player only
// watches (no body, not one of the players). The mode from before (factory) comes back when the menu closes.
// Without Quake Live files the menu stays on a dark background. The server software (-qlserver) starts here too:
// no map, no bots.

#pragma once

#include "CoreMinimal.h"
#include "QLGameMode.h"
#include "QLMenuGameMode.generated.h"

class ACameraActor;
class AQLBspMap;

UCLASS()
class BFA2_API AQLMenuGameMode : public AQLGameMode
{
	GENERATED_BODY()

public:
	AQLMenuGameMode();
	virtual void InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage) override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void PostLogin(APlayerController* NewPlayer) override;
	virtual void HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer) override;
	virtual void Logout(AController* Exiting) override;

	// the main menu's world: its game is not heard (only the menu music) and every bot keeps its own model
	static bool IsMenuWorld(const UWorld* World);

private:
	// one stretch of the flight: points along the curve (UE space) and the distance flown at each
	struct FFlightRun
	{
		TArray<FVector> Points;
		TArray<double> Distance;
	};

	void BuildFlight();
	FVector SampleRun(const FFlightRun& Run, double At) const;
	void AddMenuBot();

	UPROPERTY(Transient)
	TObjectPtr<AQLBspMap> Backdrop;
	UPROPERTY(Transient)
	TObjectPtr<ACameraActor> Camera;

	TArray<FFlightRun> Runs;
	int32 RunIndex = 0;
	double RunDistance = 0.0;
	bool bFlightReady = false;
	bool bSnapView = true; // the next frame sets the view without easing (start, a cut)

	// the bots' game
	bool bBotGame = false;
	int32 MenuBotsAdded = 0;
	double NextMenuBot = 0.0;
	TArray<FString> MenuModels; // the player models, shuffled: one each
	FString FactoryBefore;      // the mode of the game before the menu (back when the menu closes)
	bool bFactorySwitched = false;
};
