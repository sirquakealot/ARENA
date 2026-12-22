#include "QLEffects.h"

#include "Components/AudioComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "QLMeshComponent.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLQuakeFx.h"
#include "QLCorpse.h"
#include "QLQuakeSounds.h"
#include "QMoveTypes.h"
#include "QLPcmSound.h"
#include "Sound/SoundAttenuation.h"
#include "UObject/Package.h"

// -------------------------------------------------------------------------------------------------
// Effect actor

AQLEffectActor::AQLEffectActor()
{
	PrimaryActorTick.bCanEverTick = true;
	SetReplicates(false);
	Mesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Mesh"));
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetCastShadow(false);
	RootComponent = Mesh;
	Light = CreateDefaultSubobject<UPointLightComponent>(TEXT("Light"));
	Light->SetupAttachment(Mesh);
	Light->SetCastShadows(false);
	Light->SetIntensity(0.f);
}

void AQLEffectActor::Setup(EQLEffectStyle InStyle, float InLife, const FLinearColor& Color, float LightRadius, float LightIntensity)
{
	Style = InStyle;
	Life = FMath::Max(InLife, 0.01f);
	BaseScale = Mesh->GetRelativeScale3D();
	Mesh->SetMaterial(0, QLFx::ColorMaterial(this, Color));
	LightIntensity = QLCvars::DynamicLight() ? LightIntensity : 0.f; // r_dynamicLight 0
	BaseIntensity = LightIntensity;
	Light->SetLightColor(Color);
	Light->SetAttenuationRadius(LightRadius * QL::UnitScale);
	Light->SetIntensity(LightIntensity);
	Light->SetVisibility(LightIntensity > 0.f);
	if (Style == EQLEffectStyle::Grow)
	{
		Mesh->SetRelativeScale3D(BaseScale * 0.2f);
	}
}

void AQLEffectActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	Age += DeltaSeconds;
	const float Alpha = FMath::Clamp(Age / Life, 0.f, 1.f);
	switch (Style)
	{
	case EQLEffectStyle::Fade:
		Mesh->SetRelativeScale3D(FVector(BaseScale.X * (1.f - Alpha), BaseScale.Y * (1.f - Alpha), BaseScale.Z));
		break;
	case EQLEffectStyle::Grow:
		Mesh->SetRelativeScale3D(BaseScale * FMath::Lerp(0.2f, 1.f, FMath::Min(Alpha * 3.f, 1.f)) * (Alpha > 0.6f ? (1.f - (Alpha - 0.6f) / 0.4f) : 1.f));
		break;
	default:
		break;
	}
	Light->SetIntensity(BaseIntensity * (1.f - Alpha));
	if (Age >= Life)
	{
		Destroy();
	}
}

AQLProjectileVisual::AQLProjectileVisual()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;
	SetReplicates(false);
	Mesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Mesh"));
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	RootComponent = Mesh;
	Light = CreateDefaultSubobject<UPointLightComponent>(TEXT("Light"));
	Light->SetupAttachment(Mesh);
	Light->SetCastShadows(false);
}

void AQLProjectileVisual::SetTint(const FLinearColor& Color)
{
	if (!QuakeLook || Color.Equals(FLinearColor::White))
	{
		return;
	}
	for (int32 I = 0; I < QuakeLook->GetNumMaterials(); ++I)
	{
		if (UMaterialInstanceDynamic* Material = Cast<UMaterialInstanceDynamic>(QuakeLook->GetMaterial(I)))
		{
			Material->SetVectorParameterValue(TEXT("Tint"), FLinearColor(Color.R, Color.G, Color.B, 1.f));
		}
	}
}

