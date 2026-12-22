#include "QLConfig.h"
#include "QLOwnConsole.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"
#include "QLQuakeAssets.h"
#include "QLQuakeSounds.h"
#include "HAL/FileManager.h"

#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLDiag.h"
#include "QLQuakeFS.h"
#include "QLQuakeHud.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <Windows.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

namespace
{
	TMap<FString, FString> BindTable;
	int32 BindVersion = 1;
	TMap<FString, FString> Aliases;
	// never save while configs are being read or before the saved ones are loaded: in the packaged game setting the
	// video cvars at startup makes the engine call the cvar sinks at once, and a save then wrote the defaults (no
	// binds) over the player's settings.cfg before it was read
	bool bStartupLoaded = false; // (ExecDepth below counts the configs being read)

	// Quake Live renamed a few cvars over the years, and this game gave two match cvars other names before it had
	// the Quake Live ones; configs still use the old names
	IConsoleVariable* FindQuakeCvar(const FString& Name)
	{
		static const TMap<FString, FString> Renamed = {
			{ TEXT("cg_screendamage_alpha"), TEXT("cg_screenDamageAlpha") },
			{ TEXT("cg_screendamage_alphateam"), TEXT("cg_screenDamageAlpha_Team") },
			{ TEXT("cg_lowammowarningweaponbar"), TEXT("cg_lowAmmoWeaponBarWarning") },
			{ TEXT("r_enablebloom"), TEXT("r_bloom") },
			{ TEXT("r_vertexlight"), TEXT("r_vertexLight") },
			{ TEXT("g_countdown"), TEXT("g_warmup") },
			{ TEXT("g_warmupreadypercentage"), TEXT("sv_warmupReadyPercentage") },
		};
		const FString* NewName = Renamed.Find(Name.ToLower());
		return IConsoleManager::Get().FindConsoleVariable(NewName ? **NewName : *Name);
	}
	// Quake Live's low-detail picture settings: an imported config does not bring them along unless
	// cl_importLowDetail is 1 (the picture stays as good as it is; typed in the console they always work)
	TAutoConsoleVariable<int32> CVarImportLowDetail(TEXT("cl_importLowDetail"), 0,
		TEXT("Import Configs: 1 = also take Quake Live's low-detail picture settings (r_picmip, r_vertexLight, r_lightmaps, r_enableBloom, r_lodBias, r_subdivisions). 0 = leave the picture as it is."));
	TArray<FString> ImportKeptOut; // "r_picmip 3" ... of the running import
	bool IsLowDetailSetting(const FString& Name, const FString& Value)
	{
		const FString N = Name.ToLower();
		const float V = FCString::Atof(*Value);
		return (N == TEXT("r_picmip") && V > 0.f) || (N == TEXT("r_vertexlight") && V != 0.f)
			|| ((N == TEXT("r_enablebloom") || N == TEXT("r_bloom")) && V == 0.f) || (N == TEXT("r_lodbias") && V > 0.f) || (N == TEXT("r_subdivisions") && V > 4.f);
	}
	TSet<FString> GameCvars;   // saved to settings.cfg
	TSet<FString> VideoCvars;  // saved to video.cfg
	TArray<FString> GameOrder; // the order they were registered in (the files list them that way)
	TArray<FString> VideoOrder;
	FString LastWrittenSettings;
	FString LastWrittenVideo;
	int32 ExecDepth = 0;
	// while Options -> Import Configs runs a config: its folder (its "exec" lines find the configs next to it)
	FString ImportDir;
	// importing several configs merges their binds: only the first "unbindall" clears (a newer config wins a key,
	// it does not wipe the keys only an older one binds)
	bool bImporting = false;
	bool bImportBindsCleared = false;

