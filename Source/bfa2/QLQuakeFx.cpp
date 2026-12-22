#include "QLQuakeFx.h"
#include "TimerManager.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/PointLightComponent.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "QLMeshComponent.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLEffects.h"
#include "QLLightGrid.h"
#include "QLMd3.h"
#include "QLQuakeFS.h"
#include "QLQuakeSounds.h"
#include "QLShotTrace.h"
#include "QMoveTypes.h"

namespace
{
	TAutoConsoleVariable<float> CVarFxFreeze(TEXT("fx_freeze"), 0.f,
		TEXT("Test: weapon effects stop aging at this many seconds (0 = off), so they can be looked at."));

	// Each layer of the shader as its own section with the same geometry; false if the shader's image is missing.
	bool AddShaderSections(UQLMeshComponent* Mesh, UObject* Outer, const FString& ShaderName, const TArray<FVector>& Vertices,
		const TArray<FVector2D>& UVs, const TArray<int32>& Indices, double TimeOffset, TArray<FQ3Layer>* OutLayers,
		TArray<TObjectPtr<UMaterialInstanceDynamic>>* OutMaterials, const TArray<FColor>* InColors = nullptr)
	{
		FQLQuakeAssets& Assets = FQLQuakeAssets::Get();
		const FQ3Shader Shader = Assets.FindShader(ShaderName);
		if (Shader.Layers.Num() == 0 || !Assets.LoadQuakeImage(Shader.Layers[0].Image, Shader.Layers[0].bClamp))
		{
			return false;
		}
		TArray<FVector> Normals;
		Normals.Init(FVector::ForwardVector, Vertices.Num());
		TArray<FColor> Colors;
		if (InColors && InColors->Num() == Vertices.Num())
		{
			Colors = *InColors;
		}
		else
		{
			Colors.Init(FColor::White, Vertices.Num());
		}
		const float Brightness = QLQuakeFx::Brightness();
		for (const FQ3Layer& Layer : Shader.Layers)
		{
			const int32 Section = Mesh->GetNumSections();
			Mesh->CreateMeshSection(Section, Vertices, Indices, Normals, UVs, Colors, TArray<FProcMeshTangent>(), false);
			UMaterialInstanceDynamic* Material = Assets.MakeLayerMaterial(Outer, Layer, nullptr, Brightness, TimeOffset);
			Mesh->SetMaterial(Section, Material);
			if (OutLayers)
			{
				OutLayers->Add(Layer);
			}
			if (OutMaterials)
			{
				OutMaterials->Add(Material);
			}
		}
		return true;
	}

	// A square of half size R (Quake units) in the local YZ plane, normal +X; seen from +X the texture is upright
	// (local +Y is the viewer's left).
	void Square(float R, TArray<FVector>& V, TArray<FVector2D>& UV, TArray<int32>& I)
	{
		const double S = R * QL::UnitScale;
		const int32 Base = V.Num();
		V.Append({ FVector(0.0, S, S), FVector(0.0, -S, S), FVector(0.0, -S, -S), FVector(0.0, S, -S) });
		UV.Append({ FVector2D(0.0, 0.0), FVector2D(1.0, 0.0), FVector2D(1.0, 1.0), FVector2D(0.0, 1.0) });
		I.Append({ Base, Base + 1, Base + 2, Base, Base + 2, Base + 3 });
	}


	// A sprite as a grid whose vertex colors fade to black toward the round edge: the explosion images are JPEGs with
	// faint noise up to their border, which the brightness lifts into a visible square (additive: black = nothing)
	void FadedSquare(float R, TArray<FVector>& V, TArray<FVector2D>& UV, TArray<int32>& I, TArray<FColor>& Colors)
	{
		constexpr int32 N = 8;
		const double S = R * QL::UnitScale;
		for (int32 Y = 0; Y <= N; ++Y)
		{
			for (int32 X = 0; X <= N; ++X)
			{
				const double U = static_cast<double>(X) / N, W = static_cast<double>(Y) / N;
				V.Add(FVector(0.0, S * (1.0 - 2.0 * U), S * (1.0 - 2.0 * W)));
				UV.Add(FVector2D(U, W));
				const double Radius = FVector2D(U * 2.0 - 1.0, W * 2.0 - 1.0).Size();
				const double Fade = FMath::SmoothStep(0.0, 1.0, FMath::Clamp((1.0 - Radius) / 0.35, 0.0, 1.0));
				const uint8 C = static_cast<uint8>(FMath::RoundToInt32(Fade * 255.0));
				Colors.Add(FColor(C, C, C, C));
			}
		}
		for (int32 Y = 0; Y < N; ++Y)
		{
			for (int32 X = 0; X < N; ++X)
			{
				const int32 A = Y * (N + 1) + X;
				I.Append({ A, A + 1, A + N + 2, A, A + N + 2, A + N + 1 });
			}
		}
	}

	// The viewer's left and up, rolled by Roll degrees.
	void ViewAxes(const UWorld* World, float Roll, FVector& Left, FVector& Up)
	{
		FVector Location;
		FRotator Rotation;
		if (!QLQuakeFx::CameraView(World, Location, Rotation))
		{
			Rotation = FRotator::ZeroRotator;
		}
		const FRotationMatrix M(Rotation);
		const FVector L = -M.GetScaledAxis(EAxis::Y);
		const FVector U = M.GetScaledAxis(EAxis::Z);
		const float C = FMath::Cos(FMath::DegreesToRadians(Roll));
		const float S = FMath::Sin(FMath::DegreesToRadians(Roll));
		Left = L * C + U * S;
		Up = U * C - L * S;
	}

	// A model's +X along the surface normal (Quake III explosion models stand out of the wall), turned by a
	// random roll around it.
	FQuat SurfaceRotation(const FVector& Normal)
	{
		return FRotationMatrix::MakeFromX(Normal).ToQuat() * FQuat(FVector::XAxisVector, FMath::FRandRange(0.f, 2.f * PI));
	}

	// The nearest surface within 32 u around Pos (rockets and plasma go off a little in front of the wall).
	bool NearestSurface(UWorld* World, const FVector& Pos, FVector& OutPos, FVector& OutNormal)
	{
		FQLShotTraceProvider Shot(World);
		const QMove::Vec3 Center = QL::ToQuake(Pos);
		const QMove::Vec3 Dirs[] = { QMove::Vec3(1.f, 0.f, 0.f), QMove::Vec3(-1.f, 0.f, 0.f), QMove::Vec3(0.f, 1.f, 0.f), QMove::Vec3(0.f, -1.f, 0.f),
			QMove::Vec3(0.f, 0.f, 1.f), QMove::Vec3(0.f, 0.f, -1.f) };
		QMove::TraceResult Best;
		for (const QMove::Vec3& Dir : Dirs)
		{
			QMove::TraceResult Hit;
			Shot.Trace(Hit, Center, Center + Dir * 32.f, QMove::Vec3(), QMove::Vec3());
			if (!Hit.bStartSolid && Hit.Fraction < Best.Fraction)
			{
				Best = Hit;
			}
		}
		if (Best.Fraction >= 1.f)
		{
			return false; // in the air
		}
		OutPos = QL::ToUE(Best.EndPos);
		OutNormal = QL::ToUEDir(Best.Normal).GetSafeNormal();
		return !OutNormal.IsNearlyZero();
	}

	template <typename T>
	T* SpawnFx(UWorld* World, const FVector& Location)
	{
		if (!World || World->GetNetMode() == NM_DedicatedServer || !FApp::CanEverRender())
		{
			return nullptr;
		}
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		return World->SpawnActor<T>(T::StaticClass(), FTransform(Location), Params);
	}
}

// -------------------------------------------------------------------------------------------------
// Effect actor

AQLQuakeEffect::AQLQuakeEffect()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;
	SetReplicates(false);
	Mesh = CreateDefaultSubobject<UQLMeshComponent>(TEXT("Mesh"));
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetCastShadow(false);
	RootComponent = Mesh;
	Light = CreateDefaultSubobject<UPointLightComponent>(TEXT("Light"));
	Light->SetupAttachment(Mesh);
	Light->SetCastShadows(false);
	Light->SetIntensity(0.f);
	Light->SetVisibility(false);
}

bool AQLQuakeEffect::AddShader(const FString& ShaderName, const TArray<FVector>& Vertices, const TArray<FVector2D>& UVs, const TArray<int32>& Indices)
{
	return AddShaderSections(Mesh, this, ShaderName, Vertices, UVs, Indices, GetWorld()->GetTimeSeconds(), &Layers, &Materials);
}

bool AQLQuakeEffect::InitSprite(const FString& ShaderName, float RadiusU, float InRoll)
{
	Kind = EQLQuakeFxKind::Sprite;
	Radius = RadiusU;
	Roll = InRoll;
	TArray<FVector> V;
	TArray<FVector2D> UV;
	TArray<int32> I;
	TArray<FColor> Colors;
	FadedSquare(1.f, V, UV, I, Colors);
	if (!AddShaderSections(Mesh, this, ShaderName, V, UV, I, GetWorld()->GetTimeSeconds(), &Layers, &Materials, &Colors))
	{
		return false;
	}
	// soft where the sprite dips into a wall or the floor (no hard straight cut)
	for (UMaterialInstanceDynamic* Material : Materials)
	{
		if (Material)
		{
			Material->SetScalarParameterValue(TEXT("SoftDepth"), RadiusU * 0.4f * QL::UnitScale);
		}
	}
	SetActorScale3D(FVector(Radius * StretchNow()));
	SetActorRotation(QLQuakeFx::FacingCamera(GetWorld(), Roll));
	UpdateTint();
	return true;
}

bool AQLQuakeEffect::InitBeam(const FString& ShaderName, const FVector& End, float WidthU, float RepeatU, int32 Strips)
{
	Kind = EQLQuakeFxKind::Beam;
	BeamEnd = End;
	BeamWidth = WidthU;
	BeamRepeat = RepeatU;
	BeamStrips = FMath::Clamp(Strips, 1, 8);
	TArray<FVector> V;
	V.Init(FVector::ZeroVector, 4 * BeamStrips);
	TArray<FVector2D> UV;
	UV.Init(FVector2D::ZeroVector, 4 * BeamStrips);
	TArray<int32> I;
	for (int32 S = 0; S < BeamStrips; ++S)
	{
		I.Append({ S * 4, S * 4 + 1, S * 4 + 2, S * 4, S * 4 + 2, S * 4 + 3 });
	}
	if (!AddShader(ShaderName, V, UV, I))
	{
		return false;
	}
	UpdateBeam();
	UpdateTint();
	return true;
}