void AQLProjectileVisual::Setup(uint8 InWeapon)
{
	Weapon = InWeapon;
	FLinearColor Color = QLFx::WeaponColor(Weapon);
	const bool bRocket = Weapon == static_cast<uint8>(QMove::Weapon::RocketLauncher);
	const bool bGrenade = Weapon == static_cast<uint8>(QMove::Weapon::GrenadeLauncher);
	QuakeLook = QLQuakeFx::AddProjectileLook(this, Mesh, Weapon, bQuakeSprite);
	if (QuakeLook)
	{
		// the Quake Live look: the mesh stays as an invisible root
		Mesh->SetStaticMesh(nullptr);
		Color = QLQuakeFx::FlashLightColor(Weapon);
	}
	else
	{
		Mesh->SetStaticMesh(QLFx::BasicMesh(bRocket ? TEXT("Cube") : TEXT("Sphere")));
		const float Size = (bRocket ? 4.f : (bGrenade ? 5.f : 4.f)) * QL::UnitScale / 50.f;
		Mesh->SetRelativeScale3D(bRocket ? FVector(Size * 3.f, Size, Size) : FVector(Size));
		Mesh->SetMaterial(0, QLFx::ColorMaterial(this, Color));
	}
	// Quake Live flight sounds (rockets hiss, plasma hums), one voice per sound for all projectiles
	if (bRocket)
	{
		AQLLoopMerger::AddSource(Mesh, TEXT("sound/weapons/rocket/rockfly.ogg"));
	}
	else if (Weapon == static_cast<uint8>(QMove::Weapon::PlasmaGun))
	{
		AQLLoopMerger::AddSource(Mesh, TEXT("sound/weapons/plasma/lasfly.ogg"));
	}
	Light->SetLightColor(Color);
	Light->SetAttenuationRadius((bGrenade ? 60.f : 200.f) * QL::UnitScale);
	Light->SetIntensity(!QLCvars::DynamicLight() ? 0.f : (bGrenade ? (QuakeLook ? 0.f : 500.f) : 3000.f));
	Light->SetVisibility(Light->Intensity > 0.f);
}

void AQLProjectileVisual::SetTestFlight(const FVector& A, const FVector& B, float Seconds)
{
	TestFrom = A;
	TestTo = B;
	TestSeconds = FMath::Max(Seconds, 0.1f);
}

void AQLProjectileVisual::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	Age += DeltaSeconds;
	if (TestSeconds > 0.f)
	{
		const float T = FMath::Fmod(Age, TestSeconds) / TestSeconds;
		SetActorLocationAndRotation(FMath::Lerp(TestFrom, TestTo, T), (TestTo - TestFrom).Rotation());
	}
	if (!QuakeLook)
	{
		return;
	}
	if (bQuakeSprite)
	{
		// plasma: a sprite facing the camera (its shader spins the texture)
		QuakeLook->SetWorldRotation(QLQuakeFx::FacingCamera(GetWorld(), 0.f));
	}
	else if (Weapon == static_cast<uint8>(QMove::Weapon::GrenadeLauncher))
	{
		// grenades tumble end over end
		QuakeLook->SetRelativeRotation(FRotator(-Age * 400.f, 0.f, 0.f));
	}
	else
	{
		// rockets spin around their axis
		QuakeLook->SetRelativeRotation(FRotator(0.f, 0.f, Age * 360.f));
	}
}

// -------------------------------------------------------------------------------------------------
// Merged flight sounds

AQLLoopMerger::AQLLoopMerger()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;
	SetReplicates(false);
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

void AQLLoopMerger::AddSource(USceneComponent* Source, const FString& GamePath)
{
	UWorld* World = Source ? Source->GetWorld() : nullptr;
	if (!World || World->GetNetMode() == NM_DedicatedServer || !FApp::CanEverRenderAudio())
	{
		return;
	}
	static TWeakObjectPtr<AQLLoopMerger> Current;
	AQLLoopMerger* Merger = Current.Get();
	if (!Merger || Merger->GetWorld() != World)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Merger = World->SpawnActor<AQLLoopMerger>(AQLLoopMerger::StaticClass(), FTransform::Identity, Params);
		Current = Merger;
	}
	if (!Merger)
	{
		return;
	}
	FLoop* Loop = Merger->Loops.FindByPredicate([&GamePath](const FLoop& L) { return L.Path == GamePath; });
	if (!Loop)
	{
		Loop = &Merger->Loops.AddDefaulted_GetRef();
		Loop->Path = GamePath;
	}
	Loop->Sources.Add(Source);
}

void AQLLoopMerger::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	FVector Camera = FVector::ZeroVector;
	FRotator Unused;
	QLQuakeFx::CameraView(GetWorld(), Camera, Unused);
	for (FLoop& Loop : Loops)
	{
		Loop.Sources.RemoveAll([](const TWeakObjectPtr<USceneComponent>& S) { return !S.IsValid(); });
		UAudioComponent* Audio = Loop.Audio.Get();
		if (Loop.Sources.Num() == 0)
		{
			if (Audio)
			{
				Audio->Stop();
				Loop.Audio.Reset();
			}
			continue;
		}
		// the voice sits at the nearest source
		const USceneComponent* Nearest = nullptr;
		double Best = TNumericLimits<double>::Max();
		for (const TWeakObjectPtr<USceneComponent>& Source : Loop.Sources)
		{
			const double D = FVector::DistSquared(Source->GetComponentLocation(), Camera);
			if (D < Best)
			{
				Best = D;
				Nearest = Source.Get();
			}
		}
		if (!Audio)
		{
			Audio = QLSound::PlayLoop(RootComponent, Loop.Path, false);
			Loop.Audio = Audio;
		}
		if (Audio && Nearest)
		{
			Audio->SetWorldLocation(Nearest->GetComponentLocation());
		}
	}
}

