#include "QLFactories.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLQuakeFS.h"
#include "QLOwnConsole.h"
#include "QLDiag.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
	// the defaults of the base game types (section 3)
	TArray<TPair<FString, FString>> BaseDefaults(const FString& BaseGt)
	{
		using P = TPair<FString, FString>;
		const TArray<P> ItemsOn = { P(TEXT("g_spawnItemWeapons"), TEXT("1")), P(TEXT("g_spawnItemHealth"), TEXT("1")), P(TEXT("g_spawnItemArmor"), TEXT("1")),
			P(TEXT("g_spawnItemAmmo"), TEXT("1")), P(TEXT("g_spawnItemPowerups"), TEXT("1")) };
		TArray<P> Out;
		if (BaseGt == TEXT("duel"))
		{
			Out = { P(TEXT("fraglimit"), TEXT("0")), P(TEXT("timelimit"), TEXT("10")), P(TEXT("g_overtime"), TEXT("1")) };
			Out.Append(ItemsOn);
		}
		else if (BaseGt == TEXT("tdm"))
		{
			Out = { P(TEXT("fraglimit"), TEXT("0")), P(TEXT("timelimit"), TEXT("15")), P(TEXT("mercylimit"), TEXT("50")), P(TEXT("teamsize"), TEXT("4")) };
			Out.Append(ItemsOn);
		}
		else if (BaseGt == TEXT("ctf"))
		{
			Out = { P(TEXT("capturelimit"), TEXT("8")), P(TEXT("timelimit"), TEXT("20")), P(TEXT("mercylimit"), TEXT("7")), P(TEXT("teamsize"), TEXT("5")),
				P(TEXT("g_overtime"), TEXT("1")) };
			Out.Append(ItemsOn);
		}
		else if (BaseGt == TEXT("race"))
		{
			// Quake Live race: against the clock through the map's race_point checkpoints or its defrag timers
			// (target_startTimer / target_checkpoint / target_stopTimer); gauntlet, rockets and plasma for the jumps
			// (infinite ammo), nobody can hurt anybody; no warmup and no countdown (it runs from the map load on). The
			// map's items stay like in Quake Live's race factory (haste is often part of the route), powerups at once
			Out = { P(TEXT("fraglimit"), TEXT("0")), P(TEXT("timelimit"), TEXT("0")), P(TEXT("g_startingWeapons"), TEXT("145")), P(TEXT("g_infiniteAmmo"), TEXT("1")),
				P(TEXT("g_doWarmup"), TEXT("0")), P(TEXT("g_warmup"), TEXT("0")), P(TEXT("g_powerupStartDelay"), TEXT("0")),
				P(TEXT("pmove_noPlayerClip"), TEXT("1")) };
			Out.Append(ItemsOn);
		}
		else if (BaseGt == TEXT("ca"))
		{
			Out = { P(TEXT("roundlimit"), TEXT("10")), P(TEXT("roundtimelimit"), TEXT("180")), P(TEXT("teamsize"), TEXT("4")),
				P(TEXT("g_startingHealth"), TEXT("200")), P(TEXT("g_startingHealthBonus"), TEXT("0")), P(TEXT("g_startingArmor"), TEXT("100")),
				P(TEXT("g_startingWeapons"), TEXT("255")), P(TEXT("g_infiniteAmmo"), TEXT("1")), P(TEXT("dmflags"), TEXT("28")),
				P(TEXT("g_spawnItemWeapons"), TEXT("0")), P(TEXT("g_spawnItemHealth"), TEXT("0")), P(TEXT("g_spawnItemArmor"), TEXT("0")),
				P(TEXT("g_spawnItemAmmo"), TEXT("0")), P(TEXT("g_spawnItemPowerups"), TEXT("0")) };
		}
		else
		{
			Out = { P(TEXT("fraglimit"), TEXT("50")), P(TEXT("timelimit"), TEXT("15")) };
			Out.Append(ItemsOn);
		}
		Out.Add(P(TEXT("g_gametype"), FString::FromInt(FQLFactories::GameTypeOf(BaseGt))));
		return Out;
	}

	// game modes from words (QLFactories.h): the base types that take pql / vamp, and the two layers
	const TCHAR* const ModeTypes[] = { TEXT("ffa"), TEXT("duel"), TEXT("tdm"), TEXT("ctf"), TEXT("ca") };
	const TCHAR* const ModeTypeNames[] = { TEXT("Free For All"), TEXT("Duel"), TEXT("Team Deathmatch"), TEXT("Capture The Flag"), TEXT("Clan Arena") };
	const TCHAR* const GeneratedFile = TEXT("built in (game type + pql / vamp)");

	// pql: the PQL movement (Apply starts it from the PQL preset: air control is on) and the weapon values of the
	// user's PQL factories (CA PQL VAMP, CTF PQL VAMP)
	TArray<TPair<FString, FString>> PqlLayer()
	{
		using P = TPair<FString, FString>;
		return { P(TEXT("pmove_AirControl"), TEXT("1")), P(TEXT("pmove_RampJump"), TEXT("1")), P(TEXT("pmove_JumpTimeDeltaMin"), TEXT("50")),
			P(TEXT("pmove_WeaponRaiseTime"), TEXT("0")), P(TEXT("pmove_WeaponDropTime"), TEXT("0")),
			P(TEXT("weapon_reload_rg"), TEXT("1250")), P(TEXT("weapon_reload_sg"), TEXT("950")), P(TEXT("g_velocity_gl"), TEXT("800")),
			P(TEXT("g_damage_g"), TEXT("100")), P(TEXT("g_damage_lg"), TEXT("7")), P(TEXT("g_knockback_pg"), TEXT("1.25")),
			P(TEXT("g_knockback_rl"), TEXT("1.10")), P(TEXT("g_knockback_z"), TEXT("40")), P(TEXT("g_max_knockback"), TEXT("160")),
			P(TEXT("g_splashradius_pg"), TEXT("32")) };
	}

	// vamp: vampiric damage with more health and no armor (like the user's VAMP factories)
	TArray<TPair<FString, FString>> VampLayer()
	{
		using P = TPair<FString, FString>;
		return { P(TEXT("g_vampiricDamage"), TEXT("0.75")), P(TEXT("g_startingHealth"), TEXT("250")), P(TEXT("g_startingHealthBonus"), TEXT("50")),
			P(TEXT("g_startingArmor"), TEXT("0")) };
	}

	FString ModeTitle(const FString& BaseGt, bool bPql, bool bVamp)
	{
		return BaseGt.ToUpper() + (bPql ? TEXT(" PQL") : TEXT("")) + (bVamp ? TEXT(" VAMP") : TEXT(""));
	}

	FString ModeId(const FString& BaseGt, bool bPql, bool bVamp)
	{
		return BaseGt + (bPql ? TEXT("_pql") : TEXT("")) + (bVamp ? TEXT("_vamp") : TEXT(""));
	}

	// the words of a game mode: game types, "pql", "vamp" (also run together: "pqlvamp", "capql"); false if a word is
	// something else (a factory id, a title)
	bool SplitModeWords(const FString& Text, TArray<FString>& Out)
	{
		static const TCHAR* const Tokens[] = { TEXT("vampiric"), TEXT("vampire"), TEXT("vamp"), TEXT("duel"), TEXT("ffa"), TEXT("tdm"), TEXT("ctf"),
			TEXT("pql"), TEXT("ca") };
		TArray<FString> Words;
		Text.ParseIntoArrayWS(Words);
		for (FString W : Words)
		{
			while (!W.IsEmpty())
			{
				bool bFound = false;
				for (const TCHAR* Token : Tokens)
				{
					if (W.StartsWith(Token, ESearchCase::IgnoreCase))
					{
						Out.Add(FString(Token).StartsWith(TEXT("vamp")) ? FString(TEXT("vamp")) : FString(Token));
						W.MidInline(FCString::Strlen(Token));
						bFound = true;
						break;
					}
				}
				if (!bFound)
				{
					return false;
				}
			}
		}
		return Out.Num() > 0;
	}

	FString FactoryFolder()
	{
		// -qlbase=<folder> (tests on the package's files): its scripts folder, like the packaged game
		FString Override;
		if (FParse::Value(FCommandLine::Get(), TEXT("qlbase="), Override))
		{
			return FPaths::Combine(FQLQuakeFS::ProjectBaseDir(), TEXT("scripts"));
		}
#if WITH_EDITOR
		return FPaths::Combine(FPaths::ProjectDir(), TEXT("Factories"));
#else
		// the packaged game: like Quake Live, baseq3/scripts/*.factories
		return FPaths::Combine(FQLQuakeFS::ProjectBaseDir(), TEXT("scripts"));
#endif
	}
}

