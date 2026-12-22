VQL, PQL, weapons, 128 tick netcode, bots, HUD, cvars.

models and sounds load from your own copy of Quake Live. (pak00)

-Download ARENA.zip from Releases. 
-Copy pak00.pk3 from your Quake Live folder into ARENA\baseq3 and start ARENA.exe.

Multiplayer > Hosting own Server on Linux or Windows. quake 3 maps working too.

A lot of gamemodes and supported Factories.
-Clan Arena Vampiric is `ca vamp`, and with PQL movement it's `ca pql vamp`. Vote it in the console:

```
callvote map campgrounds ca pql vamp
```
You need Unreal Engine 5.8 and Visual Studio 2022. Clone with git lfs, open bfa2.uproject, package with Tools\Package.ps1.

## License

MIT. Do whatever you want with it.

This project contains no Quake Live data and no Unreal Engine source code. 
You need your own legal copy of Quake Live.
