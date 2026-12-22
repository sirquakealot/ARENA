// Minimal HUD (section 35): health, armor, ammo, weapon bar, crosshair with hit indicator, damage flash,
// kill feed, death message, match state and clock, rank and leader, announcer texts and medals, the
// scoreboard (Tab, and at the end of the match); speedometer (cg_drawSpeed), fps (cg_drawFPS), movement
// debug overlay (cg_debugMove), latency overlay (cg_drawLatency) and net graph (cl_netgraph).

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "QLQuakeHud.h"
#include "QLHUD.generated.h"

namespace QMove { struct PlayerMoveState; }

UCLASS()
class BFA2_API AQLHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void DrawHUD() override;

private:
	// frame times (ms) of roughly the last second, for averages and 1 % lows
	TArray<double> FrameTimes;
	double FrameTimeSum = 0.0;
	double LastFrameSeconds = 0.0;

	// ping samples (ms) of the last ~2 seconds for the jitter value
	TArray<TPair<double, float>> PingHistory;

	void RecordFrame();
	void DrawLine(const FString& Text, float X, float& Y, const FColor& Color);
	void DrawCrosshair(const class UQLCombatComponent* Combat);
	// the hit cue (Quake Live viewDamageBlend, cg_screenDamage*) and the optional full screen flash (cg_damageFlash)
	void DrawScreenDamage(const class UQLCombatComponent* Combat);
	// bQuakeHud: a Quake Live HUD draws the numbers and icons, only the weapon bar and messages stay
	void DrawStatus(const class UQLMovementComponent* Movement, const class UQLCombatComponent* Combat, bool bQuakeHud);
	// cg_weaponBar: 0 off, 1 left, 2 right, 3 centered at the bottom (BarY), 4 classic (while switching)
	void DrawWeaponBar(const QMove::PlayerMoveState& S, float BarY);
	// cg_drawAmmoWarning: "LOW AMMO WARNING" / "OUT OF AMMO" for the weapon in hand, with cg_lowAmmoWarningSound
	void DrawAmmoWarning(const UQLMovementComponent* Movement);
	// cg_drawFriend: Quake Live's triangle over each living teammate's head, also through walls
	void DrawFriends(const class AQLPawn* Own);
	// cg_drawHitFriendTime / cg_drawDeadFriendTime: the teammates' health as last seen, when they were hit, where they died
	struct FFriendSeen
	{
		int32 Health = 0;
		bool bDead = false;
		double HitSeconds = -100.0;
	};
	TMap<TWeakObjectPtr<const class AQLPawn>, FFriendSeen> FriendsSeen;
	struct FDeadFriend
	{
		FVector Where = FVector::ZeroVector;
		double Seconds = 0.0;
	};
	TArray<FDeadFriend> DeadFriends;
	// cg_drawTeamOverlay
	void DrawTeamOverlay(const class AQLPawn* Own);
	// cg_drawCrosshairNames: the player under the crosshair (fades out within a second after looking away)
	void DrawCrosshairName(const class AQLPawn* Own);
	FString CrosshairName;
	FString CrosshairHealth;
	float CrosshairNameAlpha = 0.f;
	double CrosshairNameSeconds = -100.0;
	// cg_damagePlum / cg_scorePlums, cg_drawAttacker, cg_drawFragMessages
	void DrawPlums(const UQLCombatComponent* Combat);
	void DrawAttackerAndFrag(const UQLCombatComponent* Combat);
	// cg_drawInputCmds: the keys pressed; cg_powerupPOIs: the powerup over its carrier's head
	void DrawInputCmds();
	void DrawPowerupMarkers(const class AQLPawn* Own);
	// r_teleporterFlash: the own view jumped (teleport, spawn)
	FVector LastViewPos = FVector::ZeroVector;
	bool bHaveLastViewPos = false;
	double TeleportFlashSeconds = -100.0;
	uint8 AmmoWarnWeapon = 0;
	int32 AmmoWarnLevel = 0;
	uint8 BarWeapon = 0;
	double BarWeaponSeconds = -100.0;
	// bOnlyMessages: the kills are drawn by the Quake Live HUD's kill feed
	void DrawObituaries(bool bOnlyMessages);
	// what the Quake Live HUD's ownerdraws show
	struct FQLHudState BuildQuakeHudState(const class UQLMovementComponent* Movement, const class UQLCombatComponent* Combat) const;
	void DrawCenterText(const FString& Text, float Y, const FColor& Color, bool bLarge);
	void DrawSpeed(const class UQLMovementComponent* Movement);
	void DrawDebugMove(const class UQLMovementComponent* Movement, float& Y);
	void DrawLatency(const class UQLMovementComponent* Movement, float& Y);
	void DrawNetGraph(const class UQLMovementComponent* Movement, float& Y);
	// chat lines (bottom left, cg_chatTime / cg_chatLines) and the running vote (top middle)
	void DrawChat();
	// race: the running time, the best, the next checkpoint (marker on the screen)
	void DrawRace(const class AQLPawn* Own);
	void DrawVote();
	// text with Quake color codes (^1 red ... ^7 white); returns the width
	float DrawQuakeText(const FString& Text, float X, float Y, float Scale, float Alpha);
	// cg_lagometer: Quake Live's graph (more styles, anywhere on the screen)
	struct FLagSample
	{
		float Frame = 0.f;
		uint8 FrameColor = 0; // 0 blue, 1 yellow, 2 red
		float Net = 0.f;
		uint8 NetColor = 3;   // 1 yellow, 2 red, 3 green
	};
	TArray<FLagSample> LagSamples;
	int32 LagCorrections = -1;
	int32 LagExtrapolated = 0;
	void SampleLagometer(const class UQLMovementComponent* Movement);
	void DrawLagometer(const class UQLMovementComponent* Movement);
	void NetStats(float& OutPing, float& OutJitter, float& OutLossIn, float& OutLossOut, int32& OutPacketsIn, int32& OutPacketsOut);
	// the team overlay's locations (target_location of the map)
	TWeakObjectPtr<const class AQLBspMap> LocationMap;
	// bQuakeHud: the Quake Live HUD shows the clock and the scores; the state messages stay
	void DrawMatch(bool bQuakeHud);
	void DrawScoreboard();
	// team modes: two halves, red left and blue right
	void DrawTeamScoreboard(const TArray<const class AQLPlayerState*>& Players);
	// a Quake Live icon (icons/...) from the player's Quake files; false if there is none
	bool DrawIcon(const TCHAR* Path, float X, float Y, float Size, float Alpha = 1.f);
};
