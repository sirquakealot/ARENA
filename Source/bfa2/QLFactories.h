// Quake Live factories (section 3): a base game type plus cvar overrides. Built in: ffa, duel, tdm, ctf, ca
// with Quake-Live-style defaults; more from every *.factories file in the project's Factories folder
// (Quake Live's JSON: an array of { author, description, basegt, id, title, cvars }), e.g. the user's
// CTF PQL VAMP, CA PQL VAMP and Battle Royale. Applying a factory first resets everything the previous one
// changed, takes the movement values from pm_preset, sets the base game type's defaults, then the
// factory's cvars (duplicate keys: the last value wins; unknown cvars are logged once and ignored).
// Console: factorylist, "map <map> <factory id>", "factory <id>" (reloads the current map with it).
// Game modes put together from words: a game type (ffa, duel, tdm, ctf, ca) and "pql" and / or "vamp" - "ffa pql",
// "duel vamp", "ca pql vamp". pql = the PQL movement (air control, ramp jumps, 50 ms between jumps, instant weapon
// switch) with the weapon values of the user's PQL factories; vamp = 75 % vampiric damage, 250 health (+50), no
// armor. Where a factory file has that mode (title "CA PQL VAMP" with basegt ca) its own values are used.
// "pql" or "pqlvamp" alone are no game mode any more (the game type is always said).

#pragma once

#include "CoreMinimal.h"

struct FQLFactory
{
	FString Id;
	FString Title;
	FString Description;
	FString Author;
	FString BaseGt; // ffa, duel, tdm, ctf, ca
	TArray<TPair<FString, FString>> Cvars;
	FString File;   // where it came from ("built in" for the five base types)
};

class BFA2_API FQLFactories
{
public:
	static FQLFactories& Get();

	// Built-in factories plus the Factories/*.factories files (loaded on first use, again with Reload).
	const TArray<FQLFactory>& All();
	const FQLFactory* Find(const FString& Id);
	// What a player types after the map: a game type with pql / vamp ("ca pql vamp", "ffa pql"), a factory id
	// ("battleroyale"), the title or words of it. Null if nothing or more than one factory fits (OutWhy says which).
	const FQLFactory* Resolve(const FString& Text, FString* OutWhy = nullptr);
	// A line for the player: the engine log, the game's own console (Shipping) and the own log.
	static void Say(const FString& Text);
	// "CA PQL VAMP (pqlvamp), air control on" / "... air control OFF (for CA PQL VAMP: ca pql vamp)"
	FString Describe(const FQLFactory& Factory);
	void Reload();

	// The name to show: the title, or the description when another factory has the same title.
	FString DisplayName(const FQLFactory& Factory);

	// Server: applies the factory's cvars (see above). False for an unknown id.
	bool Apply(const FString& Id);
	// Back to factory Id after a temporary one (the main menu's bot game); empty = none: every cvar a factory changed
	// back to its own value, the movement from pm_preset.
	void Restore(const FString& Id);
	// The applied factory's id (empty = none yet: the cvars' own defaults, like ffa).
	const FString& GetCurrentId() const { return CurrentId; }

	// QL g_gametype number of a base game type (ffa 0, duel 1, tdm 3, ca 4, ctf 5).
	static int32 GameTypeOf(const FString& BaseGt);

private:
	void EnsureLoaded();
	void LoadFile(const FString& Path);
	// the factory of a game type with pql / vamp: a factory file's own (same base type, title of exactly these
	// words) or the one put together from the layers
	const FQLFactory* FindMode(const FString& BaseGt, bool bPql, bool bVamp);
	bool SetCvar(const FString& Name, const FString& Value);

	TArray<FQLFactory> Factories;
	bool bLoaded = false;
	// the value each cvar had before any factory touched it
	TMap<FString, FString> Defaults;
	TSet<FString> LoggedUnknown;
	FString CurrentId;
};
