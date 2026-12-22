#include "QLPlayerController.h"
#include "QLPortal.h"

#include "Algo/Find.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/IConsoleManager.h"
#include "GameFramework/GameModeBase.h"
#include "InputKeyEventArgs.h"
#include "QLCombatComponent.h"
#include "QLCore.h"
#include "QLConfig.h"
#include "QLCvars.h"
#include "QLDiag.h"
#include "QLVoice.h"
#include "QLMenu.h"
#include "QLQuakeFS.h"
#include "QLChat.h"
#include "QLOwnConsole.h"
#include "QLQuakeSounds.h"
#include "QLMovementComponent.h"
#include "QLGameMode.h"
#include "QLPawn.h"
#include "QLPlayerState.h"

AQLPlayerController::AQLPlayerController()
{
	bShowMouseCursor = false;
}

void AQLPlayerController::BeginPlay()
{
	Super::BeginPlay();
	if (IsLocalController())
	{
		SetInputMode(FInputModeGameOnly());
		SetShowMouseCursor(false);
		LoadBinds();
		QLCvars::ApplyVideoMode(); // takes over the screen mode the engine started with
	}
}

void AQLPlayerController::ServerSetModel_Implementation(const FString& Model)
{
	if (AQLPlayerState* Own = GetPlayerState<AQLPlayerState>())
	{
		// "name" or "name/skin", letters, digits and _ only
		FString Clean;
		for (const TCHAR C : Model.Left(48))
		{
			if (FChar::IsAlnum(C) || C == TEXT('_') || C == TEXT('/'))
			{
				Clean.AppendChar(FChar::ToLower(C));
			}
		}
		Own->Model = Clean;
		Own->ForceNetUpdate();
	}
}

void AQLPlayerController::ServerSetRailColors_Implementation(uint8 Color1, uint8 Color2)
{
	if (AQLPlayerState* Own = GetPlayerState<AQLPlayerState>())
	{
		Own->RailColor1 = static_cast<uint8>(FMath::Clamp<int32>(Color1, 1, 26));
		Own->RailColor2 = static_cast<uint8>(FMath::Clamp<int32>(Color2, 1, 26));
		Own->ForceNetUpdate();
	}
}

void AQLPlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime);
	if (!IsLocalController())
	{
		return;
	}
	// -qlexec="seconds:command;...": the packaged game's scripted test runs (process-wide clock)
	QLDiag::TickScript(this);
	// the player name (cvar "name"): sent whenever it differs from the one the server has (the engine's own
	// ServerChangeName, so every server version takes it)
	if (PlayerState && FPlatformTime::Seconds() >= NextNameSend)
	{
		const IConsoleVariable* NameVar = IConsoleManager::Get().FindConsoleVariable(TEXT("name"));
		FString Wanted = NameVar ? NameVar->GetString() : FString();
		Wanted = Wanted.Replace(TEXT("\n"), TEXT(" ")).Replace(TEXT("\r"), TEXT(" ")).Replace(TEXT("\t"), TEXT(" ")).TrimStartAndEnd().TrimQuotes().Left(36);
		if (!QLChat::StripColors(Wanted).TrimStartAndEnd().IsEmpty() && Wanted != PlayerState->GetPlayerName())
		{
			NextNameSend = FPlatformTime::Seconds() + 2.0;
			SetName(Wanted);
		}
	}
	// voice chat: push to talk (+voice), and the streams of the others
	QLVoice::TickSender(this, HeldCommands.Contains(TEXT("+voice")), DeltaTime);
	QLVoice::TickReceivers(GetWorld());
	// cl_testExec "5:say hi;8:callvote fraglimit 7": console commands at seconds after the player state arrived (net tests)
	if (!QLCvars::TestExec().IsEmpty() && PlayerState)
	{
		if (TestExecStart < 0.0)
		{
			TestExecStart = FPlatformTime::Seconds();
		}
		TArray<FString> Steps;
		QLCvars::TestExec().ParseIntoArray(Steps, TEXT(";"));
		const double Since = FPlatformTime::Seconds() - TestExecStart;
		for (int32 I = TestExecDone; I < Steps.Num(); ++I)
		{
			FString When, Command;
			if (!Steps[I].Split(TEXT(":"), &When, &Command) || Since < FCString::Atod(*When))
			{
				break;
			}
			UE_LOG(LogQL, Display, TEXT("QLNET test exec at %.1f s: %s"), Since, *Command);
			ConsoleCommand(Command.TrimStartAndEnd(), false);
			TestExecDone = I + 1;
		}
	}
	if (BuiltBindsVersion != QLConfig::BindsVersion())
	{
		RebuildBinds();
	}
	// Shipping: the engine has no console, ~ / ^ open the game's own (a key hook in Slate, so it works in menus too)
	QLOwnConsole::InstallKeyHook();
	if (const AQLPlayerState* Own = GetPlayerState<AQLPlayerState>())
	{
		const uint8 C1 = static_cast<uint8>(QLCvars::Color1());
		const uint8 C2 = static_cast<uint8>(QLCvars::Color2());
		if ((Own->RailColor1 != C1 || Own->RailColor2 != C2) && FPlatformTime::Seconds() >= NextRailColorSend)
		{
			NextRailColorSend = FPlatformTime::Seconds() + 1.0;
			ServerSetRailColors(C1, C2);
		}
		const FString Model = QLCvars::OwnModel().ToLower();
		if (Own->Model != Model && FPlatformTime::Seconds() >= NextModelSend)
		{
			NextModelSend = FPlatformTime::Seconds() + 1.0;
			ServerSetModel(Model);
		}
	}
	// cg_preferredStartingWeapons: after a spawn the first owned weapon of the list into the hand
	if (const AQLPawn* Own = Cast<AQLPawn>(GetPawn()))
	{
		const QMove::PlayerMoveState& S = Own->GetQLMovement()->GetMoveState();
		const bool bJustSpawned = (S.Flags & QMove::PmFlag::Respawned) != 0 && S.Type == QMove::PmType::Normal;
		if (bJustSpawned && !bSpawnWeaponChosen)
		{
			bSpawnWeaponChosen = true;
			if (const uint8 W = QLCvars::PreferredStartingWeapon(S.OwnedWeapons))
			{
				Weapon(W);
			}
		}
		else if (!bJustSpawned)
		{
			bSpawnWeaponChosen = false;
		}
	}
	// cg_zoomOutOnDeath: dead, the zoom ends
	if (const AQLPawn* Own = Cast<AQLPawn>(GetPawn()); Own && QLCvars::ZoomOutOnDeath() && Own->GetCombat() && Own->GetCombat()->IsDead())
	{
		bZoomHeld = false;
	}
	// the zoom glides (cg_zoomScaling 1, about 150 ms) or snaps
	const float Target = bZoomHeld ? 1.f : 0.f;
	ZoomFraction = QLCvars::ZoomScaling() ? FMath::FInterpConstantTo(ZoomFraction, Target, DeltaTime, 1.f / 0.15f) : Target;
	// cg_weaponConfig_*: the commands of the weapon that came into the hand
	if (const AQLPawn* QLPawn = Cast<AQLPawn>(GetPawn()))
	{
		const uint8 Weapon = QLPawn->GetQLMovement()->GetMoveState().Weapon;
		if (Weapon != ConfigWeapon && Weapon != 0)
		{
			ConfigWeapon = Weapon;
			auto Run = [this](const FString& Commands)
			{
				if (!Commands.TrimStartAndEnd().IsEmpty())
				{
					QLConfig::Exec(Commands, [this](const FString& Command) { RunConsole(Command); });
				}
			};
			Run(QLCvars::WeaponConfig(0));
			Run(QLCvars::WeaponConfig(Weapon));
		}
	}
}

