#include "QLQuakeFS.h"

#include "GenericPlatform/GenericPlatformFile.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/Compression.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "QLCore.h"
#include "QLCvars.h"

namespace
{
	constexpr uint32 ZipLocalHeader = 0x04034b50;
	constexpr uint32 ZipCentralHeader = 0x02014b50;
	constexpr uint32 ZipEndOfCentralDir = 0x06054b50;

	uint16 Read16(const uint8* P) { return static_cast<uint16>(P[0] | (P[1] << 8)); }
	uint32 Read32(const uint8* P) { return static_cast<uint32>(P[0] | (P[1] << 8) | (P[2] << 16) | (static_cast<uint32>(P[3]) << 24)); }

	bool ReadAt(IFileHandle& File, int64 Offset, uint8* Dest, int64 Size)
	{
		return File.Seek(Offset) && File.Read(Dest, Size);
	}

	struct FZipEntry
	{
		FString Name;
		int64 LocalHeaderOffset = 0;
		int64 CompressedSize = 0;
		int64 UncompressedSize = 0;
		uint16 Method = 0;
	};

	// the central directory of a zip file (files only, no folders)
	bool ReadZipDirectory(IFileHandle& File, TArray<FZipEntry>& Out)
	{
		const int64 Size = File.Size();
		const int64 TailSize = FMath::Min<int64>(Size, 22 + 65535);
		TArray<uint8> Tail;
		Tail.SetNumUninitialized(TailSize);
		if (TailSize < 22 || !ReadAt(File, Size - TailSize, Tail.GetData(), TailSize))
		{
			return false;
		}
		int64 Eocd = -1;
		for (int64 I = TailSize - 22; I >= 0; --I)
		{
			if (Read32(&Tail[I]) == ZipEndOfCentralDir)
			{
				Eocd = I;
				break;
			}
		}
		if (Eocd < 0)
		{
			return false;
		}
		const int32 Count = Read16(&Tail[Eocd + 10]);
		const int64 DirSize = Read32(&Tail[Eocd + 12]);
		const int64 DirOffset = Read32(&Tail[Eocd + 16]);
		TArray<uint8> Dir;
		Dir.SetNumUninitialized(DirSize);
		if (DirOffset + DirSize > Size || !ReadAt(File, DirOffset, Dir.GetData(), DirSize))
		{
			return false;
		}
		int64 Pos = 0;
		for (int32 I = 0; I < Count && Pos + 46 <= DirSize; ++I)
		{
			const uint8* E = &Dir[Pos];
			if (Read32(E) != ZipCentralHeader)
			{
				break;
			}
			const uint16 NameLen = Read16(E + 28);
			const uint16 ExtraLen = Read16(E + 30);
			const uint16 CommentLen = Read16(E + 32);
			if (Pos + 46 + NameLen > DirSize)
			{
				break;
			}
			FZipEntry Entry;
			Entry.Name = FString(NameLen, reinterpret_cast<const ANSICHAR*>(E + 46));
			Entry.Method = Read16(E + 10);
			Entry.CompressedSize = Read32(E + 20);
			Entry.UncompressedSize = Read32(E + 24);
			Entry.LocalHeaderOffset = Read32(E + 42);
			if (!Entry.Name.EndsWith(TEXT("/")))
			{
				Out.Add(MoveTemp(Entry));
			}
			Pos += 46 + NameLen + ExtraLen + CommentLen;
		}
		return true;
	}

	FString MapNameOf(const FString& NormalizedPath)
	{
		if (NormalizedPath.StartsWith(TEXT("maps/")) && NormalizedPath.EndsWith(TEXT(".bsp")) && NormalizedPath.Len() > 9)
		{
			const FString Name = NormalizedPath.Mid(5, NormalizedPath.Len() - 9);
			return Name.Contains(TEXT("/")) ? FString() : Name;
		}
		return FString();
	}
}

FQLQuakeFS& FQLQuakeFS::Get()
{
	static FQLQuakeFS Instance;
	return Instance;
}

