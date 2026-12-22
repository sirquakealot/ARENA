#include "QLVoice.h"

#include "Components/AudioComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "Kismet/GameplayStatics.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLDiag.h"
#include "QLPlayerState.h"
#include "Sound/SoundWaveProcedural.h"
#include "VoiceModule.h"

namespace
{
	TAutoConsoleVariable<int32> CVarVoice(TEXT("cl_voice"), 1, TEXT("Voice chat: 1 = talk (push to talk: +voice) and hear the others, 0 = off."));
	TAutoConsoleVariable<float> CVarVoiceVolume(TEXT("s_voiceVolume"), 1.f, TEXT("Volume of the other players' voices (0 .. 2)."));
	TAutoConsoleVariable<int32> CVarServerVoice(TEXT("sv_voice"), 1, TEXT("Server: voice chat allowed."));
	TAutoConsoleVariable<int32> CVarTeamOnly(TEXT("sv_voiceTeamOnly"), 1,
		TEXT("Server: in team modes only the own team hears a player (spectators hear spectators); in FFA / duel everyone."));
	TAutoConsoleVariable<float> CVarTestVoice(TEXT("cl_testVoice"), 0.f,
		TEXT("Test: talk for this many seconds with a tone instead of the microphone (the microphone is never opened)."));

	constexpr int32 Rate = 16000;          // Opus voice, mono
	constexpr int32 SendEveryMs = 60;      // one packet ~ 60 ms of speech

	struct FSender
	{
		TSharedPtr<IVoiceCapture> Capture;
		TSharedPtr<IVoiceEncoder> Encoder;
		TArray<uint8> Pcm;                 // 16 bit samples not encoded yet
		double LastSend = 0.0;
		bool bTalking = false;
		bool bWasTalking = false;
		double TestUntil = -1.0;
		double TestPhase = 0.0;
		FString Problem;
		double ProblemUntil = 0.0;
		int32 Sent = 0;
	};

	FSender& Sender()
	{
		static FSender S;
		return S;
	}

	struct FStream
	{
		TWeakObjectPtr<APlayerState> Talker;
		FString Name;
		TSharedPtr<IVoiceDecoder> Decoder;
		TStrongObjectPtr<USoundWaveProcedural> Wave;
		TWeakObjectPtr<UAudioComponent> Audio;
		double LastPacket = 0.0;
		bool bOpen = false;
		int32 Packets = 0;
		int64 Samples = 0;
		int32 Peak = 0;
	};

	TMap<int32, FStream>& Streams() // by player id
	{
		static TMap<int32, FStream> S;
		return S;
	}

	bool VoiceAvailable()
	{
		// the module is only there when [Voice] bEnabled=true (DefaultEngine.ini)
		return FModuleManager::Get().ModuleExists(TEXT("Voice"));
	}

	void SetProblem(const FString& Text)
	{
		FSender& S = Sender();
		if (S.Problem != Text || FPlatformTime::Seconds() > S.ProblemUntil)
		{
			QLDiag::Line(TEXT("QLVOICE ") + Text);
		}
		S.Problem = Text;
		S.ProblemUntil = FPlatformTime::Seconds() + 6.0;
	}

	// a test tone (cl_testVoice): 440 Hz, a third of full scale
	void AddTestTone(FSender& S, double Seconds)
	{
		const int32 Count = FMath::Clamp(FMath::RoundToInt32(Seconds * Rate), 0, Rate);
		const int32 Start = S.Pcm.Num();
		S.Pcm.AddUninitialized(Count * 2);
		int16* Out = reinterpret_cast<int16*>(S.Pcm.GetData() + Start);
		for (int32 I = 0; I < Count; ++I)
		{
			Out[I] = static_cast<int16>(FMath::Sin(S.TestPhase) * 10000.0);
			S.TestPhase += 2.0 * PI * 440.0 / Rate;
		}
		S.TestPhase = FMath::Fmod(S.TestPhase, 2.0 * PI);
	}

	bool SendPacket(APlayerController* Local, const TArray<uint8>& Packet);
}

// the RPCs live on the controller; this keeps QLVoice independent of its header
extern void QLVoiceSend(APlayerController* Local, const TArray<uint8>& Packet);

namespace
{
	bool SendPacket(APlayerController* Local, const TArray<uint8>& Packet)
	{
		QLVoiceSend(Local, Packet);
		return true;
	}
}

