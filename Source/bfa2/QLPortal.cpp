#include "QLPortal.h"
#include "Engine/Texture2D.h"
#include "UObject/StrongObjectPtr.h"
#include "QLQuakeAssets.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "QLMeshComponent.h"

#include "Components/StaticMeshComponent.h"
#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerState.h"
#include "Misc/FileHelper.h"
#include "Net/UnrealNetwork.h"
#include "QLCore.h"
#include "QLEffects.h"
#include "QLPawn.h"
#include "QLPlayerState.h"
#include "QLQuakeFS.h"
#include "QLVolumes.h"

namespace
{
	constexpr double PortalRadius = 28.0;   // Quake units: the oval's half width
	constexpr double PortalHalfLength = 42.0; // and half length (along Up)
	constexpr double TriggerOut = 18.0;     // the trigger's center this far out of the wall
	constexpr double ExitOut = 60.0;        // who comes out stands this far in front of the other portal (out of its trigger)
	const FLinearColor Colors[2] = { FLinearColor(0.1f, 0.45f, 1.f), FLinearColor(1.f, 0.45f, 0.05f) };
}

AQLPortal::AQLPortal()
{
	PrimaryActorTick.bCanEverTick = true;
	bReplicates = true;
	bAlwaysRelevant = true;
	SetNetUpdateFrequency(10.f);
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

void AQLPortal::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AQLPortal, Place);
	DOREPLIFETIME(AQLPortal, Normal);
	DOREPLIFETIME(AQLPortal, OwnerId);
	DOREPLIFETIME(AQLPortal, Index);
	DOREPLIFETIME(AQLPortal, Up);
}

FString AQLPortal::AdminKey()
{
	FString Key;
	FFileHelper::LoadFileToString(Key, *(FQLQuakeFS::ProjectBaseDir() / TEXT("admin.key")));
	return Key.TrimStartAndEnd();
}

void AQLPortal::Shoot(AQLPawn* Shooter, const FVector& HitUE, const FVector& NormalUE)
{
	UWorld* World = Shooter ? Shooter->GetWorld() : nullptr;
	const APlayerState* State = Shooter ? Shooter->GetPlayerState() : nullptr;
	if (!World || !State)
	{
		return;
	}
	// the player's portals: the next shot moves the older one (first blue, then orange, then in turn)
	AQLPortal* Mine[2] = { nullptr, nullptr };
	for (TActorIterator<AQLPortal> It(World); It; ++It)
	{
		if (It->OwnerId == State->GetPlayerId())
		{
			Mine[It->Index & 1] = *It;
		}
	}
	AQLPlayerState* Holder = Cast<AQLPlayerState>(Shooter->GetPlayerState());
	const uint8 Next = !Mine[0] ? 0 : (!Mine[1] ? 1 : (Holder ? Holder->NextPortal : 0));
	if (Holder)
	{
		Holder->NextPortal = Next ^ 1;
	}
	AQLPortal* Portal = Mine[Next];
	if (!Portal)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Portal = World->SpawnActor<AQLPortal>(AQLPortal::StaticClass(), FTransform(HitUE), Params);
		if (!Portal)
		{
			return;
		}
		Portal->OwnerId = State->GetPlayerId();
		Portal->Index = Next;
	}
	UE_LOG(LogQL, Display, TEXT("QLPORTAL %s portal of player %d at (%.0f %.0f %.0f)"), Next == 0 ? TEXT("blue") : TEXT("orange"), State->GetPlayerId(),
		QL::ToQuake(HitUE).X, QL::ToQuake(HitUE).Y, QL::ToQuake(HitUE).Z);
	Portal->Place = HitUE;
	Portal->Normal = NormalUE.GetSafeNormal();
	// the long axis: up the wall, or (floor, ceiling) the way the shooter looked
	const FVector N = Portal->Normal;
	FVector UpHint = FMath::Abs(N.Z) < 0.7 ? FVector::UpVector : Shooter->GetViewRotation().Vector();
	UpHint = (UpHint - N * FVector::DotProduct(UpHint, N)).GetSafeNormal();
	Portal->Up = UpHint.IsNearlyZero() ? FVector::ForwardVector : UpHint;
	Portal->ApplyPlace();
	Portal->ForceNetUpdate();
}

