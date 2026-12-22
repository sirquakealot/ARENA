// Quake-style console variables (section 36): every pmove_* / pm_* / weapon_reload_* cvar of the
// movement core, pm_preset, and the client settings. Typed into the UE console (~ or ^).

#pragma once

#include "CoreMinimal.h"
#include "QMoveSettings.h"
#include "QWeapons.h"

// cg_lagometer and its place on the screen
struct FQLLagometer
{
	int32 Style = 0;   // 0 off, 1 QL graph, 2 + ping / loss, 3 big + all values, 4 one line
	float X = -1.f;    // 640x480; negative = bottom right
	float Y = -1.f;
	float Scale = 1.f;
	float Opacity = 0.5f;
};

// Game rules from the g_* cvars (section 15, 16, 19, 20).
struct FQLRules
{
	uint32 DmFlags = 0;
	bool bFriendlyFire = false;
	int32 MaxHealth = 100;
	int32 HealthBonus = 25;
	int32 StartingArmor = 0;
	uint32 StartingWeapons = 3;
	int32 StartingAmmo[QMove::NumWeaponSlots] = {};
	bool bInfiniteAmmo = false;
	float Vampiric = 0.f;
	bool bAllowKill = true;
	int32 MaxRewindMs = 100;

	// items (sections 17, 18)
	bool bSpawnWeapons = true;
	bool bSpawnHealth = true;
	bool bSpawnArmor = true;
	bool bSpawnAmmo = true;
	bool bSpawnPowerups = true;
	float ItemHeight = 35.f;
	double WeaponRespawnMs = 5000.0;
	bool bPowerupStartDelay = true;
	bool bTeamMode = false; // team modes arrive with pass 11 (weapons then respawn after 30 s)

	// match (section 5)
	int32 FragLimit = 50;
	int32 TimeLimit = 15;           // minutes, 0 = none
	bool bOvertime = false;         // tie at the timelimit: 2-minute overtime periods, otherwise sudden death
	bool bDoWarmup = true;          // warmup until the players are ready
	float WarmupReadyPercent = 0.51f;
	float CountdownSeconds = 10.f;
	float ForceRespawnSeconds = 20.f; // dead players come back by themselves after this long

	// round modes and Battle Royale (section 3, 5)
	int32 TeamSize = 0;
	int32 RoundLimit = 10;
	int32 RoundTimeLimit = 180;
	int32 RoundWarmupDelayMs = 10000; // Clan Arena: the countdown before each round
	bool bRoundDrawLivingCount = true;
	bool bRoundDrawHealthCount = true;
	bool bBattleRoyale = false;
	int32 BrWinRounds = 3;
	int32 BrLast2Damage = 50;
	int32 BrDamageDelay = 30;
	int32 BrSlapAfterPeriods = 2;
	int32 BrHalfTimePeriods = 2;
};

// The bloom settings of Quake Live's renderer (r_bloom*), in UE terms by AQLPawn::ApplyCameraPostProcess.
struct FQLBloom
{
	float Threshold = 0.25f;
	float Size = 1.f;          // 1 = Quake Live's default glow size
	int32 Passes = 1;
	float Saturation = 0.8f;
	float SceneIntensity = 1.f;
	float SceneSaturation = 1.f;
};

namespace QLCvars
{
	// Registers all cvars and loads the saved client settings. Called once at module startup.
	void Register();

	// Current movement settings, read from the cvars (cheap; call once per frame).
	void ReadMoveSettings(QMove::MoveSettings& Out);
	void ReadWeaponSettings(QMove::WeaponSettings& Out);
	FQLRules GetRules();
	bool DrawGun();
	// cg_drawGun: 0 hidden, 1 normal, 2 still, 3 transparent
	int32 DrawGunMode();
	QMove::Preset GetPreset();

