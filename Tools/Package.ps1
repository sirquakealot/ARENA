# Packages the game for other players (Shipping, no debug files; the game's
# own console QLOwnConsole replaces the engine's) into <Out>\ARENA (start: ARENA.exe)
# and the server software into <Out>\ARENA_Server (start: "ARENA Server.bat").
# Both contain NO Quake Live files (PokeMMO model): nothing made from id's maps is in Content, and the
# project's baseq3 is not staged (only our own files: factories, the fireball flipbook). The players copy pak00.pk3
# into baseq3 themselves; their configs (with the HUD) come in through Options -> Import Configs or "importcfg <file>".
#   & Tools\Package.ps1            (about 10-30 min; log: Saved\Logs\Package.log)
#   & Tools\Package.ps1 -SkipBuild (only the folders again from a staged build left in ARENA_Release\Windows)
# -Engine: the UE 5.8 folder (default: $env:UE_ROOT)
param([string]$Out = (Join-Path $PSScriptRoot "..\..\ARENA_Release"), [string]$Engine = $env:UE_ROOT, [switch]$SkipBuild)

if (-not $Engine -or -not (Test-Path $Engine)) { Write-Output "!! set -Engine <UE 5.8 folder> or UE_ROOT"; exit 6 }
$Uat = Join-Path $Engine "Engine\Build\BatchFiles\RunUAT.bat"
$Project = Join-Path $PSScriptRoot "..\bfa2.uproject" | Resolve-Path
$Log = Join-Path $PSScriptRoot "..\Saved\Logs\Package.log"
$Game = Join-Path $Out "Windows"

if (-not $SkipBuild) {
    # -MaxParallelActions=4 for the compile: with all threads MSVC dies with C1001 more often on this CPU
    & $Uat BuildCookRun "-project=$Project" -noP4 -platform=Win64 -clientconfig=Shipping -build -cook -stage -pak -nodebuginfo -archive "-archivedirectory=$Out" -utf8output -unattended "-ubtargs=-MaxParallelActions=4" *> $Log
    $Code = $LASTEXITCODE
    Write-Output ("BuildCookRun exit code " + $Code)
    if ($Code -ne 0) {
        Select-String -Path $Log -Pattern "Error|error " | Select-Object -Last 15 | ForEach-Object { "  " + $_.Line }
        exit $Code
    }
}
if (-not (Test-Path (Join-Path $Game "bfa2.exe"))) { Write-Output "!! no staged build in $Game"; exit 3 }

# the folder the players fill themselves
$Base = Join-Path $Game "baseq3"
New-Item -ItemType Directory -Force (Join-Path $Base "ui"), (Join-Path $Base "scripts") | Out-Null
# the factories (own text files, no id content) where the packaged game reads them: baseq3/scripts
Copy-Item (Join-Path $PSScriptRoot "..\Factories\*.factories") (Join-Path $Base "scripts") -Force
$Readme = @"
ARENA

This game contains no Quake Live files. You need your own copy of Quake Live (Steam).

If Windows says "Microsoft Visual C++ 2015-2022 Redistributable (x64)" is required: run
vc_redist.x64.exe (in ARENA.zip, next to ARENA.exe) once, then start ARENA again.

1. Quake Live files (required)
   Copy pak00.pk3 from your Quake Live folder
   (Steam\steamapps\common\Quake Live\baseq3\pak00.pk3) into this folder (baseq3).

2. Your configs and your HUD (optional)
   Start the game: Options -> Import Configs -> "Add configs..." -> pick your configs
   (repconfig.cfg, autoexec.cfg, your graphics config ... from Steam\steamapps\common\Quake Live\<your id>\baseq3) -> Import.
   A setting that is in more than one config: the newest file wins.
   Your HUD comes along when a config names it (cg_hudFiles) and its ui folder lies next to that config.
   You can also add the HUD file itself (<your id>\baseq3\ui\<name>.cfg).
   Quake Live's low-detail picture settings (r_picmip, r_vertexLight, bloom off) are NOT taken, so the picture
   stays sharp and lit. If you want them too: tick the box on the import page (cl_importLowDetail 1) and import again.
   In the console (^ key): importcfg <full path of the config>
   Or copy your configs into this folder yourself: the game runs autoexec.cfg at the start,
   any other config with "exec <name>" in the console.
   Your settings from the menu are saved here as settings.cfg and video.cfg.

3. Your HUD by hand (optional)
   Copy your HUD files into baseq3\ui (the same layout as in Quake Live, e.g. ui\myhud.cfg)
   and set cg_hudFiles "ui/myhud.cfg".

