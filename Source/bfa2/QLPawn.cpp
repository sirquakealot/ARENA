#include "QLPawn.h"

#include "QLMenuGameMode.h"

#include "Camera/CameraComponent.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Components/BoxComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "EngineUtils.h"
#include "Engine/GameViewportClient.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Net/UnrealNetwork.h"
#include "QLCombatComponent.h"
#include "QLMeshComponent.h"
#include "QLCore.h"
#include "QLMd3.h"
#include "QLCvars.h"
#include "TimerManager.h"
#include "QLPortal.h"
#include "QLSimModels.h"

// cg_gunNoClip: the own gun at a quarter of its distance to the eye and a quarter of its size - the same picture
// (every point stays on its line of sight), but it never reaches into a wall (UE's first person rendering made the
// Quake materials fade, so it is done here); the near clip plane is 1 cm for it (DefaultEngine.ini)
static constexpr double GunNoClipScale = 0.25;
static double GunScale() { return QLCvars::GunNoClip() ? GunNoClipScale : 1.0; }

#include "QLQuakeAssets.h"
#include "QLMd3.h"
#include "QLHDTextures.h"
#include "KismetProceduralMeshLibrary.h"
#include "QLMeshComponent.h"

// r_ue5Graphics: the gun's plain layers lit by the light grid get the lit material made from their texture - metal
// with relief and highlights, lit for real by the muzzle flash and explosions (not with the see-through cg_drawGun 3)
static void UE5Gun(UQLMeshComponent* Mesh, const TArray<FQ3Layer>& Layers, const TArray<FQLMd3Section>& Sections, UObject* Outer, float Brightness)
{
	if (!Mesh || QLCvars::UE5Graphics() <= 0 || QLCvars::DrawGunMode() == 3)
	{
		return;
	}
	// r_realism: polished metal that mirrors the room around it (reflection captures, screen reflections, Lumen)
	const bool bRealism = QLCvars::Realism();
	for (int32 I = 0; I < Sections.Num() && I < Layers.Num(); ++I)
	{
		const FQ3Layer& Layer = Layers[I];
		if (!Sections[I].bLit || Sections[I].Lift != 0.f || Layer.Image.IsEmpty() || Layer.Image.StartsWith(TEXT("$")) || Layer.Blend != EQ3Blend::Opaque
			|| Layer.bEnvironment || !Layer.Scroll.IsNearlyZero() || Layer.Rotate != 0.f || Layer.AnimFrames.Num() > 0)
		{
			continue;
		}
		const FQLHDEntry* Entry = FQLHDTextures::Get().GeneratedImage(Layer.Image, bRealism ? 0.9f : 0.7f);
		UMaterialInstanceDynamic* Material = Entry ? FQLHDTextures::Get().MakeMaterial(Outer, *Entry, nullptr, Brightness) : nullptr;
		if (!Material)
		{
			continue;
		}
		Material->SetScalarParameterValue(TEXT("SpecStrength"), 3.f * QLCvars::UE5Specular());
		if (bRealism)
		{
			// a mirror: smooth, the texture's own color as the metal's reflection color, less light and gloss painted on
			// (the sun and the lamps give real highlights), fine scratches in the finish
			Material->SetScalarParameterValue(TEXT("SpecStrength"), 1.2f * QLCvars::UE5Specular());
			Material->SetScalarParameterValue(TEXT("RoughScale"), 0.25f);
			Material->SetScalarParameterValue(TEXT("HDDiffuse"), 1.f);
			Material->SetScalarParameterValue(TEXT("Brightness"), Brightness * 0.6f);
			Material->SetTextureParameterValue(TEXT("DetailTex"), FQLHDTextures::Get().DetailNormal());
			Material->SetScalarParameterValue(TEXT("DetailStrength"), 0.12f);
		}
		// tangents for the normal map (the model sections are made without)
		if (FProcMeshSection* Section = Mesh->GetProcMeshSection(Sections[I].Section))
		{
			TArray<FVector> Positions;
			TArray<FVector2D> UV;
			TArray<int32> Indices;
			for (const FProcMeshVertex& Vertex : Section->ProcVertexBuffer)
			{
				Positions.Add(Vertex.Position);
				UV.Add(Vertex.UV0);
			}
			for (const uint32 Index : Section->ProcIndexBuffer)
			{
				Indices.Add(static_cast<int32>(Index));
			}
			TArray<FVector> TangentNormals;
			TArray<FProcMeshTangent> Tangents;
			UKismetProceduralMeshLibrary::CalculateTangentsForMesh(Positions, Indices, UV, TangentNormals, Tangents);
			FProcMeshSection Copy = *Section;
			for (int32 V = 0; V < Tangents.Num() && V < Copy.ProcVertexBuffer.Num(); ++V)
			{
				Copy.ProcVertexBuffer[V].Tangent = Tangents[V];
			}
			Mesh->SetProcMeshSection(Sections[I].Section, Copy);
		}
		Mesh->SetMaterial(Sections[I].Section, Material);
	}
}

static constexpr double SimGunScale = 0.36; // GRIDFALL's gun in first person (cg_pixelWeapons)
#include "QLQuakeFS.h"
#include "QLCorpse.h"
#include "QLEffects.h"
#include "QLBspMap.h"
#include "QLLightGrid.h"
#include "QLMovementComponent.h"
#include "QLQuakeAssets.h"
#include "QLHDTextures.h"
#include "KismetProceduralMeshLibrary.h"
#include "QLQuakeFx.h"
#include "QLPlayerController.h"
#include "QLPlayerModel.h"
#include "QLPlayerState.h"
#include "QLQuakeSounds.h"
#include "QLShotTrace.h"
#include "Components/AudioComponent.h"
#include "UObject/ConstructorHelpers.h"

AQLPawn::AQLPawn()
{
	PrimaryActorTick.bCanEverTick = false;
	bUseControllerRotationPitch = false;
	bUseControllerRotationYaw = false;
	bUseControllerRotationRoll = false;
	SpawnCollisionHandlingMethod = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

	// Networking: our own movement replication (section 9), 128 updates per second, small arenas
	bReplicates = true;
	SetReplicatingMovement(false);
	bAlwaysRelevant = true;
	SetNetUpdateFrequency(128.f);
	SetMinNetUpdateFrequency(128.f);
	NetPriority = 3.f;

	// The box never rotates. Other players' movement traces and (later) hitscan hit it; no headshots.
	PlayerBox = CreateDefaultSubobject<UBoxComponent>(TEXT("PlayerBox"));
	PlayerBox->SetBoxExtent(QL::BoxHalfExtentUE(QMove::Box::MaxsZStanding));
	PlayerBox->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	PlayerBox->SetCollisionObjectType(ECC_Pawn);
	PlayerBox->SetCollisionResponseToAllChannels(ECR_Ignore);
	PlayerBox->SetCollisionResponseToChannel(QL::PlayerMoveChannel, ECR_Block);
	PlayerBox->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	PlayerBox->SetGenerateOverlapEvents(false);
	PlayerBox->SetCanEverAffectNavigation(false);
	PlayerBox->SetShouldUpdatePhysicsVolume(false);
	RootComponent = PlayerBox;

	Movement = CreateDefaultSubobject<UQLMovementComponent>(TEXT("QLMovement"));
	Movement->SetUpdatedComponent(PlayerBox);

	Combat = CreateDefaultSubobject<UQLCombatComponent>(TEXT("QLCombat"));

	// Camera: placed and rotated directly every rendered frame — no spring arm, no lag, no smoothing.
	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(PlayerBox);
	Camera->SetUsingAbsoluteLocation(true);
	Camera->SetUsingAbsoluteRotation(true);
	Camera->bUsePawnControlRotation = false;
	Camera->bConstrainAspectRatio = false;
	Camera->bOverrideAspectRatioAxisConstraint = true;
	Camera->SetAspectRatioAxisConstraint(EAspectRatioAxisConstraint::AspectRatio_MaintainXFOV);
	Camera->SetFieldOfView(100.f);

	PlayerModel = CreateDefaultSubobject<UQLPlayerModelComponent>(TEXT("PlayerModel"));
	PlayerModel->SetupAttachment(PlayerBox);
	PlayerModel->SetHiddenForOwner(true);

	Body = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Body"));
	Body->SetupAttachment(PlayerBox);
	Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Body->SetOwnerNoSee(true);
	Body->SetUsingAbsoluteRotation(true);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeMesh(TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (CubeMesh.Succeeded())
	{
		Body->SetStaticMesh(CubeMesh.Object);
	}

	// first-person weapon: only the owner sees it, no shadow, moves rigidly with the camera (no sway)
	ViewModel = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ViewModel"));
	ViewModel->SetupAttachment(Camera);
	ViewModel->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	ViewModel->SetOnlyOwnerSee(true);
	ViewModel->SetCastShadow(false);
	ViewModel->SetVisibility(false);
	if (CubeMesh.Succeeded())
	{
		ViewModel->SetStaticMesh(CubeMesh.Object);
	}

	PowerupGlow = CreateDefaultSubobject<UPointLightComponent>(TEXT("PowerupGlow"));
	PowerupGlow->SetupAttachment(Body);
	PowerupGlow->SetUsingAbsoluteScale(true);
	PowerupGlow->SetCastShadows(false);
	PowerupGlow->SetIntensity(0.f);
	PowerupGlow->SetVisibility(false);
	PowerupGlow->SetAttenuationRadius(static_cast<float>(120.0 * QL::UnitScale));

	ApplyCameraPostProcess();
}

bool AQLPawn::GetBodyView(FVector& OutCenter, float& OutYaw) const
{
	OutCenter = Body->GetComponentLocation();
	OutYaw = Body->GetComponentRotation().Yaw;
	const bool bOwnEyes = (IsLocallyControlled() && !bThirdPerson) || bHiddenForLocalView;
	return !bOwnEyes && !(Combat && Combat->IsGibbed());
}

void AQLPawn::UpdatePowerupVisuals(uint32 Powerups)
{
	bInvisible = (Powerups & QMove::Powerup::Invisibility) != 0;
	if (PlayerModel)
	{
		PlayerModel->SetPowerups(Powerups); // the shells (Quake Live's powerup shaders)
	}
	if (Powerups == ShownPowerups)
	{
		return;
	}
	ShownPowerups = Powerups;
	FLinearColor Color = FLinearColor::Black;
	if (Powerups & QMove::Powerup::Quad) { Color = FLinearColor(0.2f, 0.4f, 1.f); }
	else if (Powerups & QMove::Powerup::BattleSuit) { Color = FLinearColor(1.f, 0.8f, 0.2f); }
	else if (Powerups & QMove::Powerup::Regeneration) { Color = FLinearColor(1.f, 0.15f, 0.15f); }
	else if (Powerups & QMove::Powerup::Haste) { Color = FLinearColor(1.f, 0.6f, 0.1f); }
	else if (Powerups & QMove::Powerup::Flight) { Color = FLinearColor(0.7f, 0.3f, 1.f); }
	const bool bGlow = Color != FLinearColor::Black && !bInvisible && QLCvars::DynamicLight();
	PowerupGlow->SetLightColor(Color);
	PowerupGlow->SetIntensity(bGlow ? 8000.f : 0.f);
	PowerupGlow->SetVisibility(bGlow);
}

void AQLPawn::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AQLPawn, DummyId);
	DOREPLIFETIME(AQLPawn, TauntSeq);
	DOREPLIFETIME(AQLPawn, DummyTeam);
}