	// Quake Live client effects and feedback
	int32 LightningStyle();        // cg_lightningStyle 1..6 (6 = Thin Shaft 2, own)
	int32 EnemyLightningStyle();   // cg_enemyLightningStyle 1..6 (0 = cg_lightningStyle)
	bool LightningImpact();
	int32 RailStyle();             // 1 beam, 2 beam + spiral
	float RailTrailSeconds();
	bool MuzzleFlash();
	bool ProjectileTrails();       // !cg_noProjectileTrail
	float SmokeRadiusRL();
	float SmokeRadiusGL();
	bool Marks();
	float MarkSeconds();
	bool Blood();
	bool Gibs();
	// cg_gibStyle 0..2: Quake Live, the gibs DLC, the gibs DLC with more blood
	int32 GibStyle();
	// cg_pixelWeapons: GRIDFALL's cube weapons instead of Quake Live's models
	bool PixelWeapons();
	FString ScreenDamage();
	float ScreenDamageAlpha();     // 0..1
	FString ScreenDamageSelf();
	FString ScreenDamageTeam();
	float ScreenDamageAlphaTeam();
	float DamageFlash();           // full screen flash opacity, 0 = off
	FString DamageFlashColor();
	bool DamageIndicator();
	int32 HitBeep();
	int32 KillBeep();
	float KillBeepVolume();
	float AnnouncerVolume();
	int32 WeaponBar();             // 0 off, 1 left, 2 right, 3 centered, 4 classic
	bool DrawFullWeaponBar();
	int32 ItemFx();                // bits: 1 bob, 2 rotate, 4 grow on respawn
	FVector GunOffset();           // cg_gunX / Y / Z in UE axes (Quake units)
	bool Backflips();
	bool DropPowerups();           // g_dropPowerups
	bool MegaRespawnAfterBonus();  // g_megaRespawnAfterBonus
	int32 MercyLimit();            // team modes: lead that ends the match (0 = off)
	int32 FlagReturnTime();        // g_flagReturnTime: CTF, seconds until a dropped flag returns
	// more Quake Live client settings (pass 12)
	FString ForceTeamColorModel(bool bRed); // cg_forceRedTeamModel / cg_forceBlueTeamModel
	float CrosshairTeamHealth();   // cg_drawCrosshairTeamHealth (size; 0 = off)
	bool ForceDrawCrosshair();
	int32 TimeNudge();             // cl_timeNudge (ms)
	bool HDWeaponTextures();       // r_hdWeaponTextures
	bool HDTextures();             // r_hdTextures (on map load)
	int32 UE5Graphics();
	float UE5Specular();           // r_ue5Specular
	bool LumenSun();               // r_lumenSun: a sun from the sky, Lumen (maps with a sky)
	bool LumenRayTracing();        // r_lumenRayTracing: hardware ray traced Lumen when the card can
	float LumenSunIntensity();     // r_lumenSunIntensity (lux)
	float LumenBaked();            // r_lumenBaked: share of the baked light kept as fill           // r_ue5Graphics 0 / 1 (on map load)
	int32 HDTextureSize();         // r_hdTextureSize
	float HDRelief();              // r_hdRelief
	bool HDShadows();              // r_hdShadows
	// r_realism (own, optional): the realistic bodycam look; turns on r_ue5Graphics and r_lumenSun's sun, draws
	// cg_drawGun 3 as 1 (a mirror-like gun cannot be see-through)
	bool Realism();
	float RealismMotionBlur();     // 0..1
	bool RealismDOF();
	float RealismGrain();          // 0..1
	float RealismLens();           // 0..1: lens bulge, color fringes, vignette, flares
	bool RealismGodrays();         // sun shafts + volumetric fog, painted beams hidden (on map load)
	float RealismShake();          // 0..1: body camera movement (picture only)
	// Quake Live team displays and spawn weapon (pass 12)
	FVector2D TeammatePOIWidth();  // min, max
	float DrawHitFriendSeconds();
	float DrawDeadFriendSeconds();
	bool DrawTeamOverlay();
	int32 TeamOverlayStyle();      // cg_teamOverlayStyle
	bool ChatBeep();               // cg_chatbeep
	bool TeamChatBeep();           // cg_teamChatBeep
	float ChatTime();              // cg_chatTime
	int32 ChatLines();             // cg_chatLines
	bool AllowVote();              // g_allowVote
	float VoteTime();              // g_voteTime
	float VoteDelay();             // g_voteDelay
	FString MapRotation();         // sv_mapRotation
	FString MapPoolFile();         // sv_mapPoolFile
	FQLLagometer Lagometer();      // cg_lagometer, cg_lagometerX/Y/Scale/Opacity
	FVector4 TeamOverlay();        // X, Y, size, opacity
	bool SelfOnTeamOverlay();
	uint8 PreferredStartingWeapon(uint32 OwnedWeapons); // 0 = none of them owned
	// Quake Live announcer, timer, input and marker settings (pass 12)
	int32 Announcer();             // cg_announcer 0-3
	bool AnnouncerRewardsVO();
	bool AnnouncerLeadsVO();
	bool AnnouncerTiesVO();
	bool AnnouncerLastStandingVO();
	bool LevelTimerCountsDown();   // cg_levelTimerDirection
	bool DrawInputCmds();
	FVector InputCmdsPlace();      // X, Y (640x480), size
	int32 PowerupPOIs();           // 0 off, 1 in sight, 2 through walls (0 with cg_drawSprites 0)
	FVector2D POIWidth();          // min, max
	bool DrawSprites();
	bool DrawSpriteSelf();
	FLinearColor GrenadeColor(int32 Whose); // 0 own, 1 teammate, 2 enemy
	int32 ForceWeaponColor(bool bTeammate);
	bool MouseFilter();            // m_filter
	bool Run();                    // cl_run
	// Quake Live effect and sound settings (pass 12)
	bool Shadows();                // cg_shadows
	float BrassSeconds();          // cg_brassTime
	bool SmokeSG();                // cg_smoke_SG
	float SmokeRadiusHaste();
	float SmokeRadiusFlight();
	float SmokeRadiusDust();
	float SmokeGrowthRL();
	float SmokeGrowthGL();
	bool BubbleTrail();
	bool AmbientSounds();          // s_ambient
	// Quake Live HUD and weapon switch settings (pass 12)
	FVector2D CrosshairOffset();   // cg_crosshairX / Y (640x480 pixels)
	bool CrosshairHealth();
	bool CrosshairPulse();
	float CrosshairNameOpacity(bool bTeammate); // cg_drawCrosshairNames, cg_enemy / teammateCrosshairNames (+Opacity); 0 = none
	bool TeammateNames();
	bool DamagePlum(const TCHAR* WeaponName); // cg_damagePlum contains it ("rl", "rg" ...)
	int32 DamagePlumColorStyle();
	bool ScorePlums();
	bool DrawAttacker();
	bool DrawItemPickups();
	bool DrawRewards();
	bool DrawFragMessages();
	bool DrawStatus();
	bool AutoSwitch();
	bool SwitchOnEmpty();
	bool SwitchToEmpty();
	bool ZoomOutOnDeath();
	// Quake Live renderer settings (pass 12)
	bool VertexLight();            // r_vertexLight (on map load)
	bool SmoothModels();           // r_lodBias -3: smoother player and weapon models (QLMd3Smooth)
	bool Fullbright();             // r_fullbright (offline / sv_cheats, on map load)
	float Intensity();             // r_intensity (on map load)
	int32 MapOverBrightCap();      // r_mapOverBrightCap (on map load)
	bool PostProcess();            // r_enablePostProcess
	bool ColorCorrect();           // r_enableColorCorrect
	FQLBloom Bloom();              // r_bloomBrightThreshold, r_bloomBlurRadius / Scale / Falloff, r_bloomPasses, r_bloomSaturation, r_bloomScene*
	float SceneIntensity();        // r_sceneIntensity
	float SceneSaturation();       // r_sceneSaturation
	bool Vignette();               // cg_vignette
	bool TeleporterFlash();        // r_teleporterFlash
	float RailWidth();             // r_railWidth
	float RailCoreWidth();         // r_railCoreWidth
	float RailSegmentLength();     // r_railSegmentLength
	// quakehaus config guide cvars (pass 12)
	float Bob();                   // cg_bob
	FVector3f ViewBob();           // cg_bobup, cg_bobpitch, cg_bobroll
	float PlayerLean();            // cg_playerLean
	bool WaterWarp();              // cg_waterWarp
	bool DrawFriend();             // cg_drawFriend
	bool SimpleItems();            // cg_simpleItems
	float SimpleItemsRadius();
	bool SimpleItemsBob();
	float SimpleItemsHeightOffset();
	bool ComBlood();               // com_blood
	bool ImpactSparks();           // cg_impactSparks (and a lifetime above 0)
	float ImpactSparksLifetime();  // seconds
	float ImpactSparksSize();
	float ImpactSparksVelocity();
	bool BuzzerSound();            // cg_buzzerSound
	bool PlayTeamVO();             // cg_playTeamVO
	int32 DrawAmmoWarning();       // cg_drawAmmoWarning 0-2
	float LowAmmoPercentile();     // 0-1
	int32 LowAmmoSound();          // 0 off, 1 hiss, 2 click
	int32 LowAmmoWeaponBar();      // cg_lowAmmoWeaponBarWarning 0-2
	bool DeadBodyDarken();
	FLinearColor DeadBodyColor();
	bool TrueShotgun();
	int32 PlasmaStyle();           // 1-2
	float TrueLightning();         // 0-1
	float LightningImpactCap();
	bool PredictLocalRailShots();
	int32 Color1();                // rail core, 1-26
	int32 Color2();                // rail spiral, 1-26
	FLinearColor ColorBar(int32 Index); // Quake Live's 26 colors
	QMove::HitShape GetHitShape(); // g_hitboxes: the players' hit volumes for shots
	int32 ShowHitboxes();          // cg_showHitboxes
	int32 CaptureLimit();          // capturelimit: CTF, captures to win (0 = off)              // cg_backflips: jump-back animation of player models
	// no footstep sounds: dmflags 32 (Quake Live: PQL Clan Arena dmflags 60) or the PQL preset
	bool NoFootsteps();
	float GunAlpha();              // cg_gunAlpha: opacity of the cg_drawGun 3 weapon
	bool DrawOwnLegs();            // cg_drawOwnLegs: own legs in first person
	bool MapChunks();              // r_mapChunks: the map in pieces with cached draw commands (next map load)
	bool GunNoClip();              // cg_gunNoClip: the own gun as a first person part (never in walls)
	bool OwnHitEffects();          // cg_ownHitEffects: hit effects on yourself in your own view
	int32 BeamOrigin();            // cg_beamOrigin: 0 muzzle, 1 muzzle without cg_gun offsets, 2 below the crosshair
	// third person: cg_thirdPerson, cg_thirdPersonRange / Height (u), cg_thirdPersonAngle (degrees)
	bool ThirdPerson();
	float ThirdPersonRange();
	float ThirdPersonAngle();
	float ThirdPersonHeight();
	// "model": the own player model (third person), "sarge" if empty
	FString OwnModel();
	float AmbientScale();          // r_ambientScale (0..255 light units added to models)
	// A Quake Live color cvar value: "0" / empty = off, 1-7 Quake color codes, 0xRRGGBB(AA).
	FLinearColor ParseColor(const FString& Value, bool& bOff);