4. More maps (optional)
   Joining a server that runs a map you do not have: the game downloads it from that server by itself
   (workshop maps and map packs; Quake Live's own maps come from your pak00.pk3).
   The game never searches Steam, the workshop or your Quake Live folder: only what you copy in counts.
   Workshop maps and race packs: copy their .pk3 files into this folder (baseq3), e.g. from
   Steam\steamapps\workshop\content\282440\<item id>\. Each pk3 with maps is only active for its own maps.
   Single maps: their .bsp into baseq3\maps. Then restart the game or type fs_restart in the console.

5. Game modes (factories)
   baseq3\scripts\*.factories, the same format as Quake Live.
   Main menu -> Multiplayer -> Start Server: pick the map and the mode (e.g. CA PQL VAMP), then Start Server.
   In the console: map <map> <mode>: a game type (ffa, duel, tdm, ctf, ca) with "pql" and / or "vamp",
   e.g. "map campgrounds ca", "map eyetoeye ca pql vamp", "map bloodrun ffa pql", "map toxicity duel vamp".
   pql = PQL movement (air control, ramp jumps, instant weapon switch) and PQL weapon values; vamp = vampiric
   damage, 250 health, no armor. A factory id from the files works too (e.g. pqlvamp, battleroyale).

6. Menu music (optional)
   Copy your songs (.mp3 / .ogg / .wav) into baseq3\music: they play one after the other in the main menu (cg_menuMusic 1).

7. Spectating
   Escape -> Spectate (or Join Game / Join Red / Join Blue to play again). In the console: team s, team f, join,
   follow <name>. As a spectator Fire follows the next player, Jump goes back to the free camera.

8. Voice chat
   Hold the push-to-talk key and speak: V for new players, or your own "+voice" bind from your Quake Live config.
   In team modes only your team hears you. Options -> Game -> Sound: voice chat on/off, voice volume.
   No sound from your microphone: Windows Settings -> Privacy -> Microphone -> allow desktop apps.

9. Hosting without playing (server software)
   "ARENA Server.bat" next to ARENA.exe starts a server without a game window: a text console instead.
   Its settings: baseq3\server.cfg. Players and server need the same release (the server turns others away).

10. Gore (optional)
   Quake Live's gibs DLC: Steam workshop item 691078677 (subscribe in Steam), then copy
   Steam\steamapps\workshop\content8244091078677\workshop_gibs.pk3 next to pak00.pk3.
   Options -> Game: Gore style (cg_gibStyle 0 Quake Live, 1 gibs DLC, 2 gibs DLC with more blood),
   Dead bodies (cg_bodyTime: how long they lie), Blood, Gibs, Pixel weapons (cg_pixelWeapons).

11. New rules (server, Options -> Rules)
   g_projectileTeleport 1: rockets, grenades and plasma fly through teleporters.
   g_grenadeJumpPads 1: jump pads throw grenades. Both on in your own games, off on the server software
   (its baseq3\server.cfg). g_railLowHealthDamage 100: the rail does 100 to a target with 100 health or less.
   Escape -> Call Vote: pick a map by its picture.
   Online only the server admin changes server settings (g_*, sv_*, bot_*, limits): typed into the console with
   the admin.key they go to the server; the server writes a performance log per map into baseq3\logs.

12. Portal gun (server admin only)
   The admin puts the same secret text (any long random text) into baseq3\admin.key on their PC and on the server. Then in the console: give portalgun <player id>
   (status or players lists the ids, e.g. 259; the name works too; "give portalgun me" = yourself; the same again takes it away).
   The railgun of that player shoots portals: first shot blue, second orange.

13. Admin commands (chat, server admin only: the same admin.key as above)
   !map <map> [mode]     e.g. !map ts_ca1 ca pql vamp (no vote)
   !kick <id | name>     status lists the ids      !restart   back to the warmup
   !nextmap              the next map of sv_mapRotation
   !addbot [skill] [name]   !kickbots (all bots, bot_count 0)
   !rcon <command>       a server console command, the answer comes back in the chat
"@
Set-Content -Path (Join-Path $Base "README.txt") -Value $Readme -Encoding ASCII

$ServerCfg = @"
// ARENA server software: read once when the server starts ("ARENA Server.bat").
// Lines are console commands; "//" starts a comment.

sv_hostname "ARENA Server"      // the server's name
g_password ""                   // empty = public; with a password = private
sv_maxclients 16                // human players (bots do not count)

sv_map "campgrounds"            // first map (the .bat can ask for another one)
sv_factory "pqlvamp"            // game mode: pqlvamp = CA PQL VAMP; ca, ffa, duel, tdm ... (scripts\*.factories)

bot_count 0                     // bots the server keeps in the game
bot_skill 3                     // 1 (easy) .. 5 (hard)

// the maps after each match, "map|factory" separated by spaces; empty = the same map again
sv_mapRotation "campgrounds|pqlvamp asylum|pqlvamp trinity|pqlvamp overkill|pqlvamp quarantine|pqlvamp eyetoeye|pqlvamp"

// the rules of this server (players cannot change them; the admin: here, or !rcon <setting> <value> in the chat)
g_projectileTeleport 0          // 1 = rockets, grenades and plasma fly through teleporters
g_grenadeJumpPads 0             // 1 = jump pads throw grenades
g_railLowHealthDamage 100       // the rail does 100 to a target with 100 health or less (Quake Live), else g_damage_rg 80; 0 = off
sv_perfLog 1                    // a performance log per map in baseq3\logs (to find what to optimize); 0 = off
"@
# the server rules of 23.11. into an older server.cfg (only what is missing; the admin's values stay)
$ServerRules = @(
    @("g_projectileTeleport", "g_projectileTeleport 0          // 1 = rockets, grenades and plasma fly through teleporters"),
    @("g_grenadeJumpPads", "g_grenadeJumpPads 0             // 1 = jump pads throw grenades"),
    @("g_railLowHealthDamage", "g_railLowHealthDamage 100       // the rail does 100 to a target with 100 health or less (Quake Live); 0 = off"),
    @("sv_perfLog", "sv_perfLog 1                    // a performance log per map in baseq3\logs; 0 = off"))
function Add-ServerRules([string]$Cfg) {
    if (-not (Test-Path $Cfg)) { return }
    $Text = [System.IO.File]::ReadAllText($Cfg)
    $Add = ""
    foreach ($R in $ServerRules) { if ($Text -notmatch ("(?m)^\s*(set[as]?\s+)?" + $R[0] + "\b")) { $Add += $R[1] + "`r`n" } }
    if ($Add -ne "") { [System.IO.File]::AppendAllText($Cfg, "`r`n// the rules of this server (players cannot change them; the admin: here, or !rcon <setting> <value>)`r`n" + $Add, [System.Text.Encoding]::ASCII) }
}

$Bat = @"
@echo off
rem ARENA server software: the game hosts without a window (128 tick), a text console opens instead.
rem Settings: baseq3\server.cfg. Port: UDP 7777 (forward it in the router for players from the internet).
rem Players join with Multiplayer -> Join Server (your IP address) or the console (^): connect <your IP>
rem Type "status", "map <name> <factory>", "bot_count 4", "kick <name>", "say <text>" or "quit" into the server console.
set "MAP="
set /p MAP=Map (Enter = the one in server.cfg):
set "FACTORY="
set /p FACTORY=Game mode (Enter = the one in server.cfg, e.g. pqlvamp, ca, ffa):
set "ARGS=-qlserver -nullrhi -nosound -unattended -nosplash -port=7777"
if not "%MAP%"=="" set "ARGS=%ARGS% -map=%MAP%"
if not "%FACTORY%"=="" set "ARGS=%ARGS% -factory=%FACTORY%"
start "" "%~dp0ARENA.exe" %ARGS%
"@

# no id files in the package: nothing of PrivateQL cooked, no pk3 / bsp / Quake media staged
$Cooked = Join-Path $PSScriptRoot "..\Saved\Cooked\Windows\bfa2\Content\PrivateQL"
$Bad = @()
if (Test-Path $Cooked) { $Bad += "cooked PrivateQL: $Cooked" }
$Bad += Get-ChildItem $Game -Recurse -File -Include *.pk3, *.bsp, *.md3, *.tga, *.ogg, *.wav, *.shader, *.pdb | ForEach-Object { $_.FullName }
if ($Bad.Count -gt 0) {
    Write-Output "!! id / Quake files in the package:"
    $Bad | Select-Object -First 20 | ForEach-Object { "   " + $_ }
    exit 2
}
$Size = (Get-ChildItem $Game -Recurse -File | Measure-Object -Property Length -Sum).Sum / 1MB

# ---- the server software: the same build in its own folder, with its own baseq3 (server.cfg, factories) ----------
$Server = Join-Path $Out "ARENA_Server"
New-Item -ItemType Directory -Force $Server | Out-Null
foreach ($Dir in "Engine", "bfa2") {
    $Target = Join-Path $Server $Dir
    if (Test-Path $Target) { Remove-Item -Recurse -Force $Target }
    Copy-Item (Join-Path $Game $Dir) $Target -Recurse -Force
}
Get-ChildItem $Game -File | ForEach-Object { Copy-Item $_.FullName (Join-Path $Server $_.Name) -Force }
if (Test-Path (Join-Path $Server "ARENA.exe")) { Remove-Item (Join-Path $Server "ARENA.exe") -Force }
Rename-Item (Join-Path $Server "bfa2.exe") "ARENA.exe"
$ServerBase = Join-Path $Server "baseq3"
New-Item -ItemType Directory -Force (Join-Path $ServerBase "scripts"), (Join-Path $ServerBase "maps") | Out-Null
Copy-Item (Join-Path $PSScriptRoot "..\Factories\*.factories") (Join-Path $ServerBase "scripts") -Force
# the admin's own server.cfg stays (like every other file in the server's baseq3)
if (-not (Test-Path (Join-Path $ServerBase "server.cfg"))) { Set-Content -Path (Join-Path $ServerBase "server.cfg") -Value $ServerCfg -Encoding ASCII }
Add-ServerRules (Join-Path $ServerBase "server.cfg")
Set-Content -Path (Join-Path $Server "ARENA Server.bat") -Value $Bat -Encoding ASCII
$ServerReadme = @"
ARENA - server software

Hosts ARENA games without a game window (128 tick). It is the game itself running headless: no graphics card needed.

1. Copy pak00.pk3 from your Quake Live folder (Steam\steamapps\common\Quake Live\baseq3) into baseq3 here.
   Workshop maps: their .pk3 files into baseq3 as well (the players need the same maps).
2. Settings: baseq3\server.cfg (name, password, slots, first map, game mode, bots, map rotation).
   Game modes: baseq3\scripts\*.factories (Quake Live's format); pqlvamp = CA PQL VAMP.
3. Start "ARENA Server.bat". A text console opens. Commands:
     status                      map, mode, score and every player
     map <name> [factory]        change the map (and the mode)
     bot_count <n>, bot_skill <1-5>, addbot, kick <name>
     say <text>                  message to all players
     <cvar> [value]              any server setting, e.g. roundlimit 8, g_password secret
     quit                        stop the server
   More than one server on a PC: copy the .bat and change -port=7777 (7778, 7779 ...).
4. Players from the internet: forward port 7777 for UDP (game) AND TCP (map download) in the router and the firewall.
   Players who lack the current map download it from the server (sv_allowDownload 1, sv_dlRate KB/s, 0 = no limit):
   workshop pk3 / map packs and .bsp files in baseq3 - never pak00.pk3, every player needs their own.
   Players join with your public IP address: Multiplayer -> Join Server -> Address (e.g. 203.0.113.5:7777).
5. Server and players must run the same release; another version is turned away with a message.

For a log file add  -qllog=server.log  to the last line of the .bat.
Linux: ARENA_Server_Linux.zip, start it with run.sh (see README_SERVER.txt there).
"@
Set-Content -Path (Join-Path $Server "README_SERVER.txt") -Value $ServerReadme -Encoding ASCII

# ---- the game: the players' names are the folder ARENA and ARENA.exe (the small starter) ------------------------
Set-Content -Path (Join-Path $Game "ARENA Server.bat") -Value $Bat -Encoding ASCII
$Final = Join-Path $Out "ARENA"
# the old package goes, but NEVER the player's files in its baseq3 (pak00.pk3, configs, HUDs, settings.cfg ...):
# they move into the new package (our README, factories and effect images stay the new ones)
if (Test-Path $Final) {
    $OldBase = Join-Path $Final "baseq3"
    if (Test-Path $OldBase) {
        # gfx held our old fireball images (removed 18.11.): it does not move along
        Get-ChildItem $OldBase -Force | Where-Object { $_.Name -ne "README.txt" -and $_.Name -ne "scripts" -and $_.Name -ne "gfx" } | ForEach-Object {
            $Target = Join-Path $Base $_.Name
            if ($_.Name -eq "ui") {
                # folders both sides fill: the player's files go in next to ours
                Copy-Item (Join-Path $_.FullName "*") $Target -Recurse -Force -ErrorAction SilentlyContinue
            } else {
                if (Test-Path $Target) { Remove-Item -Recurse -Force $Target }
                Move-Item $_.FullName $Target
            }
        }
    }
    # nothing of the player's may be left behind before the old folder goes (a locked file that could not be moved)
    $Left = @()
    if (Test-Path $OldBase) { $Left = @(Get-ChildItem $OldBase -Force | Where-Object { $_.Name -notin @("README.txt", "scripts", "gfx", "ui") }) }
    if ($Left.Count -gt 0) {
        Write-Output ("!! could not move the player's files out of the old package (in use?): " + (($Left | ForEach-Object { $_.Name }) -join ", "))
        Write-Output "   Nothing was deleted. Close the game and run:  & Tools\Package.ps1 -SkipBuild"
        exit 4
    }
    Remove-Item -Recurse -Force $Final
}
if (-not (Test-Path (Join-Path $Base "server.cfg"))) { Set-Content -Path (Join-Path $Base "server.cfg") -Value $ServerCfg -Encoding ASCII }
Add-ServerRules (Join-Path $Base "server.cfg")
Rename-Item (Join-Path $Game "bfa2.exe") "ARENA.exe"
Rename-Item $Game "ARENA"
Write-Output ("Package OK: {0} ({1:N0} MB) and the server software {2}, no Quake Live files inside" -f $Final, $Size, $Server)
