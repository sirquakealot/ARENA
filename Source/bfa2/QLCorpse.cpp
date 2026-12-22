#include "QLCorpse.h"

#include "Components/SceneComponent.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "QLMeshComponent.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLEffects.h"
#include "QLQuakeFx.h"
#include "QLGameState.h"
#include "QLPlayerModel.h"
#include "QLPawn.h"
#include "GameFramework/PlayerController.h"
#include "QLCombatComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "QLTraceProvider.h"
#include "QRules.h"
#include "QWeapons.h"

namespace
{
	FAutoConsoleCommandWithWorld TestColorsCommand(TEXT("testcolors"), TEXT("Test: the colors every player model really shows (bright skins)."),
		FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
		{
			for (TActorIterator<AQLPawn> It(World); It; ++It)
			{
				if (const UQLPlayerModelComponent* Model = It->FindComponentByClass<UQLPlayerModelComponent>())
				{
					UE_LOG(LogQL, Display, TEXT("QLCOLORS %s dead %d: %s"), *It->GetDisplayName(), It->GetCombat() && It->GetCombat()->IsDead() ? 1 : 0, *Model->DebugColors());
				}
			}
			for (TActorIterator<AQLCorpse> It(World); It; ++It)
			{
				FString Line;
				TArray<UQLMeshComponent*> Meshes;
				It->GetComponents(Meshes);
				for (int32 P = 0; P < Meshes.Num(); ++P)
				{
					for (int32 Sec = 0; Sec < Meshes[P]->GetNumSections(); ++Sec)
					{
						FLinearColor Tint = FLinearColor::Transparent;
						if (const UMaterialInstanceDynamic* Material = Cast<UMaterialInstanceDynamic>(Meshes[P]->GetMaterial(Sec)))
						{
							Material->GetVectorParameterValue(TEXT("Tint"), Tint);
						}
						Line += FString::Printf(TEXT(" | p%d s%d tint %.2f %.2f %.2f"), P, Sec, Tint.R, Tint.G, Tint.B);
					}
				}
				UE_LOG(LogQL, Display, TEXT("QLCOLORS corpse%s"), *Line);
			}
		}));

	// test: the hit cue as if 30 damage came from the right (testcue)
	FAutoConsoleCommandWithWorld TestCueCommand(TEXT("testcue"), TEXT("Test: the hit cue of 30 damage from the right."),
		FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
		{
			APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
			if (AQLPawn* Pawn = PC ? Cast<AQLPawn>(PC->GetPawn()) : nullptr)
			{
				Pawn->GetCombat()->ClientDamaged(FVector_NetQuantizeNormal(-Pawn->GetActorRightVector()), 30, 0, nullptr);
			}
		}));

	// test: every test dummy taunts (testtaunt)
	FAutoConsoleCommandWithWorld TestTauntCommand(TEXT("testtaunt"), TEXT("Test: the test dummies taunt."),
		FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
		{
			for (TActorIterator<AQLPawn> It(World); It; ++It)
			{
				if (!It->IsLocallyControlled())
				{
					It->Taunt();
					UE_LOG(LogQL, Display, TEXT("QLTAUNT %s"), *It->GetName());
				}
			}
		}));

	TAutoConsoleVariable<int32> CVarBodyTime(TEXT("cg_bodyTime"), 5,
		TEXT("Seconds a dead body stays after its player respawned, then it sinks into the floor (Quake: 5; 0 = gone at the respawn). Own setting."));

	constexpr int32 MaxBodies = 16;
	constexpr float SinkSeconds = 1.5f; // Quake III's BodySink: 1 unit every 100 ms for 1.5 s
	constexpr float SinkSpeed = 10.f;   // units per second
	constexpr int32 GibHealth = -40;    // Quake III's GIB_HEALTH
	// Quake III's dead player box
	const QMove::Vec3 BodyMins(-15.f, -15.f, -24.f);
	const QMove::Vec3 BodyMaxs(15.f, 15.f, -8.f);

	FVector ToF(const QMove::Vec3& V)
	{
		return FVector(V.X, V.Y, V.Z);
	}

	QMove::Vec3 ToV(const FVector& V)
	{
		return QMove::Vec3(static_cast<float>(V.X), static_cast<float>(V.Y), static_cast<float>(V.Z));
	}
}