float AQLPlayerController::GetViewFov() const
{
	return FMath::Lerp(QLCvars::Fov(), FMath::Min(QLCvars::ZoomFov(), QLCvars::Fov()), ZoomFraction);
}

float AQLPlayerController::GetZoomSensitivityScale() const
{
	// cg_zoomSensitivity 1: the mouse slows down in proportion to the zoom (the same turn per screen width)
	const float Ratio = FMath::Tan(FMath::DegreesToRadians(GetViewFov() * 0.5f)) / FMath::Tan(FMath::DegreesToRadians(QLCvars::Fov() * 0.5f));
	return FMath::Lerp(1.f, Ratio, QLCvars::ZoomSensitivity());
}

// -------------------------------------------------------------------------------------------------
// Input

bool AQLPlayerController::InputKey(const FInputKeyEventArgs& Params)
{
	// Escape always opens the menu (Quake Live: togglemenu)
	if (Params.Key == EKeys::Escape && Params.Event == IE_Pressed)
	{
		QLMenu::Toggle(this);
		return true;
	}
	// The viewport delivers the summed raw counts once per frame; nothing scales or smooths them here.
	if (Params.Key == EKeys::MouseX)
	{
		MouseCounts.X += Params.AmountDepressed;
		return true;
	}
	if (Params.Key == EKeys::MouseY)
	{
		MouseCounts.Y += Params.AmountDepressed;
		return true;
	}
	if (BuiltBindsVersion != QLConfig::BindsVersion())
	{
		RebuildBinds();
	}
	if (const FString* Command = Binds.Find(Params.Key))
	{
		const FString Copy = *Command; // a bind may rebind keys (aliases like "bind F9 lgstyle2")
		if (Params.Event == IE_Pressed)
		{
			OnCommandPressed(Copy);
		}
		else if (Params.Event == IE_Released)
		{
			OnCommandReleased(Copy);
		}
		return true;
	}
	return Super::InputKey(Params);
}

void AQLPlayerController::FlushPressedKeys()
{
	Super::FlushPressedKeys();
	HeldCommands.Reset();
	LatchedCommands.Reset();
	MouseCounts = FVector2D::ZeroVector;
	if (!QLCvars::ZoomToggle())
	{
		bZoomHeld = false;
	}
}

FVector2D AQLPlayerController::ConsumeMouseCounts()
{
	FVector2D Counts = MouseCounts;
	MouseCounts = FVector2D::ZeroVector;
	// m_filter: the average of this and the last reading
	if (QLCvars::MouseFilter())
	{
		const FVector2D Raw = Counts;
		Counts = (Counts + LastMouseCounts) * 0.5;
		LastMouseCounts = Raw;
	}
	return Counts;
}

bool AQLPlayerController::IsActive(const TCHAR* Command) const
{
	return HeldCommands.Contains(Command) || LatchedCommands.Contains(Command);
}

FQLButtonState AQLPlayerController::GetButtonState() const
{
	FQLButtonState S;
	S.bForward = IsActive(TEXT("+forward"));
	S.bBack = IsActive(TEXT("+back"));
	S.bMoveLeft = IsActive(TEXT("+moveleft"));
	S.bMoveRight = IsActive(TEXT("+moveright"));
	S.bJump = IsActive(TEXT("+moveup"));
	S.bCrouch = IsActive(TEXT("+movedown"));
	S.bAttack = IsActive(TEXT("+attack"));
	S.bUse = IsActive(TEXT("+use"));
	// cl_run 1: +walk (+speed) walks; cl_run 0: always walking, +speed runs
	S.bWalk = IsActive(TEXT("+walk")) == QLCvars::Run();
	S.SelectedWeapon = SelectedWeapon;
	return S;
}

void AQLPlayerController::ClearLatchedButtons()
{
	LatchedCommands.Reset();
}

namespace
{
	// Quake Live's names for this game's buttons
	FString ButtonName(const FString& Command)
	{
		const FString Lower = Command.ToLower();
		if (Lower == TEXT("+button2")) { return TEXT("+use"); }
		if (Lower == TEXT("+speed")) { return TEXT("+walk"); }
		return Lower;
	}

	TArray<FString> SplitBind(const FString& Command)
	{
		TArray<FString> Parts;
		Command.ParseIntoArray(Parts, TEXT(";"));
		for (FString& Part : Parts)
		{
			Part.TrimStartAndEndInline();
		}
		Parts.RemoveAll([](const FString& Part) { return Part.IsEmpty(); });
		return Parts;
	}
}

void AQLPlayerController::OnCommandPressed(const FString& Command)
{
	// a bind may hold several commands: "weapon 5; cg_drawGun 0"
	for (const FString& Part : SplitBind(Command))
	{
		RunCommand(Part, true);
	}
}