bool AQLQuakeEffect::InitDiscs(const FString& ShaderName, const TArray<FVector>& Points, float RadiusU)
{
	Kind = EQLQuakeFxKind::Discs;
	FVector Left, Up;
	ViewAxes(GetWorld(), 0.f, Left, Up);
	Left *= RadiusU * QL::UnitScale;
	Up *= RadiusU * QL::UnitScale;
	const FVector Origin = GetActorLocation();
	TArray<FVector> V;
	TArray<FVector2D> UV;
	TArray<int32> I;
	for (const FVector& P : Points)
	{
		const FVector C = P - Origin;
		const int32 Base = V.Num();
		V.Append({ C + Left + Up, C - Left + Up, C - Left - Up, C + Left - Up });
		UV.Append({ FVector2D(0.0, 0.0), FVector2D(1.0, 0.0), FVector2D(1.0, 1.0), FVector2D(0.0, 1.0) });
		I.Append({ Base, Base + 1, Base + 2, Base, Base + 2, Base + 3 });
	}
	if (V.Num() == 0 || !AddShader(ShaderName, V, UV, I))
	{
		return false;
	}
	UpdateTint();
	return true;
}

bool AQLQuakeEffect::InitModel(const FString& ModelPath, const FString& ShaderOverride, float Scale)
{
	Kind = EQLQuakeFxKind::Model;
	const TSharedPtr<const FQLMd3> Model = FQLMd3::Load(ModelPath);
	if (!Model.IsValid())
	{
		return false;
	}
	const int32 Added = QLMd3::AddToMesh(Mesh, *Model, 0, FTransform(FQuat::Identity, FVector::ZeroVector, FVector(Scale)), this,
		QLQuakeFx::Brightness(), ShaderOverride, GetWorld()->GetTimeSeconds(), &Layers);
	for (int32 Section = 0; Section < Mesh->GetNumSections(); ++Section)
	{
		Materials.Add(Cast<UMaterialInstanceDynamic>(Mesh->GetMaterial(Section)));
	}
	const float Stretch = StretchNow();
	if (Stretch != 1.f)
	{
		SetActorScale3D(FVector(1.0, Stretch, Stretch)); // tcMod stretch from the first frame on (see Tick)
	}
	UpdateTint();
	return Added > 0;
}

bool AQLQuakeEffect::InitMark(const FString& ImagePath, bool bDarken, const FVector& Normal, float RadiusU, float InRoll)
{
	Kind = EQLQuakeFxKind::Mark;
	FQLQuakeAssets& Assets = FQLQuakeAssets::Get();
	UTexture2D* Texture = bDarken ? Assets.LoadDarkenImage(ImagePath) : Assets.LoadQuakeImage(ImagePath, true);
	if (!Texture)
	{
		return false;
	}
	FQ3Layer Layer;
	Layer.Image = ImagePath;
	Layer.Blend = EQ3Blend::Translucent;
	Layer.bClamp = true;
	Layer.bLit = false;
	Layer.bEntityColor = !bDarken;
	TArray<FVector> V;
	TArray<FVector2D> UV;
	TArray<int32> I;
	Square(RadiusU, V, UV, I);
	TArray<FVector> Normals;
	Normals.Init(FVector::ForwardVector, V.Num());
	TArray<FColor> Colors;
	Colors.Init(FColor::White, V.Num());
	Mesh->CreateMeshSection(0, V, I, Normals, UV, Colors, TArray<FProcMeshTangent>(), false);
	UMaterialInstanceDynamic* Material = Assets.MakeLayerMaterial(this, Layer, nullptr, QLQuakeFx::Brightness(), GetWorld()->GetTimeSeconds());
	Material->SetTextureParameterValue(TEXT("Base"), Texture);
	Mesh->SetMaterial(0, Material);
	Layers.Add(Layer);
	Materials.Add(Material);
	// a hair in front of the wall, turned by Roll around the normal
	SetActorLocationAndRotation(GetActorLocation() + Normal * (0.3 * QL::UnitScale),
		FRotationMatrix::MakeFromX(Normal).ToQuat() * FQuat(FVector::XAxisVector, FMath::DegreesToRadians(InRoll)));
	UpdateTint();
	return true;
}

void AQLQuakeEffect::SetLife(float Seconds, float InFadeSeconds)
{
	Life = FMath::Max(Seconds, 0.001f);
	FadeSeconds = InFadeSeconds;
	UpdateTint();
}

void AQLQuakeEffect::SetLight(const FLinearColor& LightColor, float RadiusU, float Intensity)
{
	if (!QLCvars::DynamicLight())
	{
		Intensity = 0.f; // r_dynamicLight 0
	}
	LightIntensity = Intensity;
	// r_ue5Graphics: the big lights (explosions, rockets) throw shadows on the lit surfaces; small ones (plasma) not
	Light->SetCastShadows(QLCvars::UE5Graphics() > 0 && RadiusU >= 200.f);
	Light->SetLightColor(LightColor);
	Light->SetAttenuationRadius(RadiusU * QL::UnitScale);
	Light->SetIntensity(Intensity);
	Light->SetVisibility(Intensity > 0.f);
}

void AQLQuakeEffect::SetBeam(const FVector& Start, const FVector& End)
{
	SetActorLocation(Start);
	BeamEnd = End;
	UpdateBeam();
}

void AQLQuakeEffect::UpdateBeam()
{
	const FVector Start = GetActorLocation();
	const FVector Delta = BeamEnd - Start;
	const double Length = Delta.Size();
	const FVector Dir = Length > 0.01 ? Delta / Length : FVector::ForwardVector;
	// the strip lies across the line from the closest point of the beam to the camera
	FVector CamLocation;
	FRotator CamRotation;
	FVector ToCamera = FVector::UpVector;
	if (QLQuakeFx::CameraView(GetWorld(), CamLocation, CamRotation))
	{
		const double Along = FMath::Clamp(FVector::DotProduct(CamLocation - Start, Dir), 0.0, Length);
		ToCamera = CamLocation - (Start + Dir * Along);
	}
	FVector Side = FVector::CrossProduct(Dir, ToCamera).GetSafeNormal();
	if (Side.IsNearlyZero())
	{
		Side = FVector::CrossProduct(Dir, FVector::UpVector).GetSafeNormal();
		if (Side.IsNearlyZero())
		{
			Side = FVector::RightVector;
		}
	}
	const double U = BeamRepeat > 0.f ? Length / (BeamRepeat * QL::UnitScale) : 1.0;
	// the first strip faces the camera; more strips (the lightning bolt) are turned around the beam by
	// 180 / N degrees each, so the bolt's strands cross at different angles like Quake's
	TArray<FVector> V;
	TArray<FVector2D> UV;
	TArray<FVector> Normals;
	for (int32 S = 0; S < BeamStrips; ++S)
	{
		const FVector Across = Side.RotateAngleAxis(180.0 * S / BeamStrips, Dir) * (BeamWidth * 0.5 * QL::UnitScale);
		const FVector Normal = FVector::CrossProduct(Across, Dir).GetSafeNormal();
		V.Append({ Across, Delta + Across, Delta - Across, -Across });
		UV.Append({ FVector2D(0.0, 0.0), FVector2D(U, 0.0), FVector2D(U, 1.0), FVector2D(0.0, 1.0) });
		Normals.Append({ Normal, Normal, Normal, Normal });
	}
	TArray<FColor> Colors;
	Colors.Init(FColor::White, V.Num());
	for (int32 Section = 0; Section < Mesh->GetNumSections(); ++Section)
	{
		Mesh->UpdateMeshSection(Section, V, Normals, UV, Colors, TArray<FProcMeshTangent>());
	}
}

void AQLQuakeEffect::UpdateTint()
{
	float Fade = FadeSeconds > 0.f ? FMath::Clamp((Life - Age) / FadeSeconds, 0.f, 1.f) : 1.f;
	if (FadeInSeconds > 0.f)
	{
		Fade *= FMath::Clamp(Age / FadeInSeconds, 0.f, 1.f);
	}
	for (int32 I = 0; I < Materials.Num() && I < Layers.Num(); ++I)
	{
		if (!Materials[I])
		{
			continue;
		}
		const FQ3Layer& Layer = Layers[I];
		FLinearColor Tint = Layer.bEntityColor ? Color : FLinearColor::White;
		// alphaGen wave runs on the effect's own clock (the explosion starts at the first frame)
		float Alpha = Layer.bAlphaWave ? FMath::Clamp(Layer.WaveAt(Age), 0.f, 1.f) : 1.f;
		if (Layer.bEntityColor)
		{
			Alpha *= Color.A; // alphaGen vertex / entity: the effect's opacity (smoke)
		}
		if (Layer.Blend == EQ3Blend::Additive)
		{
			Tint.R *= Fade;
			Tint.G *= Fade;
			Tint.B *= Fade;
		}
		else if (Layer.Blend == EQ3Blend::Translucent)
		{
			Alpha *= Fade;
		}
		Tint.A = Alpha;
		Materials[I]->SetVectorParameterValue(TEXT("Tint"), Tint);
	}
}

float AQLQuakeEffect::StretchNow() const
{
	for (const FQ3Layer& Layer : Layers)
	{
		if (Layer.bStretch)
		{
			return Layer.StretchAt(Age);
		}
	}
	return 1.f;
}