FString FQLQuakeFS::ProjectBaseDir()
{
	// -qlbase=<folder>: another baseq3, typed by hand (tests run the editor build on the package's files with it)
	static FString Override;
	static bool bParsed = false;
	if (!bParsed)
	{
		bParsed = true;
		if (FParse::Value(FCommandLine::Get(), TEXT("qlbase="), Override))
		{
			Override = FPaths::ConvertRelativePathToFull(Override);
		}
	}
	if (!Override.IsEmpty())
	{
		return Override;
	}
#if WITH_EDITOR
	return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("baseq3"));
#else
	// the packaged game: baseq3 next to the exe, like Quake Live. The player copies Quake Live's pak00.pk3, the own
	// configs (*.cfg) and HUD files (ui/) into it; the game ships none of them
	return FPaths::ConvertRelativePathToFull(FPaths::RootDir() / TEXT("baseq3"));
#endif
}

bool FQLQuakeFS::HasQuakeLiveFiles()
{
	return Exists(TEXT("maps/campgrounds.bsp")) || Exists(TEXT("models/players/sarge/lower.md3"));
}

FString FQLQuakeFS::Normalize(const FString& Path)
{
	FString Result = Path.Replace(TEXT("\\"), TEXT("/")).ToLower();
	while (Result.StartsWith(TEXT("/")))
	{
		Result.RightChopInline(1);
	}
	return Result;
}

void FQLQuakeFS::Reset()
{
	FScopeLock Guard(&Lock);
	Paks.Reset();
	SearchPaths.Reset();
	Own.Reset();
	HD.Reset();
	Workshop.Reset();
	Dlc.Reset();
	GibDlc.Reset();
	QuakeLive.Reset();
	ActiveWorkshopPak.Reset();
	WorkshopMaps.Reset();
	bInitialized = false;
}

FString FQLQuakeFS::BaseDirOf(const FString& Folder)
{
	FString Dir = Folder.Replace(TEXT("\\"), TEXT("/"));
	while (Dir.EndsWith(TEXT("/")))
	{
		Dir.LeftChopInline(1);
	}
	// the install, its baseq3, or a user folder Quake Live/<steam id>/baseq3 (two up is the install)
	for (const FString& Candidate : { Dir, Dir / TEXT("baseq3"), FPaths::GetPath(FPaths::GetPath(Dir)) / TEXT("baseq3"), FPaths::GetPath(Dir) / TEXT("baseq3") })
	{
		if (FPaths::FileExists(Candidate / TEXT("pak00.pk3")))
		{
			return Candidate;
		}
	}
	return FString();
}

FString FQLQuakeFS::FindQuakeLiveBaseDir()
{
	// only a folder the player set by hand: the game never searches Steam, the registry or the workshop by itself
	const FString Configured = QLCvars::BasePath();
	return Configured.IsEmpty() ? FString() : Configured.Replace(TEXT("\\"), TEXT("/"));
}