void AQLPlayerController::OnCommandReleased(const FString& Command)
{
	for (const FString& Part : SplitBind(Command))
	{
		RunCommand(Part, false);
	}
}

void AQLPlayerController::RunCommand(const FString& Command, bool bPressed)
{
	FString Name, Argument;
	if (!Command.Split(TEXT(" "), &Name, &Argument))
	{
		Name = Command;
	}
	Name = ButtonName(Name);
	if (Name.StartsWith(TEXT("+")))
	{
		// buttons: held while the key is down; an alias "+name" runs on press and "-name" on release
		if (Name == TEXT("+zoom"))
		{
			bZoomHeld = QLCvars::ZoomToggle() ? (bPressed ? !bZoomHeld : bZoomHeld) : bPressed;
			return;
		}
		// Quake III's gesture button: the taunt on press
		if (Name == TEXT("+button3"))
		{
			if (bPressed)
			{
				Taunt();
			}
			return;
		}
		if (const FString* Alias = QLConfig::FindAlias(bPressed ? Name : TEXT("-") + Name.Mid(1)))
		{
			const FString Body = *Alias;
			QLConfig::Exec(Body, [this](const FString& C) { RunConsole(C); });
			return;
		}
		if (bPressed)
		{
			HeldCommands.Add(Name);
			LatchedCommands.Add(Name);
		}
		else
		{
			HeldCommands.Remove(Name);
		}
		return;
	}
	if (!bPressed)
	{
		return;
	}
	if (Name == TEXT("weapon"))
	{
		Weapon(FCString::Atoi(*Argument));
		return;
	}
	if (Name == TEXT("weapnext"))
	{
		CycleWeapon(1);
		return;
	}
	if (Name == TEXT("weapprev"))
	{
		CycleWeapon(-1);
		return;
	}
	if (Name == TEXT("togglemenu"))
	{
		QLMenu::Toggle(this);
		return;
	}
	if (Name == TEXT("screenshotjpeg") || Name == TEXT("screenshot"))
	{
		// with the HUD, like Quake Live (the engine's own screenshot command is missing in the packaged game)
		QLDiag::Screenshot(TEXT("shot_") + FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")));
		return;
	}
	// aliases, cvars ("cg_drawGun 0") and Quake's config commands; the rest goes to the console
	QLConfig::Exec(Command, [this](const FString& C) { RunConsole(C); });
}

void AQLPlayerController::RunConsole(const FString& Command)
{
	ConsoleCommand(Command, false);
}

bool AQLPlayerController::ProcessConsoleExec(const TCHAR* Cmd, FOutputDevice& Ar, UObject* Executor)
{
	// Quake's config commands go through QLConfig (the engine has its own "exec" and "set")
	static const TSet<FString> ConfigCommands = { TEXT("exec"), TEXT("seta"), TEXT("sets"), TEXT("setu"), TEXT("bind"), TEXT("unbind"),
		TEXT("unbindall"), TEXT("alias"), TEXT("vstr"), TEXT("cvaradd"), TEXT("toggle") };
	FString Line(Cmd);
	Line.TrimStartAndEndInline();
	TArray<FString> Words;
	Line.ParseIntoArrayWS(Words);
	if (Words.Num() == 0)
	{
		return Super::ProcessConsoleExec(Cmd, Ar, Executor);
	}
	const FString First = Words[0].ToLower();
	if (First == TEXT("togglemenu"))
	{
		QLMenu::Toggle(this);
		return true;
	}
	if (First == TEXT("writeconfig"))
	{
		QLConfig::SaveIfChanged();
		return true;
	}
	// "set" only for cvars (with a class and a property it is the engine's)
	const bool bCvarSet = First == TEXT("set") && Words.Num() >= 2 && IConsoleManager::Get().FindConsoleVariable(*Words[1]);
	if (ConfigCommands.Contains(First) || bCvarSet)
	{
		const QLConfig::FExecResult Result = QLConfig::Exec(Line, [this](const FString& C) { RunConsole(C); });
		if (Result.UnknownCvars.Num() > 0)
		{
			Ar.Logf(TEXT("%d unknown cvars skipped"), Result.UnknownCvars.Num()); // only the count: other tools' names stay out of the logs
		}
		return true;
	}
	return Super::ProcessConsoleExec(Cmd, Ar, Executor);
}

// -------------------------------------------------------------------------------------------------
// Weapon select (the movement step switches with pmove_WeaponDropTime / RaiseTime, client and server alike)

void AQLPlayerController::Weapon(int32 Index)
{
	SelectedWeapon = static_cast<uint8>(FMath::Clamp(Index, 0, QMove::NumWeaponSlots - 1));
}

void AQLPlayerController::ResetWeaponSelection(uint32 OwnedWeapons)
{
	SelectedWeapon = QLCvars::PreferredStartingWeapon(OwnedWeapons);
}

void AQLPlayerController::WeapNext() { CycleWeapon(1); }
void AQLPlayerController::WeapPrev() { CycleWeapon(-1); }

void AQLPlayerController::CycleWeapon(int32 Direction)
{
	const AQLPawn* QLPawn = Cast<AQLPawn>(GetPawn());
	if (!QLPawn)
	{
		return;
	}
	const QMove::PlayerMoveState& S = QLPawn->GetQLMovement()->GetMoveState();
	const int32 Slots = QMove::NumWeaponSlots - 1;
	const int32 Current = SelectedWeapon != 0 ? SelectedWeapon : FMath::Max<int32>(S.Weapon, 1);
	for (int32 I = 1; I <= Slots; ++I)
	{
		const int32 W = ((Current - 1 + Direction * I) % Slots + Slots) % Slots + 1;
		if ((S.OwnedWeapons & QMove::WeaponBit(W)) && (S.Ammo[W] != 0 || QLCvars::SwitchToEmpty()))
		{
			SelectedWeapon = static_cast<uint8>(W);
			return;
		}
	}
}

void AQLPlayerController::SelectBestWeapon(const QMove::PlayerMoveState& S)
{
	// plasma gun first, the gauntlet only when nothing else has ammo
	for (int32 W = QMove::NumWeaponSlots - 1; W >= 1; --W)
	{
		if ((S.OwnedWeapons & QMove::WeaponBit(W)) && S.Ammo[W] != 0 && W != S.Weapon)
		{
			SelectedWeapon = static_cast<uint8>(W);
			return;
		}
	}
}

// -------------------------------------------------------------------------------------------------
// Binds (QLConfig keeps them, by Quake key names; saved in baseq3/settings.cfg)

FKey AQLPlayerController::ParseKey(const FString& KeyName)
{
	const FString Engine = QLConfig::EngineKeyName(KeyName);
	const FKey Key(FName(Engine.IsEmpty() ? *KeyName : *Engine));
	return Key.IsValid() ? Key : FKey();
}

void AQLPlayerController::RebuildBinds()
{
	BuiltBindsVersion = QLConfig::BindsVersion();
	Binds.Reset();
	for (const TPair<FString, FString>& Pair : QLConfig::Binds())
	{
		const FKey Key = ParseKey(Pair.Key);
		if (Key.IsValid() && Pair.Key != TEXT("KP_ENTER"))
		{
			Binds.Add(Key, Pair.Value);
		}
	}
	// KP_ENTER and ENTER are the same key for the engine: the keypad bind only where ENTER has none
	if (const FString* KeypadEnter = QLConfig::Binds().Find(TEXT("KP_ENTER")))
	{
		if (!Binds.Contains(EKeys::Enter))
		{
			Binds.Add(EKeys::Enter, *KeypadEnter);
		}
	}
}

void AQLPlayerController::LoadBinds()
{
	// the binds come from settings.cfg; the first time from the older Game.ini (engine key names), else the defaults
	if (QLConfig::Binds().Num() == 0)
	{
		if (KeyBinds.Num() > 0)
		{
			for (const FString& Line : KeyBinds)
			{
				FString KeyName, Command;
				if (Line.Split(TEXT("="), &KeyName, &Command))
				{
					QLConfig::SetBind(QLConfig::QuakeKeyName(KeyName), Command);
				}
			}
			if (!QLConfig::Binds().Contains(TEXT("ESCAPE")))
			{
				QLConfig::SetBind(TEXT("ESCAPE"), TEXT("togglemenu"));
			}
			if (!QLConfig::Binds().Contains(TEXT("MOUSE2")))
			{
				QLConfig::SetBind(TEXT("MOUSE2"), TEXT("+zoom"));
			}
		}
		else
		{
			QLConfig::SetDefaultBinds();
		}
		QLConfig::SaveIfChanged();
	}
	RebuildBinds();
}

void AQLPlayerController::DefaultBinds()
{
	QLConfig::SetDefaultBinds();
	QLConfig::SaveIfChanged();
	RebuildBinds();
}

void AQLPlayerController::BindList()
{
	TArray<FString> Keys;
	QLConfig::Binds().GetKeys(Keys);
	Keys.Sort();
	for (const FString& Key : Keys)
	{
		const FString Line = FString::Printf(TEXT("%-14s %s"), *Key, *QLConfig::Binds()[Key]);
		ClientMessage(Line);
		UE_LOG(LogQL, Display, TEXT("%s"), *Line);
	}
}

// -------------------------------------------------------------------------------------------------
// Debug / test commands

// All of these change the authoritative state on the server; the owner's prediction picks it up with
// the next acknowledgement.

bool AQLPlayerController::CheatsAllowed() const
{
	if (GetNetMode() == NM_Standalone || IsLocalController() || QLCvars::Cheats())
	{
		return true;
	}
	return false;
}

void AQLPlayerController::Noclip() { ServerNoclip(); }
void AQLPlayerController::Respawn() { ServerRespawn(); }
void AQLPlayerController::TestSelfRocket() { ServerTestSelfRocket(); }
void AQLPlayerController::SetViewPos(float X, float Y, float Z, float Yaw) { ServerSetViewPos(FVector(X, Y, Z), Yaw); }
void AQLPlayerController::Join() { ServerJoin(); }
void AQLPlayerController::Readyup() { ServerReadyup(); }

void AQLPlayerController::Say(const FString& Text)
{
	if (!Text.TrimStartAndEnd().IsEmpty() && !SendAdminCommand(Text.TrimStartAndEnd()))
	{
		ServerSay(Text.TrimStartAndEnd(), false);
	}
}

void AQLPlayerController::Say_Team(const FString& Text)
{
	if (!Text.TrimStartAndEnd().IsEmpty() && !SendAdminCommand(Text.TrimStartAndEnd()))
	{
		ServerSay(Text.TrimStartAndEnd(), true);
	}
}

bool AQLPlayerController::SendAdminCommand(const FString& Text)
{
	// only these words after "!" are commands; any other "!..." line stays chat
	static const TCHAR* const Commands[] = { TEXT("map"), TEXT("kick"), TEXT("restart"), TEXT("nextmap"), TEXT("addbot"), TEXT("kickbots"), TEXT("rcon") };
	if (!Text.StartsWith(TEXT("!")))
	{
		return false;
	}
	const FString Line = Text.Mid(1).TrimStartAndEnd();
	TArray<FString> Words;
	Line.ParseIntoArrayWS(Words);
	if (Words.Num() == 0 || !Algo::FindByPredicate(Commands, [&Words](const TCHAR* C) { return Words[0].Equals(C, ESearchCase::IgnoreCase); }))
	{
		return false;
	}
	const FString Key = AQLPortal::AdminKey();
	if (Key.IsEmpty())
	{
		ClientChat(TEXT("!") + Words[0].ToLower() + TEXT(": only the server admin (baseq3/admin.key, the same text as on the server)"), 2);
		return true;
	}
	ServerAdmin(Key, Line);
	return true;
}

void AQLPlayerController::ServerAdmin_Implementation(const FString& Key, const FString& Line)
{
	// the server admin: the key in this server's baseq3/admin.key
	const FString ServerKey = AQLPortal::AdminKey();
	if (ServerKey.IsEmpty() || Key != ServerKey)
	{
		ClientChat(TEXT("Admin commands: only the server admin (the key in baseq3/admin.key on this server)."), 2);
		return;
	}
	if (AQLGameMode* GameMode = GetWorld() ? GetWorld()->GetAuthGameMode<AQLGameMode>() : nullptr)
	{
		GameMode->AdminCommand(this, Line);
	}
}

void AQLPlayerController::MessageMode() { QLChat::OpenInput(this, false); }
void AQLPlayerController::MessageMode2() { QLChat::OpenInput(this, true); }
void AQLPlayerController::CallVote(const FString& Args) { ServerCallVote(Args.TrimStartAndEnd()); }
void AQLPlayerController::Cv(const FString& Args) { CallVote(Args); }

void AQLPlayerController::Vote(const FString& Choice)
{
	const FString C = Choice.TrimStartAndEnd().ToLower();
	if (C == TEXT("yes") || C == TEXT("y") || C == TEXT("1"))
	{
		ServerVote(true);
	}
	else if (C == TEXT("no") || C == TEXT("n") || C == TEXT("0"))
	{
		ServerVote(false);
	}
	else
	{
		ClientChat(TEXT("vote yes / vote no (F1 / F2)"), 2);
	}
}

void AQLPlayerController::ServerSay_Implementation(const FString& Text, bool bTeam)
{
	if (AQLGameMode* GameMode = GetWorld() ? GetWorld()->GetAuthGameMode<AQLGameMode>() : nullptr)
	{
		GameMode->Chat(this, Text, bTeam);
	}
}

void AQLPlayerController::ServerCallVote_Implementation(const FString& Args)
{
	if (AQLGameMode* GameMode = GetWorld() ? GetWorld()->GetAuthGameMode<AQLGameMode>() : nullptr)
	{
		GameMode->CallVote(this, Args);
	}
}

void AQLPlayerController::ServerVote_Implementation(bool bYes)
{
	if (AQLGameMode* GameMode = GetWorld() ? GetWorld()->GetAuthGameMode<AQLGameMode>() : nullptr)
	{
		GameMode->CastVote(this, bYes);
	}
}

void AQLPlayerController::ClientChat_Implementation(const FString& Text, uint8 Kind)
{
	FChatLine& Line = ChatLines.AddDefaulted_GetRef();
	Line.Text = Text;
	Line.Kind = Kind;
	Line.Time = FPlatformTime::Seconds();
	if (ChatLines.Num() > 64)
	{
		ChatLines.RemoveAt(0, ChatLines.Num() - 64);
	}
	UE_LOG(LogQL, Display, TEXT("%s"), *QLChat::StripColors(Text));
	// in the console chat stands out like in Quake: green, team chat cyan (server messages stay gray)
	QLOwnConsole::Print(QLChat::StripColors(Text), Kind == 0 ? FLinearColor(0.35f, 1.f, 0.35f) : (Kind == 1 ? FLinearColor(0.3f, 0.9f, 1.f) : FLinearColor(0.85f, 0.85f, 0.85f)));
	// cg_chatbeep / cg_teamChatBeep: Quake's talk sound for a message from a player
	if ((Kind == 0 && QLCvars::ChatBeep()) || (Kind == 1 && QLCvars::TeamChatBeep()))
	{
		QLSound::Play(GetWorld(), TEXT("sound/player/talk.wav"), FVector::ZeroVector, true);
	}
}
void AQLPlayerController::Team(const FString& Name) { ServerTeam(Name); }

void AQLPlayerController::Follow(const FString& Name)
{
	AQLPawn* QLPawn = Cast<AQLPawn>(GetPawn());
	if (!QLPawn || Name.TrimStartAndEnd().IsEmpty())
	{
		ClientMessage(TEXT("follow <name>"));
		return;
	}
	if (!QLPawn->GetQLMovement()->IsSpectator())
	{
		ServerTeam(TEXT("spec"));
	}
	QLPawn->GetQLMovement()->RequestFollow(Name.TrimStartAndEnd());
}

// online the server admin's bots go through the admin commands (without sv_cheats); everybody else asks the server,
// which allows it only with sv_cheats 1
void AQLPlayerController::AddBot(const FString& Args)
{
	if (GetNetMode() == NM_Client && !AQLPortal::AdminKey().IsEmpty())
	{
		ServerAdmin(AQLPortal::AdminKey(), (TEXT("addbot ") + Args).TrimEnd());
		return;
	}
	ServerAddBot(Args);
}

void AQLPlayerController::KickBot(const FString& Name)
{
	if (GetNetMode() == NM_Client && !AQLPortal::AdminKey().IsEmpty())
	{
		ServerAdmin(AQLPortal::AdminKey(), Name.TrimStartAndEnd().IsEmpty() || Name.TrimStartAndEnd().Equals(TEXT("all"), ESearchCase::IgnoreCase)
			? FString(TEXT("kickbots")) : TEXT("kick ") + Name.TrimStartAndEnd());
		return;
	}
	ServerKickBot(Name);
}

bool AQLPlayerController::RouteServerSetting(const FString& Line)
{
	TArray<FString> Words;
	Line.ParseIntoArrayWS(Words);
	if (Words.Num() < 2 || GetNetMode() != NM_Client || !QLCvars::IsServerSetting(Words[0]))
	{
		return false;
	}
	const FString Key = AQLPortal::AdminKey();
	if (Key.IsEmpty())
	{
		ClientChat(FString::Printf(TEXT("%s is a server setting: only the server admin changes it (server.cfg, or !rcon with baseq3/admin.key)."), *Words[0]), 2);
		return true;
	}
	ServerAdmin(Key, TEXT("rcon ") + Line.TrimStartAndEnd());
	return true;
}

void AQLPlayerController::TestServerSetting(const FString& Line)
{
	const bool bRouted = RouteServerSetting(Line);
	QLDiag::Line(FString::Printf(TEXT("QLADMIN testserversetting \"%s\": %s"), *Line, bRouted ? (AQLPortal::AdminKey().IsEmpty() ? TEXT("refused (no admin key)") : TEXT("sent to the server")) : TEXT("local")));
	if (!bRouted)
	{
		ConsoleCommand(Line, false);
	}
}

void AQLPlayerController::ServerAddBot_Implementation(const FString& Args)
{
	AQLGameMode* GameMode = GetWorld() ? GetWorld()->GetAuthGameMode<AQLGameMode>() : nullptr;
	if (!GameMode || !CheatsAllowed())
	{
		ClientChat(TEXT("addbot: only the server admin (baseq3/admin.key), offline, the host or with sv_cheats 1"), 2);
		return;
	}
	// a number is the skill, a word the name
	int32 Skill = QLCvars::BotSkill();
	FString Name;
	TArray<FString> Words;
	Args.ParseIntoArrayWS(Words);
	for (const FString& Word : Words)
	{
		if (Word.IsNumeric())
		{
			Skill = FMath::Clamp(FCString::Atoi(*Word), 1, 5);
		}
		else
		{
			Name = Word;
		}
	}
	if (!GameMode->AddBot(Skill, Name))
	{
		ClientMessage(TEXT("addbot: no bot could be added"));
	}
}

void AQLPlayerController::ServerKickBot_Implementation(const FString& Name)
{
	AQLGameMode* GameMode = GetWorld() ? GetWorld()->GetAuthGameMode<AQLGameMode>() : nullptr;
	if (!GameMode || !CheatsAllowed())
	{
		ClientChat(TEXT("kickbot: only the server admin (baseq3/admin.key), offline, the host or with sv_cheats 1"), 2);
		return;
	}
	if (GameMode->KickBot(Name.TrimStartAndEnd()) == 0)
	{
		ClientMessage(TEXT("kickbot: no such bot"));
	}
}

void AQLPlayerController::ServerTeam_Implementation(const FString& Name)
{
	if (AQLGameMode* GameMode = GetWorld() ? GetWorld()->GetAuthGameMode<AQLGameMode>() : nullptr)
	{
		GameMode->ChangeTeam(this, Name);
	}
}

void AQLPlayerController::ServerReadyup_Implementation()
{
	AQLGameMode* GameMode = GetWorld() ? GetWorld()->GetAuthGameMode<AQLGameMode>() : nullptr;
	const AQLPlayerState* State = GetPlayerState<AQLPlayerState>();
	if (GameMode && State)
	{
		GameMode->SetReady(this, !State->bReady);
	}
}

void AQLPlayerController::ClientAnnounce_Implementation(EQLAnnounce Line)
{
	QLAnnouncer::Play(GetWorld(), Line);
	if (AQLGameState* GameState = GetWorld() ? GetWorld()->GetGameState<AQLGameState>() : nullptr)
	{
		GameState->ShowAnnounceText(QLAnnouncer::Text(Line));
	}
	LastPersonal = Line;
	LastPersonalTime = FPlatformTime::Seconds();
	UE_LOG(LogQL, Display, TEXT("QLMATCH personal %s"), *UEnum::GetValueAsString(Line));
}
void AQLPlayerController::Give(const FString& Item, const FString& Arg)
{
	if (Item.Equals(TEXT("portalgun"), ESearchCase::IgnoreCase))
	{
		const FString Key = AQLPortal::AdminKey();
		if (Key.IsEmpty())
		{
			ClientChat(TEXT("give portalgun: no admin key here (baseq3/admin.key, the same text as on the server)"), 2);
			return;
		}
		ServerGivePortalGun(Key, Arg.TrimStartAndEnd());
		return;
	}
	ServerGive(Item);
}

void AQLPlayerController::ServerGivePortalGun_Implementation(const FString& Key, const FString& Who)
{
	// the server admin: the key in this server's baseq3/admin.key
	const FString ServerKey = AQLPortal::AdminKey();
	if (ServerKey.IsEmpty() || Key != ServerKey)
	{
		ClientChat(TEXT("give portalgun: only the server admin (the key in baseq3/admin.key on this server)"), 2);
		return;
	}
	AGameStateBase* Game = GetWorld()->GetGameState();
	AQLPlayerState* Target = nullptr;
	FString List;
	for (APlayerState* State : Game ? Game->PlayerArray : TArray<TObjectPtr<APlayerState>>())
	{
		AQLPlayerState* QL = Cast<AQLPlayerState>(State);
		if (!QL)
		{
			continue;
		}
		List += FString::Printf(TEXT("  %d %s"), QL->GetPlayerId(), *QLChat::StripColors(QL->GetPlayerName()));
		if ((Who.IsNumeric() && QL->GetPlayerId() == FCString::Atoi(*Who)) || QLChat::StripColors(QL->GetPlayerName()).Equals(Who, ESearchCase::IgnoreCase))
		{
			Target = QL;
		}
	}
	if (Who.IsEmpty() || Who.Equals(TEXT("me"), ESearchCase::IgnoreCase))
	{
		Target = GetPlayerState<AQLPlayerState>(); // "give portalgun me": the admin himself
	}
	if (!Target)
	{
		ClientChat(TEXT("give portalgun <player id | name | me>, the players:") + List, 2);
		return;
	}
	Target->bPortalGun = !Target->bPortalGun;
	Target->ForceNetUpdate();
	if (AQLPlayerController* HolderPC = Cast<AQLPlayerController>(Target->GetOwner()))
	{
		HolderPC->ClientChat(Target->bPortalGun ? TEXT("You have the portal gun: your railgun shoots portals (first blue, then orange). Walk or shoot through them.")
			: TEXT("The portal gun is gone."), 2);
	}
	if (Target->bPortalGun)
	{
		// with a railgun and slugs to shoot the portals
		const AController* Holder = Cast<AController>(Target->GetOwner());
		if (AQLPawn* HolderPawn = Holder ? Cast<AQLPawn>(Holder->GetPawn()) : nullptr)
		{
			HolderPawn->GetCombat()->ServerGive(QMove::WeaponBit(static_cast<int32>(QMove::Weapon::Railgun)), 0);
		}
	}
	else
	{
		AQLPortal::RemoveAll(GetWorld(), Target->GetPlayerId());
	}
	if (AQLGameMode* Mode = GetWorld()->GetAuthGameMode<AQLGameMode>())
	{
		Mode->BroadcastMessage(FString::Printf(TEXT("%s^7 %s the portal gun"), *Target->GetPlayerName(), Target->bPortalGun ? TEXT("got") : TEXT("lost")));
	}
}
void AQLPlayerController::Kill() { ServerKill(); }
void AQLPlayerController::Taunt() { ServerTaunt(); }

void AQLPlayerController::RequestServerMaps() { ServerRequestMaps(); }

void AQLPlayerController::ServerRequestMaps_Implementation()
{
	const double Now = FPlatformTime::Seconds();
	if (Now < NextMapsRequest)
	{
		return;
	}
	NextMapsRequest = Now + 2.0;
	// every map this server can load, in parts of 200 names (an RPC has a size limit)
	TArray<FString> Maps = FQLQuakeFS::Get().MapNames();
	Maps.Sort();
	constexpr int32 Part = 200;
	for (int32 Start = 0; Start < FMath::Max(Maps.Num(), 1); Start += Part)
	{
		const int32 Count = FMath::Clamp(Maps.Num() - Start, 0, Part);
		ClientServerMaps(TArray<FString>(Maps.GetData() + Start, Count), Start == 0, Start + Part >= Maps.Num());
	}
}

void AQLPlayerController::ClientServerMaps_Implementation(const TArray<FString>& Maps, bool bFirst, bool bLast)
{
	if (bFirst)
	{
		ReceivingMaps.Reset();
	}
	ReceivingMaps.Append(Maps);
	if (bLast)
	{
		QLMenu::SetServerMaps(ReceivingMaps);
	}
}

void AQLPlayerController::ServerTaunt_Implementation()
{
	if (AQLPawn* QLPawn = Cast<AQLPawn>(GetPawn()); QLPawn && QLPawn->GetCombat() && !QLPawn->GetCombat()->IsDead())
	{
		QLPawn->Taunt();
	}
}
void AQLPlayerController::SpawnDummy(int32 Count) { ServerSpawnDummy(FMath::Max(Count, 1)); }

void AQLPlayerController::ServerGive_Implementation(const FString& Item)
{
	AQLPawn* QLPawn = Cast<AQLPawn>(GetPawn());
	if (!QLPawn || !CheatsAllowed())
	{
		ClientMessage(TEXT("give needs sv_cheats 1"));
		return;
	}
	// give quad | battlesuit | haste | regen | invis | flight, otherwise "give all": all eight weapons with full ammo
	struct FPowerupName { const TCHAR* Name; uint32 Bit; };
	static const FPowerupName Names[] = {
		{ TEXT("quad"), QMove::Powerup::Quad }, { TEXT("battlesuit"), QMove::Powerup::BattleSuit }, { TEXT("bs"), QMove::Powerup::BattleSuit },
		{ TEXT("haste"), QMove::Powerup::Haste }, { TEXT("regen"), QMove::Powerup::Regeneration }, { TEXT("regeneration"), QMove::Powerup::Regeneration },
		{ TEXT("invis"), QMove::Powerup::Invisibility }, { TEXT("invisibility"), QMove::Powerup::Invisibility }, { TEXT("flight"), QMove::Powerup::Flight },
	};
	for (const FPowerupName& Name : Names)
	{
		if (Item.Equals(Name.Name, ESearchCase::IgnoreCase))
		{
			QLPawn->GetCombat()->ServerGive(0, Name.Bit);
			return;
		}
	}
	QLPawn->GetCombat()->ServerGive(0xFF, 0);
}

void AQLPlayerController::ServerKill_Implementation()
{
	AQLPawn* QLPawn = Cast<AQLPawn>(GetPawn());
	if (QLPawn && QLCvars::GetRules().bAllowKill)
	{
		QLPawn->GetCombat()->ServerKill(QLPawn, EQLDeathCause::Suicide);
	}
}

void AQLPlayerController::ServerSpawnDummy_Implementation(int32 Count)
{
	const AQLPawn* QLPawn = Cast<AQLPawn>(GetPawn());
	AQLGameMode* GameMode = GetWorld() ? GetWorld()->GetAuthGameMode<AQLGameMode>() : nullptr;
	if (!QLPawn || !GameMode || !CheatsAllowed())
	{
		ClientMessage(TEXT("spawndummy needs sv_cheats 1"));
		return;
	}
	const QMove::PlayerMoveState& S = QLPawn->GetQLMovement()->GetMoveState();
	GameMode->SpawnDummies(QL::ToUE(S.Origin + QMove::Vec3(0.f, 0.f, S.ViewHeight)), S.ViewYaw, Count);
}

void AQLPlayerController::ServerNoclip_Implementation()
{
	AQLPawn* QLPawn = Cast<AQLPawn>(GetPawn());
	if (QLPawn && CheatsAllowed())
	{
		QLPawn->GetQLMovement()->ToggleNoclip();
	}
	else
	{
		ClientMessage(TEXT("noclip needs sv_cheats 1"));
	}
}

void AQLPlayerController::ServerRespawn_Implementation()
{
	AQLPawn* QLPawn = Cast<AQLPawn>(GetPawn());
	AGameModeBase* GameMode = GetWorld() ? GetWorld()->GetAuthGameMode() : nullptr;
	if (!QLPawn || !GameMode || !CheatsAllowed())
	{
		return;
	}
	if (const AActor* Start = GameMode->FindPlayerStart(this))
	{
		QLPawn->SpawnAt(Start->GetActorLocation(), Start->GetActorRotation().Yaw);
	}
}

void AQLPlayerController::ServerTestSelfRocket_Implementation()
{
	AQLPawn* QLPawn = Cast<AQLPawn>(GetPawn());
	if (QLPawn && CheatsAllowed())
	{
		QLPawn->GetQLMovement()->DebugSelfRocket();
	}
}

void AQLPlayerController::ServerSetViewPos_Implementation(FVector Origin, float Yaw)
{
	AQLPawn* QLPawn = Cast<AQLPawn>(GetPawn());
	if (QLPawn && CheatsAllowed())
	{
		const QMove::Vec3 QuakeOrigin(static_cast<float>(Origin.X), static_cast<float>(Origin.Y), static_cast<float>(Origin.Z));
		QLPawn->SpawnAt(QL::ToUE(QuakeOrigin + QL::BoxCenterOffset(QMove::Box::MaxsZStanding)), Yaw);
	}
}

void AQLPlayerController::ServerJoin_Implementation()
{
	if (AQLGameMode* GameMode = GetWorld() ? GetWorld()->GetAuthGameMode<AQLGameMode>() : nullptr)
	{
		GameMode->RequestJoin(this);
	}
}

void AQLPlayerController::Connect(const FString& Address)
{
	ClientTravel(Address, TRAVEL_Absolute);
}

void AQLPlayerController::Host()
{
	const FString Map = GetWorld() ? GetWorld()->GetOutermost()->GetName() : FString(TEXT("/Game/Maps/PhysicsTest"));
	ConsoleCommand(FString::Printf(TEXT("open %s?listen"), *UWorld::RemovePIEPrefix(Map)), true);
}

void AQLPlayerController::Netsim(int32 PingMs, int32 JitterMs, int32 LossPercent)
{
	// half of the ping on each direction
	const int32 Half = FMath::Max(PingMs, 0) / 2;
	ConsoleCommand(FString::Printf(TEXT("NetEmulation.PktLag %d"), Half), false);
	ConsoleCommand(FString::Printf(TEXT("NetEmulation.PktIncomingLagMin %d"), Half), false);
	ConsoleCommand(FString::Printf(TEXT("NetEmulation.PktIncomingLagMax %d"), Half), false);
	ConsoleCommand(FString::Printf(TEXT("NetEmulation.PktJitter %d"), FMath::Max(JitterMs, 0)), false);
	ConsoleCommand(FString::Printf(TEXT("NetEmulation.PktLoss %d"), FMath::Clamp(LossPercent, 0, 100)), false);
	ConsoleCommand(FString::Printf(TEXT("NetEmulation.PktIncomingLoss %d"), FMath::Clamp(LossPercent, 0, 100)), false);
	ClientMessage(FString::Printf(TEXT("netsim: ping %d ms, jitter %d ms, loss %d %%"), PingMs, JitterMs, LossPercent));
}

void AQLPlayerController::ViewPos()
{
	if (const AQLPawn* QLPawn = Cast<AQLPawn>(GetPawn()))
	{
		const QMove::PlayerMoveState& S = QLPawn->GetQLMovement()->GetMoveState();
		const FString Text = FString::Printf(TEXT("origin (%.2f %.2f %.2f) yaw %.1f velocity (%.1f %.1f %.1f) speed %.1f preset %s"),
			S.Origin.X, S.Origin.Y, S.Origin.Z, S.ViewYaw, S.Velocity.X, S.Velocity.Y, S.Velocity.Z, QMove::Length2D(S.Velocity),
			ANSI_TO_TCHAR(QMove::PresetName(QLCvars::GetPreset())));
		ClientMessage(Text);
		QLDiag::Line(TEXT("QLVIEWPOS ") + Text);
	}
}

namespace
{
	// testinput: keys without a keyboard for the headless tests (cl_testExec), nothing reaches other programs.
	// "key Add" goes the bind path of a key press, "char h" types a character into the focused widget (the chat
	// line), "slatekey Enter" is a key for that widget
	FAutoConsoleCommandWithWorldAndArgs TestInputCommand(TEXT("testinput"),
		TEXT("Test: testinput key <engine key> | press <engine key> | release <engine key> | char <character> | slatekey <engine key>"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 2 || Args[1].IsEmpty() || !World)
			{
				return;
			}
			const FString Kind = Args[0].ToLower();
			if (Kind == TEXT("key"))
			{
				if (APlayerController* PC = World->GetFirstPlayerController())
				{
					const FKey Key(*Args[1]);
					PC->InputKey(FInputKeyEventArgs::CreateSimulated(Key, IE_Pressed, 1.f));
					PC->InputKey(FInputKeyEventArgs::CreateSimulated(Key, IE_Released, 0.f));
				}
			}
			else if (Kind == TEXT("press") || Kind == TEXT("release"))
			{
				// a key held down until "testinput release <key>" (movement tests: +forward, +movedown ...)
				if (APlayerController* PC = World->GetFirstPlayerController())
				{
					const bool bPress = Kind == TEXT("press");
					PC->InputKey(FInputKeyEventArgs::CreateSimulated(FKey(*Args[1]), bPress ? IE_Pressed : IE_Released, bPress ? 1.f : 0.f));
				}
			}			else if (Kind == TEXT("char") && FSlateApplication::IsInitialized())
			{
				FSlateApplication::Get().ProcessKeyCharEvent(FCharacterEvent(Args[1][0], FModifierKeysState(), 0, false));
			}
			else if (Kind == TEXT("slatekey") && FSlateApplication::IsInitialized())
			{
				const FKeyEvent Event(FKey(*Args[1]), FModifierKeysState(), 0, false, 0, 0);
				FSlateApplication::Get().ProcessKeyDownEvent(Event);
				FSlateApplication::Get().ProcessKeyUpEvent(Event);
			}
			const TSharedPtr<SWidget> Focused = FSlateApplication::IsInitialized() ? FSlateApplication::Get().GetKeyboardFocusedWidget() : nullptr;
			UE_LOG(LogQL, Display, TEXT("testinput %s %s: chat line %s, keyboard focus %s"), *Args[0], *Args[1], QLChat::IsTyping() ? TEXT("open") : TEXT("closed"),
				Focused.IsValid() ? *Focused->GetTypeAsString() : TEXT("none"));
		}));
}

