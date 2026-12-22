# ARENA

Quake Live's game rules rebuilt in Unreal Engine 5. The movement (VQL and PQL), the weapons, the netcode (fixed 128 tick), the factories and the game modes (FFA, Duel, TDM, CA, CTF, Race), the bots, the HUD interpreter and the cvars are all written from scratch in C++.
ARENA loads the original Quake Live maps, textures, models and sounds at runtime from **your own** `pak00.pk3`.

> **Not affiliated with id Software, ZeniMax or Microsoft.** Quake and Quake Live are their trademarks.
> This repository contains **no** Quake Live files: no maps, textures, models, sounds or HUDs.
> To play, you need your own copy of Quake Live (Steam).

## Playing (release)

1. Download `ARENA.zip` from the Releases page and unpack it.
2. Copy `pak00.pk3` from `Steam\steamapps\common\Quake Live\baseq3` into `ARENA\baseq3`.
3. Start `ARENA.exe`. More help: `ARENA\baseq3\README.txt` (importing configs and HUDs, workshop maps, game modes).

To join a game, go to **Multiplayer -> Join Server**, enter the server's address (for example `203.0.113.5:7777`) and press Connect.
You can also open the console (`^`) and type `connect <ip>`.
There is no master server and no server list: hosts share their IP address themselves.

The optional gibs DLC is Steam workshop item 691078677. Copy its `workshop_gibs.pk3` next to `pak00.pk3`.

## Hosting a server

- **Windows:** use `ARENA_Server.zip` and start `ARENA Server.bat`. It runs headless with a text console.
- **Linux:** use `ARENA_Server_Linux.zip` and start `./run.sh`.

Both servers need these steps:

1. Put `pak00.pk3` (plus any workshop map `.pk3`) into the server's `baseq3`.
2. Set the server up in `baseq3/server.cfg`: name, password, slots, first map, mode, bots and map rotation.
3. Forward port **7777 UDP** (game) and **7777 TCP** (map download) in your router and firewall.
   Players who are missing a workshop map download it from the server.

The server and the players must run the same release.

Admin commands (`!map`, `!kick`, `!rcon` ...) and the portal gun need the same secret text in `baseq3/admin.key` on the admin's PC and on the server.
Pick your own random text; the release ships none.

## Building from source

The project needs Unreal Engine **5.8** (Epic Games Launcher) and Visual Studio 2022 with the C++ game workload.

```
git lfs install
git clone <this repo>
```

1. Right-click `bfa2.uproject` and choose *Generate Visual Studio project files*. Then build `bfa2Editor` (Development Editor, Win64).
2. Open the project. To use the Quake maps in the editor, put `pak00.pk3` into `<project>\baseq3`.
3. Package the game and the Windows server:
   `Tools\Package.ps1 -Engine "<UE_5.8 folder>"`. The output goes to `..\ARENA_Release`.
4. Package the Linux server. This needs Epic's Linux cross toolchain in `LINUX_MULTIARCH_ROOT`:
   `Tools\PackageLinuxServer.ps1 -Engine "<UE_5.8 folder>"`
5. Make the release zips: `python -I Tools\MakeDistZips.py ..\ARENA_Release "<UE_5.8 folder>"`

The code is in two modules:

- `Source/QMoveCore`: the engine-independent movement, weapon and item rules (Quake III / Quake Live pmove), with standalone tests in `Tools/MoveTests`.
- `Source/bfa2`: everything else. That covers the BSP / MD3 / shader loaders (`QLBsp*`, `QLMd3`, `QLQuakeFx`), the netcode, the game modes (`QLGameMode`, `QLFactories`), the bots (`QLBot*`), the HUD (`QLQuakeHud`), the menus and the cvars (`QLCvars`).

The internal project and module name is still `bfa2`.

Optional HD texture packs (`r_hdTextures`) are not included. `HD/hd_textures.txt` lists the ambientCG (CC0) materials it expects under `HD/ambientcg/`.

## License

The code and our own assets are under the **GNU General Public License v3.0** (see `LICENSE`).
Unreal Engine itself is under Epic's EULA and is not part of this repository.
Quake Live's files belong to their owners and are never part of this project.
