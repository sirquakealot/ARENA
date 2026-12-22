#include "QLDynamicLights.h"

#include "Components/PointLightComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "QLCvars.h"
#include "UObject/UObjectIterator.h"

namespace QLDynamicLights
{
	namespace
	{
		constexpr int32 MaxLights = 8;

		UMaterialParameterCollection* Collection()
		{
			static TWeakObjectPtr<UMaterialParameterCollection> Loaded;
			static bool bTried = false;
			if (!Loaded.IsValid() && !bTried)
			{
				bTried = true;
				Loaded = LoadObject<UMaterialParameterCollection>(nullptr, TEXT("/Game/QL/MPC_QLLights.MPC_QLLights"));
			}
			return Loaded.Get();
		}

		const FName& ParamName(const TCHAR* Prefix, int32 Index)
		{
			static TMap<FString, FName> Names;
			const FString Key = FString::Printf(TEXT("%s%d"), Prefix, Index);
			if (const FName* Found = Names.Find(Key))
			{
				return *Found;
			}
			return Names.Add(Key, FName(*Key));
		}
	}

	void Update(UWorld* World, const FVector& ViewLocation)
	{
		UMaterialParameterCollection* Mpc = Collection();
		UMaterialParameterCollectionInstance* Instance = (World && Mpc) ? World->GetParameterCollectionInstance(Mpc) : nullptr;
		if (!Instance)
		{
			return;
		}
		static const FName On(TEXT("DLOn"));
		const bool bOn = QLCvars::DynamicLightMode() >= 2;
		Instance->SetScalarParameterValue(On, bOn ? 1.f : 0.f);
		if (!bOn)
		{
			return;
		}

		struct FCandidate
		{
			FVector Position;
			float Radius;
			FLinearColor Color;
			double DistSq;
		};
		TArray<FCandidate, TInlineAllocator<32>> Candidates;
		for (TObjectIterator<UPointLightComponent> It; It; ++It)
		{
			const UPointLightComponent* Light = *It;
			if (!Light || Light->GetWorld() != World || !Light->IsRegistered() || !Light->IsVisible() || Light->Intensity <= 0.f)
			{
				continue;
			}
			const AActor* Owner = Light->GetOwner();
			if (Owner && Owner->IsHidden())
			{
				continue;
			}
			// Quake's dlight strength from the light's intensity (explosion 20000-45000, plasma 6000, muzzle 4000)
			const float Strength = FMath::Clamp(Light->Intensity / 25000.f, 0.1f, 1.5f) * QLCvars::DynamicLightScale();
			const FLinearColor Color = FLinearColor(Light->LightColor) * Strength;
			const FVector Position = Light->GetComponentLocation();
			Candidates.Add({ Position, Light->AttenuationRadius, Color, FVector::DistSquared(Position, ViewLocation) });
		}
		Candidates.Sort([](const FCandidate& A, const FCandidate& B) { return A.DistSq < B.DistSq; });
		for (int32 I = 0; I < MaxLights; ++I)
		{
			const bool bUsed = Candidates.IsValidIndex(I);
			const FCandidate C = bUsed ? Candidates[I] : FCandidate{ FVector::ZeroVector, 0.f, FLinearColor::Black, 0.0 };
			Instance->SetVectorParameterValue(ParamName(TEXT("DL"), I), FLinearColor(C.Position.X, C.Position.Y, C.Position.Z, bUsed ? C.Radius : 0.f));
			Instance->SetVectorParameterValue(ParamName(TEXT("DC"), I), FLinearColor(C.Color.R, C.Color.G, C.Color.B, 0.f));
		}
	}
}
