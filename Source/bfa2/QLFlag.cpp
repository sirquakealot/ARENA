#include "QLFlag.h"

#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "Net/UnrealNetwork.h"
#include "QLMeshComponent.h"
#include "QItems.h"
#include "QLCombatComponent.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLEffects.h"
#include "QLGameMode.h"
#include "QLMovementComponent.h"
#include "QLPawn.h"
#include "QLPlayerState.h"
#include "QLShotTrace.h"
#include "QLVolumes.h"

namespace
{
	constexpr float FlagHalfSize = 15.f;     // the touch box, like an item
	constexpr double FramesPerSecond = 15.0; // the cloth's 30 frames: two seconds a wave

	FLinearColor TeamLightColor(EQLTeam Team)
	{
		return Team == EQLTeam::Red ? FLinearColor(1.f, 0.15f, 0.1f) : FLinearColor(0.15f, 0.3f, 1.f);
	}
}

AQLFlag::AQLFlag()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork; // after the carrier's body is placed this frame
	bReplicates = true;
	bAlwaysRelevant = true;
	SetReplicatingMovement(true);
	SetNetUpdateFrequency(30.f);

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;

	Light = CreateDefaultSubobject<UPointLightComponent>(TEXT("Light"));
	Light->SetupAttachment(Root);
	Light->SetCastShadows(false);
	Light->SetIntensity(2500.f);
	Light->SetAttenuationRadius(static_cast<float>(180.0 * QL::UnitScale));
	Light->SetRelativeLocation(FVector(0.0, 0.0, 30.0 * QL::UnitScale));
}

void AQLFlag::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AQLFlag, TeamValue);
	DOREPLIFETIME(AQLFlag, State);
	DOREPLIFETIME(AQLFlag, Carrier);
	DOREPLIFETIME(AQLFlag, DroppedTime);
	DOREPLIFETIME(AQLFlag, BaseLocation);
	DOREPLIFETIME(AQLFlag, BaseYaw);
}

void AQLFlag::Setup(EQLTeam InTeam, const FVector& InBaseLocation, float InBaseYaw)
{
	TeamValue = static_cast<uint8>(InTeam);
	BaseLocation = InBaseLocation;
	BaseYaw = InBaseYaw;
	SetActorLocationAndRotation(BaseLocation, FRotator(0.f, BaseYaw, 0.f));
}

EQLTeam AQLFlag::GetTeam() const
{
	return static_cast<EQLTeam>(TeamValue);
}

double AQLFlag::ServerTimeSeconds() const
{
	const AGameStateBase* GameState = GetWorld() ? GetWorld()->GetGameState() : nullptr;
	return GameState ? GameState->GetServerWorldTimeSeconds() : (GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0);
}

AQLFlag* AQLFlag::Find(const UWorld* World, EQLTeam Team)
{
	for (TActorIterator<AQLFlag> It(World); It; ++It)
	{
		if (It->GetTeam() == Team)
		{
			return *It;
		}
	}
	return nullptr;
}

AQLFlag* AQLFlag::CarriedBy(const AQLPawn* Pawn)
{
	if (!Pawn)
	{
		return nullptr;
	}
	for (TActorIterator<AQLFlag> It(Pawn->GetWorld()); It; ++It)
	{
		if (It->GetCarrier() == Pawn)
		{
			return *It;
		}
	}
	return nullptr;
}

void AQLFlag::BeginPlay()
{
	Super::BeginPlay();
	AnimStart = FPlatformTime::Seconds() - FMath::FRandRange(0.0, 2.0);
	SetupVisual();
}

void AQLFlag::ServerDrop(const FVector& Location, const FVector& QuakeVelocity)
{
	Carrier = nullptr;
	State = EQLFlagState::Dropped;
	DroppedTime = ServerTimeSeconds();
	DropVelocity = QMove::Vec3(static_cast<float>(QuakeVelocity.X), static_cast<float>(QuakeVelocity.Y), static_cast<float>(QuakeVelocity.Z));
	bResting = false;
	FallingSince = DroppedTime;
	SetActorLocation(Location);
	ForceNetUpdate();
}

void AQLFlag::ServerReturn()
{
	Carrier = nullptr;
	State = EQLFlagState::AtBase;
	DroppedTime = 0.0;
	bResting = true;
	SetActorLocationAndRotation(BaseLocation, FRotator(0.f, BaseYaw, 0.f));
	ForceNetUpdate();
}

void AQLFlag::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (HasAuthority())
	{
		ServerTick(DeltaSeconds);
	}
	UpdateVisual();
}