FQLFactories& FQLFactories::Get()
{
	static FQLFactories Instance;
	return Instance;
}

int32 FQLFactories::GameTypeOf(const FString& BaseGt)
{
	if (BaseGt == TEXT("duel")) { return 1; }
	if (BaseGt == TEXT("race")) { return 2; }
	if (BaseGt == TEXT("tdm")) { return 3; }
	if (BaseGt == TEXT("ca")) { return 4; }
	if (BaseGt == TEXT("ctf")) { return 5; }
	return 0;
}

void FQLFactories::Reload()
{
	bLoaded = false;
	EnsureLoaded();
}

const TArray<FQLFactory>& FQLFactories::All()
{
	EnsureLoaded();
	return Factories;
}

const FQLFactory* FQLFactories::Find(const FString& Id)
{
	EnsureLoaded();
	// a later file with the same id replaces an earlier one (the user's files come after the built-ins)
	for (int32 I = Factories.Num() - 1; I >= 0; --I)
	{
		if (Factories[I].Id.Equals(Id, ESearchCase::IgnoreCase))
		{
			return &Factories[I];
		}
	}
	return nullptr;
}

const FQLFactory* FQLFactories::Resolve(const FString& Text, FString* OutWhy)
{
	EnsureLoaded();
	const FString Clean = Text.TrimStartAndEnd().TrimQuotes().ToLower();
	if (Clean.IsEmpty())
	{
		return nullptr;
	}
	// a factory's exact id first: the server's own commands pass ids ("map x pqlvamp" after a vote, sv_factory,
	// sv_mapRotation "map|pqlvamp")
	if (const FQLFactory* Exact = Find(Clean))
	{
		return Exact;
	}
	// a game type with pql / vamp ("ca pql vamp", "ffa pql", "duel vamp"); pql and vamp alone are no game mode
	TArray<FString> ModeWords;
	if (SplitModeWords(Clean, ModeWords))
	{
		FString BaseGt;
		bool bPql = false, bVamp = false;
		int32 Types = 0;
		for (const FString& W : ModeWords)
		{
			if (W == TEXT("pql")) { bPql = true; }
			else if (W == TEXT("vamp")) { bVamp = true; }
			else if (W != BaseGt) { BaseGt = W; ++Types; }
		}
		if (Types == 1)
		{
			if (const FQLFactory* Mode = FindMode(BaseGt, bPql, bVamp))
			{
				return Mode;
			}
		}
		if (OutWhy)
		{
			*OutWhy = Types == 0 ? FString::Printf(TEXT("\"%s\" needs the game type in front: e.g. \"ca pql vamp\", \"ffa pql\", \"duel vamp\""), *Text)
				: FString::Printf(TEXT("\"%s\": one game type (ffa, duel, tdm, ctf, ca) with pql and / or vamp, e.g. \"ca pql vamp\""), *Text);
		}
		return nullptr;
	}
	if (const FQLFactory* Joined = Find(Clean.Replace(TEXT(" "), TEXT(""))))
	{
		return Joined; // "battle royale" -> battleroyale
	}
	TArray<FString> Words;
	Clean.ParseIntoArrayWS(Words);
	// every word in the id, title or description; a word that is the base game type ("ca") counts extra
	TArray<const FQLFactory*> Best;
	int32 BestScore = -1;
	for (int32 I = Factories.Num() - 1; I >= 0; --I)
	{
		const FQLFactory& F = Factories[I];
		if (Best.ContainsByPredicate([&F](const FQLFactory* B) { return B->Id.Equals(F.Id, ESearchCase::IgnoreCase); }))
		{
			continue; // a later file replaced this id
		}
		const FString Hay = (F.Id + TEXT(" ") + F.Title + TEXT(" ") + F.Description).ToLower();
		if (F.Title.Equals(Clean, ESearchCase::IgnoreCase) && Factories.FilterByPredicate([&F](const FQLFactory& O) { return O.Title.Equals(F.Title, ESearchCase::IgnoreCase); }).Num() == 1)
		{
			return &F;
		}
		bool bAll = true;
		int32 Score = 0;
		for (const FString& W : Words)
		{
			bAll &= Hay.Contains(W);
			Score += W == F.BaseGt ? 2 : 0;
		}
		if (!bAll)
		{
			continue;
		}
		if (Score > BestScore)
		{
			Best.Reset();
			BestScore = Score;
		}
		if (Score == BestScore)
		{
			Best.Add(&F);
		}
	}
	if (Best.Num() == 1)
	{
		return Best[0];
	}
	if (OutWhy)
	{
		TArray<FString> Ids;
		for (const FQLFactory* B : Best)
		{
			Ids.Add(B->Id);
		}
		*OutWhy = Best.Num() == 0 ? FString::Printf(TEXT("no game mode \"%s\" (factorylist shows them; e.g. \"ca pql vamp\", \"ffa pql\")"), *Text)
			: FString::Printf(TEXT("\"%s\" fits several game modes: %s"), *Text, *FString::Join(Ids, TEXT(", ")));
	}
	return nullptr;
}