namespace QLVoice
{
	void TickSender(APlayerController* Local, bool bTalk, float DeltaSeconds)
	{
		FSender& S = Sender();
		const double Now = FPlatformTime::Seconds();
		// cl_testVoice <s>: talk with a tone for that long (tests: the real microphone stays closed)
		if (const float Test = CVarTestVoice.GetValueOnGameThread(); Test > 0.f)
		{
			CVarTestVoice->Set(0.f, ECVF_SetByConsole);
			S.TestUntil = Now + Test;
		}
		const bool bTest = Now < S.TestUntil;
		const bool bWant = (bTalk || bTest) && CVarVoice.GetValueOnGameThread() != 0 && Local && Local->GetNetMode() != NM_Standalone;
		if (bWant && !S.bTalking)
		{
			if (!VoiceAvailable())
			{
				SetProblem(TEXT("voice chat is not available in this build"));
				return;
			}
			if (!S.Encoder)
			{
				S.Encoder = FVoiceModule::Get().CreateVoiceEncoder(Rate, 1, EAudioEncodeHint::VoiceEncode_Voice);
			}
			if (!bTest)
			{
				if (!S.Capture)
				{
					S.Capture = FVoiceModule::Get().CreateVoiceCapture(FString(), Rate, 1);
				}
				if (!S.Capture || !S.Capture->Start())
				{
					SetProblem(TEXT("no microphone (Windows: Settings -> Privacy -> Microphone -> allow desktop apps)"));
					S.Capture.Reset();
					return;
				}
			}
			if (!S.Encoder)
			{
				SetProblem(TEXT("the voice encoder could not be created"));
				return;
			}
			S.bTalking = true;
			S.Pcm.Reset();
			S.LastSend = Now;
		}
		if (!S.bTalking)
		{
			return;
		}
		// collect what the microphone (or the tone) gave since the last frame
		if (bTest)
		{
			AddTestTone(S, DeltaSeconds);
		}
		else if (S.Capture)
		{
			uint32 Available = 0;
			if (S.Capture->GetCaptureState(Available) == EVoiceCaptureState::Ok && Available > 0)
			{
				const int32 Start = S.Pcm.Num();
				S.Pcm.AddUninitialized(Available);
				uint32 Got = 0;
				S.Capture->GetVoiceData(S.Pcm.GetData() + Start, Available, Got);
				S.Pcm.SetNum(Start + static_cast<int32>(Got));
			}
		}
		const bool bStop = !bWant;
		if (Now - S.LastSend >= SendEveryMs / 1000.0 || bStop)
		{
			S.LastSend = Now;
			if (S.Pcm.Num() > 0)
			{
				TArray<uint8> Packet;
				Packet.SetNumUninitialized(FMath::Max(S.Pcm.Num(), 1024));
				uint32 Size = Packet.Num();
				const int32 Left = S.Encoder->Encode(S.Pcm.GetData(), S.Pcm.Num(), Packet.GetData(), Size);
				Packet.SetNum(static_cast<int32>(Size));
				// what the codec could not take (not a whole 20 ms frame) waits for the next packet
				S.Pcm.RemoveAt(0, S.Pcm.Num() - FMath::Clamp(Left, 0, S.Pcm.Num()));
				if (Packet.Num() > 0)
				{
					SendPacket(Local, Packet);
					++S.Sent;
				}
			}
		}
		if (bStop)
		{
			if (S.Capture)
			{
				S.Capture->Stop();
			}
			S.Pcm.Reset();
			S.bTalking = false;
			SendPacket(Local, TArray<uint8>()); // "stopped talking"
			QLDiag::Echo(FString::Printf(TEXT("QLVOICE sent %d packets"), S.Sent));
			S.Sent = 0;
			if (S.Encoder)
			{
				S.Encoder->Reset();
			}
		}
	}