	// Quake key names and the engine's (Quake writes letters and digits as they are)
	const TCHAR* const KeyPairs[][2] = {
		{ TEXT("TAB"), TEXT("Tab") }, { TEXT("ENTER"), TEXT("Enter") }, { TEXT("ESCAPE"), TEXT("Escape") }, { TEXT("SPACE"), TEXT("SpaceBar") },
		{ TEXT("BACKSPACE"), TEXT("BackSpace") }, { TEXT("UPARROW"), TEXT("Up") }, { TEXT("DOWNARROW"), TEXT("Down") }, { TEXT("LEFTARROW"), TEXT("Left") },
		{ TEXT("RIGHTARROW"), TEXT("Right") }, { TEXT("ALT"), TEXT("LeftAlt") }, { TEXT("CTRL"), TEXT("LeftControl") }, { TEXT("SHIFT"), TEXT("LeftShift") },
		{ TEXT("RALT"), TEXT("RightAlt") }, { TEXT("RCTRL"), TEXT("RightControl") }, { TEXT("RSHIFT"), TEXT("RightShift") },
		{ TEXT("CAPSLOCK"), TEXT("CapsLock") }, { TEXT("INS"), TEXT("Insert") }, { TEXT("DEL"), TEXT("Delete") }, { TEXT("PGDN"), TEXT("PageDown") },
		{ TEXT("PGUP"), TEXT("PageUp") }, { TEXT("HOME"), TEXT("Home") }, { TEXT("END"), TEXT("End") }, { TEXT("PAUSE"), TEXT("Pause") },
		{ TEXT("MOUSE1"), TEXT("LeftMouseButton") }, { TEXT("MOUSE2"), TEXT("RightMouseButton") }, { TEXT("MOUSE3"), TEXT("MiddleMouseButton") },
		{ TEXT("MOUSE4"), TEXT("ThumbMouseButton") }, { TEXT("MOUSE5"), TEXT("ThumbMouseButton2") }, { TEXT("MWHEELUP"), TEXT("MouseScrollUp") },
		{ TEXT("MWHEELDOWN"), TEXT("MouseScrollDown") },
		{ TEXT("KP_HOME"), TEXT("NumPadSeven") }, { TEXT("KP_UPARROW"), TEXT("NumPadEight") }, { TEXT("KP_PGUP"), TEXT("NumPadNine") },
		{ TEXT("KP_LEFTARROW"), TEXT("NumPadFour") }, { TEXT("KP_5"), TEXT("NumPadFive") }, { TEXT("KP_RIGHTARROW"), TEXT("NumPadSix") },
		{ TEXT("KP_END"), TEXT("NumPadOne") }, { TEXT("KP_DOWNARROW"), TEXT("NumPadTwo") }, { TEXT("KP_PGDN"), TEXT("NumPadThree") },
		{ TEXT("KP_INS"), TEXT("NumPadZero") }, { TEXT("KP_DEL"), TEXT("Decimal") }, { TEXT("KP_SLASH"), TEXT("Divide") }, { TEXT("KP_STAR"), TEXT("Multiply") },
		{ TEXT("KP_MINUS"), TEXT("Subtract") }, { TEXT("KP_PLUS"), TEXT("Add") }, { TEXT("KP_NUMLOCK"), TEXT("NumLock") },
		// the engine does not tell the keypad's Enter from the main one: KP_ENTER binds Enter (unless ENTER has a bind)
		{ TEXT("KP_ENTER"), TEXT("Enter") },
		{ TEXT("SEMICOLON"), TEXT("Semicolon") }, { TEXT(";"), TEXT("Semicolon") }, { TEXT("-"), TEXT("Hyphen") }, { TEXT("="), TEXT("Equals") },
		{ TEXT("["), TEXT("LeftBracket") }, { TEXT("]"), TEXT("RightBracket") }, { TEXT("\\"), TEXT("Backslash") }, { TEXT("'"), TEXT("Apostrophe") },
		{ TEXT(","), TEXT("Comma") }, { TEXT("."), TEXT("Period") }, { TEXT("/"), TEXT("Slash") }, { TEXT("`"), TEXT("Tilde") }, { TEXT("~"), TEXT("Tilde") },
		{ TEXT("0"), TEXT("Zero") }, { TEXT("1"), TEXT("One") }, { TEXT("2"), TEXT("Two") }, { TEXT("3"), TEXT("Three") }, { TEXT("4"), TEXT("Four") },
		{ TEXT("5"), TEXT("Five") }, { TEXT("6"), TEXT("Six") }, { TEXT("7"), TEXT("Seven") }, { TEXT("8"), TEXT("Eight") }, { TEXT("9"), TEXT("Nine") },
	};