void AQLFlag::ServerTick(float DeltaSeconds)
{
	AQLGameMode* GameMode = GetWorld()->GetAuthGameMode<AQLGameMode>();
	if (State == EQLFlagState::Carried)
	{
		// the carrier went away without dying (left, spectating, changed the team): the flag goes home
		AQLPawn* Holder = Carrier.Get();
		if (!Holder || Holder->GetQLMovement()->IsSpectator() || Holder->GetTeam() == GetTeam() || Holder->GetTeam() == EQLTeam::None)
		{
			ServerReturn();
			if (GameMode)
			{
				GameMode->OnFlagReturned(this, nullptr);
			}
			return;
		}
		SetActorLocation(Holder->GetActorLocation());
		return;
	}
	if (State == EQLFlagState::Dropped)
	{
		const double Now = ServerTimeSeconds();
		if (!bResting)
		{
			// falls like a dropped item (gravity 800) until it rests on a floor
			const float Dt = FMath::Min(DeltaSeconds, 0.05f);
			const QMove::Vec3 Pos = QL::ToQuake(GetActorLocation());
			DropVelocity.Z -= 800.f * Dt;
			const QMove::Vec3 Bottom(0.f, 0.f, -FlagHalfSize);
			FQLShotTraceProvider Shot(GetWorld());
			QMove::TraceResult Hit;
			Shot.Trace(Hit, Pos + Bottom, Pos + Bottom + DropVelocity * Dt, QMove::Vec3(), QMove::Vec3());
			if (Hit.Fraction < 1.f || Hit.bStartSolid)
			{
				if (Hit.Normal.Z > 0.7f || Hit.bStartSolid)
				{
					bResting = true;
				}
				else
				{
					DropVelocity = QMove::Vec3(-DropVelocity.X * 0.5f, -DropVelocity.Y * 0.5f, DropVelocity.Z); // off the wall
				}
			}
			SetActorLocation(QL::ToUE(Hit.EndPos - Bottom));
		}
		// in the void, lava or slime, fallen out of the map or the time is up: back to the base
		const UQLWorldSubsystem* Volumes = GetWorld()->GetSubsystem<UQLWorldSubsystem>();
		const uint32 Contents = Volumes ? Volumes->ContentsAt(GetActorLocation()) : 0u;
		const bool bLost = (Contents & (QMove::Contents::Void | QMove::Contents::Lava | QMove::Contents::Slime)) != 0
			|| (!bResting && Now - FallingSince > 4.0);
		if (bLost || Now - DroppedTime >= QLCvars::FlagReturnTime())
		{
			ServerReturn();
			if (GameMode)
			{
				GameMode->OnFlagReturned(this, nullptr);
			}
			return;
		}
	}
	ServerTouches();
}

void AQLFlag::ServerTouches()
{
	AQLGameMode* GameMode = GetWorld()->GetAuthGameMode<AQLGameMode>();
	if (!GameMode || !GameMode->FlagsActive())
	{
		return;
	}
	const QMove::Vec3 Center = QL::ToQuake(GetActorLocation());
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		AQLPawn* Pawn = *It;
		const EQLTeam PawnTeam = Pawn->GetTeam();
		if (PawnTeam == EQLTeam::None || Pawn->IsDummy() || Pawn->GetCombat()->IsDead() || Pawn->GetQLMovement()->IsSpectator())
		{
			continue;
		}
		const QMove::PlayerMoveState& S = Pawn->GetQLMovement()->GetMoveState();
		if (S.Type != QMove::PmType::Normal)
		{
			continue;
		}
		// the player's box against the flag's box
		const QMove::Vec3 Mins = S.Origin + S.Mins();
		const QMove::Vec3 Maxs = S.Origin + S.Maxs();
		if (Mins.X > Center.X + FlagHalfSize || Maxs.X < Center.X - FlagHalfSize || Mins.Y > Center.Y + FlagHalfSize || Maxs.Y < Center.Y - FlagHalfSize
			|| Mins.Z > Center.Z + FlagHalfSize || Maxs.Z < Center.Z - FlagHalfSize)
		{
			continue;
		}
		if (PawnTeam != GetTeam())
		{
			// an enemy takes it (at the base or where it lies), one flag at a time
			if (!CarriedBy(Pawn))
			{
				State = EQLFlagState::Carried;
				Carrier = Pawn;
				DroppedTime = 0.0;
				ForceNetUpdate();
				GameMode->OnFlagTaken(this, Pawn);
				return;
			}
		}
		else if (State == EQLFlagState::Dropped)
		{
			// a teammate returns it
			ServerReturn();
			GameMode->OnFlagReturned(this, Pawn);
			return;
		}
		else if (State == EQLFlagState::AtBase)
		{
			// a teammate with the enemy flag at the own flag: capture
			if (AQLFlag* Enemy = CarriedBy(Pawn))
			{
				Enemy->ServerReturn();
				GameMode->OnFlagCaptured(Enemy, Pawn);
				return;
			}
		}
	}
}

