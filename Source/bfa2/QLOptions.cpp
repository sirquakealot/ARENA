#include "QLOptions.h"

#include "QLConfig.h"
#include "QLCvars.h"
#include "QLFactories.h"
#include "HAL/IConsoleManager.h"

namespace
{
	struct FBuilder
	{
		TArray<FQLOption> Table;
		EQLOptionPage Page = EQLOptionPage::Game;
		FString Section;

		FQLOption& Add(const TCHAR* Cvar, EQLOptionType Type, const TCHAR* Label, const TCHAR* Help)
		{
			FQLOption& O = Table.AddDefaulted_GetRef();
			O.Cvar = Cvar;
			O.Page = Page;
			O.Section = Section;
			O.Type = Type;
			O.Label = Label;
			O.Help = Help;
			return O;
		}
		FQLOption& Bool(const TCHAR* Cvar, const TCHAR* Label, const TCHAR* Help) { return Add(Cvar, EQLOptionType::Bool, Label, Help); }
		FQLOption& Text(const TCHAR* Cvar, const TCHAR* Label, const TCHAR* Help) { return Add(Cvar, EQLOptionType::Text, Label, Help); }
		FQLOption& Range(const TCHAR* Cvar, const TCHAR* Label, const TCHAR* Help, float Min, float Max, float Step)
		{
			FQLOption& O = Add(Cvar, EQLOptionType::Range, Label, Help);
			O.Min = Min;
			O.Max = Max;
			O.Step = Step;
			return O;
		}
		FQLOption& Choice(const TCHAR* Cvar, const TCHAR* Label, const TCHAR* Help, std::initializer_list<FQLOptionChoice> Choices)
		{
			FQLOption& O = Add(Cvar, EQLOptionType::Choice, Label, Help);
			O.Choices = Choices;
			return O;
		}
		void Key(const TCHAR* Command, const TCHAR* Label)
		{
			FQLOption& O = Add(Command, EQLOptionType::Text, Label, TEXT(""));
			O.Page = EQLOptionPage::Keys;
		}
	};

	TArray<FQLOptionChoice> Colors()
	{
		return { { TEXT("Off"), TEXT("0") }, { TEXT("Red"), TEXT("1") }, { TEXT("Green"), TEXT("2") }, { TEXT("Yellow"), TEXT("3") }, { TEXT("Blue"), TEXT("4") },
			{ TEXT("Cyan"), TEXT("5") }, { TEXT("Magenta"), TEXT("6") }, { TEXT("White"), TEXT("7") } };
	}

	// server and match rules (Multiplayer -> Start Server); not saved, the factories set them
	void BuildRules(FBuilder& B)
	{
		B.Page = EQLOptionPage::Rules;
		const int32 First = B.Table.Num();
		B.Section = TEXT("Match");
		B.Range(TEXT("fraglimit"), TEXT("Frag limit"), TEXT("FFA: the match ends at this many frags (0 = none)."), 0.f, 200.f, 1.f);
		B.Range(TEXT("timelimit"), TEXT("Time limit (minutes)"), TEXT("Length of the match (0 = none)."), 0.f, 60.f, 1.f);
		B.Choice(TEXT("g_overtime"), TEXT("Tie"), TEXT("A tie at the time limit: sudden death (the next frag wins) or 2-minute overtimes."),
			{ { TEXT("Sudden death"), TEXT("0") }, { TEXT("Overtime"), TEXT("1") } });
		B.Bool(TEXT("g_doWarmup"), TEXT("Warmup"), TEXT("On = warmup until enough players are ready (F3). Off = the match starts right away."));
		B.Range(TEXT("sv_warmupReadyPercentage"), TEXT("Ready needed"), TEXT("Share of players that must be ready (0.51 = more than half)."), 0.f, 1.f, 0.01f);
		B.Range(TEXT("g_warmup"), TEXT("Countdown (s)"), TEXT("Seconds of countdown before the match."), 0.f, 30.f, 1.f);
		B.Range(TEXT("g_forceRespawn"), TEXT("Auto respawn (s)"), TEXT("After this many seconds you respawn without a click (0 = only by clicking)."), 0.f, 60.f, 1.f);
		B.Bool(TEXT("g_allowKill"), TEXT("Allow kill"), TEXT("The kill command (suicide) is allowed."));
		B.Section = TEXT("Teams and rounds");
		B.Range(TEXT("teamsize"), TEXT("Team size"), TEXT("Players per team (0 = no limit)."), 0.f, 16.f, 1.f);
		B.Range(TEXT("roundlimit"), TEXT("Rounds to win"), TEXT("Round modes (CA): rounds won for the match win."), 1.f, 30.f, 1.f);
		B.Range(TEXT("roundtimelimit"), TEXT("Round time (s)"), TEXT("Round modes: seconds per round."), 30.f, 600.f, 10.f);
		B.Range(TEXT("g_roundWarmupDelay"), TEXT("Round countdown (ms)"), TEXT("Clan Arena: countdown before each round, the players stand frozen (Quake Live 10000)."), 0.f, 30000.f, 500.f);
		B.Range(TEXT("mercylimit"), TEXT("Mercy limit"), TEXT("Team modes: ends at this lead (0 = off)."), 0.f, 50.f, 1.f);
		B.Range(TEXT("capturelimit"), TEXT("Capture limit"), TEXT("CTF: captures for the win."), 1.f, 20.f, 1.f);
		B.Range(TEXT("g_flagReturnTime"), TEXT("Flag returns after"), TEXT("CTF: seconds until a dropped flag returns to its base by itself."), 5.f, 120.f, 5.f);
		B.Bool(TEXT("g_roundDrawLivingCount"), TEXT("Time up: players alive count"), TEXT("When the round time runs out, the team with more living players wins."));
		B.Bool(TEXT("g_roundDrawHealthCount"), TEXT("Time up: health counts"), TEXT("When the round time runs out with as many players alive on both teams, the team with more health + armor wins (otherwise a draw)."));
		B.Bool(TEXT("g_friendlyFire"), TEXT("Friendly fire"), TEXT("Teammates can hurt each other (knockback always applies)."));
		B.Bool(TEXT("g_autoBalance"), TEXT("Balance teams"), TEXT("New players join the smaller team."));
		B.Section = TEXT("Spawn and damage");
		B.Range(TEXT("g_startingHealth"), TEXT("Health"), TEXT("Maximum health (overload up to twice that)."), 1.f, 500.f, 5.f);
		B.Range(TEXT("g_startingHealthBonus"), TEXT("Spawn bonus"), TEXT("Extra health on spawn that slowly counts down."), 0.f, 200.f, 5.f);
		B.Range(TEXT("g_startingArmor"), TEXT("Armor"), TEXT("Armor on spawn."), 0.f, 200.f, 5.f);
		B.Text(TEXT("g_startingWeapons"), TEXT("Starting weapons"), TEXT("Sum of the weapons: 1 gauntlet, 2 MG, 4 SG, 8 GL, 16 RL, 32 LG, 64 RG, 128 PG (255 = all, 3 = gauntlet + MG)."));
		B.Range(TEXT("g_startingAmmo_mg"), TEXT("Ammo MG"), TEXT("Starting ammo (-1 = infinite)."), -1.f, 200.f, 1.f);
		B.Range(TEXT("g_startingAmmo_sg"), TEXT("Ammo SG"), TEXT("Starting ammo (-1 = infinite)."), -1.f, 200.f, 1.f);
		B.Range(TEXT("g_startingAmmo_gl"), TEXT("Ammo GL"), TEXT("Starting ammo (-1 = infinite)."), -1.f, 200.f, 1.f);
		B.Range(TEXT("g_startingAmmo_rl"), TEXT("Ammo RL"), TEXT("Starting ammo (-1 = infinite)."), -1.f, 200.f, 1.f);
		B.Range(TEXT("g_startingAmmo_lg"), TEXT("Ammo LG"), TEXT("Starting ammo (-1 = infinite)."), -1.f, 200.f, 1.f);
		B.Range(TEXT("g_startingAmmo_rg"), TEXT("Ammo RG"), TEXT("Starting ammo (-1 = infinite)."), -1.f, 200.f, 1.f);
		B.Range(TEXT("g_startingAmmo_pg"), TEXT("Ammo PG"), TEXT("Starting ammo (-1 = infinite)."), -1.f, 200.f, 1.f);
		B.Bool(TEXT("g_infiniteAmmo"), TEXT("Infinite ammo"), TEXT("All weapons have infinite ammo."));
		B.Range(TEXT("g_vampiricDamage"), TEXT("Vampiric damage"), TEXT("Share of the damage the attacker gets back as health (your factories: 0.75)."), 0.f, 1.f, 0.05f);
		B.Text(TEXT("dmflags"), TEXT("dmflags"), TEXT("Sum: 4 no self damage to health, 8 no falling damage, 16 no self damage to armor, 32 no footsteps (QL PQL: 60)."));
		B.Section = TEXT("Items");
		B.Bool(TEXT("g_spawnItemWeapons"), TEXT("Weapons on the map"), TEXT("Off = no weapon items on the map."));
		B.Bool(TEXT("g_spawnItemHealth"), TEXT("Health on the map"), TEXT("Off = no health items."));
		B.Bool(TEXT("g_spawnItemArmor"), TEXT("Armor on the map"), TEXT("Off = no armor."));
		B.Bool(TEXT("g_spawnItemAmmo"), TEXT("Ammo on the map"), TEXT("Off = no ammo."));
		B.Bool(TEXT("g_spawnItemPowerups"), TEXT("Powerups"), TEXT("Off = no powerups and holdables."));
		B.Range(TEXT("g_weaponRespawn"), TEXT("Weapon respawn (s)"), TEXT("Seconds until a weapon is back (team modes: 30)."), 0.f, 60.f, 1.f);
		B.Bool(TEXT("g_megaRespawnAfterBonus"), TEXT("Mega timer after the bonus"), TEXT("The mega health's 35 s only start when its holder is back at 100 health or dies (like QL). Off = right away."));
		B.Bool(TEXT("com_blood"), TEXT("Gib corpses"), TEXT("On = dead players can be shot or sawed apart and are gone at once (Quake III). Off = they stay."));
		B.Bool(TEXT("g_projectileTeleport"), TEXT("Projectiles through teleporters"), TEXT("Rockets, grenades and plasma fly through teleporters and come out at the destination (own; Quake: off)."));
		B.Bool(TEXT("g_grenadeJumpPads"), TEXT("Grenades on jump pads"), TEXT("Jump pads throw grenades like players (own; Quake: off)."));
		B.Bool(TEXT("g_portalKeepAngle"), TEXT("Portal angle"), TEXT("Rockets, grenades and plasma leave a portal at the angle they flew in (like the game Portal). Off = straight out of it."));
		B.Bool(TEXT("g_teleportKeepAngle"), TEXT("Teleporter angle"), TEXT("Rockets, grenades and plasma leave a map teleporter at the angle they flew into it. Off = straight out in the destination's direction."));
		B.Bool(TEXT("g_dropPowerups"), TEXT("Drop powerups"), TEXT("Whoever dies drops their powerups with the time left (like Quake III, not in TDM)."));
		B.Bool(TEXT("g_powerupStartDelay"), TEXT("Delayed powerups"), TEXT("On = powerups appear only 30-60 s after the start (like QL), off = right away."));
		B.Range(TEXT("g_itemHeight"), TEXT("Item float height"), TEXT("How high items float above the floor (u)."), 0.f, 64.f, 1.f);
		B.Section = TEXT("Bots and test targets");
		B.Range(TEXT("bot_count"), TEXT("Number of bots"), TEXT("The server keeps this many bots in the game."), 0.f, 16.f, 1.f);
		B.Choice(TEXT("sv_dummyMove"), TEXT("Test targets (spawndummy)"), TEXT("What the test targets do."),
			{ { TEXT("Stand"), TEXT("0") }, { TEXT("Run in circles"), TEXT("1") }, { TEXT("Run and hop"), TEXT("2") } });
		B.Section = TEXT("Server");
		B.Range(TEXT("sv_maxRewind"), TEXT("Lag compensation (ms)"), TEXT("Hitscan is rewound up to this ping; above it you have to lead your shots."), 0.f, 400.f, 10.f);
		B.Range(TEXT("sv_maxPing"), TEXT("Max ping"), TEXT("Players with this much ping become spectators (0 = off)."), 0.f, 999.f, 10.f);
		B.Range(TEXT("sv_maxCmdBufferMs"), TEXT("Command buffer (ms)"), TEXT("How many ms of input the server keeps in stock per player (protects against speed hacks)."), 10.f, 500.f, 10.f);
		B.Bool(TEXT("sv_cheats"), TEXT("Cheats"), TEXT("Allows noclip, give, setviewpos etc. for everyone (offline you always may)."));
		B.Range(TEXT("g_inactivity"), TEXT("Inactive after (s)"), TEXT("Seconds without input until inactive (0 = off)."), 0.f, 600.f, 10.f);
		B.Range(TEXT("g_inactivityWarning"), TEXT("Warning after (s)"), TEXT("Seconds without input until the warning."), 0.f, 300.f, 5.f);
		B.Bool(TEXT("g_dropInactive"), TEXT("Inactive to spectators"), TEXT("Inactive players become spectators."));
		B.Bool(TEXT("g_allowSpecVote"), TEXT("Spectators may vote"), TEXT("Spectators may call and cast votes."));
		B.Section = TEXT("Battle Royale");
		B.Bool(TEXT("br_enable"), TEXT("Battle Royale"), TEXT("Last man standing rounds on an FFA factory (the battleroyale factory turns it on)."));
		B.Range(TEXT("br_winRounds"), TEXT("Round wins"), TEXT("Rounds won for the match win."), 1.f, 20.f, 1.f);
		B.Range(TEXT("br_last2Damage"), TEXT("Damage to the last two"), TEXT("Damage to the last two players per period."), 0.f, 200.f, 5.f);
		B.Range(TEXT("br_damageDelay"), TEXT("Period (s)"), TEXT("Seconds per period of the last two."), 5.f, 120.f, 5.f);
		B.Range(TEXT("br_slapAfterPeriods"), TEXT("First periods"), TEXT("First periods that only hit when nobody did damage."), 0.f, 10.f, 1.f);
		B.Range(TEXT("br_halfTimePeriods"), TEXT("Periods until halving"), TEXT("Periods before the interval halves."), 0.f, 10.f, 1.f);
		for (int32 I = First; I < B.Table.Num(); ++I)
		{
			B.Table[I].bArchive = false;
		}
	}

