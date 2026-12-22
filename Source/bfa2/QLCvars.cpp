#include "QLCvars.h"
#include "QLMd3.h"
#include "QLQuakeSounds.h"
#include "QLQuakeAssets.h"

#include "HAL/IConsoleManager.h"
#include "AudioDevice.h"
#include "Engine/Engine.h"
#include "Misc/App.h"
#include "GameFramework/GameUserSettings.h"
#include "Misc/ConfigCacheIni.h"
#include "QLConfig.h"
#include "QLCore.h"
#include "QLOptions.h"
#include "QRules.h"

namespace
{
	TAutoConsoleVariable<FString> CVarPreset(TEXT("pm_preset"), TEXT("VQL"),
		TEXT("Movement preset: VQL (Quake Live, default) or PQL (Quake Live promode). Sets all pmove_* values."));

	TAutoConsoleVariable<float> CVarSensitivity(TEXT("sensitivity"), 5.f, TEXT("Mouse sensitivity (Quake scale: degrees per count = m_yaw x sensitivity)."));
	TAutoConsoleVariable<float> CVarMYaw(TEXT("m_yaw"), 0.022f, TEXT("Degrees per mouse count and sensitivity (horizontal)."));
	TAutoConsoleVariable<float> CVarMPitch(TEXT("m_pitch"), 0.022f, TEXT("Degrees per mouse count and sensitivity (vertical, negative = inverted)."));
	TAutoConsoleVariable<float> CVarFov(TEXT("cg_fov"), 100.f, TEXT("Horizontal field of view at 4:3 (Quake convention), widened for wider screens. 80..130."));
	TAutoConsoleVariable<int32> CVarAutoHop(TEXT("cg_autohop"), 1, TEXT("1 = holding jump hops again on landing (if the server allows pmove_AutoHop)."));
	TAutoConsoleVariable<int32> CVarViewMode(TEXT("cl_viewMode"), 0,
		TEXT("0 = partial-tick prediction for the own view (default, no delay). 1 = interpolate the last two ticks (smoother, up to one tick delay)."));
	TAutoConsoleVariable<int32> CVarMaxFps(TEXT("com_maxfps"), 0, TEXT("Frame rate cap. 0 = unlimited (default)."));
	TAutoConsoleVariable<FString> CVarHostMap(TEXT("ui_hostMap"), TEXT("eyetoeye"), TEXT("Start Server: the map of the last server started."));
	TAutoConsoleVariable<FString> CVarHostFactory(TEXT("ui_hostFactory"), TEXT("pqlvamp"), TEXT("Start Server: the game mode (factory id) of the last server started."));
	TAutoConsoleVariable<int32> CVarDrawSpeed(TEXT("cg_drawSpeed"), 0, TEXT("Show the horizontal speed (u/s)."));
	TAutoConsoleVariable<int32> CVarSpeedometer(TEXT("cg_speedometer"), 0, TEXT("Quake Live's name: > 0 shows the speed like cg_drawSpeed."));
	TAutoConsoleVariable<int32> CVarLagometer(TEXT("cg_lagometer"), 0, TEXT("Lagometer: 0 off, 1 Quake Live graph, 2 graph + ping and loss, 3 big graph + all net values, 4 one line of text."));
	TAutoConsoleVariable<float> CVarLagometerX(TEXT("cg_lagometerX"), -1.f, TEXT("Lagometer position from the left (640x480 like the HUD; negative = bottom right)."));
	TAutoConsoleVariable<float> CVarLagometerY(TEXT("cg_lagometerY"), -1.f, TEXT("Lagometer position from the top (640x480; negative = bottom right)."));
	TAutoConsoleVariable<float> CVarLagometerScale(TEXT("cg_lagometerScale"), 1.f, TEXT("Lagometer size (1 = Quake Live's 48 x 48)."));
	TAutoConsoleVariable<float> CVarLagometerOpacity(TEXT("cg_lagometerOpacity"), 0.5f, TEXT("Opacity of the lagometer's background."));
	TAutoConsoleVariable<int32> CVarChatBeep(TEXT("cg_chatbeep"), 1, TEXT("1 = a beep for every chat message (Quake Live)."));
	TAutoConsoleVariable<int32> CVarTeamChatBeep(TEXT("cg_teamChatBeep"), 1, TEXT("1 = a beep for every team chat message (Quake Live)."));
	TAutoConsoleVariable<float> CVarChatTime(TEXT("cg_chatTime"), 8.f, TEXT("Seconds a chat line stays on the screen."));
	TAutoConsoleVariable<int32> CVarChatLines(TEXT("cg_chatLines"), 6, TEXT("How many chat lines are shown at most."));
	TAutoConsoleVariable<int32> CVarAllowVote(TEXT("g_allowVote"), 1, TEXT("1 = players may call votes (callvote map / kick / fraglimit / timelimit / map_restart / nextmap)."));
	TAutoConsoleVariable<float> CVarVoteTime(TEXT("g_voteTime"), 30.f, TEXT("Seconds a vote runs."));
	TAutoConsoleVariable<float> CVarVoteDelay(TEXT("g_voteDelay"), 10.f, TEXT("Seconds after a vote until the next one may be called."));
	TAutoConsoleVariable<FString> CVarMapRotation(TEXT("sv_mapRotation"), TEXT(""), TEXT("Map rotation after each match: \"campgrounds bloodrun|duel toxicity\" (map or map|factory). Empty = sv_mapPoolFile."));
	TAutoConsoleVariable<FString> CVarMapPoolFile(TEXT("sv_mapPoolFile"), TEXT("mappool.txt"), TEXT("Quake Live map pool file in the config folder (lines map|factory, # comments): played in order after each match."));
	TAutoConsoleVariable<int32> CVarDrawDebug(TEXT("cg_drawDebug"), 0, TEXT("Info overlay top left: 1 = movement (tick, position, speed, ground, timers, last jump) and performance (fps, frame times), 2 = also the network values."));
	TAutoConsoleVariable<int32> CVarDrawFps(TEXT("cg_drawFPS"), 0, TEXT("Show the frame rate."));
	TAutoConsoleVariable<int32> CVarDebugMove(TEXT("cg_debugMove"), 0, TEXT("Movement debug overlay (preset, flags, timers, jump bonus parts, trace normal)."));
	TAutoConsoleVariable<int32> CVarDrawLatency(TEXT("cg_drawLatency"), 0, TEXT("Latency overlay (fps, frame time, ticks per frame, thread timings)."));
	TAutoConsoleVariable<float> CVarExposure(TEXT("r_exposure"), 3.f, TEXT("Fixed exposure in EV100 (auto exposure is off). Lower = brighter."));
	TAutoConsoleVariable<int32> CVarLandDip(TEXT("cg_landDip"), 0, TEXT("1 = small view dip on hard landings. 0 = off (default, smooth bunnyhopping)."));
	TAutoConsoleVariable<float> CVarKickScale(TEXT("cg_kickScale"), 1.f, TEXT("View kick when you take damage (visual only, the aim is never moved). 0 = off."));
	TAutoConsoleVariable<int32> CVarNetGraph(TEXT("cl_netgraph"), 0, TEXT("Net graph: ping, jitter, loss, server tick rate, acknowledgements, prediction corrections."));

	TAutoConsoleVariable<int32> CVarMaxPing(TEXT("sv_maxPing"), 250, TEXT("Players with an average ping at or above this (ms, 10 samples) are moved to spectators. 0 = off."));
	TAutoConsoleVariable<float> CVarMaxCmdBuffer(TEXT("sv_maxCmdBufferMs"), 100.f,
		TEXT("Command time a client may have buffered (jitter absorption). A client can never run faster than real time."));
	TAutoConsoleVariable<int32> CVarCheats(TEXT("sv_cheats"), 0, TEXT("Allows noclip, setviewpos and testselfrocket for everyone (offline and the host may always)."));