void AQLQuakeEffect::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const float OldAge = Age;
	const float Freeze = CVarFxFreeze.GetValueOnGameThread();
	if (Freeze > 0.f)
	{
		// test: stop at that age and stay
		Age = FMath::Min(Age + DeltaSeconds, Freeze);
		Life = FMath::Max(Life, Freeze + 1.f);
	}
	else
	{
		Age += DeltaSeconds;
	}
	++Ticks;
	// shown for at least one rendered frame, even if shorter than a frame (muzzle flashes)
	if (Age >= Life && Ticks > 1)
	{
		Destroy();
		return;
	}
	// flying pieces (sparks, rising smoke)
	const float Step = Age - OldAge;
	if (Step > 0.f && (!Velocity.IsZero() || Gravity != 0.f))
	{
		Velocity.Z -= Gravity * Step;
		AddActorWorldOffset(Velocity * Step);
	}
	const float Alpha = FMath::Clamp(Age / Life, 0.f, 1.f);
	// a sprite certainly outside the picture is not turned to the camera (every moved mesh is entered into the
	// renderer's scene anew; performance, user 23.11.): coming into view it is turned in that same frame
	const double SpriteReach = FMath::Max(Radius, EndRadius) * FMath::Max(StretchNow(), 1.f) * 1.5 * QL::UnitScale;
	if (Kind == EQLQuakeFxKind::Sprite && QLQuakeFx::MaybeInView(GetWorld(), GetActorLocation(), SpriteReach))
	{
		SetActorRotation(QLQuakeFx::FacingCamera(GetWorld(), Roll));
		const float Stretch = StretchNow();
		if (EndRadius >= 0.f || Stretch != 1.f)
		{
			SetActorScale3D(FVector((EndRadius >= 0.f ? FMath::Lerp(Radius, EndRadius, Alpha) : Radius) * Stretch));
		}
	}
	else if (Kind == EQLQuakeFxKind::Model)
	{
		// tcMod stretch (the plasma explosion: 50 - 70 % of the ring model, 8 times a second): the model is
		// scaled across its axis instead (the image is clamped, so the rest of the model stays empty)
		const float Stretch = StretchNow();
		if (Stretch != 1.f)
		{
			SetActorScale3D(FVector(1.0, Stretch, Stretch));
		}
	}
	else if (Kind == EQLQuakeFxKind::Beam)
	{
		UpdateBeam();
	}
	UpdateTint();
	if (LightIntensity > 0.f)
	{
		Light->SetIntensity(LightIntensity * (1.f - Alpha));
	}
	// a mark on a wall (bullet hole, burn mark, blood) lies still for seconds before it fades: until shortly before the
	// fade 4 ticks a second are enough (the next tick gets the whole time since the last one, the fade stays exact).
	// Performance (user 23.11.: "more fps"): most of the effects alive in a match are such marks.
	if (bStillMark && Kind == EQLQuakeFxKind::Mark && Freeze <= 0.f && LightIntensity <= 0.f && Velocity.IsZero() && Gravity == 0.f)
	{
		bool bWaves = false;
		for (const FQ3Layer& Layer : Layers)
		{
			bWaves |= Layer.bAlphaWave || Layer.bStretch;
		}
		const float WakeAt = Life - FadeSeconds - 0.3f;
		const float Interval = (!bWaves && Age >= FadeInSeconds && Age < WakeAt) ? FMath::Min(0.25f, WakeAt - Age) : 0.f;
		if (FMath::Abs(PrimaryActorTick.TickInterval - Interval) > 0.02f || (Interval == 0.f) != (PrimaryActorTick.TickInterval == 0.f))
		{
			SetActorTickInterval(Interval);
		}
	}
}

// -------------------------------------------------------------------------------------------------
// Smoke trail

AQLQuakeTrail::AQLQuakeTrail()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;
	SetReplicates(false);
	Mesh = CreateDefaultSubobject<UQLMeshComponent>(TEXT("Mesh"));
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetCastShadow(false);
	RootComponent = Mesh;
}

bool AQLQuakeTrail::Init(AActor* InSource, const FString& ShaderName, float InInterval, float InPuffLife, float StartRadiusU, float EndRadiusU, float InAlpha)
{
	FQLQuakeAssets& Assets = FQLQuakeAssets::Get();
	const FQ3Shader Shader = Assets.FindShader(ShaderName);
	if (!InSource || Shader.Layers.Num() == 0 || !Assets.LoadQuakeImage(Shader.Layers[0].Image, Shader.Layers[0].bClamp))
	{
		return false;
	}
	for (const FQ3Layer& Layer : Shader.Layers)
	{
		Materials.Add(Assets.MakeLayerMaterial(this, Layer, nullptr, QLQuakeFx::Brightness()));
	}
	NumLayers = Shader.Layers.Num();
	Source = InSource;
	Interval = FMath::Max(InInterval, 0.005f);
	PuffLife = FMath::Max(InPuffLife, 0.05f);
	StartRadius = StartRadiusU;
	EndRadius = EndRadiusU;
	Alpha = InAlpha;
	LastSourcePos = InSource->GetActorLocation();
	LastSourceTime = GetWorld()->GetTimeSeconds();
	NextPuff = LastSourceTime;
	SetActorLocation(FVector::ZeroVector);
	return true;
}

void AQLQuakeTrail::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const double Now = GetWorld()->GetTimeSeconds();
	if (const AActor* Src = Source.Get())
	{
		// puffs at even times along the path the source took since the last frame
		const FVector Pos = Src->GetActorLocation();
		// a jump (a projectile through a teleporter): no smoke along a way it did not fly
		if (FVector::Dist(LastSourcePos, Pos) > 400.0 * QL::UnitScale)
		{
			LastSourcePos = Pos;
		}
		const double Span = Now - LastSourceTime;
		while (NextPuff <= Now)
		{
			const double T = Span > 1e-6 ? FMath::Clamp((NextPuff - LastSourceTime) / Span, 0.0, 1.0) : 1.0;
			Puffs.Add({ FMath::Lerp(LastSourcePos, Pos, T), NextPuff, FMath::FRandRange(0.f, 360.f) });
			NextPuff += Interval;
		}
		LastSourcePos = Pos;
		LastSourceTime = Now;
	}
	Puffs.RemoveAll([&](const FPuff& P) { return Now - P.Birth >= PuffLife; });
	if (!Source.IsValid() && Puffs.Num() == 0)
	{
		Destroy();
		return;
	}

	FVector Left, Up;
	ViewAxes(GetWorld(), 0.f, Left, Up);
	TArray<FVector> V;
	TArray<FVector2D> UV;
	TArray<FColor> Colors;
	TArray<int32> I;
	TArray<FVector> Normals;
	const FVector Normal = FVector::CrossProduct(Up, Left);
	for (const FPuff& P : Puffs)
	{
		const float T = static_cast<float>((Now - P.Birth) / PuffLife);
		const double R = FMath::Lerp(StartRadius, EndRadius, T) * QL::UnitScale;
		const float C = FMath::Cos(FMath::DegreesToRadians(P.Roll));
		const float S = FMath::Sin(FMath::DegreesToRadians(P.Roll));
		const FVector L = (Left * C + Up * S) * R;
		const FVector U = (Up * C - Left * S) * R;
		const int32 Base = V.Num();
		V.Append({ P.Pos + L + U, P.Pos - L + U, P.Pos - L - U, P.Pos + L - U });
		UV.Append({ FVector2D(0.0, 0.0), FVector2D(1.0, 0.0), FVector2D(1.0, 1.0), FVector2D(0.0, 1.0) });
		const FColor Color(255, 255, 255, static_cast<uint8>(FMath::Clamp(Alpha * (1.f - T), 0.f, 1.f) * 255.f));
		Colors.Append({ Color, Color, Color, Color });
		Normals.Append({ Normal, Normal, Normal, Normal });
		I.Append({ Base, Base + 1, Base + 2, Base, Base + 2, Base + 3 });
	}
	for (int32 Layer = 0; Layer < NumLayers; ++Layer)
	{
		if (BuiltPuffs == Puffs.Num())
		{
			Mesh->UpdateMeshSection(Layer, V, Normals, UV, Colors, TArray<FProcMeshTangent>());
		}
		else
		{
			Mesh->CreateMeshSection(Layer, V, I, Normals, UV, Colors, TArray<FProcMeshTangent>(), false);
			Mesh->SetMaterial(Layer, Materials[Layer]);
		}
	}
	BuiltPuffs = Puffs.Num();
}

// -------------------------------------------------------------------------------------------------
// Effects

namespace QLQuakeFx
{
	bool Available()
	{
		return FQLQuakeAssets::Get().FindShader(TEXT("rocketexplosion")).bFromScript;
	}

	float Brightness()
	{
		return FMath::Pow(2.f, QLCvars::Exposure());
	}

	bool CameraView(const UWorld* World, FVector& Location, FRotator& Rotation)
	{
		const APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
		if (!PC || !PC->PlayerCameraManager)
		{
			return false;
		}
		Location = PC->PlayerCameraManager->GetCameraLocation();
		Rotation = PC->PlayerCameraManager->GetCameraRotation();
		return true;
	}

	FQuat FacingCamera(const UWorld* World, float Roll)
	{
		FVector Left, Up;
		ViewAxes(World, Roll, Left, Up);
		// local +X toward the viewer, +Y to the viewer's left, +Z up
		return FMatrix(FVector::CrossProduct(Left, Up), Left, Up, FVector::ZeroVector).ToQuat();
	}