	// sensitivity with Quake Live's mouse acceleration for this mouse speed (counts per ms)
	float MouseSensitivity(double CountsPerMs);
	float ZoomFov();
	bool ZoomToggle();
	float ZoomSensitivity();
	bool ZoomScaling();
	int32 DrawCrosshair();         // 0 off, 1-29
	float CrosshairSize();         // virtual pixels (480 lines)
	int32 CrosshairColor();        // 1-26
	float CrosshairBrightness();
	int32 CrosshairHitStyle();
	int32 CrosshairHitColor();
	float CrosshairHitSeconds();
	bool Draw2D();
	// cg_weaponConfig_<weapon> (0 = cg_weaponConfig)
	FString WeaponConfig(uint8 Weapon);
	bool FastSky();
	FLinearColor FastSkyColor();
	bool DynamicLight();
	int32 Picmip();
	int32 TextureMode();           // 0 nearest, 1 bilinear, 2 trilinear
	// r_customWidth / r_customHeight / r_fullscreen / r_swapInterval -> the screen (when they changed)
	void ApplyVideoMode();

	// Client settings
	float Sensitivity();
	float MYaw();
	float MPitch();
	float Fov();
	bool AutoHop();
	int32 ViewMode();
	bool DrawSpeed();
	bool DrawFps();
	bool DebugMove();
	bool DrawLatency();
	float Exposure();
	// optional picture (r_quality): glow, color saturation and contrast for the camera's post process
	float BloomIntensity();
	int32 Anisotropy();
	int32 DynamicLightMode();      // r_dynamicLight 0 / 1 / 2 (2 = also on the map walls)
	float DynamicLightScale();            // r_anisotropy (0 = trilinear as before)
	float Saturation();
	float Contrast();
	bool LandDip();
	float KickScale();
	bool NetGraph();