	// game rules (sections 15, 16, 19, 20); factories override them later
	TAutoConsoleVariable<int32> CVarDmFlags(TEXT("dmflags"), 0, TEXT("4 no self damage to health, 8 no falling damage, 16 no self damage to armor, 32 no footsteps."));
	TAutoConsoleVariable<int32> CVarFriendlyFire(TEXT("g_friendlyFire"), 0, TEXT("1 = teammates can damage each other."));
	TAutoConsoleVariable<int32> CVarStartingHealth(TEXT("g_startingHealth"), 100, TEXT("Maximum health (overheal cap = 2x)."));
	TAutoConsoleVariable<int32> CVarStartingHealthBonus(TEXT("g_startingHealthBonus"), 25, TEXT("Extra health at spawn that ticks down."));
	TAutoConsoleVariable<int32> CVarStartingArmor(TEXT("g_startingArmor"), 0, TEXT("Armor at spawn."));
	TAutoConsoleVariable<int32> CVarStartingWeapons(TEXT("g_startingWeapons"), 3, TEXT("Weapons at spawn (bits: 1 gauntlet, 2 mg, 4 sg, 8 gl, 16 rl, 32 lg, 64 rg, 128 pg)."));
	TAutoConsoleVariable<int32> CVarAmmoMg(TEXT("g_startingAmmo_mg"), 100, TEXT("Starting machinegun ammo (-1 = infinite)."));
	TAutoConsoleVariable<int32> CVarAmmoSg(TEXT("g_startingAmmo_sg"), 10, TEXT("Starting shotgun ammo (-1 = infinite)."));
	TAutoConsoleVariable<int32> CVarAmmoGl(TEXT("g_startingAmmo_gl"), 10, TEXT("Starting grenades (-1 = infinite)."));
	TAutoConsoleVariable<int32> CVarAmmoRl(TEXT("g_startingAmmo_rl"), 10, TEXT("Starting rockets (-1 = infinite)."));
	TAutoConsoleVariable<int32> CVarAmmoLg(TEXT("g_startingAmmo_lg"), 100, TEXT("Starting lightning ammo (-1 = infinite)."));
	TAutoConsoleVariable<int32> CVarAmmoRg(TEXT("g_startingAmmo_rg"), 10, TEXT("Starting slugs (-1 = infinite)."));
	TAutoConsoleVariable<int32> CVarAmmoPg(TEXT("g_startingAmmo_pg"), 50, TEXT("Starting cells (-1 = infinite)."));
	TAutoConsoleVariable<int32> CVarInfiniteAmmo(TEXT("g_infiniteAmmo"), 0, TEXT("1 = every weapon has infinite ammo."));
	TAutoConsoleVariable<float> CVarVampiric(TEXT("g_vampiricDamage"), 0.f, TEXT("Share of dealt damage the attacker gets back as health (0.75 in the user factories)."));
	// user 23.11.: "in Quake Live macht die Rail 100 dmg, wenn der Gegner 100 oder weniger HP hat, und so will ich das auch"
	// (built as the user describes it; a server rule only, the clients never compute damage)
	TAutoConsoleVariable<float> CVarRailLowHealthDamage(TEXT("g_railLowHealthDamage"), 100.f,
		TEXT("Railgun: a target with this much health or less takes this much damage instead of g_damage_rg (Quake Live: 100 at 100 health or less, else 80). The knockback stays that of g_damage_rg. 0 = off."));
	TAutoConsoleVariable<int32> CVarMegaAfterBonus(TEXT("g_megaRespawnAfterBonus"), 1,
		TEXT("1 = the mega health's respawn timer starts only when its taker is back at the maximum health (or dead), like Quake Live; 0 = right away."));
	TAutoConsoleVariable<int32> CVarDropPowerups(TEXT("g_dropPowerups"), 1, TEXT("1 = a dying player drops the powerups with the time left (Quake III; not in TDM)."));
	TAutoConsoleVariable<int32> CVarAllowKill(TEXT("g_allowKill"), 1, TEXT("1 = the kill command (suicide) is allowed."));
	TAutoConsoleVariable<int32> CVarMaxRewind(TEXT("sv_maxRewind"), 100, TEXT("Lag compensation limit for hitscan (ms). Above it the shooter has to lead."));
	TAutoConsoleVariable<int32> CVarSpawnWeapons(TEXT("g_spawnItemWeapons"), 1, TEXT("0 = weapon items never spawn."));
	TAutoConsoleVariable<int32> CVarSpawnHealth(TEXT("g_spawnItemHealth"), 1, TEXT("0 = health items never spawn."));
	TAutoConsoleVariable<int32> CVarSpawnArmor(TEXT("g_spawnItemArmor"), 1, TEXT("0 = armor items never spawn."));
	TAutoConsoleVariable<int32> CVarSpawnAmmo(TEXT("g_spawnItemAmmo"), 1, TEXT("0 = ammo items never spawn."));
	TAutoConsoleVariable<int32> CVarSpawnPowerups(TEXT("g_spawnItemPowerups"), 1, TEXT("0 = powerups and holdable items never spawn."));
	TAutoConsoleVariable<int32> CVarFragLimit(TEXT("fraglimit"), 50, TEXT("FFA: the match ends when a player reaches this many frags (0 = no limit)."));
	TAutoConsoleVariable<int32> CVarTimeLimit(TEXT("timelimit"), 15, TEXT("Match length in minutes (0 = no limit)."));
	TAutoConsoleVariable<int32> CVarOvertime(TEXT("g_overtime"), 0,
		TEXT("Tie for the lead at the timelimit: 1 = 2-minute overtime periods until it is broken, 0 = sudden death (the next frag wins)."));
	TAutoConsoleVariable<int32> CVarDoWarmup(TEXT("g_doWarmup"), 1, TEXT("1 = warmup until enough players are ready (readyup, F3); 0 = the match starts right away."));
	TAutoConsoleVariable<float> CVarWarmupReady(TEXT("sv_warmupReadyPercentage"), 0.51f, TEXT("Share of the players that must be ready to start the countdown."));
	TAutoConsoleVariable<float> CVarCountdown(TEXT("g_warmup"), 10.f, TEXT("Seconds of the countdown before the match (\"Prepare to fight\", 3, 2, 1, FIGHT)."));
	// round and team modes (passes 8, 11): the factories set them; Battle Royale (section 3) reads br_*
	TAutoConsoleVariable<int32> CVarTeamSize(TEXT("teamsize"), 0, TEXT("Players per team (team modes) / active players (Battle Royale); 0 = no limit."));
	TAutoConsoleVariable<int32> CVarRoundLimit(TEXT("roundlimit"), 10, TEXT("Round modes: rounds to win the match."));
	TAutoConsoleVariable<int32> CVarRoundTimeLimit(TEXT("roundtimelimit"), 180, TEXT("Round modes: seconds per round."));
	TAutoConsoleVariable<int32> CVarRoundWarmupDelay(TEXT("g_roundWarmupDelay"), 10000,
		TEXT("Clan Arena: countdown before each round in ms, the players stand frozen (Quake Live 10000)."));
	TAutoConsoleVariable<FString> CVarHostname(TEXT("sv_hostname"), TEXT("ARENA Server"), TEXT("The server's name (status, scoreboard)."));
	TAutoConsoleVariable<FString> CVarPlayerName(TEXT("name"), TEXT(""),
		TEXT("Your player name (Quake color codes like ^1 work). Applies at once, also on a server. Empty = the name the game picked."));
	TAutoConsoleVariable<int32> CVarMaxClients(TEXT("sv_maxclients"), 16, TEXT("Most players on the server (more are turned away)."));
	TAutoConsoleVariable<FString> CVarServerPassword(TEXT("g_password"), TEXT(""), TEXT("Server password (empty = open). Private servers stay in the browser with a lock."));
	TAutoConsoleVariable<FString> CVarClientPassword(TEXT("password"), TEXT(""), TEXT("The password sent when joining a server (like Quake Live)."));
	TAutoConsoleVariable<int32> CVarMenuMusic(TEXT("cg_menuMusic"), 1, TEXT("1 = music in the main menu (every .mp3 / .ogg / .wav in baseq3/music, one after the other), 0 = quiet."));
	TAutoConsoleVariable<int32> CVarHDWeaponTextures(TEXT("r_hdWeaponTextures"), 1,
		TEXT("1 = Quake Live's weapon textures in 4x the resolution (baseq3/hd, made by Tools/CreateHDWeaponTextures.py), 0 = the originals."));
	TAutoConsoleVariable<int32> CVarUE5Graphics(TEXT("r_ue5Graphics"), 0,
		TEXT("1 = UE5 graphics: every plain map surface lit with relief and gloss made from its Quake texture, reflections, glowing surfaces as lights; 0 = the Quake look. On map load (vid_restart)."));
	TAutoConsoleVariable<int32> CVarLumenSun(TEXT("r_lumenSun"), 0,
		TEXT("1 = on maps with a sky: a sun at a random point of the sky (always the same strength) lights the map for real - Lumen light and reflections, shadows; the baked Quake light only fills in. Turns on r_ue5Graphics. On map load; lumensun picks a new point."));
	TAutoConsoleVariable<int32> CVarLumenRayTracing(TEXT("r_lumenRayTracing"), 1,
		TEXT("r_lumenSun: 1 = with a ray tracing graphics card (RTX, RX 6000 and newer) Lumen traces the map in hardware (every map, best bounce light); 0 = without ray tracing (Lumen sees only what is on the screen). On map load."));
	TAutoConsoleVariable<float> CVarLumenSunIntensity(TEXT("r_lumenSunIntensity"), 8.f, TEXT("r_lumenSun: the sun's strength (lux), always the same."));
	TAutoConsoleVariable<float> CVarLumenBaked(TEXT("r_lumenBaked"), 0.35f, TEXT("r_lumenSun: how much of the baked Quake light stays as fill light (0 none, 1 all). On map load."));
	TAutoConsoleVariable<float> CVarUE5Specular(TEXT("r_ue5Specular"), 1.5f, TEXT("r_ue5Graphics: how strong the highlights on the surfaces are, 0-3. On map load."));
	TAutoConsoleVariable<int32> CVarHDTextures(TEXT("r_hdTextures"), 0,
		TEXT("1 = Quake maps with the HD texture packs of HD/hd_textures.txt (photo textures with relief and gloss; eyetoeye first). On map load."));
	TAutoConsoleVariable<int32> CVarHDTextureSize(TEXT("r_hdTextureSize"), 2048, TEXT("Largest size of the HD textures (2048, 1024 for less graphics memory). On map load."));
	TAutoConsoleVariable<int32> CVarHDShadows(TEXT("r_hdShadows"), 0, TEXT("1 = the HD lights of glowing surfaces cast shadows (costs frames). On map load."));
	TAutoConsoleVariable<float> CVarHDRelief(TEXT("r_hdRelief"), 1.f, TEXT("How deep the HD textures look (the normal maps' cavities in the map light), 0-2."));
	// r_realism (own, optional; user 25.11.: "es soll einfach mega realistisch aussehen", automatic on every map, nothing
	// made for single maps): a bodycam-like look built on the UE5 graphics and the Lumen sun
	TAutoConsoleVariable<int32> CVarRealism(TEXT("r_realism"), 0,
		TEXT("1 = realism mode (own, optional): every map lit for real (sun from the map's own sky shader, Lumen, shadows, light from lamps), surfaces with relief, gloss and reflections, godrays and light in the air, a mirror-like metal gun, and a bodycam camera (lens, auto exposure, motion blur, depth of field, film grain). 0 = off. Map parts on the next map load, the camera at once."));
	TAutoConsoleVariable<float> CVarRealismMotionBlur(TEXT("r_realismMotionBlur"), 0.5f,
		TEXT("r_realism: motion blur, 0 = off, 1 = strong (like a 30 fps camera)."));
	TAutoConsoleVariable<int32> CVarRealismDOF(TEXT("r_realismDOF"), 1,
		TEXT("r_realism: depth of field, 1 = what is under the crosshair is sharp, things far behind it get blurry (your gun stays sharp); 0 = off."));
	TAutoConsoleVariable<float> CVarRealismGrain(TEXT("r_realismGrain"), 0.4f, TEXT("r_realism: film grain, 0 = off, 1 = strong."));
	TAutoConsoleVariable<float> CVarRealismLens(TEXT("r_realismLens"), 0.5f,
		TEXT("r_realism: the bodycam lens, 0 = off, 1 = strong: wide-angle bulge, color fringes at the edges, dark corners, lens flares."));
	TAutoConsoleVariable<int32> CVarRealismGodrays(TEXT("r_realismGodrays"), 1,
		TEXT("r_realism: 1 = sun rays (godrays) and light in the air (volumetric fog: light beams through windows, lamp cones); the maps' painted light beams are hidden then. 0 = off. On the next map load."));
	TAutoConsoleVariable<float> CVarRealismShake(TEXT("r_realismShake"), 0.5f,
		TEXT("r_realism: the body camera moves with you (steps, breathing, landing), 0 = off, 1 = strong. Only the picture: the crosshair stays where your shots go."));
	TAutoConsoleVariable<int32> CVarTimeNudge(TEXT("cl_timeNudge"), 0, TEXT("ms the other players are drawn later (+, smoother) or earlier (-, extrapolated; -50..100). Hits stay right: the server rewinds to what you saw."));
	// more Quake Live client settings (pass 12)
	TAutoConsoleVariable<FString> CVarForceRedTeamModel(TEXT("cg_forceRedTeamModel"), TEXT(""), TEXT("Team modes: the model of every red player (empty = as usual)."));
	TAutoConsoleVariable<FString> CVarForceBlueTeamModel(TEXT("cg_forceBlueTeamModel"), TEXT(""), TEXT("Team modes: the model of every blue player (empty = as usual)."));
	TAutoConsoleVariable<int32> CVarCrosshairTeamHealth(TEXT("cg_drawCrosshairTeamHealth"), 1, TEXT("1 = a teammate's health and armor under his crosshair name."));
	TAutoConsoleVariable<float> CVarCrosshairTeamHealthSize(TEXT("cg_drawCrosshairTeamHealthSize"), 1.f, TEXT("Size of the teammate health under the crosshair."));
	TAutoConsoleVariable<int32> CVarForceDrawCrosshair(TEXT("cg_forceDrawCrosshair"), 0, TEXT("1 = the crosshair also while dead."));
	// Quake Live team displays and spawn weapon (pass 12)
	TAutoConsoleVariable<float> CVarTeammatePOIsMaxWidth(TEXT("cg_teammatePOIsMaxWidth"), 25.f, TEXT("Size of the team triangles near (640x480 pixels)."));
	TAutoConsoleVariable<float> CVarTeammatePOIsMinWidth(TEXT("cg_teammatePOIsMinWidth"), 5.f, TEXT("Size of the team triangles far away."));
	TAutoConsoleVariable<float> CVarDrawHitFriendTime(TEXT("cg_drawHitFriendTime"), 100.f, TEXT("A teammate's triangle turns into the hit icon for this many ms after he is hurt (0 = never)."));
	TAutoConsoleVariable<float> CVarDrawDeadFriendTime(TEXT("cg_drawDeadFriendTime"), 5000.f, TEXT("Where a teammate died stays marked this many ms (0 = not)."));
	TAutoConsoleVariable<int32> CVarDrawTeamOverlay(TEXT("cg_drawTeamOverlay"), 0, TEXT("Team modes: a list of your teammates with health, armor, weapon and powerups."));
	TAutoConsoleVariable<int32> CVarTeamOverlayStyle(TEXT("cg_teamOverlayStyle"), 0, TEXT("Team overlay: 0 Quake Live (name, location, health / armor, weapon, powerups), 1 compact (no location), 2 with health and armor bars."));
	TAutoConsoleVariable<float> CVarTeamOverlayOpacity(TEXT("cg_drawTeamOverlayOpacity"), 0.75f, TEXT("Opacity of the team overlay's background."));
	TAutoConsoleVariable<float> CVarTeamOverlaySize(TEXT("cg_drawTeamOverlaySize"), 0.16f, TEXT("Text size of the team overlay (Quake Live 0.16)."));
	TAutoConsoleVariable<float> CVarTeamOverlayX(TEXT("cg_drawTeamOverlayX"), 0.f, TEXT("Team overlay position from the left (640x480 pixels; 0 = the top right corner)."));
	TAutoConsoleVariable<float> CVarTeamOverlayY(TEXT("cg_drawTeamOverlayY"), 0.f, TEXT("Team overlay position from the top (640x480 pixels)."));
	TAutoConsoleVariable<int32> CVarSelfOnTeamOverlay(TEXT("cg_selfOnTeamOverlay"), 0, TEXT("1 = you are on the team overlay too."));
	TAutoConsoleVariable<FString> CVarPreferredStartingWeapons(TEXT("cg_preferredStartingWeapons"), TEXT(""),
		TEXT("Weapons to have in the hand after spawning, first owned one wins (e.g. \"rl rg lg\"; g mg sg gl rl lg rg pg)."));
	// Quake Live announcer, timer, input and powerup marker settings (pass 12)
	TAutoConsoleVariable<int32> CVarAnnouncer(TEXT("cg_announcer"), 1, TEXT("Announcer voice: 0 off, 1 the normal one, 2 the female one, 3 the evil one (sound/vo, vo_female, vo_evil)."));
	TAutoConsoleVariable<int32> CVarAnnouncerRewardsVO(TEXT("cg_announcerRewardsVO"), 1, TEXT("1 = the announcer says the medals (Excellent, Impressive ...)."));
	TAutoConsoleVariable<int32> CVarAnnouncerLeadsVO(TEXT("cg_announcerLeadsVO"), 1, TEXT("1 = \"You have taken / lost the lead\"."));
	TAutoConsoleVariable<int32> CVarAnnouncerTiesVO(TEXT("cg_announcerTiesVO"), 1, TEXT("1 = \"You are tied for the lead\" and \"Teams are tied\"."));
	TAutoConsoleVariable<int32> CVarAnnouncerLastStandingVO(TEXT("cg_announcerLastStandingVO"), 1, TEXT("1 = the last-standing lines of the round modes."));
	TAutoConsoleVariable<int32> CVarLevelTimerDirection(TEXT("cg_levelTimerDirection"), 1, TEXT("Match clock: 1 counts down to the time limit, 0 counts the time played up."));
	TAutoConsoleVariable<int32> CVarDrawInputCmds(TEXT("cg_drawInputCmds"), 0, TEXT("1 = shows the movement keys, jump, crouch and attack you press (for videos and practice)."));
	TAutoConsoleVariable<float> CVarDrawInputCmdsSize(TEXT("cg_drawInputCmdsSize"), 24.f, TEXT("Size of the cg_drawInputCmds keys (640x480 pixels)."));
	TAutoConsoleVariable<float> CVarDrawInputCmdsX(TEXT("cg_drawInputCmdsX"), 320.f, TEXT("Center of the cg_drawInputCmds keys, 0-640."));
	TAutoConsoleVariable<float> CVarDrawInputCmdsY(TEXT("cg_drawInputCmdsY"), 240.f, TEXT("Center of the cg_drawInputCmds keys, 0-480."));
	TAutoConsoleVariable<int32> CVarPowerupPOIs(TEXT("cg_powerupPOIs"), 1, TEXT("Powerup carriers get the powerup's icon over their head: 0 off, 1 when in sight, 2 also through walls."));
	TAutoConsoleVariable<float> CVarPOIMaxWidth(TEXT("cg_poiMaxWidth"), 32.f, TEXT("Largest size of the icons over players (640x480 pixels, near)."));
	TAutoConsoleVariable<float> CVarPOIMinWidth(TEXT("cg_poiMinWidth"), 16.f, TEXT("Smallest size of the icons over players (far away)."));
	TAutoConsoleVariable<int32> CVarDrawSprites(TEXT("cg_drawSprites"), 1, TEXT("0 = no icons over players at all (powerups, team triangles)."));
	TAutoConsoleVariable<int32> CVarDrawSpriteSelf(TEXT("cg_drawSpriteSelf"), 0, TEXT("1 = in third person also the icons over yourself."));
	TAutoConsoleVariable<FString> CVarGrenadeEnemyColor(TEXT("cg_grenadeEnemyColor"), TEXT("0xFFFFFFFF"), TEXT("Color of the enemies' grenades (0xRRGGBBAA, white = normal)."));
	TAutoConsoleVariable<FString> CVarGrenadeTeamColor(TEXT("cg_grenadeTeamColor"), TEXT("0xFFFFFFFF"), TEXT("Color of the teammates' grenades."));
	TAutoConsoleVariable<FString> CVarWeaponColorGrenade(TEXT("cg_weaponColor_grenade"), TEXT("0xFFFFFFFF"), TEXT("Color of your own grenades."));
	TAutoConsoleVariable<int32> CVarForceEnemyWeaponColor(TEXT("cg_forceEnemyWeaponColor"), 0, TEXT("Enemy rail trails: 0 in their color1 / color2, 1 or 2 in the enemy bright colors (cg_enemyUpperColor / LowerColor)."));
	TAutoConsoleVariable<int32> CVarForceTeamWeaponColor(TEXT("cg_forceTeamWeaponColor"), 0, TEXT("Teammates' rail trails: 0 in their colors, 1 in the team bright colors (cg_teamUpperColor / LowerColor)."));
	TAutoConsoleVariable<int32> CVarMouseFilter(TEXT("m_filter"), 0, TEXT("1 = the mouse is averaged over two frames (smoother, a little later)."));
	TAutoConsoleVariable<int32> CVarRun(TEXT("cl_run"), 1, TEXT("1 = always run (+speed / +walk walks), 0 = always walk (+speed runs)."));
	// Quake Live effect and sound settings (pass 12, from the player's QL configs)
	TAutoConsoleVariable<int32> CVarShadows(TEXT("cg_shadows"), 1, TEXT("1 = a dark blob under each player (Quake III's shadow mark), 0 = none."));
	TAutoConsoleVariable<int32> CVarBrassTime(TEXT("cg_brassTime"), 2500, TEXT("How long the machinegun and shotgun shells lie on the floor (ms, 0 = no shells)."));
	TAutoConsoleVariable<int32> CVarSmokeSG(TEXT("cg_smoke_SG"), 1, TEXT("1 = a puff of smoke at the shotgun's muzzle."));
	TAutoConsoleVariable<float> CVarSmokeRadiusHaste(TEXT("cg_smokeRadius_haste"), 8.f, TEXT("Size of the smoke puffs behind a player with haste (0 = none)."));
	TAutoConsoleVariable<float> CVarSmokeRadiusFlight(TEXT("cg_smokeRadius_flight"), 8.f, TEXT("Size of the smoke puffs under a flying player (0 = none)."));
	TAutoConsoleVariable<float> CVarSmokeRadiusDust(TEXT("cg_smokeRadius_dust"), 8.f, TEXT("Size of the dust puffs when a player lands hard (0 = none)."));
	TAutoConsoleVariable<float> CVarSmokeRadiusNG(TEXT("cg_smokeRadius_NG"), 0.f, TEXT("Nailgun smoke (Quake Live; this game has no nailgun)."));
	TAutoConsoleVariable<float> CVarSmokeGrowthRL(TEXT("cg_smokeGrowth_RL"), 1.f, TEXT("How much the rocket smoke trail puffs grow (1 = normal, 0 = they keep their size)."));
	TAutoConsoleVariable<float> CVarSmokeGrowthGL(TEXT("cg_smokeGrowth_GL"), 1.f, TEXT("How much the grenade smoke trail puffs grow (1 = normal, 0 = they keep their size)."));
	TAutoConsoleVariable<int32> CVarBubbleTrail(TEXT("cg_bubbleTrail"), 1, TEXT("1 = rockets, grenades and plasma leave bubbles under water."));
	TAutoConsoleVariable<int32> CVarAmbient(TEXT("s_ambient"), 0, TEXT("1 = the maps' ambient sounds (water, wind, fire, machines). Default off since 20.11. (players asked for it)."));
	// Quake Live HUD and weapon switch settings (pass 12, from the player's QL configs)
	TAutoConsoleVariable<float> CVarCrosshairX(TEXT("cg_crosshairX"), 0.f, TEXT("Moves the crosshair right (+) / left (-), in 640x480 pixels."));
	TAutoConsoleVariable<float> CVarCrosshairY(TEXT("cg_crosshairY"), 0.f, TEXT("Moves the crosshair down (+) / up (-), in 640x480 pixels."));
	TAutoConsoleVariable<int32> CVarCrosshairHealth(TEXT("cg_crosshairHealth"), 0, TEXT("1 = the crosshair shows your health by its color (white, yellow, red)."));
	TAutoConsoleVariable<int32> CVarCrosshairPulse(TEXT("cg_crosshairPulse"), 1, TEXT("1 = the crosshair pulses when you pick up an item."));
	TAutoConsoleVariable<int32> CVarDrawCrosshairNames(TEXT("cg_drawCrosshairNames"), 1, TEXT("1 = the name of the player under the crosshair."));
	TAutoConsoleVariable<float> CVarCrosshairNamesOpacity(TEXT("cg_drawCrosshairNamesOpacity"), 1.f, TEXT("Opacity of the crosshair names, 0-1."));
	TAutoConsoleVariable<int32> CVarEnemyCrosshairNames(TEXT("cg_enemyCrosshairNames"), 1, TEXT("1 = crosshair names also for enemies."));
	TAutoConsoleVariable<float> CVarEnemyCrosshairNamesOpacity(TEXT("cg_enemyCrosshairNamesOpacity"), 1.f, TEXT("Opacity of the enemies' crosshair names, 0-1."));
	TAutoConsoleVariable<int32> CVarTeammateCrosshairNames(TEXT("cg_teammateCrosshairNames"), 1, TEXT("1 = crosshair names for teammates."));
	TAutoConsoleVariable<float> CVarTeammateCrosshairNamesOpacity(TEXT("cg_teammateCrosshairNamesOpacity"), 1.f, TEXT("Opacity of the teammates' crosshair names, 0-1."));
	TAutoConsoleVariable<int32> CVarTeammateNames(TEXT("cg_teammateNames"), 1, TEXT("Team modes: the names over the teammates (with cg_drawFriend)."));
	TAutoConsoleVariable<FString> CVarDamagePlum(TEXT("cg_damagePlum"), TEXT("g sg gl rl rg pg bfg gh cg ng pl"),
		TEXT("Weapons whose hits show the damage as a number rising from the target (g mg sg gl rl lg rg pg bfg gh cg ng pl; empty = none)."));
	TAutoConsoleVariable<int32> CVarDamagePlumColorStyle(TEXT("cg_damagePlumColorStyle"), 1, TEXT("Damage numbers: 0 white, 1 colored by the damage (white, yellow, orange, red)."));
	TAutoConsoleVariable<int32> CVarScorePlums(TEXT("cg_scorePlums"), 1, TEXT("1 = your score rises from a player you frag."));
	TAutoConsoleVariable<int32> CVarDrawAttacker(TEXT("cg_drawAttacker"), 1, TEXT("1 = the name of whoever hit you last (10 s)."));
	TAutoConsoleVariable<int32> CVarDrawItemPickups(TEXT("cg_drawItemPickups"), 1, TEXT("1 = the name of a picked up item."));
	TAutoConsoleVariable<int32> CVarDrawRewards(TEXT("cg_drawRewards"), 1, TEXT("1 = the medal icon on the screen (Excellent, Impressive ...)."));
	TAutoConsoleVariable<int32> CVarDrawFragMessages(TEXT("cg_drawFragMessages"), 1, TEXT("1 = \"You fragged X\" and your place in the middle of the screen."));
	TAutoConsoleVariable<int32> CVarDrawStatus(TEXT("cg_drawStatus"), 1, TEXT("0 = no built-in status bar (health, armor, ammo, weapon bar)."));
	TAutoConsoleVariable<int32> CVarAutoSwitch(TEXT("cg_autoswitch"), 1, TEXT("1 = take a weapon into the hand when you pick it up for the first time."));
	TAutoConsoleVariable<int32> CVarSwitchOnEmpty(TEXT("cg_switchOnEmpty"), 1, TEXT("1 = switch to the best weapon when the one in hand runs out of ammo."));
	TAutoConsoleVariable<int32> CVarSwitchToEmpty(TEXT("cg_switchToEmpty"), 1, TEXT("1 = the next / previous weapon keys also select weapons without ammo."));
	TAutoConsoleVariable<int32> CVarZoomOutOnDeath(TEXT("cg_zoomOutOnDeath"), 1, TEXT("1 = the zoom ends when you die."));
	// Quake Live renderer settings (pass 12, from the player's QL configs)
	TAutoConsoleVariable<int32> CVarVertexLight(TEXT("r_vertexLight"), 0, TEXT("1 = maps lit by their vertex colors instead of lightmaps (flat, bright, the classic competitive look). On map load."));
	TAutoConsoleVariable<int32> CVarLodBias(TEXT("r_lodBias"), -2,
		TEXT("Model detail like Quake Live's r_lodBias: -2 (and every value above) = Quake Live's full models, as before. -3 = own: the player and weapon models made smoother on this PC from your Quake Live files (4 times the triangles, the same animations). Players and the weapon in hand change at once, weapons lying on the map from the next map load."));
	TAutoConsoleVariable<int32> CVarFullbright(TEXT("r_fullbright"), 0, TEXT("1 = maps without any lighting, every texture at full brightness (offline / sv_cheats). On map load."));
	TAutoConsoleVariable<float> CVarIntensity(TEXT("r_intensity"), 1.f, TEXT("Brightens the map textures (1 = normal, Quake III 1-2). On map load."));
	TAutoConsoleVariable<int32> CVarMapOverBrightCap(TEXT("r_mapOverBrightCap"), 255, TEXT("Upper limit of the overbright map lighting, 0-255 (255 = no limit). On map load."));
	TAutoConsoleVariable<int32> CVarEnablePostProcess(TEXT("r_enablePostProcess"), 1, TEXT("0 = no post effects at all (no bloom, color correction or vignette)."));
	TAutoConsoleVariable<int32> CVarEnableColorCorrect(TEXT("r_enableColorCorrect"), 1, TEXT("0 = r_saturation, r_contrast and the scene settings are not applied."));
	TAutoConsoleVariable<float> CVarBloomBrightThreshold(TEXT("r_bloomBrightThreshold"), 0.25f, TEXT("How bright something must be to glow (Quake Live 0.25)."));
	TAutoConsoleVariable<float> CVarBloomBlurRadius(TEXT("r_bloomBlurRadius"), 5.f, TEXT("Size of the bloom glow (Quake Live 5)."));
	TAutoConsoleVariable<float> CVarBloomBlurScale(TEXT("r_bloomBlurScale"), 1.f, TEXT("Scales the bloom glow's size (Quake Live 1)."));
	TAutoConsoleVariable<float> CVarBloomBlurFalloff(TEXT("r_bloomBlurFalloff"), 0.75f, TEXT("How fast the glow fades outward (Quake Live 0.75; smaller = wider soft glow)."));
	TAutoConsoleVariable<int32> CVarBloomPasses(TEXT("r_bloomPasses"), 1, TEXT("Bloom passes (Quake Live 1; more = a stronger, wider glow)."));
	TAutoConsoleVariable<float> CVarBloomSaturation(TEXT("r_bloomSaturation"), 0.8f, TEXT("Color of the glow: 0 white, 1 the colors of the light (Quake Live 0.8)."));
	TAutoConsoleVariable<float> CVarBloomSceneIntensity(TEXT("r_bloomSceneIntensity"), 1.f, TEXT("Brightness of the picture under the bloom (Quake Live 1)."));
	TAutoConsoleVariable<float> CVarBloomSceneSaturation(TEXT("r_bloomSceneSaturation"), 1.f, TEXT("Color saturation of the picture under the bloom (Quake Live 1)."));
	TAutoConsoleVariable<float> CVarSceneIntensity(TEXT("r_sceneIntensity"), 1.f, TEXT("Brightness of the whole picture (Quake Live 1)."));
	TAutoConsoleVariable<float> CVarSceneSaturation(TEXT("r_sceneSaturation"), 1.f, TEXT("Color saturation of the whole picture (Quake Live 1, 0 = grey)."));
	TAutoConsoleVariable<int32> CVarVignette(TEXT("cg_vignette"), 0, TEXT("1 = darker screen edges."));
	TAutoConsoleVariable<int32> CVarTeleporterFlash(TEXT("r_teleporterFlash"), 1, TEXT("1 = a white flash when you teleport or spawn."));
	TAutoConsoleVariable<float> CVarRailWidth(TEXT("r_railWidth"), 16.f, TEXT("Width of the rail trail's discs / spiral (Quake units, Quake III 16)."));
	TAutoConsoleVariable<float> CVarRailCoreWidth(TEXT("r_railCoreWidth"), 6.f, TEXT("Width of the rail trail's core (Quake units, Quake III 6)."));
	TAutoConsoleVariable<float> CVarRailSegmentLength(TEXT("r_railSegmentLength"), 32.f, TEXT("Distance between the discs of cg_railStyle 1 (Quake units, Quake III 32)."));
	// quakehaus Quake Live config guide (pass 12): the client settings of Quake Live with its defaults
	TAutoConsoleVariable<float> CVarBob(TEXT("cg_bob"), 0.5f, TEXT("Weapon bob while running, 0-1 (cg_drawGun 1 and 3; 0 = off, Quake Live menu: 0.25 low, 0.5 medium, 1 high)."));
	TAutoConsoleVariable<float> CVarBobUp(TEXT("cg_bobup"), 0.f, TEXT("View bob up and down while running, 0-1 (Quake III 0.005 scale; Quake Live default 0)."));
	TAutoConsoleVariable<float> CVarBobPitch(TEXT("cg_bobpitch"), 0.f, TEXT("View pitch bob while running, 0-1 (Quake Live default 0)."));
	TAutoConsoleVariable<float> CVarBobRoll(TEXT("cg_bobroll"), 0.f, TEXT("View roll bob while running, 0-1 (Quake Live default 0)."));
	TAutoConsoleVariable<float> CVarPlayerLean(TEXT("cg_playerLean"), 1.f, TEXT("Players lean into the direction they move (jump pads, strafing), 0-1."));
	TAutoConsoleVariable<int32> CVarDrawOwnLegs(TEXT("cg_drawOwnLegs"), 1, TEXT("1 = in first person you see your own legs when you look down (own; Quake: 0)."));
	TAutoConsoleVariable<int32> CVarGunNoClip(TEXT("cg_gunNoClip"), 1, TEXT("1 = your gun never reaches into walls (drawn at a quarter of its distance and size: the same picture); 0 = like Quake, it can."));
	TAutoConsoleVariable<int32> CVarOwnHitEffects(TEXT("cg_ownHitEffects"), 0, TEXT("1 = the impact flashes, sparks and blood of shots that hit you are drawn in your own view too (Quake: 0, they sat right in front of your eyes)."));
	TAutoConsoleVariable<int32> CVarWaterWarp(TEXT("cg_waterWarp"), 1, TEXT("1 = the view wobbles under water, 0 = clear view."));
	TAutoConsoleVariable<int32> CVarDrawFriend(TEXT("cg_drawFriend"), 1, TEXT("Team modes: a triangle over each teammate's head, also through walls."));
	TAutoConsoleVariable<int32> CVarSimpleItems(TEXT("cg_simpleItems"), 0, TEXT("1 = items as flat 2D icons instead of 3D models."));
	TAutoConsoleVariable<float> CVarSimpleItemsRadius(TEXT("cg_simpleItemsRadius"), 15.f, TEXT("Size of the cg_simpleItems icons, 8-22 (radius in Quake units)."));
	TAutoConsoleVariable<int32> CVarSimpleItemsBob(TEXT("cg_simpleItemsBob"), 1, TEXT("1 = the cg_simpleItems icons bob up and down."));
	TAutoConsoleVariable<float> CVarSimpleItemsHeightOffset(TEXT("cg_simpleItemsHeightOffset"), 0.f, TEXT("Height of the cg_simpleItems icons above their spot (Quake units)."));
	TAutoConsoleVariable<int32> CVarComBlood(TEXT("com_blood"), 1, TEXT("1 = dead bodies can be shot or sawed apart (they burst at once), 0 = they lie for their time."));
	TAutoConsoleVariable<int32> CVarImpactSparks(TEXT("cg_impactSparks"), 1, TEXT("1 = hits on players throw little sparks (not with explosive weapons)."));
	TAutoConsoleVariable<float> CVarImpactSparksLifetime(TEXT("cg_impactSparksLifetime"), 250.f, TEXT("How long the hit sparks last (ms, 0-1000; Quake Live menu 250 short, 500 medium, 1000 long)."));
	TAutoConsoleVariable<float> CVarImpactSparksSize(TEXT("cg_impactSparksSize"), 8.f, TEXT("Size of the hit sparks, 2-16."));
	TAutoConsoleVariable<float> CVarImpactSparksVelocity(TEXT("cg_impactSparksVelocity"), 128.f, TEXT("Hit sparks rise (positive) or fall (negative), -128..128 u/s."));
	TAutoConsoleVariable<int32> CVarBuzzerSound(TEXT("cg_buzzerSound"), 1, TEXT("1 = the buzzer at the end of a match."));
	TAutoConsoleVariable<int32> CVarPlayTeamVO(TEXT("cg_playTeamVO"), 1, TEXT("1 = the team announcements (red team leads, teams are tied)."));
	TAutoConsoleVariable<int32> CVarDrawAmmoWarning(TEXT("cg_drawAmmoWarning"), 1, TEXT("Low / out of ammo warning on the screen: 0 off, 1 large, 2 small."));
	TAutoConsoleVariable<float> CVarLowAmmoPercentile(TEXT("cg_lowAmmoWarningPercentile"), 0.2f, TEXT("Warn below this share of the weapon's full ammo (0.20 = 20 percent)."));
	TAutoConsoleVariable<float> CVarLowAmmoSound(TEXT("cg_lowAmmoWarningSound"), 1.f, TEXT("Sound with the low ammo warning: 0 off, 1 hiss, 2 click (the empty sound)."));
	TAutoConsoleVariable<int32> CVarLowAmmoWeaponBar(TEXT("cg_lowAmmoWeaponBarWarning"), 1, TEXT("Weapon bar ammo colors: 0 off, 1 red when empty, 2 also yellow when low (old name cg_lowAmmoWarningWeaponbar)."));
	TAutoConsoleVariable<int32> CVarDeadBodyDarken(TEXT("cg_deadBodyDarken"), 1, TEXT("1 = dead bodies with bright skins turn dark (cg_deadBodyColor)."));
	TAutoConsoleVariable<FString> CVarDeadBodyColor(TEXT("cg_deadBodyColor"), TEXT("0x101010FF"), TEXT("Color of dead bodies with cg_deadBodyDarken 1 (0xRRGGBBAA)."));
	TAutoConsoleVariable<int32> CVarTrueShotgun(TEXT("cg_trueShotgun"), 0, TEXT("1 = the shotgun's marks show the server's pellet pattern exactly (0 = Quake III's scattered look)."));
	TAutoConsoleVariable<int32> CVarPlasmaStyle(TEXT("cg_plasmaStyle"), 1, TEXT("Plasma balls: 1 plain, 2 with a trail of sparks."));
	TAutoConsoleVariable<float> CVarTrueLightning(TEXT("cg_trueLightning"), 1.f, TEXT("Lightning beam sway: 1 = the beam stays on the crosshair, 0 = it swings after the aim (Quake Live menu: 0 very high .. 1 none)."));
	TAutoConsoleVariable<float> CVarLightningImpactCap(TEXT("cg_lightningImpactCap"), 96.f, TEXT("Closer than this many units the lightning impact gets smaller (it does not fill the view)."));
	TAutoConsoleVariable<int32> CVarPredictLocalRailShots(TEXT("cg_predictLocalRailShots"), 1, TEXT("1 = the own rail trail at once, 0 = when the server confirms the shot."));
	TAutoConsoleVariable<int32> CVarColor1(TEXT("color1"), 7, TEXT("Your rail core color, 1-26 (Quake Live's color bar). Others see your trail in it."));
	TAutoConsoleVariable<int32> CVarColor2(TEXT("color2"), 25, TEXT("Your rail spiral / disc color, 1-26 (Quake Live's color bar)."));
	TAutoConsoleVariable<int32> CVarHitboxes(TEXT("g_hitboxes"), 2,
		TEXT("What a shot hits on a player: 0 the Quake III box, 1 Quake Live 2009 (a cylinder as wide as the box + head), 2 Quake Live since 2011 (the cylinder 1.1 times as wide + head)."));
#if !UE_BUILD_SHIPPING
	// cg_showHitboxes: only in the editor / test builds, not in the release (Shipping) - user 25.11.: "draw hitboxes raus,
	// aber nicht ganz loeschen, nur aus dem Release"
	TAutoConsoleVariable<int32> CVarShowHitboxes(TEXT("cg_showHitboxes"), 0,
		TEXT("Draws the players' hit volumes: green the Quake III box (movement), blue the hit cylinder, red the head (offline, the host or sv_cheats 1). Not in the release build."));
#endif
	TAutoConsoleVariable<int32> CVarFlagReturnTime(TEXT("g_flagReturnTime"), 30, TEXT("CTF: seconds until a dropped flag returns to its base by itself (Quake III 30)."));
	TAutoConsoleVariable<int32> CVarMercyLimit(TEXT("mercylimit"), 0, TEXT("Team modes: the match ends when a team leads by this much (0 = off)."));
	TAutoConsoleVariable<int32> CVarCaptureLimit(TEXT("capturelimit"), 8, TEXT("CTF: captures to win."));
	TAutoConsoleVariable<int32> CVarRoundDrawLiving(TEXT("g_roundDrawLivingCount"), 1,
		TEXT("Round time out: 1 = the team with more living players wins (checked before g_roundDrawHealthCount), 0 = not counted."));
	TAutoConsoleVariable<int32> CVarRoundDrawHealth(TEXT("g_roundDrawHealthCount"), 1, TEXT("Round time out: 1 = the team with more health + armor wins, 0 = draw."));
	TAutoConsoleVariable<int32> CVarDropInactive(TEXT("g_dropInactive"), 0, TEXT("1 = inactive players are moved to the spectators."));
	TAutoConsoleVariable<int32> CVarInactivity(TEXT("g_inactivity"), 0, TEXT("Seconds without input until a player counts as inactive (0 = off)."));
	TAutoConsoleVariable<int32> CVarInactivityWarning(TEXT("g_inactivityWarning"), 30, TEXT("Seconds without input until the inactivity warning."));
	TAutoConsoleVariable<int32> CVarAllowSpecVote(TEXT("g_allowSpecVote"), 0, TEXT("1 = spectators may vote."));
	TAutoConsoleVariable<int32> CVarLoadout(TEXT("g_loadout"), 0, TEXT("Quake Live loadouts (choose your starting weapons); 0 = off."));
	TAutoConsoleVariable<int32> CVarAutoBalance(TEXT("g_autoBalance"), 1, TEXT("Team modes: 1 = new players join the smaller team."));
	TAutoConsoleVariable<int32> CVarBotCount(TEXT("bot_count"), 0, TEXT("Bots the server keeps in the game (added and removed to match; addbot / kickbot work on top)."));
	TAutoConsoleVariable<int32> CVarBotDebug(TEXT("bot_debug"), 0, TEXT("1 = every bot logs once a second what it does (goal, enemy, health, weapon)."));
	TAutoConsoleVariable<int32> CVarBotSkill(TEXT("bot_skill"), 3, TEXT("Skill of new bots: 1 very easy, 2 easy, 3 medium, 4 hard, 5 nightmare."));
	TAutoConsoleVariable<int32> CVarBrEnable(TEXT("br_enable"), 0,
		TEXT("Battle Royale (last man standing rounds, section 3) on an ffa factory; the factory 'battleroyale' turns it on."));
	TAutoConsoleVariable<int32> CVarBrWinRounds(TEXT("br_winRounds"), 3, TEXT("Battle Royale: round wins needed for the match."));
	TAutoConsoleVariable<int32> CVarBrLast2Damage(TEXT("br_last2Damage"), 50, TEXT("Battle Royale: damage dealt to the last two players per period."));
	TAutoConsoleVariable<int32> CVarBrDamageDelay(TEXT("br_damageDelay"), 30, TEXT("Battle Royale: seconds per last-two period."));
	TAutoConsoleVariable<int32> CVarBrSlapAfter(TEXT("br_slapAfterPeriods"), 2, TEXT("Battle Royale: first periods that only hit when nobody damaged the other."));
	TAutoConsoleVariable<int32> CVarBrHalfTime(TEXT("br_halfTimePeriods"), 2, TEXT("Battle Royale: periods that always hit before the interval halves."));
	TAutoConsoleVariable<float> CVarForceRespawn(TEXT("g_forceRespawn"), 20.f, TEXT("Seconds after which a dead player respawns without clicking (0 = only by clicking)."));
	TAutoConsoleVariable<float> CVarItemHeight(TEXT("g_itemHeight"), 35.f, TEXT("Hover height of items above the floor (u)."));
	TAutoConsoleVariable<float> CVarWeaponRespawn(TEXT("g_weaponRespawn"), 5.f, TEXT("Weapon respawn time in seconds (FFA / duel; team modes use 30)."));
	TAutoConsoleVariable<int32> CVarPowerupStartDelay(TEXT("g_powerupStartDelay"), 1,
		TEXT("1 = powerups first appear 30-60 s after the start (Quake Live), 0 = right away (testing)."));
	TAutoConsoleVariable<int32> CVarDrawGun(TEXT("cg_drawGun"), 1, TEXT("Weapon in first person: 0 hidden, 1 normal, 2 still, 3 transparent."));