void FQLQuakeFS::EnsureInit()
{
	if (bInitialized)
	{
		return;
	}
	bInitialized = true;

	// 1. own files in the project
	const FString OwnDir = ProjectBaseDir();
	IFileManager::Get().MakeDirectory(*(OwnDir / TEXT("maps")), true);
	AddLooseDir(Own, OwnDir);
	// the pk3 files the player copied in by hand: one with maps (a workshop pack) is only active for its own maps,
	// like Quake Live's workshop items, so its textures and shaders never change another map; Quake Live's
	// paks (pak00.pk3) and pk3 files without maps are always active
	TArray<FString> PakNames;
	IFileManager::Get().FindFiles(PakNames, *(OwnDir / TEXT("*.pk3")), true, false);
	PakNames.Sort([](const FString& A, const FString& B) { return A.Compare(B, ESearchCase::IgnoreCase) > 0; });
	int32 MapPaks = 0;
	for (const FString& Name : PakNames)
	{
		const FString PakPath = OwnDir / Name;
		TArray<FZipEntry> Entries;
		{
			TUniquePtr<IFileHandle> File(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*PakPath));
			if (!File || !ReadZipDirectory(*File, Entries))
			{
				UE_LOG(LogQL, Warning, TEXT("Quake files: cannot read %s"), *PakPath);
				continue;
			}
		}
		TArray<FString> Maps;
		bool bDlc = false;
		bool bGibs = false;
		bool bGibsXL = false;
		for (const FZipEntry& Entry : Entries)
		{
			const FString Key = Normalize(Entry.Name);
			const FString Map = MapNameOf(Key);
			if (!Map.IsEmpty())
			{
				Maps.Add(Map);
			}
			bDlc |= Key.StartsWith(TEXT("dlc_"));
			bGibs |= Key == TEXT("dlc_gibs/skull.md3");
			bGibsXL |= Key.StartsWith(TEXT("models/zipnar_gore/"));
		}
		if (Maps.IsEmpty() || Name.StartsWith(TEXT("pak"), ESearchCase::IgnoreCase))
		{
			AddPak(Own, PakPath);
			// the gibs DLC: also in its own layer, so its dlc_gibs/ win over other packs with the same names (the XL one)
			if (bGibs && !bGibsXL)
			{
				AddPak(GibDlc, PakPath);
			}
			continue;
		}
		++MapPaks;
		for (const FString& Map : Maps)
		{
			if (!WorkshopMaps.Contains(Map))
			{
				WorkshopMaps.Add(Map, PakPath);
			}
		}
		// Quake Live's DLC content (the gibs: dlc_gibs/) is always active, not only for one map
		if (bDlc)
		{
			AddPak(Dlc, PakPath);
		}
	}
	SearchPaths.Add(FString::Printf(TEXT("map packs in %s: %d pk3 with %d maps (each one only active for its own maps)"), *OwnDir, MapPaks, WorkshopMaps.Num()));
	// 1b. the sharper Quake Live weapon textures (Tools/CreateHDWeaponTextures.py) while r_hdWeaponTextures is 1
	AddPaksInDir(HD, OwnDir / TEXT("hd"));

	// 3. a Quake Live install, only if the player set fs_basepath by hand
	const FString QuakeLiveDir = FindQuakeLiveBaseDir();
	if (!QuakeLiveDir.IsEmpty())
	{
		AddLooseDir(QuakeLive, QuakeLiveDir);
		AddPaksInDir(QuakeLive, QuakeLiveDir);
	}

	UE_LOG(LogQL, Display, TEXT("Quake files: %d own, %d map pack maps, %d from fs_basepath: %s"), Own.Num(), WorkshopMaps.Num(), QuakeLive.Num(),
		QuakeLiveDir.IsEmpty() ? TEXT("not set") : *QuakeLiveDir);
}

void FQLQuakeFS::AddLooseDir(FLayer& Layer, const FString& Root, const FString& OnlySubDir)
{
	TArray<FString> Files;
	IFileManager::Get().FindFilesRecursive(Files, *(OnlySubDir.IsEmpty() ? Root : Root / OnlySubDir), TEXT("*"), true, false);
	int32 Added = 0;
	for (const FString& File : Files)
	{
		FString Relative = File;
		if (!FPaths::MakePathRelativeTo(Relative, *(Root / TEXT(""))) || Relative.EndsWith(TEXT(".pk3"), ESearchCase::IgnoreCase))
		{
			continue;
		}
		const FString Key = Normalize(Relative);
		if (!Layer.Contains(Key))
		{
			FFileRef Ref;
			Ref.LoosePath = File;
			Layer.Add(Key, Ref);
			++Added;
		}
	}
	if (Added > 0)
	{
		SearchPaths.Add(FString::Printf(TEXT("%s (%d files)"), *Root, Added));
	}
}

void FQLQuakeFS::AddPaksInDir(FLayer& Layer, const FString& Dir)
{
	TArray<FString> Names;
	IFileManager::Get().FindFiles(Names, *(Dir / TEXT("*.pk3")), true, false);
	// Quake: a later pk3 (by name) overrides an earlier one -> add from the last name to the first
	Names.Sort([](const FString& A, const FString& B) { return A.Compare(B, ESearchCase::IgnoreCase) > 0; });
	for (const FString& Name : Names)
	{
		AddPak(Layer, Dir / Name);
	}
}