	bool MaybeInView(const UWorld* World, const FVector& Center, double Radius)
	{
		// the view is read once per frame for everything that asks
		static uint64 CachedFrame = MAX_uint64;
		static TWeakObjectPtr<const UWorld> CachedWorld;
		static bool bHaveView = false;
		static FVector Eye = FVector::ZeroVector;
		static FVector Forward = FVector::ForwardVector;
		static double HalfAngle = UE_DOUBLE_PI;
		if (CachedFrame != GFrameCounter || CachedWorld.Get() != World)
		{
			CachedFrame = GFrameCounter;
			CachedWorld = World;
			bHaveView = false;
			const APlayerController* Local = World ? World->GetFirstPlayerController() : nullptr;
			if (Local && Local->PlayerCameraManager)
			{
				const FMinimalViewInfo& View = Local->PlayerCameraManager->GetCameraCacheView();
				FVector2D Size(16.0, 9.0);
				if (const UGameViewportClient* Viewport = World->GetGameViewport())
				{
					Viewport->GetViewportSize(Size);
				}
				const double Aspect = Size.Y > 1.0 ? FMath::Max(Size.X / Size.Y, 0.1) : 16.0 / 9.0;
				// horizontal FOV (the cameras keep the X FOV), the vertical one from the picture's shape; the cone
				// reaches the corners of the picture
				const double TanH = FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(static_cast<double>(View.FOV), 1.0, 170.0) * 0.5));
				const double TanV = TanH / Aspect;
				HalfAngle = FMath::Atan(FMath::Sqrt(TanH * TanH + TanV * TanV)) + FMath::DegreesToRadians(20.0);
				Eye = View.Location;
				Forward = View.Rotation.Vector();
				bHaveView = View.FOV > 0.f && View.ProjectionMode == ECameraProjectionMode::Perspective;
			}
		}
		if (!bHaveView)
		{
			return true;
		}
		const FVector ToCenter = Center - Eye;
		const double Distance = ToCenter.Size();
		if (Distance <= Radius)
		{
			return true;
		}
		const double Angle = FMath::Acos(FMath::Clamp(FVector::DotProduct(ToCenter / Distance, Forward), -1.0, 1.0));
		return Angle <= HalfAngle + FMath::Asin(Radius / Distance);
	}

	FLinearColor FlashLightColor(uint8 Weapon)
	{
		switch (static_cast<QMove::Weapon>(Weapon))
		{
		case QMove::Weapon::Machinegun:
		case QMove::Weapon::Shotgun: return FLinearColor(1.f, 1.f, 0.f);
		case QMove::Weapon::GrenadeLauncher: return FLinearColor(1.f, 0.7f, 0.f);
		case QMove::Weapon::RocketLauncher: return FLinearColor(1.f, 0.75f, 0.f);
		case QMove::Weapon::LightningGun:
		case QMove::Weapon::PlasmaGun: return FLinearColor(0.6f, 0.6f, 1.f);
		case QMove::Weapon::Railgun: return FLinearColor(1.f, 0.5f, 0.f);
		default: return FLinearColor(0.6f, 0.6f, 1.f);
		}
	}

	namespace
	{
		// Quake III (CG_MakeExplosion): an explosion sprite sits 16 units out from the wall it hit
		void OffWall(UWorld* World, AActor* Fx, const FVector& Pos)
		{
			FVector SurfacePos, Normal;
			if (Fx && NearestSurface(World, Pos, SurfacePos, Normal))
			{
				Fx->SetActorLocation(Pos + Normal * (16.0 * QL::UnitScale));
			}
		}
	}

	bool Explosion(UWorld* World, uint8 Weapon, const FVector& Pos)
	{
		if (!Available())
		{
			return false;
		}
		AQLQuakeEffect* Fx = SpawnFx<AQLQuakeEffect>(World, Pos);
		if (!Fx)
		{
			return true; // nothing to draw here (dedicated server, no rendering)
		}
		bool bOk = false;
		switch (static_cast<QMove::Weapon>(Weapon))
		{
		case QMove::Weapon::PlasmaGun:
		{
			// Quake III: the ring model standing on the surface (the flash fades with the shader, inverse sawtooth
			// 1.5 per second); in the air (a player was hit) a sprite facing the camera. Ring, sprite and light at
			// a quarter of Quake III's size (the user: "much too big, at most 25 %", 19.11.)
			constexpr float PlasmaHitScale = 0.25f;
			FVector SurfacePos, Normal;
			if (NearestSurface(World, Pos, SurfacePos, Normal))
			{
				bOk = Fx->InitModel(TEXT("models/weaphits/ring02.md3"), TEXT("plasmaexplosion"), PlasmaHitScale);
				Fx->SetActorLocationAndRotation(SurfacePos + Normal * (0.5 * QL::UnitScale), SurfaceRotation(Normal));
			}
			else
			{
				bOk = Fx->InitSprite(TEXT("plasmaexplosion"), 35.f * PlasmaHitScale, FMath::FRandRange(0.f, 360.f));
			}
			Fx->SetLife(0.6f, 0.f);
			Fx->SetLight(FLinearColor(0.6f, 0.6f, 1.f), 150.f * PlasmaHitScale, 6000.f);
			break;
		}
		case QMove::Weapon::GrenadeLauncher:
			// 3 frames at 5 per second, cross-faded by the shader
			bOk = Fx->InitSprite(TEXT("grenadeexplosion"), 50.f, FMath::FRandRange(0.f, 360.f));
			OffWall(World, Fx, Pos);
			Fx->SetLife(0.6f, 0.f);
			Fx->SetLight(FLinearColor(1.f, 0.75f, 0.f), 300.f, 20000.f);
			break;
		default:
			// rocket: 8 frames at 8 per second
			bOk = Fx->InitSprite(TEXT("rocketexplosion"), 50.f, FMath::FRandRange(0.f, 360.f));
			OffWall(World, Fx, Pos);
			Fx->SetLife(1.f, 0.f);
			Fx->SetLight(FLinearColor(1.f, 0.75f, 0.f), 300.f, 20000.f);
			break;
		}
		if (!bOk)
		{
			Fx->Destroy();
			return false;
		}
		ExplosionMark(World, Weapon, Pos);
		return true;
	}

	bool BulletImpact(UWorld* World, const FVector& Pos, const FVector& Normal)
	{
		if (!Available())
		{
			return false;
		}
		if (AQLQuakeEffect* Fx = SpawnFx<AQLQuakeEffect>(World, Pos))
		{
			// Quake III: the small bullet flash model standing out of the wall (3 frames of the shader in 0.6 s);
			// on players (no wall normal) the flash faces the camera
			const bool bOnWall = !Normal.IsNearlyZero();
			const bool bOk = bOnWall ? Fx->InitModel(TEXT("models/weaphits/bullet.md3"), TEXT("bulletexplosion"))
				: Fx->InitSprite(TEXT("bulletexplosion"), 6.f, FMath::FRandRange(0.f, 360.f));
			if (!bOk)
			{
				Fx->Destroy();
				return false;
			}
			if (bOnWall)
			{
				Fx->SetActorRotation(SurfaceRotation(Normal));
			}
			Fx->SetLife(0.6f, 0.f);
		}
		return true;
	}

	bool DlcShader(const TCHAR* Name)
	{
		FQLQuakeAssets& Assets = FQLQuakeAssets::Get();
		if (Assets.FindShader(Name).bFromScript)
		{
			return true;
		}
		if (!FQLQuakeFS::Get().Exists(TEXT("dlc_gibs/skull.md3")))
		{
			return false;
		}
		// Quake III's bloodExplosion (here 10 frames a second: the whole burst in half a second) and bloodTrail
		Assets.AddShaderText(TEXT(R"(
dlc_gibs/bloodExplosion
{
	cull disable
	nopicmip
	{
		animmap 10 dlc_gibs/blood201.tga dlc_gibs/blood202.tga dlc_gibs/blood203.tga dlc_gibs/blood204.tga dlc_gibs/blood205.tga
		blendfunc blend
		rgbGen identityLighting
		alphaGen vertex
	}
}
dlc_gibs/bloodTrail
{
	nopicmip
	{
		clampmap dlc_gibs/blood_spurt.tga
		blendfunc blend
		rgbGen identityLighting
		alphaGen vertex
	}
}
)"));
		return Assets.FindShader(Name).bFromScript;
	}

	bool Blood(UWorld* World, const FVector& Pos)
	{
		if (!Available() || !QLCvars::Blood())
		{
			return false;
		}
		// the same in every cg_gibStyle: Quake III's burst (the DLC's 5 frames, radius 24 like CG_Bleed) and the spray
		if (DlcShader(TEXT("dlc_gibs/bloodexplosion")))
		{
			if (AQLQuakeEffect* Burst = SpawnFx<AQLQuakeEffect>(World, Pos))
			{
				if (Burst->InitSprite(TEXT("dlc_gibs/bloodexplosion"), 17.f, FMath::FRandRange(0.f, 360.f)))
				{
					Burst->SetLife(0.5f, 0.15f);
				}
				else
				{
					Burst->Destroy();
				}
			}
		}
		// the gibs DLC's blood spray (bloodSpray1-4), otherwise Quake III's bloodExplosion
		FString Shader = FString::Printf(TEXT("bloodspray%d"), FMath::RandRange(1, 4));
		if (!FQLQuakeAssets::Get().FindShader(Shader).bFromScript)
		{
			Shader = TEXT("bloodexplosion");
		}
		if (AQLQuakeEffect* Fx = SpawnFx<AQLQuakeEffect>(World, Pos))
		{
			if (!Fx->InitSprite(Shader, 11.f, FMath::FRandRange(0.f, 360.f)))
			{
				Fx->Destroy();
				return false;
			}
			Fx->SetGrowth(20.f);
			Fx->SetLife(0.6f, 0.3f);
		}
		return true;
	}

	namespace
	{
		bool AddMark(UWorld* World, const FString& Image, bool bDarken, const FVector& Pos, const FVector& Normal, float RadiusU, const FLinearColor& Color)
		{
			if (!QLCvars::Marks())
			{
				return true; // cg_marks 0
			}
			// Quake keeps a limited number of marks: the oldest go first
			static TArray<TWeakObjectPtr<AQLQuakeEffect>> Marks;
			Marks.RemoveAll([](const TWeakObjectPtr<AQLQuakeEffect>& M) { return !M.IsValid(); });
			while (Marks.Num() >= 256)
			{
				Marks[0]->Destroy();
				Marks.RemoveAt(0);
			}
			AQLQuakeEffect* Fx = SpawnFx<AQLQuakeEffect>(World, Pos);
			if (!Fx)
			{
				return false;
			}
			if (!Fx->InitMark(Image, bDarken, Normal, RadiusU, FMath::FRandRange(0.f, 360.f)))
			{
				Fx->Destroy();
				return false;
			}
			Fx->SetColor(Color);
			const float Life = QLCvars::MarkSeconds();
			Fx->SetLife(Life, FMath::Min(1.f, Life * 0.5f));
			Fx->SetStillMark();
			Marks.Add(Fx);
			return true;
		}
	}

	bool BloodMark(UWorld* World, const FVector& Pos, const FVector& Normal, float RadiusU)
	{
		if (!Available() || !QLCvars::Blood() || Normal.IsNearlyZero())
		{
			return false;
		}
		// the gibs DLC's blood stain where a gib hits a wall
		return AddMark(World, TEXT("dlc_gibs/blood_stain"), false, Pos, Normal, RadiusU > 0.f ? RadiusU : FMath::FRandRange(10.f, 16.f), FLinearColor::White);
	}

	void BloodPool(UWorld* World, const FVector& Pos)
	{
		if (!World || !Available() || !QLCvars::Blood() || !FQLQuakeFS::Get().Exists(TEXT("dlc_gibs/blood_stain.png")))
		{
			return;
		}
		FQLShotTraceProvider Shot(World);
		const QMove::Vec3 From = QL::ToQuake(Pos);
		QMove::TraceResult Hit;
		Shot.Trace(Hit, From, From + QMove::Vec3(0.f, 0.f, -128.f), QMove::Vec3(), QMove::Vec3());
		if (!Hit.bStartSolid && Hit.Fraction < 1.f)
		{
			AddMark(World, TEXT("dlc_gibs/blood_stain"), false, QL::ToUE(Hit.EndPos), QL::ToUEDir(Hit.Normal).GetSafeNormal(), FMath::FRandRange(30.f, 42.f),
				FLinearColor::White);
		}
	}

	void BloodSplatter(UWorld* World, const FVector& Pos, int32 Count, float RangeU)
	{
		if (!World || !Available() || !QLCvars::Blood())
		{
			return;
		}
		FQLShotTraceProvider Shot(World);
		const QMove::Vec3 From = QL::ToQuake(Pos);
		for (int32 I = 0; I < Count; ++I)
		{
			FVector Dir = FMath::VRand();
			Dir.Z = Dir.Z * 0.6 - 0.3;
			Dir.Normalize();
			QMove::TraceResult Hit;
			Shot.Trace(Hit, From, From + QMove::Vec3(static_cast<float>(Dir.X * RangeU), static_cast<float>(Dir.Y * RangeU), static_cast<float>(Dir.Z * RangeU)),
				QMove::Vec3(), QMove::Vec3());
			if (!Hit.bStartSolid && Hit.Fraction < 1.f)
			{
				BloodMark(World, QL::ToUE(Hit.EndPos), QL::ToUEDir(Hit.Normal).GetSafeNormal(), FMath::FRandRange(14.f, 28.f));
			}
		}
	}

	namespace
	{
		// Fn every Interval seconds for Seconds (a world timer that ends itself)
		void Repeat(UWorld* World, float Interval, float Seconds, TFunction<void()> Fn)
		{
			if (!World || World->GetNetMode() == NM_DedicatedServer)
			{
				return;
			}
			TSharedRef<FTimerHandle> Handle = MakeShared<FTimerHandle>();
			TSharedRef<int32> Left = MakeShared<int32>(FMath::Max(1, FMath::RoundToInt32(Seconds / Interval)));
			TWeakObjectPtr<UWorld> WeakWorld = World;
			World->GetTimerManager().SetTimer(*Handle, FTimerDelegate::CreateLambda([Handle, Left, WeakWorld, Fn]()
			{
				Fn();
				if (--(*Left) <= 0 && WeakWorld.IsValid())
				{
					WeakWorld->GetTimerManager().ClearTimer(*Handle);
				}
			}), Interval, true, 0.f);
		}

		// Quake III's flames (textures/sfx/flame1-8) as a camera-facing sprite
		bool FlameShader()
		{
			FQLQuakeAssets& Assets = FQLQuakeAssets::Get();
			if (Assets.FindShader(TEXT("qlfx/bodyflame")).bFromScript)
			{
				return true;
			}
			Assets.AddShaderText(TEXT(R"(
qlfx/bodyflame
{
	cull disable
	nopicmip
	{
		animmap 10 textures/sfx/flame1.tga textures/sfx/flame2.tga textures/sfx/flame3.tga textures/sfx/flame4.tga textures/sfx/flame5.tga textures/sfx/flame6.tga textures/sfx/flame7.tga textures/sfx/flame8.tga
		blendfunc add
		rgbGen identity
	}
}
)"));
			return Assets.FindShader(TEXT("qlfx/bodyflame")).bFromScript;
		}
	}

	void BodyFlames(UWorld* World, const FVector& Pos, float Seconds)
	{
		if (!World || !Available() || !FlameShader())
		{
			return;
		}
		// three flames along the body, each flickering in size
		for (int32 I = 0; I < 3; ++I)
		{
			const FVector At = Pos + FVector(FMath::FRandRange(-14.f, 14.f), FMath::FRandRange(-14.f, 14.f), FMath::FRandRange(-6.f, 4.f)) * QL::UnitScale;
			if (AQLQuakeEffect* Fx = SpawnFx<AQLQuakeEffect>(World, At))
			{
				if (Fx->InitSprite(TEXT("qlfx/bodyflame"), FMath::FRandRange(10.f, 15.f), 0.f))
				{
					Fx->SetLife(Seconds * FMath::FRandRange(0.8f, 1.f), 1.f);
					Fx->SetLight(FLinearColor(1.f, 0.55f, 0.2f), 120.f, 1500.f);
				}
				else
				{
					Fx->Destroy();
				}
			}
		}
	}

	void BodySmoke(UWorld* World, const FVector& Pos, float Seconds)
	{
		Repeat(World, 0.35f, Seconds, [WeakWorld = TWeakObjectPtr<UWorld>(World), Pos]()
		{
			if (UWorld* W = WeakWorld.Get())
			{
				Puff(W, Pos + FVector(FMath::FRandRange(-10.f, 10.f), FMath::FRandRange(-10.f, 10.f), 0.f) * QL::UnitScale, TEXT("smokePuff"), 6.f, 26.f, 2.2f,
					FVector(0.f, 0.f, 26.f), 0.07f); // very thin: it must not hide the fight
			}
		});
	}

	void BodyCrackle(UWorld* World, const FVector& Pos, float Seconds)
	{
		Repeat(World, 0.12f, Seconds, [WeakWorld = TWeakObjectPtr<UWorld>(World), Pos]()
		{
			UWorld* W = WeakWorld.Get();
			if (!W || FMath::RandRange(0, 2) != 0)
			{
				return;
			}
			const FVector At = Pos + FVector(FMath::FRandRange(-14.f, 14.f), FMath::FRandRange(-14.f, 14.f), FMath::FRandRange(-8.f, 6.f)) * QL::UnitScale;
			if (AQLQuakeEffect* Fx = SpawnFx<AQLQuakeEffect>(W, At))
			{
				if (Fx->InitSprite(TEXT("lightningexplosion"), FMath::FRandRange(4.f, 7.f), FMath::FRandRange(0.f, 360.f)))
				{
					Fx->SetLife(0.12f, 0.1f);
					Fx->SetLight(FLinearColor(0.6f, 0.6f, 1.f), 60.f, 1500.f);
				}
				else
				{
					Fx->Destroy();
				}
			}
		});
	}

	void BodyBleed(UWorld* World, const FVector& Pos, float Seconds)
	{
		Repeat(World, 0.5f, Seconds, [WeakWorld = TWeakObjectPtr<UWorld>(World), Pos]()
		{
			if (UWorld* W = WeakWorld.Get())
			{
				Blood(W, Pos + FVector(FMath::FRandRange(-10.f, 10.f), FMath::FRandRange(-10.f, 10.f), FMath::FRandRange(-6.f, 4.f)) * QL::UnitScale);
			}
		});
	}

	bool ImpactMark(UWorld* World, uint8 Weapon, const FVector& Pos, const FVector& Normal, const FLinearColor& Color)
	{
		if (!Available() || Normal.IsNearlyZero())
		{
			return false;
		}
		switch (static_cast<QMove::Weapon>(Weapon))
		{
		case QMove::Weapon::Machinegun: return AddMark(World, TEXT("gfx/damage/bullet_mrk"), true, Pos, Normal, 6.f, FLinearColor::White);
		case QMove::Weapon::Shotgun: return AddMark(World, TEXT("gfx/damage/bullet_mrk"), true, Pos, Normal, 4.f, FLinearColor::White);
		case QMove::Weapon::LightningGun: return AddMark(World, TEXT("gfx/damage/hole_lg_mrk"), true, Pos, Normal, 8.f, FLinearColor::White);
		case QMove::Weapon::Railgun: return AddMark(World, TEXT("gfx/damage/plasma_mrk"), false, Pos, Normal, 12.f, Color);
		default: return false;
		}
	}

	bool ExplosionMark(UWorld* World, uint8 Weapon, const FVector& Pos)
	{
		if (!World || !Available())
		{
			return false;
		}
		// the nearest surface around the explosion (rockets go off 10 u in front of the wall)
		FVector SurfacePos, Normal;
		if (!NearestSurface(World, Pos, SurfacePos, Normal))
		{
			return false; // in the air
		}
		if (Weapon == static_cast<uint8>(QMove::Weapon::PlasmaGun))
		{
			return AddMark(World, TEXT("gfx/damage/plasma_mrk"), false, SurfacePos, Normal, 16.f, FLinearColor::White);
		}
		return AddMark(World, TEXT("gfx/damage/burn_med_mrk"), true, SurfacePos, Normal, 48.f, FLinearColor::White);
	}

	bool LightningImpact(UWorld* World, const FVector& Pos, const FVector& Normal)
	{
		if (!Available())
		{
			return false;
		}
		if (!QLCvars::LightningImpact())
		{
			return true; // cg_lightningImpact 0
		}
		// cg_lightningImpactCap: closer than that the impact shrinks with the distance (it would fill the view)
		float Shrink = 1.f;
		FVector Eye;
		FRotator Unused;
		const float Cap = QLCvars::LightningImpactCap();
		if (Cap > 0.f && QLQuakeFx::CameraView(World, Eye, Unused))
		{
			Shrink = FMath::Clamp(static_cast<float>(FVector::Dist(Eye, Pos) / QL::UnitScale) / Cap, 0.25f, 1.f);
		}
		if (AQLQuakeEffect* Fx = SpawnFx<AQLQuakeEffect>(World, Pos))
		{
			// Quake III: the crackle model lying on the surface; on players (no normal) the flash faces the camera
			const bool bOnWall = !Normal.IsNearlyZero();
			const bool bOk = bOnWall ? Fx->InitModel(TEXT("models/weaphits/crackle.md3"), TEXT("lightningexplosion"))
				: Fx->InitSprite(TEXT("lightningexplosion"), 12.f * Shrink, FMath::FRandRange(0.f, 360.f));
			if (bOk && bOnWall && Shrink < 1.f)
			{
				Fx->SetActorScale3D(FVector(Shrink));
			}
			if (!bOk)
			{
				Fx->Destroy();
				return false;
			}
			if (bOnWall)
			{
				Fx->SetActorRotation(SurfaceRotation(Normal));
			}
			Fx->SetLife(0.15f, 0.15f);
			Fx->SetLight(FLinearColor(0.6f, 0.6f, 1.f), 100.f, 3000.f);
		}
		return true;
	}

	void Puff(UWorld* World, const FVector& Pos, const TCHAR* Shader, float RadiusU, float EndRadiusU, float Life, const FVector& VelocityU, float Alpha)
	{
		if (!Available())
		{
			return;
		}
		if (AQLQuakeEffect* Fx = SpawnFx<AQLQuakeEffect>(World, Pos))
		{
			if (!Fx->InitSprite(Shader, RadiusU, FMath::FRandRange(0.f, 360.f)))
			{
				Fx->Destroy();
				return;
			}
			Fx->SetGrowth(EndRadiusU);
			Fx->SetColor(FLinearColor(1.f, 1.f, 1.f, Alpha));
			Fx->SetLife(Life, Life * 0.6f);
			Fx->SetMotion(VelocityU * QL::UnitScale, 0.f);
		}
	}

	void Brass(UWorld* World, const FVector& Pos, const FVector& VelocityU)
	{
		const float Life = QLCvars::BrassSeconds();
		if (Life <= 0.f || !Available())
		{
			return;
		}
		if (AQLQuakeGib* Shell = SpawnFx<AQLQuakeGib>(World, Pos))
		{
			if (!Shell->Init(TEXT("models/weapons2/shells/m_shell.md3"), VelocityU, FString(), 0, 0, false))
			{
				Shell->Destroy();
				return;
			}
			Shell->SetLifeSeconds(Life);
		}
	}

	AQLQuakeEffect* Shadow(UWorld* World)
	{
		if (!Available())
		{
			return nullptr;
		}
		AQLQuakeEffect* Fx = SpawnFx<AQLQuakeEffect>(World, FVector::ZeroVector);
		if (Fx && !Fx->InitMark(TEXT("gfx/damage/shadow"), true, FVector::UpVector, 24.f, 0.f))
		{
			Fx->Destroy();
			return nullptr;
		}
		if (Fx)
		{
			Fx->SetLife(1.0e9f, 0.f);
		}
		return Fx;
	}

	void HitSparks(UWorld* World, const FVector& Pos)
	{
		if (!World || World->GetNetMode() == NM_DedicatedServer || !Available() || !QLCvars::ImpactSparks())
		{
			return;
		}
		const float Life = QLCvars::ImpactSparksLifetime();
		const float Size = QLCvars::ImpactSparksSize();
		const float Rise = QLCvars::ImpactSparksVelocity();
		const double U = QL::UnitScale;
		for (int32 I = 0; I < 4; ++I)
		{
			AQLQuakeEffect* Spark = SpawnFx<AQLQuakeEffect>(World, Pos + FMath::VRand() * (1.0 * U));
			if (!Spark)
			{
				return;
			}
			// small and short (the user: the bigger ones looked bad)
			if (!Spark->InitSprite(TEXT("flareShader"), Size * 0.1f * FMath::FRandRange(0.6f, 1.f), 0.f))
			{
				Spark->Destroy();
				return;
			}
			Spark->SetColor(FLinearColor(1.1f, 1.f, 0.8f)); // small warm-white sparks
			Spark->SetLife(Life * FMath::FRandRange(0.6f, 1.f), Life * 0.5f);
			Spark->SetMotion((FMath::VRand() * FMath::FRandRange(30.f, 80.f) + FVector(0.0, 0.0, Rise)) * U, 0.f);
		}
	}

	bool RailTrail(UWorld* World, const FVector& Start, const FVector& End, const FLinearColor& Color, bool bImpact, const FVector& ImpactNormal,
		const FLinearColor& DiscColor)
	{
		if (!Available())
		{
			return false;
		}
		const float TrailTime = QLCvars::RailTrailSeconds(); // cg_railTrailTime
		// the core: a thin colored line, fading out
		if (AQLQuakeEffect* Core = SpawnFx<AQLQuakeEffect>(World, Start))
		{
			if (!Core->InitBeam(TEXT("railcore"), End, QLCvars::RailCoreWidth(), 0.f))
			{
				Core->Destroy();
				return false;
			}
			Core->SetColor(Color);
			Core->SetLife(TrailTime, TrailTime);
		}
		// the spiral: small glowing discs winding around the core (radius 4 u, one turn per 100 u)
		const FVector Delta = End - Start;
		const double LengthU = Delta.Size() / QL::UnitScale;
		// cg_railStyle 1: small discs along the core every r_railSegmentLength (Quake Live's beam)
		if (LengthU > 1.0 && QLCvars::RailStyle() == 1)
		{
			const FVector Dir = Delta.GetSafeNormal();
			const double Spacing = QLCvars::RailSegmentLength();
			TArray<FVector> Points;
			for (double D = Spacing; D < LengthU && Points.Num() < 2000; D += Spacing)
			{
				Points.Add(Start + Dir * D * QL::UnitScale);
			}
			AQLQuakeEffect* Discs = Points.Num() > 0 ? SpawnFx<AQLQuakeEffect>(World, Start) : nullptr;
			if (Discs)
			{
				if (Discs->InitDiscs(TEXT("raildisc"), Points, QLCvars::RailWidth() / 16.f * 2.5f))
				{
					Discs->SetColor(DiscColor.R >= 0.f ? DiscColor : Color);
					Discs->SetLife(TrailTime, TrailTime);
				}
				else
				{
					Discs->Destroy();
				}
			}
		}
		if (LengthU > 1.0 && QLCvars::RailStyle() == 2)
		{
			const FVector Dir = Delta.GetSafeNormal();
			FVector A = FVector::CrossProduct(Dir, FVector::UpVector).GetSafeNormal();
			if (A.IsNearlyZero())
			{
				A = FVector::RightVector;
			}
			const FVector B = FVector::CrossProduct(Dir, A);
			TArray<FVector> Points;
			constexpr double Spacing = 5.0;
			for (double D = Spacing; D < LengthU && Points.Num() < 4000; D += Spacing)
			{
				const double Angle = D / 100.0 * 2.0 * PI;
				Points.Add(Start + (Dir * D + (A * FMath::Cos(Angle) + B * FMath::Sin(Angle)) * (QLCvars::RailWidth() / 4.0)) * QL::UnitScale);
			}
			if (AQLQuakeEffect* Spiral = SpawnFx<AQLQuakeEffect>(World, Start))
			{
				if (Spiral->InitDiscs(TEXT("raildisc"), Points, QLCvars::RailWidth() / 8.f))
				{
					Spiral->SetColor(DiscColor.R >= 0.f ? DiscColor : Color);
					Spiral->SetLife(TrailTime, TrailTime);
				}
				else
				{
					Spiral->Destroy();
				}
			}
		}
		// the ring where it hits: Quake III's ring model standing on the wall (on players a sprite)
		if (AQLQuakeEffect* Ring = bImpact ? SpawnFx<AQLQuakeEffect>(World, End) : nullptr)
		{
			const bool bOnWall = !ImpactNormal.IsNearlyZero();
			const bool bOk = bOnWall ? Ring->InitModel(TEXT("models/weaphits/ring02.md3"), TEXT("railexplosion"))
				: Ring->InitSprite(TEXT("railexplosion"), 24.f, FMath::FRandRange(0.f, 360.f));
			if (bOk)
			{
				if (bOnWall)
				{
					Ring->SetActorRotation(SurfaceRotation(ImpactNormal));
				}
				// 4 ring frames at 5 per second, then the shader's black frame
				Ring->SetLife(0.8f, 0.f);
				Ring->SetLight(Color, 100.f, 6000.f);
			}
			else
			{
				Ring->Destroy();
			}
		}
		return true;
	}

	AQLQuakeEffect* LightningBeam(UWorld* World, const FVector& Start, const FVector& End, float Life, int32 Style)
	{
		if (!Available())
		{
			return nullptr;
		}
		AQLQuakeEffect* Fx = SpawnFx<AQLQuakeEffect>(World, Start);
		if (!Fx)
		{
			return nullptr;
		}
		// cg_lightningStyle 1..5 = Quake Live's lightningBolt1..5 (Default QL, QuakeWorld, Team Arena, Thin Shaft,
		// Wide Beam): one strip turned to the camera, the bolt texture tiling along the beam
		static const float Widths[] = { 16.f, 16.f, 16.f, 16.f, 24.f, 28.f };
		Style = (Style >= 1 && Style <= 6) ? Style : QLCvars::LightningStyle();
		// 6 = Thin Shaft 2 (own): only a very thin plain round line - Quake Live's rail core (its texture is bright in
		// the middle and fades to the sides) in the lightning gun's light blue, no bolt texture
		if (Style == 6)
		{
			if (!Fx->InitBeam(TEXT("railcore"), End, 2.f, 0.f, 1))
			{
				Fx->Destroy();
				return nullptr;
			}
			Fx->SetColor(FLinearColor(0.55f, 0.75f, 1.f));
			Fx->SetLife(Life, 0.f);
			return Fx;
		}
		if (!Fx->InitBeam(FString::Printf(TEXT("lightningbolt%d"), Style), End, Widths[Style], 256.f, 1)
			&& (Style == 1 || !Fx->InitBeam(TEXT("lightningbolt1"), End, 16.f, 256.f, 1)))
		{
			Fx->Destroy();
			return nullptr;
		}
		Fx->SetLife(Life, 0.f);
		return Fx;
	}

	bool MuzzleFlash(UWorld* World, uint8 Weapon, const FVector& Pos, const FVector& Forward)
	{
		static const TCHAR* const Folders[] = {
			TEXT(""), TEXT("gauntlet"), TEXT("machinegun"), TEXT("shotgun"), TEXT("grenadel"),
			TEXT("rocketl"), TEXT("lightning"), TEXT("railgun"), TEXT("plasma"),
		};
		if (Weapon < 2 || Weapon > 8 || !Available())
		{
			return false;
		}
		AQLQuakeEffect* Fx = SpawnFx<AQLQuakeEffect>(World, Pos);
		if (!Fx)
		{
			return true;
		}
		if (!Fx->InitModel(FString::Printf(TEXT("models/weapons2/%s/%s_flash.md3"), Folders[Weapon], Folders[Weapon])))
		{
			Fx->Destroy();
			return false;
		}
		Fx->SetActorRotation(FRotationMatrix::MakeFromX(Forward).ToQuat() * FQuat(FVector::XAxisVector, FMath::FRandRange(0.f, 2.f * PI)));
		Fx->SetColor(QLFx::WeaponColor(Weapon)); // the railgun flash takes the rail color
		Fx->SetLife(0.02f, 0.f);
		Fx->SetLight(FlashLightColor(Weapon), 300.f, 4000.f);
		return true;
	}

	UQLMeshComponent* AddProjectileLook(AActor* Owner, USceneComponent* Parent, uint8 Weapon, bool& bSprite)
	{
		bSprite = false;
		UWorld* World = Owner ? Owner->GetWorld() : nullptr;
		if (!World || !Available() || !FApp::CanEverRender())
		{
			return nullptr;
		}
		UQLMeshComponent* Mesh = NewObject<UQLMeshComponent>(Owner, TEXT("QuakeLook"), RF_Transient);
		Mesh->SetupAttachment(Parent);
		Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Mesh->SetCastShadow(false);
		const double Now = World->GetTimeSeconds();
		bool bOk = false;
		switch (static_cast<QMove::Weapon>(Weapon))
		{
		case QMove::Weapon::RocketLauncher:
			if (const TSharedPtr<const FQLMd3> Model = FQLMd3::Load(TEXT("models/ammo/rocket/rocket.md3")))
			{
				bOk = QLMd3::AddToMesh(Mesh, *Model, 0, FTransform::Identity, Owner, Brightness(), FString(), Now) > 0;
			}
			// the smoke trail: cg_noProjectileTrail, size by cg_smokeRadius_RL (16 = medium)
			if (const float Size = QLCvars::SmokeRadiusRL() / 16.f; bOk && QLCvars::ProjectileTrails() && Size > 0.f)
			{
				if (AQLQuakeTrail* Trail = SpawnFx<AQLQuakeTrail>(World, FVector::ZeroVector))
				{
					if (!Trail->Init(Owner, TEXT("smokepuff"), 0.025f, 1.5f, 10.f * Size, (10.f + 18.f * QLCvars::SmokeGrowthRL()) * Size, 0.25f))
					{
						Trail->Destroy();
					}
				}
			}
			break;
		case QMove::Weapon::GrenadeLauncher:
			if (const TSharedPtr<const FQLMd3> Model = FQLMd3::Load(TEXT("models/ammo/grenade1.md3")))
			{
				// centered, so it tumbles around its middle
				const FVector Center = QLMd3::FromQ3(Model->FrameBounds[0].GetCenter());
				bOk = QLMd3::AddToMesh(Mesh, *Model, 0, FTransform(-Center), Owner, Brightness(), FString(), Now) > 0;
			}
			// cg_smokeRadius_GL (32 = medium)
			if (const float Size = QLCvars::SmokeRadiusGL() / 32.f; bOk && QLCvars::ProjectileTrails() && Size > 0.f)
			{
				if (AQLQuakeTrail* Trail = SpawnFx<AQLQuakeTrail>(World, FVector::ZeroVector))
				{
					if (!Trail->Init(Owner, TEXT("smokepuff"), 0.04f, 0.7f, 6.f * Size, (6.f + 12.f * QLCvars::SmokeGrowthGL()) * Size, 0.25f))
					{
						Trail->Destroy();
					}
				}
			}
			break;
		case QMove::Weapon::PlasmaGun:
		{
			TArray<FVector> V;
			TArray<FVector2D> UV;
			TArray<int32> I;
			Square(16.f, V, UV, I);
			bOk = AddShaderSections(Mesh, Owner, TEXT("sprites/plasma1"), V, UV, I, Now, nullptr, nullptr);
			bSprite = true;
			// cg_plasmaStyle 2: a trail of small fading plasma sparks
			if (bOk && QLCvars::PlasmaStyle() == 2 && QLCvars::ProjectileTrails())
			{
				if (AQLQuakeTrail* Trail = SpawnFx<AQLQuakeTrail>(World, FVector::ZeroVector))
				{
					if (!Trail->Init(Owner, TEXT("sprites/plasma1"), 0.015f, 0.3f, 4.f, 0.5f, 0.7f))
					{
						Trail->Destroy();
					}
				}
			}
			break;
		}
		default:
			break;
		}
		if (!bOk)
		{
			Mesh->DestroyComponent();
			return nullptr;
		}
		Mesh->RegisterComponent();
		return Mesh;
	}
}

// -------------------------------------------------------------------------------------------------
// Gibs

AQLQuakeGib::AQLQuakeGib()
{
	PrimaryActorTick.bCanEverTick = true;
	SetReplicates(false);
	Mesh = CreateDefaultSubobject<UQLMeshComponent>(TEXT("Mesh"));
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetCastShadow(false);
	RootComponent = Mesh;
}

bool AQLQuakeGib::Init(const FString& ModelPath, const FVector& VelocityU, const FString& BounceSound, int32 SoundFirst, int32 SoundLast, bool bBlood)
{
	Model = FQLMd3::Load(ModelPath);
	if (!Model.IsValid() || QLMd3::AddToMesh(Mesh, *Model, 0, FTransform::Identity, this, QLQuakeFx::Brightness(), FString(), 0.0, nullptr, &Sections) == 0)
	{
		return false;
	}
	Velocity = VelocityU;
	Spin = FRotator(FMath::FRandRange(-360.f, 360.f), FMath::FRandRange(-540.f, 540.f), FMath::FRandRange(-360.f, 360.f));
	SetActorRotation(FRotator(FMath::FRandRange(0.f, 360.f), FMath::FRandRange(0.f, 360.f), FMath::FRandRange(0.f, 360.f)));
	BouncePattern = BounceSound;
	BounceFirst = SoundFirst;
	BounceLast = SoundLast;
	bBleeds = bBlood;
	// Quake III: gibs stay 5 to 8 seconds
	Life = FMath::FRandRange(5.f, 8.f);
	NextTrail = FMath::FRandRange(0.f, 0.1f);
	return true;
}

void AQLQuakeGib::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const float Dt = FMath::Min(DeltaSeconds, 0.05f);
	Age += Dt;
	if (Age >= Life)
	{
		Destroy();
		return;
	}
	if (!bResting)
	{
		// gravity, the move traced against the map (Quake units)
		const QMove::Vec3 Start = QL::ToQuake(GetActorLocation());
		FVector NewVelocity = Velocity;
		NewVelocity.Z -= 800.0 * Dt;
		const FVector Step = (Velocity + NewVelocity) * 0.5 * Dt;
		const QMove::Vec3 End = Start + QMove::Vec3(static_cast<float>(Step.X), static_cast<float>(Step.Y), static_cast<float>(Step.Z));
		FQLShotTraceProvider Shot(GetWorld());
		QMove::TraceResult Hit;
		Shot.Trace(Hit, Start, End, QMove::Vec3(), QMove::Vec3());
		if (Hit.bStartSolid)
		{
			bResting = true;
		}
		else if (Hit.Fraction < 1.f)
		{
			const FVector Normal = QL::ToUEDir(Hit.Normal).GetSafeNormal();
			SetActorLocation(QL::ToUE(Hit.EndPos) + Normal * (0.25 * QL::UnitScale));
			// bounce: mirrored on the surface, 0.6 of the speed left
			const double Speed = NewVelocity.Size();
			Velocity = (NewVelocity - 2.0 * FVector::DotProduct(NewVelocity, Normal) * Normal) * 0.6;
			if (Normal.Z > 0.7 && FMath::Abs(Velocity.Z) < 40.0)
			{
				bResting = true; // on the floor and slow: it lies there
				Velocity = FVector::ZeroVector;
			}
			if (!BouncePattern.IsEmpty() && Speed > 80.0 && Age - LastBounceSound > 0.12f)
			{
				LastBounceSound = Age;
				QLSound::PlayRandom(GetWorld(), BouncePattern, BounceFirst, BounceLast, GetActorLocation(), false, 0.7f);
				if (bBleeds)
				{
					QLQuakeFx::BloodMark(GetWorld(), QL::ToUE(Hit.EndPos), Normal);
				}
			}
		}
		else
		{
			SetActorLocation(QL::ToUE(End));
			Velocity = NewVelocity;
		}
		if (!bResting)
		{
			AddActorWorldRotation(Spin * Dt);
			// the blood trail behind a flying gib
			NextTrail -= Dt;
			if (bBleeds && NextTrail <= 0.f && QLCvars::Blood() && QLQuakeFx::DlcShader(TEXT("dlc_gibs/bloodtrail")))
			{
				// Quake III's blood trail: a puff every 150 ms that drops 40 u, grows from 16 to 36 u and fades over 2 s
				NextTrail = 0.15f;
				if (AQLQuakeEffect* Fx = SpawnFx<AQLQuakeEffect>(GetWorld(), GetActorLocation()))
				{
					if (Fx->InitSprite(TEXT("dlc_gibs/bloodtrail"), 16.f, FMath::FRandRange(0.f, 360.f)))
					{
						Fx->SetGrowth(36.f);
						Fx->SetLife(2.f, 2.f);
						Fx->SetMotion(FVector(0.0, 0.0, -20.0 * QL::UnitScale), 0.f);
					}
					else
					{
						Fx->Destroy();
					}
				}
			}
			else if (bBleeds && NextTrail <= 0.f && QLCvars::Blood())
			{
				NextTrail = 0.12f;
				if (AQLQuakeEffect* Fx = SpawnFx<AQLQuakeEffect>(GetWorld(), GetActorLocation()))
				{
					if (Fx->InitSprite(FString::Printf(TEXT("bloodspray%d"), FMath::RandRange(1, 4)), 4.f, FMath::FRandRange(0.f, 360.f)))
					{
						Fx->SetGrowth(9.f);
						Fx->SetLife(0.6f, 0.4f);
					}
					else
					{
						Fx->Destroy();
					}
				}
			}
		}
	}
	// lit by the light grid where it is
	QLMd3::ApplyLight(Mesh, *Model, Sections, FQLLightGrid::Get().Sample(GetActorLocation()));
}