void AQLPawn::MakeDummy(int32 InDummyId, const FVector& Home, float Yaw)
{
	DummyId = InDummyId;
	DummyHome = Home;
	DummyYaw = Yaw;
}

EQLTeam AQLPawn::GetTeam() const
{
	if (const AQLPlayerState* State = GetPlayerState<AQLPlayerState>())
	{
		return State->Team;
	}
	return static_cast<EQLTeam>(DummyTeam);
}

void AQLPawn::SetDummyTeam(EQLTeam Team)
{
	DummyTeam = static_cast<uint8>(Team);
}

bool AQLPawn::IsTeammate(const AQLPawn* Other) const
{
	return Other && GetTeam() != EQLTeam::None && GetTeam() == Other->GetTeam();
}

FString AQLPawn::GetDisplayName() const
{
	if (DummyId != 0)
	{
		return FString::Printf(TEXT("Dummy %d"), DummyId - 1000);
	}
	const APlayerState* State = GetPlayerState();
	return State ? State->GetPlayerName() : FString(TEXT("Player"));
}

void AQLPawn::BeginPlay()
{
	Super::BeginPlay();
	SpawnAt(GetActorLocation(), GetActorRotation().Yaw);
	const QMove::PlayerMoveState& S = Movement->GetMoveState();
	UE_LOG(LogQL, Display, TEXT("Player %d spawned at origin (%.2f %.2f %.2f) yaw %.0f, tick %.0f Hz, preset %s"), GetEntityId(),
		S.Origin.X, S.Origin.Y, S.Origin.Z, S.ViewYaw, QL::TickRate, ANSI_TO_TCHAR(QMove::PresetName(QLCvars::GetPreset())));
}

void AQLPawn::SpawnAt(const FVector& BoxCenter, float Yaw)
{
	SetActorRotation(FRotator::ZeroRotator);
	Movement->Spawn(BoxCenter, Yaw);
	// the spawn point fires its target at the new player (respawn freebies: target_give), like Quake III
	if (HasAuthority() && !IsDummy() && GetWorld())
	{
		for (TActorIterator<AQLMapBase> It(GetWorld()); It; ++It)
		{
			It->OnPlayerSpawned(this, BoxCenter);
		}
	}
}

int32 AQLPawn::GetEntityId() const
{
	if (DummyId != 0)
	{
		return DummyId;
	}
	const APlayerState* State = GetPlayerState();
	return State ? State->GetPlayerId() + 1 : 1;
}

bool AQLPawn::IsLocallyControlled() const
{
	const APlayerController* Player = Cast<APlayerController>(GetController());
	return Player && Player->IsLocalController();
}

FRotator AQLPawn::GetViewRotation() const
{
	return Movement ? Movement->GetViewRotation() : Super::GetViewRotation();
}

UPawnMovementComponent* AQLPawn::GetMovementComponent() const
{
	return Movement;
}

void AQLPawn::ApplyCameraPostProcess()
{
	// No post effects that delay or smear the image (section 8 / 25). Fixed exposure.
	FPostProcessSettings& PP = Camera->PostProcessSettings;
	PP.bOverride_MotionBlurAmount = true;
	PP.MotionBlurAmount = 0.f;
	PP.bOverride_VignetteIntensity = true;
	PP.VignetteIntensity = 0.f;
	PP.bOverride_SceneFringeIntensity = true;
	PP.SceneFringeIntensity = 0.f;
	PP.bOverride_LensFlareIntensity = true;
	PP.LensFlareIntensity = 0.f;
	PP.bOverride_AutoExposureBias = true;
	PP.AutoExposureBias = 0.f;
	PP.bOverride_AutoExposureMinBrightness = true;
	PP.bOverride_AutoExposureMaxBrightness = true;
	AppliedExposure = QLCvars::Exposure();
	PP.AutoExposureMinBrightness = AppliedExposure;
	PP.AutoExposureMaxBrightness = AppliedExposure;
	// r_realism (own): the eye adapts (dark halls, glowing lava, looking into the sun) and UE's filmic tone curve;
	// r_exposure moves it. The standard look keeps its tone (set by the map, no curve) and the fixed exposure.
	const bool bRealism = QLCvars::Realism();
	PP.bOverride_ToneCurveAmount = bRealism;
	PP.ToneCurveAmount = 1.f;
	PP.bOverride_AutoExposureMethod = bRealism;
	PP.AutoExposureMethod = AEM_Histogram;
	PP.bOverride_AutoExposureSpeedUp = true;
	PP.bOverride_AutoExposureSpeedDown = true;
	PP.AutoExposureSpeedUp = 3.f;
	PP.AutoExposureSpeedDown = 1.5f;
	if (bRealism)
	{
		// a range around r_exposure (EV): dark halls brighten up to 2.5 stops (like a camera's auto exposure), bright
		// sun darkens up to 2; wide open, a dark hall turned grey and a lamp white
		PP.AutoExposureMinBrightness = AppliedExposure - 2.5f;
		PP.AutoExposureMaxBrightness = AppliedExposure + 2.f;
		PP.AutoExposureSpeedUp = 2.5f;
		PP.AutoExposureSpeedDown = 1.2f;
	}
	// the optional nicer picture (r_quality, r_bloom, r_saturation, r_contrast) and Quake Live's renderer settings
	// (r_bloom*, r_scene*, cg_vignette); r_enablePostProcess 0 switches all of it off, r_enableColorCorrect 0 the colors
	AppliedLook = CurrentLook();
	const bool bPost = QLCvars::PostProcess();
	const bool bColor = bPost && QLCvars::ColorCorrect();
	const FQLBloom Bloom = QLCvars::Bloom();
	AppliedBloom = QLCvars::BloomIntensity();
	AppliedSaturation = QLCvars::Saturation();
	AppliedContrast = QLCvars::Contrast();
	const bool bBloom = bPost && AppliedBloom > 0.f;
	PP.bOverride_BloomIntensity = true;
	PP.BloomIntensity = bBloom ? AppliedBloom * (1.f + 0.35f * (Bloom.Passes - 1)) : 0.f;
	PP.bOverride_BloomThreshold = true;
	// Quake Live's default 0.25 = UE's default glow; higher only lets brighter light glow
	PP.BloomThreshold = FMath::Max(-1.f, (Bloom.Threshold - 0.25f) * 4.f);
	PP.bOverride_BloomSizeScale = true;
	PP.BloomSizeScale = 4.f * Bloom.Size * (1.f + 0.25f * (Bloom.Passes - 1));
	const float Saturation = bColor ? AppliedSaturation * QLCvars::SceneSaturation() * (bBloom ? Bloom.SceneSaturation : 1.f) : 1.f;
	const float Contrast = bColor ? AppliedContrast : 1.f;
	const float Gain = bColor ? QLCvars::SceneIntensity() * (bBloom ? Bloom.SceneIntensity : 1.f) : 1.f;
	PP.bOverride_ColorSaturation = true;
	PP.ColorSaturation = FVector4(Saturation, Saturation, Saturation, 1.f);
	PP.bOverride_ColorContrast = true;
	PP.ColorContrast = FVector4(Contrast, Contrast, Contrast, 1.f);
	PP.bOverride_ColorGain = true;
	PP.ColorGain = FVector4(Gain, Gain, Gain, 1.f);
	PP.VignetteIntensity = bPost && QLCvars::Vignette() ? 0.45f : 0.f;

	// r_realism: the bodycam - lens (bulge, color fringes, dark corners, flares), film grain, motion blur like a 30 fps
	// camera, depth of field (its focus follows the crosshair every frame: UpdateRealismCamera)
	const float Lens = bRealism ? QLCvars::RealismLens() : 0.f;
	const float Grain = bRealism ? QLCvars::RealismGrain() : 0.f;
	const float Blur = bRealism ? QLCvars::RealismMotionBlur() : 0.f;
	PP.SceneFringeIntensity = Lens * 2.f;
	PP.bOverride_ChromaticAberrationStartOffset = true;
	PP.ChromaticAberrationStartOffset = 0.3f;
	PP.LensFlareIntensity = Lens * 0.6f;
	if (bRealism)
	{
		PP.VignetteIntensity = FMath::Max(PP.VignetteIntensity, 0.2f + Lens * 0.5f);
		PP.BloomIntensity = FMath::Max(PP.BloomIntensity, 0.7f);
	}
	PP.bOverride_FilmGrainIntensity = true;
	PP.FilmGrainIntensity = Grain * 0.4f;
	PP.MotionBlurAmount = Blur * 0.6f;
	PP.bOverride_MotionBlurMax = true;
	PP.MotionBlurMax = 2.f + Blur * 4.f;
	PP.bOverride_MotionBlurTargetFPS = true;
	PP.MotionBlurTargetFPS = 30;
	PP.bOverride_DepthOfFieldFocalDistance = true;
	PP.DepthOfFieldFocalDistance = 0.f; // 0 = no depth of field
	PP.bOverride_DepthOfFieldFstop = true;
	PP.DepthOfFieldFstop = 2.f;
	PP.bOverride_DepthOfFieldSensorWidth = true;
	PP.DepthOfFieldSensorWidth = 36.f; // full frame: a visible blur even with a game's wide field of view
	FocusDistance = 0.f;
	if (LensMaterial)
	{
		PP.WeightedBlendables.Array.RemoveAll([this](const FWeightedBlendable& Blendable) { return Blendable.Object == LensMaterial; });
	}
	if (Lens > 0.f)
	{
		if (!LensMaterial)
		{
			if (UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/QL/M_QLLens.M_QLLens")))
			{
				LensMaterial = UMaterialInstanceDynamic::Create(Base, this);
			}
		}
		if (LensMaterial)
		{
			LensMaterial->SetScalarParameterValue(TEXT("Strength"), Lens);
			PP.WeightedBlendables.Array.Add(FWeightedBlendable(1.f, LensMaterial));
		}
	}
	Camera->PostProcessBlendWeight = 1.f;
}

static void ApplyRealismEngineSettings()
{
	// the engine switches the realism camera needs (the project keeps motion blur off; no foreground blur keeps the own
	// gun sharp under the depth of field); set only when they change
	static int32 Applied = -1;
	const bool bRealism = QLCvars::Realism();
	const int32 Wanted = (bRealism ? 1 : 0) | (bRealism && QLCvars::RealismMotionBlur() > 0.f ? 2 : 0);
	if (Wanted == Applied)
	{
		return;
	}
	Applied = Wanted;
	auto SetEngine = [](const TCHAR* Name, const TCHAR* Value)
	{
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			Var->Set(Value, ECVF_SetByCode);
		}
	};
	SetEngine(TEXT("r.MotionBlurQuality"), (Wanted & 2) ? TEXT("4") : TEXT("0"));
	// no blur in front of the focus: the own gun stays sharp (even 0.4 % of the screen made it soft)
	SetEngine(TEXT("r.DOF.Kernel.MaxForegroundRadius"), bRealism ? TEXT("0") : TEXT("0.025"));
}