	// Quake Live client effects and feedback (the names and values of Quake Live)
	TAutoConsoleVariable<int32> CVarLightningStyle(TEXT("cg_lightningStyle"), 1,
		TEXT("Lightning gun beam: 1 Default QL, 2 QuakeWorld, 3 Team Arena, 4 Thin Shaft, 5 Wide Beam (lightningBolt1..5), 6 Thin Shaft 2 (own: only a very thin plain round line)."));
	TAutoConsoleVariable<int32> CVarEnemyLightningStyle(TEXT("cg_enemyLightningStyle"), 0,
		TEXT("Lightning gun beam of the enemies: 0 the same as cg_lightningStyle, 1 Default QL, 2 QuakeWorld, 3 Team Arena, 4 Thin Shaft, 5 Wide Beam, 6 Thin Shaft 2 (very thin line)."));
	TAutoConsoleVariable<int32> CVarLightningImpact(TEXT("cg_lightningImpact"), 1, TEXT("1 = the lightning gun's impact flash where the beam hits."));
	TAutoConsoleVariable<int32> CVarRailStyle(TEXT("cg_railStyle"), 2, TEXT("Railgun trail: 1 beam only, 2 beam with spiral."));
	TAutoConsoleVariable<int32> CVarRailTrailTime(TEXT("cg_railTrailTime"), 400, TEXT("How long the rail trail stays (ms)."));
	TAutoConsoleVariable<int32> CVarMuzzleFlash(TEXT("cg_muzzleFlash"), 1, TEXT("1 = muzzle flash of the own weapon."));
	TAutoConsoleVariable<int32> CVarNoProjectileTrail(TEXT("cg_noProjectileTrail"), 0, TEXT("1 = no smoke trails behind rockets and grenades."));
	TAutoConsoleVariable<float> CVarSmokeRadiusRL(TEXT("cg_smokeRadius_RL"), 16.f, TEXT("Size of the rocket smoke trail (0 = none, 8 thin, 16 medium, 32 thick)."));
	TAutoConsoleVariable<float> CVarSmokeRadiusGL(TEXT("cg_smokeRadius_GL"), 32.f, TEXT("Size of the grenade smoke trail (0 = none, 8 thin, 32 medium, 64 thick)."));
	TAutoConsoleVariable<int32> CVarMarks(TEXT("cg_marks"), 1, TEXT("1 = bullet holes, burn marks and blood on walls."));
	TAutoConsoleVariable<int32> CVarImpactMarkTime(TEXT("cg_impactMarkTime"), 10000, TEXT("How long marks on walls stay (ms)."));
	TAutoConsoleVariable<int32> CVarBlood(TEXT("cg_blood"), 1, TEXT("1 = blood when players are hit (and blood on the screen)."));
	TAutoConsoleVariable<int32> CVarGibs(TEXT("cg_gibs"), 1, TEXT("1 = players blown apart leave gibs."));
	// the gib art comes from another pack now: what was loaded from the old one goes (like fs_restart)
	void OnGibStyleChanged(IConsoleVariable*)
	{
		FQLQuakeAssets::Get().Reset();
		QLSound::Reset();
		FQLMd3::ResetCache();
	}
	TAutoConsoleVariable<int32> CVarGibStyle(TEXT("cg_gibStyle"), 1,
		TEXT("Gore: 0 Quake Live's electro gibs, 1 the gibs DLC (workshop_gibs.pk3 next to pak00), 2 the gibs DLC with more blood (own: twice the pieces, bigger bursts, blood on the walls, pools under the bodies), 3 Unreal Tournament style (style 2 plus 20 chunks thrown harder that lie around 12-18 s). cg_blood 0: no blood at all."),
		FConsoleVariableDelegate::CreateStatic(&OnGibStyleChanged));
	TAutoConsoleVariable<int32> CVarPixelWeapons(TEXT("cg_pixelWeapons"), 0,
		TEXT("1 = GRIDFALL's pixel weapons (built from cubes, in their own colors) in first person and on the players instead of Quake Live's models. Own setting."));
	TAutoConsoleVariable<FString> CVarScreenDamage(TEXT("cg_screenDamage"), TEXT("1"),
		TEXT("Color of the hit cue on the screen (Quake Live viewDamageBlend): 0 off, 1-7 Quake colors or 0xRRGGBBAA."));
	TAutoConsoleVariable<int32> CVarScreenDamageAlpha(TEXT("cg_screenDamageAlpha"), 200, TEXT("Opacity of the hit cue, 0-255."));
	TAutoConsoleVariable<FString> CVarScreenDamageSelf(TEXT("cg_screenDamage_Self"), TEXT("0"), TEXT("Hit cue for own damage (rocket jumps): 0 off or a color."));
	TAutoConsoleVariable<FString> CVarScreenDamageTeam(TEXT("cg_screenDamage_Team"), TEXT("1"), TEXT("Hit cue for damage from teammates: 0 off or a color."));
	TAutoConsoleVariable<int32> CVarScreenDamageAlphaTeam(TEXT("cg_screenDamageAlpha_Team"), 200, TEXT("Opacity of the teammate hit cue, 0-255."));
	TAutoConsoleVariable<float> CVarDamageFlash(TEXT("cg_damageFlash"), 0.25f, TEXT("The whole screen flashes when you are hit: opacity 0-1 (0 = off)."));
	TAutoConsoleVariable<FString> CVarDamageFlashColor(TEXT("cg_damageFlashColor"), TEXT("1"), TEXT("Color of the screen flash: 1-7 Quake colors or 0xRRGGBB."));
	TAutoConsoleVariable<int32> CVarDamageIndicator(TEXT("cg_damageIndicator"), 0, TEXT("1 = a small red mark on a circle around the crosshair points to the attacker."));
	TAutoConsoleVariable<int32> CVarHitBeep(TEXT("cg_hitBeep"), 2, TEXT("Hit sound: 0 off, 1 single pitch, 2 descending (lower for big hits), 3 ascending."));
	TAutoConsoleVariable<int32> CVarKillBeep(TEXT("cg_killBeep"), 1, TEXT("Frag sound: 0 off, 1 Ting, 2 Tink, 3 Dramatic, 4 Voosh, 5 Drum, 6 Bang, 7 Ding, 8 ChaChing."));
	TAutoConsoleVariable<float> CVarKillBeepVolume(TEXT("s_killBeepVolume"), 1.f, TEXT("Volume of the frag sound, 0-1."));
	TAutoConsoleVariable<float> CVarAnnouncerVolume(TEXT("s_announcerVolume"), 1.f, TEXT("Volume of the announcer, 0-1."));
	TAutoConsoleVariable<int32> CVarWeaponBar(TEXT("cg_weaponBar"), 1, TEXT("Weapon bar: 0 off, 1 left, 2 right, 3 centered at the bottom, 4 classic (Quake III, only while switching)."));
	TAutoConsoleVariable<int32> CVarDrawFullWeaponBar(TEXT("cg_drawFullWeaponBar"), 0, TEXT("1 = all weapons in the bar (missing ones dimmed), 0 = only the ones you have."));
	TAutoConsoleVariable<int32> CVarItemFx(TEXT("cg_itemFx"), 7, TEXT("Item effects (bits): 1 bob, 2 rotate, 4 grow when it respawns."));
	TAutoConsoleVariable<float> CVarGunX(TEXT("cg_gunX"), 0.f, TEXT("Weapon in first person: forward / back (u)."));
	TAutoConsoleVariable<float> CVarGunY(TEXT("cg_gunY"), 0.f, TEXT("Weapon in first person: left / right (u, plus = left)."));
	TAutoConsoleVariable<float> CVarGunZ(TEXT("cg_gunZ"), 0.f, TEXT("Weapon in first person: up / down (u)."));
	TAutoConsoleVariable<int32> CVarBackflips(TEXT("cg_backflips"), 0, TEXT("1 = player models do a backflip when they jump backwards (Quake III jump-back animation), 0 = the normal jump."));
	TAutoConsoleVariable<float> CVarGunAlpha(TEXT("cg_gunAlpha"), 0.4f, TEXT("cg_drawGun 3: opacity of the transparent weapon (0.05-1)."));
	TAutoConsoleVariable<int32> CVarBeamOrigin(TEXT("cg_beamOrigin"), 0,
		TEXT("Where the own lightning beam and rail trail start: 0 the weapon's muzzle (moves with cg_gunX / Y / Z), 1 the muzzle at the normal weapon position (cg_gunX / Y / Z ignored), 2 just below the crosshair."));
	// third person (Quake Live's cg_thirdPerson, cg_thirdPersonRange, cg_thirdPersonAngle; the height is our own)
	TAutoConsoleVariable<int32> CVarThirdPerson(TEXT("cg_thirdPerson"), 0, TEXT("1 = the camera behind the own player (third person), 0 = first person."));
	TAutoConsoleVariable<float> CVarThirdPersonRange(TEXT("cg_thirdPersonRange"), 80.f, TEXT("Third person: distance of the camera behind the player (u)."));
	TAutoConsoleVariable<float> CVarThirdPersonAngle(TEXT("cg_thirdPersonAngle"), 0.f,
		TEXT("Third person: angle of the camera around the player (degrees; 0 = behind, 180 = in front)."));
	TAutoConsoleVariable<float> CVarThirdPersonHeight(TEXT("cg_thirdPersonHeight"), 16.f, TEXT("Third person: height of the camera above the eyes (u)."));
	TAutoConsoleVariable<FString> CVarModel(TEXT("model"), TEXT(""), TEXT("Your player model, \"model\" or \"model/skin\" (e.g. keel or keel/bright): the others see you as it, with its voice and footsteps, unless they force one. Empty = sarge."));
	// bright skins (Quake Live): the color of their rgbGen entity layer; 0xRRGGBB(AA), 1-7 or a letter (r g y b c m w)
	TAutoConsoleVariable<FString> CVarEnemyUpperColor(TEXT("cg_enemyUpperColor"), TEXT("0x0ff40ff0"), TEXT("Bright skin of enemies: color of the upper body."));
	TAutoConsoleVariable<FString> CVarEnemyLowerColor(TEXT("cg_enemyLowerColor"), TEXT("0x0ff40ff0"), TEXT("Bright skin of enemies: color of the legs."));
	TAutoConsoleVariable<FString> CVarEnemyHeadColor(TEXT("cg_enemyHeadColor"), TEXT("0x0ff40ff0"), TEXT("Bright skin of enemies: color of the head."));
	TAutoConsoleVariable<FString> CVarTeamUpperColor(TEXT("cg_teamUpperColor"), TEXT("w"), TEXT("Bright skin of teammates: color of the upper body."));
	TAutoConsoleVariable<FString> CVarTeamLowerColor(TEXT("cg_teamLowerColor"), TEXT("w"), TEXT("Bright skin of teammates: color of the legs."));
	TAutoConsoleVariable<FString> CVarTeamHeadColor(TEXT("cg_teamHeadColor"), TEXT("w"), TEXT("Bright skin of teammates: color of the head."));
	TAutoConsoleVariable<FString> CVarForceTeamModel(TEXT("cg_forceTeamModel"), TEXT(""), TEXT("Model of teammates (team modes); empty = each teammate's own model."));
	TAutoConsoleVariable<FString> CVarForceTeamSkin(TEXT("cg_forceTeamSkin"), TEXT(""), TEXT("Skin of teammates (e.g. bright); empty = the team color (red / blue)."));
	TAutoConsoleVariable<FString> CVarForceEnemySkin(TEXT("cg_forceEnemySkin"), TEXT(""), TEXT("Skin of the enemy model (e.g. bright, sport); empty = the model's default or the one in cg_forceEnemyModel."));
	TAutoConsoleVariable<float> CVarAmbientScale(TEXT("r_ambientScale"), 10.f, TEXT("Light added to players, weapons and items (0-255 units, Quake Live: 1 low, 10 medium, 100 high)."));