namespace QLQuakeFx
{
	bool Gibs(UWorld* World, const FVector& Pos, const FVector& VelocityUE)
	{
		if (!Available())
		{
			return false;
		}
		// the gibs DLC (workshop): Quake III's body parts with blood; Quake Live itself has electro gibs
		// cg_blood 0: no blood at all, so Quake Live's electro gibs instead of the bloody body parts
		const bool bDlc = QLCvars::Blood() && QLCvars::GibStyle() >= 1 && FQLQuakeFS::Get().Exists(TEXT("dlc_gibs/skull.md3"));
		// eight pieces like Quake Live's own gibs, in every style
		static const TCHAR* const DlcParts[] = {
			TEXT("dlc_gibs/skull.md3"), TEXT("dlc_gibs/brain.md3"), TEXT("dlc_gibs/chest.md3"), TEXT("dlc_gibs/abdomen.md3"),
			TEXT("dlc_gibs/arm.md3"), TEXT("dlc_gibs/forearm.md3"), TEXT("dlc_gibs/leg.md3"), TEXT("dlc_gibs/intestine.md3"),
		};
		static const TCHAR* const QuakeLiveParts[] = {
			TEXT("models/gibs/abdomen.md3"), TEXT("models/gibs/brain.md3"), TEXT("models/gibs/sphere.md3"), TEXT("models/gibs/sphere.md3"),
			TEXT("models/gibs/sphere.md3"), TEXT("models/gibs/sphere.md3"), TEXT("models/gibs/sphere.md3"), TEXT("models/gibs/sphere.md3"),
		};
		const TCHAR* const* Parts = bDlc ? DlcParts : QuakeLiveParts;
		const int32 PartCount = bDlc ? UE_ARRAY_COUNT(DlcParts) : UE_ARRAY_COUNT(QuakeLiveParts);
		// cg_gibStyle 3 (Unreal Tournament): many more chunks, thrown harder, lying around much longer
		const bool bUT = bDlc && QLCvars::GibStyle() == 3;
		const int32 Count = bUT ? 20 : PartCount;
		const FVector Base = VelocityUE / QL::UnitScale;
		// cg_gibStyle 2 (and 3): the same pieces and blood, plus stains on the walls around (and pools under bodies)
		const bool bMore = bDlc && QLCvars::GibStyle() >= 2;
		const float Throw = bUT ? 380.f : 250.f;
		int32 Spawned = 0;
		for (int32 I = 0; I < Count; ++I)
		{
			// Quake III: the player's velocity plus up to 250 u/s in every direction and a jump of 250 u/s
			const FVector Velocity = Base + FVector(FMath::FRandRange(-Throw, Throw), FMath::FRandRange(-Throw, Throw), Throw + FMath::FRandRange(-Throw, Throw));
			const FVector Offset(FMath::FRandRange(-8.f, 8.f), FMath::FRandRange(-8.f, 8.f), FMath::FRandRange(-8.f, 16.f));
			if (AQLQuakeGib* Gib = SpawnFx<AQLQuakeGib>(World, Pos + Offset * QL::UnitScale))
			{
				const bool bOk = bDlc ? Gib->Init(Parts[I % PartCount], Velocity, TEXT("dlc_gibs/gibimp%d.ogg"), 1, 3, true)
					: Gib->Init(Parts[I % PartCount], Velocity, TEXT("sound/misc/electrogib_bounce_0%d.ogg"), 1, 5, false);
				if (bOk)
				{
					++Spawned;
					if (bUT)
					{
						Gib->SetLifeSeconds(FMath::FRandRange(12.f, 18.f));
					}
				}
				else
				{
					Gib->Destroy();
				}
			}
		}
		if (Spawned == 0)
		{
			return false;
		}
		if (bDlc)
		{
			QLSound::Play(World, TEXT("dlc_gibs/gibsplt1.ogg"), Pos, false);
			Blood(World, Pos);
			// Quake III's blood burst (the DLC's 5 frames) where the body was; style 3 a cloud of them
			if (QLCvars::Blood() && DlcShader(TEXT("dlc_gibs/bloodexplosion")))
			{
				for (int32 I = 0; I < (bUT ? 3 : 1); ++I)
				{
					const FVector At = Pos + FVector(FMath::FRandRange(-10.f, 10.f), FMath::FRandRange(-10.f, 10.f), FMath::FRandRange(-6.f, 14.f)) * QL::UnitScale * (I > 0 ? 1.0 : 0.0);
					if (AQLQuakeEffect* Burst = SpawnFx<AQLQuakeEffect>(World, At))
					{
						if (Burst->InitSprite(TEXT("dlc_gibs/bloodexplosion"), 30.f, FMath::FRandRange(0.f, 360.f)))
						{
							Burst->SetLife(0.5f, 0.15f);
						}
						else
						{
							Burst->Destroy();
						}
					}
				}
			}
			// style 3: blood thrown onto the walls and the floor around
			if (bMore && QLCvars::Blood())
			{
				FQLShotTraceProvider Shot(World);
				const QMove::Vec3 From = QL::ToQuake(Pos);
				for (int32 I = 0; I < 14; ++I)
				{
					FVector Dir = FMath::VRand();
					Dir.Z = Dir.Z * 0.6 - 0.3;
					Dir.Normalize();
					QMove::TraceResult Hit;
					Shot.Trace(Hit, From, From + QMove::Vec3(static_cast<float>(Dir.X * 180.0), static_cast<float>(Dir.Y * 180.0), static_cast<float>(Dir.Z * 180.0)),
						QMove::Vec3(), QMove::Vec3());
					if (!Hit.bStartSolid && Hit.Fraction < 1.f)
					{
						BloodMark(World, QL::ToUE(Hit.EndPos), QL::ToUEDir(Hit.Normal).GetSafeNormal(), FMath::FRandRange(14.f, 28.f));
					}
				}
			}
		}
		else
		{
			QLSound::PlayRandom(World, TEXT("sound/misc/electrogib_0%d.ogg"), 1, 4, Pos, false);
		}
		return true;
	}
}

