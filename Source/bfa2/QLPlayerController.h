// Local input (section 7.4, 27, 36): raw mouse counts straight from the viewport (no smoothing,
// no acceleration, no FOV scaling) and Quake-style key binds ("bind mouse1 +attack").

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "QLGameState.h"
#include "QLPlayerController.generated.h"

namespace QMove
{
	struct PlayerMoveState;
}

struct FQLButtonState
{
	bool bForward = false;
	bool bBack = false;
	bool bMoveLeft = false;
	bool bMoveRight = false;
	bool bJump = false;
	bool bCrouch = false;
	bool bAttack = false;
	bool bUse = false;
	bool bWalk = false;
	uint8 SelectedWeapon = 0;
};

UCLASS(Config = Game)
class BFA2_API AQLPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	AQLPlayerController();

	virtual void BeginPlay() override;
	virtual void PlayerTick(float DeltaTime) override;

	// color1 / color2 to the server (everyone draws this player's rail in them)
	UFUNCTION(Server, Reliable)
	void ServerSetRailColors(uint8 Color1, uint8 Color2);

	UFUNCTION(Server, Reliable)
	void ServerSetModel(const FString& Model);
	double NextRailColorSend = 0.0;
	double NextModelSend = 0.0;
	FVector2D LastMouseCounts = FVector2D::ZeroVector; // m_filter
	bool bSpawnWeaponChosen = false; // cg_preferredStartingWeapons
	virtual bool InputKey(const FInputKeyEventArgs& Params) override;
	virtual void FlushPressedKeys() override;
	// Quake console commands for configs: exec, seta / set / sets / setu, bind / unbind / unbindall / bindlist,
	// alias, vstr, cvaradd, toggle, togglemenu, writeconfig (QLConfig)
	virtual bool ProcessConsoleExec(const TCHAR* Cmd, FOutputDevice& Ar, UObject* Executor) override;

	// The field of view now (cg_fov, or cg_zoomfov while zoomed with +zoom) and the mouse factor for it.
	float GetViewFov() const;
	float GetZoomSensitivityScale() const;

	// Raw mouse counts since the last call (x = right, y = up).
	FVector2D ConsumeMouseCounts();

	// Held buttons, plus presses that were released again before a tick could see them.
	FQLButtonState GetButtonState() const;
	void ClearLatchedButtons();

	// Out of ammo: switch to the best weapon that still has ammo (highest number first, gauntlet last).
	void SelectBestWeapon(const QMove::PlayerMoveState& S);

	// Respawn: forget the selection, the spawn weapon stays in hand (or the first owned one of
	// cg_preferredStartingWeapons). A teleporter keeps the selection, like Quake.
	void ResetWeaponSelection(uint32 OwnedWeapons);

	// Weapon select: "weapon 1".."weapon 8", weapnext / weapprev (owned weapons with ammo).
	UFUNCTION(Exec)
	void Weapon(int32 Index);

	UFUNCTION(Exec)
	void WeapNext();

	UFUNCTION(Exec)
	void WeapPrev();

	// Cheats (offline, host or sv_cheats 1): "give all" = all weapons with ammo, "give quad".
	// "give portalgun <player id>": the server admin gives or takes the portal gun (baseq3/admin.key on both sides)
	UFUNCTION(Exec)
	void Give(const FString& Item, const FString& Arg);

	// Suicide (if g_allowKill 1).
	UFUNCTION(Exec)
	void Kill();

	// The taunt (Quake III's gesture): the torso gestures and the model says its taunt; also "+button3"
	UFUNCTION(Exec)
	void Taunt();

	// Online: asks the server for its maps (the Call Vote window); the answer goes to QLMenu::SetServerMaps
	void RequestServerMaps();

	// Cheat: "spawndummy 3" puts target dummies in a row in front of you.
	UFUNCTION(Exec)
	void SpawnDummy(int32 Count);

	// Console commands
	UFUNCTION(Exec)
	void BindList();

	UFUNCTION(Exec)
	void DefaultBinds();

	UFUNCTION(Exec)
	void Noclip();

	UFUNCTION(Exec)
	void Respawn();

	// Debug: rocket explosion at your own feet (Quake Live values), for rocket-jump calibration.
	UFUNCTION(Exec)
	void TestSelfRocket();

	// Teleports to a position in Quake units (x y z yaw).
	UFUNCTION(Exec)
	void SetViewPos(float X, float Y, float Z, float Yaw);

	// Prints position, velocity and the preset.
	UFUNCTION(Exec)
	void ViewPos();

	// Multiplayer: connect to a server ("connect 1.2.3.4" or "connect 1.2.3.4:7777").
	UFUNCTION(Exec)
	void Connect(const FString& Address);

	// voice chat (QLVoice): an encoded piece of speech to the server (empty = stopped), the server forwards it
	UFUNCTION(Server, Unreliable)
	void ServerVoice(const TArray<uint8>& Packet);
	UFUNCTION(Client, Unreliable)
	void ClientVoice(APlayerState* Talker, const TArray<uint8>& Packet);

	// Multiplayer: host the current map as a listen server.
	UFUNCTION(Exec)
	void Host();

	// Network emulation for tests: "netsim <ping ms> <jitter ms> <loss %>", "netsim 0 0 0" = off.
	UFUNCTION(Exec)
	void Netsim(int32 PingMs, int32 JitterMs, int32 LossPercent);

	// Back from the spectators into the game (if the ping is below sv_maxPing).
	UFUNCTION(Exec)
	void Join();

	// Warmup: ready / not ready (Quake Live "readyup", F3).
	UFUNCTION(Exec)
	void Readyup();

	// Team modes: "team red", "team blue", "team auto", "team spec".
	UFUNCTION(Exec)
	void Team(const FString& Name);

	// Quake Live's "follow <name>": spectate and watch that player through their eyes
	UFUNCTION(Exec)
	void Follow(const FString& Name);

	// Bots (offline, host or sv_cheats 1): "addbot", "addbot 5", "addbot Vexa 4"; "kickbot Vexa", "kickbot all",
	// "kickbot" (the newest). bot_count / bot_skill keep a number of bots.
	UFUNCTION(Exec)
	void AddBot(const FString& Args);

	UFUNCTION(Exec)
	void KickBot(const FString& Name);

	// Online, a server setting typed into the console (QLCvars::IsServerSetting: rules, limits, bots, server values) would
	// only change this PC's copy: the server admin's line goes to the server (like !rcon, the answer comes back in the
	// chat), everybody else is told that only the admin changes it (user 23.11.). False: not online / not a server setting.
	bool RouteServerSetting(const FString& Line);
	// test: testserversetting <line> = the same as typing the line into the game's console
	UFUNCTION(Exec)
	void TestServerSetting(const FString& Line);

	// Chat (Quake Live): "say <text>", "say_team <text>"; messagemode (T) / messagemode2 (Y) open the input line.
	// A line with an admin command ("!map ...", see SendAdminCommand) is not chat: it goes to the server as a command.
	UFUNCTION(Exec)
	void Say(const FString& Text);

	UFUNCTION(Exec)
	void Say_Team(const FString& Text);

	UFUNCTION(Exec)
	void MessageMode();

	UFUNCTION(Exec)
	void MessageMode2();

	// Votes: "callvote map campgrounds [factory]", "callvote kick <name>", "callvote fraglimit 30", "callvote timelimit 15",
	// "callvote map_restart", "callvote nextmap"; "vote yes" / "vote no" (F1 / F2).
	UFUNCTION(Exec)
	void CallVote(const FString& Args);

	UFUNCTION(Exec)
	void Vote(const FString& Choice);

	// Quake Live's short form: "cv map campgrounds"
	UFUNCTION(Exec)
	void Cv(const FString& Args);

	// A chat line for this player: Kind 0 = everyone, 1 = team, 2 = server message (votes, errors).
	UFUNCTION(Client, Reliable)
	void ClientChat(const FString& Text, uint8 Kind);

	struct FChatLine
	{
		FString Text;
		uint8 Kind = 0;
		double Time = 0.0; // FPlatformTime
	};
	const TArray<FChatLine>& GetChatLines() const { return ChatLines; }

	// Announcer line for this player only (lead changes, medals, win / lose).
	UFUNCTION(Client, Reliable)
	void ClientAnnounce(EQLAnnounce Line);

	// The last personal announcement (HUD: medal icon) and when it came (FPlatformTime).
	EQLAnnounce GetLastPersonal(double& OutTime) const { OutTime = LastPersonalTime; return LastPersonal; }

	// Tab (+scores) held: the scoreboard.
	bool IsScoreboardHeld() const { return IsActive(TEXT("+scores")); }