	// mouse acceleration like Quake Live (off by default): sensitivity + ((rate - offset) x accel)^(power - 1),
	// rate = counts per millisecond, at most cl_mouseSensCap
	TAutoConsoleVariable<float> CVarMouseAccel(TEXT("cl_mouseAccel"), 0.f, TEXT("Mouse acceleration (0 = off)."));
	TAutoConsoleVariable<float> CVarMouseAccelPower(TEXT("cl_mouseAccelPower"), 2.f, TEXT("Mouse acceleration curve: 2 = linear, more = steeper."));
	TAutoConsoleVariable<float> CVarMouseAccelOffset(TEXT("cl_mouseAccelOffset"), 0.f, TEXT("Mouse speed (counts per ms) below which there is no acceleration."));
	TAutoConsoleVariable<float> CVarMouseSensCap(TEXT("cl_mouseSensCap"), 0.f, TEXT("Highest sensitivity the acceleration may reach (0 = no limit)."));
	// zoom (+zoom)
	TAutoConsoleVariable<float> CVarZoomFov(TEXT("cg_zoomfov"), 22.5f, TEXT("Field of view while zoomed (+zoom)."));
	TAutoConsoleVariable<int32> CVarZoomToggle(TEXT("cg_zoomToggle"), 0, TEXT("1 = the zoom key switches the zoom on and off, 0 = zoomed while held."));
	TAutoConsoleVariable<float> CVarZoomSensitivity(TEXT("cg_zoomSensitivity"), 1.f,
		TEXT("Mouse while zoomed: 1 = slower in proportion to the zoom (the same feel on the screen), 0 = unchanged."));
	TAutoConsoleVariable<int32> CVarZoomScaling(TEXT("cg_zoomScaling"), 0, TEXT("1 = the zoom glides in and out, 0 = it snaps."));
	// crosshair
	TAutoConsoleVariable<int32> CVarDrawCrosshair(TEXT("cg_drawCrosshair"), 1, TEXT("Crosshair: 0 off, 1-29 the Quake Live crosshairs (gfx/2d/crosshairN)."));
	TAutoConsoleVariable<float> CVarCrosshairSize(TEXT("cg_crosshairSize"), 24.f, TEXT("Crosshair size (pixels at 480 lines)."));
	TAutoConsoleVariable<int32> CVarCrosshairColor(TEXT("cg_crosshairColor"), 25, TEXT("Crosshair color, 1-26 (Quake Live's color bar)."));
	TAutoConsoleVariable<float> CVarCrosshairBrightness(TEXT("cg_crosshairBrightness"), 1.f, TEXT("Crosshair brightness 0-1."));
	TAutoConsoleVariable<int32> CVarCrosshairHitStyle(TEXT("cg_crosshairHitStyle"), 2,
		TEXT("Crosshair on a hit: 0 nothing, 1/2 color flash, 6 pulse, 7/8 color flash and pulse."));
	TAutoConsoleVariable<int32> CVarCrosshairHitColor(TEXT("cg_crosshairHitColor"), 1, TEXT("Crosshair color on a hit, 1-26."));
	TAutoConsoleVariable<float> CVarCrosshairHitTime(TEXT("cg_crosshairHitTime"), 200.f, TEXT("How long the hit color stays (ms)."));
	TAutoConsoleVariable<int32> CVarDraw2D(TEXT("cg_draw2D"), 1, TEXT("0 = no HUD at all (screenshots, videos)."));
	// per weapon commands (Quake Live): run when the weapon comes into the hand, cg_weaponConfig first
	TAutoConsoleVariable<FString> CVarWeaponConfig(TEXT("cg_weaponConfig"), TEXT(""), TEXT("Commands run whenever you switch weapons (before the weapon's own)."));
	TAutoConsoleVariable<FString> CVarWeaponConfigG(TEXT("cg_weaponConfig_g"), TEXT(""), TEXT("Commands run when the gauntlet comes into the hand."));
	TAutoConsoleVariable<FString> CVarWeaponConfigMG(TEXT("cg_weaponConfig_mg"), TEXT(""), TEXT("Commands run when the machinegun comes into the hand."));
	TAutoConsoleVariable<FString> CVarWeaponConfigSG(TEXT("cg_weaponConfig_sg"), TEXT(""), TEXT("Commands run when the shotgun comes into the hand."));
	TAutoConsoleVariable<FString> CVarWeaponConfigGL(TEXT("cg_weaponConfig_gl"), TEXT(""), TEXT("Commands run when the grenade launcher comes into the hand."));
	TAutoConsoleVariable<FString> CVarWeaponConfigRL(TEXT("cg_weaponConfig_rl"), TEXT(""), TEXT("Commands run when the rocket launcher comes into the hand."));
	TAutoConsoleVariable<FString> CVarWeaponConfigLG(TEXT("cg_weaponConfig_lg"), TEXT(""), TEXT("Commands run when the lightning gun comes into the hand."));
	TAutoConsoleVariable<FString> CVarWeaponConfigRG(TEXT("cg_weaponConfig_rg"), TEXT(""), TEXT("Commands run when the railgun comes into the hand."));
	TAutoConsoleVariable<FString> CVarWeaponConfigPG(TEXT("cg_weaponConfig_pg"), TEXT(""), TEXT("Commands run when the plasma gun comes into the hand."));
	// video
	TAutoConsoleVariable<int32> CVarCustomWidth(TEXT("r_customWidth"), 0, TEXT("Screen width (0 = the desktop's)."));
	TAutoConsoleVariable<int32> CVarCustomHeight(TEXT("r_customHeight"), 0, TEXT("Screen height (0 = the desktop's)."));
	TAutoConsoleVariable<int32> CVarFullscreen(TEXT("r_fullscreen"), 1, TEXT("0 window, 1 fullscreen, 2 borderless window over the whole screen."));
	TAutoConsoleVariable<int32> CVarSwapInterval(TEXT("r_swapInterval"), 0, TEXT("1 = VSync (no tearing, but up to a frame more delay), 0 = off."));
	TAutoConsoleVariable<int32> CVarMapChunks(TEXT("r_mapChunks"), 1,
		TEXT("1 = the Quake map is cut into pieces of 1024 units when it loads (on this PC only, automatic for every map): only the pieces you can see are drawn, through cached draw commands - more fps, the same picture. 0 = the whole map in one piece, drawn anew every frame (as before). On the next map load."));
	// user 23.11.: 1 as the default (measured campgrounds 8 bots: 200 fps with 0, 347 with 1)
	TAutoConsoleVariable<int32> CVarOneFrameThreadLag(TEXT("r_oneFrameThreadLag"), 1,
		TEXT("1 = the game prepares the next frame while the last one is still being drawn (engine r.OneFrameThreadLag 1): far more fps, about one frame more buffer. 0 = one after the other: the least delay per frame, fewer fps."));
	TAutoConsoleVariable<float> CVarGamma(TEXT("r_gamma"), 1.f, TEXT("Brightness of the middle tones (1 = normal, more = brighter)."));
	TAutoConsoleVariable<int32> CVarFastSky(TEXT("r_fastSky"), 0, TEXT("1 = the sky is a plain color (r_fastSkyColor, black by default) instead of its picture. Switches at once."));
	TAutoConsoleVariable<FString> CVarFastSkyColor(TEXT("r_fastSkyColor"), TEXT("0x000000"), TEXT("Color of the plain sky (0xRRGGBB)."));
	TAutoConsoleVariable<int32> CVarDynamicLight(TEXT("r_dynamicLight"), 1,
		TEXT("Light of explosions, projectiles, muzzle flashes and powerups: 0 off, 1 on players, weapons and items, 2 also on the map walls (like Quake's dlights)."));
	TAutoConsoleVariable<float> CVarDynamicLightScale(TEXT("r_dynamicLightScale"), 1.f, TEXT("r_dynamicLight 2: brightness of the light on the walls (1 normal)."));
	TAutoConsoleVariable<int32> CVarPicmip(TEXT("r_picmip"), 0, TEXT("Texture detail of maps and models: 0 full, 1 half, 2 a quarter ... (blurrier = calmer picture). On map load."));
	TAutoConsoleVariable<int32> CVarTextureMode(TEXT("r_textureMode"), 2, TEXT("Texture filtering: 0 none (pixelated), 1 bilinear, 2 trilinear. On map load."));
	TAutoConsoleVariable<int32> CVarAntiAlias(TEXT("r_antiAlias"), 1, TEXT("Edge smoothing: 0 off (sharpest, no extra delay), 1 FXAA, 2 TAA (blurs a little in motion; 3 = TAA too, TSR crashed)."));
	TAutoConsoleVariable<float> CVarRenderScale(TEXT("r_renderScale"), 100.f, TEXT("Render resolution in percent of the screen (less = faster, blurrier)."));
	// optional nicer picture (r_quality sets the values below; 0 = the normal picture, everything back)
	TAutoConsoleVariable<int32> CVarGraphicsPreset(TEXT("r_graphicsPreset"), -1,
		TEXT("Graphics preset, set once when changed: 0 competitive (vertex light, picmip 2, no smoke/shells/gibs, most fps), 1 Quake Live, 2 nice (HD textures, enhanced picture), 3 maximum, 4 maximum with everything on (also UE5 graphics, Lumen sun with ray tracing, smoother models, HD light shadows). -1 = own settings."));
	TAutoConsoleVariable<int32> CVarQuality(TEXT("r_quality"), 0,
		TEXT("Picture preset: 0 normal (the usual picture), 1 enhanced (stronger glow, richer colors, sharper, TAA), 2 maximum (also 150 % render resolution). Sets r_bloomIntensity, r_saturation, r_contrast, r_sharpen, r_antiAlias, r_renderScale."));
	TAutoConsoleVariable<int32> CVarBloom(TEXT("r_bloom"), 1, TEXT("1 = bright light glows (bloom), 0 = off."));
	TAutoConsoleVariable<float> CVarBloomIntensity(TEXT("r_bloomIntensity"), 0.675f, TEXT("Strength of the glow (0.675 normal)."));
	TAutoConsoleVariable<float> CVarSaturation(TEXT("r_saturation"), 1.f, TEXT("Color saturation (1 normal, 0 grey, more = stronger colors)."));
	TAutoConsoleVariable<float> CVarContrast(TEXT("r_contrast"), 1.f, TEXT("Contrast (1 normal)."));
	TAutoConsoleVariable<float> CVarSharpen(TEXT("r_sharpen"), 0.f, TEXT("Sharpening of the final picture (0 off, 0.5 a little, 1 strong)."));
	TAutoConsoleVariable<int32> CVarAnisotropy(TEXT("r_anisotropy"), 0,
		TEXT("Anisotropic texture filtering with r_textureMode 2: 0 off, 2, 4, 8, 16 (floors and walls stay sharp at flat angles). On map load."));

	TAutoConsoleVariable<int32> CVarLogShots(TEXT("sv_logShots"), 0, TEXT("Test: log every hitscan shot on the server (rewind time, hits)."));
	TAutoConsoleVariable<int32> CVarTestInput(TEXT("cl_testInput"), 0,
		TEXT("Automated network test instead of keyboard and mouse: 1 running circles with auto hop, 2 rail shooter, 3 rocket jumper, 4 item runner, 5 stair walker, 6 lift rider (theedge)."));
	TAutoConsoleVariable<int32> CVarTestWeapon(TEXT("cl_testWeapon"), 7, TEXT("Automated test shooter (cl_testInput 2): weapon 1..8 (default 7 railgun)."));
	TAutoConsoleVariable<float> CVarTestDuration(TEXT("cl_testDuration"), 0.f, TEXT("Automated network test: print a summary and quit after this many seconds."));
	TAutoConsoleVariable<int32> CVarTestSpeedhack(TEXT("cl_testSpeedhack"), 0, TEXT("Test only: the client runs this many extra commands per tick (to test the server's clamp)."));
	// Quake III / Quake Live game data (QLQuakeFS) and the look of loaded Quake maps (QLBspMap)
	TAutoConsoleVariable<FString> CVarBasePath(TEXT("fs_basepath"), TEXT(""),
		TEXT("Optional Quake Live baseq3 folder with pak00.pk3, set by hand. Empty = only the game's own baseq3 (nothing is searched). fs_restart rescans."));
	TAutoConsoleVariable<int32> CVarMapOverBright(TEXT("r_mapOverBrightBits"), 2,
		TEXT("Quake map lightmap brightness: lightmaps x 2^(r_mapOverBrightBits - r_overBrightBits), colors kept. Applies on map load."));
	TAutoConsoleVariable<int32> CVarOverBright(TEXT("r_overBrightBits"), 0,
		TEXT("Quake map overall brightness x 2^r_overBrightBits like the old hardware gamma ramp (0 = textures as drawn, like windowed Quake). Applies on map load."));
	TAutoConsoleVariable<int32> CVarGameType(TEXT("g_gametype"), 0,
		TEXT("Game type like Quake Live: 0 FFA, 1 Duel, 2 Race, 3 TDM, 4 CA, 5 CTF, 6 1-Flag, 7 Overload, 8 Harvester, 9 Freeze Tag, 10 Domination, 11 A&D, 12 Red Rover. Quake maps place their items for it (on map load)."));
	TAutoConsoleVariable<float> CVarVolume(TEXT("s_volume"), 0.8f, TEXT("Sound volume 0..1."));
	TAutoConsoleVariable<float> CVarMusicVolume(TEXT("s_musicVolume"), 0.7f,
		TEXT("Music volume 0..1 (the main menu's music); 0 = no music. Quake Live's default is 0.25."));
	TAutoConsoleVariable<int32> CVarMuteUnfocused(TEXT("s_muteWhenUnfocused"), 0, TEXT("1 = no sound while the game window is not in front."));
	TAutoConsoleVariable<float> CVarTestRecordAudio(TEXT("cl_testRecordAudio"), 0.f,
		TEXT("Test: from 3 s on, record this many seconds of the game's sound output to Saved/BouncedWavFiles/QLAudioTest.wav."));
	TAutoConsoleVariable<FString> CVarTestShots(TEXT("cl_testShots"), TEXT(""),
		TEXT("Test screenshots (offline): spots \"x_y_z_yaw_pitch[_1]|...\" (player origin, Quake units; _1 = stand normally, weapon visible). From 8 s on, every 3 s: noclip to the next spot, HighResShot, then quit."));
	TAutoConsoleVariable<int32> CVarDummyMove(TEXT("sv_dummyMove"), 0,
		TEXT("Target dummies (spawndummy): 0 stand, 1 run in circles, 2 run in circles and bunny hop."));
	TAutoConsoleVariable<FString> CVarForceEnemyModel(TEXT("cg_forceEnemyModel"), TEXT(""),
		TEXT("Quake Live player model for the other players, \"model\" or \"model/skin\" (e.g. keel/bright); empty = each player's own model."));
	TAutoConsoleVariable<FString> CVarTestExec(TEXT("cl_testExec"), TEXT(""), TEXT("Test: \"seconds:command;seconds:command\" run after joining (net tests)."));
	TAutoConsoleVariable<int32> CVarTestReady(TEXT("cl_testReady"), 0, TEXT("Test: ready up once the player is in the game (warmup)."));
	TAutoConsoleVariable<int32> CVarTestFollow(TEXT("cl_testFollow"), 0, TEXT("Test: as a spectator, press Fire every 2 s (follow the next player)."));
	TAutoConsoleVariable<float> CVarTestLogView(TEXT("cl_testLogView"), 0.f, TEXT("Test: log the camera every frame for this many seconds after the start (0 = off)."));
	TAutoConsoleVariable<float> CVarTestKillAt(TEXT("cl_testKillAt"), 0.f, TEXT("Test: \"kill\" once, this many seconds after the start (0 = never)."));
	TAutoConsoleVariable<float> CVarTestShotTime(TEXT("cl_testShotTime"), 2000.f,
		TEXT("Test screenshots (cl_testShots): ms after arriving at a spot (and running its ~commands) until the screenshot."));
	TAutoConsoleVariable<int32> CVarTestJumpDelay(TEXT("cl_testJumpDelay"), 0,
		TEXT("Rocket jump test (cl_testInput 3): press jump this many 128 Hz commands after firing (0 = in the same command)."));
	TAutoConsoleVariable<float> CVarTestShotDelay(TEXT("cl_testShotDelay"), 0.f,
		TEXT("Test screenshots (cl_testShots): > 0 = take each screenshot this many ms after the player's next shot (weapon effects)."));

