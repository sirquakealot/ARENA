#include "QLQuakeSounds.h"

#include "Audio.h"
#include "AudioDevice.h"
#include "Components/AudioComponent.h"
#include "QLCvars.h"
#include "Decoders/VorbisAudioInfo.h"
#if WITH_DR_LIBS_MP3
#include "dr_libs_mp3decoder.h"
#endif
#include "AudioDeviceManager.h"
#include "AudioThread.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Interfaces/IAudioFormat.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "QLCore.h"
#include "QLMenuGameMode.h"
#include "QLPcmSound.h"
#include "QLQuakeFS.h"
#include "Sound/SoundAttenuation.h"
#include "UObject/Package.h"

namespace
{
	TAutoConsoleVariable<int32> CVarDebugVoices(TEXT("s_debugVoices"), 0,
		TEXT("Test: log the playing sounds and the busy and free voices once per second."));
	TAutoConsoleVariable<int32> CVarSoundsFollow(TEXT("s_soundsFollow"), 1,
		TEXT("1 = like Quake III: a player's sounds (shots, pain, jumps, steps) move with the player, and the sounds of the player you look through have no direction; 0 = they stay where they started."));

	// the player making the sounds played now (QLSound::FEmitterScope)
	const AActor* GEmitter = nullptr;

	// once per second while s_debugVoices is on: counted on the audio thread (its lists live there)
	void RegisterVoiceLog(FAudioDevice* Audio)
	{
		static bool bRegistered = false;
		if (bRegistered || !Audio)
		{
			return;
		}
		bRegistered = true;
		const Audio::FDeviceId DeviceId = Audio->DeviceID;
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([DeviceId](float)
		{
			if (CVarDebugVoices.GetValueOnGameThread() == 0 || !GEngine || !GEngine->GetAudioDeviceManager())
			{
				return true;
			}
			FAudioDeviceHandle Handle = GEngine->GetAudioDeviceManager()->GetAudioDevice(DeviceId);
			if (FAudioDevice* Device = Handle.GetAudioDevice())
			{
				FAudioThread::RunCommandOnAudioThread([Device]()
				{
					UE_LOG(LogQL, Display, TEXT("QLSOUND voices: %d sounds playing, %d voices in use (max %d)"),
						Device->GetActiveSounds().Num(), Device->GetNumActiveSources(), Device->GetMaxSources());
				});
			}
			return true;
		}), 1.f);
	}

	// mono 16 bit PCM while decoding; played as float samples through a UQLPcmSound
	struct FPcm
	{
		TArray<uint8> Data;
		int32 Rate = 22050;
		int32 Channels = 1; // 2 only for music (music/...): game sounds are mono for 3D placement
		float Duration = 0.f;
		TObjectPtr<UQLPcmSound> OneShot = nullptr; // rooted, shared by every play of this sound
		TObjectPtr<UQLPcmSound> Loop = nullptr;
	};

	TMap<FString, TSharedPtr<FPcm>> Cache; // path without extension -> sound (null = missing)

	TSharedPtr<const TArray<float>, ESPMode::ThreadSafe> ToFloat(const TArray<uint8>& Pcm16)
	{
		TSharedPtr<TArray<float>, ESPMode::ThreadSafe> Samples = MakeShared<TArray<float>, ESPMode::ThreadSafe>();
		const int32 Count = Pcm16.Num() / 2;
		Samples->SetNumUninitialized(Count);
		const int16* In = reinterpret_cast<const int16*>(Pcm16.GetData());
		for (int32 I = 0; I < Count; ++I)
		{
			(*Samples)[I] = static_cast<float>(In[I]) / 32768.f;
		}
		return Samples;
	}

	UQLPcmSound* MakeSound(const TArray<uint8>& Pcm16, int32 Rate, bool bLoop, int32 Channels = 1)
	{
		UQLPcmSound* Sound = NewObject<UQLPcmSound>(GetTransientPackage());
		Sound->Init(ToFloat(Pcm16), Rate, bLoop, Channels);
		Sound->AddToRoot();
		return Sound;
	}

	UQLPcmSound* SoundOf(FPcm& Pcm, bool bLoop)
	{
		TObjectPtr<UQLPcmSound>& Sound = bLoop ? Pcm.Loop : Pcm.OneShot;
		if (!Sound)
		{
			Sound = MakeSound(Pcm.Data, Pcm.Rate, bLoop, Pcm.Channels);
		}
		return Sound;
	}

	FString StripExtension(const FString& Path)
	{
		const int32 Slash = Path.Find(TEXT("/"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		const int32 Dot = Path.Find(TEXT("."), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		return Dot > Slash ? Path.Left(Dot) : Path;
	}

	// interleaved 16 bit -> mono 16 bit
	void ToMono(const int16* Samples, int32 Frames, int32 Channels, TArray<uint8>& Out)
	{
		Out.SetNumUninitialized(Frames * 2);
		int16* Dest = reinterpret_cast<int16*>(Out.GetData());
		for (int32 F = 0; F < Frames; ++F)
		{
			int32 Sum = 0;
			for (int32 C = 0; C < Channels; ++C)
			{
				Sum += Samples[F * Channels + C];
			}
			Dest[F] = static_cast<int16>(Sum / Channels);
		}
	}

	bool DecodeWav(const TArray<uint8>& File, FPcm& Out)
	{
		if (File.Num() < 12 || FMemory::Memcmp(File.GetData(), "RIFF", 4) != 0 || FMemory::Memcmp(File.GetData() + 8, "WAVE", 4) != 0)
		{
			return false;
		}
		int32 Format = 0, Channels = 0, Bits = 0;
		int32 Pos = 12;
		while (Pos + 8 <= File.Num())
		{
			const uint8* Chunk = File.GetData() + Pos;
			int32 Size;
			FMemory::Memcpy(&Size, Chunk + 4, 4);
			const int32 Body = Pos + 8;
			if (Size < 0 || Body + Size > File.Num())
			{
				Size = File.Num() - Body; // a truncated data chunk is still usable
			}
			if (FMemory::Memcmp(Chunk, "fmt ", 4) == 0 && Size >= 16)
			{
				Format = File[Body] | (File[Body + 1] << 8);
				Channels = File[Body + 2] | (File[Body + 3] << 8);
				FMemory::Memcpy(&Out.Rate, File.GetData() + Body + 4, 4);
				Bits = File[Body + 14] | (File[Body + 15] << 8);
			}
			else if (FMemory::Memcmp(Chunk, "data", 4) == 0 && Format == 1 && Channels > 0)
			{
				const int32 Frames = Size / (Channels * Bits / 8);
				TArray<int16> Samples;
				Samples.SetNumUninitialized(Frames * Channels);
				for (int32 I = 0; I < Frames * Channels; ++I)
				{
					Samples[I] = Bits == 8 ? static_cast<int16>((File[Body + I] - 128) << 8)
						: static_cast<int16>(File[Body + I * 2] | (File[Body + I * 2 + 1] << 8));
				}
				ToMono(Samples.GetData(), Frames, Channels, Out.Data);
				Out.Duration = static_cast<float>(Frames) / FMath::Max(Out.Rate, 1);
				return Frames > 0 && (Bits == 8 || Bits == 16);
			}
			Pos = Body + Size + (Size & 1);
		}
		return false;
	}

	bool DecodeOgg(const TArray<uint8>& File, FPcm& Out, bool bKeepStereo)
	{
#if WITH_OGGVORBIS
		LoadVorbisLibraries();
		FVorbisAudioInfo Info;
		FSoundQualityInfo Quality = {};
		if (!Info.ReadCompressedInfo(File.GetData(), File.Num(), &Quality) || Quality.SampleDataSize == 0 || Quality.NumChannels == 0)
		{
			return false;
		}
		TArray<uint8> Pcm;
		Pcm.SetNumZeroed(Quality.SampleDataSize);
		Info.ExpandFile(Pcm.GetData(), &Quality);
		const int32 Channels = static_cast<int32>(Quality.NumChannels);
		const int32 Frames = static_cast<int32>(Quality.SampleDataSize / (2 * Channels));
		if (bKeepStereo && Channels == 2)
		{
			Out.Data = MoveTemp(Pcm); // interleaved 16 bit stereo as it is
			Out.Data.SetNum(Frames * 4);
			Out.Channels = 2;
		}
		else
		{
			ToMono(reinterpret_cast<const int16*>(Pcm.GetData()), Frames, Channels, Out.Data);
		}
		Out.Rate = static_cast<int32>(Quality.SampleRate);
		Out.Duration = static_cast<float>(Frames) / FMath::Max(Out.Rate, 1);
		return Frames > 0;
#else
		return false;
#endif
	}

	// interleaved 16 bit stereo (or mono) from an mp3 file (ID3 tags skipped)
	bool DecodeMp3(const TArray<uint8>& File, FPcm& Out)
	{
#if WITH_DR_LIBS_MP3
		int32 Offset = 0;
		if (File.Num() > 10 && File[0] == 'I' && File[1] == 'D' && File[2] == '3')
		{
			Offset = 10 + (((File[6] & 0x7f) << 21) | ((File[7] & 0x7f) << 14) | ((File[8] & 0x7f) << 7) | (File[9] & 0x7f)) + ((File[5] & 0x10) ? 10 : 0);
		}
		FMP3Decoder Decoder;
		float Frame[1152 * 2];
		TArray<int16> Samples;
		int32 Channels = 0;
		while (Offset < File.Num())
		{
			FMP3Decoder::FFrameInfo Info;
			const int32 Got = Decoder.Decode(&Info, Frame, sizeof(Frame), File.GetData() + Offset, File.Num() - Offset);
			if (Info.NumFrameBytes <= 0)
			{
				break;
			}
			Offset += Info.NumFrameBytes;
			if (Got <= 0 || Info.NumChannels < 1 || Info.NumChannels > 2)
			{
				continue;
			}
			if (Channels == 0)
			{
				Channels = Info.NumChannels;
				Out.Rate = Info.SampleRate;
			}
			for (int32 F = 0; F < Got; ++F)
			{
				for (int32 C = 0; C < Channels; ++C)
				{
					const float V = Frame[F * Info.NumChannels + FMath::Min(C, Info.NumChannels - 1)];
					Samples.Add(static_cast<int16>(FMath::Clamp(V, -1.f, 1.f) * 32767.f));
				}
			}
		}
		if (Channels == 0 || Samples.Num() == 0)
		{
			return false;
		}
		Out.Channels = Channels;
		Out.Data.SetNumUninitialized(Samples.Num() * 2);
		FMemory::Memcpy(Out.Data.GetData(), Samples.GetData(), Samples.Num() * 2);
		Out.Duration = static_cast<float>(Samples.Num() / Channels) / FMath::Max(Out.Rate, 1);
		return true;
#else
		return false;
#endif
	}

	TSharedPtr<FPcm> Load(const FString& GamePath)
	{
		const FString Base = StripExtension(GamePath.ToLower().Replace(TEXT("\\"), TEXT("/")));
		if (const TSharedPtr<FPcm>* Found = Cache.Find(Base))
		{
			return *Found;
		}
		TSharedPtr<FPcm> Result;
		const FString Given = GamePath.Len() > Base.Len() ? GamePath.Mid(Base.Len()).ToLower() : FString();
		TArray<FString> Extensions = { TEXT(".ogg"), TEXT(".wav") };
		if (!Given.IsEmpty())
		{
			Extensions.Remove(Given);
			Extensions.Insert(Given, 0);
		}
		for (const FString& Ext : Extensions)
		{
			TArray<uint8> File;
			// menu songs also straight from the folder (copied in while the game runs: not in the file index yet)
			const bool bRead = FQLQuakeFS::Get().ReadFile(Base + Ext, File)
				|| (Base.StartsWith(TEXT("music/")) && FFileHelper::LoadFileToArray(File, *(FQLQuakeFS::ProjectBaseDir() / (Base + Ext)), FILEREAD_Silent));
			if (!bRead || File.Num() < 12)
			{
				continue;
			}
			TSharedPtr<FPcm> Pcm = MakeShared<FPcm>();
			const bool bOk = Ext == TEXT(".mp3") ? DecodeMp3(File, *Pcm)
				: FMemory::Memcmp(File.GetData(), "OggS", 4) == 0 ? DecodeOgg(File, *Pcm, Base.StartsWith(TEXT("music/"))) : DecodeWav(File, *Pcm);
			if (bOk)
			{
				Result = Pcm;
				break;
			}
			UE_LOG(LogQL, Warning, TEXT("Quake sound %s%s could not be decoded"), *Base, *Ext);
		}
		Cache.Add(Base, Result);
		return Result;
	}

	USoundAttenuation* QuakeFalloff()
	{
		static USoundAttenuation* Attenuation = nullptr;
		if (!Attenuation)
		{
			// Quake: full volume up to 80 u, then 0.0008 per unit -> silent at 1330 u
			Attenuation = NewObject<USoundAttenuation>(GetTransientPackage());
			Attenuation->AddToRoot();
			Attenuation->Attenuation.bAttenuate = true;
			Attenuation->Attenuation.bSpatialize = true;
			Attenuation->Attenuation.DistanceAlgorithm = EAttenuationDistanceModel::Linear;
			Attenuation->Attenuation.AttenuationShape = EAttenuationShape::Sphere;
			Attenuation->Attenuation.AttenuationShapeExtents = FVector(80.f * QL::UnitScale, 0.f, 0.f);
			Attenuation->Attenuation.FalloffDistance = 1250.f * QL::UnitScale;
		}
		return Attenuation;
	}
}

namespace QLSound
{
	void ApplyVolume(UWorld* World)
	{
		// the device's own value may only be read on the audio thread: remember what was set from here
		static Audio::FDeviceId AppliedDevice = INDEX_NONE;
		static float AppliedVolume = -1.f;
		FAudioDevice* Audio = World ? World->GetAudioDeviceRaw() : nullptr;
		const float Wanted = QLCvars::Volume();
		if (Audio && (Audio->DeviceID != AppliedDevice || AppliedVolume != Wanted))
		{
			AppliedDevice = Audio->DeviceID;
			AppliedVolume = Wanted;
			Audio->SetTransientPrimaryVolume(Wanted);
			RegisterVoiceLog(Audio);
		}
	}

	bool PlaySound(UWorld* World, USoundBase* Sound, const FVector& PositionUE, bool b2D, float Volume, float Pitch, USoundAttenuation* Attenuation)
	{
		// the main menu's bot game is not heard (only the menu music plays)
		if (!World || !Sound || World->GetNetMode() == NM_DedicatedServer || !FApp::CanEverRenderAudio() || AQLMenuGameMode::IsMenuWorld(World))
		{
			return false;
		}
		ApplyVolume(World);
		// the player who makes the sound (FEmitterScope): own sounds 2D, the others' move with them
		const AActor* Emitter = CVarSoundsFollow.GetValueOnGameThread() != 0 && IsValid(GEmitter) && GEmitter->GetWorld() == World ? GEmitter : nullptr;
		if (!b2D && Emitter)
		{
			const APlayerController* Viewer = World->GetFirstPlayerController();
			if (Viewer && Viewer->GetViewTarget() == Emitter)
			{
				b2D = true;
			}
			else if (USceneComponent* Root = Emitter->GetRootComponent())
			{
				UGameplayStatics::SpawnSoundAttached(Sound, Root, NAME_None, PositionUE, EAttachLocation::KeepWorldPosition, false, Volume, Pitch, 0.f,
					Attenuation ? Attenuation : QuakeFalloff());
				return true;
			}
		}
		if (b2D)
		{
			UGameplayStatics::PlaySound2D(World, Sound, Volume, Pitch);
		}
		else
		{
			UGameplayStatics::PlaySoundAtLocation(World, Sound, PositionUE, FRotator::ZeroRotator, Volume, Pitch, 0.f, Attenuation ? Attenuation : QuakeFalloff());
		}
		return true;
	}

	FEmitterScope::FEmitterScope(const AActor* Emitter) : Before(GEmitter) { GEmitter = Emitter; }
	FEmitterScope::~FEmitterScope() { GEmitter = Before; }

	bool Play(UWorld* World, const FString& GamePath, const FVector& PositionUE, bool b2D, float Volume)
	{
		if (!World || World->GetNetMode() == NM_DedicatedServer || !FApp::CanEverRenderAudio() || AQLMenuGameMode::IsMenuWorld(World))
		{
			return false;
		}
		const TSharedPtr<FPcm> Pcm = Load(GamePath);
		if (!Pcm.IsValid() || Pcm->Data.Num() < 2)
		{
			return false;
		}
		return PlaySound(World, SoundOf(*Pcm, false), PositionUE, b2D, Volume, 1.f, nullptr);
	}

	UQLPcmSound* MakePcmSound(const TArray<uint8>& Pcm16Mono, int32 SampleRate)
	{
		return Pcm16Mono.Num() >= 2 ? MakeSound(Pcm16Mono, SampleRate, false) : nullptr;
	}

	UAudioComponent* PlayLoop(USceneComponent* AttachTo, const FString& GamePath, bool b2D, float Volume, const FVector* WorldLocation, bool bLooping)
	{
		UWorld* World = AttachTo ? AttachTo->GetWorld() : nullptr;
		const bool bMusic = GamePath.StartsWith(TEXT("music/"));
		if (!World || World->GetNetMode() == NM_DedicatedServer || !FApp::CanEverRenderAudio() || (!bMusic && AQLMenuGameMode::IsMenuWorld(World)))
		{
			return nullptr;
		}
		ApplyVolume(World);
		const TSharedPtr<FPcm> Pcm = Load(GamePath);
		if (!Pcm.IsValid() || Pcm->Data.Num() < 2)
		{
			return nullptr;
		}
		UQLPcmSound* Wave = SoundOf(*Pcm, bLooping);
		if (b2D)
		{
			return UGameplayStatics::SpawnSound2D(World, Wave, Volume, 1.f, 0.f, nullptr, false, true);
		}
		return UGameplayStatics::SpawnSoundAttached(Wave, AttachTo, NAME_None, WorldLocation ? *WorldLocation : FVector::ZeroVector,
			WorldLocation ? EAttachLocation::KeepWorldPosition : EAttachLocation::KeepRelativeOffset, true, Volume, 1.f, 0.f, QuakeFalloff(), nullptr, true);
	}

	bool PlayRandom(UWorld* World, const FString& Pattern, int32 First, int32 Last, const FVector& PositionUE, bool b2D, float Volume)
	{
		const int32 Pick = FMath::RandRange(First, Last);
		return Play(World, Pattern.Replace(TEXT("%d"), *FString::FromInt(Pick)), PositionUE, b2D, Volume);
	}

	void Forget(const FString& GamePath)
	{
		const FString Base = StripExtension(GamePath.ToLower().Replace(TEXT("\\"), TEXT("/")));
		if (const TSharedPtr<FPcm>* Found = Cache.Find(Base); Found && Found->IsValid())
		{
			for (UQLPcmSound* Sound : { (*Found)->OneShot.Get(), (*Found)->Loop.Get() })
			{
				if (Sound)
				{
					Sound->RemoveFromRoot(); // a voice still playing keeps it alive
				}
			}
		}
		Cache.Remove(Base);
	}

	float Duration(const FString& GamePath)
	{
		const TSharedPtr<FPcm> Pcm = Load(GamePath);
		return Pcm.IsValid() ? Pcm->Duration : 0.f;
	}

	void Reset()
	{
		// sounds still playing keep their objects alive (the audio device references them)
		for (const TPair<FString, TSharedPtr<FPcm>>& Entry : Cache)
		{
			if (Entry.Value.IsValid())
			{
				for (UQLPcmSound* Sound : { Entry.Value->OneShot.Get(), Entry.Value->Loop.Get() })
				{
					if (Sound)
					{
						Sound->RemoveFromRoot();
					}
				}
			}
		}
		Cache.Reset();
	}
}