void AQLPawn::UpdateRealismCamera(FVector& InOutEye, FRotator& InOutView, const QMove::PlayerMoveState& V)
{
	FPostProcessSettings& PP = Camera->PostProcessSettings;
	const double Now = FPlatformTime::Seconds();
	const float Dt = static_cast<float>(FMath::Clamp(Now - LastFocusSeconds, 0.0, 0.1));
	LastFocusSeconds = Now;
	// depth of field: sharp where the crosshair points (Quake's own trace through the map), the focus glides there like
	// a camera's autofocus
	if (QLCvars::RealismDOF())
	{
		FQLShotTraceProvider Shot(GetWorld());
		QMove::TraceResult Aim;
		const QMove::Vec3 EyeQ = QL::ToQuake(ViewEye);
		Shot.Trace(Aim, EyeQ, EyeQ + QL::ToQuakeDir(ViewRot.Vector()) * 8192.f, QMove::Vec3(), QMove::Vec3());
		const float Target = static_cast<float>(FMath::Clamp(FVector::Dist(ViewEye, QL::ToUE(Aim.EndPos)), 60.0 * QL::UnitScale, 8192.0 * QL::UnitScale));
		FocusDistance = FocusDistance <= 0.f ? Target : FMath::FInterpTo(FocusDistance, Target, Dt, 6.f);
		PP.DepthOfFieldFocalDistance = FocusDistance;
	}
	else
	{
		PP.DepthOfFieldFocalDistance = 0.f;
	}
	// the body camera: breathing sway, a bounce and a little roll with the steps, a dip on landing. Only the picture:
	// rolling around the view axis keeps the crosshair on the aim point, the eye moves at most a few units
	const float Shake = QLCvars::RealismShake();
	if (Shake <= 0.f || bThirdPerson)
	{
		return;
	}
	const float T = static_cast<float>(FMath::Fmod(Now, 10000.0));
	const FRotationMatrix Axes(InOutView);
	const FVector Sway = Axes.GetScaledAxis(EAxis::Y) * FMath::PerlinNoise1D(T * 0.35f) * 0.8f
		+ Axes.GetScaledAxis(EAxis::Z) * FMath::PerlinNoise1D(T * 0.29f + 17.f) * 0.6f;
	const float Step = FMath::Abs(static_cast<float>(FMath::Sin(BobPhase))) * BobAmount;
	// landing: the faster the fall, the deeper the dip (springs back)
	const bool bOnGround = V.OnGround();
	if (bOnGround && LastFallSpeed < -300.f)
	{
		LandJolt = FMath::Min(LandJolt + FMath::Clamp((-LastFallSpeed - 300.f) / 120.f, 0.f, 6.f), 8.f);
	}
	LastFallSpeed = bOnGround ? 0.f : V.Velocity.Z;
	LandJolt = FMath::FInterpTo(LandJolt, 0.f, Dt, 7.f);
	InOutEye += (Sway + FVector(0.0, 0.0, -Step * 1.2f - LandJolt)) * (Shake * QL::UnitScale);
	InOutView.Roll += (static_cast<float>(FMath::Sin(BobPhase)) * BobAmount * 0.7f + FMath::PerlinNoise1D(T * 0.23f + 41.f) * 0.5f) * Shake;
}

TArray<float> AQLPawn::CurrentLook()
{
	const FQLBloom B = QLCvars::Bloom();
	return { QLCvars::Exposure(), QLCvars::BloomIntensity(), QLCvars::Saturation(), QLCvars::Contrast(), QLCvars::PostProcess() ? 1.f : 0.f,
		QLCvars::ColorCorrect() ? 1.f : 0.f, B.Threshold, B.Size, static_cast<float>(B.Passes), B.Saturation, B.SceneIntensity, B.SceneSaturation,
		QLCvars::SceneIntensity(), QLCvars::SceneSaturation(), QLCvars::Vignette() ? 1.f : 0.f,
		QLCvars::Realism() ? 1.f : 0.f, QLCvars::RealismLens(), QLCvars::RealismGrain(), QLCvars::RealismMotionBlur(), QLCvars::RealismDOF() ? 1.f : 0.f };
}

void AQLPawn::UpdateFirstPersonView(const FVector& EyeLocation, const FRotator& ViewRotation, bool bAllowThirdPerson)
{
	ViewEye = EyeLocation;
	ViewRot = ViewRotation;
	const bool bThird = bAllowThirdPerson && QLCvars::ThirdPerson();
	if (bThird != bThirdPerson)
	{
		bThirdPerson = bThird;
		// third person: the own model (or box) with its weapon is seen, the first-person gun is not (UpdateViewModel)
		PlayerModel->SetHiddenForOwner(!bThirdPerson);
		Body->SetOwnerNoSee(!bThirdPerson);
	}
	const QMove::PlayerMoveState& V = Movement->GetViewState();
	// cg_drawOwnLegs: looking down in first person shows the own legs (not while dead: the body falls); only up to
	// the top speed running forward (g_speed 320, with haste x1.3): one unit faster (strafe jumps, 700+) they are
	// hidden, there the leaning legs came up in front of the face (user 23.11.)
	const float LegsMaxSpeed = Movement->GetSettings().Speed * ((V.Powerups & QMove::Powerup::Haste) ? Movement->GetSettings().HasteFactor : 1.f);
	PlayerModel->SetOwnLegs(!bThirdPerson && IsLocallyControlled() && QLCvars::DrawOwnLegs() && !(Combat && Combat->IsDead())
		&& QMove::Length2D(V.Velocity) < LegsMaxSpeed + 1.f);
	// the running bob: one cycle per 640 ms on the ground (two steps), as strong as the ground speed (320 = 1)
	{
		const double Now = FPlatformTime::Seconds();
		const float Dt = static_cast<float>(FMath::Clamp(Now - LastBobSeconds, 0.0, 0.1));
		LastBobSeconds = Now;
		const float GroundSpeed = V.OnGround() && V.Type == QMove::PmType::Normal ? QMove::Length2D(V.Velocity) : 0.f;
		BobAmount = FMath::FInterpTo(BobAmount, FMath::Min(GroundSpeed / 320.f, 1.5f), Dt, 8.f);
		if (GroundSpeed > 10.f)
		{
			BobPhase = FMath::Fmod(BobPhase + Dt / 0.64 * 2.0 * UE_DOUBLE_PI, 2.0 * UE_DOUBLE_PI);
		}
		const float Sin = static_cast<float>(FMath::Sin(BobPhase));
		const float Half = static_cast<float>(FMath::Abs(FMath::Sin(BobPhase)));
		// the gun (cg_bob, Quake Live 0.5 = medium): sideways with the steps, down on each step, a little roll
		const float Gun = QLCvars::Bob() * 2.f * BobAmount;
		GunBobOffset = FVector(0.0, Sin * 0.9f * Gun, -Half * 0.7f * Gun);
		GunBobRotation = FRotator(Half * 0.6f * Gun, Sin * 0.8f * Gun, Sin * 1.2f * Gun);
	}
	FVector ViewEyeBobbed = EyeLocation;
	FRotator ViewRotBobbed = ViewRotation;
	const FVector3f ViewBob = QLCvars::ViewBob();
	if (!bThirdPerson && (ViewBob.X > 0.f || ViewBob.Y > 0.f || ViewBob.Z > 0.f))
	{
		// the view (cg_bobup / cg_bobpitch / cg_bobroll, 0.5 = Quake III's 0.005 / 0.002 / 0.002)
		const float Speed = BobAmount * 320.f;
		const float Sin = static_cast<float>(FMath::Sin(BobPhase));
		ViewEyeBobbed.Z += FMath::Min(FMath::Abs(Sin) * Speed * ViewBob.X * 0.01f, 6.f) * QL::UnitScale;
		ViewRotBobbed.Pitch -= FMath::Abs(Sin) * Speed * ViewBob.Y * 0.004f;
		ViewRotBobbed.Roll += Sin * Speed * ViewBob.Z * 0.004f;
	}
	// r_realism: the depth of field's focus and the body camera
	ApplyRealismEngineSettings();
	if (QLCvars::Realism())
	{
		UpdateRealismCamera(ViewEyeBobbed, ViewRotBobbed, V);
	}
	if (bThirdPerson)
	{
		FVector CamLocation;
		FRotator CamRotation;
		ThirdPersonCamera(EyeLocation, ViewRotation, CamLocation, CamRotation);
		Camera->SetWorldLocationAndRotation(CamLocation, CamRotation);
	}
	else
	{
		Camera->SetWorldLocationAndRotation(ViewEyeBobbed, ViewRotBobbed);
	}

	// cg_fov is the horizontal FOV at 4:3, widened (hor+) for wider screens
	float Aspect = 16.f / 9.f;
	if (GEngine && GEngine->GameViewport)
	{
		FVector2D Size;
		GEngine->GameViewport->GetViewportSize(Size);
		if (Size.X > 0.0 && Size.Y > 0.0)
		{
			Aspect = static_cast<float>(Size.X / Size.Y);
		}
	}
	// cg_fov, or cg_zoomfov while zoomed (+zoom)
	const AQLPlayerController* Player = Cast<AQLPlayerController>(GetController());
	const float HalfFov43 = FMath::DegreesToRadians((Player ? Player->GetViewFov() : QLCvars::Fov()) * 0.5f);
	const float HorizontalFov = FMath::RadiansToDegrees(2.f * FMath::Atan(FMath::Tan(HalfFov43) * Aspect / (4.f / 3.f)));
	// under water the view wobbles (cg_waterWarp, Quake III: the field of view swings 0.4 times a second)
	float WarpedFov = HorizontalFov;
	if (V.WaterLevel >= 3 && QLCvars::WaterWarp() && !bThirdPerson)
	{
		WarpedFov += 2.5f * static_cast<float>(FMath::Sin(FPlatformTime::Seconds() * 0.4 * 2.0 * UE_DOUBLE_PI));
	}
	Camera->SetFieldOfView(FMath::Min(WarpedFov, 170.f));

	if (CurrentLook() != AppliedLook)
	{
		ApplyCameraPostProcess();
	}
}