void AQLFlag::SetupVisual()
{
	if (bVisualSetup || TeamValue == 0 || !GetWorld() || GetWorld()->GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	bVisualSetup = true;
	const bool bRed = GetTeam() == EQLTeam::Red;
	Light->SetLightColor(TeamLightColor(GetTeam()));
	Model = FQLMd3::Load(bRed ? TEXT("models/flag3/r_flag3.md3") : TEXT("models/flag3/b_flag3.md3"));
	if (Model.IsValid())
	{
		QuakeMesh = NewObject<UQLMeshComponent>(this, TEXT("QuakeMesh"), RF_Transient);
		QuakeMesh->SetupAttachment(Root);
		QuakeMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		QuakeMesh->SetCastShadow(false);
		QuakeMesh->SetUsingAbsoluteLocation(true);
		QuakeMesh->SetUsingAbsoluteRotation(true);
		TMap<FString, FString> Skin;
		for (const FQLMd3Surface& Surface : Model->Surfaces)
		{
			Skin.Add(Surface.Name.ToLower(), bRed ? TEXT("models/flag3/r_flag3") : TEXT("models/flag3/b_flag3"));
		}
		QLMd3::AddAnimated(QuakeMesh, *Model, Skin, this, FMath::Pow(2.f, QLCvars::Exposure()), Sections);
		QuakeMesh->RegisterComponent();
		return;
	}
	// without the Quake files: a pole and a cloth in the team color
	PoleMesh = NewObject<UStaticMeshComponent>(this, TEXT("Pole"), RF_Transient);
	ClothMesh = NewObject<UStaticMeshComponent>(this, TEXT("Cloth"), RF_Transient);
	for (UStaticMeshComponent* Part : { PoleMesh.Get(), ClothMesh.Get() })
	{
		Part->SetupAttachment(Root);
		Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Part->SetCastShadow(false);
		Part->SetUsingAbsoluteLocation(true);
		Part->SetUsingAbsoluteRotation(true);
		Part->RegisterComponent();
	}
	PoleMesh->SetStaticMesh(QLFx::BasicMesh(TEXT("Cylinder")));
	PoleMesh->SetMaterial(0, QLFx::ColorMaterial(this, FLinearColor(0.8f, 0.8f, 0.8f)));
	ClothMesh->SetStaticMesh(QLFx::BasicMesh(TEXT("Cube")));
	ClothMesh->SetMaterial(0, QLFx::ColorMaterial(this, TeamLightColor(GetTeam())));
}

void AQLFlag::UpdateVisual()
{
	if (!GetWorld() || GetWorld()->GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	SetupVisual();
	// where the pole stands: on the floor under the touch box, or on the carrier's back (leaning back a little)
	FVector Foot = GetActorLocation() - FVector(0.0, 0.0, FlagHalfSize * QL::UnitScale);
	FRotator Rotation(0.f, State == EQLFlagState::AtBase ? BaseYaw : GetActorRotation().Yaw, 0.f);
	bool bVisible = true;
	float Scale = 1.f;
	AQLPawn* Holder = GetCarrier();
	if (Holder)
	{
		FVector BodyCenter;
		float BodyYaw = 0.f;
		bVisible = Holder->GetBodyView(BodyCenter, BodyYaw);
		const FRotator Facing(0.f, BodyYaw, 0.f);
		Foot = BodyCenter + Facing.RotateVector(FVector(-14.0, 0.0, -18.0) * QL::UnitScale);
		Rotation = FRotator(12.f, BodyYaw, 0.f);
		Scale = 0.85f;
	}
	Light->SetVisibility(bVisible);
	Light->SetWorldLocation(Foot + FVector(0.0, 0.0, 40.0 * QL::UnitScale));
	if (QuakeMesh)
	{
		QuakeMesh->SetVisibility(bVisible);
		if (!bVisible)
		{
			return;
		}
		QuakeMesh->SetWorldLocationAndRotation(Foot, Rotation);
		QuakeMesh->SetWorldScale3D(FVector(Scale));
		const double Frames = (FPlatformTime::Seconds() - AnimStart) * FramesPerSecond;
		const int32 Count = FMath::Max(1, Model->NumFrames);
		const int32 A = static_cast<int32>(FMath::Fmod(Frames, static_cast<double>(Count)));
		QLMd3::UpdateFrame(QuakeMesh, *Model, Sections, A, (A + 1) % Count, static_cast<float>(FMath::Frac(Frames)));
		return;
	}
	if (PoleMesh && ClothMesh)
	{
		PoleMesh->SetVisibility(bVisible);
		ClothMesh->SetVisibility(bVisible);
		const FQuat Quat = Rotation.Quaternion();
		const double U = QL::UnitScale * Scale;
		PoleMesh->SetWorldLocationAndRotation(Foot + Quat.RotateVector(FVector(0.0, 0.0, 32.0 * U)), Quat);
		PoleMesh->SetWorldScale3D(FVector(2.0, 2.0, 64.0) * U / 100.0);
		ClothMesh->SetWorldLocationAndRotation(Foot + Quat.RotateVector(FVector(-14.0, 0.0, 50.0) * U), Quat);
		ClothMesh->SetWorldScale3D(FVector(28.0, 1.0, 20.0) * U / 100.0);
	}
}