	// Client settings that are saved (like Quake's config file)
	const TCHAR* const ArchivedCvars[] = {
		TEXT("sensitivity"), TEXT("m_yaw"), TEXT("m_pitch"), TEXT("cg_fov"), TEXT("cg_autohop"), TEXT("cl_viewMode"),
		TEXT("com_maxfps"), TEXT("cg_drawSpeed"), TEXT("cg_drawFPS"), TEXT("cg_debugMove"), TEXT("cg_drawDebug"), TEXT("cg_chatbeep"), TEXT("cg_teamChatBeep"), TEXT("cg_chatTime"), TEXT("cg_chatLines"), TEXT("cg_lagometerX"), TEXT("cg_lagometerY"), TEXT("cg_lagometerScale"), TEXT("cg_lagometerOpacity"), TEXT("cg_teamOverlayStyle"), TEXT("cg_drawLatency"), TEXT("r_exposure"),
		TEXT("cg_landDip"), TEXT("pm_preset"), TEXT("cl_netgraph"), TEXT("cg_drawGun"), TEXT("cg_kickScale"),
		TEXT("fs_basepath"), TEXT("s_volume"), TEXT("s_musicVolume"), TEXT("s_muteWhenUnfocused"), TEXT("r_mapOverBrightBits"), TEXT("r_overBrightBits"),
		TEXT("con_height"), TEXT("con_opacity"), TEXT("con_timestamps"),
		TEXT("cg_forceEnemyModel"), TEXT("cg_forceEnemySkin"), TEXT("cg_lightningStyle"), TEXT("cg_enemyLightningStyle"), TEXT("cg_lightningImpact"), TEXT("cg_railStyle"), TEXT("cg_railTrailTime"),
		TEXT("cg_muzzleFlash"), TEXT("cg_noProjectileTrail"), TEXT("cg_smokeRadius_RL"), TEXT("cg_smokeRadius_GL"), TEXT("cg_marks"), TEXT("cg_impactMarkTime"),
		TEXT("cg_blood"), TEXT("cg_gibs"), TEXT("cg_screenDamage"), TEXT("cg_screenDamageAlpha"), TEXT("cg_screenDamage_Self"), TEXT("cg_screenDamage_Team"),
		TEXT("cg_screenDamageAlpha_Team"), TEXT("cg_damageFlash"), TEXT("cg_damageFlashColor"), TEXT("cg_damageIndicator"), TEXT("cg_hitBeep"), TEXT("cg_killBeep"),
		TEXT("s_killBeepVolume"), TEXT("s_announcerVolume"), TEXT("cg_weaponBar"), TEXT("cg_drawFullWeaponBar"), TEXT("cg_itemFx"), TEXT("cg_gunX"), TEXT("cg_gunY"),
		TEXT("cg_gunZ"), TEXT("cl_mouseAccel"), TEXT("cl_mouseAccelPower"), TEXT("cl_mouseAccelOffset"), TEXT("cl_mouseSensCap"), TEXT("cg_zoomfov"),
		TEXT("cg_zoomToggle"), TEXT("cg_zoomSensitivity"), TEXT("cg_zoomScaling"), TEXT("cg_drawCrosshair"), TEXT("cg_crosshairSize"), TEXT("cg_crosshairColor"),
		TEXT("cg_crosshairBrightness"), TEXT("cg_crosshairHitStyle"), TEXT("cg_crosshairHitColor"), TEXT("cg_crosshairHitTime"), TEXT("cg_draw2D"),
		TEXT("cg_hudFiles"), TEXT("cg_weaponConfig"), TEXT("cg_weaponConfig_g"), TEXT("cg_weaponConfig_mg"), TEXT("cg_weaponConfig_sg"), TEXT("cg_weaponConfig_gl"),
		TEXT("cg_weaponConfig_rl"), TEXT("cg_weaponConfig_lg"), TEXT("cg_weaponConfig_rg"), TEXT("cg_weaponConfig_pg"), TEXT("bot_skill"),
		TEXT("cg_speedometer"), TEXT("cg_lagometer"), TEXT("cg_thirdPerson"), TEXT("cg_thirdPersonRange"), TEXT("cg_thirdPersonAngle"),
		TEXT("cg_thirdPersonHeight"), TEXT("model"), TEXT("cg_gunAlpha"), TEXT("cg_beamOrigin"), TEXT("cg_backflips"), TEXT("cg_enemyUpperColor"),
		TEXT("cg_enemyLowerColor"), TEXT("cg_enemyHeadColor"), TEXT("cg_teamUpperColor"), TEXT("cg_teamLowerColor"), TEXT("cg_teamHeadColor"),
		TEXT("cg_forceTeamModel"), TEXT("cg_forceTeamSkin"),
		TEXT("cg_bob"), TEXT("cg_bobup"), TEXT("cg_bobpitch"), TEXT("cg_bobroll"), TEXT("cg_playerLean"), TEXT("cg_ownHitEffects"), TEXT("cg_gunNoClip"), TEXT("cg_drawOwnLegs"), TEXT("cg_waterWarp"), TEXT("cg_drawFriend"),
		TEXT("cg_simpleItems"), TEXT("cg_simpleItemsRadius"), TEXT("cg_simpleItemsBob"), TEXT("cg_simpleItemsHeightOffset"), TEXT("com_blood"), TEXT("cg_gibStyle"), TEXT("cg_bodyTime"), TEXT("cg_pixelWeapons"),
		TEXT("cg_impactSparks"), TEXT("cg_impactSparksLifetime"), TEXT("cg_impactSparksSize"), TEXT("cg_impactSparksVelocity"), TEXT("cg_buzzerSound"),
		TEXT("cg_playTeamVO"), TEXT("cg_drawAmmoWarning"), TEXT("cg_lowAmmoWarningPercentile"), TEXT("cg_lowAmmoWarningSound"), TEXT("cg_lowAmmoWeaponBarWarning"),
		TEXT("cg_deadBodyDarken"), TEXT("cg_deadBodyColor"), TEXT("cg_trueShotgun"), TEXT("cg_plasmaStyle"), TEXT("cg_trueLightning"),
		TEXT("cg_lightningImpactCap"), TEXT("cg_predictLocalRailShots"), TEXT("color1"), TEXT("color2"),
		TEXT("r_railWidth"), TEXT("r_railCoreWidth"), TEXT("r_railSegmentLength"),
		TEXT("cg_crosshairX"), TEXT("cg_crosshairY"), TEXT("cg_crosshairHealth"), TEXT("cg_crosshairPulse"), TEXT("cg_drawCrosshairNames"),
		TEXT("cg_drawCrosshairNamesOpacity"), TEXT("cg_enemyCrosshairNames"), TEXT("cg_enemyCrosshairNamesOpacity"), TEXT("cg_teammateCrosshairNames"),
		TEXT("cg_teammateCrosshairNamesOpacity"), TEXT("cg_teammateNames"), TEXT("cg_damagePlum"), TEXT("cg_damagePlumColorStyle"), TEXT("cg_scorePlums"),
		TEXT("cg_drawAttacker"), TEXT("cg_drawItemPickups"), TEXT("cg_drawRewards"), TEXT("cg_drawFragMessages"), TEXT("cg_drawStatus"),
		TEXT("cg_autoswitch"), TEXT("cg_switchOnEmpty"), TEXT("cg_switchToEmpty"), TEXT("cg_zoomOutOnDeath"),
		TEXT("cg_shadows"), TEXT("cg_brassTime"), TEXT("cg_smoke_SG"), TEXT("cg_smokeRadius_haste"), TEXT("cg_smokeRadius_flight"), TEXT("cg_smokeRadius_dust"),
		TEXT("cg_smokeRadius_NG"), TEXT("cg_smokeGrowth_RL"), TEXT("cg_smokeGrowth_GL"), TEXT("cg_bubbleTrail"), TEXT("s_ambient"),
		TEXT("cg_announcer"), TEXT("cg_announcerRewardsVO"), TEXT("cg_announcerLeadsVO"), TEXT("cg_announcerTiesVO"), TEXT("cg_announcerLastStandingVO"),
		TEXT("cg_levelTimerDirection"), TEXT("cg_drawInputCmds"), TEXT("cg_drawInputCmdsSize"), TEXT("cg_drawInputCmdsX"), TEXT("cg_drawInputCmdsY"),
		TEXT("cg_powerupPOIs"), TEXT("cg_poiMaxWidth"), TEXT("cg_poiMinWidth"), TEXT("cg_drawSprites"), TEXT("cg_drawSpriteSelf"), TEXT("cg_grenadeEnemyColor"),
		TEXT("cg_grenadeTeamColor"), TEXT("cg_weaponColor_grenade"), TEXT("cg_forceEnemyWeaponColor"), TEXT("cg_forceTeamWeaponColor"), TEXT("m_filter"), TEXT("cl_run"),
		TEXT("cg_teammatePOIsMaxWidth"), TEXT("cg_teammatePOIsMinWidth"), TEXT("cg_drawHitFriendTime"), TEXT("cg_drawDeadFriendTime"), TEXT("cg_drawTeamOverlay"),
		TEXT("cg_drawTeamOverlayOpacity"), TEXT("cg_drawTeamOverlaySize"), TEXT("cg_drawTeamOverlayX"), TEXT("cg_drawTeamOverlayY"), TEXT("cg_selfOnTeamOverlay"),
		TEXT("cg_preferredStartingWeapons"), TEXT("cg_forceRedTeamModel"), TEXT("cg_forceBlueTeamModel"), TEXT("cg_drawCrosshairTeamHealth"),
		TEXT("cg_drawCrosshairTeamHealthSize"), TEXT("cg_forceDrawCrosshair"), TEXT("cl_timeNudge"),
		TEXT("ui_hostMap"), TEXT("ui_hostFactory"), TEXT("cl_importLowDetail"), TEXT("cl_voice"), TEXT("s_voiceVolume"), TEXT("name"),
	};
	// saved to video.cfg
	const TCHAR* const VideoCvars[] = {
		TEXT("r_customWidth"), TEXT("r_customHeight"), TEXT("r_fullscreen"), TEXT("r_swapInterval"), TEXT("r_oneFrameThreadLag"), TEXT("r_mapChunks"), TEXT("com_maxfps"), TEXT("r_exposure"), TEXT("r_gamma"),
		TEXT("r_mapOverBrightBits"), TEXT("r_overBrightBits"), TEXT("r_picmip"), TEXT("r_textureMode"), TEXT("r_ambientScale"), TEXT("r_fastSky"),
		TEXT("r_fastSkyColor"), TEXT("r_dynamicLight"), TEXT("r_antiAlias"), TEXT("r_renderScale"), TEXT("r_quality"), TEXT("r_graphicsPreset"), TEXT("r_bloom"),
		TEXT("r_bloomIntensity"), TEXT("r_saturation"), TEXT("r_contrast"), TEXT("r_sharpen"), TEXT("r_anisotropy"), TEXT("r_dynamicLightScale"),
		TEXT("r_vertexLight"), TEXT("r_lodBias"), TEXT("r_intensity"), TEXT("r_mapOverBrightCap"), TEXT("r_enablePostProcess"), TEXT("r_enableColorCorrect"),
		TEXT("r_bloomBrightThreshold"), TEXT("r_bloomBlurRadius"), TEXT("r_bloomBlurScale"), TEXT("r_bloomBlurFalloff"), TEXT("r_bloomPasses"),
		TEXT("r_bloomSaturation"), TEXT("r_bloomSceneIntensity"), TEXT("r_bloomSceneSaturation"), TEXT("r_sceneIntensity"), TEXT("r_sceneSaturation"),
		TEXT("cg_vignette"), TEXT("r_teleporterFlash"), TEXT("r_hdTextures"), TEXT("r_ue5Graphics"), TEXT("r_ue5Specular"), TEXT("r_lumenSun"), TEXT("r_lumenRayTracing"), TEXT("r_lumenSunIntensity"), TEXT("r_lumenBaked"), TEXT("r_hdWeaponTextures"), TEXT("cg_menuMusic"), TEXT("sv_hostname"), TEXT("sv_maxclients"), TEXT("r_hdTextureSize"), TEXT("r_hdRelief"), TEXT("r_hdShadows"),
		TEXT("r_realism"), TEXT("r_realismMotionBlur"), TEXT("r_realismDOF"), TEXT("r_realismGrain"), TEXT("r_realismLens"), TEXT("r_realismGodrays"), TEXT("r_realismShake"),
	};
	const TCHAR* const ArchiveSection = TEXT("QL.Archive");

	struct FMoveCvar
	{
		IConsoleVariable* Var = nullptr;
		float QMove::MoveSettings::* Field = nullptr;
		bool bPresetValue = false;
	};
	TArray<FMoveCvar> MoveCvars;

	struct FWeaponCvar
	{
		IConsoleVariable* Var = nullptr;
		float QMove::WeaponSettings::* Field = nullptr;
	};
	TArray<FWeaponCvar> WeaponCvars;

	void ApplyPresetValues(QMove::Preset Preset)
	{
		QMove::MoveSettings Values;
		QLCvars::ReadMoveSettings(Values);
		QMove::ApplyPreset(Preset, Values);

		for (const FMoveCvar& C : MoveCvars)
		{
			if (C.bPresetValue)
			{
				C.Var->Set(Values.*(C.Field), ECVF_SetByConsole);
			}
		}
		UE_LOG(LogQL, Display, TEXT("pm_preset %s applied"), ANSI_TO_TCHAR(QMove::PresetName(Preset)));
	}

	void ApplyPresetToCvars(IConsoleVariable* PresetVar)
	{
		QMove::Preset Preset;
		if (!QMove::ParsePreset(TCHAR_TO_ANSI(*PresetVar->GetString()), Preset))
		{
			UE_LOG(LogQL, Warning, TEXT("pm_preset: unknown preset '%s' (use VQL or PQL)"), *PresetVar->GetString());
			return;
		}
		ApplyPresetValues(Preset);
	}

	// r_quality: a changed preset sets its picture values (the first call after loading the configs only notes it)
	void ApplyQualityPreset()
	{
		static int32 Applied = -1;
		static bool bApplying = false;
		const int32 Quality = FMath::Clamp(CVarQuality.GetValueOnGameThread(), 0, 2);
		if (bApplying || Quality == Applied)
		{
			return;
		}
		const bool bFirst = Applied < 0;
		Applied = Quality;
		if (bFirst)
		{
			return;
		}
		struct FPreset { float Bloom, Saturation, Contrast, Sharpen, AntiAlias, RenderScale; int32 Aniso, DynamicLight; };
		static const FPreset Presets[] = {
			{ 0.675f, 1.f, 1.f, 0.f, 1.f, 100.f, 0, 1 },     // normal
			{ 1.0f, 1.12f, 1.06f, 0.6f, 2.f, 100.f, 8, 2 },  // enhanced (TAA: TSR failed to create its shader on this PC)
			{ 1.2f, 1.18f, 1.1f, 0.8f, 2.f, 150.f, 16, 2 },  // maximum
		};
		const FPreset& P = Presets[Quality];
		bApplying = true;
		CVarBloom->Set(1, ECVF_SetByConsole);
		CVarBloomIntensity->Set(P.Bloom, ECVF_SetByConsole);
		CVarSaturation->Set(P.Saturation, ECVF_SetByConsole);
		CVarContrast->Set(P.Contrast, ECVF_SetByConsole);
		CVarSharpen->Set(P.Sharpen, ECVF_SetByConsole);
		CVarAntiAlias->Set(static_cast<int32>(P.AntiAlias), ECVF_SetByConsole);
		CVarRenderScale->Set(P.RenderScale, ECVF_SetByConsole);
		CVarAnisotropy->Set(P.Aniso, ECVF_SetByConsole);
		CVarDynamicLight->Set(P.DynamicLight, ECVF_SetByConsole);
		bApplying = false;
		UE_LOG(LogQL, Display, TEXT("r_quality %d applied"), Quality);
	}

	// r_graphicsPreset: a changed preset sets its list of cvars once (the first call after loading the configs only notes
	// it); everything stays adjustable afterwards
	void ApplyGraphicsPreset()
	{
		static int32 Applied = -2;
		const int32 Preset = FMath::Clamp(CVarGraphicsPreset.GetValueOnGameThread(), -1, 4);
		if (Preset == Applied)
		{
			return;
		}
		const bool bFirst = Applied == -2;
		Applied = Preset;
		if (bFirst || Preset < 0)
		{
			return;
		}
		// competitive, Quake Live, nice, maximum, maximum with everything on (user 23.11.: "eine neue Video-Voreinstellung
		// fuer Maximum"); nullptr = left as it is. 0 - 3 set the options only 4 turns on back to their defaults, so going
		// back from 4 really turns them off.
		struct FSetting { const TCHAR* Name; const TCHAR* Values[5]; };
		static const FSetting Settings[] = {
			{ TEXT("r_vertexLight"),      { TEXT("1"), TEXT("0"), TEXT("0"), TEXT("0"), TEXT("0") } },
			{ TEXT("r_picmip"),           { TEXT("2"), TEXT("0"), TEXT("0"), TEXT("0"), TEXT("0") } },
			{ TEXT("r_fastSky"),          { TEXT("1"), TEXT("0"), TEXT("0"), TEXT("0"), TEXT("0") } },
			{ TEXT("r_hdTextures"),       { TEXT("0"), TEXT("0"), TEXT("1"), TEXT("1"), TEXT("1") } },
			{ TEXT("r_hdWeaponTextures"), { TEXT("0"), TEXT("0"), TEXT("1"), TEXT("1"), TEXT("1") } },
			{ TEXT("r_dynamicLight"),     { TEXT("1"), TEXT("1"), TEXT("2"), TEXT("2"), TEXT("2") } },
			{ TEXT("cg_shadows"),         { TEXT("0"), TEXT("1"), TEXT("1"), TEXT("1"), TEXT("1") } },
			{ TEXT("cg_brassTime"),       { TEXT("0"), TEXT("2500"), TEXT("2500"), TEXT("4000"), TEXT("4000") } },
			{ TEXT("cg_smoke_SG"),        { TEXT("0"), TEXT("1"), TEXT("1"), TEXT("1"), TEXT("1") } },
			{ TEXT("cg_marks"),           { TEXT("0"), TEXT("1"), TEXT("1"), TEXT("1"), TEXT("1") } },
			{ TEXT("cg_gibs"),            { TEXT("0"), TEXT("1"), TEXT("1"), TEXT("1"), TEXT("1") } },
			{ TEXT("cg_bubbleTrail"),     { TEXT("0"), TEXT("1"), TEXT("1"), TEXT("1"), TEXT("1") } },
			{ TEXT("cg_simpleItems"),     { TEXT("1"), TEXT("0"), TEXT("0"), TEXT("0"), TEXT("0") } },
			{ TEXT("r_ue5Graphics"),      { TEXT("0"), TEXT("0"), TEXT("0"), TEXT("0"), TEXT("1") } },
			{ TEXT("r_lumenSun"),         { TEXT("0"), TEXT("0"), TEXT("0"), TEXT("0"), TEXT("1") } },
			{ TEXT("r_lumenRayTracing"),  { nullptr, nullptr, nullptr, nullptr, TEXT("1") } },
			{ TEXT("r_hdShadows"),        { TEXT("0"), TEXT("0"), TEXT("0"), TEXT("0"), TEXT("1") } },
			{ TEXT("r_hdTextureSize"),    { nullptr, nullptr, nullptr, nullptr, TEXT("2048") } },
			{ TEXT("r_lodBias"),          { nullptr, nullptr, nullptr, nullptr, TEXT("-3") } }, // a model choice of its own: 0 - 3 keep it
		};
		const TCHAR* Quality[] = { TEXT("0"), TEXT("0"), TEXT("1"), TEXT("2"), TEXT("2") };
		CVarQuality->Set(Quality[Preset], ECVF_SetByConsole);
		ApplyQualityPreset(); // its picture values first, the preset's own list may override them
		for (const FSetting& Setting : Settings)
		{
			IConsoleVariable* Var = Setting.Values[Preset] ? IConsoleManager::Get().FindConsoleVariable(Setting.Name) : nullptr;
			if (Var)
			{
				Var->Set(Setting.Values[Preset], ECVF_SetByConsole);
			}
		}
		if (Preset == 0)
		{
			CVarBloom->Set(0, ECVF_SetByConsole);
			CVarAntiAlias->Set(0, ECVF_SetByConsole);
		}
		UE_LOG(LogQL, Display, TEXT("r_graphicsPreset %d applied (map settings from the next map load)"), Preset);
	}

