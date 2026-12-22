// A decoded Quake sound (mono float samples) that the audio mixer plays through one generator per voice.
// A one-shot ends with its last sample and frees its voice; a plain USoundWaveProcedural never finishes on its
// own and keeps playing silence, so every played sound held a voice until the 32 voices were used up and new
// sounds cut off old ones or did not start at all. A loop repeats the samples until it is stopped.

#pragma once

#include "CoreMinimal.h"
#include "Sound/SoundWaveProcedural.h"
#include "QLPcmSound.generated.h"

UCLASS(Transient)
class BFA2_API UQLPcmSound : public USoundWaveProcedural
{
	GENERATED_BODY()

public:
	UQLPcmSound(const FObjectInitializer& ObjectInitializer);

	// Samples are shared with every voice playing this sound and must not change afterwards.
	// InSamples interleaved when InChannels is 2
	void Init(const TSharedPtr<const TArray<float>, ESPMode::ThreadSafe>& InSamples, int32 InSampleRate, bool bInLoop, int32 InChannels = 1);

	using Super::CreateSoundGenerator;
	virtual ISoundGeneratorPtr CreateSoundGenerator(const FSoundGeneratorInitParams& InParams) override;

private:
	TSharedPtr<const TArray<float>, ESPMode::ThreadSafe> Samples;
	bool bLoopSamples = false;
};