void AQLPawn::ThirdPersonCamera(const FVector& Eye, const FRotator& View, FVector& OutLocation, FRotator& OutRotation) const
{
	// world only (players do not push the camera); the camera keeps 6 u off walls on its way out
	FQLShotTraceProvider Shot(GetWorld());
	auto Reach = [&Shot](const FVector& From, const FVector& To)
	{
		QMove::TraceResult Hit;
		Shot.Trace(Hit, QL::ToQuake(From), QL::ToQuake(To), QMove::Vec3(), QMove::Vec3());
		if (Hit.Fraction >= 1.f)
		{
			return To;
		}
		const double Length = (To - From).Size();
		const double Keep = FMath::Max(0.0, Length * Hit.Fraction - 6.0 * QL::UnitScale);
		return Length > 0.0 ? From + (To - From) * (Keep / Length) : From;
	};
	// above the eyes, then back along half the pitch (looking down lifts the camera, up lowers it)
	const float Angle = QLCvars::ThirdPersonAngle();
	const FVector Pivot = Reach(Eye, Eye + FVector(0.0, 0.0, QLCvars::ThirdPersonHeight() * QL::UnitScale));
	const FRotator Orbit(View.Pitch * 0.5f, View.Yaw + Angle, 0.f);
	OutLocation = Reach(Pivot, Pivot - Orbit.Vector() * (QLCvars::ThirdPersonRange() * QL::UnitScale));
	// the camera looks at what the crosshair points at from the eyes: the crosshair stays where the shots go.
	// cg_thirdPersonAngle turns camera and aim point together around the player (180 = the own face).
	QMove::TraceResult Aim;
	const QMove::Vec3 EyeQ = QL::ToQuake(Eye);
	Shot.Trace(Aim, EyeQ, EyeQ + QL::ToQuakeDir(View.Vector()) * 8192.f, QMove::Vec3(), QMove::Vec3());
	const FVector Focus = Pivot + (QL::ToUE(Aim.EndPos) - Pivot).RotateAngleAxis(Angle, FVector::UpVector);
	const FVector Look = Focus - OutLocation;
	OutRotation = Look.SizeSquared() > FMath::Square(16.0 * QL::UnitScale) ? Look.Rotation() : Orbit;
	OutRotation.Roll = View.Roll;
}

void AQLPawn::SetBodyCenter(const FVector& WorldCenter)
{
	Body->SetWorldLocation(WorldCenter);
}

namespace
{
	const TCHAR* const QuakeWeaponFolders[] = {
		TEXT(""), TEXT("gauntlet"), TEXT("machinegun"), TEXT("shotgun"), TEXT("grenadel"),
		TEXT("rocketl"), TEXT("lightning"), TEXT("railgun"), TEXT("plasma"),
	};
}

namespace
{
	// cg_drawGun 3: the gun's layers drawn translucent with cg_gunAlpha (additive layers dimmed instead)
	void MakeTranslucent(UQLMeshComponent* Mesh, UObject* Outer, const TArray<FQ3Layer>& Layers, float Brightness, float Alpha)
	{
		FQLQuakeAssets& Assets = FQLQuakeAssets::Get();
		for (int32 I = 0; Mesh && I < Layers.Num() && I < Mesh->GetNumSections(); ++I)
		{
			FQ3Layer Layer = Layers[I];
			if (Layer.Blend == EQ3Blend::Modulate)
			{
				continue;
			}
			// moving layers (the plasma gun's flowing plasma under its body, rotating / scrolling glows) would shine
			// through the whole see-through gun: left out; reflections stay, standing still
			const bool bMoving = !Layer.Scroll.IsNearlyZero() || !FMath::IsNearlyZero(Layer.Rotate) || Layer.AnimFrames.Num() > 1;
			if (bMoving && !Layer.bEnvironment)
			{
				Mesh->SetMeshSectionVisible(I, false);
				continue;
			}
			Layer.Scroll = FVector2f::ZeroVector;
			Layer.Rotate = 0.f;
			const bool bAdditive = Layer.Blend == EQ3Blend::Additive;
			if (!bAdditive)
			{
				Layer.Blend = EQ3Blend::Translucent;
			}
			UMaterialInstanceDynamic* Material = Assets.MakeLayerMaterial(Outer, Layer, nullptr, Brightness, 0.0);
			Material->SetVectorParameterValue(TEXT("Tint"), bAdditive ? FLinearColor(Alpha, Alpha, Alpha, 1.f) : FLinearColor(1.f, 1.f, 1.f, Alpha));
			Material->SetScalarParameterValue(TEXT("FrontOnly"), 1.f);
			Mesh->SetMaterial(I, Material);
		}
	}

	// the invisible copy of a weapon part for cg_drawGun 3 (custom depth only, follows the part as its child);
	// bOn false hides it
	void UpdateDepthCopy(TObjectPtr<UQLMeshComponent>& Copy, UQLMeshComponent* Source, AActor* Owner, const TCHAR* Name, bool bOn)
	{
		if (!bOn || !Source)
		{
			if (Copy)
			{
				Copy->ClearAllMeshSections();
				Copy->SetRenderCustomDepth(false);
			}
			return;
		}
		if (!Copy)
		{
			Copy = NewObject<UQLMeshComponent>(Owner, Name, RF_Transient);
			Copy->SetupAttachment(Source);
			Copy->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Copy->SetCastShadow(false);
			Copy->SetOnlyOwnerSee(true);
			Copy->SetRenderInMainPass(false);
			Copy->SetRenderInDepthPass(false);
			Copy->RegisterComponent();
		}
		Copy->ClearAllMeshSections();
		UMaterialInterface* Opaque = UMaterial::GetDefaultMaterial(MD_Surface);
		for (int32 I = 0; I < Source->GetNumSections(); ++I)
		{
			if (FProcMeshSection* Section = Source->GetProcMeshSection(I))
			{
				Copy->SetProcMeshSection(I, *Section);
				Copy->SetMaterial(I, Opaque);
			}
		}
		Copy->SetRenderCustomDepth(true);
	}
}

bool AQLPawn::BuildQuakeViewModel(uint8 Weapon)
{
	if (Weapon < 1 || Weapon > 8)
	{
		return false;
	}
	const FString Folder = FString::Printf(TEXT("models/weapons2/%s/%s"), QuakeWeaponFolders[Weapon], QuakeWeaponFolders[Weapon]);
	const TSharedPtr<const FQLMd3> Hand = FQLMd3::Load(Folder + TEXT("_hand.md3"));
	const TSharedPtr<const FQLMd3> Gun = FQLMd3::Load(Folder + TEXT(".md3"));
	const FQLMd3Tag* WeaponTag = Hand.IsValid() ? Hand->FindTag(TEXT("tag_weapon")) : nullptr;
	if (!Gun.IsValid() || !WeaponTag)
	{
		return false;
	}
	if (!QuakeViewModel)
	{
		QuakeViewModel = NewObject<UQLMeshComponent>(this, TEXT("QuakeViewModel"), RF_Transient);
		QuakeViewModel->SetupAttachment(Camera);
		QuakeViewModel->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		QuakeViewModel->SetCastShadow(false);
		QuakeViewModel->SetOnlyOwnerSee(true);
		QuakeViewModel->RegisterComponent();
	}
	QuakeViewModel->ClearAllMeshSections();
	// Quake III: the hand model sits at the eye, the gun on its tag_weapon, a barrel on the gun's tag_barrel.
	// The hand has no surfaces, only the tag, and its frames move the gun: 1-6 the kick of a shot, 7-15 lowering
	// and raising on a weapon switch (UpdateViewModel places the gun every frame).
	QuakeHand = Hand;
	QuakeGun = Gun;
	QuakeGunSections.Reset();
	QuakeBarrelSections.Reset();
	QuakeBarrelModel.Reset();
	const float Brightness = FMath::Pow(2.f, QLCvars::Exposure());
	TArray<FQ3Layer> GunLayers, BarrelLayers;
	QLMd3::AddToMesh(QuakeViewModel, *Gun, 0, FTransform::Identity, this, Brightness, FString(), 0.0, &GunLayers, &QuakeGunSections);
	UE5Gun(QuakeViewModel, GunLayers, QuakeGunSections, this, Brightness);
	// the barrel (machinegun, gauntlet) is its own part: it spins while firing
	if (!QuakeBarrel)
	{
		QuakeBarrel = NewObject<UQLMeshComponent>(this, TEXT("QuakeBarrel"), RF_Transient);
		QuakeBarrel->SetupAttachment(QuakeViewModel);
		QuakeBarrel->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		QuakeBarrel->SetCastShadow(false);
		QuakeBarrel->SetOnlyOwnerSee(true);
		QuakeBarrel->RegisterComponent();
	}
	QuakeBarrel->ClearAllMeshSections();
	bQuakeBarrel = false;
	BarrelSpin = 0.f;
	BarrelSpeed = 0.f;
	if (const FQLMd3Tag* BarrelTag = Gun->FindTag(TEXT("tag_barrel")))
	{
		if (const TSharedPtr<const FQLMd3> Barrel = FQLMd3::Load(Folder + TEXT("_barrel.md3")))
		{
			const FTransform BarrelPlace = QLMd3::TagTransform(*BarrelTag);
			BarrelRotation = BarrelPlace.GetRotation();
			QuakeBarrel->SetRelativeLocationAndRotation(BarrelPlace.GetTranslation() * QL::UnitScale, BarrelRotation);
			QLMd3::AddToMesh(QuakeBarrel, *Barrel, 0, FTransform::Identity, this, Brightness, FString(), 0.0, &BarrelLayers, &QuakeBarrelSections);
			UE5Gun(QuakeBarrel, BarrelLayers, QuakeBarrelSections, this, Brightness);
			QuakeBarrelModel = Barrel;
			bQuakeBarrel = true;
		}
	}
	QuakeBarrel->SetVisibility(bQuakeBarrel);
	ShownGunMode = QLCvars::DrawGunMode();
	ShownGunAlpha = QLCvars::GunAlpha();
	if (Weapon == static_cast<uint8>(QMove::Weapon::Railgun) && HasPortalGun())
	{
		AQLPortal::MakePrototype(QuakeViewModel); // the portal gun: the railgun gray with yellow stripes
	}
	if (ShownGunMode == 3)
	{
		MakeTranslucent(QuakeViewModel, this, GunLayers, Brightness, ShownGunAlpha);
		MakeTranslucent(QuakeBarrel, this, BarrelLayers, Brightness, ShownGunAlpha);
	}
	UpdateDepthCopy(QuakeGunDepth, QuakeViewModel, this, TEXT("QuakeGunDepth"), ShownGunMode == 3);
	UpdateDepthCopy(QuakeBarrelDepth, QuakeBarrel, this, TEXT("QuakeBarrelDepth"), ShownGunMode == 3 && bQuakeBarrel);

	// the muzzle flash on the gun's tag_flash, hidden until a shot
	if (!QuakeFlash)
	{
		QuakeFlash = NewObject<UQLMeshComponent>(this, TEXT("QuakeFlash"), RF_Transient);
		QuakeFlash->SetupAttachment(QuakeViewModel);
		QuakeFlash->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		QuakeFlash->SetCastShadow(false);
		QuakeFlash->SetOnlyOwnerSee(true);
		QuakeFlash->RegisterComponent();
		FlashLight = NewObject<UPointLightComponent>(this, TEXT("FlashLight"), RF_Transient);
		FlashLight->SetupAttachment(QuakeFlash);
		FlashLight->SetCastShadows(false);
		FlashLight->SetAttenuationRadius(static_cast<float>(300.0 * QL::UnitScale));
		FlashLight->SetIntensity(4000.f);
		FlashLight->RegisterComponent();
	}
	QuakeFlash->ClearAllMeshSections();
	QuakeFlash->SetVisibility(false);
	FlashLight->SetVisibility(false);
	bQuakeFlash = false;
	const FQLMd3Tag* FlashTag = Gun->FindTag(TEXT("tag_flash"));
	const TSharedPtr<const FQLMd3> Flash = FlashTag ? FQLMd3::Load(Folder + TEXT("_flash.md3")) : nullptr;
	if (Flash.IsValid())
	{
		const FTransform FlashPlace = QLMd3::TagTransform(*FlashTag);
		FlashRotation = FlashPlace.GetRotation();
		QuakeFlash->SetRelativeLocationAndRotation(FlashPlace.GetTranslation() * QL::UnitScale, FlashRotation);
		TArray<FQ3Layer> FlashLayers;
		QLMd3::AddToMesh(QuakeFlash, *Flash, 0, FTransform::Identity, this, Brightness, FString(), 0.0, &FlashLayers);
		for (int32 Section = 0; Section < FlashLayers.Num(); ++Section)
		{
			// rgbGen entity (the railgun's flash): the rail color
			UMaterialInstanceDynamic* Material = Cast<UMaterialInstanceDynamic>(QuakeFlash->GetMaterial(Section));
			if (Material && FlashLayers[Section].bEntityColor)
			{
				Material->SetVectorParameterValue(TEXT("Tint"), QLFx::WeaponColor(Weapon));
			}
		}
		FlashLight->SetLightColor(QLQuakeFx::FlashLightColor(Weapon));
		bQuakeFlash = true;
	}
	return true;
}