void AQLPortal::RemoveAll(UWorld* World, int32 PlayerId)
{
	for (TActorIterator<AQLPortal> It(World); World && It; ++It)
	{
		if (It->OwnerId == PlayerId)
		{
			It->Destroy();
		}
	}
}

void AQLPortal::OnRep_Place()
{
	ApplyPlace();
}

void AQLPortal::ApplyPlace()
{
	const FVector N = FVector(Normal).GetSafeNormal();
	if (N.IsNearlyZero())
	{
		return;
	}
	SetActorLocation(Place);
	if (!Ring && GetNetMode() != NM_DedicatedServer)
	{
		// a flat glowing disc on the wall (blue / orange)
		Ring = NewObject<UStaticMeshComponent>(this, NAME_None, RF_Transient);
		Ring->SetupAttachment(RootComponent);
		Ring->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Ring->SetCastShadow(false);
		Ring->SetStaticMesh(QLFx::BasicMesh(TEXT("Cylinder")));
		Ring->RegisterComponent();
	}
	if (Ring)
	{
		Ring->SetMaterial(0, QLFx::ColorMaterial(this, Colors[Index & 1]));
		// an oval: the disc's X along Up is longer than its Y
		const FVector UpAxis = FVector(Up).IsNearlyZero() ? FVector::ForwardVector : FVector(Up);
		Ring->SetWorldLocationAndRotation(FVector(Place) + N * (2.5 * QL::UnitScale), FRotationMatrix::MakeFromZX(N, UpAxis).Rotator());
		Ring->SetWorldScale3D(FVector(PortalHalfLength * 2.0 * QL::UnitScale / 100.0, PortalRadius * 2.0 * QL::UnitScale / 100.0, 1.0 * QL::UnitScale / 100.0));
	}
	if (!Trigger)
	{
		Trigger = NewObject<UQLTriggerComponent>(this, NAME_None, RF_Transient);
		Trigger->TriggerType = EQLTriggerType::Teleporter;
		Trigger->SetupAttachment(RootComponent);
		Trigger->RegisterComponent();
	}
	UpdateTrigger();
	// every portal of the pair points at the other one
	for (TActorIterator<AQLPortal> It(GetWorld()); It; ++It)
	{
		if (*It != this && It->OwnerId == OwnerId)
		{
			It->UpdateTrigger();
		}
	}
}

void AQLPortal::UpdateTrigger()
{
	if (!Trigger)
	{
		return;
	}
	const AQLPortal* Other = nullptr;
	for (TActorIterator<AQLPortal> It(GetWorld()); It; ++It)
	{
		if (*It != this && It->OwnerId == OwnerId && !FVector(It->Normal).IsNearlyZero())
		{
			Other = *It;
		}
	}
	const FVector N = FVector(Normal).GetSafeNormal();
	if (!Other || N.IsNearlyZero())
	{
		// alone: out of reach until the other portal is there
		Trigger->SetBoxExtent(FVector::ZeroVector);
		Trigger->SetWorldLocation(FVector(0.0, 0.0, -1.0e7));
		return;
	}
	Trigger->SetWorldLocation(FVector(Place) + N * (TriggerOut * QL::UnitScale));
	// the touch box around the oval (axis-aligned): a wall portal taller, a floor / ceiling portal flat and long
	const FVector UpAxis = FVector(Up).IsNearlyZero() ? FVector::ForwardVector : FVector(Up);
	const FVector Side = FVector::CrossProduct(N, UpAxis);
	FVector Extent;
	for (int32 A = 0; A < 3; ++A)
	{
		Extent[A] = FMath::Abs(UpAxis[A]) * PortalHalfLength + FMath::Abs(Side[A]) * PortalRadius + FMath::Abs(N[A]) * TriggerOut;
	}
	Trigger->SetBoxExtent(Extent.ComponentMax(FVector(16.0)) * QL::UnitScale);
	Trigger->bPortal = true;
	Trigger->ExitDir = FVector(Other->Normal).GetSafeNormal();
	Trigger->EntryNormal = N;
	Trigger->EntryUp = UpAxis;
	Trigger->ExitUp = FVector(Other->Up).IsNearlyZero() ? FVector::ForwardVector : FVector(Other->Up);
	// out of the other portal along its normal (Quake angles in game space; nearly flat portals keep the view level)
	const FVector OtherN = FVector(Other->Normal).GetSafeNormal();
	const FVector Exit = FVector(Other->Place) + OtherN * (ExitOut * QL::UnitScale);
	const QMove::Vec3 A = QL::ToQuake(FVector(Other->Place));
	const QMove::Vec3 B = QL::ToQuake(FVector(Other->Place) + OtherN * 100.0);
	FVector Dir(B.X - A.X, B.Y - A.Y, B.Z - A.Z);
	Dir.Normalize();
	const float Yaw = FMath::RadiansToDegrees(FMath::Atan2(Dir.Y, Dir.X));
	const float Pitch = FMath::Abs(Dir.Z) > 0.7 ? 0.f : FMath::RadiansToDegrees(-FMath::Asin(FMath::Clamp(Dir.Z, -1.0, 1.0)));
	Trigger->Target = Exit;
	Trigger->DestinationRotation = FRotator(Pitch, Yaw, 0.f);
}