	// movement (pm_preset + factories) and weapon values (Quake Live defaults + factories); not saved
	void BuildPhysics(FBuilder& B)
	{
		B.Page = EQLOptionPage::Physics;
		const int32 First = B.Table.Num();
		B.Section = TEXT("Basics");
		B.Range(TEXT("g_speed"), TEXT("Run speed"), TEXT("Speed on the ground (u/s, default 320)."), 100.f, 600.f, 5.f);
		B.Range(TEXT("g_gravity"), TEXT("Gravity"), TEXT("u/s² (default 800)."), 100.f, 1600.f, 10.f);
		B.Section = TEXT("Jumping");
		B.Range(TEXT("pmove_JumpVelocity"), TEXT("Jump velocity"), TEXT("u/s upward (QL 275)."), 100.f, 600.f, 5.f);
		B.Range(TEXT("pmove_JumpTimeDeltaMin"), TEXT("Time between two jumps (ms)"), TEXT("Least time between two jumps (VQL 100, PQL factories 50)."), 0.f, 500.f, 5.f);
		B.Bool(TEXT("pmove_AutoHop"), TEXT("Auto hop allowed"), TEXT("Holding jump jumps again on landing (each player chooses with cg_autohop)."));
		B.Bool(TEXT("pmove_ChainJump"), TEXT("Chain jumps"), TEXT("A second jump shortly after the first goes higher."));
		B.Range(TEXT("pmove_ChainJumpVelocity"), TEXT("Chain bonus"), TEXT("Extra u/s on a chain jump (110)."), 0.f, 300.f, 5.f);
		B.Range(TEXT("pmove_JumpVelocityTimeThreshold"), TEXT("Chain window (ms)"), TEXT("The bonus is given this long after the last jump (500)."), 0.f, 1000.f, 10.f);
		B.Range(TEXT("pmove_JumpVelocityTimeThresholdOffset"), TEXT("Full bonus until"), TEXT("Share of the window with the full bonus, then it fades (0.6)."), 0.f, 1.f, 0.05f);
		B.Range(TEXT("pmove_JumpVelocityScaleAdd"), TEXT("JumpVelocityScaleAdd"), TEXT("QL compatibility (the bonus comes from the chain bonus)."), 0.f, 1.f, 0.05f);
		B.Range(TEXT("pmove_JumpVelocityMax"), TEXT("Max jump velocity"), TEXT("Upper limit of a jump with all bonuses (700, 0 = none)."), 0.f, 1500.f, 10.f);
		B.Bool(TEXT("pmove_StepJump"), TEXT("Step jumps"), TEXT("Jumping right after a step goes higher."));
		B.Range(TEXT("pmove_StepJumpVelocity"), TEXT("Step bonus"), TEXT("Extra u/s on a step jump (48)."), 0.f, 200.f, 2.f);
		B.Range(TEXT("pm_stepJumpWindow"), TEXT("Step window (ms)"), TEXT("A step jump counts this long after a step (50)."), 0.f, 200.f, 5.f);
		B.Bool(TEXT("pmove_CrouchStepJump"), TEXT("Crouched step jumps"), TEXT("Step jumps while crouched too (QL VQL: on)."));
		B.Bool(TEXT("pmove_RampJump"), TEXT("Ramp jumps"), TEXT("A jump keeps the upward speed (ramps, stairs) (PQL)."));
		B.Range(TEXT("pmove_RampJumpScale"), TEXT("Ramp share"), TEXT("How much of the upward speed is kept (1)."), 0.f, 2.f, 0.05f);
		B.Range(TEXT("pm_splashJumpWindow"), TEXT("Rocket jump window (ms)"), TEXT("A jump this soon after your own splash still counts, like with QL's 40 Hz projectiles (25)."), 0.f, 100.f, 1.f);
		B.Section = TEXT("Ground and air");
		B.Range(TEXT("pm_stopspeed"), TEXT("Stop speed"), TEXT("Below this speed friction brakes as if at this speed (100)."), 0.f, 400.f, 5.f);
		B.Range(TEXT("pmove_WalkAccel"), TEXT("Ground acceleration"), TEXT("VQL 10, PQL 15."), 1.f, 30.f, 0.5f);
		B.Range(TEXT("pmove_WalkFriction"), TEXT("Ground friction"), TEXT("VQL 6, PQL 8."), 0.f, 20.f, 0.5f);
		B.Range(TEXT("pmove_CircleStrafeFriction"), TEXT("Circle strafe friction"), TEXT("Friction with forward + sideways."), 0.f, 20.f, 0.5f);
		B.Range(TEXT("pmove_AirAccel"), TEXT("Air acceleration"), TEXT("1 = Quake."), 0.f, 10.f, 0.1f);
		B.Range(TEXT("pmove_AirStopAccel"), TEXT("Air stop acceleration"), TEXT("Acceleration against the flight direction (VQL 1, PQL 2.5)."), 0.f, 10.f, 0.1f);
		B.Range(TEXT("pmove_StrafeAccel"), TEXT("Side strafe acceleration"), TEXT("Only A or D in the air (VQL 1, PQL 70)."), 0.f, 100.f, 1.f);
		B.Range(TEXT("pmove_WishSpeed"), TEXT("Side strafe speed"), TEXT("Top speed with only A or D (VQL 400, PQL 30)."), 0.f, 400.f, 5.f);
		B.Bool(TEXT("pmove_AirControl"), TEXT("Air control"), TEXT("Only W in the air: the mouse steers without losing speed (PQL)."));
		B.Bool(TEXT("pmove_AirSteps"), TEXT("Air steps"), TEXT("Step up onto edges up to step height while in the air."));
		B.Bool(TEXT("pm_crouchLedge"), TEXT("Crouch onto ledges"), TEXT("Own: in the air, crouch + forward against a ledge up to 34 u above your feet climbs onto it. Off = like Quake."));
		B.Range(TEXT("pmove_AirStepFriction"), TEXT("Loss per air step"), TEXT("Share of speed each air step costs (0.03)."), 0.f, 0.5f, 0.01f);
		B.Range(TEXT("pmove_StepHeight"), TEXT("Step height"), TEXT("Highest step without jumping (QL 22, Q3 18)."), 0.f, 48.f, 1.f);
		B.Range(TEXT("pm_duckScale"), TEXT("Crouched speed"), TEXT("Share of the speed while crouched (0.25)."), 0.f, 1.f, 0.05f);
		B.Bool(TEXT("pmove_CrouchSlide"), TEXT("Crouch slide"), TEXT("Slide while crouched above 320 u/s (PQL)."));
		B.Range(TEXT("pmove_CrouchSlideTime"), TEXT("Slide time (ms)"), TEXT("Longest slide (2000)."), 0.f, 5000.f, 100.f);
		B.Range(TEXT("pmove_CrouchSlideFriction"), TEXT("Slide friction"), TEXT("Friction factor while sliding (0.5)."), 0.f, 1.f, 0.05f);
		B.Bool(TEXT("pmove_noPlayerClip"), TEXT("Walk through players"), TEXT("Players do not block each other (race)."));
		B.Range(TEXT("pmove_WaterSwimScale"), TEXT("Swim speed"), TEXT("Share of the speed under water (0.6)."), 0.f, 1.f, 0.05f);
		B.Range(TEXT("pmove_WaterWadeScale"), TEXT("Wade speed"), TEXT("Share of the speed in shallow water (0.8)."), 0.f, 1.f, 0.05f);
		B.Section = TEXT("Weapon switch and fire rate (ms)");
		B.Range(TEXT("pmove_WeaponDropTime"), TEXT("Lower weapon"), TEXT("ms to put a weapon away (VQL 10, your factories 0)."), 0.f, 500.f, 10.f);
		B.Range(TEXT("pmove_WeaponRaiseTime"), TEXT("Raise weapon"), TEXT("ms to draw a weapon."), 0.f, 500.f, 10.f);
		B.Range(TEXT("weapon_reload_gauntlet"), TEXT("Gauntlet"), TEXT("ms between two hits."), 10.f, 3000.f, 10.f);
		B.Range(TEXT("weapon_reload_mg"), TEXT("Machinegun"), TEXT("ms between two shots."), 10.f, 3000.f, 10.f);
		B.Range(TEXT("weapon_reload_sg"), TEXT("Shotgun"), TEXT("ms between two shots."), 10.f, 3000.f, 10.f);
		B.Range(TEXT("weapon_reload_gl"), TEXT("Grenade launcher"), TEXT("ms between two shots."), 10.f, 3000.f, 10.f);
		B.Range(TEXT("weapon_reload_rl"), TEXT("Rocket launcher"), TEXT("ms between two shots (800)."), 10.f, 3000.f, 10.f);
		B.Range(TEXT("weapon_reload_lg"), TEXT("Lightning gun"), TEXT("ms between two shots (50)."), 10.f, 3000.f, 10.f);
		B.Range(TEXT("weapon_reload_rg"), TEXT("Railgun"), TEXT("ms between two shots."), 10.f, 3000.f, 10.f);
		B.Range(TEXT("weapon_reload_pg"), TEXT("Plasma gun"), TEXT("ms between two shots."), 10.f, 3000.f, 10.f);
		B.Section = TEXT("Damage");
		B.Range(TEXT("g_damage_g"), TEXT("Gauntlet"), TEXT("Damage per hit."), 0.f, 300.f, 1.f);
		B.Range(TEXT("g_damage_mg"), TEXT("Machinegun"), TEXT("Damage per bullet."), 0.f, 50.f, 1.f);
		B.Range(TEXT("g_damage_sg"), TEXT("Shotgun inner"), TEXT("Damage per pellet (inner rings)."), 0.f, 50.f, 1.f);
		B.Range(TEXT("g_damage_sg_outer"), TEXT("Shotgun outer"), TEXT("Damage per pellet (outer ring)."), 0.f, 50.f, 1.f);
		B.Range(TEXT("g_damage_gl"), TEXT("Grenade direct"), TEXT("Damage of a direct hit."), 0.f, 300.f, 1.f);
		B.Range(TEXT("g_damage_rl"), TEXT("Rocket direct"), TEXT("Damage of a direct hit."), 0.f, 300.f, 1.f);
		B.Range(TEXT("g_damage_lg"), TEXT("Lightning gun"), TEXT("Damage per 50 ms."), 0.f, 50.f, 1.f);
		B.Range(TEXT("g_damage_rg"), TEXT("Railgun"), TEXT("Damage per hit."), 0.f, 300.f, 1.f);
		B.Range(TEXT("g_railLowHealthDamage"), TEXT("Railgun at low health"), TEXT("A target with this much health or less takes this much rail damage (Quake Live: 100 at 100 health or less, else the 80 above). 0 = off."), 0.f, 300.f, 1.f);
		B.Range(TEXT("g_damage_pg"), TEXT("Plasma direct"), TEXT("Damage per ball."), 0.f, 100.f, 1.f);
		B.Range(TEXT("g_quadfactor"), TEXT("Quad factor"), TEXT("Damage × (3)."), 1.f, 10.f, 0.5f);
		B.Choice(TEXT("g_hitboxes"), TEXT("Hitboxes"), TEXT("What a shot hits on a player. QL 2011: a cylinder 1.1 times as wide as the box plus a head (today's Quake Live). QL 2009: a cylinder as wide as the box plus a head. Quake III: the box (up to 1.41 times wider diagonally)."),
			{ { TEXT("QL 2011"), TEXT("2") }, { TEXT("QL 2009"), TEXT("1") }, { TEXT("Quake III box"), TEXT("0") } });
		B.Section = TEXT("Splash");
		B.Range(TEXT("g_splashdamage_gl"), TEXT("Grenade splash"), TEXT("Splash damage at the center."), 0.f, 300.f, 1.f);
		B.Range(TEXT("g_splashradius_gl"), TEXT("Grenade radius"), TEXT("Splash radius (u)."), 0.f, 400.f, 5.f);
		B.Range(TEXT("g_splashdamage_rl"), TEXT("Rocket splash"), TEXT("Splash damage at the center (QL 84)."), 0.f, 300.f, 1.f);
		B.Range(TEXT("g_splashradius_rl"), TEXT("Rocket radius"), TEXT("Splash radius (u, 120)."), 0.f, 400.f, 5.f);
		B.Range(TEXT("g_splashknockback_rl"), TEXT("Rocket knockback base"),
			TEXT("The rocket's knockback comes from this value (falls off with distance). QL: 100 like Quake III, although the damage is 84. Higher = higher rocket jumps."), 0.f, 300.f, 1.f);
		B.Range(TEXT("g_rocketsplashOffset"), TEXT("Rocket explosion point"), TEXT("The explosion this many u back along the flight path (-10)."), -30.f, 0.f, 1.f);
		B.Range(TEXT("g_splashdamage_pg"), TEXT("Plasma splash"), TEXT("Splash damage at the center."), 0.f, 100.f, 1.f);
		B.Range(TEXT("g_splashradius_pg"), TEXT("Plasma radius"), TEXT("Splash radius (u, VQL 20, PQL 32)."), 0.f, 200.f, 1.f);
		B.Bool(TEXT("g_q3Splash"), TEXT("Quake III splash"), TEXT("Quake III's original splash (rocket 100, knockback ×1 for everyone)."));
		B.Section = TEXT("Knockback");
		B.Range(TEXT("g_knockback"), TEXT("Knockback overall"), TEXT("Strength of all knockback (1000)."), 0.f, 3000.f, 50.f);
		B.Range(TEXT("g_max_knockback"), TEXT("Knockback limit"), TEXT("Most knockback per hit (QL 120, PQL 160)."), 0.f, 500.f, 5.f);
		B.Range(TEXT("g_knockback_z"), TEXT("Splash upward (others)"), TEXT("Extra upward share of splash on others (24, PQL 40)."), 0.f, 100.f, 1.f);
		B.Range(TEXT("g_knockback_z_self"), TEXT("Splash upward (self)"), TEXT("Extra upward share of your own splash, i.e. rocket jumps (24)."), 0.f, 100.f, 1.f);
		B.Range(TEXT("g_knockback_rl"), TEXT("Rocket on others"), TEXT("Factor (VQL 0.9, PQL 1.1)."), 0.f, 4.f, 0.05f);
		B.Range(TEXT("g_knockback_rl_self"), TEXT("Rocket on yourself"), TEXT("Factor for rocket jumps (1.1)."), 0.f, 4.f, 0.05f);
		B.Range(TEXT("g_knockback_gl"), TEXT("Grenade"), TEXT("Factor (1.1)."), 0.f, 4.f, 0.05f);
		B.Range(TEXT("g_knockback_pg"), TEXT("Plasma on others"), TEXT("Factor (VQL 1.1, PQL 1.25)."), 0.f, 4.f, 0.05f);
		B.Range(TEXT("g_knockback_pg_self"), TEXT("Plasma on yourself"), TEXT("Factor for plasma climbing (1.3)."), 0.f, 4.f, 0.05f);
		B.Range(TEXT("g_knockback_lg"), TEXT("Lightning gun"), TEXT("Factor (1.5)."), 0.f, 4.f, 0.05f);
		B.Range(TEXT("g_knockback_rg"), TEXT("Railgun"), TEXT("Factor (0.85)."), 0.f, 4.f, 0.05f);
		B.Range(TEXT("g_knockback_mg"), TEXT("Machinegun"), TEXT("Factor (1)."), 0.f, 4.f, 0.05f);
		B.Range(TEXT("g_knockback_sg"), TEXT("Shotgun"), TEXT("Factor (1)."), 0.f, 4.f, 0.05f);
		B.Range(TEXT("g_knockback_g"), TEXT("Gauntlet"), TEXT("Factor (1)."), 0.f, 4.f, 0.05f);
		B.Section = TEXT("Projectiles and spread");
		B.Range(TEXT("g_velocity_rl"), TEXT("Rocket speed"), TEXT("u/s (1000)."), 100.f, 3000.f, 10.f);
		B.Range(TEXT("g_velocity_gl"), TEXT("Grenade speed"), TEXT("u/s (VQL 700, your factories 800)."), 100.f, 2000.f, 10.f);
		B.Range(TEXT("g_velocity_pg"), TEXT("Plasma speed"), TEXT("u/s (2000)."), 100.f, 5000.f, 50.f);
		B.Range(TEXT("g_fuse_gl"), TEXT("Grenade fuse (ms)"), TEXT("A grenade explodes after this many ms (2500)."), 500.f, 5000.f, 100.f);
		B.Range(TEXT("g_range_lg"), TEXT("LG range"), TEXT("u (768)."), 100.f, 2000.f, 8.f);
		B.Range(TEXT("g_spread_mg"), TEXT("MG spread"), TEXT("u at 8192 u distance (200)."), 0.f, 1000.f, 10.f);
		B.Range(TEXT("g_spread_sg"), TEXT("SG spread"), TEXT("Outer ring, u at 8192 u (QL 1000, Q3 700)."), 0.f, 3000.f, 10.f);
		for (int32 I = First; I < B.Table.Num(); ++I)
		{
			B.Table[I].bArchive = false;
		}
	}