void AQLPawn::UpdateWeaponHum(uint8 Weapon, bool bAlive, bool bFiring)
{
	// Quake III / Live weapon loops: the sound while firing (gauntlet motor, lightning hum), otherwise the
	// weapon's ready hum: the lightning gun hums with melee/fsthum (that is its ready sound in Quake, the gauntlet has
	// none), the railgun with rg_hum
	const TCHAR* Path = nullptr;
	switch (static_cast<QMove::Weapon>(bAlive ? Weapon : 0))
	{
	case QMove::Weapon::Gauntlet: Path = bFiring ? TEXT("sound/weapons/melee/fstrun.ogg") : nullptr; break;
	case QMove::Weapon::LightningGun: Path = bFiring ? TEXT("sound/weapons/lightning/lg_hum.ogg") : TEXT("sound/weapons/melee/fsthum.ogg"); break;
	case QMove::Weapon::Railgun: Path = TEXT("sound/weapons/railgun/rg_hum.ogg"); break;
	default: break;
	}
	const FString Wanted = Path ? Path : TEXT("");
	if (Wanted == HumSound)
	{
		return;
	}
	HumSound = Wanted;
	if (WeaponHum)
	{
		WeaponHum->Stop();
		WeaponHum = nullptr;
	}
	if (Path)
	{
		// the firing loops at full volume, the idle hums quieter
		WeaponHum = QLSound::PlayLoop(GetRootComponent(), Path, IsLocallyControlled(), bFiring ? 1.f : 0.6f);
	}
}

void AQLPawn::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (AQLQuakeEffect* Fx = ShadowFx.Get())
	{
		Fx->Destroy(); // the shadow goes with its player
	}
	Super::EndPlay(EndPlayReason);
}

void AQLPawn::UpdateShadowAndPuffs(const QMove::PlayerMoveState& S)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(QLShadowAndPuffs);
	UWorld* World = GetWorld();
	FVector Center;
	float Yaw = 0.f;
	const bool bShown = GetBodyView(Center, Yaw) && S.Type == QMove::PmType::Normal && !(Combat && Combat->IsDead()) && !bInvisible;
	const FVector Feet = Center - FVector(0.0, 0.0, (S.BoxMaxsZ - QMove::Box::MinsZ) * 0.5 * QL::UnitScale);

	// cg_shadows 1: Quake III's shadow mark on the floor below, fading out up to 128 u above it
	bool bShadow = false;
	if (QLCvars::Shadows() && bShown)
	{
		if (!ShadowFx.IsValid())
		{
			ShadowFx = QLQuakeFx::Shadow(World);
		}
		if (AQLQuakeEffect* Fx = ShadowFx.Get())
		{
			FQLShotTraceProvider Shot(World);
			QMove::TraceResult Down;
			const QMove::Vec3 From = QL::ToQuake(Feet) + QMove::Vec3(0.f, 0.f, 1.f);
			Shot.Trace(Down, From, From - QMove::Vec3(0.f, 0.f, 128.f), QMove::Vec3(), QMove::Vec3());
			if (Down.Fraction < 1.f && !Down.bStartSolid)
			{
				const FVector Normal = QL::ToUEDir(Down.Normal).GetSafeNormal();
				Fx->SetActorLocationAndRotation(QL::ToUE(Down.EndPos) + Normal * (0.4 * QL::UnitScale), FRotationMatrix::MakeFromX(Normal).ToQuat());
				Fx->SetColor(FLinearColor(1.f, 1.f, 1.f, 1.f - Down.Fraction));
				Fx->ExtendLife(1.0e9f);
				bShadow = true;
			}
		}
	}
	if (AQLQuakeEffect* Fx = ShadowFx.Get(); Fx && Fx->IsHidden() == bShadow)
	{
		Fx->SetActorHiddenInGame(!bShadow);
	}

	// smoke puffs: haste on the ground (behind the feet), flight in the air, dust after a hard landing
	const double Now = FPlatformTime::Seconds();
	const bool bOnGround = S.OnGround();
	const float Speed = QMove::Length2D(S.Velocity);
	if (bShown && Now >= NextPuffSeconds)
	{
		const float Haste = QLCvars::SmokeRadiusHaste();
		const float Flight = QLCvars::SmokeRadiusFlight();
		if ((S.Powerups & QMove::Powerup::Haste) && bOnGround && Speed > 100.f && Haste > 0.f)
		{
			NextPuffSeconds = Now + 0.1;
			QLQuakeFx::Puff(World, Feet + FVector(0.0, 0.0, 4.0 * QL::UnitScale), TEXT("hasteSmokePuff"), Haste, Haste * 1.5f, 0.5f, FVector(0.0, 0.0, 10.0));
		}
		else if ((S.Powerups & QMove::Powerup::Flight) && !bOnGround && Flight > 0.f)
		{
			NextPuffSeconds = Now + 0.1;
			QLQuakeFx::Puff(World, Feet, TEXT("smokePuff"), Flight, Flight * 2.f, 0.7f, FVector(0.0, 0.0, -20.0), 0.5f);
		}
	}
	const float Dust = QLCvars::SmokeRadiusDust();
	if (bShown && bOnGround && !bWasOnGround && FallSpeed < -500.f && Dust > 0.f)
	{
		for (int32 I = 0; I < 3; ++I)
		{
			const FVector Side = FRotator(0.f, Yaw + 120.f * I, 0.f).Vector();
			QLQuakeFx::Puff(World, Feet + (Side * 8.0 + FVector(0.0, 0.0, 2.0)) * QL::UnitScale, TEXT("smokePuff"), Dust, Dust * 2.5f, 0.6f, Side * 30.0, 0.35f);
		}
	}
	bWasOnGround = bOnGround;
	FallSpeed = S.Velocity.Z;
}

void AQLPawn::UpdateHitboxView(const QMove::PlayerMoveState& S)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(QLHitboxView);
	// only where nobody gains from it: offline, the host, or with sv_cheats
	const int32 Show = QLCvars::ShowHitboxes();
	const bool bAllowed = GetNetMode() != NM_Client || QLCvars::Cheats();
	const bool bOwnEyes = (IsLocallyControlled() && !bThirdPerson) || bHiddenForLocalView;
	const bool bVisible = Show != 0 && bAllowed && !bOwnEyes && !(Combat && (Combat->IsDead() || Combat->IsGibbed()))
		&& S.Type == QMove::PmType::Normal;
	if (!bVisible)
	{
		for (UStaticMeshComponent* View : HitboxViews)
		{
			if (View && View->IsVisible())
			{
				View->SetVisibility(false);
			}
		}
		return;
	}
	if (!HitboxViews[0])
	{
		static const TCHAR* const Shapes[3] = { TEXT("Cube"), TEXT("Cylinder"), TEXT("Sphere") };
		static const FLinearColor Colors[3] = { FLinearColor(0.1f, 1.f, 0.1f, 0.18f), FLinearColor(0.15f, 0.25f, 1.f, 0.4f), FLinearColor(1.f, 0.1f, 0.1f, 0.5f) };
		for (int32 I = 0; I < 3; ++I)
		{
			UStaticMeshComponent* View = NewObject<UStaticMeshComponent>(this, NAME_None, RF_Transient);
			View->SetupAttachment(RootComponent);
			View->SetUsingAbsoluteLocation(true);
			View->SetUsingAbsoluteRotation(true);
			View->SetUsingAbsoluteScale(true);
			View->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			View->SetCastShadow(false);
			View->SetStaticMesh(QLFx::BasicMesh(Shapes[I]));
			View->SetMaterial(0, FQLQuakeAssets::Get().MakeTranslucentColor(this, Colors[I]));
			View->SetTranslucentSortPriority(I); // the head over the cylinder over the box
			View->RegisterComponent();
			HitboxViews[I] = View;
		}
	}
	// the basic shapes are 100 cm big; sizes in Quake units
	const QMove::HitShape Shape = QLCvars::GetHitShape();
	const FVector Center = Body->GetComponentLocation();
	const float HalfHeight = (S.BoxMaxsZ - QMove::Box::MinsZ) * 0.5f;
	const double U = QL::UnitScale / 100.0;
	HitboxViews[0]->SetWorldLocationAndRotation(Center, FRotator::ZeroRotator);
	HitboxViews[0]->SetWorldScale3D(FVector(2.0 * QMove::Box::HalfWidth, 2.0 * QMove::Box::HalfWidth, 2.0 * HalfHeight) * U);
	const double Radius = QMove::Box::HalfWidth * Shape.Scale();
	HitboxViews[1]->SetWorldLocationAndRotation(Center, FRotator::ZeroRotator);
	HitboxViews[1]->SetWorldScale3D(FVector(2.0 * Radius, 2.0 * Radius, 2.0 * HalfHeight) * U);
	const double HeadRadius = Shape.HeadRadius * Shape.Scale();
	HitboxViews[2]->SetWorldLocation(Center + FVector(0.0, 0.0, (HalfHeight + Shape.HeadAbove) * QL::UnitScale));
	HitboxViews[2]->SetWorldScale3D(FVector(2.0 * HeadRadius) * U);
	// g_hitboxes 0: only the box hits (the cylinder and the head are not drawn)
	HitboxViews[0]->SetVisibility(true);
	HitboxViews[1]->SetVisibility(Shape.Type > 0);
	HitboxViews[2]->SetVisibility(Shape.Type > 0 && Shape.HeadRadius > 0.f);
}