void FQLFactories::Say(const FString& Text)
{
	QLOwnConsole::Print(Text);
	QLDiag::Line(Text);
}

FString FQLFactories::Describe(const FQLFactory& Factory)
{
	const bool bAir = Factory.Cvars.ContainsByPredicate([](const TPair<FString, FString>& P)
	{
		return P.Key.Equals(TEXT("pmove_AirControl"), ESearchCase::IgnoreCase) && FCString::Atof(*P.Value) != 0.f;
	});
	const bool bPresetPql = IConsoleManager::Get().FindConsoleVariable(TEXT("pm_preset")) &&
		IConsoleManager::Get().FindConsoleVariable(TEXT("pm_preset"))->GetString().Equals(TEXT("PQL"), ESearchCase::IgnoreCase);
	FString Text = FString::Printf(TEXT("%s (%s), air control %s"), *DisplayName(Factory), *Factory.Id, bAir || bPresetPql ? TEXT("on") : TEXT("OFF"));
	if (!bAir && !bPresetPql && Factory.BaseGt == TEXT("ca"))
	{
		Text += TEXT(" - for CA PQL VAMP type: map <name> ca pql vamp");
	}
	return Text;
}

const FQLFactory* FQLFactories::FindMode(const FString& BaseGt, bool bPql, bool bVamp)
{
	EnsureLoaded();
	if (!bPql && !bVamp)
	{
		return Find(BaseGt);
	}
	// a factory file's own mode first (the user's CA PQL VAMP: basegt ca, title "CA PQL VAMP")
	const FString Title = ModeTitle(BaseGt, bPql, bVamp);
	for (int32 I = Factories.Num() - 1; I >= 0; --I)
	{
		const FQLFactory& F = Factories[I];
		if (F.File != GeneratedFile && F.BaseGt == BaseGt && F.Title.TrimStartAndEnd().Equals(Title, ESearchCase::IgnoreCase))
		{
			return &F;
		}
	}
	return Find(ModeId(BaseGt, bPql, bVamp));
}