	// Quake Live reads keys by their place on a US keyboard, the engine by what is printed on them: on a QWERTZ
	// keyboard (Y where US has Z) Quake's "y" is the key printed Z and the other way round
	FString SwapYZ(const FString& Key)
	{
#if PLATFORM_WINDOWS
		static const bool bQwertz = ::MapVirtualKeyW('Y', MAPVK_VK_TO_VSC) == 0x2C;
		if (bQwertz && (Key == TEXT("Y") || Key == TEXT("Z")))
		{
			return Key == TEXT("Y") ? TEXT("Z") : TEXT("Y");
		}
#endif
		return Key;
	}

	// "f09" -> "F9", "mouse1" -> "MOUSE1", "a" -> "A"
	FString Canonical(const FString& Key)
	{
		FString K = Key.TrimStartAndEnd().ToUpper();
		if (K.Len() >= 2 && K[0] == TEXT('F') && K.Mid(1).IsNumeric())
		{
			K = FString::Printf(TEXT("F%d"), FCString::Atoi(*K.Mid(1)));
		}
		return K;
	}

	FString ReadLatin1(const TArray<uint8>& Bytes)
	{
		FString Text;
		Text.Reserve(Bytes.Num());
		for (const uint8 B : Bytes)
		{
			Text.AppendChar(static_cast<TCHAR>(B));
		}
		return Text;
	}

	// Quake command lines: ";" and line ends separate commands (not inside quotes), "//" starts a comment.
	TArray<FString> SplitCommands(const FString& Text)
	{
		TArray<FString> Out;
		FString Current;
		bool bQuote = false;
		for (int32 I = 0; I < Text.Len(); ++I)
		{
			const TCHAR C = Text[I];
			if (C == TEXT('"'))
			{
				bQuote = !bQuote;
				Current.AppendChar(C);
				continue;
			}
			if (!bQuote && C == TEXT('/') && I + 1 < Text.Len() && Text[I + 1] == TEXT('/'))
			{
				while (I < Text.Len() && Text[I] != TEXT('\n'))
				{
					++I;
				}
				Out.Add(Current);
				Current.Reset();
				continue;
			}
			if ((!bQuote && C == TEXT(';')) || C == TEXT('\n') || C == TEXT('\r'))
			{
				if (C != TEXT(';'))
				{
					bQuote = false;
				}
				Out.Add(Current);
				Current.Reset();
				continue;
			}
			Current.AppendChar(C);
		}
		Out.Add(Current);
		Out.RemoveAll([](const FString& S) { return S.TrimStartAndEnd().IsEmpty(); });
		return Out;
	}

	// Words of one command; a quoted word keeps its spaces (and its ";")
	TArray<FString> Words(const FString& Command)
	{
		TArray<FString> Out;
		int32 I = 0;
		while (I < Command.Len())
		{
			while (I < Command.Len() && FChar::IsWhitespace(Command[I]))
			{
				++I;
			}
			if (I >= Command.Len())
			{
				break;
			}
			FString Word;
			if (Command[I] == TEXT('"'))
			{
				++I;
				while (I < Command.Len() && Command[I] != TEXT('"'))
				{
					Word.AppendChar(Command[I++]);
				}
				++I;
			}
			else
			{
				while (I < Command.Len() && !FChar::IsWhitespace(Command[I]))
				{
					Word.AppendChar(Command[I++]);
				}
			}
			Out.Add(Word);
		}
		return Out;
	}

	FString Rest(const TArray<FString>& W, int32 From)
	{
		FString Out;
		for (int32 I = From; I < W.Num(); ++I)
		{
			Out += (I > From ? TEXT(" ") : TEXT("")) + W[I];
		}
		return Out;
	}

	// Binds and cg_weaponConfig_* keep only commands the game knows: a part that sets a cvar this game doesn't have
	// ("some_name 1") is left out (other tools' cvars never get into the settings). A bind left empty is dropped.
	FString KnownCommandsOnly(const FString& Commands)
	{
		TArray<FString> Kept;
		for (const FString& Part : SplitCommands(Commands))
		{
			const FString Trimmed = Part.TrimStartAndEnd();
			FString First = Trimmed;
			Trimmed.Split(TEXT(" "), &First, nullptr);
			const bool bCvarLike = First.Contains(TEXT("_")) && !First.StartsWith(TEXT("+")) && !First.StartsWith(TEXT("-"));
			if (Trimmed.IsEmpty() || (bCvarLike && !FindQuakeCvar(First) && !IConsoleManager::Get().FindConsoleObject(*First) && !Aliases.Contains(First.ToLower())))
			{
				continue;
			}
			Kept.Add(Trimmed);
		}
		return FString::Join(Kept, TEXT("; "));
	}