void AQLPawn::UpdatePlayerModel(const QMove::PlayerMoveState& S)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(QLUpdatePlayerModel);
	if (!PlayerModel || GetNetMode() == NM_DedicatedServer || !FApp::CanEverRender())
	{
		return;
	}
#if !UE_BUILD_SHIPPING
	UpdateHitboxView(S); // cg_showHitboxes: not in the release build (user 25.11.)
#endif
	UpdateShadowAndPuffs(S);
	// Quake III's body queue: alive again (respawned, spectating), the dead body stays where it lay
	const bool bDeadNow = S.Type == QMove::PmType::Dead;
	if (!bDeadNow && bWasDeadModel)
	{
		bWasDeadModel = false;
		if (bDeadBodyShown)
		{
			PlayerModel->FlushPose(); // died outside the picture: the body still had the pose it was last seen in
			AQLCorpse::Leave(GetWorld(), PlayerModel, DeadModelTransform, DeadOrigin, DeadVelocity, bDeadOnGround, DeadHealth);
		}
		bDeadBodyShown = false;
		bLookPending = false;
		PlayerModel->SetBodyTint(FLinearColor::White);
		PlayerModel->SetHeadless(false);
	}
	bWasDeadModel |= bDeadNow;
	// the own model (third person) is "model", teammates cg_forceTeamModel, enemies cg_forceEnemyModel
	const APlayerController* LocalPlayer = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	const AQLPawn* LocalPawn = LocalPlayer ? Cast<AQLPawn>(LocalPlayer->GetPawn()) : nullptr;
	const bool bOwn = IsLocallyControlled();
	const bool bTeammate = bOwn || (LocalPawn && LocalPawn != this && LocalPawn->IsTeammate(this));
	const AQLPlayerState* State = GetPlayerState<AQLPlayerState>();
	const FString Chosen = State ? State->Model : FString();
	FString Wanted = bOwn ? QLCvars::OwnModel() : (bTeammate ? QLCvars::TeamModel(Chosen) : QLCvars::EnemyModel(Chosen));
	// the main menu's bots: each its own (random) model, no forced enemy model
	if (!bOwn && AQLMenuGameMode::IsMenuWorld(GetWorld()))
	{
		Wanted = Chosen.IsEmpty() ? FString(TEXT("sarge")) : Chosen;
	}
	// team modes: without a forced skin the model in its team's colors (Quake Live red / blue skins)
	const EQLTeam Team = GetTeam();
	// cg_forceRedTeamModel / cg_forceBlueTeamModel: one model per team color (team modes)
	if (!bOwn && Team != EQLTeam::None)
	{
		const FString TeamColorModel = QLCvars::ForceTeamColorModel(Team == EQLTeam::Red);
		if (!TeamColorModel.IsEmpty())
		{
			Wanted = TeamColorModel;
		}
	}
	const bool bForcedSkin = !bOwn && (bTeammate ? Wanted.Contains(TEXT("/")) : QLCvars::EnemySkinForced());
	if (Team != EQLTeam::None && !bForcedSkin)
	{
		FString Model = Wanted;
		Wanted.Split(TEXT("/"), &Model, nullptr);
		Wanted = Model + (Team == EQLTeam::Red ? TEXT("/red") : TEXT("/blue"));
	}
	// the portal gun: the gray prototype railgun on the player
	PlayerModel->SetPrototypeRail(HasPortalGun());
	// r_lodBias -3 switched: the model again from the smoother (or the original) files
	if (Wanted != PlayerModel->GetModelName() || PlayerModel->IsBuiltSmooth() != QLCvars::SmoothModels())
	{
		PlayerModel->SetModel(Wanted);
	}
	// bright skins in the player colors (cg_enemyUpperColor ... / cg_teamUpperColor ...)
	if (Wanted.EndsWith(TEXT("/bright")) && Combat && Combat->IsDead() && QLCvars::DeadBodyDarken())
	{
		// cg_deadBodyDarken: a dead bright-skinned body in cg_deadBodyColor (dark), like OSP and CPMA
		const FLinearColor Dead = QLCvars::DeadBodyColor();
		PlayerModel->SetPartColors(Dead, Dead, Dead);
	}
	else if (Wanted.EndsWith(TEXT("/bright")))
	{
		PlayerModel->SetPartColors(QLCvars::BrightColor(bTeammate, 0), QLCvars::BrightColor(bTeammate, 1), QLCvars::BrightColor(bTeammate, 2));
	}
	// the own model is only seen in third person (dead it is posed all the same: the body stays after the respawn), and
	// its legs with cg_drawOwnLegs - then it must follow the player (unposed, the legs stood at the map's origin)
	if (!PlayerModel->IsReady() || (IsLocallyControlled() && !bThirdPerson && !bDeadNow && !QLCvars::DrawOwnLegs()))
	{
		return;
	}
	UQLPlayerModelComponent::FInput In;
	In.ViewYaw = S.ViewYaw;
	In.ViewPitch = S.ViewPitch;
	In.Velocity = FVector(S.Velocity.X, S.Velocity.Y, S.Velocity.Z);
	In.bOnGround = S.OnGround();
	In.bDucked = (S.Flags & QMove::PmFlag::Ducked) != 0;
	In.bDead = S.Type == QMove::PmType::Dead;
	In.bSwimming = S.WaterLevel >= 2;
	In.Weapon = S.Weapon;
	In.bFiring = Movement && Movement->IsFiring();
	In.TauntStart = TauntStartedAt;
	// the model's origin is the Quake player origin, below the box center
	const FVector Origin = Body->GetComponentLocation() - FVector(0.0, 0.0, QL::BoxCenterOffset(S.BoxMaxsZ).Z * QL::UnitScale);
	PlayerModel->Animate(In, Origin);
	if (Combat && !IsLocallyControlled())
	{
		Combat->FollowLightningBeam(S); // its lightning beam on the model as it is drawn now
	}
	if (In.bDead)
	{
		if (bLookPending)
		{
			bLookPending = false;
			ApplyDeathLook();
		}
		// the body as shown now: left behind when the player is alive again
		bDeadBodyShown = !(Combat && Combat->IsGibbed());
		DeadModelTransform = PlayerModel->GetComponentTransform();
		DeadOrigin = FVector(S.Origin.X, S.Origin.Y, S.Origin.Z);
		DeadVelocity = FVector(S.Velocity.X, S.Velocity.Y, S.Velocity.Z);
		bDeadOnGround = S.OnGround();
		DeadHealth = Combat ? Combat->GetHealth() : 0;
	}
}

bool AQLPawn::HasPortalGun() const
{
	const AQLPlayerState* State = GetPlayerState<AQLPlayerState>();
	return State && State->bPortalGun;
}

bool AQLPawn::WantsPixelGun(uint8 Weapon) const
{
	return QLCvars::PixelWeapons() && !(Weapon == static_cast<uint8>(QMove::Weapon::Railgun) && HasPortalGun());
}

void AQLPawn::Taunt()
{
	// Quake III: TORSO_GESTURE with TIMER_GESTURE (2294 ms) before the next one
	const double Now = GetWorld()->GetTimeSeconds();
	if (Now < NextTauntAllowed || (Combat && Combat->IsDead()))
	{
		return;
	}
	NextTauntAllowed = Now + 2.294;
	++TauntSeq;
	ForceNetUpdate();
	if (GetNetMode() != NM_DedicatedServer)
	{
		OnRep_Taunt(); // the listen server's own view
	}
}

void AQLPawn::OnRep_Taunt()
{
	// not for the count a joining player gets with the pawn
	if (!HasAuthority() && GetGameTimeSinceCreation() < 0.5f)
	{
		return;
	}
	TauntStartedAt = GetWorld()->GetTimeSeconds();
	// the model's taunt sound (sound/player/<model>/taunt.wav), moving with the player
	const QLSound::FEmitterScope TauntEmitter(this);
	QLFx::PlayerSound(GetWorld(), GetSoundModel(), TEXT("taunt"), GetActorLocation(), false);
}

void AQLPawn::OnDeathLook(uint8 Cause, const FVector& DirUE)
{
	if (QLCvars::GibStyle() >= 2)
	{
		LookCause = Cause;
		bLookPending = true;
	}
}

void AQLPawn::ApplyDeathLook()
{
	// cg_gibStyle 2: every weapon leaves its own kind of body
	UWorld* World = GetWorld();
	const FVector Center = Body ? Body->GetComponentLocation() : GetActorLocation();
	const FVector Floor = Center - FVector(0.0, 0.0, 14.0 * QL::UnitScale);
	const FLinearColor Charred(0.13f, 0.11f, 0.1f);
	switch (static_cast<EQLDeathCause>(LookCause))
	{
	case EQLDeathCause::Gauntlet:
		// pummeled: dark red with blood, a big pool
		PlayerModel->SetBodyTint(FLinearColor(0.55f, 0.12f, 0.1f));
		QLQuakeFx::BloodPool(World, Center);
		QLQuakeFx::BodyBleed(World, Center, 2.f);
		break;
	case EQLDeathCause::Machinegun:
		// riddled: bleeding out for a while, a pool under it
		QLQuakeFx::BloodPool(World, Center);
		QLQuakeFx::BodyBleed(World, Center, 4.f);
		break;
	case EQLDeathCause::Shotgun:
		// torn: blood all around on the walls and the floor
		PlayerModel->SetBodyTint(FLinearColor(0.75f, 0.35f, 0.32f));
		QLQuakeFx::BloodSplatter(World, Center, 16, 150.f);
		QLQuakeFx::BloodPool(World, Center);
		break;
	case EQLDeathCause::Grenade:
	case EQLDeathCause::GrenadeSplash:
		// charred and smoking
		PlayerModel->SetBodyTint(Charred);
		QLQuakeFx::BodySmoke(World, Floor, 6.f);
		break;
	case EQLDeathCause::Rocket:
	case EQLDeathCause::RocketSplash:
		// burning
		PlayerModel->SetBodyTint(Charred);
		QLQuakeFx::BodyFlames(World, Floor, 5.f);
		QLQuakeFx::BodySmoke(World, Floor, 7.f);
		break;
	case EQLDeathCause::Lightning:
		// electrocuted: black, crackling and smoking
		PlayerModel->SetBodyTint(FLinearColor(0.08f, 0.08f, 0.1f));
		QLQuakeFx::BodyCrackle(World, Center, 3.f);
		QLQuakeFx::BodySmoke(World, Floor, 4.f);
		break;
	case EQLDeathCause::Railgun:
		// the head shot off: blood out of the neck
		PlayerModel->SetHeadless(true);
		for (int32 I = 0; I < 3; ++I)
		{
			QLQuakeFx::Blood(World, Center + FVector(FMath::FRandRange(-4.f, 4.f), FMath::FRandRange(-4.f, 4.f), FMath::FRandRange(14.f, 24.f)) * QL::UnitScale);
		}
		QLQuakeFx::BodyBleed(World, Center + FVector(0.0, 0.0, 16.0 * QL::UnitScale), 2.f);
		break;
	case EQLDeathCause::Plasma:
	case EQLDeathCause::PlasmaSplash:
		// melted: dark blue-black, steaming
		PlayerModel->SetBodyTint(FLinearColor(0.1f, 0.12f, 0.22f));
		QLQuakeFx::BodySmoke(World, Floor, 5.f);
		break;
	default:
		break;
	}
}