bool FQLQuakeFS::AddPak(FLayer& Layer, const FString& PakPath, TArray<FString>* OutNames)
{
	TUniquePtr<IFileHandle> File(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*PakPath));
	TArray<FZipEntry> Entries;
	if (!File || !ReadZipDirectory(*File, Entries))
	{
		UE_LOG(LogQL, Warning, TEXT("Quake files: cannot read %s"), *PakPath);
		return false;
	}
	const int32 PakIndex = Paks.Num();
	int32 Added = 0;
	for (const FZipEntry& Entry : Entries)
	{
		const FString Key = Normalize(Entry.Name);
		if (OutNames)
		{
			OutNames->Add(Key);
		}
		if (!Layer.Contains(Key))
		{
			FFileRef Ref;
			Ref.Pak = PakIndex;
			Ref.LocalHeaderOffset = Entry.LocalHeaderOffset;
			Ref.CompressedSize = Entry.CompressedSize;
			Ref.UncompressedSize = Entry.UncompressedSize;
			Ref.Method = Entry.Method;
			Layer.Add(Key, Ref);
			++Added;
		}
	}
	FPak& Pak = Paks.AddDefaulted_GetRef();
	Pak.Path = PakPath;
	Pak.Handle = MoveTemp(File);
	SearchPaths.Add(FString::Printf(TEXT("%s (%d files)"), *PakPath, Added));
	return true;
}

const FQLQuakeFS::FFileRef* FQLQuakeFS::Find(const FString& Key) const
{
	// the gibs DLC's art first (blood in every cg_gibStyle; style 0 only keeps Quake Live's electro gib pieces)
	if (Key.StartsWith(TEXT("dlc_gibs/")))
	{
		if (const FFileRef* Ref = GibDlc.Find(Key))
		{
			return Ref;
		}
	}
	if (QLCvars::HDWeaponTextures())
	{
		if (const FFileRef* Ref = HD.Find(Key))
		{
			return Ref;
		}
	}
	if (const FFileRef* Ref = Own.Find(Key))
	{
		return Ref;
	}
	if (const FFileRef* Ref = Workshop.Find(Key))
	{
		return Ref;
	}
	if (const FFileRef* Ref = Dlc.Find(Key))
	{
		return Ref;
	}
	return QuakeLive.Find(Key);
}

bool FQLQuakeFS::ReadFile(const FString& Path, TArray<uint8>& Out)
{
	FScopeLock Guard(&Lock);
	EnsureInit();
	const FFileRef* Ref = Find(Normalize(Path));
	if (!Ref)
	{
		return false;
	}
	if (Ref->Pak < 0)
	{
		return FFileHelper::LoadFileToArray(Out, *Ref->LoosePath);
	}
	FPak& Pak = Paks[Ref->Pak];
	if (!Pak.Handle)
	{
		return false;
	}
	IFileHandle& File = *Pak.Handle;
	uint8 Header[30];
	if (!ReadAt(File, Ref->LocalHeaderOffset, Header, 30) || Read32(Header) != ZipLocalHeader)
	{
		return false;
	}
	const int64 DataOffset = Ref->LocalHeaderOffset + 30 + Read16(Header + 26) + Read16(Header + 28);
	Out.SetNumUninitialized(Ref->UncompressedSize);
	if (Ref->UncompressedSize == 0)
	{
		return true; // empty file
	}
	if (Ref->Method == 0)
	{
		return ReadAt(File, DataOffset, Out.GetData(), Ref->UncompressedSize);
	}
	if (Ref->Method != 8)
	{
		UE_LOG(LogQL, Warning, TEXT("Quake files: %s uses zip method %d"), *Path, Ref->Method);
		return false;
	}
	TArray<uint8> Compressed;
	Compressed.SetNumUninitialized(Ref->CompressedSize);
	if (!ReadAt(File, DataOffset, Compressed.GetData(), Ref->CompressedSize))
	{
		return false;
	}
	// raw deflate (negative zlib bit window)
	if (!FCompression::UncompressMemory(NAME_Zlib, Out.GetData(), Ref->UncompressedSize, Compressed.GetData(), Ref->CompressedSize,
		COMPRESS_NoFlags, static_cast<uintptr_t>(static_cast<intptr_t>(-15))))
	{
		UE_LOG(LogQL, Warning, TEXT("Quake files: %s in %s could not be unpacked"), *Path, *Pak.Path);
		Out.Reset();
		return false;
	}
	return true;
}

bool FQLQuakeFS::Exists(const FString& Path)
{
	FScopeLock Guard(&Lock);
	EnsureInit();
	return Find(Normalize(Path)) != nullptr;
}