namespace
{
	// testfx <rail|lightning|rocket|grenade|plasma|bullet|lgimpact|flash<weapon>> x y z [x2 y2 z2]: one effect at a
	// spot (Quake units), to look at it (with fx_freeze from the side)
	FAutoConsoleCommandWithWorldAndArgs CmdTestFx(TEXT("testfx"),
		TEXT("Test: testfx <rail|lightning|rocket|grenade|plasma|bullet|lgimpact|flash2..8> x y z [x2 y2 z2] (Quake units)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 4 || !World)
			{
				return;
			}
			auto Point = [&](int32 First)
			{
				return FVector(FCString::Atof(*Args[First]), FCString::Atof(*Args[First + 1]), FCString::Atof(*Args[First + 2])) * QL::UnitScale;
			};
			const FString Name = Args[0].ToLower();
			const FVector A = Point(1);
			const FVector B = Args.Num() >= 7 ? Point(4) : A + FVector(300.0 * QL::UnitScale, 0.0, 0.0);
			// impacts: the wall normal points from B back to A
			const FVector Normal = Args.Num() >= 7 ? (A - B).GetSafeNormal() : FVector::ZeroVector;
			if (Name == TEXT("rail")) { QLQuakeFx::RailTrail(World, A, B, QLFx::WeaponColor(static_cast<uint8>(QMove::Weapon::Railgun)), true, (A - B).GetSafeNormal()); }
			else if (Name == TEXT("lightning")) { QLQuakeFx::LightningBeam(World, A, B, 1.f); }
			else if (Name == TEXT("rocket")) { QLQuakeFx::Explosion(World, static_cast<uint8>(QMove::Weapon::RocketLauncher), A); }
			else if (Name == TEXT("grenade")) { QLQuakeFx::Explosion(World, static_cast<uint8>(QMove::Weapon::GrenadeLauncher), A); }
			else if (Name == TEXT("plasma")) { QLQuakeFx::Explosion(World, static_cast<uint8>(QMove::Weapon::PlasmaGun), A); }
			else if (Name == TEXT("bullet")) { QLQuakeFx::BulletImpact(World, B, Normal); }
			else if (Name == TEXT("lgimpact")) { QLQuakeFx::LightningImpact(World, B, Normal); }
			else if (Name == TEXT("blood")) { QLQuakeFx::Blood(World, A); }
			else if (Name == TEXT("gibs")) { QLFx::Gibs(World, A, FVector::ZeroVector); }
			else if (Name.StartsWith(TEXT("flash"))) { QLQuakeFx::MuzzleFlash(World, static_cast<uint8>(FCString::Atoi(*Name.Mid(5))), A, (B - A).GetSafeNormal()); }
			else if (Name.StartsWith(TEXT("mark")))
			{
				// markN: the wall mark of weapon N at A, facing B; markburn: the explosion mark search around A
				if (Name == TEXT("markburn")) { QLQuakeFx::ExplosionMark(World, static_cast<uint8>(QMove::Weapon::RocketLauncher), A); }
				else { QLQuakeFx::ImpactMark(World, static_cast<uint8>(FCString::Atoi(*Name.Mid(4))), A, (B - A).GetSafeNormal(), FLinearColor(0.1f, 1.f, 0.6f)); }
			}
			else if (Name.StartsWith(TEXT("fly")))
			{
				// a projectile flying from A to B again and again (fly5 rocket, fly4 grenade, fly8 plasma)
				FActorSpawnParameters Params;
				Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
				if (AQLProjectileVisual* Visual = World->SpawnActor<AQLProjectileVisual>(AQLProjectileVisual::StaticClass(), FTransform(A), Params))
				{
					Visual->Setup(static_cast<uint8>(FCString::Atoi(*Name.Mid(3))));
					Visual->SetTestFlight(A, B, 1.f);
				}
			}
		}));
}
