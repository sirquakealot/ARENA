#include "QLPcmSound.h"

#include "Sound/SoundGenerator.h"

namespace
{
	// Runs on the audio render thread; only reads the shared samples.
	class FQLPcmGenerator final : public ISoundGenerator
	{
	public:
		FQLPcmGenerator(const TSharedPtr<const TArray<float>, ESPMode::ThreadSafe>& InSamples, bool bInLoop)
			: Samples(InSamples)
			, bLoop(bInLoop)
		{
		}

		virtual int32 OnGenerateAudio(float* OutAudio, int32 NumSamples) override
		{
			const TArray<float>& Data = *Samples;
			if (!bLoop && Position >= Data.Num())
			{
				// one buffer of silence after the end, then the voice is released
				FMemory::Memzero(OutAudio, NumSamples * sizeof(float));
				bFinished = true;
				return NumSamples;
			}
			int32 Written = 0;
			while (Written < NumSamples)
			{
				if (Position >= Data.Num())
				{
					if (!bLoop || Data.Num() == 0)
					{
						FMemory::Memzero(OutAudio + Written, (NumSamples - Written) * sizeof(float));
						break;
					}
					Position = 0;
				}
				const int32 Count = FMath::Min(NumSamples - Written, Data.Num() - Position);
				FMemory::Memcpy(OutAudio + Written, Data.GetData() + Position, Count * sizeof(float));
				Position += Count;
				Written += Count;
			}
			return NumSamples;
		}

		virtual bool IsFinished() const override { return bFinished; }

	private:
		TSharedPtr<const TArray<float>, ESPMode::ThreadSafe> Samples;
		int32 Position = 0;
		bool bLoop = false;
		bool bFinished = false;
	};
}

UQLPcmSound::UQLPcmSound(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	NumChannels = 1;
	SoundGroup = SOUNDGROUP_Default;
}

void UQLPcmSound::Init(const TSharedPtr<const TArray<float>, ESPMode::ThreadSafe>& InSamples, int32 InSampleRate, bool bInLoop, int32 InChannels)
{
	Samples = InSamples;
	bLoopSamples = bInLoop;
	SetSampleRate(InSampleRate);
	NumChannels = FMath::Clamp(InChannels, 1, 2);
	bLooping = bInLoop;
	Duration = bInLoop ? INDEFINITELY_LOOPING_DURATION : static_cast<float>(InSamples->Num()) / NumChannels / FMath::Max(InSampleRate, 1);
	// loops keep running while out of hearing range (in step when they come back); a one-shot out of range is gone
	VirtualizationMode = bInLoop ? EVirtualizationMode::PlayWhenSilent : EVirtualizationMode::Disabled;
}

ISoundGeneratorPtr UQLPcmSound::CreateSoundGenerator(const FSoundGeneratorInitParams& InParams)
{
	if (!Samples.IsValid())
	{
		return nullptr;
	}
	return MakeShared<FQLPcmGenerator, ESPMode::ThreadSafe>(Samples, bLoopSamples);
}