	void SyncEngineSettings()
	{
		ApplyGraphicsPreset();
		ApplyQualityPreset();
		// sound: volume, and whether the game goes quiet when its window is not in front
		const float Unfocused = CVarMuteUnfocused.GetValueOnGameThread() ? 0.f : 1.f;
		if (FApp::GetUnfocusedVolumeMultiplier() != Unfocused)
		{
			FApp::SetUnfocusedVolumeMultiplier(Unfocused);
		}
		if (FAudioDevice* Audio = GEngine ? GEngine->GetMainAudioDeviceRaw() : nullptr)
		{
			Audio->SetTransientPrimaryVolume(FMath::Clamp(CVarVolume.GetValueOnGameThread(), 0.f, 1.f));
		}
		if (IConsoleVariable* MaxFps = IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS")))
		{
			const float Wanted = static_cast<float>(FMath::Max(0, CVarMaxFps.GetValueOnGameThread()));
			if (MaxFps->GetFloat() != Wanted)
			{
				MaxFps->Set(Wanted, ECVF_SetByConsole);
			}
		}
		// picture: r_gamma (the display gamma, 2.2 = 1), edge smoothing, render scale
		if (GEngine)
		{
			GEngine->DisplayGamma = 2.2f * FMath::Clamp(CVarGamma.GetValueOnGameThread(), 0.5f, 3.f);
		}
		auto SetEngineCvar = [](const TCHAR* Name, float Value)
		{
			if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
			{
				if (Var->GetFloat() != Value)
				{
					Var->Set(Value, ECVF_SetByConsole);
				}
			}
		};
		// none, FXAA, TAA; 3 (TSR) is drawn as TAA: TSR's shader could not be created on the user's PC (fatal crash)
		static const float Methods[] = { 0.f, 1.f, 2.f, 2.f };
		SetEngineCvar(TEXT("r.AntiAliasingMethod"), Methods[FMath::Clamp(CVarAntiAlias.GetValueOnGameThread(), 0, 3)]);
		SetEngineCvar(TEXT("r.ScreenPercentage"), FMath::Clamp(CVarRenderScale.GetValueOnGameThread(), 25.f, 200.f));
		SetEngineCvar(TEXT("r.OneFrameThreadLag"), CVarOneFrameThreadLag.GetValueOnGameThread() != 0 ? 1.f : 0.f);
		SetEngineCvar(TEXT("r.Tonemapper.Sharpen"), FMath::Clamp(CVarSharpen.GetValueOnGameThread(), 0.f, 4.f));
		if (CVarAnisotropy.GetValueOnGameThread() > 0)
		{
			SetEngineCvar(TEXT("r.MaxAnisotropy"), static_cast<float>(FMath::Clamp(CVarAnisotropy.GetValueOnGameThread(), 1, 16)));
		}
		QLCvars::ApplyVideoMode();
	}

	void SaveArchivedCvars()
	{
		// baseq3/settings.cfg and video.cfg (automated test runs never overwrite the player's settings)
		QLConfig::SaveIfChanged();
	}

	void OnAnyCvarChanged()
	{
		SyncEngineSettings();
		SaveArchivedCvars();
	}

	FAutoConsoleVariableSink CvarSink(FConsoleCommandDelegate::CreateStatic(&OnAnyCvarChanged));
}

namespace QLCvars
{
	void Register()
	{
		if (MoveCvars.Num() > 0)
		{
			return;
		}

		const QMove::MoveSettings Defaults; // preset VQL
		int32 Count = 0;
		const QMove::CvarBinding* Bindings = QMove::GetCvarBindings(Count);
		for (int32 I = 0; I < Count; ++I)
		{
			const QMove::CvarBinding& B = Bindings[I];
			const FString Name = ANSI_TO_TCHAR(B.Name);
			IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*Name);
			if (!Var)
			{
				Var = IConsoleManager::Get().RegisterConsoleVariable(*Name, Defaults.*(B.Field), ANSI_TO_TCHAR(B.Help), ECVF_Default);
			}
			MoveCvars.Add({ Var, B.Field, B.bPresetValue });
		}

		const QMove::WeaponSettings WeaponDefaults; // Quake Live
		const QMove::WeaponCvarBinding* WeaponBindings = QMove::GetWeaponCvarBindings(Count);
		for (int32 I = 0; I < Count; ++I)
		{
			const QMove::WeaponCvarBinding& B = WeaponBindings[I];
			const FString Name = ANSI_TO_TCHAR(B.Name);
			IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*Name);
			if (!Var)
			{
				Var = IConsoleManager::Get().RegisterConsoleVariable(*Name, WeaponDefaults.*(B.Field), ANSI_TO_TCHAR(B.Help), ECVF_Default);
			}
			WeaponCvars.Add({ Var, B.Field });
		}

		CVarPreset->SetOnChangedCallback(FConsoleVariableDelegate::CreateStatic(&ApplyPresetToCvars));