void AQLPawn::OnWeaponFired()
{
	ViewFireSeconds = FPlatformTime::Seconds();
	if (PlayerModel)
	{
		PlayerModel->OnFire();
	}
}

bool AQLPawn::GetModelMuzzle(FVector& Location, FVector& Forward) const
{
	return PlayerModel && PlayerModel->IsVisible() && PlayerModel->GetMuzzle(Location, Forward);
}

void AQLPawn::ShowMuzzleFlash(uint8 Weapon)
{
	// Quake III shows the flash for 20 ms; the lightning gun fires every 50 ms and keeps it up while firing
	FlashUntil = FPlatformTime::Seconds() + (Weapon == static_cast<uint8>(QMove::Weapon::LightningGun) ? 0.08 : 0.02);
	bFlashPending = true;
	if (QuakeFlash)
	{
		QuakeFlash->SetRelativeRotation(FlashRotation * FQuat(FVector::XAxisVector, FMath::FRandRange(0.f, 2.f * PI)));
	}
}

void AQLPawn::ShowLightningBeam(float DistanceU)
{
	LightningDistance = DistanceU;
	LightningUntil = FPlatformTime::Seconds() + 0.08;
	// a new cg_lightningStyle takes effect at once, also in the middle of a burst
	if (LightningBeam.IsValid() && LightningBeamStyle != QLCvars::LightningStyle())
	{
		LightningBeam->Destroy();
		LightningBeam.Reset();
	}
	if (!LightningBeam.IsValid())
	{
		LightningBeamStyle = QLCvars::LightningStyle();
		FVector Start = ViewEye;
		GetMuzzleLocation(Start);
		LightningDir = ViewRot.Vector(); // a new burst starts on the crosshair
		LightningBeam = QLQuakeFx::LightningBeam(GetWorld(), Start, ViewEye + ViewRot.Vector() * DistanceU * QL::UnitScale, 1.f);
	}
}

FVector AQLPawn::SwayedLightningDir()
{
	// cg_trueLightning 1: on the crosshair; lower values let the drawn beam follow the aim more slowly (Quake III
	// drew where the server had the beam, which swung behind fast aiming); the damage always follows the aim
	const FVector Aim = ViewRot.Vector();
	const double Now = FPlatformTime::Seconds();
	const float Dt = static_cast<float>(FMath::Clamp(Now - LightningDirSeconds, 0.0, 0.1));
	LightningDirSeconds = Now;
	const float True = QLCvars::TrueLightning();
	if (True >= 1.f || LightningDir.IsNearlyZero())
	{
		LightningDir = Aim;
		return Aim;
	}
	const float Follow = 1.f - FMath::Exp(-Dt * FMath::Lerp(8.f, 60.f, True));
	LightningDir = FMath::Lerp(LightningDir, Aim, Follow).GetSafeNormal();
	return LightningDir;
}

bool AQLPawn::GetMuzzleLocation(FVector& Out) const
{
	if (bThirdPerson)
	{
		FVector Forward;
		return GetModelMuzzle(Out, Forward); // the own model's gun
	}
	// the gun is placed even while hidden (cg_drawGun 0), so shots still leave its muzzle
	if (SimGun && bSimGunPlaced && bShownPixel && SimGunWeapon >= 1 && SimGunWeapon <= 8)
	{
		Out = SimGun->GetComponentTransform().TransformPosition(QLSimModels::Weapon(SimGunWeapon).Muzzle * SimGunScale * QL::UnitScale);
		return true;
	}
	if (!QuakeFlash || !bQuakeFlash || !bQuakeViewModel || !QuakeViewModel || ShownViewModelWeapon == 255)
	{
		return false;
	}
	Out = QuakeFlash->GetComponentLocation();
	// cg_gunNoClip: the muzzle where the gun would be at full size (the same spot on screen; beams keep their width)
	Out = Camera->GetComponentLocation() + (Out - Camera->GetComponentLocation()) / GunScale();
	switch (QLCvars::BeamOrigin())
	{
	case 1:
		// where the muzzle is with the weapon at its normal place (cg_gunX / Y / Z only move the picture)
		Out -= Camera->GetComponentRotation().RotateVector(QLCvars::GunOffset() * QL::UnitScale);
		break;
	case 2:
		Out = Camera->GetComponentLocation() + (Camera->GetForwardVector() * 14.0 - Camera->GetUpVector() * 6.0) * QL::UnitScale;
		break;
	default:
		break;
	}
	return true;
}

void AQLPawn::UpdateWeaponEffects()
{
	const double Now = FPlatformTime::Seconds();
	if (QuakeFlash)
	{
		const bool bFlash = bQuakeFlash && QuakeViewModel && QuakeViewModel->IsVisible() && (Now < FlashUntil || bFlashPending);
		if (QuakeFlash->IsVisible() != bFlash)
		{
			QuakeFlash->SetVisibility(bFlash);
		}
		const bool bFlashLight = bFlash && QLCvars::DynamicLight();
		if (FlashLight->IsVisible() != bFlashLight)
		{
			FlashLight->SetVisibility(bFlashLight);
		}
	}
	bFlashPending = false;
	// the own lightning beam: from the gun to where the crosshair points, every frame
	if (AQLQuakeEffect* Beam = LightningBeam.Get())
	{
		if (Now > LightningUntil)
		{
			Beam->Destroy();
			LightningBeam.Reset();
		}
		else
		{
			FVector Start = ViewEye;
			GetMuzzleLocation(Start);
			Beam->SetBeam(Start, ViewEye + SwayedLightningDir() * LightningDistance * QL::UnitScale);
			Beam->ExtendLife(1.f);
		}
	}
}

void AQLPawn::UpdateSimGun(uint8 Weapon, uint8 WeaponState, bool bPlaced, bool bVisible)
{
	bSimGunPlaced = bPlaced && Weapon >= 1 && Weapon <= 8;
	if (!SimGun)
	{
		if (!bSimGunPlaced)
		{
			return;
		}
		SimGun = QLSimModels::NewMesh(this, Camera, false);
		SimGun->SetOnlyOwnerSee(true);
		SimSpinner = QLSimModels::NewMesh(this, SimGun, false);
		SimSpinner->SetOnlyOwnerSee(true);
	}
	const bool bShow = bSimGunPlaced && bVisible;
	if (SimGun->IsVisible() != bShow)
	{
		SimGun->SetVisibility(bShow);
		SimSpinner->SetVisibility(bShow);
	}
	if (!bSimGunPlaced)
	{
		return;
	}
	const QLSimModels::FWeaponModel& Model = QLSimModels::Weapon(Weapon);
	if (SimGunWeapon != Weapon)
	{
		SimGunWeapon = Weapon;
		UMaterialInstanceDynamic* Material = QLSimModels::WeaponMaterial(this);
		SimGun->ClearAllMeshSections();
		SimSpinner->ClearAllMeshSections();
		const FVector Scale(SimGunScale);
		QLSimModels::AddBoxes(SimGun, 0, Model.Body, FTransform(FQuat::Identity, FVector::ZeroVector, Scale), Material);
		// the spinner turns around its own axis: built around the pivot
		QLSimModels::AddBoxes(SimSpinner, 0, Model.Spinner, FTransform(FQuat::Identity, -Model.SpinPivot * SimGunScale, Scale), Material);
		SimSpinner->SetRelativeLocation(Model.SpinPivot * SimGunScale * QL::UnitScale);
	}
	const QMove::PlayerMoveState& VS = Movement->GetViewState();
	const QMove::MoveSettings& MS = Movement->GetSettings();
	// lowered while switching, a short kick after a shot (not the lightning gun: it holds still while the beam is on)
	float Down = 0.f;
	if (WeaponState == QMove::WeaponState::Dropping && MS.WeaponDropTime > 0.f)
	{
		Down = 1.f - FMath::Clamp(static_cast<float>(VS.WeaponTime) / MS.WeaponDropTime, 0.f, 1.f);
	}
	else if (WeaponState == QMove::WeaponState::Raising && MS.WeaponRaiseTime > 0.f)
	{
		Down = FMath::Clamp(static_cast<float>(VS.WeaponTime) / MS.WeaponRaiseTime, 0.f, 1.f);
	}
	const double Now = FPlatformTime::Seconds();
	float Kick = 0.f;
	if (Weapon != static_cast<uint8>(QMove::Weapon::LightningGun))
	{
		const float T = static_cast<float>(FMath::Clamp(1.0 - (Now - ViewFireSeconds) / 0.16, 0.0, 1.0));
		Kick = T * T;
	}
	const bool bSwitching = WeaponState == QMove::WeaponState::Dropping || WeaponState == QMove::WeaponState::Raising;
	const float Dt = static_cast<float>(FMath::Clamp(Now - LastBarrelSeconds, 0.0, 0.1));
	LastBarrelSeconds = Now;
	const bool bSpins = Weapon == static_cast<uint8>(QMove::Weapon::Machinegun) || Weapon == static_cast<uint8>(QMove::Weapon::Gauntlet);
	BarrelSpeed = (bSpins && Movement->IsFiring() && !bSwitching) ? 900.f : FMath::Max(BarrelSpeed - 900.f * Dt, 0.f);
	BarrelSpin = FMath::Fmod(BarrelSpin + BarrelSpeed * Dt, 360.f);
	SimSpinner->SetRelativeRotation(FRotator(0.f, 0.f, BarrelSpin));
	const float FovOffset = QLCvars::Fov() > 90.f ? -0.05f * (QLCvars::Fov() - 90.f) : 0.f;
	const bool bBob = QLCvars::DrawGunMode() != 2;
	const FVector Place = FVector(15.0 - Kick * 1.4, 6.4, -6.6 + FovOffset - Down * 8.0) + QLCvars::GunOffset() + (bBob ? GunBobOffset : FVector::ZeroVector);
	SimGun->SetRelativeLocationAndRotation(Place * QL::UnitScale, FRotator(Kick * 5.f - Down * 30.f, -1.5f, 0.f));
}

