// In-game voice chat, push to talk (Quake Live's "+voice", e.g. bind T "+voice").
//
// Client: while +voice is held the microphone (16 kHz mono, the engine's Voice module) is encoded with Opus and sent
// to the server about 16 times a second (AQLPlayerController::ServerVoice, unreliable). The server forwards each
// packet to the players who may hear it (team modes with sv_voiceTeamOnly 1: the own team; otherwise everyone; never
// bots or the server software's hidden player) through ClientVoice. Every receiver decodes per talker and plays it
// as a 2D stream (s_voiceVolume); the HUD names who is talking.
// Cvars: cl_voice (1 = send and hear), s_voiceVolume (1), sv_voice (1), sv_voiceTeamOnly (1), cl_testVoice (test:
// a tone instead of the microphone for that many seconds - automated tests never open the real microphone).

#pragma once

#include "CoreMinimal.h"

class APlayerController;
class APlayerState;
class UWorld;

namespace QLVoice
{
	// Client, every frame: capture / encode / send while bTalk (push to talk held).
	void TickSender(APlayerController* Local, bool bTalk, float DeltaSeconds);
	// Client: a packet of Talker arrived (empty = Talker stopped).
	void Receive(UWorld* World, APlayerState* Talker, const TArray<uint8>& Packet);
	// Client, every frame: streams of talkers that went quiet are closed.
	void TickReceivers(UWorld* World);

	// HUD: the own microphone is on / the names talking right now / the last problem (no microphone ...)
	bool IsTalking();
	TArray<FString> Talkers();
	FString Problem();

	// Server: may Listener hear Talker?
	bool MayHear(const APlayerController* Talker, const APlayerController* Listener);
}