void FQLFactories::EnsureLoaded()
{
	if (bLoaded)
	{
		return;
	}
	bLoaded = true;
	Factories.Reset();
	const TCHAR* const Builtin[][2] = {
		{ TEXT("ffa"), TEXT("Free For All") }, { TEXT("duel"), TEXT("Duel") }, { TEXT("tdm"), TEXT("Team Deathmatch") },
		{ TEXT("ctf"), TEXT("Capture The Flag") }, { TEXT("ca"), TEXT("Clan Arena") }, { TEXT("race"), TEXT("Race") },
	};
	for (const auto& B : Builtin)
	{
		FQLFactory& F = Factories.AddDefaulted_GetRef();
		F.Id = B[0];
		F.Title = B[1];
		F.Description = B[1];
		F.Author = TEXT("built in");
		F.BaseGt = B[0];
		F.Cvars = BaseDefaults(B[0]);
		F.File = TEXT("built in");
	}
	// race: with weapons ("race") and without ("racenw"), both with the movement of the user's PQL factories (air
	// control, ramp jumps, 50 ms between jumps) - Apply starts a factory with air control from the PQL preset
	using P = TPair<FString, FString>;
	const TArray<P> PqlMovement = { P(TEXT("pmove_AirControl"), TEXT("1")), P(TEXT("pmove_RampJump"), TEXT("1")), P(TEXT("pmove_JumpTimeDeltaMin"), TEXT("50")),
		P(TEXT("pmove_WeaponDropTime"), TEXT("0")), P(TEXT("pmove_WeaponRaiseTime"), TEXT("0")) };
	for (FQLFactory& F : Factories)
	{
		if (F.Id == TEXT("race"))
		{
			F.Title = F.Description = TEXT("Race (PQL, weapons)");
			F.Cvars.Append(PqlMovement);
		}
	}
	FQLFactory& NoWeapons = Factories.AddDefaulted_GetRef();
	NoWeapons.Id = TEXT("racenw");
	NoWeapons.Title = NoWeapons.Description = TEXT("Race (PQL, no weapons)");
	NoWeapons.Author = TEXT("built in");
	NoWeapons.BaseGt = TEXT("race");
	NoWeapons.Cvars = BaseDefaults(TEXT("race"));
	NoWeapons.Cvars.Append(PqlMovement);
	NoWeapons.Cvars.Add(P(TEXT("g_startingWeapons"), TEXT("1"))); // gauntlet only (the later value wins)
	NoWeapons.File = TEXT("built in");
	const int32 BuiltIn = Factories.Num();
	TArray<FString> Files;
	IFileManager::Get().FindFiles(Files, *FPaths::Combine(FactoryFolder(), TEXT("*.factories")), true, false);
	Files.Sort();
	for (const FString& File : Files)
	{
		LoadFile(FPaths::Combine(FactoryFolder(), File));
	}
	// every game type with pql, vamp and pql vamp (after the built-in types in the lists); a mode a factory file
	// already has (same base type and title) stays the file's
	TArray<FQLFactory> Modes;
	for (int32 T = 0; T < UE_ARRAY_COUNT(ModeTypes); ++T)
	{
		for (int32 Combo = 1; Combo <= 3; ++Combo)
		{
			const bool bPql = (Combo & 1) != 0;
			const bool bVamp = (Combo & 2) != 0;
			const FString BaseGt = ModeTypes[T];
			const FString Title = ModeTitle(BaseGt, bPql, bVamp);
			if (Factories.ContainsByPredicate([&](const FQLFactory& F) { return F.BaseGt == BaseGt && F.Title.TrimStartAndEnd().Equals(Title, ESearchCase::IgnoreCase); }))
			{
				continue;
			}
			FQLFactory& F = Modes.AddDefaulted_GetRef();
			F.Id = ModeId(BaseGt, bPql, bVamp);
			F.Title = Title;
			F.Description = FString(ModeTypeNames[T]) + (bPql ? TEXT(", PQL") : TEXT("")) + (bVamp ? TEXT(", vampiric") : TEXT(""));
			F.Author = TEXT("built in");
			F.BaseGt = BaseGt;
			if (bPql)
			{
				F.Cvars.Append(PqlLayer());
			}
			if (bVamp)
			{
				F.Cvars.Append(VampLayer());
			}
			F.File = GeneratedFile;
		}
	}
	Factories.Insert(Modes, BuiltIn);
	UE_LOG(LogQL, Display, TEXT("Factories: %d (%d files in %s)"), Factories.Num(), Files.Num(), *FactoryFolder());
}