	FString Quoted(const FString& Value)
	{
		return TEXT("\"") + Value.Replace(TEXT("\""), TEXT("'")) + TEXT("\"");
	}

	bool IsTestRun()
	{
		return FApp::IsUnattended() || QLDiag::HasScript() || QLDiag::IsServerMode() || QLCvars::TestInput() != 0 || QLCvars::TestDuration() > 0.f || !QLCvars::TestShots().IsEmpty()
			|| QLCvars::TestRecordAudio() > 0.f;
	}

	bool WriteIfChanged(const FString& Path, const FString& Text, FString& Last)
	{
		if (Text == Last)
		{
			return false;
		}
		FString OnDisk;
		if (FFileHelper::LoadFileToString(OnDisk, *Path) && OnDisk == Text)
		{
			Last = Text;
			return false;
		}
		if (FFileHelper::SaveStringToFile(Text, *Path, FFileHelper::EEncodingOptions::ForceAnsi))
		{
			Last = Text;
			return true;
		}
		UE_LOG(LogQL, Warning, TEXT("Config: cannot write %s"), *Path);
		return false;
	}
}

namespace QLConfig
{
	const TMap<FString, FString>& Binds() { return BindTable; }
	int32 BindsVersion() { return BindVersion; }

	void SetBind(const FString& QuakeKey, const FString& Command)
	{
		const FString Key = Canonical(QuakeKey);
		if (!Key.IsEmpty())
		{
			BindTable.Add(Key, Command);
			++BindVersion;
		}
	}

	void RemoveBind(const FString& QuakeKey)
	{
		if (BindTable.Remove(Canonical(QuakeKey)) > 0)
		{
			++BindVersion;
		}
	}

	void ClearBinds()
	{
		BindTable.Reset();
		++BindVersion;
	}

	void SetDefaultBinds()
	{
		// Quake Live's defaults for the keys this game uses
		BindTable.Reset();
		const TCHAR* const Defaults[][2] = {
			{ TEXT("W"), TEXT("+forward") }, { TEXT("S"), TEXT("+back") }, { TEXT("A"), TEXT("+moveleft") }, { TEXT("D"), TEXT("+moveright") },
			{ TEXT("SPACE"), TEXT("+moveup") }, { TEXT("CTRL"), TEXT("+movedown") }, { TEXT("C"), TEXT("+movedown") }, { TEXT("MOUSE1"), TEXT("+attack") },
			{ TEXT("MOUSE2"), TEXT("+zoom") }, { TEXT("E"), TEXT("+button2") }, { TEXT("SHIFT"), TEXT("+speed") }, { TEXT("TAB"), TEXT("+scores") },
			{ TEXT("F3"), TEXT("readyup") }, { TEXT("T"), TEXT("messagemode") }, { TEXT("Y"), TEXT("messagemode2") }, { TEXT("V"), TEXT("+voice") }, { TEXT("F1"), TEXT("vote yes") }, { TEXT("J"), TEXT("taunt") },
			{ TEXT("F2"), TEXT("vote no") }, { TEXT("ESCAPE"), TEXT("togglemenu") }, { TEXT("MWHEELUP"), TEXT("weapprev") }, { TEXT("MWHEELDOWN"), TEXT("weapnext") },
			{ TEXT("1"), TEXT("weapon 1") }, { TEXT("2"), TEXT("weapon 2") }, { TEXT("3"), TEXT("weapon 3") }, { TEXT("4"), TEXT("weapon 4") },
			{ TEXT("5"), TEXT("weapon 5") }, { TEXT("6"), TEXT("weapon 6") }, { TEXT("7"), TEXT("weapon 7") }, { TEXT("8"), TEXT("weapon 8") },
		};
		for (const auto& Pair : Defaults)
		{
			BindTable.Add(Pair[0], Pair[1]);
		}
		++BindVersion;
	}