// ---- voice chat -------------------------------------------------------------------------------------------------

void QLVoiceSend(APlayerController* Local, const TArray<uint8>& Packet)
{
	if (AQLPlayerController* PC = Cast<AQLPlayerController>(Local))
	{
		PC->ServerVoice(Packet);
	}
}

void AQLPlayerController::ServerVoice_Implementation(const TArray<uint8>& Packet)
{
	// at most ~8 KB a second per talker (Opus speech is about 2 KB/s): anything more is dropped
	const double Now = FPlatformTime::Seconds();
	if (Now - VoiceWindowStart > 1.0)
	{
		VoiceWindowStart = Now;
		VoiceWindowBytes = 0;
	}
	VoiceWindowBytes += Packet.Num();
	if (Packet.Num() > 4096 || VoiceWindowBytes > 8192 || !PlayerState)
	{
		return;
	}
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		AQLPlayerController* Listener = Cast<AQLPlayerController>(It->Get());
		if (Listener && QLVoice::MayHear(this, Listener))
		{
			Listener->ClientVoice(PlayerState, Packet);
		}
	}
}

void AQLPlayerController::ClientVoice_Implementation(APlayerState* Talker, const TArray<uint8>& Packet)
{
	QLVoice::Receive(GetWorld(), Talker, Packet);
}
