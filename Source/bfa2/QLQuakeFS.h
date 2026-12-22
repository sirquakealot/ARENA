// Read-only access to Quake III / Quake Live game data: pk3 files (zip) and loose files, searched like Quake.
// Nothing is searched for: only the files the player put into the game's own baseq3 folder by hand count
// (plus a Quake Live folder set by hand in fs_basepath). No Steam, registry or workshop lookup.
// Layers, highest priority first:
//   1. <game>/baseq3: loose files, then its pk3 files without maps and Quake Live's paks (later names first)
//   2. the map pack (a pk3 with maps in baseq3, e.g. from a workshop item) of the current map only, like
//      Quake Live's workshop items, so one map's custom textures and shaders never leak into another
//   2b. map packs with Quake Live DLC content (the gibs, dlc_gibs/): always
//   3. fs_basepath, only if set by hand: pak00.pk3 of a Quake Live install
// Nothing is copied into the project. The files are read where they are, at runtime. id Software's files
// are for private testing with your own copy of Quake Live and must never be packaged or passed on.

#pragma once

#include "CoreMinimal.h"

class IFileHandle;

class BFA2_API FQLQuakeFS
{
public:
	static FQLQuakeFS& Get();

	// Game path like "maps/campgrounds.bsp" (case-insensitive, forward slashes).
	bool ReadFile(const FString& Path, TArray<uint8>& Out);
	bool Exists(const FString& Path);
	// Quake Live's files are there (pak00.pk3 in baseq3, or the Quake Live install in the editor / fs_basepath)
	bool HasQuakeLiveFiles();
	// Game paths of all files under Directory ending in Extension (".shader"), sorted, active layers only.
	TArray<FString> List(const FString& Directory, const FString& Extension);

	// All map names (own, map packs, Quake Live), sorted.
	// bWorkshop false: without the maps of map packs (the stock maps)
	TArray<FString> MapNames(bool bWorkshop = true);
	bool HasMap(const FString& Name);
	// The file a server may hand to a client that lacks this map (map download): the map pack (pk3 with maps) or the
	// loose maps/<name>.bsp in baseq3. Empty for maps from Quake Live's own paks (pak00.pk3, fs_basepath): those are
	// id's files and never leave the machine.
	FString MapSourceFile(const FString& Name);
	// Makes the map pack that contains this map the active map pack layer (or none for a base map).
	// Returns true if the active files changed (cached images and shaders must be dropped).
	bool ActivateMap(const FString& Name);

	// Searched folders and pk3 files in priority order (fs_path).
	TArray<FString> GetSearchPaths();
	// Rescans the folders (fs_restart).
	void Reset();

	// The project folder for own files: <project>/baseq3
	static FString ProjectBaseDir();
	// a folder the player picked (the Quake Live install, its baseq3 or a user folder <steam id>/baseq3) -> the baseq3
	// with pak00.pk3 (fs_basepath); empty if there is none
	static FString BaseDirOf(const FString& Folder);

private:
	struct FFileRef
	{
		int32 Pak = -1;            // index into Paks, -1 = loose file
		FString LoosePath;
		int64 LocalHeaderOffset = 0;
		int64 CompressedSize = 0;
		int64 UncompressedSize = 0;
		uint16 Method = 0;
	};

	struct FPak
	{
		FString Path;
		TUniquePtr<IFileHandle> Handle;
	};

	using FLayer = TMap<FString, FFileRef>; // normalized game path -> file (the first one added wins)

	void EnsureInit();
	void AddLooseDir(FLayer& Layer, const FString& Root, const FString& OnlySubDir = FString());
	void AddPaksInDir(FLayer& Layer, const FString& Dir);
	bool AddPak(FLayer& Layer, const FString& PakPath, TArray<FString>* OutNames = nullptr);
	const FFileRef* Find(const FString& Key) const;
	static FString Normalize(const FString& Path);
	static FString FindQuakeLiveBaseDir();

	FCriticalSection Lock;
	bool bInitialized = false;
	TArray<FPak> Paks;
	TArray<FString> SearchPaths;
	FLayer Own;
	FLayer HD;    // <project>/baseq3/hd/*.pk3: Quake Live's weapon textures upscaled (private), while r_hdWeaponTextures is on
	FLayer Workshop;
	FLayer Dlc; // workshop items with Quake Live DLC content (dlc_gibs/), always active
	FLayer GibDlc; // the gibs DLC (workshop_gibs.pk3): its dlc_gibs/ win over other packs with the same names
	FLayer QuakeLive;
	FString ActiveWorkshopPak;
	TMap<FString, FString> WorkshopMaps; // map name -> pk3 path
};