	void Receive(UWorld* World, APlayerState* Talker, const TArray<uint8>& Packet)
	{
		if (!World || !Talker || CVarVoice.GetValueOnGameThread() == 0 || !VoiceAvailable())
		{
			return;
		}
		FStream& St = Streams().FindOrAdd(Talker->GetPlayerId());
		St.Talker = Talker;
		St.Name = Talker->GetPlayerName();
		if (Packet.Num() == 0)
		{
			if (St.bOpen)
			{
				QLDiag::Echo(FString::Printf(TEXT("QLVOICE heard %s: %d packets, %.2f s, peak %d"), *St.Name, St.Packets, St.Samples / static_cast<double>(Rate), St.Peak));
			}
			St.bOpen = false;
			St.LastPacket = 0.0;
			if (St.Decoder)
			{
				St.Decoder->Reset();
			}
			return;
		}
		if (!St.Decoder)
		{
			St.Decoder = FVoiceModule::Get().CreateVoiceDecoder(Rate, 1);
			if (!St.Decoder)
			{
				return;
			}
		}
		if (!St.bOpen)
		{
			St.bOpen = true;
			St.Packets = 0;
			St.Samples = 0;
			St.Peak = 0;
		}
		St.LastPacket = FPlatformTime::Seconds();
		++St.Packets;
		TArray<uint8> Pcm;
		Pcm.SetNumUninitialized(Rate * 2); // up to a second
		uint32 Size = Pcm.Num();
		St.Decoder->Decode(Packet.GetData(), Packet.Num(), Pcm.GetData(), Size);
		Pcm.SetNum(static_cast<int32>(Size));
		const int16* Samples = reinterpret_cast<const int16*>(Pcm.GetData());
		for (int32 I = 0; I < Pcm.Num() / 2; ++I)
		{
			St.Peak = FMath::Max(St.Peak, FMath::Abs(static_cast<int32>(Samples[I])));
		}
		St.Samples += Pcm.Num() / 2;
		if (!FApp::CanEverRenderAudio() || World->GetNetMode() == NM_DedicatedServer || Pcm.Num() == 0)
		{
			return; // headless: decoded and counted only
		}
		if (!St.Wave.IsValid())
		{
			USoundWaveProcedural* Wave = NewObject<USoundWaveProcedural>();
			Wave->SetSampleRate(Rate);
			Wave->NumChannels = 1;
			Wave->Duration = INDEFINITELY_LOOPING_DURATION;
			Wave->SoundGroup = SOUNDGROUP_Voice;
			Wave->bLooping = false;
			St.Wave.Reset(Wave);
		}
		const bool bStart = !St.Audio.IsValid() || !St.Audio->IsPlaying();
		if (bStart)
		{
			// a short cushion against network jitter
			TArray<uint8> Silence;
			Silence.SetNumZeroed(Rate * 2 * 60 / 1000);
			St.Wave->ResetAudio();
			St.Wave->QueueAudio(Silence.GetData(), Silence.Num());
		}
		St.Wave->QueueAudio(Pcm.GetData(), Pcm.Num());
		if (bStart)
		{
			UAudioComponent* Audio = St.Audio.Get();
			if (!Audio && GEngine)
			{
				Audio = UGameplayStatics::CreateSound2D(World, St.Wave.Get(), 1.f, 1.f, 0.f, nullptr, false, false);
				St.Audio = Audio;
			}
			if (Audio)
			{
				Audio->SetVolumeMultiplier(FMath::Clamp(CVarVoiceVolume.GetValueOnGameThread(), 0.f, 2.f));
				Audio->Play();
			}
		}
	}

	void TickReceivers(UWorld* World)
	{
		const double Now = FPlatformTime::Seconds();
		for (auto It = Streams().CreateIterator(); It; ++It)
		{
			FStream& St = It.Value();
			// the "stopped" packet may get lost (unreliable): 1.5 s without data closes the stream too
			if (St.bOpen && Now - St.LastPacket > 1.5)
			{
				St.bOpen = false;
			}
			if (!St.bOpen && St.Audio.IsValid() && St.Wave.IsValid() && St.Wave->GetAvailableAudioByteCount() == 0)
			{
				St.Audio->Stop();
			}
			if (!St.Talker.IsValid())
			{
				if (St.Audio.IsValid())
				{
					St.Audio->Stop();
				}
				It.RemoveCurrent();
			}
		}
	}

	bool IsTalking()
	{
		return Sender().bTalking;
	}

	TArray<FString> Talkers()
	{
		TArray<FString> Names;
		for (const TPair<int32, FStream>& Pair : Streams())
		{
			if (Pair.Value.bOpen)
			{
				Names.Add(Pair.Value.Name);
			}
		}
		return Names;
	}

	FString Problem()
	{
		const FSender& S = Sender();
		return FPlatformTime::Seconds() < S.ProblemUntil ? S.Problem : FString();
	}

	bool MayHear(const APlayerController* Talker, const APlayerController* Listener)
	{
		if (!Talker || !Listener || Talker == Listener || CVarServerVoice.GetValueOnGameThread() == 0 || QLDiag::IsHiddenHost(Listener))
		{
			return false;
		}
		const AQLPlayerState* From = Talker->GetPlayerState<AQLPlayerState>();
		const AQLPlayerState* To = Listener->GetPlayerState<AQLPlayerState>();
		if (!From || !To)
		{
			return false;
		}
		if (CVarTeamOnly.GetValueOnGameThread() != 0 && QLCvars::IsTeamGameType())
		{
			return From->Team == To->Team; // spectators (no team) hear spectators
		}
		return true;
	}
}