	// Server
	int32 MaxPing();
	float RailLowHealthDamage(); // g_railLowHealthDamage: the rail's damage on a target with this much health or less
	float MaxCmdBufferMs();
	bool Cheats();
	// a value of the server (rules, limits, bots, sv_*), not one of the player's own saved settings: online only the server
	// admin changes it (AQLPlayerController::RouteServerSetting)
	bool IsServerSetting(const FString& Name);
	// Bots (pass 10): how many the server keeps in the game, and the skill of new ones (1-5)
	int32 BotCount();
	int32 BotSkill();
	bool BotDebug();

	// Server: log every hitscan shot (rewind, hits) for the network tests.
	bool LogShots();

	// Automated network tests: 0 off, 1 running circles, 2 rail shooter, 3 rocket jumper
	int32 TestInput();
	int32 TestWeapon();
	float TestDuration();
	int32 TestSpeedhack();
	// Test screenshots: "x_y_z_yaw_pitch|..." (empty = off)
	FString TestShots();
	float TestShotDelay();
	float TestShotTime();
	// Rocket jump test: commands between the shot and the jump
	int32 TestJumpDelay();
	bool TestReady();
	FString TestExec();            // cl_testExec
	bool TestFollow();
	float TestKillAt();
	float TestLogView();
	// pm_preset again: every pmove_* value back to the preset (factories start from it)
	void ReapplyPreset();
	// every pmove_* value from this preset, whatever pm_preset says (a PQL factory on a VQL setting)
	void ApplyPreset(QMove::Preset Preset);
	// cg_forceEnemyModel, "sarge" if empty
	FString EnemyModel(const FString& PlayerModel);
	// teammates' model (cg_forceTeamModel / cg_forceTeamSkin; no skin = the team color is added)
	FString TeamModel(const FString& PlayerModel);
	bool EnemySkinForced();
	// bright skins: cg_enemy* / cg_team* Upper / Lower / Head color (Part 0 legs, 1 upper body, 2 head); white = off
	FLinearColor BrightColor(bool bTeammate, int32 Part);
	int32 DummyMove();
	// Test: seconds of sound output to record (0 = off)
	float TestRecordAudio();

	// s_volume 0..1
	float Volume();

	// s_musicVolume 0..1 (main menu music)
	float MusicVolume();

	// g_gametype (Quake Live numbers, 0 = FFA)
	int32 GameType();
	// tdm, ca, ctf (g_gametype 3, 4, 5): players are on teams
	bool IsTeamGameType();

	// Quake game data and Quake maps
	FString BasePath();
	int32 MapOverBrightBits();
	int32 OverBrightBits();
}