		// the saved client settings: baseq3/video.cfg and settings.cfg (Quake configs, also the key binds); the
		// first time the old values from GameUserSettings.ini
		for (const TCHAR* Name : ArchivedCvars)
		{
			QLConfig::RegisterArchived(Name, false);
		}
		for (const TCHAR* Name : VideoCvars)
		{
			QLConfig::RegisterArchived(Name, true);
		}
		QLOptions::RegisterArchived();
		if (!QLConfig::LoadAtStartup())
		{
			for (const TCHAR* Name : ArchivedCvars)
			{
				FString Saved;
				IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name);
				if (Var && GConfig->GetString(ArchiveSection, Name, Saved, GGameUserSettingsIni))
				{
					Var->Set(*Saved, ECVF_SetByConsole);
				}
			}
		}
		SyncEngineSettings();
	}

	void ReadMoveSettings(QMove::MoveSettings& Out)
	{
		for (const FMoveCvar& C : MoveCvars)
		{
			Out.*(C.Field) = C.Var->GetFloat();
		}
	}

	void ReadWeaponSettings(QMove::WeaponSettings& Out)
	{
		for (const FWeaponCvar& C : WeaponCvars)
		{
			Out.*(C.Field) = C.Var->GetFloat();
		}
	}

	FQLRules GetRules()
	{
		FQLRules R;
		R.DmFlags = static_cast<uint32>(CVarDmFlags.GetValueOnGameThread());
		R.bFriendlyFire = CVarFriendlyFire.GetValueOnGameThread() != 0;
		R.MaxHealth = FMath::Max(1, CVarStartingHealth.GetValueOnGameThread());
		R.HealthBonus = CVarStartingHealthBonus.GetValueOnGameThread();
		R.StartingArmor = CVarStartingArmor.GetValueOnGameThread();
		R.StartingWeapons = static_cast<uint32>(CVarStartingWeapons.GetValueOnGameThread()) & 0xFF;
		const int32 Ammo[] = { 0, -1, CVarAmmoMg.GetValueOnGameThread(), CVarAmmoSg.GetValueOnGameThread(), CVarAmmoGl.GetValueOnGameThread(),
			CVarAmmoRl.GetValueOnGameThread(), CVarAmmoLg.GetValueOnGameThread(), CVarAmmoRg.GetValueOnGameThread(), CVarAmmoPg.GetValueOnGameThread() };
		for (int32 I = 0; I < QMove::NumWeaponSlots; ++I)
		{
			R.StartingAmmo[I] = Ammo[I];
		}
		R.bInfiniteAmmo = CVarInfiniteAmmo.GetValueOnGameThread() != 0;
		R.Vampiric = FMath::Max(0.f, CVarVampiric.GetValueOnGameThread());
		R.bAllowKill = CVarAllowKill.GetValueOnGameThread() != 0;
		R.MaxRewindMs = FMath::Max(0, CVarMaxRewind.GetValueOnGameThread());
		R.bSpawnWeapons = CVarSpawnWeapons.GetValueOnGameThread() != 0;
		R.bSpawnHealth = CVarSpawnHealth.GetValueOnGameThread() != 0;
		R.bSpawnArmor = CVarSpawnArmor.GetValueOnGameThread() != 0;
		R.bSpawnAmmo = CVarSpawnAmmo.GetValueOnGameThread() != 0;
		R.bSpawnPowerups = CVarSpawnPowerups.GetValueOnGameThread() != 0;
		R.ItemHeight = FMath::Clamp(CVarItemHeight.GetValueOnGameThread(), 15.f, 64.f);
		R.WeaponRespawnMs = FMath::Max(0.f, CVarWeaponRespawn.GetValueOnGameThread()) * 1000.0;
		R.bPowerupStartDelay = CVarPowerupStartDelay.GetValueOnGameThread() != 0;
		R.FragLimit = FMath::Max(0, CVarFragLimit.GetValueOnGameThread());
		R.TimeLimit = FMath::Max(0, CVarTimeLimit.GetValueOnGameThread());
		R.bOvertime = CVarOvertime.GetValueOnGameThread() != 0;
		R.bDoWarmup = CVarDoWarmup.GetValueOnGameThread() != 0;
		R.WarmupReadyPercent = FMath::Clamp(CVarWarmupReady.GetValueOnGameThread(), 0.f, 1.f);
		R.CountdownSeconds = FMath::Clamp(CVarCountdown.GetValueOnGameThread(), 0.f, 60.f);
		R.ForceRespawnSeconds = FMath::Max(0.f, CVarForceRespawn.GetValueOnGameThread());
		R.TeamSize = FMath::Max(0, CVarTeamSize.GetValueOnGameThread());
		R.RoundLimit = FMath::Max(0, CVarRoundLimit.GetValueOnGameThread());
		R.RoundTimeLimit = FMath::Max(0, CVarRoundTimeLimit.GetValueOnGameThread());
		R.RoundWarmupDelayMs = FMath::Clamp(CVarRoundWarmupDelay.GetValueOnGameThread(), 0, 60000);
		R.bRoundDrawLivingCount = CVarRoundDrawLiving.GetValueOnGameThread() != 0;
		R.bRoundDrawHealthCount = CVarRoundDrawHealth.GetValueOnGameThread() != 0;
		R.bBattleRoyale = CVarBrEnable.GetValueOnGameThread() != 0;
		R.BrWinRounds = FMath::Max(1, CVarBrWinRounds.GetValueOnGameThread());
		R.BrLast2Damage = FMath::Max(0, CVarBrLast2Damage.GetValueOnGameThread());
		R.BrDamageDelay = FMath::Max(1, CVarBrDamageDelay.GetValueOnGameThread());
		R.BrSlapAfterPeriods = FMath::Max(0, CVarBrSlapAfter.GetValueOnGameThread());
		R.BrHalfTimePeriods = FMath::Max(0, CVarBrHalfTime.GetValueOnGameThread());
		return R;
	}

	bool DrawGun() { return CVarDrawGun.GetValueOnGameThread() != 0; }
	int32 DrawGunMode()
	{
		const int32 Mode = FMath::Clamp(CVarDrawGun.GetValueOnGameThread(), 0, 3);
		// r_realism: a see-through gun cannot be mirror-like metal: transparent (3) is drawn as normal (1) in that mode
		return Mode == 3 && Realism() ? 1 : Mode;
	}
	int32 LightningStyle() { return FMath::Clamp(CVarLightningStyle.GetValueOnGameThread(), 1, 6); }
	int32 EnemyLightningStyle()
	{
		const int32 Style = CVarEnemyLightningStyle.GetValueOnGameThread();
		return Style >= 1 ? FMath::Min(Style, 6) : LightningStyle();
	}
	bool LightningImpact() { return CVarLightningImpact.GetValueOnGameThread() != 0; }
	int32 RailStyle() { return FMath::Clamp(CVarRailStyle.GetValueOnGameThread(), 1, 2); }
	float RailTrailSeconds() { return FMath::Clamp(CVarRailTrailTime.GetValueOnGameThread(), 50, 5000) / 1000.f; }
	bool MuzzleFlash() { return CVarMuzzleFlash.GetValueOnGameThread() != 0; }
	bool ProjectileTrails() { return CVarNoProjectileTrail.GetValueOnGameThread() == 0; }
	float SmokeRadiusRL() { return FMath::Clamp(CVarSmokeRadiusRL.GetValueOnGameThread(), 0.f, 64.f); }
	float SmokeRadiusGL() { return FMath::Clamp(CVarSmokeRadiusGL.GetValueOnGameThread(), 0.f, 128.f); }
	bool Marks() { return CVarMarks.GetValueOnGameThread() != 0; }
	float MarkSeconds() { return FMath::Clamp(CVarImpactMarkTime.GetValueOnGameThread(), 100, 600000) / 1000.f; }
	bool Blood() { return CVarBlood.GetValueOnGameThread() != 0; }
	bool Gibs() { return CVarGibs.GetValueOnGameThread() != 0; }
	int32 GibStyle() { return FMath::Clamp(CVarGibStyle.GetValueOnAnyThread(), 0, 3); }
	bool PixelWeapons() { return CVarPixelWeapons.GetValueOnGameThread() != 0; }
	FString ScreenDamage() { return CVarScreenDamage.GetValueOnGameThread(); }
	float ScreenDamageAlpha() { return FMath::Clamp(CVarScreenDamageAlpha.GetValueOnGameThread(), 0, 255) / 255.f; }
	FString ScreenDamageSelf() { return CVarScreenDamageSelf.GetValueOnGameThread(); }
	FString ScreenDamageTeam() { return CVarScreenDamageTeam.GetValueOnGameThread(); }
	float ScreenDamageAlphaTeam() { return FMath::Clamp(CVarScreenDamageAlphaTeam.GetValueOnGameThread(), 0, 255) / 255.f; }
	float DamageFlash() { return FMath::Clamp(CVarDamageFlash.GetValueOnGameThread(), 0.f, 1.f); }
	FString DamageFlashColor() { return CVarDamageFlashColor.GetValueOnGameThread(); }
	bool DamageIndicator() { return CVarDamageIndicator.GetValueOnGameThread() != 0; }
	int32 HitBeep() { return FMath::Clamp(CVarHitBeep.GetValueOnGameThread(), 0, 3); }
	int32 KillBeep() { return FMath::Clamp(CVarKillBeep.GetValueOnGameThread(), 0, 8); }
	float KillBeepVolume() { return FMath::Clamp(CVarKillBeepVolume.GetValueOnGameThread(), 0.f, 1.f); }
	float AnnouncerVolume() { return FMath::Clamp(CVarAnnouncerVolume.GetValueOnGameThread(), 0.f, 1.f); }
	int32 WeaponBar() { return FMath::Clamp(CVarWeaponBar.GetValueOnGameThread(), 0, 4); }
	bool DrawFullWeaponBar() { return CVarDrawFullWeaponBar.GetValueOnGameThread() != 0; }
	int32 ItemFx() { return CVarItemFx.GetValueOnGameThread(); }
	FVector GunOffset() { return FVector(CVarGunX.GetValueOnGameThread(), -CVarGunY.GetValueOnGameThread(), CVarGunZ.GetValueOnGameThread()); }
	bool HDWeaponTextures() { return CVarHDWeaponTextures.GetValueOnAnyThread() != 0; }
	bool HDTextures() { return CVarHDTextures.GetValueOnGameThread() != 0; }
	float UE5Specular() { return FMath::Clamp(CVarUE5Specular.GetValueOnGameThread(), 0.f, 3.f); }
	int32 UE5Graphics() { return FMath::Max(FMath::Clamp(CVarUE5Graphics.GetValueOnGameThread(), 0, 1), LumenSun() ? 1 : 0); }
	// r_realism builds on the UE5 graphics and the Lumen sun (maps with a sky)
	bool LumenSun() { return CVarLumenSun.GetValueOnGameThread() != 0 || Realism(); }
	bool Realism() { return CVarRealism.GetValueOnGameThread() != 0; }
	float RealismMotionBlur() { return FMath::Clamp(CVarRealismMotionBlur.GetValueOnGameThread(), 0.f, 1.f); }
	bool RealismDOF() { return CVarRealismDOF.GetValueOnGameThread() != 0; }
	float RealismGrain() { return FMath::Clamp(CVarRealismGrain.GetValueOnGameThread(), 0.f, 1.f); }
	float RealismLens() { return FMath::Clamp(CVarRealismLens.GetValueOnGameThread(), 0.f, 1.f); }
	bool RealismGodrays() { return CVarRealismGodrays.GetValueOnGameThread() != 0; }
	float RealismShake() { return FMath::Clamp(CVarRealismShake.GetValueOnGameThread(), 0.f, 1.f); }
	bool LumenRayTracing() { return CVarLumenRayTracing.GetValueOnGameThread() != 0; }
	float LumenSunIntensity() { return FMath::Clamp(CVarLumenSunIntensity.GetValueOnGameThread(), 0.f, 200.f); }
	float LumenBaked() { return FMath::Clamp(CVarLumenBaked.GetValueOnGameThread(), 0.f, 1.f); }
	int32 HDTextureSize() { return FMath::Clamp(FMath::RoundUpToPowerOfTwo(FMath::Max(CVarHDTextureSize.GetValueOnGameThread(), 256)), 256u, 4096u); }
	bool HDShadows() { return CVarHDShadows.GetValueOnGameThread() != 0; }
	float HDRelief() { return FMath::Clamp(CVarHDRelief.GetValueOnGameThread(), 0.f, 2.f); }
	int32 TimeNudge() { return FMath::Clamp(CVarTimeNudge.GetValueOnGameThread(), -50, 100); }
	FString ForceTeamColorModel(bool bRed) { return (bRed ? CVarForceRedTeamModel : CVarForceBlueTeamModel).GetValueOnGameThread().TrimStartAndEnd().ToLower(); }
	float CrosshairTeamHealth() { return CVarCrosshairTeamHealth.GetValueOnGameThread() ? FMath::Clamp(CVarCrosshairTeamHealthSize.GetValueOnGameThread(), 0.25f, 4.f) : 0.f; }
	bool ForceDrawCrosshair() { return CVarForceDrawCrosshair.GetValueOnGameThread() != 0; }
	FVector2D TeammatePOIWidth() { return FVector2D(FMath::Max(1.f, CVarTeammatePOIsMinWidth.GetValueOnGameThread()), FMath::Max(1.f, CVarTeammatePOIsMaxWidth.GetValueOnGameThread())); }
	float DrawHitFriendSeconds() { return FMath::Max(0.f, CVarDrawHitFriendTime.GetValueOnGameThread()) / 1000.f; }
	float DrawDeadFriendSeconds() { return FMath::Max(0.f, CVarDrawDeadFriendTime.GetValueOnGameThread()) / 1000.f; }
	bool DrawTeamOverlay() { return CVarDrawTeamOverlay.GetValueOnGameThread() != 0; }
	FVector4 TeamOverlay() { return FVector4(CVarTeamOverlayX.GetValueOnGameThread(), CVarTeamOverlayY.GetValueOnGameThread(), FMath::Clamp(CVarTeamOverlaySize.GetValueOnGameThread(), 0.05f, 1.f), FMath::Clamp(CVarTeamOverlayOpacity.GetValueOnGameThread(), 0.f, 1.f)); }
	bool SelfOnTeamOverlay() { return CVarSelfOnTeamOverlay.GetValueOnGameThread() != 0; }
	uint8 PreferredStartingWeapon(uint32 OwnedWeapons)
	{
		static const TCHAR* const Names[] = { TEXT(""), TEXT("g"), TEXT("mg"), TEXT("sg"), TEXT("gl"), TEXT("rl"), TEXT("lg"), TEXT("rg"), TEXT("pg") };
		TArray<FString> Wanted;
		CVarPreferredStartingWeapons.GetValueOnGameThread().ToLower().ParseIntoArrayWS(Wanted);
		for (const FString& Name : Wanted)
		{
			for (int32 W = 1; W < UE_ARRAY_COUNT(Names); ++W)
			{
				if (Name == Names[W] && (OwnedWeapons & QMove::WeaponBit(W))) // bit 0 = gauntlet (weapon 1)
				{
					return static_cast<uint8>(W);
				}
			}
		}
		return 0;
	}
	int32 Announcer() { return FMath::Clamp(CVarAnnouncer.GetValueOnGameThread(), 0, 3); }
	bool AnnouncerRewardsVO() { return CVarAnnouncerRewardsVO.GetValueOnGameThread() != 0; }
	bool AnnouncerLeadsVO() { return CVarAnnouncerLeadsVO.GetValueOnGameThread() != 0; }
	bool AnnouncerTiesVO() { return CVarAnnouncerTiesVO.GetValueOnGameThread() != 0; }
	bool AnnouncerLastStandingVO() { return CVarAnnouncerLastStandingVO.GetValueOnGameThread() != 0; }
	bool LevelTimerCountsDown() { return CVarLevelTimerDirection.GetValueOnGameThread() != 0; }
	bool DrawInputCmds() { return CVarDrawInputCmds.GetValueOnGameThread() != 0; }
	FVector InputCmdsPlace() { return FVector(CVarDrawInputCmdsX.GetValueOnGameThread(), CVarDrawInputCmdsY.GetValueOnGameThread(), FMath::Clamp(CVarDrawInputCmdsSize.GetValueOnGameThread(), 4.f, 96.f)); }
	int32 PowerupPOIs() { return CVarDrawSprites.GetValueOnGameThread() ? FMath::Clamp(CVarPowerupPOIs.GetValueOnGameThread(), 0, 2) : 0; }
	FVector2D POIWidth() { return FVector2D(FMath::Max(1.f, CVarPOIMinWidth.GetValueOnGameThread()), FMath::Max(1.f, CVarPOIMaxWidth.GetValueOnGameThread())); }
	bool DrawSprites() { return CVarDrawSprites.GetValueOnGameThread() != 0; }
	bool DrawSpriteSelf() { return CVarDrawSpriteSelf.GetValueOnGameThread() != 0; }
	FLinearColor GrenadeColor(int32 Whose)
	{
		// 0 own, 1 teammate, 2 enemy; white (or unparsable) = the grenade's own colors
		bool bOff = false;
		const FString& Value = Whose == 0 ? CVarWeaponColorGrenade.GetValueOnGameThread() : (Whose == 1 ? CVarGrenadeTeamColor.GetValueOnGameThread() : CVarGrenadeEnemyColor.GetValueOnGameThread());
		const FLinearColor C = ParseColor(Value, bOff);
		return bOff ? FLinearColor::White : C;
	}
	int32 ForceWeaponColor(bool bTeammate) { return bTeammate ? CVarForceTeamWeaponColor.GetValueOnGameThread() : CVarForceEnemyWeaponColor.GetValueOnGameThread(); }
	bool MouseFilter() { return CVarMouseFilter.GetValueOnGameThread() != 0; }
	bool Run() { return CVarRun.GetValueOnGameThread() != 0; }
	bool Shadows() { return CVarShadows.GetValueOnGameThread() != 0; }
	float BrassSeconds() { return FMath::Clamp(CVarBrassTime.GetValueOnGameThread(), 0, 20000) / 1000.f; }
	bool SmokeSG() { return CVarSmokeSG.GetValueOnGameThread() != 0; }
	float SmokeRadiusHaste() { return FMath::Clamp(CVarSmokeRadiusHaste.GetValueOnGameThread(), 0.f, 32.f); }
	float SmokeRadiusFlight() { return FMath::Clamp(CVarSmokeRadiusFlight.GetValueOnGameThread(), 0.f, 32.f); }
	float SmokeRadiusDust() { return FMath::Clamp(CVarSmokeRadiusDust.GetValueOnGameThread(), 0.f, 32.f); }
	float SmokeGrowthRL() { return FMath::Clamp(CVarSmokeGrowthRL.GetValueOnGameThread(), 0.f, 3.f); }
	float SmokeGrowthGL() { return FMath::Clamp(CVarSmokeGrowthGL.GetValueOnGameThread(), 0.f, 3.f); }
	bool BubbleTrail() { return CVarBubbleTrail.GetValueOnGameThread() != 0; }
	bool AmbientSounds() { return CVarAmbient.GetValueOnGameThread() != 0; }
	FVector2D CrosshairOffset() { return FVector2D(CVarCrosshairX.GetValueOnGameThread(), CVarCrosshairY.GetValueOnGameThread()); }
	bool CrosshairHealth() { return CVarCrosshairHealth.GetValueOnGameThread() != 0; }
	bool CrosshairPulse() { return CVarCrosshairPulse.GetValueOnGameThread() != 0; }
	float CrosshairNameOpacity(bool bTeammate)
	{
		if (!CVarDrawCrosshairNames.GetValueOnGameThread())
		{
			return 0.f;
		}
		const float Master = FMath::Clamp(CVarCrosshairNamesOpacity.GetValueOnGameThread(), 0.f, 1.f);
		if (bTeammate)
		{
			return CVarTeammateCrosshairNames.GetValueOnGameThread() ? Master * FMath::Clamp(CVarTeammateCrosshairNamesOpacity.GetValueOnGameThread(), 0.f, 1.f) : 0.f;
		}
		return CVarEnemyCrosshairNames.GetValueOnGameThread() ? Master * FMath::Clamp(CVarEnemyCrosshairNamesOpacity.GetValueOnGameThread(), 0.f, 1.f) : 0.f;
	}
	bool TeammateNames() { return CVarTeammateNames.GetValueOnGameThread() != 0; }
	bool DamagePlum(const TCHAR* WeaponName)
	{
		TArray<FString> Names;
		CVarDamagePlum.GetValueOnGameThread().ToLower().ParseIntoArrayWS(Names);
		return Names.Contains(WeaponName);
	}
	int32 DamagePlumColorStyle() { return CVarDamagePlumColorStyle.GetValueOnGameThread(); }
	bool ScorePlums() { return CVarScorePlums.GetValueOnGameThread() != 0; }
	bool DrawAttacker() { return CVarDrawAttacker.GetValueOnGameThread() != 0; }
	bool DrawItemPickups() { return CVarDrawItemPickups.GetValueOnGameThread() != 0; }
	bool DrawRewards() { return CVarDrawRewards.GetValueOnGameThread() != 0; }
	bool DrawFragMessages() { return CVarDrawFragMessages.GetValueOnGameThread() != 0; }
	bool DrawStatus() { return CVarDrawStatus.GetValueOnGameThread() != 0; }
	bool AutoSwitch() { return CVarAutoSwitch.GetValueOnGameThread() != 0; }
	bool SwitchOnEmpty() { return CVarSwitchOnEmpty.GetValueOnGameThread() != 0; }
	bool SwitchToEmpty() { return CVarSwitchToEmpty.GetValueOnGameThread() != 0; }
	bool ZoomOutOnDeath() { return CVarZoomOutOnDeath.GetValueOnGameThread() != 0; }
	bool VertexLight() { return CVarVertexLight.GetValueOnGameThread() != 0; }
	bool SmoothModels() { return CVarLodBias.GetValueOnGameThread() <= -3; }
	bool Fullbright() { return CVarFullbright.GetValueOnGameThread() != 0; }
	float Intensity() { return FMath::Clamp(CVarIntensity.GetValueOnGameThread(), 0.5f, 4.f); }
	int32 MapOverBrightCap() { return FMath::Clamp(CVarMapOverBrightCap.GetValueOnGameThread(), 0, 255); }
	bool PostProcess() { return CVarEnablePostProcess.GetValueOnGameThread() != 0; }
	bool ColorCorrect() { return CVarEnableColorCorrect.GetValueOnGameThread() != 0; }
	FQLBloom Bloom()
	{
		FQLBloom B;
		B.Threshold = FMath::Clamp(CVarBloomBrightThreshold.GetValueOnGameThread(), 0.f, 4.f);
		B.Size = FMath::Clamp(CVarBloomBlurRadius.GetValueOnGameThread(), 0.f, 32.f) / 5.f * FMath::Clamp(CVarBloomBlurScale.GetValueOnGameThread(), 0.1f, 4.f)
			* FMath::Lerp(1.4f, 0.8f, FMath::Clamp(CVarBloomBlurFalloff.GetValueOnGameThread(), 0.f, 1.f)) / 0.95f;
		B.Passes = FMath::Clamp(CVarBloomPasses.GetValueOnGameThread(), 1, 4);
		B.Saturation = FMath::Clamp(CVarBloomSaturation.GetValueOnGameThread(), 0.f, 1.f);
		B.SceneIntensity = FMath::Clamp(CVarBloomSceneIntensity.GetValueOnGameThread(), 0.f, 4.f);
		B.SceneSaturation = FMath::Clamp(CVarBloomSceneSaturation.GetValueOnGameThread(), 0.f, 2.f);
		return B;
	}
	float SceneIntensity() { return FMath::Clamp(CVarSceneIntensity.GetValueOnGameThread(), 0.f, 4.f); }
	float SceneSaturation() { return FMath::Clamp(CVarSceneSaturation.GetValueOnGameThread(), 0.f, 2.f); }
	bool Vignette() { return CVarVignette.GetValueOnGameThread() != 0; }
	bool TeleporterFlash() { return CVarTeleporterFlash.GetValueOnGameThread() != 0; }
	float RailWidth() { return FMath::Clamp(CVarRailWidth.GetValueOnGameThread(), 1.f, 64.f); }
	float RailCoreWidth() { return FMath::Clamp(CVarRailCoreWidth.GetValueOnGameThread(), 1.f, 32.f); }
	float RailSegmentLength() { return FMath::Clamp(CVarRailSegmentLength.GetValueOnGameThread(), 4.f, 256.f); }
	float Bob() { return FMath::Clamp(CVarBob.GetValueOnGameThread(), 0.f, 1.f); }
	FVector3f ViewBob() { return FVector3f(FMath::Clamp(CVarBobUp.GetValueOnGameThread(), 0.f, 1.f), FMath::Clamp(CVarBobPitch.GetValueOnGameThread(), 0.f, 1.f), FMath::Clamp(CVarBobRoll.GetValueOnGameThread(), 0.f, 1.f)); }
	float PlayerLean() { return FMath::Clamp(CVarPlayerLean.GetValueOnGameThread(), 0.f, 1.f); }
	bool WaterWarp() { return CVarWaterWarp.GetValueOnGameThread() != 0; }
	bool DrawFriend() { return CVarDrawFriend.GetValueOnGameThread() != 0; }
	bool SimpleItems() { return CVarSimpleItems.GetValueOnGameThread() != 0; }
	float SimpleItemsRadius() { return FMath::Clamp(CVarSimpleItemsRadius.GetValueOnGameThread(), 8.f, 22.f); }
	bool SimpleItemsBob() { return CVarSimpleItemsBob.GetValueOnGameThread() != 0; }
	float SimpleItemsHeightOffset() { return CVarSimpleItemsHeightOffset.GetValueOnGameThread(); }
	bool ComBlood() { return CVarComBlood.GetValueOnGameThread() != 0; }
	bool ImpactSparks() { return CVarImpactSparks.GetValueOnGameThread() != 0 && CVarImpactSparksLifetime.GetValueOnGameThread() > 0.f; }
	float ImpactSparksLifetime() { return FMath::Clamp(CVarImpactSparksLifetime.GetValueOnGameThread(), 0.f, 1000.f) / 1000.f; }
	float ImpactSparksSize() { return FMath::Clamp(CVarImpactSparksSize.GetValueOnGameThread(), 2.f, 16.f); }
	float ImpactSparksVelocity() { return FMath::Clamp(CVarImpactSparksVelocity.GetValueOnGameThread(), -128.f, 128.f); }
	bool BuzzerSound() { return CVarBuzzerSound.GetValueOnGameThread() != 0; }
	bool PlayTeamVO() { return CVarPlayTeamVO.GetValueOnGameThread() != 0; }
	int32 DrawAmmoWarning() { return FMath::Clamp(CVarDrawAmmoWarning.GetValueOnGameThread(), 0, 2); }
	float LowAmmoPercentile()
	{
		// Quake Live takes 0.01-1; a percent value (15) like in some configs means 15 percent
		const float Value = CVarLowAmmoPercentile.GetValueOnGameThread();
		return FMath::Clamp(Value > 1.f ? Value / 100.f : Value, 0.f, 1.f);
	}
	int32 LowAmmoSound() { return FMath::Clamp(FMath::RoundToInt32(CVarLowAmmoSound.GetValueOnGameThread()), 0, 2); }
	int32 LowAmmoWeaponBar() { return FMath::Clamp(CVarLowAmmoWeaponBar.GetValueOnGameThread(), 0, 2); }
	bool DeadBodyDarken() { return CVarDeadBodyDarken.GetValueOnGameThread() != 0; }
	FLinearColor DeadBodyColor()
	{
		bool bOff = false;
		const FLinearColor C = ParseColor(CVarDeadBodyColor.GetValueOnGameThread(), bOff);
		return bOff ? FLinearColor(0.063f, 0.063f, 0.063f) : C;
	}
	bool TrueShotgun() { return CVarTrueShotgun.GetValueOnGameThread() != 0; }
	int32 PlasmaStyle() { return FMath::Clamp(CVarPlasmaStyle.GetValueOnGameThread(), 1, 2); }
	float TrueLightning() { return FMath::Clamp(CVarTrueLightning.GetValueOnGameThread(), 0.f, 1.f); }
	float LightningImpactCap() { return FMath::Max(0.f, CVarLightningImpactCap.GetValueOnGameThread()); }
	bool PredictLocalRailShots() { return CVarPredictLocalRailShots.GetValueOnGameThread() != 0; }
	int32 Color1() { return FMath::Clamp(CVarColor1.GetValueOnGameThread(), 1, 26); }
	int32 Color2() { return FMath::Clamp(CVarColor2.GetValueOnGameThread(), 1, 26); }
	FLinearColor ColorBar(int32 Index)
	{
		// Quake Live's color bar (cg_crosshairColor, color1, color2 1-26): around the hue circle from red, then white and grey
		if (Index >= 26)
		{
			return FLinearColor(0.5f, 0.5f, 0.5f);
		}
		if (Index == 25)
		{
			return FLinearColor::White;
		}
		static const float Anchors[][2] = { { 1.f, 0.f }, { 4.f, 30.f }, { 7.f, 60.f }, { 10.f, 90.f }, { 13.f, 120.f }, { 16.f, 180.f }, { 19.f, 240.f },
			{ 22.f, 280.f }, { 24.f, 320.f } };
		float Hue = 0.f;
		for (int32 I = 0; I + 1 < UE_ARRAY_COUNT(Anchors); ++I)
		{
			if (Index >= Anchors[I][0] && Index <= Anchors[I + 1][0])
			{
				Hue = FMath::GetMappedRangeValueClamped(FVector2f(Anchors[I][0], Anchors[I + 1][0]), FVector2f(Anchors[I][1], Anchors[I + 1][1]), static_cast<float>(Index));
			}
		}
		return FLinearColor(Hue, 1.f, 1.f).HSVToLinearRGB();
	}
	QMove::HitShape GetHitShape()
	{
		QMove::HitShape Shape;
		Shape.Type = FMath::Clamp(CVarHitboxes.GetValueOnGameThread(), 0, 2);
		return Shape;
	}
#if !UE_BUILD_SHIPPING
	int32 ShowHitboxes() { return CVarShowHitboxes.GetValueOnGameThread(); }
#else
	int32 ShowHitboxes() { return 0; } // not in the release
