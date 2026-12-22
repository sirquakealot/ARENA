# ARENA

Quake Live in Unreal Engine 5.

Movement (VQL and PQL), weapons, 128 tick netcode, bots, the HUD and the cvars are all written in C++. Maps, models and sounds load from your own copy of Quake Live, so nothing from id is in this repo.

Not affiliated with id Software, ZeniMax or Microsoft.

## Play

Grab ARENA.zip from Releases. Copy pak00.pk3 from your Quake Live folder (Steam\steamapps\common\Quake Live\baseq3) into ARENA\baseq3 and start ARENA.exe.

To join, go to Multiplayer, Join Server, type the IP and hit Connect. There is no server list. Hosts just share their address.

## Game modes

Factories work like in Quake Live. A mode is a game type (ffa, duel, tdm, ctf, ca) plus pql and/or vamp.

So Clan Arena Vampiric is `ca vamp`, and with PQL movement it's `ca pql vamp`. Vote it in the console:

```
callvote map campgrounds ca pql vamp
```

You can also use Escape, Call Vote, then pick the map and the mode. Your own .factories files go into baseq3\scripts.

## Host a server

Windows: ARENA_Server.zip, start ARENA Server.bat.
Linux: ARENA_Server_Linux.zip, start ./run.sh.

Put pak00.pk3 into the server's baseq3, set it up in baseq3\server.cfg and open port 7777 (UDP and TCP). Players missing a workshop map download it from the server.

## Build

You need Unreal Engine 5.8 and Visual Studio 2022. Clone with git lfs, open bfa2.uproject, package with Tools\Package.ps1.

## License

MIT. Do whatever you want with it.

This project contains no Quake or Quake Live data and no Unreal Engine source code. Quake and Quake Live belong to id Software, ZeniMax and Microsoft. Unreal Engine belongs to Epic Games and is used under Epic's EULA. You need your own legal copy of Quake Live, and you use this software at your own risk.