// -------------------------------------------------------------------------------------------------
// Helpers

namespace QLFx
{
	UStaticMesh* BasicMesh(const TCHAR* Name)
	{
		static TMap<FString, TObjectPtr<UStaticMesh>> Cache;
		if (TObjectPtr<UStaticMesh>* Found = Cache.Find(Name))
		{
			return *Found;
		}
		UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *FString::Printf(TEXT("/Engine/BasicShapes/%s.%s"), Name, Name));
		if (Mesh)
		{
			Mesh->AddToRoot();
			Cache.Add(Name, Mesh);
		}
		return Mesh;
	}

	UMaterialInterface* ColorMaterial(UObject* Outer, const FLinearColor& Color)
	{
		static TMap<uint32, TObjectPtr<UMaterialInstanceDynamic>> Cache;
		const uint32 Key = Color.ToFColor(true).DWColor();
		if (TObjectPtr<UMaterialInstanceDynamic>* Found = Cache.Find(Key))
		{
			return *Found;
		}
		UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
		if (!Base)
		{
			return nullptr;
		}
		UMaterialInstanceDynamic* Instance = UMaterialInstanceDynamic::Create(Base, GetTransientPackage());
		Instance->SetVectorParameterValue(TEXT("Color"), Color);
		Instance->AddToRoot();
		Cache.Add(Key, Instance);
		return Instance;
	}

	FLinearColor WeaponColor(uint8 Weapon)
	{
		switch (static_cast<QMove::Weapon>(Weapon))
		{
		case QMove::Weapon::Gauntlet: return FLinearColor(0.4f, 0.8f, 1.f);
		case QMove::Weapon::Machinegun: return FLinearColor(1.f, 0.85f, 0.3f);
		case QMove::Weapon::Shotgun: return FLinearColor(1.f, 0.6f, 0.2f);
		case QMove::Weapon::GrenadeLauncher: return FLinearColor(0.2f, 0.9f, 0.2f);
		case QMove::Weapon::RocketLauncher: return FLinearColor(1.f, 0.35f, 0.05f);
		case QMove::Weapon::LightningGun: return FLinearColor(0.6f, 0.85f, 1.f);
		case QMove::Weapon::Railgun: return FLinearColor(0.1f, 1.f, 0.6f);
		case QMove::Weapon::PlasmaGun: return FLinearColor(0.3f, 0.5f, 1.f);
		default: return FLinearColor::White;
		}
	}

	AQLEffectActor* SpawnEffect(UWorld* World, const FTransform& Transform)
	{
		if (!World || World->GetNetMode() == NM_DedicatedServer)
		{
			return nullptr;
		}
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		return World->SpawnActor<AQLEffectActor>(AQLEffectActor::StaticClass(), Transform, Params);
	}

	void Beam(UWorld* World, const FVector& Start, const FVector& End, const FLinearColor& Color, float RadiusU, float Life)
	{
		const FVector Delta = End - Start;
		const double Length = Delta.Size();
		if (Length < 1.0)
		{
			return;
		}
		const FRotator Rotation = FRotationMatrix::MakeFromZ(Delta / Length).Rotator();
		const double Diameter = RadiusU * 2.0 * QL::UnitScale / 100.0;
		const FTransform Transform(Rotation, (Start + End) * 0.5, FVector(Diameter, Diameter, Length / 100.0));
		if (AQLEffectActor* Fx = SpawnEffect(World, Transform))
		{
			Fx->Mesh->SetStaticMesh(BasicMesh(TEXT("Cylinder")));
			Fx->Setup(EQLEffectStyle::Fade, Life, Color, 0.f, 0.f);
		}
	}

	void Flash(UWorld* World, const FVector& Pos, const FLinearColor& Color, float SizeU, float LightRadiusU, float Life)
	{
		if (AQLEffectActor* Fx = SpawnEffect(World, FTransform(FRotator::ZeroRotator, Pos, FVector(SizeU * QL::UnitScale / 50.0))))
		{
			Fx->Mesh->SetStaticMesh(BasicMesh(TEXT("Sphere")));
			Fx->Setup(EQLEffectStyle::Fade, Life, Color, LightRadiusU, 4000.f);
		}
	}

	void Explosion(UWorld* World, const FVector& Pos, float RadiusU, uint8 Weapon)
	{
		// the Quake Live explosion if the Quake files are there, otherwise the placeholder
		if (!QLQuakeFx::Explosion(World, Weapon, Pos))
		{
			if (AQLEffectActor* Fx = SpawnEffect(World, FTransform(FRotator::ZeroRotator, Pos, FVector(RadiusU * 0.6 * QL::UnitScale / 50.0))))
			{
				Fx->Mesh->SetStaticMesh(BasicMesh(TEXT("Sphere")));
				Fx->Setup(EQLEffectStyle::Grow, 0.35f, FLinearColor(1.f, 0.45f, 0.1f), RadiusU * 3.f, 20000.f);
			}
		}
		// Quake Live: plasma balls have their own small impact sound
		if (RadiusU > 40.f || !QLSound::Play(World, TEXT("sound/weapons/plasma/plasmx1a.ogg"), Pos, false))
		{
			Sound(World, EQLSound::Explosion, Pos);
		}
		// dead bodies lying around take the splash (com_blood: they burst)
		AQLCorpse::Explosion(World, Pos, Weapon);
	}

	void Gibs(UWorld* World, const FVector& Pos, const FVector& Velocity)
	{
		// cg_gibs 0: no pieces, only the sound
		if (!QLCvars::Gibs())
		{
			Sound(World, EQLSound::Gib, Pos);
			return;
		}
		// the Quake gib models (with their own sounds) if the Quake files are there
		if (QLQuakeFx::Gibs(World, Pos, Velocity))
		{
			return;
		}
		for (int32 I = 0; I < 10; ++I)
		{
			const FVector Offset(FMath::FRandRange(-12.f, 12.f), FMath::FRandRange(-12.f, 12.f), FMath::FRandRange(-10.f, 20.f));
			const float Size = FMath::FRandRange(3.f, 7.f) * QL::UnitScale / 50.f;
			AQLEffectActor* Fx = SpawnEffect(World, FTransform(FRotator(FMath::FRandRange(0.f, 360.f), FMath::FRandRange(0.f, 360.f), 0.f),
				Pos + Offset * QL::UnitScale, FVector(Size)));
			if (!Fx)
			{
				return;
			}
			Fx->Mesh->SetStaticMesh(BasicMesh(TEXT("Cube")));
			Fx->Setup(EQLEffectStyle::Physics, FMath::FRandRange(3.f, 5.f), FLinearColor(0.5f, 0.02f, 0.02f), 0.f, 0.f);
			Fx->Mesh->SetCollisionObjectType(ECC_PhysicsBody);
			Fx->Mesh->SetCollisionResponseToAllChannels(ECR_Ignore);
			Fx->Mesh->SetCollisionResponseToChannel(ECC_WorldStatic, ECR_Block);
			Fx->Mesh->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
			Fx->Mesh->SetSimulatePhysics(true);
			const FVector Random(FMath::FRandRange(-250.f, 250.f), FMath::FRandRange(-250.f, 250.f), FMath::FRandRange(150.f, 450.f));
			Fx->Mesh->SetPhysicsLinearVelocity((Velocity + Random * QL::UnitScale));
			Fx->Mesh->SetPhysicsAngularVelocityInDegrees(FVector(FMath::FRandRange(-720.f, 720.f)));
		}
		Sound(World, EQLSound::Gib, Pos);
	}

	// ---------------------------------------------------------------------------------------------
	// Synthesized placeholder sounds (22050 Hz, mono, 16 bit)

	constexpr int32 SampleRate = 22050;

	TArray<uint8> Synthesize(EQLSound Type)
	{
		uint32 Seed = 0x12345u + static_cast<uint32>(Type) * 7919u;
		auto Noise = [&Seed]()
		{
			Seed ^= Seed << 13;
			Seed ^= Seed >> 17;
			Seed ^= Seed << 5;
			return static_cast<float>(Seed & 0xFFFF) / 32768.f - 1.f;
		};

		float Duration = 0.1f;
		switch (Type)
		{
		case EQLSound::FireMachinegun: Duration = 0.07f; break;
		case EQLSound::FireShotgun: Duration = 0.35f; break;
		case EQLSound::FireGrenade: Duration = 0.2f; break;
		case EQLSound::FireRocket: Duration = 0.35f; break;
		case EQLSound::FireLightning: Duration = 0.06f; break;
		case EQLSound::FireRailgun: Duration = 0.5f; break;
		case EQLSound::FirePlasma: Duration = 0.09f; break;
		case EQLSound::Explosion: Duration = 0.8f; break;
		case EQLSound::HitBeep: Duration = 0.06f; break;
		case EQLSound::NoAmmo: Duration = 0.03f; break;
		case EQLSound::Pain: Duration = 0.18f; break;
		case EQLSound::Death: Duration = 0.5f; break;
		case EQLSound::Gib: Duration = 0.3f; break;
		case EQLSound::Bounce: Duration = 0.05f; break;
		case EQLSound::Teleport: Duration = 0.3f; break;
		case EQLSound::JumpPad: Duration = 0.25f; break;
		case EQLSound::Pickup: Duration = 0.12f; break;
		case EQLSound::PowerupPickup: Duration = 0.6f; break;
		case EQLSound::ItemRespawn: Duration = 0.35f; break;
		default: Duration = 0.12f; break;
		}

		const int32 Count = static_cast<int32>(Duration * SampleRate);
		TArray<uint8> Bytes;
		Bytes.SetNumUninitialized(Count * 2);
		int16* Out = reinterpret_cast<int16*>(Bytes.GetData());
		float Low = 0.f;
		float Phase = 0.f;
		for (int32 I = 0; I < Count; ++I)
		{
			const float T = static_cast<float>(I) / SampleRate;
			const float U = T / Duration; // 0..1
			float S = 0.f;
			auto Tone = [&](float Freq) { Phase += Freq / SampleRate; return FMath::Sin(Phase * 2.f * PI); };
			auto LowPass = [&](float In, float K) { Low += (In - Low) * K; return Low; };
			switch (Type)
			{
			case EQLSound::FireGauntlet: S = (FMath::Frac(T * 150.f) * 2.f - 1.f) * 0.5f * (1.f - U); break;
			case EQLSound::FireMachinegun: S = (Noise() * 0.7f + Tone(110.f) * 0.5f) * FMath::Exp(-U * 6.f); break;
			case EQLSound::FireShotgun: S = (LowPass(Noise(), 0.3f) * 1.6f + Tone(70.f) * 0.5f) * FMath::Exp(-U * 5.f); break;
			case EQLSound::FireGrenade: S = (Tone(140.f - U * 60.f) * 0.8f + Noise() * 0.2f) * FMath::Exp(-U * 5.f); break;
			case EQLSound::FireRocket: S = (LowPass(Noise(), 0.15f) * 1.5f + Tone(90.f) * 0.3f) * FMath::Exp(-U * 3.f); break;
			case EQLSound::FireLightning: S = ((FMath::Frac(T * 95.f) < 0.5f ? 0.4f : -0.4f) + Noise() * 0.25f); break;
			case EQLSound::FireRailgun: S = (Tone(1800.f - U * 1500.f) * 0.6f + Noise() * 0.2f) * FMath::Exp(-U * 3.f); break;
			case EQLSound::FirePlasma: S = Tone(900.f - U * 300.f) * 0.5f * (1.f - U); break;
			case EQLSound::Explosion: S = (LowPass(Noise(), 0.08f) * 2.5f + Tone(55.f) * 0.5f) * FMath::Exp(-U * 4.f); break;
			case EQLSound::HitBeep: S = Tone(1050.f) * 0.45f * (1.f - U); break;
			case EQLSound::NoAmmo: S = Tone(2200.f) * 0.3f * (1.f - U); break;
			case EQLSound::Pain: S = (Tone(220.f - U * 80.f) * 0.5f + Noise() * 0.1f) * (1.f - U); break;
			case EQLSound::Death: S = (Tone(300.f - U * 220.f) * 0.5f + Noise() * 0.1f) * (1.f - U); break;
			case EQLSound::Gib: S = LowPass(Noise(), 0.12f) * 2.f * FMath::Exp(-U * 4.f); break;
			case EQLSound::Bounce: S = Tone(400.f) * 0.3f * (1.f - U); break;
			case EQLSound::Teleport: S = (Tone(300.f + U * 900.f) * 0.4f + Noise() * 0.1f) * (1.f - U); break;
			case EQLSound::JumpPad: S = Tone(200.f + U * 500.f) * 0.4f * (1.f - U); break;
			case EQLSound::Pickup: S = Tone(U < 0.5f ? 880.f : 1320.f) * 0.35f * (1.f - U); break;
			case EQLSound::PowerupPickup: S = (Tone(220.f + U * 440.f) * 0.4f + FMath::Sin(T * 2.f * PI * 330.f) * 0.2f) * (1.f - U); break;
			case EQLSound::ItemRespawn: S = (Tone(600.f - U * 300.f) * 0.25f + Noise() * 0.05f) * FMath::Sin(U * PI); break;
			default: break;
			}
			Out[I] = static_cast<int16>(FMath::Clamp(S, -1.f, 1.f) * 20000.f);
		}
		return Bytes;
	}

	// The Quake Live file of an event ("%d" = random variant First..Last).
	struct FQuakeSoundDef
	{
		const TCHAR* Pattern = nullptr;
		int32 First = 0;
		int32 Last = 0;
	};

	FQuakeSoundDef QuakeSoundFor(EQLSound Type)
	{
		switch (Type)
		{
		case EQLSound::FireGauntlet: return { TEXT("sound/weapons/melee/fstatck.ogg") };
		case EQLSound::FireMachinegun: return { TEXT("sound/weapons/machinegun/machgf%db.ogg"), 1, 4 };
		case EQLSound::FireShotgun: return { TEXT("sound/weapons/shotgun/sshotf1b.ogg") };
		case EQLSound::FireGrenade: return { TEXT("sound/weapons/grenade/grenlf1a.ogg") };
		case EQLSound::FireRocket: return { TEXT("sound/weapons/rocket/rocklf1a.ogg") };
		// the start of a burst (the combat component plays it once per burst); the hum is the firing loop
		case EQLSound::FireLightning: return { TEXT("sound/weapons/lightning/lg_fire.ogg") };
		case EQLSound::FireRailgun: return { TEXT("sound/weapons/railgun/railgf1a.ogg") };
		case EQLSound::FirePlasma: return { TEXT("sound/weapons/plasma/hyprbf1a.ogg") };
		case EQLSound::Explosion: return { TEXT("sound/weapons/rocket/rocklx1a.ogg") };
		case EQLSound::HitBeep: return { TEXT("sound/feedback/hit.wav") };
		case EQLSound::NoAmmo: return { TEXT("sound/weapons/noammo.ogg") };
		case EQLSound::Pain: return { TEXT("sound/player/sarge/pain100_1.wav") };
		case EQLSound::Death: return { TEXT("sound/player/sarge/death%d.wav"), 1, 3 };
		case EQLSound::Gib: return { TEXT("sound/misc/electrogib_0%d.ogg"), 1, 4 };
		case EQLSound::Bounce: return { TEXT("sound/weapons/grenade/hgrenb%da.ogg"), 1, 2 };
		case EQLSound::Teleport: return { TEXT("sound/world/telein.ogg") };
		case EQLSound::JumpPad: return { TEXT("sound/world/jumppad.ogg") };
		case EQLSound::Pickup: return { TEXT("sound/misc/w_pkup.wav") };
		case EQLSound::PowerupPickup: return { TEXT("sound/items/use_medkit.ogg") };
		case EQLSound::ItemRespawn: return { TEXT("sound/items/respawn1.ogg") };
		default: return {};
		}
	}

	bool PlayQuake(UWorld* World, EQLSound Type, const FVector& Pos, bool b2D)
	{
		const FQuakeSoundDef Def = QuakeSoundFor(Type);
		if (!Def.Pattern)
		{
			return false;
		}
		return QLSound::PlayRandom(World, Def.Pattern, Def.First, Def.Last, Pos, b2D);
	}

	void Sound(UWorld* World, EQLSound Type, const FVector& Pos, bool b2D, float Pitch)
	{
		if (!World || World->GetNetMode() == NM_DedicatedServer || !FApp::CanEverRenderAudio())
		{
			return;
		}
		// the Quake Live sound if the Quake files are there, otherwise the synthesized placeholder
		if (PlayQuake(World, Type, Pos, b2D))
		{
			return;
		}
		static TArray<TObjectPtr<UQLPcmSound>> Cache; // rooted
		static USoundAttenuation* Attenuation = nullptr;
		if (Cache.Num() == 0)
		{
			for (int32 I = 0; I < static_cast<int32>(EQLSound::Count); ++I)
			{
				Cache.Add(QLSound::MakePcmSound(Synthesize(static_cast<EQLSound>(I)), SampleRate));
			}
			Attenuation = NewObject<USoundAttenuation>(GetTransientPackage());
			Attenuation->AddToRoot();
			Attenuation->Attenuation.bAttenuate = true;
			Attenuation->Attenuation.bSpatialize = true;
			Attenuation->Attenuation.AttenuationShapeExtents = FVector(150.f * QL::UnitScale, 0.f, 0.f);
			Attenuation->Attenuation.FalloffDistance = 3000.f * QL::UnitScale;
		}
		QLSound::PlaySound(World, Cache[static_cast<int32>(Type)], Pos, b2D, b2D ? 0.6f : 1.f, Pitch, Attenuation);
	}

	void PickupSound(UWorld* World, QMove::ItemId Item, const FVector& Pos, bool b2D)
	{
		using QMove::ItemId;
		const TCHAR* Path = nullptr;
		const TCHAR* Voice = nullptr;
		switch (Item)
		{
		case ItemId::HealthSmall: Path = TEXT("sound/items/s_health.wav"); break;
		case ItemId::HealthMedium: Path = TEXT("sound/items/n_health.wav"); break;
		case ItemId::HealthLarge: Path = TEXT("sound/items/l_health.wav"); break;
		case ItemId::HealthMega: Path = TEXT("sound/items/m_health.wav"); break;
		case ItemId::ArmorShard: Path = TEXT("sound/misc/ar1_pkup.wav"); break;
		case ItemId::ArmorGreen:
		case ItemId::ArmorYellow:
		case ItemId::ArmorRed: Path = TEXT("sound/misc/ar2_pkup.wav"); break;
		case ItemId::Quad: Path = TEXT("sound/items/damage.ogg"); Voice = TEXT("sound/vo/quad_damage.ogg"); break;
		case ItemId::BattleSuit: Path = TEXT("sound/items/protect.wav"); Voice = TEXT("sound/vo/battlesuit.ogg"); break;
		case ItemId::Haste: Voice = TEXT("sound/vo/haste.ogg"); break;
		case ItemId::Regeneration: Path = TEXT("sound/items/regen.ogg"); Voice = TEXT("sound/vo/regeneration.ogg"); break;
		case ItemId::Invisibility: Voice = TEXT("sound/vo/invisibility.ogg"); break;
		case ItemId::Flight: Path = TEXT("sound/items/flight.ogg"); break;
		case ItemId::Teleporter:
		case ItemId::Medkit: Path = TEXT("sound/items/holdable.wav"); break;
		default:
			Path = QMove::GetItemDef(Item).Category == QMove::ItemCategory::Ammo ? TEXT("sound/misc/am_pkup.wav") : TEXT("sound/misc/w_pkup.wav");
			break;
		}
		bool bPlayed = Path && QLSound::Play(World, Path, Pos, b2D);
		if (Voice)
		{
			bPlayed |= QLSound::Play(World, Voice, Pos, true);
		}
		if (!bPlayed)
		{
			const bool bBig = QMove::GetItemDef(Item).Category == QMove::ItemCategory::Powerup || Item == ItemId::HealthMega || Item == ItemId::ArmorRed;
			Sound(World, bBig ? EQLSound::PowerupPickup : EQLSound::Pickup, Pos, b2D);
		}
	}

	bool PlayerSound(UWorld* World, const FString& Model, const TCHAR* Name, const FVector& Pos, bool b2D)
	{
		if (!Model.IsEmpty() && Model != TEXT("sarge") && QLSound::Play(World, FString::Printf(TEXT("sound/player/%s/%s.wav"), *Model, Name), Pos, b2D))
		{
			return true;
		}
		return QLSound::Play(World, FString::Printf(TEXT("sound/player/sarge/%s.wav"), Name), Pos, b2D);
	}

	void PainSound(UWorld* World, uint8 Level, const FVector& Pos, const FString& Model)
	{
		// Level 0 = health above 75 %, 3 = below 25 % (the pain100 / 75 / 50 / 25 files of the model)
		static const TCHAR* const Files[4] = { TEXT("pain100_1"), TEXT("pain75_1"), TEXT("pain50_1"), TEXT("pain25_1") };
		if (!PlayerSound(World, Model, Files[FMath::Min<uint8>(Level, 3)], Pos, false))
		{
			Sound(World, EQLSound::Pain, Pos, false, 1.f + 0.12f * FMath::Min<uint8>(Level, 3));
		}
	}

	void HitSound(UWorld* World, int32 Damage, const FVector& Pos)
	{
		// cg_hitBeep: 0 off, 1 one pitch, 2 descending (lower for big hits), 3 ascending
		const int32 Style = QLCvars::HitBeep();
		if (Style == 0)
		{
			return;
		}
		const int32 Descending = Damage >= 75 ? 0 : (Damage >= 50 ? 1 : (Damage >= 25 ? 2 : 3));
		const int32 Index = Style == 1 ? 1 : (Style == 2 ? Descending : 3 - Descending);
		if (!QLSound::Play(World, FString::Printf(TEXT("sound/feedback/hit%d.ogg"), Index), Pos, true))
		{
			Sound(World, EQLSound::HitBeep, Pos, true);
		}
	}

	void KillBeep(UWorld* World, const FVector& Pos)
	{
		// cg_killBeep: 0 off, 1-6 Ting, Tink, Dramatic, Voosh, Drum, Bang, 7 Ding, 8 ChaChing (s_killBeepVolume)
		const int32 Beep = QLCvars::KillBeep();
		if (Beep == 0)
		{
			return;
		}
		const FString Path = Beep <= 6 ? FString::Printf(TEXT("sound/feedback/impact%d.ogg"), Beep)
			: (Beep == 7 ? FString(TEXT("sound/feedback/hit.wav")) : FString(TEXT("sound/misc/chaching.ogg")));
		QLSound::Play(World, Path, Pos, true, QLCvars::KillBeepVolume());
	}

	void MoveSound(UWorld* World, QMove::MoveEvent Event, uint32 Surface, const FVector& Pos, bool b2D, const FString& Model, const FString& Footsteps)
	{
		using QMove::MoveEvent;
		switch (Event)
		{
		case MoveEvent::Footstep:
		{
			if (Surface & QMove::Surface::NoSteps)
			{
				return;
			}
			// metal and energy floors sound the same for everyone; otherwise the model's own steps (boot, flesh, mech, energy)
			const TCHAR* Pattern = (Surface & QMove::Surface::MetalSteps) ? TEXT("sound/player/footsteps/clank%d.ogg")
				: (Surface & QMove::Surface::EnergySteps) ? TEXT("sound/player/footsteps/energy%d.ogg") : nullptr;
			if (!Pattern && (Footsteps == TEXT("boot") || Footsteps == TEXT("flesh") || Footsteps == TEXT("mech") || Footsteps == TEXT("energy")))
			{
				const FString Own = FString::Printf(TEXT("sound/player/footsteps/%s%%d.ogg"), *Footsteps);
				if (QLSound::PlayRandom(World, *Own, 1, 4, Pos, b2D, 0.6f))
				{
					break;
				}
			}
			QLSound::PlayRandom(World, Pattern ? Pattern : TEXT("sound/player/footsteps/step%d.ogg"), 1, 4, Pos, b2D, 0.6f);
			break;
		}
		case MoveEvent::FootSplash: QLSound::PlayRandom(World, TEXT("sound/player/footsteps/splash%d.ogg"), 1, 4, Pos, b2D, 0.6f); break;
		case MoveEvent::Jump: PlayerSound(World, Model, TEXT("jump1"), Pos, b2D); break;
		case MoveEvent::FallShort: QLSound::Play(World, TEXT("sound/player/land1.ogg"), Pos, b2D); break;
		case MoveEvent::FallMedium:
		case MoveEvent::FallFar: PlayerSound(World, Model, TEXT("fall1"), Pos, b2D); break;
		case MoveEvent::WaterEnter: QLSound::Play(World, TEXT("sound/player/watr_in.ogg"), Pos, b2D); break;
		case MoveEvent::WaterLeave: QLSound::Play(World, TEXT("sound/player/watr_out.ogg"), Pos, b2D); break;
		case MoveEvent::WaterUnder: QLSound::Play(World, TEXT("sound/player/watr_un.ogg"), Pos, b2D); break;
		case MoveEvent::ChangeWeapon: QLSound::Play(World, TEXT("sound/weapons/change.ogg"), Pos, b2D); break;
		case MoveEvent::UseNothing: QLSound::Play(World, TEXT("sound/items/use_nothing.ogg"), Pos, b2D); break;
		default: break;
		}
	}
}