void FQLFactories::LoadFile(const FString& Path)
{
	FString Text;
	if (!FFileHelper::LoadFileToString(Text, *Path))
	{
		return;
	}
	TArray<TSharedPtr<FJsonValue>> Array;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
	if (!FJsonSerializer::Deserialize(Reader, Array))
	{
		UE_LOG(LogQL, Warning, TEXT("Factories: %s is not a JSON array of factories (%s)"), *Path, *Reader->GetErrorMessage());
		return;
	}
	for (const TSharedPtr<FJsonValue>& Value : Array)
	{
		const TSharedPtr<FJsonObject> Object = Value.IsValid() ? Value->AsObject() : nullptr;
		if (!Object.IsValid())
		{
			continue;
		}
		FQLFactory F;
		Object->TryGetStringField(TEXT("id"), F.Id);
		Object->TryGetStringField(TEXT("title"), F.Title);
		Object->TryGetStringField(TEXT("description"), F.Description);
		Object->TryGetStringField(TEXT("author"), F.Author);
		Object->TryGetStringField(TEXT("basegt"), F.BaseGt);
		F.BaseGt = F.BaseGt.ToLower();
		F.File = FPaths::GetCleanFilename(Path);
		if (F.Id.IsEmpty())
		{
			continue;
		}
		const TSharedPtr<FJsonObject>* Cvars = nullptr;
		if (Object->TryGetObjectField(TEXT("cvars"), Cvars))
		{
			// the JSON object keeps the last value of a key that appears twice, like Quake Live
			for (const auto& Pair : (*Cvars)->Values)
			{
				FString String;
				if (Pair.Value.IsValid() && Pair.Value->TryGetString(String))
				{
					F.Cvars.Add(TPair<FString, FString>(Pair.Key, String));
				}
			}
		}
		Factories.Add(F);
	}
}

