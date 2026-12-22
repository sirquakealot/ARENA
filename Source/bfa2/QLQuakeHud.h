// Quake Live HUD files (the menu script of Quake III Team Arena / Quake Live): cg_hudFiles names a cfg with
// loadMenu { "ui/x.menu" }, each .menu holds menuDef / itemDef blocks. Read with the #defines of ui/menudef.h
// from the player's Quake Live files and drawn on the 640 x 480 virtual screen with Quake Live's widescreen
// anchors. The ownerdraws (CG_PLAYER_HEALTH, CG_RED_SCORE, CG_PLAYER_OBIT ...) show this game's values; the
// text uses Quake Live's font (fonts/handelgothic.ttf).
// cg_hudFiles empty or "none" = the built-in HUD (an imported HUD sets cg_hudFiles; nothing is looked up). "loadhud" reads the files again.

#pragma once

#include "CoreMinimal.h"

class UCanvas;

// What the ownerdraws show; the game HUD fills it every frame.
struct FQLHudState
{
	int32 Health = 0;
	int32 Armor = 0;
	int32 MaxHealth = 100;
	int32 Weapon = 0;
	int32 Ammo = 0;              // -1 = infinite
	uint32 Powerups = 0;         // QMove::Powerup bits
	float PowerupSeconds[6] = {};
	uint8 Holdable = 0;
	int32 GameType = 0;          // Quake Live numbers (cg_gametype)
	bool bTeamGame = false;
	bool bRoundMode = false;
	int32 Team = 0;              // 0 none, 1 red, 2 blue
	int32 RedScore = 0;
	int32 BlueScore = 0;
	int32 RedAlive = 0;
	int32 BlueAlive = 0;
	int32 Score = 0;
	int32 Rank = 1;              // 1 = leading or tied for the lead
	int32 FirstScore = 0;
	int32 SecondScore = 0;
	int32 FragLimit = 0;
	int32 Round = 0;
	FString LevelTime;
	FString RoundTime;
	bool bOvertime = false;
	bool bSuddenDeath = false;
	bool bDead = false;
	bool bSpectator = false;
	int32 RedFlag = -1;          // CTF: 0 at the base, 1 carried, 2 dropped; -1 no flag
	int32 BlueFlag = -1;

	struct FObit
	{
		FString Killer;          // empty: died by the world or by own hand
		FString Victim;
		uint8 Weapon = 0;        // weapon icon between the names, 0 = none
		int32 KillerTeam = 0;
		int32 VictimTeam = 0;
		double Age = 0.0;        // seconds
	};
	TArray<FObit> Obits;         // oldest first
};

class BFA2_API FQLQuakeHud
{
public:
	static FQLQuakeHud& Get();

	// A Quake Live HUD is loaded (loads it on first use).
	bool IsActive();
	// One line for reports: which HUD is drawn, and whether the file of cg_hudFiles is missing.
	FString Describe();
	// cg_hudFiles names a HUD whose files are not in baseq3/ui (the built-in HUD is drawn instead).
	bool IsMissing();
	// Read the files again (loadhud, a changed cg_hudFiles).
	void Reload();
	// Does the HUD draw this ownerdraw (e.g. TEXT("CG_PLAYER_OBIT"))? The built-in HUD leaves those parts out.
	bool Draws(const TCHAR* OwnerDrawName);
	void Draw(UCanvas* Canvas, const FQLHudState& State);
	// The kill feed of the built-in HUD in Quake Live's style (killer [weapon icon] victim, top left like Quake Live's
	// own HUD). False if Quake Live's font is missing (then the plain text feed is drawn).
	bool DrawBuiltInObits(UCanvas* Canvas, const FQLHudState& State);
	// The lowest pixel row of the kill feed area drawn this frame when it is in the left half (debug text goes
	// below it), 0 = none.
	float GetObitBottom() const;

	~FQLQuakeHud();

private:
	struct FImpl;
	TUniquePtr<FImpl> Impl;
	FQLQuakeHud();
	void EnsureLoaded();
};