#endif
	int32 FlagReturnTime() { return FMath::Max(1, CVarFlagReturnTime.GetValueOnGameThread()); }
	int32 CaptureLimit() { return FMath::Max(0, CVarCaptureLimit.GetValueOnGameThread()); }
	int32 MercyLimit() { return FMath::Max(0, CVarMercyLimit.GetValueOnGameThread()); }
	bool MegaRespawnAfterBonus() { return CVarMegaAfterBonus.GetValueOnGameThread() != 0; }
	bool DropPowerups() { return CVarDropPowerups.GetValueOnGameThread() != 0; }
	bool Backflips() { return CVarBackflips.GetValueOnGameThread() != 0; }
	bool NoFootsteps() { return (GetRules().DmFlags & QMove::DmFlag::NoFootsteps) != 0 || GetPreset() == QMove::Preset::PQL; }
	float GunAlpha() { return FMath::Clamp(CVarGunAlpha.GetValueOnGameThread(), 0.05f, 1.f); }
	bool DrawOwnLegs() { return CVarDrawOwnLegs.GetValueOnGameThread() != 0; }
	bool MapChunks() { return CVarMapChunks.GetValueOnGameThread() != 0; }
	bool GunNoClip() { return CVarGunNoClip.GetValueOnGameThread() != 0; }
	bool OwnHitEffects() { return CVarOwnHitEffects.GetValueOnGameThread() != 0; }
	int32 BeamOrigin() { return FMath::Clamp(CVarBeamOrigin.GetValueOnGameThread(), 0, 2); }
	bool ThirdPerson() { return false; } // third person is disabled for now (not offered to players; cg_thirdPerson is ignored)
	float ThirdPersonRange() { return FMath::Clamp(CVarThirdPersonRange.GetValueOnGameThread(), 0.f, 1000.f); }
	float ThirdPersonAngle() { return CVarThirdPersonAngle.GetValueOnGameThread(); }
	float ThirdPersonHeight() { return FMath::Clamp(CVarThirdPersonHeight.GetValueOnGameThread(), -64.f, 256.f); }
	FString OwnModel()
	{
		const FString Model = CVarModel.GetValueOnGameThread().TrimStartAndEnd();
		return Model.IsEmpty() ? FString(TEXT("sarge")) : Model;
	}
	float AmbientScale() { return FMath::Clamp(CVarAmbientScale.GetValueOnGameThread(), 0.f, 255.f); }

	float MouseSensitivity(double CountsPerMs)
	{
		// Quake Live's acceleration: sensitivity + ((rate - offset) x accel)^(power - 1), capped by cl_mouseSensCap
		float Sens = CVarSensitivity.GetValueOnGameThread();
		const float Accel = CVarMouseAccel.GetValueOnGameThread();
		if (Accel > 0.f)
		{
			const double Rate = FMath::Max(0.0, CountsPerMs - CVarMouseAccelOffset.GetValueOnGameThread());
			const double Power = FMath::Max(1.0, static_cast<double>(CVarMouseAccelPower.GetValueOnGameThread()));
			Sens += static_cast<float>(FMath::Pow(Rate * Accel, Power - 1.0));
			const float Cap = CVarMouseSensCap.GetValueOnGameThread();
			if (Cap > 0.f)
			{
				Sens = FMath::Min(Sens, Cap);
			}
		}
		return Sens;
	}
	float ZoomFov() { return FMath::Clamp(CVarZoomFov.GetValueOnGameThread(), 5.f, 130.f); }
	bool ZoomToggle() { return CVarZoomToggle.GetValueOnGameThread() != 0; }
	float ZoomSensitivity() { return FMath::Clamp(CVarZoomSensitivity.GetValueOnGameThread(), 0.f, 2.f); }
	bool ZoomScaling() { return CVarZoomScaling.GetValueOnGameThread() != 0; }
	int32 DrawCrosshair() { return FMath::Clamp(CVarDrawCrosshair.GetValueOnGameThread(), 0, 29); }
	float CrosshairSize() { return FMath::Clamp(CVarCrosshairSize.GetValueOnGameThread(), 2.f, 100.f); }
	int32 CrosshairColor() { return FMath::Clamp(CVarCrosshairColor.GetValueOnGameThread(), 1, 26); }
	float CrosshairBrightness() { return FMath::Clamp(CVarCrosshairBrightness.GetValueOnGameThread(), 0.f, 1.f); }
	int32 CrosshairHitStyle() { return CVarCrosshairHitStyle.GetValueOnGameThread(); }
	int32 CrosshairHitColor() { return FMath::Clamp(CVarCrosshairHitColor.GetValueOnGameThread(), 1, 26); }
	float CrosshairHitSeconds() { return FMath::Clamp(CVarCrosshairHitTime.GetValueOnGameThread(), 10.f, 2000.f) / 1000.f; }
	bool Draw2D() { return CVarDraw2D.GetValueOnGameThread() != 0; }
	FString WeaponConfig(uint8 Weapon)
	{
		switch (static_cast<QMove::Weapon>(Weapon))
		{
		case QMove::Weapon::Gauntlet: return CVarWeaponConfigG.GetValueOnGameThread();
		case QMove::Weapon::Machinegun: return CVarWeaponConfigMG.GetValueOnGameThread();
		case QMove::Weapon::Shotgun: return CVarWeaponConfigSG.GetValueOnGameThread();
		case QMove::Weapon::GrenadeLauncher: return CVarWeaponConfigGL.GetValueOnGameThread();
		case QMove::Weapon::RocketLauncher: return CVarWeaponConfigRL.GetValueOnGameThread();
		case QMove::Weapon::LightningGun: return CVarWeaponConfigLG.GetValueOnGameThread();
		case QMove::Weapon::Railgun: return CVarWeaponConfigRG.GetValueOnGameThread();
		case QMove::Weapon::PlasmaGun: return CVarWeaponConfigPG.GetValueOnGameThread();
		default: return CVarWeaponConfig.GetValueOnGameThread();
		}
	}
	bool FastSky() { return CVarFastSky.GetValueOnGameThread() != 0; }
	FLinearColor FastSkyColor()
	{
		bool bOff = false;
		const FLinearColor C = ParseColor(CVarFastSkyColor.GetValueOnGameThread(), bOff);
		return bOff ? FLinearColor::Black : FLinearColor(C.R, C.G, C.B, 1.f);
	}
	bool DynamicLight() { return CVarDynamicLight.GetValueOnGameThread() != 0; }
	int32 DynamicLightMode() { return FMath::Clamp(CVarDynamicLight.GetValueOnGameThread(), 0, 2); }
	float DynamicLightScale() { return FMath::Clamp(CVarDynamicLightScale.GetValueOnGameThread(), 0.f, 4.f); }
	int32 Picmip() { return FMath::Clamp(CVarPicmip.GetValueOnGameThread(), 0, 10); }
	int32 TextureMode() { return FMath::Clamp(CVarTextureMode.GetValueOnGameThread(), 0, 2); }
	int32 Anisotropy() { return FMath::Clamp(CVarAnisotropy.GetValueOnGameThread(), 0, 16); }

	void ApplyVideoMode()
	{
		// resolution, window mode and VSync through the engine's user settings (which keep them too); only when
		// one of them changed since the last call: at the first call the engine has set the mode already, the
		// cvars take its values then
		UGameUserSettings* Settings = GEngine ? GEngine->GetGameUserSettings() : nullptr;
		if (!Settings || FApp::IsUnattended() || !FApp::CanEverRender())
		{
			return;
		}
		static FString Applied;
		if (Applied.IsEmpty())
		{
			const FIntPoint Res = Settings->GetScreenResolution();
			const FIntPoint Desktop = Settings->GetDesktopResolution();
			const EWindowMode::Type Mode = Settings->GetFullscreenMode();
			CVarCustomWidth->Set(Res == Desktop ? 0 : Res.X, ECVF_SetByConsole);
			CVarCustomHeight->Set(Res == Desktop ? 0 : Res.Y, ECVF_SetByConsole);
			CVarFullscreen->Set(Mode == EWindowMode::Windowed ? 0 : (Mode == EWindowMode::WindowedFullscreen ? 2 : 1), ECVF_SetByConsole);
			CVarSwapInterval->Set(Settings->IsVSyncEnabled() ? 1 : 0, ECVF_SetByConsole);
		}
		const int32 W = CVarCustomWidth.GetValueOnGameThread();
		const int32 H = CVarCustomHeight.GetValueOnGameThread();
		const int32 Full = FMath::Clamp(CVarFullscreen.GetValueOnGameThread(), 0, 2);
		const int32 VSync = CVarSwapInterval.GetValueOnGameThread() != 0 ? 1 : 0;
		const FString Wanted = FString::Printf(TEXT("%d %d %d %d"), W, H, Full, VSync);
		if (Wanted == Applied)
		{
			return;
		}
		const bool bFirst = Applied.IsEmpty();
		Applied = Wanted;
		if (bFirst)
		{
			return;
		}
		const FIntPoint Res = (W > 0 && H > 0) ? FIntPoint(W, H) : Settings->GetDesktopResolution();
		Settings->SetScreenResolution(Res);
		Settings->SetFullscreenMode(Full == 0 ? EWindowMode::Windowed : (Full == 2 ? EWindowMode::WindowedFullscreen : EWindowMode::Fullscreen));
		Settings->SetVSyncEnabled(VSync != 0);
		Settings->ApplySettings(false);
		UE_LOG(LogQL, Display, TEXT("Video: %d x %d, %s, VSync %s"), Res.X, Res.Y, Full == 0 ? TEXT("window") : (Full == 2 ? TEXT("borderless") : TEXT("fullscreen")),
			VSync ? TEXT("on") : TEXT("off"));
	}

	FLinearColor ParseColor(const FString& Value, bool& bOff)
	{
		// Quake Live colors: 0 = off, 1-7 the Quake color codes (red, green, yellow, blue, cyan, magenta, white),
		// or 0xRRGGBB / 0xRRGGBBAA
		const FString V = Value.TrimStartAndEnd().TrimQuotes();
		bOff = V.IsEmpty() || V == TEXT("0");
		if (bOff)
		{
			return FLinearColor::Transparent;
		}
		if (V.StartsWith(TEXT("0x"), ESearchCase::IgnoreCase))
		{
			const FString Hex = V.Mid(2);
			const uint32 N = static_cast<uint32>(FParse::HexNumber64(*Hex));
			// 6 digits: RRGGBB; 7-8 digits: RRGGBBAA (a missing leading zero like Quake Live accepts)
			if (Hex.Len() <= 6)
			{
				return FLinearColor(FColor((N >> 16) & 0xFF, (N >> 8) & 0xFF, N & 0xFF, 255));
			}
			return FLinearColor(FColor((N >> 24) & 0xFF, (N >> 16) & 0xFF, (N >> 8) & 0xFF, N & 0xFF));
		}
		static const FLinearColor Codes[] = {
			FLinearColor::Black, FLinearColor(1.f, 0.f, 0.f), FLinearColor(0.f, 1.f, 0.f), FLinearColor(1.f, 1.f, 0.f),
			FLinearColor(0.f, 0.f, 1.f), FLinearColor(0.f, 1.f, 1.f), FLinearColor(1.f, 0.f, 1.f), FLinearColor::White,
		};
		// a letter: k r g y b c m w (Quake Live also takes these)
		if (V.Len() == 1 && FChar::IsAlpha(V[0]))
		{
			const int32 Letter = FString(TEXT("krgybcmw")).Find(V.ToLower());
			return Letter >= 0 ? Codes[Letter] : FLinearColor::White;
		}
		const int32 Index = FCString::Atoi(*V);
		return Codes[FMath::Clamp(Index, 0, 7)];
	}

	QMove::Preset GetPreset()
	{
		QMove::Preset Preset = QMove::Preset::VQL;
		QMove::ParsePreset(TCHAR_TO_ANSI(*CVarPreset.GetValueOnGameThread()), Preset);
		return Preset;
	}

	float Sensitivity() { return CVarSensitivity.GetValueOnGameThread(); }
	float MYaw() { return CVarMYaw.GetValueOnGameThread(); }
	float MPitch() { return CVarMPitch.GetValueOnGameThread(); }
	float Fov() { return FMath::Clamp(CVarFov.GetValueOnGameThread(), 80.f, 130.f); }
	bool AutoHop() { return CVarAutoHop.GetValueOnGameThread() != 0; }
	int32 ViewMode() { return CVarViewMode.GetValueOnGameThread(); }
	bool DrawSpeed() { return CVarDrawSpeed.GetValueOnGameThread() != 0 || CVarSpeedometer.GetValueOnGameThread() > 0; }
	bool DrawFps() { return CVarDrawFps.GetValueOnGameThread() != 0; }
	bool DebugMove() { return CVarDebugMove.GetValueOnGameThread() != 0 || CVarDrawDebug.GetValueOnGameThread() >= 1; }
	bool DrawLatency() { return CVarDrawLatency.GetValueOnGameThread() != 0 || CVarDrawDebug.GetValueOnGameThread() >= 1; }
	FQLLagometer Lagometer()
	{
		FQLLagometer L;
		L.Style = FMath::Clamp(CVarLagometer.GetValueOnGameThread(), 0, 4);
		L.X = CVarLagometerX.GetValueOnGameThread();
		L.Y = CVarLagometerY.GetValueOnGameThread();
		L.Scale = FMath::Clamp(CVarLagometerScale.GetValueOnGameThread(), 0.25f, 4.f);
		L.Opacity = FMath::Clamp(CVarLagometerOpacity.GetValueOnGameThread(), 0.f, 1.f);
		return L;
	}
	bool ChatBeep() { return CVarChatBeep.GetValueOnGameThread() != 0; }
	bool TeamChatBeep() { return CVarTeamChatBeep.GetValueOnGameThread() != 0; }
	float ChatTime() { return FMath::Max(CVarChatTime.GetValueOnGameThread(), 0.5f); }
	int32 ChatLines() { return FMath::Clamp(CVarChatLines.GetValueOnGameThread(), 0, 32); }
	bool AllowVote() { return CVarAllowVote.GetValueOnGameThread() != 0; }
	float VoteTime() { return FMath::Clamp(CVarVoteTime.GetValueOnGameThread(), 5.f, 300.f); }
	float VoteDelay() { return FMath::Max(CVarVoteDelay.GetValueOnGameThread(), 0.f); }
	FString MapRotation() { return CVarMapRotation.GetValueOnGameThread().TrimStartAndEnd(); }
	FString MapPoolFile() { return CVarMapPoolFile.GetValueOnGameThread().TrimStartAndEnd(); }
	int32 TeamOverlayStyle() { return FMath::Clamp(CVarTeamOverlayStyle.GetValueOnGameThread(), 0, 2); }
	float Exposure() { return CVarExposure.GetValueOnGameThread(); }
	float BloomIntensity() { return CVarBloom.GetValueOnGameThread() ? FMath::Clamp(CVarBloomIntensity.GetValueOnGameThread(), 0.f, 8.f) : 0.f; }
	float Saturation() { return FMath::Clamp(CVarSaturation.GetValueOnGameThread(), 0.f, 2.f); }
	float Contrast() { return FMath::Clamp(CVarContrast.GetValueOnGameThread(), 0.5f, 1.5f); }
	bool LandDip() { return CVarLandDip.GetValueOnGameThread() != 0; }
	float KickScale() { return FMath::Clamp(CVarKickScale.GetValueOnGameThread(), 0.f, 2.f); }
	bool NetGraph() { return CVarNetGraph.GetValueOnGameThread() != 0 || CVarDrawDebug.GetValueOnGameThread() >= 2; }
	int32 MaxPing() { return CVarMaxPing.GetValueOnGameThread(); }
	float RailLowHealthDamage() { return CVarRailLowHealthDamage.GetValueOnGameThread(); }
	float MaxCmdBufferMs() { return FMath::Max(CVarMaxCmdBuffer.GetValueOnGameThread(), 16.f); }
	bool Cheats() { return CVarCheats.GetValueOnGameThread() != 0; }

	bool IsServerSetting(const FString& Name)
	{
		// the player's own saved settings (settings.cfg, video.cfg) stay on this PC even with a server prefix: pm_preset and
		// bot_skill for the own games, sv_hostname / sv_maxclients for hosting
		for (const TCHAR* Saved : ArchivedCvars)
		{
			if (Name.Equals(Saved, ESearchCase::IgnoreCase))
			{
				return false;
			}
		}
		for (const TCHAR* Saved : VideoCvars)
		{
			if (Name.Equals(Saved, ESearchCase::IgnoreCase))
			{
				return false;
			}
		}
		if (!IConsoleManager::Get().FindConsoleVariable(*Name))
		{
			return false;
		}
		static const TCHAR* const Prefixes[] = { TEXT("g_"), TEXT("sv_"), TEXT("pmove_"), TEXT("bot_"), TEXT("weapon_"), TEXT("br_") };
		for (const TCHAR* Prefix : Prefixes)
		{
			if (Name.StartsWith(Prefix, ESearchCase::IgnoreCase))
			{
				return true;
			}
		}
		static const TCHAR* const Names[] = { TEXT("fraglimit"), TEXT("timelimit"), TEXT("roundlimit"), TEXT("roundtimelimit"), TEXT("capturelimit"),
			TEXT("mercylimit"), TEXT("teamsize"), TEXT("dmflags") };
		for (const TCHAR* Server : Names)
		{
			if (Name.Equals(Server, ESearchCase::IgnoreCase))
			{
				return true;
			}
		}
		return false;
	}
	bool LogShots() { return CVarLogShots.GetValueOnGameThread() != 0; }
	int32 TestInput() { return CVarTestInput.GetValueOnGameThread(); }
	int32 TestWeapon() { return FMath::Clamp(CVarTestWeapon.GetValueOnGameThread(), 1, QMove::NumWeaponSlots - 1); }
	float TestDuration() { return CVarTestDuration.GetValueOnGameThread(); }
	int32 TestSpeedhack() { return FMath::Clamp(CVarTestSpeedhack.GetValueOnGameThread(), 0, 4); }
	FString TestShots() { return CVarTestShots.GetValueOnGameThread(); }
	float TestShotDelay() { return CVarTestShotDelay.GetValueOnGameThread(); }
	int32 TestJumpDelay() { return FMath::Clamp(CVarTestJumpDelay.GetValueOnGameThread(), 0, 64); }
	float TestShotTime() { return CVarTestShotTime.GetValueOnGameThread(); }
	bool TestReady() { return CVarTestReady.GetValueOnGameThread() != 0; }
	FString TestExec() { return CVarTestExec.GetValueOnGameThread(); }
	int32 BotCount() { return FMath::Clamp(CVarBotCount.GetValueOnGameThread(), 0, 30); } // CA PQL VAMP: teamsize 10 = 20 players
	int32 BotSkill() { return FMath::Clamp(CVarBotSkill.GetValueOnGameThread(), 1, 5); }
	bool BotDebug() { return CVarBotDebug.GetValueOnGameThread() != 0; }
	bool TestFollow() { return CVarTestFollow.GetValueOnGameThread() != 0; }
	float TestKillAt() { return CVarTestKillAt.GetValueOnGameThread(); }
	float TestLogView() { return CVarTestLogView.GetValueOnGameThread(); }
	void ReapplyPreset() { ApplyPresetToCvars(CVarPreset.AsVariable()); }
	void ApplyPreset(QMove::Preset Preset) { ApplyPresetValues(Preset); }
	int32 DummyMove() { return CVarDummyMove.GetValueOnGameThread(); }
	FLinearColor BrightColor(bool bTeammate, int32 Part)
	{
		const TAutoConsoleVariable<FString>* Enemy[] = { &CVarEnemyLowerColor, &CVarEnemyUpperColor, &CVarEnemyHeadColor };
		const TAutoConsoleVariable<FString>* Team[] = { &CVarTeamLowerColor, &CVarTeamUpperColor, &CVarTeamHeadColor };
		const int32 I = FMath::Clamp(Part, 0, 2);
		bool bOff = false;
		const FLinearColor C = ParseColor((bTeammate ? Team[I] : Enemy[I])->GetValueOnGameThread(), bOff);
		return bOff ? FLinearColor::White : FLinearColor(C.R, C.G, C.B, 1.f);
	}

	FString TeamModel(const FString& PlayerModel)
	{
		FString Model = CVarForceTeamModel.GetValueOnGameThread().TrimStartAndEnd();
		if (Model.IsEmpty())
		{
			Model = PlayerModel.IsEmpty() ? FString(TEXT("sarge")) : PlayerModel;
		}
		FString Name = Model;
		Model.Split(TEXT("/"), &Name, nullptr);
		const FString Skin = CVarForceTeamSkin.GetValueOnGameThread().TrimStartAndEnd();
		return Skin.IsEmpty() ? Name.ToLower() : Name.ToLower() + TEXT("/") + Skin.ToLower();
	}

	bool EnemySkinForced() { return !CVarForceEnemySkin.GetValueOnGameThread().TrimStartAndEnd().IsEmpty(); }

	FString EnemyModel(const FString& PlayerModel)
	{
		FString Model = CVarForceEnemyModel.GetValueOnGameThread().TrimStartAndEnd();
		if (Model.IsEmpty())
		{
			Model = PlayerModel.IsEmpty() ? FString(TEXT("sarge")) : PlayerModel; // Quake Live: everyone as they chose
		}
		// cg_forceEnemySkin overrides the skin ("keel" + "bright" = keel/bright)
		const FString Skin = CVarForceEnemySkin.GetValueOnGameThread().TrimStartAndEnd();
		if (!Skin.IsEmpty())
		{
			Model.Split(TEXT("/"), &Model, nullptr);
			Model += TEXT("/") + Skin;
		}
		return Model;
	}
	float TestRecordAudio() { return CVarTestRecordAudio.GetValueOnGameThread(); }
	float Volume() { return FMath::Clamp(CVarVolume.GetValueOnGameThread(), 0.f, 1.f); }
	float MusicVolume() { return FMath::Clamp(CVarMusicVolume.GetValueOnGameThread(), 0.f, 1.f); }
	int32 GameType() { return FMath::Clamp(CVarGameType.GetValueOnGameThread(), 0, 12); }
	bool IsTeamGameType() { const int32 Type = GameType(); return Type == 3 || Type == 4 || Type == 5; }
	FString BasePath() { return CVarBasePath.GetValueOnAnyThread(); }
	int32 MapOverBrightBits() { return FMath::Clamp(CVarMapOverBright.GetValueOnGameThread(), 0, 4); }
	int32 OverBrightBits() { return FMath::Clamp(CVarOverBright.GetValueOnGameThread(), 0, 2); }
}