protected:
	UFUNCTION(Server, Reliable)
	void ServerNoclip();

	UFUNCTION(Server, Reliable)
	void ServerRespawn();

	UFUNCTION(Server, Reliable)
	void ServerTestSelfRocket();

	UFUNCTION(Server, Reliable)
	void ServerSetViewPos(FVector Origin, float Yaw);

	UFUNCTION(Server, Reliable)
	void ServerJoin();

	UFUNCTION(Server, Reliable)
	void ServerGive(const FString& Item);
	UFUNCTION(Server, Reliable)
	void ServerGivePortalGun(const FString& Key, const FString& Who);

	UFUNCTION(Server, Reliable)
	void ServerKill();

	UFUNCTION(Server, Reliable)
	void ServerTaunt();

	UFUNCTION(Server, Reliable)
	void ServerRequestMaps();
	// the server's maps in parts (bLast: the list is complete)
	UFUNCTION(Client, Reliable)
	void ClientServerMaps(const TArray<FString>& Maps, bool bFirst, bool bLast);
	TArray<FString> ReceivingMaps;
	double NextMapsRequest = 0.0; // server: at most one list per 2 s

	UFUNCTION(Server, Reliable)
	void ServerSpawnDummy(int32 Count);

	UFUNCTION(Server, Reliable)
	void ServerReadyup();

	UFUNCTION(Server, Reliable)
	void ServerTeam(const FString& Name);

	UFUNCTION(Server, Reliable)
	void ServerAddBot(const FString& Args);

	UFUNCTION(Server, Reliable)
	void ServerKickBot(const FString& Name);

	UFUNCTION(Server, Reliable)
	void ServerSay(const FString& Text, bool bTeam);

	// The chat's admin commands ("!map ts_ca1 ca pql vamp", "!kick 3", "!rcon timelimit 10" ...): sent with the key in
	// this PC's baseq3/admin.key, the server runs them only if it has the same key (AQLGameMode::AdminCommand).
	bool SendAdminCommand(const FString& Text);
	UFUNCTION(Server, Reliable)
	void ServerAdmin(const FString& Key, const FString& Line);

	UFUNCTION(Server, Reliable)
	void ServerCallVote(const FString& Args);

	UFUNCTION(Server, Reliable)
	void ServerVote(bool bYes);

	TArray<FChatLine> ChatLines;
	double NextNameSend = 0.0;     // the own name was sent to the server (cvar "name")
	double VoiceWindowStart = 0.0; // server: voice bytes of this player in the current second
	int32 VoiceWindowBytes = 0;
	double TestExecStart = -1.0;
	int32 TestExecDone = 0;

	// Server side: debug commands are allowed offline, for the host, or with sv_cheats 1.
	bool CheatsAllowed() const;