void AQLPortal::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	// the server: the portals go with their player
	const double Now = GetWorld()->GetTimeSeconds();
	if (HasAuthority() && Now >= NextOwnerCheck)
	{
		NextOwnerCheck = Now + 1.0;
		const AGameStateBase* Game = GetWorld()->GetGameState();
		const bool bOwnerThere = Game && Game->PlayerArray.ContainsByPredicate([this](const APlayerState* S) { return S && S->GetPlayerId() == OwnerId; });
		if (!bOwnerThere)
		{
			Destroy();
		}
	}
}

void AQLPortal::MakePrototype(UQLMeshComponent* Mesh)
{
	if (!Mesh)
	{
		return;
	}
	// one gray, yellow-striped copy per railgun texture (made once)
	static TMap<FString, TStrongObjectPtr<UTexture2D>> Made;
	for (int32 Section = 0; Section < Mesh->GetNumSections(); ++Section)
	{
		UMaterialInstanceDynamic* Material = Cast<UMaterialInstanceDynamic>(Mesh->GetMaterial(Section));
		UTexture* Base = nullptr;
		if (!Material || !Material->GetTextureParameterValue(TEXT("Base"), Base) || !Base)
		{
			continue;
		}
		const FString Name = Base->GetName().ToLower();
		FString Source;
		for (const TCHAR* Part : { TEXT("railgun1"), TEXT("railgun3"), TEXT("railgun4") })
		{
			if (Name.Contains(Part) && !Name.Contains(TEXT("glow")))
			{
				Source = FString(TEXT("models/weapons2/railgun/")) + Part;
			}
		}
		if (Source.IsEmpty())
		{
			continue; // the glow parts keep their color
		}
		TStrongObjectPtr<UTexture2D>* Found = Made.Find(Source);
		if (!Found || !Found->IsValid())
		{
			TArray<FColor> Pixels;
			int32 Width = 0, Height = 0;
			if (!FQLQuakeAssets::Get().ReadImagePixels(Source, Pixels, Width, Height))
			{
				continue;
			}
			const int32 Stripe = FMath::Max(Width / 10, 2);
			for (int32 Y = 0; Y < Height; ++Y)
			{
				for (int32 X = 0; X < Width; ++X)
				{
					FColor& C = Pixels[Y * Width + X];
					// gray (a bit lighter than the original), diagonal yellow bands
					const float L = FMath::Clamp((0.3f * C.R + 0.59f * C.G + 0.11f * C.B) * 0.85f + 30.f, 0.f, 255.f);
					const bool bBand = ((X + Y) / Stripe) % 4 == 0;
					const FLinearColor Want = bBand ? FLinearColor(1.f, 0.82f, 0.08f) * (0.75f + 0.25f * L / 255.f) : FLinearColor(L / 255.f, L / 255.f, L / 255.f);
					C = FColor(static_cast<uint8>(FMath::Clamp(Want.R, 0.f, 1.f) * 255.f), static_cast<uint8>(FMath::Clamp(Want.G, 0.f, 1.f) * 255.f),
						static_cast<uint8>(FMath::Clamp(Want.B, 0.f, 1.f) * 255.f), C.A);
				}
			}
			UTexture2D* Texture = FQLQuakeAssets::Get().CreateTexture(Pixels, Width, Height, false, true, Source + TEXT("_prototype"));
			if (!Texture)
			{
				continue;
			}
			Found = &Made.Add(Source, TStrongObjectPtr<UTexture2D>(Texture));
		}
		Material->SetTextureParameterValue(TEXT("Base"), Found->Get());
	}
}