FString FQLFactories::DisplayName(const FQLFactory& Factory)
{
	EnsureLoaded();
	const int32 SameTitle = Factories.FilterByPredicate([&](const FQLFactory& F) { return F.Title.Equals(Factory.Title, ESearchCase::IgnoreCase); }).Num();
	if (SameTitle > 1 || Factory.Title.IsEmpty())
	{
		return Factory.Description.IsEmpty() ? Factory.Id : Factory.Description;
	}
	return Factory.Title;
}

bool FQLFactories::SetCvar(const FString& Name, const FString& Value)
{
	IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*Name);
	if (!Var)
	{
		if (!LoggedUnknown.Contains(Name))
		{
			LoggedUnknown.Add(Name);
			UE_LOG(LogQL, Warning, TEXT("Factories: unknown cvar %s ignored"), *Name);
		}
		return false;
	}
	if (!Defaults.Contains(Name))
	{
		Defaults.Add(Name, Var->GetString());
	}
	Var->Set(*Value, ECVF_SetByConsole);
	return true;
}

void FQLFactories::Restore(const FString& Id)
{
	if (!Id.IsEmpty() && Apply(Id))
	{
		return;
	}
	for (const TPair<FString, FString>& Pair : Defaults)
	{
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*Pair.Key))
		{
			Var->Set(*Pair.Value, ECVF_SetByConsole);
		}
	}
	QLCvars::ReapplyPreset();
	CurrentId.Reset();
}

