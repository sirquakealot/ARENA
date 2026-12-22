// The options of the menu (Escape -> Optionen): every setting with its Quake Live cvar, a German label and an
// explanation, grouped in sections of pages: Spiel (game), Video, Tasten (key binds), Regeln (server and match
// rules) and Physik (movement and weapon values). Changing one sets the cvar at once; the configs (QLConfig) save
// the client ones (the rules and physics come from pm_preset and the factories and are not saved).

#pragma once

#include "CoreMinimal.h"

enum class EQLOptionType : uint8
{
	Bool,       // 0 / 1
	Choice,     // one of Choices
	Range,      // a number from Min to Max
	Text,       // free text (commands, file names, colors)
	Resolution, // the screen resolution (r_customWidth / r_customHeight)
	Info,       // shown only (New Commands): the value and the cvar's own help, set in Game / Video or the console
};

enum class EQLOptionPage : uint8
{
	Game,
	Video,
	Keys,
	Rules,
	Physics,
	NewCmds,    // the commands and cvars this game adds to Quake Live's, explained (read only)
	Import,     // Import Configs: the Quake Live folder (pak00 + all configs) or single configs (QLMenu draws it)
};

struct FQLOptionChoice
{
	FString Label;
	FString Value;
};

struct FQLOption
{
	FString Cvar;              // Keys: the command the key runs
	EQLOptionPage Page = EQLOptionPage::Game;
	FString Section;
	FString Label;
	FString Help;
	EQLOptionType Type = EQLOptionType::Bool;
	TArray<FQLOptionChoice> Choices;
	float Min = 0.f;
	float Max = 1.f;
	float Step = 0.1f;
	bool bNextMap = false;     // takes effect when a map is loaded
	bool bArchive = true;      // saved in settings.cfg / video.cfg (not the server rules and physics)
	bool bModels = false;      // Choice: the player models found in the Quake files (models/players/*), filled when shown
};

namespace QLOptions
{
	const TArray<FQLOption>& All();
	// every option's cvar is saved (video ones in video.cfg), except the rules and physics pages
	void RegisterArchived();
	// "Standard": every option of the page back to its default (Keys: the default binds, Physics: pm_preset)
	void ResetPage(EQLOptionPage Page);
}