protected:
	// Saved key binds, "Key=command"
	UPROPERTY(Config)
	TArray<FString> KeyBinds;

private:
	TMap<FKey, FString> Binds;
	TSet<FString> HeldCommands;
	TSet<FString> LatchedCommands;
	FVector2D MouseCounts = FVector2D::ZeroVector;
	uint8 SelectedWeapon = 0;
	EQLAnnounce LastPersonal = EQLAnnounce::Count;
	double LastPersonalTime = -100.0;

	int32 BuiltBindsVersion = 0;
	bool bZoomHeld = false;     // +zoom pressed (cg_zoomToggle 0) or switched on (1)
	float ZoomFraction = 0.f;   // 0 = cg_fov, 1 = cg_zoomfov (glides with cg_zoomScaling)
	uint8 ConfigWeapon = 255;   // the weapon cg_weaponConfig_* last ran for

	void LoadBinds();
	void RebuildBinds();
	static FKey ParseKey(const FString& KeyName);
	void OnCommandPressed(const FString& Command);
	void OnCommandReleased(const FString& Command);
	// one command of a bind (several are separated by ";")
	void RunCommand(const FString& Command, bool bPressed);
	void RunConsole(const FString& Command);
	bool IsActive(const TCHAR* Command) const;
	void CycleWeapon(int32 Direction);
};