bool FQLFactories::Apply(const FString& Id)
{
	const FQLFactory* Factory = Find(Id);
	if (!Factory)
	{
		UE_LOG(LogQL, Warning, TEXT("Factories: no factory '%s' (factorylist)"), *Id);
		return false;
	}
	// everything the previous factory changed goes back first
	for (const TPair<FString, FString>& Pair : Defaults)
	{
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*Pair.Key))
		{
			Var->Set(*Pair.Value, ECVF_SetByConsole);
		}
	}
	// movement starts from pm_preset (section 7.5). A factory that turns air control on is a promode factory: Quake
	// Live's PQL is air control together with its strafe values (A/D-only strafing 70 / wish speed 30, air stop 2.5),
	// so it starts from PQL; on VQL's values only the W steering worked and A/D curves were impossible.
	const bool bPqlFactory = Factory->Cvars.ContainsByPredicate([](const TPair<FString, FString>& Pair)
	{
		return Pair.Key.Equals(TEXT("pmove_AirControl"), ESearchCase::IgnoreCase) && FCString::Atof(*Pair.Value) != 0.f;
	});
	if (bPqlFactory)
	{
		QLCvars::ApplyPreset(QMove::Preset::PQL);
	}
	else
	{
		QLCvars::ReapplyPreset();
	}
	for (const TPair<FString, FString>& Pair : BaseDefaults(Factory->BaseGt))
	{
		SetCvar(Pair.Key, Pair.Value);
	}
	// the user's Battle Royale factory is an ffa factory; on their server the battleroyale plugin adds the rules
	if (Factory->Id.Equals(TEXT("battleroyale"), ESearchCase::IgnoreCase))
	{
		SetCvar(TEXT("br_enable"), TEXT("1"));
	}
	int32 Applied = 0;
	for (const TPair<FString, FString>& Pair : Factory->Cvars)
	{
		Applied += SetCvar(Pair.Key, Pair.Value) ? 1 : 0;
	}
	CurrentId = Factory->Id;
	UE_LOG(LogQL, Display, TEXT("Factory %s (%s, basegt %s): %d of %d cvars applied"), *Factory->Id, *DisplayName(*Factory), *Factory->BaseGt,
		Applied, Factory->Cvars.Num());
	return true;
}

namespace
{
	FAutoConsoleCommandWithOutputDevice FactoryListCommand(TEXT("factorylist"), TEXT("Lists the factories (id, name, base game type, file)."),
		FConsoleCommandWithOutputDeviceDelegate::CreateLambda([](FOutputDevice& Out)
		{
			FQLFactories& Factories = FQLFactories::Get();
			Factories.Reload();
			for (const FQLFactory& F : Factories.All())
			{
				Out.Logf(TEXT("%-14s %-22s %-5s %s%s"), *F.Id, *Factories.DisplayName(F), *F.BaseGt, *F.File,
					F.Id == Factories.GetCurrentId() ? TEXT("   (current)") : TEXT(""));
			}
			Out.Log(TEXT("Start one with: map <map> <factory id>"));
		}));

	FAutoConsoleCommandWithWorldAndArgs FactoryCommand(TEXT("factory"), TEXT("factory <id>: the current map again with this factory (server)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (!World || Args.Num() == 0)
			{
				UE_LOG(LogQL, Display, TEXT("factory <id>: current '%s' (factorylist shows them)"), *FQLFactories::Get().GetCurrentId());
				return;
			}
			FString Why;
			const FQLFactory* Found = FQLFactories::Get().Resolve(FString::Join(Args, TEXT(" ")), &Why);
			if (World->GetNetMode() == NM_Client || !Found)
			{
				FQLFactories::Say(World->GetNetMode() == NM_Client ? FString(TEXT("factory: only the server can change it")) : TEXT("factory: ") + Why);
				return;
			}
			FQLFactories::Say(TEXT("factory: ") + FQLFactories::Get().Describe(*Found));
			// the travel URL carries the factory; the game mode applies it when the map starts
			FString Url = World->GetOutermost()->GetName();
			const FString Bsp = World->URL.GetOption(TEXT("bsp="), TEXT(""));
			if (!Bsp.IsEmpty())
			{
				Url += FString::Printf(TEXT("?bsp=%s"), *Bsp);
			}
			Url += FString::Printf(TEXT("?factory=%s"), *Found->Id);
			if (World->GetNetMode() == NM_Standalone)
			{
				GEngine->SetClientTravel(World, *Url, TRAVEL_Absolute);
			}
			else
			{
				World->ServerTravel(Url + (World->GetNetMode() == NM_ListenServer ? TEXT("?listen") : TEXT("")), true);
			}
		}));
}