	FString EngineKeyName(const FString& QuakeKey)
	{
		const FString Key = Canonical(QuakeKey);
		for (const auto& Pair : KeyPairs)
		{
			if (Key == Pair[0])
			{
				return Pair[1];
			}
		}
		// letters and the function keys have the same names
		if (Key.Len() == 1 && FChar::IsAlpha(Key[0]))
		{
			return SwapYZ(Key);
		}
		if (Key.Len() >= 2 && Key[0] == TEXT('F') && Key.Mid(1).IsNumeric())
		{
			return Key;
		}
		return FString();
	}

	FString QuakeKeyName(const FString& EngineKey)
	{
		// the first name in the table is Quake's usual one ("SEMICOLON" before ";")
		for (const auto& Pair : KeyPairs)
		{
			if (EngineKey.Equals(Pair[1], ESearchCase::IgnoreCase))
			{
				return Pair[0];
			}
		}
		return SwapYZ(EngineKey.ToUpper());
	}

	const FString* FindAlias(const FString& Name)
	{
		return Aliases.Find(Name.ToLower());
	}

	FExecResult Exec(const FString& Text, const TFunction<void(const FString&)>& Console)
	{
		FExecResult Result;
		if (ExecDepth > 16)
		{
			return Result; // alias loops
		}
		++ExecDepth;
		for (const FString& Command : SplitCommands(Text))
		{
			const TArray<FString> W = Words(Command);
			if (W.Num() == 0)
			{
				continue;
			}
			const FString Name = W[0].ToLower();
			if (Name == TEXT("set") || Name == TEXT("seta") || Name == TEXT("sets") || Name == TEXT("setu"))
			{
				if (W.Num() >= 2)
				{
					if (bImporting && CVarImportLowDetail.GetValueOnGameThread() == 0 && IsLowDetailSetting(W[1], Rest(W, 2)))
					{
						ImportKeptOut.AddUnique(W[1] + TEXT(" ") + Rest(W, 2));
					}
					else if (IConsoleVariable* Var = FindQuakeCvar(W[1]))
					{
						const bool bCommandList = W[1].StartsWith(TEXT("cg_weaponConfig"), ESearchCase::IgnoreCase);
						Var->Set(bCommandList ? *KnownCommandsOnly(Rest(W, 2)) : *Rest(W, 2), ECVF_SetByConsole);
						++Result.Cvars;
					}
					else
					{
						Result.UnknownCvars.Add(W[1]);
					}
				}
			}
			else if (Name == TEXT("bind"))
			{
				if (W.Num() >= 3)
				{
					const FString Commands = KnownCommandsOnly(Rest(W, 2));
					if (!Commands.IsEmpty())
					{
						SetBind(W[1], Commands);
						++Result.Binds;
					}
				}
				else if (W.Num() == 2)
				{
					const FString* Current = BindTable.Find(Canonical(W[1]));
					UE_LOG(LogQL, Display, TEXT("%s = \"%s\""), *Canonical(W[1]), Current ? **Current : TEXT(""));
				}
			}
			else if (Name == TEXT("unbind") && W.Num() >= 2)
			{
				RemoveBind(W[1]);
			}
			else if (Name == TEXT("unbindall"))
			{
				if (!bImporting || !bImportBindsCleared)
				{
					ClearBinds();
					bImportBindsCleared = bImporting;
				}
			}
			else if (Name == TEXT("exec") && W.Num() >= 2)
			{
				FExecResult Inner;
				ExecFile(W[1], Console, &Inner);
				Result.Cvars += Inner.Cvars;
				Result.Binds += Inner.Binds;
				Result.Commands += Inner.Commands;
				Result.UnknownCvars.Append(Inner.UnknownCvars);
			}
			else if (Name == TEXT("alias") && W.Num() >= 2)
			{
				Aliases.Add(W[1].ToLower(), Rest(W, 2));
			}
			else if (Name == TEXT("vstr") && W.Num() >= 2)
			{
				if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*W[1]))
				{
					Exec(Var->GetString(), Console);
				}
			}
			else if ((Name == TEXT("cvaradd") || Name == TEXT("toggle")) && W.Num() >= 2)
			{
				if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*W[1]))
				{
					const float Value = Name == TEXT("toggle") ? (Var->GetFloat() != 0.f ? 0.f : 1.f) : Var->GetFloat() + (W.Num() >= 3 ? FCString::Atof(*W[2]) : 0.f);
					Var->Set(*FString::SanitizeFloat(Value), ECVF_SetByConsole);
					++Result.Cvars;
				}
			}
			else if (Name == TEXT("echo"))
			{
				UE_LOG(LogQL, Display, TEXT("%s"), *Rest(W, 1));
			}
			else if (const FString* Alias = FindAlias(Name))
			{
				const FString Body = *Alias;
				Exec(Body, Console);
			}
			else if (IConsoleVariable* Var = FindQuakeCvar(W[0]))
			{
				// "<cvar> <value>" like the Quake console
				if (W.Num() >= 2 && bImporting && CVarImportLowDetail.GetValueOnGameThread() == 0 && IsLowDetailSetting(W[0], Rest(W, 1)))
				{
					ImportKeptOut.AddUnique(W[0] + TEXT(" ") + Rest(W, 1));
				}
				else if (W.Num() >= 2)
				{
					Var->Set(*Rest(W, 1), ECVF_SetByConsole);
					++Result.Cvars;
				}
			}
			else if (Name.StartsWith(TEXT("cg_")) || Name.StartsWith(TEXT("r_")) || Name.StartsWith(TEXT("cl_")) || Name.StartsWith(TEXT("s_"))
				|| Name.StartsWith(TEXT("ui_")) || Name.StartsWith(TEXT("com_")) || Name.StartsWith(TEXT("m_")) || Name.StartsWith(TEXT("in_")))
			{
				Result.UnknownCvars.Add(W[0]); // a cvar this game does not have
			}
			else if (Console)
			{
				Console(Command.TrimStartAndEnd());
				++Result.Commands;
			}
		}
		--ExecDepth;
		if (ExecDepth == 0)
		{
			SaveIfChanged(); // a command or config from the console: its binds and cvars are kept
		}
		return Result;
	}

	bool ExecFile(const FString& Name, const TFunction<void(const FString&)>& Console, FExecResult* Out)
	{
		++ExecDepth;
		ON_SCOPE_EXIT
		{
			--ExecDepth;
		};
		FString File = Name.TrimStartAndEnd().TrimQuotes();
		if (!File.EndsWith(TEXT(".cfg"), ESearchCase::IgnoreCase))
		{
			File += TEXT(".cfg");
		}
		// the game's own folder first, then the player's Quake Live folder and Quake Live's files
		FString Text;
		// a full path (Options -> Import Configs), else the game's folder, then (while importing) the imported config's
		// folder
		const FString Direct = FPaths::IsRelative(File) ? ConfigDir() / File : File;
		if (!FFileHelper::LoadFileToString(Text, *Direct) && (ImportDir.IsEmpty() || !FPaths::IsRelative(File) || !FFileHelper::LoadFileToString(Text, *(ImportDir / File))))
		{
			TArray<uint8> Bytes;
			if (!FQLQuakeFS::Get().ReadFile(File, Bytes))
			{
				UE_LOG(LogQL, Display, TEXT("exec: %s not found"), *File);
				return false;
			}
			Text = ReadLatin1(Bytes);
		}
		const FExecResult Result = Exec(Text, Console);
		UE_LOG(LogQL, Display, TEXT("exec %s: %d cvars, %d binds, %d commands, %d unknown cvars skipped"), *File, Result.Cvars, Result.Binds, Result.Commands,
			Result.UnknownCvars.Num());
		if (Out)
		{
			*Out = Result;
		}
		return true;
	}

	void ImportConfigs(const TArray<FString>& Paths, const TFunction<void(const FString&)>& Console, TArray<FString>& OutLog)
	{
		bool bHudCopied = false;
		TArray<FString> Sorted = Paths.FilterByPredicate([](const FString& P) { return FPaths::FileExists(P); });
		Sorted.Sort([](const FString& A, const FString& B) { return IFileManager::Get().GetTimeStamp(*A) < IFileManager::Get().GetTimeStamp(*B); });
		// HUD files the player picked (in a "ui" folder, or a file with "loadmenu"): their ui folder (the .cfg and its
		// .menu files) goes into the game's baseq3/ui and becomes cg_hudFiles; nothing is looked for by itself
		TArray<FString> Huds;
		for (const FString& Path : Sorted)
		{
			FString Text;
			FFileHelper::LoadFileToString(Text, *Path);
			if (FPaths::GetCleanFilename(FPaths::GetPath(Path)).Equals(TEXT("ui"), ESearchCase::IgnoreCase) || Text.Contains(TEXT("loadmenu"), ESearchCase::IgnoreCase))
			{
				Huds.Add(Path);
			}
		}
		Sorted.RemoveAll([&Huds](const FString& P) { return Huds.Contains(P); });
		bImporting = true;
		bImportBindsCleared = false;
		ImportKeptOut.Reset();
		for (const FString& Path : Sorted)
		{
			// "exec" inside it finds the configs next to it
			ImportDir = FPaths::GetPath(Path);
			FExecResult Result;
			const IConsoleVariable* HudVar = IConsoleManager::Get().FindConsoleVariable(TEXT("cg_hudFiles"));
			const FString HudBefore = HudVar ? HudVar->GetString() : FString();
			ExecFile(Path, Console, &Result);
			// the config names its HUD (cg_hudFiles "ui/x.cfg") and that file lies next to the config, where Quake Live
			// reads it from: it comes along like a picked HUD file (nothing is searched, only this one path is looked at)
			const FString HudNow = HudVar ? HudVar->GetString().TrimStartAndEnd() : FString();
			if (!HudNow.IsEmpty() && HudNow != HudBefore && !HudNow.Equals(TEXT("none"), ESearchCase::IgnoreCase))
			{
				const FString Beside = FPaths::ConvertRelativePathToFull(ImportDir / HudNow);
				if (FPaths::FileExists(Beside) && FPaths::GetCleanFilename(FPaths::GetPath(Beside)).Equals(TEXT("ui"), ESearchCase::IgnoreCase))
				{
					Huds.AddUnique(Beside);
				}
			}
			ImportDir.Reset();
			OutLog.Add(FString::Printf(TEXT("%s (%s): %d settings, %d keys, %d commands, %d unknown cvars skipped"), *FPaths::GetCleanFilename(Path),
				*IFileManager::Get().GetTimeStamp(*Path).ToString(TEXT("%Y-%m-%d %H:%M")), Result.Cvars, Result.Binds, Result.Commands, Result.UnknownCvars.Num()));
		}
		bImporting = false;
		if (ImportKeptOut.Num() > 0)
		{
			OutLog.Add(FString::Printf(TEXT("Not taken (Quake Live's low-detail picture settings; the picture stays sharp and lit): %s. To take them too: cl_importLowDetail 1, then import again."),
				*FString::Join(ImportKeptOut, TEXT(", "))));
		}
		// the picked HUD after the configs: it wins over a cg_hudFiles in them
		for (const FString& Hud : Huds)
		{
			const FString From = FPaths::GetPath(Hud);
			const FString To = ConfigDir() / TEXT("ui");
			TArray<FString> Files;
			IFileManager::Get().FindFilesRecursive(Files, *From, TEXT("*"), true, false);
			int32 Copied = 0;
			for (const FString& File : Files)
			{
				FString Relative = File;
				FPaths::MakePathRelativeTo(Relative, *(From / TEXT("")));
				Copied += IFileManager::Get().Copy(*(To / Relative), *File, true, true) == COPY_OK ? 1 : 0;
			}
			const FString Value = TEXT("ui/") + FPaths::GetCleanFilename(Hud);
			if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("cg_hudFiles")))
			{
				Var->Set(*Value, ECVF_SetByConsole);
			}
			OutLog.Add(FString::Printf(TEXT("HUD %s: %d files copied into baseq3/ui"), *Value, Copied));
			bHudCopied = true;
		}
		if (FQLQuakeHud::Get().IsMissing() && !bHudCopied)
		{
			const IConsoleVariable* HudVar = IConsoleManager::Get().FindConsoleVariable(TEXT("cg_hudFiles"));
			OutLog.Add(FString::Printf(TEXT("!! HUD %s is not in the game's baseq3\\ui: add the HUD file itself (your Quake Live folder, <number>\\baseq3\\ui\\<name>.cfg) and import again. Until then the built-in HUD is drawn."),
				HudVar ? *HudVar->GetString() : TEXT("")));
		}
		if (bHudCopied)
		{
			// the copied HUD files are seen by the Quake files and drawn at once
			FQLQuakeFS::Get().Reset();
			if (Console)
			{
				Console(TEXT("loadhud"));
			}
		}
		SaveIfChanged();
	}

	FString ConfigDir()
	{
		return FQLQuakeFS::ProjectBaseDir();
	}

	bool LoadAtStartup()
	{
		const TFunction<void(const FString&)> NoConsole;
		const bool bVideo = FPaths::FileExists(ConfigDir() / TEXT("video.cfg"));
		const bool bSettings = FPaths::FileExists(ConfigDir() / TEXT("settings.cfg"));
		if (bVideo)
		{
			ExecFile(TEXT("video.cfg"), NoConsole);
		}
		if (bSettings)
		{
			ExecFile(TEXT("settings.cfg"), NoConsole);
		}
		if (FPaths::FileExists(ConfigDir() / TEXT("autoexec.cfg")))
		{
			ExecFile(TEXT("autoexec.cfg"), NoConsole);
		}
		bStartupLoaded = true;
		return bSettings;
	}

	void RegisterArchived(const FString& Cvar, bool bVideo)
	{
		TSet<FString>& Set = bVideo ? VideoCvars : GameCvars;
		if (!Set.Contains(Cvar))
		{
			Set.Add(Cvar);
			(bVideo ? VideoOrder : GameOrder).Add(Cvar);
		}
	}

	void SaveIfChanged()
	{
		if (IsTestRun())
		{
			return; // automated test runs never overwrite the player's settings
		}
		if (!bStartupLoaded || ExecDepth > 0)
		{
			return; // the saved settings are not read yet, or a config is being read (it is saved when it is done)
		}
		IFileManager::Get().MakeDirectory(*ConfigDir(), true);
		auto CvarLines = [](const TArray<FString>& Names, const TSet<FString>* Skip)
		{
			FString Out;
			for (const FString& Name : Names)
			{
				if (Skip && Skip->Contains(Name))
				{
					continue;
				}
				if (const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*Name))
				{
					Out += FString::Printf(TEXT("seta %s %s\r\n"), *Name, *Quoted(Var->GetString()));
				}
			}
			return Out;
		};
		FString Settings = TEXT("// bfa2 game settings and key binds - written by the game when something changes (like Quake Live's qzconfig.cfg).\r\n")
			TEXT("// Change them in the options menu (Escape) or here while the game is closed. Own configs: exec <name>.\r\n");
		Settings += TEXT("unbindall\r\n");
		TArray<FString> Keys;
		BindTable.GetKeys(Keys);
		Keys.Sort();
		for (const FString& Key : Keys)
		{
			Settings += FString::Printf(TEXT("bind %s %s\r\n"), *Key, *Quoted(BindTable[Key]));
		}
		Settings += CvarLines(GameOrder, &VideoCvars);
		const FString Video = TEXT("// bfa2 video settings - written by the game when something changes.\r\n") + CvarLines(VideoOrder, nullptr);
		const bool bA = WriteIfChanged(ConfigDir() / TEXT("settings.cfg"), Settings, LastWrittenSettings);
		const bool bB = WriteIfChanged(ConfigDir() / TEXT("video.cfg"), Video, LastWrittenVideo);
		if (bA || bB)
		{
			UE_LOG(LogQL, Verbose, TEXT("Config saved: %s%s"), bA ? TEXT("settings.cfg ") : TEXT(""), bB ? TEXT("video.cfg") : TEXT(""));
		}
	}
}

namespace
{
	// importcfg <file>: Options -> Import Configs from the console (a config, or a HUD file: ui/<name>.cfg)
	FAutoConsoleCommandWithWorldAndArgs ImportCfgCommand(TEXT("importcfg"),
		TEXT("importcfg <config file>: runs the config and keeps its settings and binds (like Options -> Import Configs); a HUD file (in a ui folder) is copied into baseq3/ui and becomes cg_hudFiles."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			const FString Path = FString::Join(Args, TEXT(" ")).TrimStartAndEnd().TrimQuotes().Replace(TEXT("\\"), TEXT("/"));
			APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
			TArray<FString> Log;
			if (!FPaths::FileExists(Path))
			{
				Log.Add(FString::Printf(TEXT("importcfg: %s not found"), *Path));
			}
			else
			{
				QLConfig::ImportConfigs({ Path }, [PC](const FString& Command) { if (PC) { PC->ConsoleCommand(Command, false); } }, Log);
			}
			for (const FString& Line : Log)
			{
				UE_LOG(LogQL, Display, TEXT("importcfg: %s"), *Line);
				QLOwnConsole::Print(Line);
			}
		}));
}

