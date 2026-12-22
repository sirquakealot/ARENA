// Quake configs (section 36): the game keeps its settings like Quake Live, as console scripts in <project>/baseq3:
// settings.cfg (game options and the key binds) and video.cfg (screen and picture), written when something
// changes and run at startup, then autoexec.cfg if there is one. "exec <file>" runs any config from baseq3/
// or from Quake Live's paks (configs from elsewhere only through Import Configs / importcfg <path>).
// Lines: seta / set / sets / setu <cvar> "<value>", "<cvar> <value>", bind <key> "<commands>", unbind <key>,
// unbindall, exec <file>, alias <name> "<commands>", vstr <cvar>, cvaradd <cvar> <amount>, echo; ";" separates
// commands, // starts a comment. Cvars this game does not know (Quake Live has more, other tools add their own)
// are skipped and counted.

#pragma once

#include "CoreMinimal.h"

namespace QLConfig
{
	// Key binds by Quake key name (upper case: "MOUSE1", "SPACE", "Q", "F3", "KP_ENTER") -> commands.
	const TMap<FString, FString>& Binds();
	// Counts every change of the binds (the player controller rebuilds its key map when it changes).
	int32 BindsVersion();
	void SetBind(const FString& QuakeKey, const FString& Command);
	void RemoveBind(const FString& QuakeKey);
	void ClearBinds();
	void SetDefaultBinds();
	// Quake key name <-> engine key name ("MOUSE1" <-> "LeftMouseButton"); empty if unknown.
	FString EngineKeyName(const FString& QuakeKey);
	FString QuakeKeyName(const FString& EngineKey);

	// alias <name> "<commands>"
	const FString* FindAlias(const FString& Name);

	struct FExecResult
	{
		int32 Cvars = 0;
		int32 Binds = 0;
		int32 Commands = 0;
		TArray<FString> UnknownCvars;
	};
	// Runs config text. Commands that are neither config commands nor cvars go to Console (the player's console;
	// may be empty, then they are dropped).
	FExecResult Exec(const FString& Text, const TFunction<void(const FString&)>& Console);
	// A config by name (".cfg" may be left out); false if not found.
	bool ExecFile(const FString& Name, const TFunction<void(const FString&)>& Console, FExecResult* Out = nullptr);

	// Options -> Import Configs: runs the configs one after the other, the oldest file first, so of two settings of the
	// same cvar or key the newer file's wins. Each line of OutLog: "name: n cvars, n binds ...". The result is saved in
	// settings.cfg like any change.
	void ImportConfigs(const TArray<FString>& Paths, const TFunction<void(const FString&)>& Console, TArray<FString>& OutLog);
	// A config's HUD (cg_hudFiles "ui/x.cfg") comes along: the ui folder next to the config is copied into baseq3/ui.

	// Startup (QLCvars::Register): video.cfg, settings.cfg, autoexec.cfg. False if settings.cfg was not there yet.
	bool LoadAtStartup();
	// Writes settings.cfg / video.cfg if their content changed (automated test runs never write).
	void SaveIfChanged();
	// <project>/baseq3
	FString ConfigDir();

	// The cvars that are saved: video ones go to video.cfg, the others to settings.cfg.
	void RegisterArchived(const FString& Cvar, bool bVideo);
}