TArray<FString> FQLQuakeFS::List(const FString& Directory, const FString& Extension)
{
	FScopeLock Guard(&Lock);
	EnsureInit();
	FString Prefix = Normalize(Directory);
	if (!Prefix.IsEmpty() && !Prefix.EndsWith(TEXT("/")))
	{
		Prefix += TEXT("/");
	}
	const FString Ext = Extension.ToLower();
	TSet<FString> Result;
	for (const FLayer* Layer : { &Own, &Workshop, &Dlc, &QuakeLive })
	{
		for (const TPair<FString, FFileRef>& Pair : *Layer)
		{
			if (Pair.Key.StartsWith(Prefix) && Pair.Key.EndsWith(Ext))
			{
				Result.Add(Pair.Key);
			}
		}
	}
	TArray<FString> Sorted = Result.Array();
	Sorted.Sort();
	return Sorted;
}

TArray<FString> FQLQuakeFS::MapNames(bool bWorkshop)
{
	FScopeLock Guard(&Lock);
	EnsureInit();
	TSet<FString> Names;
	for (const FLayer* Layer : { &Own, &QuakeLive })
	{
		for (const TPair<FString, FFileRef>& Pair : *Layer)
		{
			const FString Map = MapNameOf(Pair.Key);
			if (!Map.IsEmpty())
			{
				Names.Add(Map);
			}
		}
	}
	for (const TPair<FString, FString>& Pair : WorkshopMaps)
	{
		if (bWorkshop)
		{
			Names.Add(Pair.Key);
		}
	}
	TArray<FString> Sorted = Names.Array();
	Sorted.Sort();
	return Sorted;
}

bool FQLQuakeFS::HasMap(const FString& Name)
{
	FScopeLock Guard(&Lock);
	EnsureInit();
	const FString Key = FString::Printf(TEXT("maps/%s.bsp"), *Name.ToLower());
	return Own.Contains(Key) || QuakeLive.Contains(Key) || WorkshopMaps.Contains(Name.ToLower());
}

FString FQLQuakeFS::MapSourceFile(const FString& Name)
{
	FScopeLock Guard(&Lock);
	EnsureInit();
	const FString Key = FString::Printf(TEXT("maps/%s.bsp"), *Name.ToLower());
	if (const FFileRef* Ref = Own.Find(Key))
	{
		// a loose .bsp the server's owner put into baseq3/maps; a map inside pak00 (or another always-active pak) never
		return Ref->Pak < 0 ? Ref->LoosePath : FString();
	}
	if (QuakeLive.Contains(Key))
	{
		return FString();
	}
	const FString* Pak = WorkshopMaps.Find(Name.ToLower());
	return Pak ? *Pak : FString();
}

bool FQLQuakeFS::ActivateMap(const FString& Name)
{
	FScopeLock Guard(&Lock);
	EnsureInit();
	const FString Key = FString::Printf(TEXT("maps/%s.bsp"), *Name.ToLower());
	FString Wanted;
	if (!Own.Contains(Key) && !QuakeLive.Contains(Key))
	{
		if (const FString* Pak = WorkshopMaps.Find(Name.ToLower()))
		{
			Wanted = *Pak;
		}
	}
	if (Wanted == ActiveWorkshopPak)
	{
		return false;
	}
	// close the previous workshop item and open the new one
	for (FPak& Pak : Paks)
	{
		if (Pak.Path == ActiveWorkshopPak)
		{
			Pak.Handle.Reset();
		}
	}
	Workshop.Reset();
	ActiveWorkshopPak = Wanted;
	if (!Wanted.IsEmpty())
	{
		AddPak(Workshop, Wanted);
		UE_LOG(LogQL, Display, TEXT("Quake files: workshop item %s active for %s"), *Wanted, *Name);
	}
	return true;
}

TArray<FString> FQLQuakeFS::GetSearchPaths()
{
	FScopeLock Guard(&Lock);
	EnsureInit();
	TArray<FString> Result = SearchPaths;
	if (!ActiveWorkshopPak.IsEmpty())
	{
		Result.Insert(FString::Printf(TEXT("active workshop item: %s"), *ActiveWorkshopPak), 0);
	}
	return Result;
}