	// New Commands: what this game has that Quake Live does not, with the cvar's own help text (read only; they are set
	// on the Game / Video pages or in the console)
	void BuildNewCmds(FBuilder& B)
	{
		B.Page = EQLOptionPage::NewCmds;
		auto Info = [&B](const TCHAR* Name, const TCHAR* Label)
		{
			IConsoleObject* Object = IConsoleManager::Get().FindConsoleObject(Name);
			if (!Object)
			{
				return; // not in this build
			}
			FQLOption& O = B.Add(Name, EQLOptionType::Info, Label, Object->GetHelp());
			O.bArchive = false;
		};
		B.Section = TEXT("HUD and info");
		Info(TEXT("cg_drawDebug"), TEXT("Info display"));
		Info(TEXT("cg_debugMove"), TEXT("Movement display"));
		Info(TEXT("cg_drawLatency"), TEXT("Performance display"));
		Info(TEXT("cl_netgraph"), TEXT("Network display"));
		Info(TEXT("cg_lagometer"), TEXT("Lagometer styles"));
		Info(TEXT("cg_lagometerX"), TEXT("Lagometer X"));
		Info(TEXT("cg_lagometerY"), TEXT("Lagometer Y"));
		Info(TEXT("cg_lagometerScale"), TEXT("Lagometer size"));
		Info(TEXT("cg_lagometerOpacity"), TEXT("Lagometer opacity"));
		Info(TEXT("cg_teamOverlayStyle"), TEXT("Team overlay style"));
		B.Section = TEXT("Weapons and effects");
		Info(TEXT("cg_gunAlpha"), TEXT("Weapon opacity"));
		Info(TEXT("cg_lightningStyle"), TEXT("Lightning beam (4 = thin, 6 = Thin Shaft 2: very thin line)"));
		Info(TEXT("cg_enemyLightningStyle"), TEXT("Enemy lightning beam"));
		Info(TEXT("cg_beamOrigin"), TEXT("Beam origin"));
		Info(TEXT("r_hdWeaponTextures"), TEXT("HD weapon textures"));
		Info(TEXT("cg_backflips"), TEXT("Backflips"));
		Info(TEXT("g_hitboxes"), TEXT("Hitboxes"));
		Info(TEXT("cg_showHitboxes"), TEXT("Show hitboxes"));
		Info(TEXT("cg_landDip"), TEXT("Landing dip"));
		Info(TEXT("cg_damageFlash"), TEXT("Damage flash"));
		Info(TEXT("cg_damageFlashColor"), TEXT("Damage flash color"));
		Info(TEXT("cg_vignette"), TEXT("Vignette"));
		B.Section = TEXT("Graphics");
		Info(TEXT("r_graphicsPreset"), TEXT("Graphics preset"));
		Info(TEXT("r_quality"), TEXT("Quality"));
		Info(TEXT("r_renderScale"), TEXT("Render scale"));
		Info(TEXT("r_oneFrameThreadLag"), TEXT("Parallel rendering (1 = more fps, 0 = least delay)"));
		Info(TEXT("r_mapChunks"), TEXT("Map in pieces (1 = only visible parts drawn, more fps)"));
		Info(TEXT("r_antiAlias"), TEXT("Anti-aliasing"));
		Info(TEXT("r_sharpen"), TEXT("Sharpen"));
		Info(TEXT("r_saturation"), TEXT("Saturation"));
		Info(TEXT("r_contrast"), TEXT("Contrast"));
		Info(TEXT("r_exposure"), TEXT("Exposure"));
		Info(TEXT("r_mapOverBrightCap"), TEXT("Overbright cap"));
		Info(TEXT("r_dynamicLightScale"), TEXT("Dynamic light scale"));
		Info(TEXT("r_hdTextures"), TEXT("HD textures"));
		Info(TEXT("r_ue5Graphics"), TEXT("UE5 graphics"));
		Info(TEXT("r_ue5Specular"), TEXT("UE5 highlights"));
		Info(TEXT("r_lumenSun"), TEXT("Lumen sun"));
		Info(TEXT("lumensun"), TEXT("New point for the Lumen sun"));
		Info(TEXT("r_lumenRayTracing"), TEXT("Lumen ray tracing"));
		Info(TEXT("r_lumenSunIntensity"), TEXT("Lumen sun strength"));
		Info(TEXT("r_lumenBaked"), TEXT("Lumen fill light"));
		Info(TEXT("r_hdTextureSize"), TEXT("HD texture size"));
		Info(TEXT("r_hdRelief"), TEXT("HD relief"));
		Info(TEXT("r_hdShadows"), TEXT("HD shadows"));
		Info(TEXT("r_lodBias"), TEXT("Model detail (-3 = smoother models)"));
		Info(TEXT("r_realism"), TEXT("Realism mode"));
		Info(TEXT("r_realismMotionBlur"), TEXT("Realism: motion blur"));
		Info(TEXT("r_realismDOF"), TEXT("Realism: depth of field"));
		Info(TEXT("r_realismGrain"), TEXT("Realism: film grain"));
		Info(TEXT("r_realismLens"), TEXT("Realism: bodycam lens"));
		Info(TEXT("r_realismGodrays"), TEXT("Realism: sun rays and light in the air"));
		Info(TEXT("r_realismShake"), TEXT("Realism: camera movement"));
		Info(TEXT("cl_viewMode"), TEXT("View mode"));
		B.Section = TEXT("Gore");
		Info(TEXT("cg_gibStyle"), TEXT("Gore style"));
		Info(TEXT("cg_pixelWeapons"), TEXT("Pixel weapons"));
		Info(TEXT("cg_bodyTime"), TEXT("Dead bodies"));
		Info(TEXT("cg_ownHitEffects"), TEXT("Hit effects on you"));
		Info(TEXT("cg_gunNoClip"), TEXT("Gun never in walls"));
		Info(TEXT("cg_drawOwnLegs"), TEXT("Own legs"));
		Info(TEXT("cg_playerLean"), TEXT("Player lean"));
		B.Section = TEXT("Menu and sound");
		Info(TEXT("cg_menuMusic"), TEXT("Menu music"));
		Info(TEXT("ui_menuMap"), TEXT("Menu background map"));
		Info(TEXT("ui_menuBots"), TEXT("Menu bots"));
		Info(TEXT("ui_menuFlightSpeed"), TEXT("Menu camera speed"));
		Info(TEXT("cg_loadingScreen"), TEXT("Loading screen"));
		Info(TEXT("s_soundsFollow"), TEXT("Sounds follow players"));
		Info(TEXT("s_ambient"), TEXT("Ambient sounds (now off by default)"));
		Info(TEXT("cl_voice"), TEXT("Voice chat"));
		Info(TEXT("s_voiceVolume"), TEXT("Voice volume"));
		Info(TEXT("cl_testVoice"), TEXT("Voice test"));
		Info(TEXT("s_killBeepVolume"), TEXT("Kill beep volume"));
		B.Section = TEXT("Server and physics");
		Info(TEXT("pm_preset"), TEXT("Physics preset"));
		Info(TEXT("g_voteTime"), TEXT("Vote time"));
		Info(TEXT("g_voteDelay"), TEXT("Vote delay"));
		Info(TEXT("cg_chatTime"), TEXT("Chat time"));
		Info(TEXT("cg_chatLines"), TEXT("Chat lines"));
		Info(TEXT("sv_maxRewind"), TEXT("Lag compensation"));
		Info(TEXT("sv_maxCmdBufferMs"), TEXT("Command buffer"));
		Info(TEXT("g_railLowHealthDamage"), TEXT("Railgun 100 at 100 health or less"));
		Info(TEXT("sv_perfLog"), TEXT("Server performance log (baseq3/logs)"));
		Info(TEXT("sv_mapRotation"), TEXT("Map rotation"));
		Info(TEXT("sv_dummyMove"), TEXT("Test dummy"));
		Info(TEXT("g_megaRespawnAfterBonus"), TEXT("Mega timer"));
		Info(TEXT("g_projectileTeleport"), TEXT("Projectiles through teleporters"));
		Info(TEXT("g_grenadeJumpPads"), TEXT("Grenades on jump pads"));
		Info(TEXT("g_portalKeepAngle"), TEXT("Portal angle"));
		Info(TEXT("g_teleportKeepAngle"), TEXT("Teleporter angle"));
		Info(TEXT("pm_crouchLedge"), TEXT("Crouch onto ledges"));
		Info(TEXT("g_q3Splash"), TEXT("Quake III splash"));
		Info(TEXT("sv_voice"), TEXT("Voice chat allowed"));
		Info(TEXT("sv_voiceTeamOnly"), TEXT("Voice team only"));
		Info(TEXT("sv_allowDownload"), TEXT("Map download"));
		Info(TEXT("sv_dlRate"), TEXT("Download speed"));
		Info(TEXT("sv_dlMaxMB"), TEXT("Largest download"));
		// commands of the player controller (no console object to read the help from): the help given here
		auto Fixed = [&B](const TCHAR* Name, const TCHAR* Label, const TCHAR* Help)
		{
			FQLOption& O = B.Add(Name, EQLOptionType::Info, Label, Help);
			O.bArchive = false;
		};
		B.Section = TEXT("Console commands");
		Info(TEXT("startserver"), TEXT("Start a server"));
		Info(TEXT("factory"), TEXT("Change the mode"));
		Info(TEXT("factorylist"), TEXT("List the modes"));
		Info(TEXT("vid_restart"), TEXT("Reload textures (r_picmip)"));
		Fixed(TEXT("give portalgun"), TEXT("Portal gun"), TEXT("give portalgun <player id | me>: gives or takes the portal gun (railgun shoots portals). Server admin only (the same baseq3/admin.key on your PC and the server)."));
		Fixed(TEXT("taunt"), TEXT("Taunt"), TEXT("taunt (or +button3): Quake III's gesture - your model waves and says its taunt, also while running. Default key J for new binds."));
		Info(TEXT("status"), TEXT("Players with their ids"));
		Info(TEXT("players"), TEXT("Player ids (short)"));
		Info(TEXT("condump"), TEXT("Save the console"));
		Info(TEXT("maplist"), TEXT("List the maps"));
		Info(TEXT("fs_path"), TEXT("Quake file folders"));
		Info(TEXT("importcfg"), TEXT("Import a config"));
		Info(TEXT("qlconsole"), TEXT("Own console"));
		Info(TEXT("con_ownConsole"), TEXT("Own console always"));
		// typed into the chat (T), not the console: only for the server admin (the same baseq3/admin.key as the server)
		auto Admin = Fixed;
		B.Section = TEXT("Admin chat commands");
		Admin(TEXT("!map"), TEXT("Change the map"), TEXT("Chat: !map <map> [mode], e.g. !map ts_ca1 ca pql vamp. No vote. Server admin only (baseq3/admin.key, the same on your PC and the server)."));
		Admin(TEXT("!kick"), TEXT("Kick a player"), TEXT("Chat: !kick <player id | name> (ids: status in the console). A bot by its name. Server admin only."));
		Admin(TEXT("!restart"), TEXT("Restart the match"), TEXT("Chat: !restart - back to the warmup on this map. Server admin only."));
		Admin(TEXT("!nextmap"), TEXT("Next map"), TEXT("Chat: !nextmap - the next map of the server's rotation (sv_mapRotation). Server admin only."));
		Admin(TEXT("!addbot"), TEXT("Add a bot"), TEXT("Chat: !addbot [skill 1-5] [name], e.g. !addbot 5. Server admin only."));
		Admin(TEXT("!kickbots"), TEXT("Remove all bots"), TEXT("Chat: !kickbots - every bot goes, bot_count is set to 0. Server admin only."));
		Admin(TEXT("!rcon"), TEXT("Server console"), TEXT("Chat: !rcon <command>, e.g. !rcon timelimit 10 or !rcon status. Runs on the server console, the answer comes back in the chat. Server admin only."));
	}

