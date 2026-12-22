// Map download (like Quake III's sv_allowDownload): a client that joins a server whose current map it does not have
// gets the map from that server. Only the server needs the extra maps.
//
// What is sent: the map pack (a pk3 with maps in the server's baseq3, e.g. a workshop item) or a loose
// baseq3/maps/<name>.bsp - never Quake Live's own paks (pak00.pk3): every player needs their own copy of those,
// because the textures, models and sounds of all maps are in it (FQLQuakeFS::MapSourceFile decides).
//
// How: TCP on the game's port number (UDP 7777 game -> TCP 7777 download). The client asks for a map by name
// ("ARENADL 1 <map>"), the server answers "OK <file> <bytes> <crc32>" + the file, or "NO <reason>". The client writes
// <file>.part in its baseq3 (pk3) or baseq3/maps (bsp), checks size and CRC, renames it and rescans its files.
// Server cvars: sv_allowDownload (1), sv_dlRate (KB/s per client, 0 = unlimited), sv_dlMaxMB (2048).

#pragma once

#include "CoreMinimal.h"

class UWorld;

namespace QLMapDownload
{
	// Server: listen on TCP <port> (the game's port). Safe to call on every map start; restarts on a new port.
	void StartServer(int32 Port);
	void StopServer();

	// Client: fetch the map from Host (ip:port of the game server). OnDone(bOk, Error) runs on the game thread.
	void Request(const FString& HostAndPort, const FString& MapName, TFunction<void(bool, const FString&)> OnDone);
	bool IsDownloading();
	// "Downloading eyetoeye: 37 % (12.3 of 33.1 MB)", empty when idle; the last error stays a while
	FString StatusText();
}
