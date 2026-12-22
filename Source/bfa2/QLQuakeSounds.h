// Quake III / Quake Live sounds at runtime: wav (PCM, 8 or 16 bit) and ogg (Vorbis) from the Quake files
// (QLQuakeFS), decoded once and played through UQLPcmSound (one generator per voice, a one-shot frees its
// voice when it ends): 3D with Quake's falloff (full volume within 80 u, silent at about 1330 u) or 2D for
// the player's own sounds.

#pragma once

#include "CoreMinimal.h"

class AActor;
class UAudioComponent;
class UQLPcmSound;
class USceneComponent;
class USoundAttenuation;
class USoundBase;
class UWorld;

namespace QLSound
{
	// GamePath like "sound/weapons/rocket/rocklf1a.wav"; the other extension (.ogg / .wav) is tried as well,
	// like Quake Live, whose files are mostly ogg. False if there is no such sound.
	bool Play(UWorld* World, const FString& GamePath, const FVector& PositionUE, bool b2D, float Volume = 1.f);

	// Any sound once, 3D with Quake's falloff (or Attenuation) or 2D. False if it cannot play here.
	bool PlaySound(UWorld* World, USoundBase* Sound, const FVector& PositionUE, bool b2D, float Volume, float Pitch, USoundAttenuation* Attenuation);

	// While one lives, the 3D sounds played are the Emitter's (a player): like Quake III they move with it instead of
	// staying where they started, and they are heard without direction (2D) when the Emitter is the player this machine
	// looks through (own shots, pain, death; the followed player when spectating). s_soundsFollow 0: the old way.
	struct FEmitterScope
	{
		explicit FEmitterScope(const AActor* Emitter);
		~FEmitterScope();
	private:
		const AActor* Before;
	};

	// A rooted one-shot sound from 16 bit mono samples (synthesized placeholders); the caller keeps it.
	UQLPcmSound* MakePcmSound(const TArray<uint8>& Pcm16Mono, int32 SampleRate);

	// "%d" in the path replaced by a random number from First to Last (variants like machgf1b..machgf4b).
	bool PlayRandom(UWorld* World, const FString& Pattern, int32 First, int32 Last, const FVector& PositionUE, bool b2D, float Volume = 1.f);

	// A looping sound (rocket in flight, railgun hum, map ambience): 3D attached to AttachTo, or 2D (own
	// weapon). Stops when the returned component is stopped or the attachment is destroyed. Null if missing.
	// WorldLocation: placed there instead of at the attachment (map speakers).
	// bLooping false: plays once (the component stops at the end; music playlists)
	UAudioComponent* PlayLoop(USceneComponent* AttachTo, const FString& GamePath, bool b2D, float Volume = 1.f, const FVector* WorldLocation = nullptr,
		bool bLooping = true);

	// Drops one decoded sound (a menu song that ended: songs are big).
	void Forget(const FString& GamePath);

	// Decoded length in seconds (0 if missing).
	float Duration(const FString& GamePath);

	// s_volume on the world's audio device (the device can be created after the settings were loaded).
	void ApplyVolume(UWorld* World);

	// Drops the decoded sounds (map change with other workshop files, fs_restart).
	void Reset();
}