	TArray<FQLOption> Build()
	{
		FBuilder B;

		// ---------------------------------------------------------------------------------------------
		B.Page = EQLOptionPage::Game;
		B.Section = TEXT("Mouse");
		B.Range(TEXT("sensitivity"), TEXT("Sensitivity"),
			TEXT("Like Quake Live: degrees per mouse count = m_yaw × sensitivity. The same value as in QL feels the same."), 0.1f, 20.f, 0.05f);
		B.Choice(TEXT("m_pitch"), TEXT("Mouse vertical"), TEXT("Mouse forward looks up (normal) or down (inverted)."),
			{ { TEXT("Normal"), TEXT("0.022") }, { TEXT("Inverted"), TEXT("-0.022") } });
		B.Range(TEXT("m_yaw"), TEXT("Degrees per count (horizontal)"), TEXT("Quake default 0.022. Only change it to convert your sensitivity from another game."),
			0.005f, 0.05f, 0.001f);
		B.Range(TEXT("cl_mouseAccel"), TEXT("Acceleration"),
			TEXT("Mouse acceleration like Quake Live: fast movements turn further than slow ones. 0 = off (raw input, default)."), 0.f, 1.f, 0.01f);
		B.Range(TEXT("cl_mouseAccelPower"), TEXT("Acceleration: curve"), TEXT("2 = linear (QL default), higher = steeper."), 1.f, 4.f, 0.1f);
		B.Range(TEXT("cl_mouseAccelOffset"), TEXT("Acceleration: from"), TEXT("Acceleration only starts above this mouse speed (counts per millisecond)."), 0.f, 10.f, 0.05f);
		B.Range(TEXT("cl_mouseSensCap"), TEXT("Acceleration: at most"), TEXT("Highest sensitivity the acceleration may reach. 0 = no limit."), 0.f, 20.f, 0.05f);
		B.Bool(TEXT("m_filter"), TEXT("Mouse smoothing"), TEXT("Averages the mouse over two ticks: smoother, but a tiny bit later (QL default off)."));
		B.Range(TEXT("cl_timeNudge"), TEXT("Opponent delay (ms)"), TEXT("Online: show other players later (+, calmer) or earlier (-, extrapolated), like cl_timeNudge in QL. Hits stay exact, the server uses what you saw."), -50.f, 100.f, 1.f);
		B.Bool(TEXT("cl_run"), TEXT("Always run"), TEXT("On = run, the walk key (+speed) walks. Off = the other way round."));

		B.Section = TEXT("Zoom");
		B.Range(TEXT("cg_zoomfov"), TEXT("Zoom field of view"), TEXT("Field of view while zooming (+zoom, default: right mouse button)."), 10.f, 90.f, 0.5f);
		B.Bool(TEXT("cg_zoomToggle"), TEXT("Toggle zoom"), TEXT("On: the key turns the zoom on and off. Off: zoomed while it is held."));
		B.Bool(TEXT("cg_zoomOutOnDeath"), TEXT("Zoom out on death"), TEXT("The zoom ends when you die."));
		B.Range(TEXT("cg_zoomSensitivity"), TEXT("Zoom sensitivity"),
			TEXT("1 = the mouse slows down in proportion while zoomed (feels the same on screen), 0 = unchanged."), 0.f, 1.f, 0.05f);
		B.Bool(TEXT("cg_zoomScaling"), TEXT("Smooth zoom"), TEXT("On: the zoom glides in and out. Off: it jumps at once."));

		B.Section = TEXT("View");
		B.Range(TEXT("cg_fov"), TEXT("Field of view (FOV)"), TEXT("Horizontal field of view like Quake: measured at 4:3 and widened for widescreen. The same value as in QL."),
			80.f, 130.f, 1.f);
		B.Choice(TEXT("cg_drawGun"), TEXT("Weapon in hand"), TEXT("Hidden, normal, still or transparent (opacity: Weapon transparency). Even hidden, shots and beams come from the weapon's muzzle (see Beam starts at)."),
			{ { TEXT("Hidden"), TEXT("0") }, { TEXT("Normal"), TEXT("1") }, { TEXT("Still"), TEXT("2") }, { TEXT("Transparent"), TEXT("3") } });
		B.Range(TEXT("cg_gunX"), TEXT("Weapon forward / back"), TEXT("Moves the weapon forward (+) or back (-), in Quake units."), -20.f, 20.f, 0.5f);
		B.Range(TEXT("cg_gunY"), TEXT("Weapon left / right"), TEXT("Moves the weapon left (+) or right (-)."), -20.f, 20.f, 0.5f);
		B.Range(TEXT("cg_gunZ"), TEXT("Weapon up / down"), TEXT("Moves the weapon up (+) or down (-)."), -20.f, 20.f, 0.5f);
		B.Range(TEXT("cg_gunAlpha"), TEXT("Weapon transparency"), TEXT("Opacity of the weapon when \"Transparent\" (cg_drawGun 3): 0.05 almost invisible, 1 solid."), 0.05f, 1.f, 0.05f);
		B.Bool(TEXT("cg_gunNoClip"), TEXT("Gun never in walls"), TEXT("Your gun is drawn so it never reaches into a wall (the same picture). From the next weapon switch."));
		B.Bool(TEXT("cg_drawOwnLegs"), TEXT("Own legs"), TEXT("You see your own legs when you look down (own; Quake: off)."));
		B.Choice(TEXT("cg_beamOrigin"), TEXT("Beam starts at"),
			TEXT("Where your own shaft beam and rail trail start. Muzzle = follows the weapon, also when you move it up / down. Normal weapon position = from the muzzle as if the weapon were in its normal place (moving it only changes the picture). Below the crosshair = centered just below the crosshair."),
			{ { TEXT("Muzzle"), TEXT("0") }, { TEXT("Normal weapon position"), TEXT("1") }, { TEXT("Below the crosshair"), TEXT("2") } });
		B.Choice(TEXT("cg_kickScale"), TEXT("Screen shake on hits"), TEXT("How much the camera twitches when you are hit. Your aim itself is never moved."),
			{ { TEXT("Off"), TEXT("0") }, { TEXT("Little"), TEXT("0.25") }, { TEXT("Medium"), TEXT("0.5") }, { TEXT("Strong"), TEXT("1") } });
		B.Bool(TEXT("cg_landDip"), TEXT("Dip on landing"), TEXT("The camera dips briefly on hard landings. Off = smooth bunny hopping (default)."));
		B.Choice(TEXT("cg_bob"), TEXT("Weapon bob when running"), TEXT("How much the weapon swings while running (only with \"Normal\" and \"Transparent\"; \"Still\" keeps it still). QL menu: Screen bob on walk."),
			{ { TEXT("Off"), TEXT("0") }, { TEXT("Little"), TEXT("0.25") }, { TEXT("Medium"), TEXT("0.5") }, { TEXT("Strong"), TEXT("1") } });
		B.Range(TEXT("cg_bobup"), TEXT("View bob up / down"), TEXT("The camera rises and falls while running (0 = off, QL default). 0.5 = like Quake III."), 0.f, 1.f, 0.05f);
		B.Range(TEXT("cg_bobpitch"), TEXT("View bob pitch"), TEXT("The camera nods while running (0 = off, QL default)."), 0.f, 1.f, 0.05f);
		B.Range(TEXT("cg_bobroll"), TEXT("View bob roll"), TEXT("The camera tilts sideways while running (0 = off, QL default)."), 0.f, 1.f, 0.05f);
		B.Bool(TEXT("cg_waterWarp"), TEXT("Underwater warp"), TEXT("Under water the view wobbles like in Quake. Off = clear view."));
		B.Choice(TEXT("cl_viewMode"), TEXT("View between ticks"),
			TEXT("Predicted: your own view without delay (default). Interpolated: smoother, but up to one 128 Hz tick later."),
			{ { TEXT("Predicted"), TEXT("0") }, { TEXT("Interpolated"), TEXT("1") } });

		B.Section = TEXT("Crosshair");
		{
			FQLOption& O = B.Choice(TEXT("cg_drawCrosshair"), TEXT("Crosshair"), TEXT("One of Quake Live's 29 crosshairs (gfx/2d/crosshairN). 0 = none."), {});
			O.Choices.Add({ TEXT("Off"), TEXT("0") });
			for (int32 I = 1; I <= 29; ++I)
			{
				O.Choices.Add({ FString::Printf(TEXT("No. %d"), I), FString::FromInt(I) });
			}
		}
		B.Range(TEXT("cg_crosshairSize"), TEXT("Size"), TEXT("Size in pixels at 480 lines (QL: 24 small, 32 medium, 40 large)."), 4.f, 64.f, 1.f);
		B.Range(TEXT("cg_crosshairColor"), TEXT("Color"), TEXT("Color from QL's color bar: 1 red, 4 orange, 7 yellow, 10 light green, 13 green, 16 cyan, 19 blue, 22 purple, 25 white, 26 gray."),
			1.f, 26.f, 1.f);
		B.Range(TEXT("cg_crosshairBrightness"), TEXT("Brightness"), TEXT("Brightness of the crosshair, 0 to 1."), 0.f, 1.f, 0.05f);
		B.Choice(TEXT("cg_crosshairHitStyle"), TEXT("On hits"), TEXT("What the crosshair does when you hit."),
			{ { TEXT("Nothing"), TEXT("0") }, { TEXT("Color flash"), TEXT("2") }, { TEXT("Pulse"), TEXT("6") }, { TEXT("Color flash and pulse"), TEXT("8") } });
		B.Range(TEXT("cg_crosshairHitColor"), TEXT("Hit color"), TEXT("Color on hits, from QL's color bar (1 = red)."), 1.f, 26.f, 1.f);
		B.Range(TEXT("cg_crosshairHitTime"), TEXT("Hit display (ms)"), TEXT("How long the hit color stays."), 50.f, 1000.f, 10.f);
		B.Range(TEXT("cg_crosshairX"), TEXT("Crosshair left / right"), TEXT("Moves the crosshair (in 640×480 pixels, + = right)."), -100.f, 100.f, 1.f);
		B.Range(TEXT("cg_crosshairY"), TEXT("Crosshair up / down"), TEXT("Moves the crosshair (+ = down)."), -100.f, 100.f, 1.f);
		B.Bool(TEXT("cg_crosshairHealth"), TEXT("Color by health"), TEXT("The crosshair shows your health: white, yellow below 66, red below 25."));
		B.Bool(TEXT("cg_crosshairPulse"), TEXT("Pulse on items"), TEXT("The crosshair grows briefly when you pick up an item."));
		B.Bool(TEXT("cg_drawCrosshairTeamHealth"), TEXT("Team health under the crosshair"), TEXT("Health / armor of a teammate below their name."));
		B.Bool(TEXT("cg_forceDrawCrosshair"), TEXT("Crosshair when dead"), TEXT("The crosshair stays visible while you are dead."));
		B.Bool(TEXT("cg_drawCrosshairNames"), TEXT("Names under the crosshair"), TEXT("The name of the player you aim at."));
		B.Range(TEXT("cg_drawCrosshairNamesOpacity"), TEXT("Names opacity"), TEXT("Opacity of the names under the crosshair."), 0.f, 1.f, 0.05f);
		B.Bool(TEXT("cg_enemyCrosshairNames"), TEXT("Enemy names"), TEXT("Names for enemies as well."));
		B.Range(TEXT("cg_enemyCrosshairNamesOpacity"), TEXT("Enemy names opacity"), TEXT("Opacity of enemy names (your QL: 0.2)."), 0.f, 1.f, 0.05f);
		B.Bool(TEXT("cg_teammateCrosshairNames"), TEXT("Teammate names"), TEXT("Names for teammates."));
		B.Range(TEXT("cg_teammateCrosshairNamesOpacity"), TEXT("Teammate names opacity"), TEXT("Opacity of teammate names."), 0.f, 1.f, 0.05f);

		B.Section = TEXT("HUD");
		B.Text(TEXT("name"), TEXT("Player name"), TEXT("Your name on servers and in the scoreboard (Quake color codes like ^1 work). In the console: name <your name>."));
		B.Text(TEXT("cg_hudFiles"), TEXT("Quake Live HUD"),
			TEXT("The .cfg with the .menu files of your QL HUD (e.g. ui/r0berto2.cfg). Empty = the one from your QL config, none = built-in HUD. Reloads at once."));
		B.Bool(TEXT("cg_draw2D"), TEXT("Show HUD"), TEXT("Off = no HUD at all (for videos and screenshots)."));
		B.Choice(TEXT("cg_levelTimerDirection"), TEXT("Match clock"), TEXT("Counts down to the time limit or up with the time played."),
			{ { TEXT("Down to the limit"), TEXT("1") }, { TEXT("Up"), TEXT("0") } });
		B.Bool(TEXT("cg_drawInputCmds"), TEXT("Show keys"), TEXT("Shows which movement, jump, crouch and fire keys you press (for videos and practice)."));
		B.Range(TEXT("cg_drawInputCmdsSize"), TEXT("Keys size"), TEXT("Size of the key display (640×480 pixels)."), 8.f, 64.f, 1.f);
		B.Range(TEXT("cg_drawInputCmdsX"), TEXT("Keys X"), TEXT("Center of the key display (0-640, 320 = center)."), 0.f, 640.f, 5.f);
		B.Range(TEXT("cg_drawInputCmdsY"), TEXT("Keys Y"), TEXT("Center of the key display (0-480, 240 = center)."), 0.f, 480.f, 5.f);
		B.Bool(TEXT("cg_drawSprites"), TEXT("Icons above players"), TEXT("Off = no icons above players (powerups, team triangles)."));
		B.Choice(TEXT("cg_powerupPOIs"), TEXT("Powerup above its holder"), TEXT("The powerup icon above its holder's head (your QL: also through walls)."),
			{ { TEXT("Off"), TEXT("0") }, { TEXT("When visible"), TEXT("1") }, { TEXT("Also through walls"), TEXT("2") } });
		B.Range(TEXT("cg_poiMaxWidth"), TEXT("Icon near"), TEXT("Size of the icons above nearby players."), 8.f, 64.f, 1.f);
		B.Range(TEXT("cg_poiMinWidth"), TEXT("Icon far"), TEXT("Size of the icons above distant players."), 4.f, 64.f, 1.f);
		B.Bool(TEXT("cg_drawStatus"), TEXT("Status bar"), TEXT("The built-in display of health, armor, ammo and weapon bar."));
		B.Text(TEXT("cg_damagePlum"), TEXT("Damage numbers"), TEXT("With which weapons the damage rises from the target as a number: g mg sg gl rl lg rg pg (empty = never). Your QL: sg rl g pg ..."));
		B.Choice(TEXT("cg_damagePlumColorStyle"), TEXT("Damage number color"), TEXT("White or colored by damage (white, yellow from 25, orange from 50, red from 75)."),
			{ { TEXT("White"), TEXT("0") }, { TEXT("By damage"), TEXT("1") } });
		B.Bool(TEXT("cg_scorePlums"), TEXT("Score on frag"), TEXT("Your new score rises from the fragged player."));
		B.Bool(TEXT("cg_drawFragMessages"), TEXT("Frag message"), TEXT("\"You fragged X\" and your place in the middle of the screen."));
		B.Bool(TEXT("cg_drawAttacker"), TEXT("Show attacker"), TEXT("Who hit you last, top right for 10 s."));
		B.Bool(TEXT("cg_drawItemPickups"), TEXT("Item names"), TEXT("The name of an item you picked up."));
		B.Bool(TEXT("cg_drawRewards"), TEXT("Medal picture"), TEXT("The picture of the medal (Excellent, Impressive ...) in the middle of the screen."));
		B.Bool(TEXT("cg_teammateNames"), TEXT("Team names above heads"), TEXT("Team modes: the names above the team triangles."));
		B.Range(TEXT("cg_teammatePOIsMaxWidth"), TEXT("Team triangle near"), TEXT("Largest size of the team triangles (QL 25)."), 4.f, 64.f, 1.f);
		B.Range(TEXT("cg_teammatePOIsMinWidth"), TEXT("Team triangle far"), TEXT("Smallest size of the team triangles (QL 5)."), 2.f, 64.f, 1.f);
		B.Range(TEXT("cg_drawHitFriendTime"), TEXT("Teammate hit (ms)"), TEXT("A teammate's triangle shows for this long that they were hit (0 = never)."), 0.f, 2000.f, 50.f);
		B.Range(TEXT("cg_drawDeadFriendTime"), TEXT("Dead teammate (ms)"), TEXT("The place where a teammate died stays marked this long (0 = not at all)."), 0.f, 30000.f, 500.f);
		B.Bool(TEXT("cg_drawTeamOverlay"), TEXT("Team overlay"), TEXT("Team modes: a list of your teammates with health / armor, weapon and quad."));
		B.Range(TEXT("cg_drawTeamOverlaySize"), TEXT("Team overlay size"), TEXT("Text size of the team overlay (QL 0.16)."), 0.08f, 0.4f, 0.01f);
		B.Range(TEXT("cg_drawTeamOverlayOpacity"), TEXT("Team overlay opacity"), TEXT("Opacity of the background."), 0.f, 1.f, 0.05f);
		B.Range(TEXT("cg_drawTeamOverlayX"), TEXT("Team overlay X"), TEXT("Distance from the left (640×480; 0 = top right)."), 0.f, 640.f, 5.f);
		B.Range(TEXT("cg_drawTeamOverlayY"), TEXT("Team overlay Y"), TEXT("Distance from the top (640×480)."), 0.f, 480.f, 5.f);
		B.Bool(TEXT("cg_selfOnTeamOverlay"), TEXT("Show yourself"), TEXT("You are listed in the team overlay too."));
		B.Range(TEXT("cg_teamOverlayStyle"), TEXT("Team overlay style"), TEXT("0 Quake Live (with the location of each teammate), 1 compact, 2 with health and armor bars."), 0.f, 2.f, 1.f);
		B.Choice(TEXT("cg_weaponBar"), TEXT("Weapon bar"), TEXT("Where the weapon bar is. Classic = like Quake III, only briefly when switching weapons."),
			{ { TEXT("Off"), TEXT("0") }, { TEXT("Left"), TEXT("1") }, { TEXT("Right"), TEXT("2") }, { TEXT("Bottom center"), TEXT("3") }, { TEXT("Classic"), TEXT("4") } });
		B.Bool(TEXT("cg_drawFullWeaponBar"), TEXT("All weapons in the bar"), TEXT("On = all weapons (missing ones dimmed), off = only the ones you have."));
		B.Choice(TEXT("cg_drawAmmoWarning"), TEXT("Ammo warning"), TEXT("\"LOW AMMO WARNING\" / \"OUT OF AMMO\" for the weapon in hand."),
			{ { TEXT("Off"), TEXT("0") }, { TEXT("Large"), TEXT("1") }, { TEXT("Small"), TEXT("2") } });
		B.Range(TEXT("cg_lowAmmoWarningPercentile"), TEXT("Warn below"), TEXT("Share of the full ammo below which you are warned (0.2 = 20 %: below 5 rockets, below 30 MG rounds)."), 0.01f, 1.f, 0.01f);
		B.Choice(TEXT("cg_lowAmmoWarningSound"), TEXT("Warning sound"), TEXT("Sound when ammo runs low."),
			{ { TEXT("Off"), TEXT("0") }, { TEXT("Hiss"), TEXT("1") }, { TEXT("Click"), TEXT("2") } });
		B.Choice(TEXT("cg_lowAmmoWeaponBarWarning"), TEXT("Color ammo in the bar"), TEXT("Red when a weapon is empty; optionally also yellow when it runs low."),
			{ { TEXT("Off"), TEXT("0") }, { TEXT("Red when empty"), TEXT("1") }, { TEXT("Yellow low, red empty"), TEXT("2") } });
		B.Bool(TEXT("cg_drawFPS"), TEXT("Frames per second"), TEXT("Shows the fps top right."));
		B.Bool(TEXT("cg_drawSpeed"), TEXT("Speed"), TEXT("Your speed in u/s below the crosshair (in QL: cg_speedometer)."));
		B.Bool(TEXT("cl_netgraph"), TEXT("Network display"), TEXT("Ping, jitter, packet loss, server tick rate and prediction corrections (in QL: cg_lagometer)."));
		B.Bool(TEXT("cg_drawLatency"), TEXT("Performance display"), TEXT("fps, frame times, 1 % low and the time from input to picture."));
		B.Range(TEXT("cg_drawDebug"), TEXT("Info display"), TEXT("Top left: 1 = movement and performance (tick, speed, ground, timers, fps), 2 = also the network values."), 0.f, 2.f, 1.f);
		B.Range(TEXT("cg_lagometer"), TEXT("Lagometer"), TEXT("0 off, 1 Quake Live graph, 2 graph with ping and loss, 3 big graph with all net values, 4 one line of text."), 0.f, 4.f, 1.f);
		B.Range(TEXT("cg_lagometerX"), TEXT("Lagometer X"), TEXT("Distance from the left (640×480; -1 = bottom right)."), -1.f, 640.f, 5.f);
		B.Range(TEXT("cg_lagometerY"), TEXT("Lagometer Y"), TEXT("Distance from the top (640×480; -1 = bottom right)."), -1.f, 480.f, 5.f);
		B.Range(TEXT("cg_lagometerScale"), TEXT("Lagometer size"), TEXT("1 = Quake Live's size."), 0.25f, 4.f, 0.25f);
		B.Range(TEXT("cg_lagometerOpacity"), TEXT("Lagometer opacity"), TEXT("Opacity of its background."), 0.f, 1.f, 0.05f);
		B.Bool(TEXT("cg_debugMove"), TEXT("Movement display"), TEXT("Position, speed, ground, timers and the parts of the last jump."));

		B.Section = TEXT("Weapon effects");
		B.Choice(TEXT("cg_lightningStyle"), TEXT("Lightning gun beam"), TEXT("Quake Live's five beams, plus Thin Shaft 2 (own): only a very thin plain round line. Can be switched while firing."),
			{ { TEXT("Default (QL)"), TEXT("1") }, { TEXT("QuakeWorld (zigzag)"), TEXT("2") }, { TEXT("Team Arena"), TEXT("3") }, { TEXT("Thin beam"), TEXT("4") },
				{ TEXT("Wide beam"), TEXT("5") }, { TEXT("Thin Shaft 2 (thin line)"), TEXT("6") } });
		B.Choice(TEXT("cg_enemyLightningStyle"), TEXT("Enemy lightning beam"), TEXT("The beam of the enemies (teammates keep yours)."),
			{ { TEXT("Same as yours"), TEXT("0") }, { TEXT("Default (QL)"), TEXT("1") }, { TEXT("QuakeWorld (zigzag)"), TEXT("2") }, { TEXT("Team Arena"), TEXT("3") },
				{ TEXT("Thin beam"), TEXT("4") }, { TEXT("Wide beam"), TEXT("5") }, { TEXT("Thin Shaft 2 (thin line)"), TEXT("6") } });
		B.Bool(TEXT("cg_lightningImpact"), TEXT("LG impact"), TEXT("The sparkle where the beam hits."));
		B.Choice(TEXT("cg_railStyle"), TEXT("Railgun trail"), TEXT("The beam with small discs (QL default) or with the large spiral (like Quake II)."),
			{ { TEXT("Beam with discs"), TEXT("1") }, { TEXT("With spiral"), TEXT("2") } });
		B.Range(TEXT("r_railWidth"), TEXT("Rail discs / spiral"), TEXT("Width of the discs and the spiral of the rail trail (QL 16)."), 2.f, 32.f, 1.f);
		B.Range(TEXT("r_railCoreWidth"), TEXT("Rail beam width"), TEXT("Width of the rail beam (QL 6)."), 1.f, 16.f, 0.5f);
		B.Range(TEXT("r_railSegmentLength"), TEXT("Rail disc spacing"), TEXT("Spacing of the small discs (QL 32)."), 8.f, 128.f, 2.f);
		B.Range(TEXT("cg_railTrailTime"), TEXT("Railgun trail (ms)"), TEXT("How long the trail stays (QL: 100 short, 400 medium, 1500 long)."), 100.f, 2000.f, 50.f);
		B.Range(TEXT("color1"), TEXT("Rail color beam"), TEXT("Color of your rail beam from QL's color bar 1-26 (7 yellow, 13 green, 19 blue, 25 white). Others see your trail in your colors."), 1.f, 26.f, 1.f);
		B.Range(TEXT("color2"), TEXT("Rail color spiral"), TEXT("Color of the spiral / discs of your rail trail (1-26)."), 1.f, 26.f, 1.f);
		B.Bool(TEXT("cg_predictLocalRailShots"), TEXT("Own rail trail at once"), TEXT("On = your trail appears at once. Off = only when the server confirms the shot (only a difference online)."));
		B.Range(TEXT("cg_trueLightning"), TEXT("LG beam follows the crosshair"), TEXT("1 = the beam stays exactly on the crosshair (almost everyone plays like this). Lower values let it swing behind when aiming fast. The damage always follows the crosshair."), 0.f, 1.f, 0.05f);
		B.Range(TEXT("cg_lightningImpactCap"), TEXT("LG impact smaller up close"), TEXT("Closer than this many units the impact sparkle gets smaller so it does not fill the view (QL 96)."), 0.f, 400.f, 8.f);
		B.Choice(TEXT("cg_plasmaStyle"), TEXT("Plasma balls"), TEXT("Only the balls or with a trail of sparks."), { { TEXT("No trail"), TEXT("1") }, { TEXT("Spark trail"), TEXT("2") } });
		B.Range(TEXT("cg_brassTime"), TEXT("Shell casings (ms)"), TEXT("How long the casings of MG and shotgun stay (0 = none, Quake III 2500)."), 0.f, 10000.f, 250.f);
		B.Bool(TEXT("cg_smoke_SG"), TEXT("Shotgun smoke"), TEXT("A puff of smoke at the shotgun's muzzle."));
		B.Range(TEXT("cg_smokeGrowth_RL"), TEXT("Rocket smoke growth"), TEXT("How much the smoke puffs of the rocket trail grow (1 = normal, 0 = not at all)."), 0.f, 2.f, 0.1f);
		B.Range(TEXT("cg_smokeGrowth_GL"), TEXT("Grenade smoke growth"), TEXT("How much the smoke puffs of the grenade trail grow."), 0.f, 2.f, 0.1f);
		B.Bool(TEXT("cg_bubbleTrail"), TEXT("Bubbles under water"), TEXT("Rockets, grenades and plasma leave air bubbles under water."));
		B.Text(TEXT("cg_weaponColor_grenade"), TEXT("Own grenades"), TEXT("Color of your grenades, 0xRRGGBBAA (0xFFFFFFFF = normal)."));
		B.Text(TEXT("cg_grenadeEnemyColor"), TEXT("Enemy grenades"), TEXT("Color of enemy grenades (your QL: 0xFF0000FF = red)."));
		B.Text(TEXT("cg_grenadeTeamColor"), TEXT("Team grenades"), TEXT("Color of your teammates' grenades."));
		B.Choice(TEXT("cg_forceEnemyWeaponColor"), TEXT("Enemy rail trail"), TEXT("Enemy rail trails in their own colors or in your enemy bright colors."),
			{ { TEXT("Their colors"), TEXT("0") }, { TEXT("Enemy colors"), TEXT("1") } });
		B.Choice(TEXT("cg_forceTeamWeaponColor"), TEXT("Team rail trail"), TEXT("Your teammates' rail trails in their colors or in your team bright colors."),
			{ { TEXT("Their colors"), TEXT("0") }, { TEXT("Team colors"), TEXT("1") } });
		B.Bool(TEXT("cg_trueShotgun"), TEXT("True shotgun pattern"), TEXT("On = the impacts show exactly the server's pattern. Off = they scatter randomly like in Quake III (the hits are the same either way)."));
		B.Bool(TEXT("r_hdWeaponTextures"), TEXT("HD weapon textures"), TEXT("Quake Live's weapon textures at 4 times the resolution (AI upscaled, same look, sharper). Off = the originals. Applies to the weapon in hand at once."));
		B.Bool(TEXT("cg_muzzleFlash"), TEXT("Muzzle flash"), TEXT("The muzzle flash of your own weapon."));
		B.Bool(TEXT("cg_noProjectileTrail"), TEXT("No smoke trails"), TEXT("On = rockets and grenades leave no smoke behind."));
		B.Choice(TEXT("cg_smokeRadius_RL"), TEXT("Rocket smoke"), TEXT("Thickness of the smoke trail behind rockets."),
			{ { TEXT("None"), TEXT("0") }, { TEXT("Thin"), TEXT("8") }, { TEXT("Medium"), TEXT("16") }, { TEXT("Thick"), TEXT("32") } });
		B.Choice(TEXT("cg_smokeRadius_GL"), TEXT("Grenade smoke"), TEXT("Thickness of the smoke trail behind grenades."),
			{ { TEXT("None"), TEXT("0") }, { TEXT("Thin"), TEXT("8") }, { TEXT("Medium"), TEXT("32") }, { TEXT("Thick"), TEXT("64") } });
		B.Bool(TEXT("cg_marks"), TEXT("Marks on walls"), TEXT("Bullet holes, burn marks and blood on walls and floors."));
		B.Range(TEXT("cg_impactMarkTime"), TEXT("Marks stay (ms)"), TEXT("How long the marks stay on the walls."), 1000.f, 60000.f, 500.f);

		B.Section = TEXT("Hits and damage");
		B.Bool(TEXT("cg_impactSparks"), TEXT("Hit sparks"), TEXT("Small sparks where you hit an enemy (not with explosive weapons)."));
		B.Bool(TEXT("cg_ownHitEffects"), TEXT("Hit effects on you"), TEXT("Impact flashes, sparks and blood of shots that hit you, in your own view. Quake: off (they sat right in front of your eyes)."));
		B.Choice(TEXT("cg_impactSparksLifetime"), TEXT("Spark duration"), TEXT("How long the hit sparks glow."),
			{ { TEXT("Short"), TEXT("250") }, { TEXT("Medium"), TEXT("500") }, { TEXT("Long"), TEXT("1000") } });
		B.Range(TEXT("cg_impactSparksSize"), TEXT("Spark size"), TEXT("Size of the hit sparks (2-16, QL 8)."), 2.f, 16.f, 1.f);
		B.Choice(TEXT("cg_impactSparksVelocity"), TEXT("Sparks fly"), TEXT("Whether the sparks rise, stay or fall."),
			{ { TEXT("Up fast"), TEXT("128") }, { TEXT("Up medium"), TEXT("96") }, { TEXT("Up slow"), TEXT("64") }, { TEXT("Stay"), TEXT("0") },
				{ TEXT("Down slow"), TEXT("-64") }, { TEXT("Down medium"), TEXT("-96") }, { TEXT("Down fast"), TEXT("-128") } });
#if !UE_BUILD_SHIPPING
		// not in the release build (user 25.11.)
		B.Bool(TEXT("cg_showHitboxes"), TEXT("Show hitboxes"), TEXT("Shows around every player the Quake III box (movement) in green, the hit cylinder in blue and the head in red. Only offline, as host or with sv_cheats 1."));
#endif
		B.Choice(TEXT("cg_hitBeep"), TEXT("Hit sound"), TEXT("The sound when you hit an enemy. Descending: lower for big hits."),
			{ { TEXT("Off"), TEXT("0") }, { TEXT("One pitch"), TEXT("1") }, { TEXT("Descending"), TEXT("2") }, { TEXT("Ascending"), TEXT("3") } });
		B.Choice(TEXT("cg_killBeep"), TEXT("Frag sound"), TEXT("The sound when you frag someone."),
			{ { TEXT("Off"), TEXT("0") }, { TEXT("Ting"), TEXT("1") }, { TEXT("Tink"), TEXT("2") }, { TEXT("Dramatic"), TEXT("3") }, { TEXT("Voosh"), TEXT("4") },
				{ TEXT("Drum"), TEXT("5") }, { TEXT("Bang"), TEXT("6") }, { TEXT("Ding"), TEXT("7") }, { TEXT("ChaChing"), TEXT("8") } });
		{
			FQLOption& O = B.Choice(TEXT("cg_screenDamage"), TEXT("Hit indicator (color)"),
				TEXT("Quake Live's blotch on the screen when you are hit, shifted toward the attacker. Also 0xRRGGBBAA in the console."), {});
			O.Choices = Colors();
		}
		B.Range(TEXT("cg_screenDamageAlpha"), TEXT("Hit indicator (opacity)"), TEXT("0 = invisible, 255 = full."), 0.f, 255.f, 1.f);
		{
			FQLOption& O = B.Choice(TEXT("cg_screenDamage_Self"), TEXT("Indicator for self damage"), TEXT("The blotch for your own damage too (rocket jumps). Off = not."), {});
			O.Choices = Colors();
		}
		{
			FQLOption& O = B.Choice(TEXT("cg_screenDamage_Team"), TEXT("Indicator for team damage"), TEXT("The blotch when teammates hit you."), {});
			O.Choices = Colors();
		}
		B.Range(TEXT("cg_screenDamageAlpha_Team"), TEXT("Team damage (opacity)"), TEXT("Opacity of the blotch for team damage, 0-255."), 0.f, 255.f, 1.f);
		B.Range(TEXT("cg_damageFlash"), TEXT("Red screen"), TEXT("The whole screen flashes briefly when you are hit: opacity 0 (off) to 1."), 0.f, 1.f, 0.05f);
		{
			FQLOption& O = B.Choice(TEXT("cg_damageFlashColor"), TEXT("Screen flash color"), TEXT("Color of the flash (default red)."), {});
			O.Choices = Colors();
			O.Choices.RemoveAt(0);
		}
		B.Bool(TEXT("cg_damageIndicator"), TEXT("Direction dot"), TEXT("A small red dot on a circle around the crosshair points to the attacker."));
		B.Bool(TEXT("cg_blood"), TEXT("Blood"), TEXT("Blood on hits on players, bloody gibs (the gibs DLC), blood trails, stains and the blood hit cue. Off = no blood at all (Quake Live's electro gibs)."));
		B.Bool(TEXT("cg_pixelWeapons"), TEXT("Pixel weapons"), TEXT("GRIDFALL's weapons built from cubes (own colors) in your hands and on the players instead of Quake Live's models."));
		B.Bool(TEXT("cg_gibs"), TEXT("Gibs"), TEXT("Players blown apart fly in pieces (with the gibs DLC from your workshop)."));
		B.Choice(TEXT("cg_gibStyle"), TEXT("Gore style"),
			TEXT("0 Quake Live (electro gibs). 1 the gibs DLC (workshop 691078677, workshop_gibs.pk3 next to pak00.pk3): Quake III's body parts and blood. 2 the gibs DLC plus blood stains on the walls around and pools under the bodies. 3 Unreal Tournament style: style 2 with 20 chunks thrown harder that lie around 12-18 s. Hit blood, sparks and the number of pieces are the same in every style. Blood off: no blood at all."),
			{ { TEXT("0 Quake Live"), TEXT("0") }, { TEXT("1 Gibs DLC"), TEXT("1") }, { TEXT("2 Maximum (own)"), TEXT("2") }, { TEXT("3 Unreal Tournament"), TEXT("3") } });
		B.Choice(TEXT("cg_bodyTime"), TEXT("Dead bodies"),
			TEXT("How long a dead body stays after its player respawned, then it sinks into the floor (Quake: 5 s). With Gib corpses on, explosions burst it."),
			{ { TEXT("Quake Live (5 s)"), TEXT("5") }, { TEXT("15 s"), TEXT("15") }, { TEXT("30 s"), TEXT("30") }, { TEXT("60 s"), TEXT("60") }, { TEXT("Gone at the respawn"), TEXT("0") } });

		B.Section = TEXT("Enemies and items");
		B.Choice(TEXT("model"), TEXT("Your model"), TEXT("The model the others see you as (unless they force one), with its voice and footsteps."),
			{ { TEXT("Sarge"), TEXT("sarge") } }).bModels = true;
		B.Choice(TEXT("cg_forceEnemyModel"), TEXT("Enemy model"), TEXT("Draw every enemy with this model (and its voice). Off = each player as they chose."),
			{ { TEXT("Off (their own)"), TEXT("") } }).bModels = true;
		B.Choice(TEXT("cg_forceEnemySkin"), TEXT("Enemy skin"), TEXT("Bright = easy to see, in the colors below (cg_enemyUpperColor ...), sport, red, blue."),
			{ { TEXT("Default"), TEXT("") }, { TEXT("Bright"), TEXT("bright") }, { TEXT("Sport"), TEXT("sport") }, { TEXT("Red"), TEXT("red") }, { TEXT("Blue"), TEXT("blue") } });
		B.Text(TEXT("cg_enemyUpperColor"), TEXT("Bright: enemy upper"), TEXT("Color of the upper body with the bright skin: 0xRRGGBB or like QL 0xRRGGBBAA (your QL: 0xff40ff0 = light green), 1-7 or a letter (r g y b c m w)."));
		B.Text(TEXT("cg_enemyLowerColor"), TEXT("Bright: enemy legs"), TEXT("Color of the legs with the bright skin."));
		B.Text(TEXT("cg_enemyHeadColor"), TEXT("Bright: enemy head"), TEXT("Color of the head with the bright skin."));
		B.Choice(TEXT("cg_forceTeamModel"), TEXT("Team model"), TEXT("Draw your teammates with this model in team modes. Off = each teammate as they chose."),
			{ { TEXT("Off (their own)"), TEXT("") } }).bModels = true;
		B.Text(TEXT("cg_forceRedTeamModel"), TEXT("Red team model"), TEXT("Team modes: the model of all red players (empty = as usual)."));
		B.Text(TEXT("cg_forceBlueTeamModel"), TEXT("Blue team model"), TEXT("Team modes: the model of all blue players (empty = as usual)."));
		B.Choice(TEXT("cg_forceTeamSkin"), TEXT("Team skin"), TEXT("Skin of your teammates (empty = the team color red / blue)."),
			{ { TEXT("Team color"), TEXT("") }, { TEXT("Bright"), TEXT("bright") }, { TEXT("Sport"), TEXT("sport") } });
		B.Text(TEXT("cg_teamUpperColor"), TEXT("Bright: team upper"), TEXT("Color of the upper body with your team's bright skin (your QL: w = white)."));
		B.Text(TEXT("cg_teamLowerColor"), TEXT("Bright: team legs"), TEXT("Color of the legs with your team's bright skin."));
		B.Text(TEXT("cg_teamHeadColor"), TEXT("Bright: team head"), TEXT("Color of the head with your team's bright skin."));
		B.Bool(TEXT("cg_shadows"), TEXT("Shadows under players"), TEXT("A dark blob under every player (like Quake III), paler the higher they are."));
		B.Range(TEXT("cg_smokeRadius_haste"), TEXT("Haste smoke"), TEXT("Size of the smoke puffs behind players with haste (0 = none)."), 0.f, 16.f, 1.f);
		B.Range(TEXT("cg_smokeRadius_flight"), TEXT("Flight smoke"), TEXT("Size of the puffs under flying players (0 = none)."), 0.f, 16.f, 1.f);
		B.Range(TEXT("cg_smokeRadius_dust"), TEXT("Dust on landing"), TEXT("Size of the dust clouds on hard landings (0 = none)."), 0.f, 16.f, 1.f);
		B.Range(TEXT("cg_playerLean"), TEXT("Players lean"), TEXT("Player models lean into their movement, mostly on jump pads (0 = off)."), 0.f, 1.f, 0.1f);
		B.Bool(TEXT("cg_deadBodyDarken"), TEXT("Darken corpses"), TEXT("Dead players with the bright skin turn dark (color below), like in OSP and CPMA."));
		B.Text(TEXT("cg_deadBodyColor"), TEXT("Corpse color"), TEXT("Color of dead bright-skin players, 0xRRGGBBAA (QL 0x101010FF = almost black)."));
		B.Bool(TEXT("cg_drawFriend"), TEXT("Team triangles"), TEXT("Team modes: a triangle above every teammate, also through walls."));
		B.Bool(TEXT("cg_simpleItems"), TEXT("Simple items"), TEXT("Items as flat 2D icons instead of 3D models (easier to see)."));
		B.Range(TEXT("cg_simpleItemsRadius"), TEXT("Icon size"), TEXT("Size of the simple items (8 small, 15 normal, 22 large)."), 8.f, 22.f, 1.f);
		B.Bool(TEXT("cg_simpleItemsBob"), TEXT("Icons bob"), TEXT("The simple items bob up and down."));
		B.Range(TEXT("cg_simpleItemsHeightOffset"), TEXT("Icon height"), TEXT("How high the simple items float above their spot (Quake units)."), -16.f, 32.f, 1.f);
		B.Bool(TEXT("cg_backflips"), TEXT("Backflips"), TEXT("Player models do a backflip when jumping backward (Quake III animation). Off = normal jump."));
		B.Choice(TEXT("cg_itemFx"), TEXT("Item effects"), TEXT("Whether items bob, rotate and grow when they appear."),
			{ { TEXT("Bob, rotate, grow"), TEXT("7") }, { TEXT("Bob and rotate"), TEXT("3") }, { TEXT("Rotate only"), TEXT("2") }, { TEXT("Bob only"), TEXT("1") },
				{ TEXT("None"), TEXT("0") } });

		B.Section = TEXT("Sound");
		B.Range(TEXT("s_volume"), TEXT("Volume"), TEXT("Overall volume."), 0.f, 1.f, 0.05f);
		B.Bool(TEXT("cg_menuMusic"), TEXT("Main menu music"), TEXT("Music in the main menu: every .mp3 / .ogg / .wav in baseq3/music, one after the other. Off = quiet."));
		B.Bool(TEXT("cg_loadingScreen"), TEXT("Loading screen"), TEXT("While a map loads: black, the map's picture and name, instead of the half-built world."));
		B.Range(TEXT("s_musicVolume"), TEXT("Music volume"), TEXT("Loudness of the main menu music (Quake Live's s_musicVolume; 0 = no music)."), 0.f, 1.f, 0.05f);
		B.Range(TEXT("ui_menuBots"), TEXT("Menu bots"), TEXT("Bots fighting a silent, endless free for all behind the main menu (0 = none). From the next time the menu opens."), 0.f, 16.f, 1.f);
		B.Range(TEXT("ui_menuFlightSpeed"), TEXT("Menu camera speed"), TEXT("Speed of the camera flight behind the main menu (units per second)."), 60.f, 600.f, 10.f);
		B.Range(TEXT("s_announcerVolume"), TEXT("Announcer"), TEXT("Volume of the announcer (Fight, Excellent, Quad Damage ...)."), 0.f, 1.f, 0.05f);
		B.Range(TEXT("s_killBeepVolume"), TEXT("Frag sound"), TEXT("Volume of the frag sound."), 0.f, 1.f, 0.05f);
		B.Bool(TEXT("s_muteWhenUnfocused"), TEXT("Mute in background"), TEXT("No sound while the game is not in the foreground."));
		B.Bool(TEXT("cl_voice"), TEXT("Voice chat"), TEXT("Talk while the push-to-talk key (+voice) is held and hear the others. In team modes only your team hears you."));
		B.Range(TEXT("s_voiceVolume"), TEXT("Voice volume"), TEXT("Loudness of the other players' voices."), 0.f, 2.f, 0.05f);
		B.Choice(TEXT("cg_announcer"), TEXT("Announcer voice"), TEXT("The announcer's voice from your QL files: normal, female or \"evil\" (your QL: 3). Off = no announcer."),
			{ { TEXT("Off"), TEXT("0") }, { TEXT("Normal"), TEXT("1") }, { TEXT("Female"), TEXT("2") }, { TEXT("Evil"), TEXT("3") } });
		B.Bool(TEXT("cg_announcerRewardsVO"), TEXT("Announce medals"), TEXT("The announcer says Excellent, Impressive ... (your QL: off)."));
		B.Bool(TEXT("cg_announcerLeadsVO"), TEXT("Announce the lead"), TEXT("\"You have taken / lost the lead\"."));
		B.Bool(TEXT("cg_announcerTiesVO"), TEXT("Announce ties"), TEXT("\"You are tied for the lead\", \"Teams are tied\"."));
		B.Bool(TEXT("s_ambient"), TEXT("Ambient sounds"), TEXT("The sounds of the map (water, wind, fire, machines)."));
		B.Bool(TEXT("s_soundsFollow"), TEXT("Sounds follow players"), TEXT("Like Quake III: a player's sounds move with the player, and the sounds of the player you look through have no direction. Off = they stay where they started."));
		B.Bool(TEXT("cg_buzzerSound"), TEXT("Buzzer at match end"), TEXT("The buzzer when a match ends."));
		B.Bool(TEXT("cg_playTeamVO"), TEXT("Team announcements"), TEXT("Announcements like \"Red team leads\" and \"Teams are tied\"."));

		B.Section = TEXT("Console");
		B.Range(TEXT("con_height"), TEXT("Console height"), TEXT("How far the console (^) reaches down, as a part of the screen (Quake Live's con_height)."), 0.1f, 1.f, 0.05f);
		B.Range(TEXT("con_opacity"), TEXT("Console opacity"), TEXT("How dark the console's background is (con_opacity; 0 = see-through)."), 0.f, 1.f, 0.05f);
		B.Choice(TEXT("con_timestamps"), TEXT("Console times"), TEXT("A clock time in front of each new console line (con_timestamps)."),
			{ { TEXT("Off"), TEXT("0") }, { TEXT("Hours and minutes"), TEXT("1") }, { TEXT("With seconds"), TEXT("2") } });

		B.Section = TEXT("Weapon switching");
		B.Bool(TEXT("cg_autoswitch"), TEXT("Switch to new weapons"), TEXT("A weapon you pick up for the first time goes into your hand at once."));
		B.Bool(TEXT("cg_switchOnEmpty"), TEXT("Switch when empty"), TEXT("When the ammo runs out, the game switches to the best weapon with ammo."));
		B.Bool(TEXT("cg_switchToEmpty"), TEXT("Empty weapons selectable"), TEXT("Next / previous weapon also selects weapons without ammo."));
		B.Text(TEXT("cg_preferredStartingWeapons"), TEXT("Weapon after spawn"), TEXT("Which weapon is in hand after spawning, the first one you have counts: e.g. rl rg lg (your QL: rl). Empty = the usual one."));

		B.Section = TEXT("Movement");
		B.Bool(TEXT("cg_autohop"), TEXT("Auto hop"), TEXT("Holding jump jumps again right on every landing (if the server allows pmove_AutoHop)."));
		B.Choice(TEXT("pm_preset"), TEXT("Movement"), TEXT("Vanilla Quake Live or Promode. Applies offline and on your own server. PQL has no footsteps (like QL's PQL factories with dmflags 32)."),
			{ { TEXT("VQL"), TEXT("VQL") }, { TEXT("PQL"), TEXT("PQL") } });
		B.Range(TEXT("bot_skill"), TEXT("Bot skill"), TEXT("For new bots (addbot, bot_count): 1 very easy to 5 nightmare."), 1.f, 5.f, 1.f);

		B.Section = TEXT("Quake files");
		B.Text(TEXT("fs_basepath"), TEXT("Quake Live folder"), TEXT("Optional: a Quake Live folder you set by hand. Empty = only the game's own baseq3 folder (nothing is searched).")).bNextMap = true;

		B.Section = TEXT("Weapon configs");
		B.Text(TEXT("cg_weaponConfig"), TEXT("On every switch"), TEXT("Commands on every weapon switch, before the weapon's own (e.g. sensitivity 2; cg_drawGun 1)."));
		B.Text(TEXT("cg_weaponConfig_g"), TEXT("Gauntlet"), TEXT("Commands when you take the gauntlet."));
		B.Text(TEXT("cg_weaponConfig_mg"), TEXT("Machinegun"), TEXT("Commands when you take the machinegun."));
		B.Text(TEXT("cg_weaponConfig_sg"), TEXT("Shotgun"), TEXT("Commands when you take the shotgun."));
		B.Text(TEXT("cg_weaponConfig_gl"), TEXT("Grenade launcher"), TEXT("Commands when you take the grenade launcher."));
		B.Text(TEXT("cg_weaponConfig_rl"), TEXT("Rocket launcher"), TEXT("Commands when you take the rocket launcher."));
		B.Text(TEXT("cg_weaponConfig_lg"), TEXT("Lightning gun"), TEXT("Commands when you take the lightning gun (e.g. sensitivity 1.25; cg_drawGun 0)."));
		B.Text(TEXT("cg_weaponConfig_rg"), TEXT("Railgun"), TEXT("Commands when you take the railgun."));
		B.Text(TEXT("cg_weaponConfig_pg"), TEXT("Plasma gun"), TEXT("Commands when you take the plasma gun."));

		// ---------------------------------------------------------------------------------------------
		B.Page = EQLOptionPage::Video;
		B.Section = TEXT("Display");
		B.Add(TEXT("r_customWidth"), EQLOptionType::Resolution, TEXT("Resolution"), TEXT("The screen resolution. Desktop = that of your monitor."));
		B.Choice(TEXT("r_fullscreen"), TEXT("Mode"), TEXT("Fullscreen has the least delay. Borderless = a window covering the whole screen."),
			{ { TEXT("Window"), TEXT("0") }, { TEXT("Fullscreen"), TEXT("1") }, { TEXT("Borderless fullscreen"), TEXT("2") } });
		B.Bool(TEXT("r_swapInterval"), TEXT("VSync"), TEXT("No tearing, but up to one frame more delay and at most as many fps as the monitor has Hz. For Quake: off."));
		B.Range(TEXT("com_maxfps"), TEXT("Max fps"), TEXT("Upper limit of frames per second. 0 = unlimited (recommended; the game logic always runs at 128 Hz)."), 0.f, 1000.f, 5.f);
		B.Bool(TEXT("r_mapChunks"), TEXT("Map in pieces"), TEXT("On = the map is cut into pieces when it loads (on your PC, every map): only what you can see is drawn, more fps, the same picture. Off = the whole map drawn every frame. On the next map load.")).bNextMap = true;
		B.Bool(TEXT("r_oneFrameThreadLag"), TEXT("Parallel rendering"), TEXT("On = the game prepares the next frame while the last one is still being drawn: far more fps, about one frame more buffer. Off = one after the other: the least delay per frame, fewer fps."));
		B.Range(TEXT("r_renderScale"), TEXT("Render resolution (%)"), TEXT("Below 100 = faster, but blurrier."), 50.f, 200.f, 5.f);

		B.Section = TEXT("Picture");
		B.Range(TEXT("r_exposure"), TEXT("Brightness"), TEXT("Fixed exposure (EV100): lower = brighter. Default 3."), -2.f, 8.f, 0.25f);
		B.Range(TEXT("r_gamma"), TEXT("Gamma"), TEXT("Brightness of the midtones like r_gamma in Quake Live: 1 = normal, more = brighter."), 0.5f, 2.5f, 0.05f);
		B.Choice(TEXT("r_mapOverBrightBits"), TEXT("Map brightness"), TEXT("How bright the lightmaps of the Quake maps are (QL: 2 = medium). On the next map load."),
			{ { TEXT("Dark (0)"), TEXT("0") }, { TEXT("Low (1)"), TEXT("1") }, { TEXT("Medium (2)"), TEXT("2") }, { TEXT("High (3)"), TEXT("3") } }).bNextMap = true;
		B.Choice(TEXT("r_overBrightBits"), TEXT("Overall brightness"), TEXT("The whole picture ×2 or ×4 like the old gamma ramp (0 = like in a window). On the next map load."),
			{ { TEXT("Normal (0)"), TEXT("0") }, { TEXT("Bright (1)"), TEXT("1") }, { TEXT("Very bright (2)"), TEXT("2") } }).bNextMap = true;
		B.Choice(TEXT("r_ambientScale"), TEXT("Light on players"), TEXT("The least light players, weapons and items get (QL: 1 little, 10 medium, 100 a lot)."),
			{ { TEXT("Little"), TEXT("1") }, { TEXT("Medium"), TEXT("10") }, { TEXT("A lot"), TEXT("100") } });
		B.Choice(TEXT("r_antiAlias"), TEXT("Anti-aliasing"), TEXT("Off = sharpest. TAA smooths better but blurs a little in motion (TSR is disabled: it crashed on this PC)."),
			{ { TEXT("Off"), TEXT("0") }, { TEXT("FXAA"), TEXT("1") }, { TEXT("TAA"), TEXT("2") } });
		B.Choice(TEXT("r_dynamicLight"), TEXT("Dynamic light"),
			TEXT("Light from explosions, rockets, plasma, muzzle flashes and powerups. Players only = on players, weapons and items. Walls too = it also lights the map's walls and floors, like the dlights in Quake."),
			{ { TEXT("Off"), TEXT("0") }, { TEXT("Players and items only"), TEXT("1") }, { TEXT("Walls too"), TEXT("2") } });
		B.Range(TEXT("r_dynamicLightScale"), TEXT("Light on walls"), TEXT("Brightness of the light on walls with \"Walls too\" (1 = normal)."), 0.f, 3.f, 0.05f);
		B.Bool(TEXT("r_vertexLight"), TEXT("Vertex light"), TEXT("The maps lit only by their vertex colors instead of lightmaps: flat, bright, calm - the classic competitive look (your QL: on). On the next map load.")).bNextMap = true;
		B.Range(TEXT("r_intensity"), TEXT("Texture brightness"), TEXT("Brightens the map textures like r_intensity in Quake (1 = normal). On the next map load."), 0.5f, 3.f, 0.05f).bNextMap = true;
		B.Range(TEXT("r_mapOverBrightCap"), TEXT("Map brightness cap"), TEXT("Highest brightness of the map lighting (255 = no cap, lower = the brightest spots dimmed). On the next map load."), 64.f, 255.f, 1.f).bNextMap = true;
		B.Bool(TEXT("r_fullbright"), TEXT("Fullbright"), TEXT("Every texture at full brightness, no shadows (only offline, as host or with sv_cheats). On the next map load.")).bNextMap = true;
		B.Bool(TEXT("r_teleporterFlash"), TEXT("Teleporter flash"), TEXT("A white flash when you teleport or spawn."));
		B.Bool(TEXT("cg_vignette"), TEXT("Dark screen edges"), TEXT("The edges of the picture get a little darker (vignette)."));

		B.Section = TEXT("Graphics preset");
		B.Choice(TEXT("r_graphicsPreset"), TEXT("Preset"),
			TEXT("Sets many graphics values at once (everything stays adjustable afterwards). Competitive = vertex light, coarser textures, plain sky, 2D items, no smoke, no casings, no gibs, no bloom: calm picture, most fps. Quake Live = like the original. Nice = HD textures and HD weapons, stronger picture, TAA, light on walls. Maximum = also 150 % resolution and 16× texture filtering. Maximum (everything on) = also UE5 graphics, the Lumen sun with ray tracing (on an RT card), smoother player and weapon models and shadows from the HD lights - the most beautiful picture, costs the most fps. Map values from the next map load."),
			{ { TEXT("Own settings"), TEXT("-1") }, { TEXT("Competitive"), TEXT("0") }, { TEXT("Quake Live"), TEXT("1") }, { TEXT("Nice"), TEXT("2") }, { TEXT("Maximum"), TEXT("3") },
				{ TEXT("Maximum (everything on)"), TEXT("4") } });

		B.Section = TEXT("Better graphics (optional)");
		B.Choice(TEXT("r_quality"), TEXT("Graphics level"),
			TEXT("Normal = the usual picture. Enhanced = stronger bloom, richer colors, more contrast, sharpened, TAA anti-aliasing. Maximum = also 150 % render resolution (needs a lot more GPU). Plus anisotropic filtering 8× / 16× (from the next map load) and light from explosions and rockets on the walls. Sets the values below; Normal resets everything."),
			{ { TEXT("Normal"), TEXT("0") }, { TEXT("Enhanced"), TEXT("1") }, { TEXT("Maximum"), TEXT("2") } });
		B.Bool(TEXT("r_bloom"), TEXT("Bloom"), TEXT("Bright lights and explosions glow softly into their surroundings (like r_bloom in QL)."));
		B.Range(TEXT("r_bloomIntensity"), TEXT("Bloom strength"), TEXT("0.675 = normal, more = stronger."), 0.f, 3.f, 0.05f);
		B.Range(TEXT("r_saturation"), TEXT("Saturation"), TEXT("1 = normal, 0 = gray, more = stronger colors."), 0.f, 2.f, 0.02f);
		B.Range(TEXT("r_contrast"), TEXT("Contrast"), TEXT("1 = normal."), 0.5f, 1.5f, 0.02f);
		B.Choice(TEXT("r_anisotropy"), TEXT("Anisotropic filtering"),
			TEXT("Floors and walls stay sharp in the distance and at flat angles (with the trilinear texture filter). On the next map load."),
			{ { TEXT("Off"), TEXT("0") }, { TEXT("2×"), TEXT("2") }, { TEXT("4×"), TEXT("4") }, { TEXT("8×"), TEXT("8") }, { TEXT("16×"), TEXT("16") } }).bNextMap = true;
		B.Range(TEXT("r_sharpen"), TEXT("Sharpen"), TEXT("Sharpens the final picture (good with TAA): 0 off, 0.5 a bit, 1 strong."), 0.f, 2.f, 0.05f);

		B.Section = TEXT("HD textures (optional)");
		B.Bool(TEXT("r_hdTextures"), TEXT("HD textures"), TEXT("Quake maps with photorealistic 2K materials (relief, gloss, reflections) instead of the QL textures, where the pack HD/hd_textures.txt has some - eyetoeye first. Glowing surfaces (lamps, lava) become real lights. On the next map load.")).bNextMap = true;
		B.Bool(TEXT("r_ue5Graphics"), TEXT("UE5 graphics"), TEXT("Every plain map surface and your gun lit like UE5 in the map's own light: relief and gloss made from the Quake textures, highlights that move with your view, lamps and lava as real lights with shadows, explosions lighting the walls, reflections, glow and ambient occlusion. The Quake colors stay. Off = the original Quake look. On the next map load.")).bNextMap = true;
		B.Range(TEXT("r_ue5Specular"), TEXT("UE5 highlights"), TEXT("How strong the highlights are with UE5 graphics (0 none, 1.5 normal, 3 very glossy). On the next map load."), 0.f, 3.f, 0.1f).bNextMap = true;
		B.Bool(TEXT("r_lumenSun"), TEXT("Lumen sun"), TEXT("Maps with a sky: a sun at a random point of the sky (always the same strength) lights the map for real - sunlight through openings, real shadows of walls and roofs, Lumen light and reflections. The baked Quake light only fills in. Turns on UE5 graphics. Costs frames. On the next map load; the console command lumensun picks a new point of the sky.")).bNextMap = true;
		B.Bool(TEXT("r_lumenRayTracing"), TEXT("Lumen ray tracing"), TEXT("Lumen sun with a ray tracing card (RTX 20 and newer, RX 6000 and newer): the map is traced in hardware, the best bounce light on every map. Off (or another card): Lumen without ray tracing, it sees only what is on the screen. On the next map load.")).bNextMap = true;
		B.Range(TEXT("r_lumenSunIntensity"), TEXT("Lumen sun strength"), TEXT("How bright the sun is (lux), always the same."), 1.f, 30.f, 0.5f);
		B.Range(TEXT("r_lumenBaked"), TEXT("Lumen fill light"), TEXT("How much of the baked Quake light stays with the Lumen sun (0 = none, darker shadows; 1 = all). On the next map load."), 0.f, 1.f, 0.05f).bNextMap = true;
		B.Choice(TEXT("r_hdTextureSize"), TEXT("HD resolution"), TEXT("2048 = full sharpness (a lot of video memory), 1024 = half the memory. On the next map load."),
			{ { TEXT("2048"), TEXT("2048") }, { TEXT("1024"), TEXT("1024") } }).bNextMap = true;
		B.Range(TEXT("r_hdRelief"), TEXT("HD relief"), TEXT("How deep the joints and bumps of the HD textures look (1 = normal)."), 0.f, 2.f, 0.1f);
		B.Bool(TEXT("r_hdShadows"), TEXT("HD lights with shadows"), TEXT("The lights of glowing surfaces cast shadows (costs fps). On the next map load.")).bNextMap = true;

		B.Section = TEXT("Realism mode (optional)");
		B.Bool(TEXT("r_realism"), TEXT("Realism mode"), TEXT("Makes every map look as real as possible, automatically: a real sun from the map's own sky with shadows and Lumen light, lamps and lava as real lights, surfaces with relief, gloss and reflections, sun rays and light in the air, a mirror-like metal gun (a transparent gun is drawn solid), and a bodycam camera: wide-angle lens, eyes that adapt to dark and bright, motion blur, depth of field, film grain, camera movement. Costs a lot of fps. Map parts on the next map load, the camera at once.")).bNextMap = true;
		B.Range(TEXT("r_realismMotionBlur"), TEXT("Motion blur"), TEXT("Realism mode: blur when you turn and move (0 = off, 1 = strong, like a 30 fps camera)."), 0.f, 1.f, 0.05f);
		B.Bool(TEXT("r_realismDOF"), TEXT("Depth of field"), TEXT("Realism mode: what is under the crosshair is sharp, things far behind it get blurry; your gun stays sharp."));
		B.Range(TEXT("r_realismGrain"), TEXT("Film grain"), TEXT("Realism mode: camera noise in the picture (0 = off, 1 = strong)."), 0.f, 1.f, 0.05f);
		B.Range(TEXT("r_realismLens"), TEXT("Bodycam lens"), TEXT("Realism mode: wide-angle bulge, color fringes at the edges, dark corners and lens flares (0 = off, 1 = strong)."), 0.f, 1.f, 0.05f);
		B.Bool(TEXT("r_realismGodrays"), TEXT("Sun rays and light in the air"), TEXT("Realism mode: godrays from the sun and light visible in the air (beams through windows, lamp cones); the maps' painted light beams are hidden then. Costs fps. On the next map load.")).bNextMap = true;
		B.Range(TEXT("r_realismShake"), TEXT("Camera movement"), TEXT("Realism mode: the body camera moves with your steps, breathing and landings (0 = off, 1 = strong). Only the picture: the crosshair stays where your shots go."), 0.f, 1.f, 0.05f);

		B.Section = TEXT("Quake Live post processing");
		B.Bool(TEXT("r_enablePostProcess"), TEXT("Post processing"), TEXT("Off = no bloom, no color correction, no vignette (the raw picture)."));
		B.Bool(TEXT("r_enableColorCorrect"), TEXT("Color correction"), TEXT("Off = saturation, contrast and scene values are not applied."));
		B.Range(TEXT("r_bloomBrightThreshold"), TEXT("Bloom threshold"), TEXT("How bright something must be to glow (QL 0.25; higher = only the brightest lights)."), 0.f, 1.f, 0.05f);
		B.Range(TEXT("r_bloomBlurRadius"), TEXT("Bloom size"), TEXT("How far the glow reaches (QL 5)."), 1.f, 16.f, 0.5f);
		B.Range(TEXT("r_bloomBlurScale"), TEXT("Size ×"), TEXT("Scales the size of the glow (QL 1)."), 0.25f, 3.f, 0.05f);
		B.Range(TEXT("r_bloomBlurFalloff"), TEXT("Bloom falloff"), TEXT("How fast the glow fades outward (QL 0.75; lower = softer and wider)."), 0.f, 1.f, 0.05f);
		B.Range(TEXT("r_bloomPasses"), TEXT("Bloom passes"), TEXT("More passes = stronger, wider glow (QL 1)."), 1.f, 4.f, 1.f);
		B.Range(TEXT("r_bloomSceneIntensity"), TEXT("Picture under the bloom"), TEXT("Brightness of the picture while bloom is on (QL 1)."), 0.f, 2.f, 0.05f);
		B.Range(TEXT("r_bloomSceneSaturation"), TEXT("Colors under the bloom"), TEXT("Saturation while bloom is on (QL 1)."), 0.f, 2.f, 0.05f);
		B.Range(TEXT("r_sceneIntensity"), TEXT("Picture brightness"), TEXT("Brightness of the whole picture (QL 1)."), 0.f, 2.f, 0.05f);
		B.Range(TEXT("r_sceneSaturation"), TEXT("Picture saturation"), TEXT("Saturation of the whole picture (QL 1, 0 = gray)."), 0.f, 2.f, 0.05f);

		B.Section = TEXT("Textures and sky");
		B.Choice(TEXT("r_picmip"), TEXT("Texture detail"), TEXT("Like Quake Live's r_picmip: higher = blurrier walls, calmer picture. Effects and HUD stay sharp. Applies with vid_restart (console) or the next map load."),
			{ { TEXT("Full (0)"), TEXT("0") }, { TEXT("1"), TEXT("1") }, { TEXT("2"), TEXT("2") }, { TEXT("3"), TEXT("3") }, { TEXT("4"), TEXT("4") }, { TEXT("5"), TEXT("5") } }).bNextMap = true;
		B.Choice(TEXT("r_textureMode"), TEXT("Texture filter"), TEXT("None = pixelated like in the old days, bilinear or trilinear (smoothest). On the next map load."),
			{ { TEXT("None"), TEXT("0") }, { TEXT("Bilinear"), TEXT("1") }, { TEXT("Trilinear"), TEXT("2") } }).bNextMap = true;
		B.Choice(TEXT("r_lodBias"), TEXT("Model detail"), TEXT("Quake Live (-2) = Quake Live's full player and weapon models. Smoother (-3, own) = the same models made rounder on this PC from your Quake Live files: 4 times the triangles, the same animations. Players and the weapon in hand switch at once, weapons lying on the map from the next map load."),
			{ { TEXT("Quake Live (-2)"), TEXT("-2") }, { TEXT("Smoother (-3)"), TEXT("-3") } });
		B.Bool(TEXT("r_fastSky"), TEXT("Plain sky"), TEXT("The sky as a plain color instead of its picture (less distraction). Switches at once."));
		B.Text(TEXT("r_fastSkyColor"), TEXT("Sky color"), TEXT("Color of the plain sky as 0xRRGGBB (0x000000 = black). Switches at once."));

		BuildRules(B);
		BuildPhysics(B);

		// ---------------------------------------------------------------------------------------------
		B.Section = TEXT("Movement");
		B.Key(TEXT("+forward"), TEXT("Forward"));
		B.Key(TEXT("+back"), TEXT("Back"));
		B.Key(TEXT("+moveleft"), TEXT("Left"));
		B.Key(TEXT("+moveright"), TEXT("Right"));
		B.Key(TEXT("+moveup"), TEXT("Jump"));
		B.Key(TEXT("+movedown"), TEXT("Crouch"));
		B.Key(TEXT("+speed"), TEXT("Walk"));
		B.Section = TEXT("Combat");
		B.Key(TEXT("+attack"), TEXT("Fire"));
		B.Key(TEXT("+zoom"), TEXT("Zoom"));
		B.Key(TEXT("+button2"), TEXT("Use item"));
		B.Key(TEXT("weapnext"), TEXT("Next weapon"));
		B.Key(TEXT("weapprev"), TEXT("Previous weapon"));
		B.Key(TEXT("weapon 1"), TEXT("Gauntlet"));
		B.Key(TEXT("weapon 2"), TEXT("Machinegun"));
		B.Key(TEXT("weapon 3"), TEXT("Shotgun"));
		B.Key(TEXT("weapon 4"), TEXT("Grenade launcher"));
		B.Key(TEXT("weapon 5"), TEXT("Rocket launcher"));
		B.Key(TEXT("weapon 6"), TEXT("Lightning gun"));
		B.Key(TEXT("weapon 7"), TEXT("Railgun"));
		B.Key(TEXT("weapon 8"), TEXT("Plasma gun"));
		B.Section = TEXT("Other");
		B.Key(TEXT("+scores"), TEXT("Scoreboard"));
		B.Key(TEXT("readyup"), TEXT("Ready (warmup)"));
		B.Key(TEXT("messagemode"), TEXT("Chat"));
		B.Key(TEXT("messagemode2"), TEXT("Team chat"));
		B.Key(TEXT("+voice"), TEXT("Push to talk (voice)"));
		B.Key(TEXT("vote yes"), TEXT("Vote yes"));
		B.Key(TEXT("vote no"), TEXT("Vote no"));
		B.Key(TEXT("kill"), TEXT("Suicide"));
		B.Key(TEXT("screenshotJPEG"), TEXT("Screenshot"));
		BuildNewCmds(B);
		return MoveTemp(B.Table);
	}
}