AQLCorpse::AQLCorpse()
{
	PrimaryActorTick.bCanEverTick = true;
	SetReplicates(false);
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

AQLCorpse* AQLCorpse::Leave(UWorld* World, const UQLPlayerModelComponent* Model, const FTransform& ModelTransform, const FVector& OriginU,
	const FVector& VelocityU, bool bOnGround, int32 InHealth)
{
	if (!World || !Model || World->GetNetMode() == NM_DedicatedServer || CVarBodyTime.GetValueOnGameThread() <= 0)
	{
		return nullptr;
	}
	// at most MaxBodies: the oldest go first
	TArray<AQLCorpse*> Bodies;
	for (TActorIterator<AQLCorpse> It(World); It; ++It)
	{
		if (!It->bBurst)
		{
			Bodies.Add(*It);
		}
	}
	Bodies.Sort([](const AQLCorpse& A, const AQLCorpse& B) { return A.Created < B.Created; });
	for (int32 I = 0; I < Bodies.Num() - (MaxBodies - 1); ++I)
	{
		Bodies[I]->Destroy();
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AQLCorpse* Body = World->SpawnActor<AQLCorpse>(AQLCorpse::StaticClass(), ModelTransform, Params);
	if (!Body)
	{
		return nullptr;
	}
	TArray<UQLMeshComponent*> Copied;
	if (!Model->CopyBodyTo(Body->GetRootComponent(), ModelTransform, Copied))
	{
		Body->Destroy();
		return nullptr;
	}
	for (UQLMeshComponent* Part : Copied)
	{
		Body->Parts.Add(Part);
	}
	Body->Origin = OriginU;
	Body->Velocity = VelocityU;
	Body->bResting = bOnGround;
	Body->Health = FMath::Min(InHealth, 0);
	Body->Created = World->GetTimeSeconds();
	UE_LOG(LogQL, Display, TEXT("QLCORPSE left (%d parts, health %d, %s)"), Copied.Num(), Body->Health, bOnGround ? TEXT("on the floor") : TEXT("falling"));
	return Body;
}

void AQLCorpse::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const float Dt = FMath::Min(DeltaSeconds, 0.05f);
	Age += Dt;
	const float Stay = static_cast<float>(FMath::Max(0, CVarBodyTime.GetValueOnGameThread()));
	if (Age >= Stay + SinkSeconds)
	{
		Destroy();
		return;
	}
	FVector Move = FVector::ZeroVector; // Quake units
	if (!bResting)
	{
		// lying in the air: it falls to the floor (Quake III: gravity, no bounce)
		FVector NewVelocity = Velocity;
		NewVelocity.Z -= 800.0 * Dt;
		const FVector Step = (Velocity + NewVelocity) * 0.5 * Dt;
		FQLTraceProvider Trace;
		Trace.Init(GetWorld(), nullptr);
		Trace.SetWorldOnly();
		QMove::TraceResult Hit;
		Trace.Trace(Hit, ToV(Origin), ToV(Origin + Step), BodyMins, BodyMaxs);
		if (Hit.bStartSolid || Hit.bAllSolid)
		{
			bResting = true;
		}
		else
		{
			Move = ToF(Hit.EndPos) - Origin;
			if (Hit.Fraction < 1.f)
			{
				const bool bFloor = Hit.Normal.Z > 0.7f;
				bResting = bFloor;
				Velocity = bFloor ? FVector::ZeroVector : FVector(0.0, 0.0, FMath::Min(NewVelocity.Z, 0.0)); // against a wall: straight down
			}
			else
			{
				Velocity = NewVelocity;
			}
		}
	}
	if (Age > Stay)
	{
		// Quake III: after its time the body sinks into the floor
		Move.Z -= SinkSpeed * FMath::Min(Dt, Age - Stay);
	}
	if (!Move.IsNearlyZero())
	{
		const FVector Before = QL::ToUE(ToV(Origin));
		Origin += Move;
		AddActorWorldOffset(QL::ToUE(ToV(Origin)) - Before);
	}
}

void AQLCorpse::Explosion(UWorld* World, const FVector& PosUE, uint8 Weapon)
{
	if (!World || World->GetNetMode() == NM_DedicatedServer || !QLCvars::ComBlood())
	{
		return;
	}
	TArray<AQLCorpse*> Bodies;
	for (TActorIterator<AQLCorpse> It(World); It; ++It)
	{
		if (!It->bBurst)
		{
			Bodies.Add(*It);
		}
	}
	if (Bodies.Num() == 0)
	{
		return;
	}
	QMove::WeaponSettings Weapons;
	const AQLGameState* State = World->GetGameState<AQLGameState>();
	if (!State || !State->GetWeaponSettings(Weapons))
	{
		QLCvars::ReadWeaponSettings(Weapons);
	}
	float Direct = 0.f, Splash = 0.f, Radius = 0.f, Knock = 0.f, KnockSelf = 0.f;
	QMove::ProjectileValues(Weapon, Weapons, Direct, Splash, Radius, Knock, KnockSelf);
	if (Splash <= 0.f || Radius <= 0.f)
	{
		return;
	}
	const FVector Point = ToF(QL::ToQuake(PosUE));
	FQLTraceProvider Trace;
	Trace.Init(World, nullptr);
	Trace.SetWorldOnly();
	for (AQLCorpse* Body : Bodies)
	{
		// Quake III's radius damage: from the nearest point of the body's box, if the explosion sees the body
		const FVector Min = Body->Origin + ToF(BodyMins);
		const FVector Max = Body->Origin + ToF(BodyMaxs);
		const FVector Nearest(FMath::Clamp(Point.X, Min.X, Max.X), FMath::Clamp(Point.Y, Min.Y, Max.Y), FMath::Clamp(Point.Z, Min.Z, Max.Z));
		const float Points = QMove::SplashPoints(Splash, Radius, static_cast<float>(FVector::Dist(Point, Nearest)));
		if (Points <= 0.f)
		{
			continue;
		}
		QMove::TraceResult Hit;
		Trace.Trace(Hit, ToV(Point), ToV((Min + Max) * 0.5), QMove::Vec3(), QMove::Vec3());
		if (!Hit.bStartSolid && Hit.Fraction < 1.f)
		{
			continue;
		}
		Body->Health -= FMath::Max(1, FMath::RoundToInt32(Points));
		if (Body->Health <= GibHealth)
		{
			Body->Burst();
		}
	}
}

float AQLCorpse::Hitscan(UWorld* World, const FVector& StartU, const FVector& DirU, float MaxDist, float Damage)
{
	if (!World || Damage <= 0.f || World->GetNetMode() == NM_DedicatedServer)
	{
		return -1.f;
	}
	AQLCorpse* Best = nullptr;
	float BestDist = MaxDist;
	for (TActorIterator<AQLCorpse> It(World); It; ++It)
	{
		if (It->bBurst)
		{
			continue;
		}
		// the ray against the body's box (slabs)
		const FVector Min = It->Origin + ToF(BodyMins);
		const FVector Max = It->Origin + ToF(BodyMaxs);
		double Near = 0.0, Far = BestDist;
		bool bMiss = false;
		for (int32 A = 0; A < 3 && !bMiss; ++A)
		{
			if (FMath::Abs(DirU[A]) < 1e-6)
			{
				bMiss = StartU[A] < Min[A] || StartU[A] > Max[A];
				continue;
			}
			double T0 = (Min[A] - StartU[A]) / DirU[A];
			double T1 = (Max[A] - StartU[A]) / DirU[A];
			if (T0 > T1)
			{
				Swap(T0, T1);
			}
			Near = FMath::Max(Near, T0);
			Far = FMath::Min(Far, T1);
			bMiss = Near > Far;
		}
		if (!bMiss && Near < BestDist)
		{
			Best = *It;
			BestDist = static_cast<float>(Near);
		}
	}
	if (!Best)
	{
		return -1.f;
	}
	QLQuakeFx::Blood(World, QL::ToUE(ToV(StartU + DirU * BestDist)));
	if (QLCvars::ComBlood())
	{
		Best->Health -= FMath::Max(1, FMath::RoundToInt32(Damage));
		if (Best->Health <= GibHealth)
		{
			Best->Burst();
		}
	}
	return BestDist;
}

void AQLCorpse::Burst()
{
	bBurst = true;
	UE_LOG(LogQL, Display, TEXT("QLCORPSE burst"));
	// Quake III's GibEntity: the body flies apart from the middle of its box
	QLFx::Gibs(GetWorld(), QL::ToUE(ToV(Origin + FVector(0.0, 0.0, -16.0))), FVector::ZeroVector);
	Destroy();
}