void AQLPawn::UpdateViewModel(uint8 Weapon, uint8 WeaponState, double WeaponTime, bool bVisible)
{
	// placed (for its muzzle) whenever there is a weapon in first person, drawn unless cg_drawGun 0
	const bool bPlaced = bVisible && Weapon != 0 && !bThirdPerson;
	bVisible = bPlaced && QLCvars::DrawGun();
	if (bPlaced && (ShownViewModelWeapon != Weapon || ShownGunMode != QLCvars::DrawGunMode() || (ShownGunMode == 3 && ShownGunAlpha != QLCvars::GunAlpha())
		|| bShownHDWeapons != QLCvars::HDWeaponTextures() || bShownPixel != WantsPixelGun(Weapon) || bShownSmooth != QLCvars::SmoothModels()
		|| bShownProto != (Weapon == static_cast<uint8>(QMove::Weapon::Railgun) && HasPortalGun()) || bShownRealism != QLCvars::Realism()))
	{
		bShownRealism = QLCvars::Realism();
		bShownHDWeapons = QLCvars::HDWeaponTextures();
		bShownPixel = WantsPixelGun(Weapon);
		bShownSmooth = QLCvars::SmoothModels();
		bShownProto = Weapon == static_cast<uint8>(QMove::Weapon::Railgun) && HasPortalGun();
		bQuakeViewModel = !bShownPixel && BuildQuakeViewModel(Weapon);
		ShownGunMode = QLCvars::DrawGunMode();
		ShownGunAlpha = QLCvars::GunAlpha();
		if (!bQuakeViewModel)
		{
			ShownViewModelWeapon = 255;
		}
	}
	if (QuakeViewModel)
	{
		const bool bQuakeVisible = bVisible && bQuakeViewModel;
		if (QuakeViewModel->IsVisible() != bQuakeVisible)
		{
			QuakeViewModel->SetVisibility(bQuakeVisible);
		}
		// the barrel is a child of the gun: hiding the gun does not hide it (it stayed in the air with cg_drawGun 0)
		const bool bBarrelVisible = bQuakeVisible && bQuakeBarrel;
		if (QuakeBarrel && QuakeBarrel->IsVisible() != bBarrelVisible)
		{
			QuakeBarrel->SetVisibility(bBarrelVisible);
		}
	}
	const bool bPlaceholder = bVisible && !bQuakeViewModel && !bShownPixel;
	if (ViewModel->IsVisible() != bPlaceholder)
	{
		ViewModel->SetVisibility(bPlaceholder);
	}
	// cg_pixelWeapons: GRIDFALL's gun
	UpdateSimGun(Weapon, WeaponState, bPlaced && bShownPixel, bVisible && bShownPixel);
	if (!bPlaced || (!bQuakeViewModel && !bVisible))
	{
		return;
	}
	const bool bSwitching = WeaponState == QMove::WeaponState::Dropping || WeaponState == QMove::WeaponState::Raising;
	if (bQuakeViewModel)
	{
		ShownViewModelWeapon = Weapon;
		// the spinning barrel (Quake III): 0.9 degrees per ms while firing, coasting to a stop within 1 s after
		if (QuakeBarrel && bQuakeBarrel)
		{
			const double Now = FPlatformTime::Seconds();
			const float Dt = static_cast<float>(FMath::Clamp(Now - LastBarrelSeconds, 0.0, 0.1));
			LastBarrelSeconds = Now;
			const QMove::PlayerMoveState& V = Movement->GetViewState();
			const bool bSpinning = Movement->IsFiring() && !bSwitching;
			BarrelSpeed = bSpinning ? 900.f : FMath::Max(BarrelSpeed - 900.f * Dt, 0.f);
			BarrelSpin = FMath::Fmod(BarrelSpin + BarrelSpeed * Dt, 360.f);
			QuakeBarrel->SetRelativeRotation(BarrelRotation * FQuat(FVector::XAxisVector, FMath::DegreesToRadians(BarrelSpin)));
		}
		// the hand's frames: the kick of the last shot (frames 1-6 at 15 per second like the torso attack it is
		// synced to, then one more frame back to the rest frame 0), lowering (6-11) and raising (11-15) while
		// switching, else at rest. The machinegun's and plasma gun's kick frames do not end at the rest pose, so
		// the way back is blended instead of jumping. The lightning gun does not kick (Quake Live: the gun stays
		// still while the beam is on).
		int32 FrameA = 0, FrameB = 0;
		float FrameLerp = 0.f;
		const QMove::PlayerMoveState& VS = Movement->GetViewState();
		const QMove::MoveSettings& MS = Movement->GetSettings();
		const double SinceShot = FPlatformTime::Seconds() - ViewFireSeconds;
		auto Between = [&](float From, float Span, float T)
		{
			const float F = From + Span * FMath::Clamp(T, 0.f, 1.f);
			FrameA = FMath::FloorToInt32(F);
			FrameB = FrameA + 1;
			FrameLerp = F - FrameA;
		};
		if (WeaponState == QMove::WeaponState::Dropping && MS.WeaponDropTime > 0.f)
		{
			Between(6.f, 5.f, 1.f - static_cast<float>(VS.WeaponTime) / MS.WeaponDropTime);
		}
		else if (WeaponState == QMove::WeaponState::Raising && MS.WeaponRaiseTime > 0.f)
		{
			Between(11.f, 4.f, 1.f - static_cast<float>(VS.WeaponTime) / MS.WeaponRaiseTime);
		}
		else if (SinceShot >= 0.0 && SinceShot < 0.4 && Weapon != static_cast<uint8>(QMove::Weapon::LightningGun))
		{
			const float F = static_cast<float>(SinceShot) * 15.f;
			if (F < 5.f)
			{
				Between(1.f, 5.f, F / 5.f);
			}
			else
			{
				FrameA = 6;
				FrameB = 0;
				FrameLerp = FMath::Clamp(F - 5.f, 0.f, 1.f);
			}
		}
		FTransform GunPlace = FTransform::Identity;
		if (QuakeHand.IsValid() && QuakeHand->NumFrames > 0)
		{
			const int32 Last = QuakeHand->NumFrames - 1;
			QLMd3::LerpTag(*QuakeHand, TEXT("tag_weapon"), FMath::Clamp(FrameA, 0, Last), FMath::Clamp(FrameB, 0, Last), FrameLerp, GunPlace);
		}
		// Quake III lowers the gun 0.2 u per degree of field of view above 90 (cg_fov); cg_gunX / Y / Z move it
		const float FovOffset = QLCvars::Fov() > 90.f ? -0.2f * (QLCvars::Fov() - 90.f) : 0.f;
		// cg_drawGun 1 and 3 bob while running (cg_bob), 2 holds the gun still
		const bool bBob = QLCvars::DrawGunMode() != 2;
		QuakeViewModel->SetRelativeLocationAndRotation((GunPlace.GetTranslation() + FVector(0.0, 0.0, FovOffset) + QLCvars::GunOffset() + (bBob ? GunBobOffset : FVector::ZeroVector)) * QL::UnitScale * GunScale(),
			bBob ? GunBobRotation.Quaternion() * GunPlace.GetRotation() : GunPlace.GetRotation());
		QuakeViewModel->SetRelativeScale3D(FVector(GunScale()));
		// lit by the map's light grid at the eye, like the players
		if (QuakeGun.IsValid())
		{
			const FQLModelLight Light = FQLLightGrid::Get().Sample(Camera->GetComponentLocation());
			QLMd3::ApplyLight(QuakeViewModel, *QuakeGun, QuakeGunSections, Light);
			if (QuakeBarrelModel.IsValid() && bQuakeBarrel)
			{
				QLMd3::ApplyLight(QuakeBarrel, *QuakeBarrelModel, QuakeBarrelSections, Light);
			}
		}
		return;
	}
	// size in Quake units: length, width, height (placeholder shapes, real models in pass 12)
	static const FVector Sizes[] = {
		FVector(0.0), FVector(8.0, 6.0, 4.0), FVector(16.0, 2.5, 3.0), FVector(18.0, 4.0, 3.0), FVector(16.0, 5.0, 5.0),
		FVector(22.0, 5.0, 5.0), FVector(18.0, 3.5, 3.5), FVector(26.0, 2.5, 3.0), FVector(16.0, 4.5, 4.0),
	};
	const int32 Index = FMath::Clamp<int32>(Weapon, 1, 8);
	if (ShownViewModelWeapon != Weapon)
	{
		ShownViewModelWeapon = Weapon;
		ViewModel->SetRelativeScale3D(Sizes[Index] * QL::UnitScale / 100.0);
		ViewModel->SetMaterial(0, QLFx::ColorMaterial(this, QLFx::WeaponColor(Weapon)));
	}
	// lowered while switching (pmove_WeaponDropTime / RaiseTime), fixed otherwise (no sway, no bob on aim)
	const double Forward = 10.0 + Sizes[Index].X * 0.5;
	ViewModel->SetRelativeLocation(FVector(Forward, 7.0, bSwitching ? -12.0 : -6.0) * QL::UnitScale);
}

void AQLPawn::UpdateBody(float Yaw, bool bVisible)
{
	// the Quake Live model replaces the box when there is one (invisible it shimmers, the box is hidden)
	const bool bModel = PlayerModel && PlayerModel->IsReady();
	if ((Combat && Combat->IsGibbed()) || (bInvisible && !bModel) || bHiddenForLocalView)
	{
		bVisible = false;
	}
	if (PlayerModel)
	{
		PlayerModel->SetModelVisible(bModel && bVisible);
	}
	bVisible = bVisible && !bModel;
	const FVector Extent = PlayerBox->GetUnscaledBoxExtent();
	Body->SetRelativeScale3D(Extent / 50.f);
	Body->SetWorldRotation(FRotator(0.f, Yaw, 0.f));
	if (Body->IsVisible() != bVisible)
	{
		Body->SetVisibility(bVisible);
	}
}

FString AQLPawn::GetSoundModel() const
{
	// the model the player is shown with (forced models change the voice too, like Quake Live)
	FString Name = PlayerModel ? PlayerModel->GetModelName() : FString();
	if (Name.IsEmpty())
	{
		Name = IsLocallyControlled() ? QLCvars::OwnModel() : FString(TEXT("sarge"));
	}
	Name.Split(TEXT("/"), &Name, nullptr);
	return Name.ToLower();
}

FString AQLPawn::GetFootsteps() const
{
	return PlayerModel ? PlayerModel->GetFootsteps() : FString();
}

void AQLPawn::UpdateFog()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(QLUpdateFog);
	if (GetNetMode() != NM_DedicatedServer)
	{
		AQLBspMap::UpdateActorFog(this, GetActorLocation(), bFogged);
	}
}

void AQLPawn::UpdateRaceCollision()
{
	const AQLGameState* GameState = GetWorld() ? GetWorld()->GetGameState<AQLGameState>() : nullptr;
	// race (Quake Live's race factory: pmove_noPlayerClip 1) or pmove_noPlayerClip: players pass through each other
	const bool bOff = (GameState && GameState->IsRace()) || (Movement && Movement->GetSettings().NoPlayerClip != 0.f);
	if (bOff != bRaceCollisionOff && PlayerBox)
	{
		bRaceCollisionOff = bOff;
		PlayerBox->SetCollisionResponseToChannel(QL::PlayerMoveChannel, bOff ? ECR_Ignore : ECR_Block);
	}
}