namespace QLOptions
{
	const TArray<FQLOption>& All()
	{
		static const TArray<FQLOption> Table = Build();
		return Table;
	}

	void RegisterArchived()
	{
		for (const FQLOption& O : All())
		{
			if (O.Page != EQLOptionPage::Keys && O.Page != EQLOptionPage::NewCmds && O.bArchive)
			{
				QLConfig::RegisterArchived(O.Cvar, O.Page == EQLOptionPage::Video);
				if (O.Type == EQLOptionType::Resolution)
				{
					QLConfig::RegisterArchived(TEXT("r_customHeight"), true);
				}
			}
		}
	}

	void ResetPage(EQLOptionPage Page)
	{
		if (Page == EQLOptionPage::NewCmds || Page == EQLOptionPage::Import)
		{
			return; // nothing to reset
		}
		if (Page == EQLOptionPage::Keys)
		{
			QLConfig::SetDefaultBinds();
			return;
		}
		for (const FQLOption& O : All())
		{
			// own texts stay (weapon configs, HUD file, models, folders)
			if (O.Page != Page || (O.Type == EQLOptionType::Text && O.bArchive))
			{
				continue;
			}
			TArray<FString> Names = { O.Cvar };
			if (O.Type == EQLOptionType::Resolution)
			{
				Names.Add(TEXT("r_customHeight"));
			}
			for (const FString& Name : Names)
			{
				// movement values come from pm_preset (below), not from the cvar's own default
				if (Name.StartsWith(TEXT("pmove_")))
				{
					continue;
				}
				if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*Name))
				{
					Var->Set(*Var->GetDefaultValue(), ECVF_SetByConsole);
				}
			}
		}
		if (Page == EQLOptionPage::Physics || Page == EQLOptionPage::Game)
		{
			// the running mode's own values again (a PQL factory keeps its air control); without one, pm_preset
			if (FQLFactories::Get().GetCurrentId().IsEmpty() || !FQLFactories::Get().Apply(FQLFactories::Get().GetCurrentId()))
			{
				QLCvars::ReapplyPreset();
			}
		}
	}
}
