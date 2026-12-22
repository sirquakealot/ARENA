#include "QLMapBase.h"

#include "Components/DirectionalLightComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "QLCore.h"
#include "QLItems.h"
#include "UObject/ConstructorHelpers.h"

AQLMapBase::AQLMapBase()
{
	PrimaryActorTick.bCanEverTick = false;

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Root->SetMobility(EComponentMobility::Static);
	RootComponent = Root;

	Sun = CreateDefaultSubobject<UDirectionalLightComponent>(TEXT("Sun"));
	Sun->SetupAttachment(Root);
	Sun->SetMobility(EComponentMobility::Movable);
	Sun->SetRelativeRotation(FRotator(-50.f, 35.f, 0.f));
	Sun->SetIntensity(10.f);
	Sun->SetAtmosphereSunLight(true);

	SkyLight = CreateDefaultSubobject<USkyLightComponent>(TEXT("SkyLight"));
	SkyLight->SetupAttachment(Root);
	SkyLight->SetMobility(EComponentMobility::Movable);
	SkyLight->bRealTimeCapture = true;
	SkyLight->SetIntensity(1.f);

	Atmosphere = CreateDefaultSubobject<USkyAtmosphereComponent>(TEXT("Atmosphere"));
	Atmosphere->SetupAttachment(Root);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Material(TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	CubeMesh = Cube.Object;
	BaseMaterial = Material.Object;
}

FVector AQLMapBase::Q(const FVector& QuakeUnits)
{
	return QuakeUnits * QL::UnitScale;
}

void AQLMapBase::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	const UWorld* World = GetWorld();
	if (World && !World->IsGameWorld())
	{
		ClearGenerated();
		if (CubeMesh && BaseMaterial)
		{
			Build();
		}
	}
}

void AQLMapBase::PostInitializeComponents()
{
	Super::PostInitializeComponents();
	const UWorld* World = GetWorld();
	if (World && World->IsGameWorld() && Generated.Num() == 0 && CubeMesh && BaseMaterial)
	{
		Build();
	}
}

void AQLMapBase::BeginPlay()
{
	Super::BeginPlay();
	if (!HasAuthority())
	{
		return; // the server spawns the items, clients get them replicated
	}
	TArray<FQLItemPlacement> Items;
	GetItemPlacements(Items);
	for (const FQLItemPlacement& Placement : Items)
	{
		const FTransform Transform(GetActorTransform().TransformPosition(Q(Placement.Position)));
		if (AQLItem* Item = GetWorld()->SpawnActorDeferred<AQLItem>(AQLItem::StaticClass(), Transform, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn))
		{
			Item->Setup(Placement.Item, Placement.Wait, Placement.Count);
			Item->FinishSpawning(Transform);
		}
	}
}

void AQLMapBase::ClearGenerated()
{
	for (USceneComponent* Part : Generated)
	{
		if (IsValid(Part))
		{
			Part->DestroyComponent();
		}
	}
	Generated.Reset();
	Materials.Reset();
}

template <class T>
T* AQLMapBase::NewPart()
{
	T* Part = NewObject<T>(this, NAME_None, RF_Transient | RF_TextExportTransient);
	AdoptPart(Part);
	return Part;
}

void AQLMapBase::AdoptPart(USceneComponent* Part)
{
	if (GetWorld() && !GetWorld()->IsGameWorld())
	{
		Part->CreationMethod = EComponentCreationMethod::UserConstructionScript;
	}
	Part->SetupAttachment(Root);
	Generated.Add(Part);
}

UMaterialInstanceDynamic* AQLMapBase::MaterialFor(const FColor& Color)
{
	if (TObjectPtr<UMaterialInstanceDynamic>* Found = Materials.Find(Color.DWColor()))
	{
		return *Found;
	}
	UMaterialInstanceDynamic* Instance = UMaterialInstanceDynamic::Create(BaseMaterial, this);
	Instance->SetVectorParameterValue(TEXT("Color"), FLinearColor(Color));
	Materials.Add(Color.DWColor(), Instance);
	return Instance;
}

UStaticMeshComponent* AQLMapBase::AddBox(const FVector& Min, const FVector& Max, const FColor& Color, bool bCollision)
{
	return AddRotatedBox((Min + Max) * 0.5, Max - Min, FRotator::ZeroRotator, Color, bCollision);
}

UStaticMeshComponent* AQLMapBase::AddRotatedBox(const FVector& Center, const FVector& Size, const FRotator& Rotation, const FColor& Color, bool bCollision)
{
	UStaticMeshComponent* Box = NewPart<UStaticMeshComponent>();
	Box->SetMobility(EComponentMobility::Static);
	Box->SetStaticMesh(CubeMesh);
	Box->SetMaterial(0, MaterialFor(Color));
	Box->SetCollisionProfileName(bCollision ? UCollisionProfile::BlockAll_ProfileName : UCollisionProfile::NoCollision_ProfileName);
	Box->SetRelativeTransform(FTransform(Rotation, Q(Center), Size * (QL::UnitScale / 100.0)));
	Box->RegisterComponent();
	return Box;
}

void AQLMapBase::AddRamp(float X0, float Length, float YCenter, float Width, float AngleDeg, float PlatformDepth, const FColor& Color, const FColor& PlatformColor)
{
	// a tilted box whose top face runs from (X0, z 0) up to (X0 + Length, z Height); the rest is hidden in the floor
	const float Angle = FMath::DegreesToRadians(AngleDeg);
	const float Height = Length * FMath::Tan(Angle);
	const float Thickness = 32.f;
	const FVector Center(X0 + Length * 0.5f + FMath::Sin(Angle) * Thickness * 0.5f, YCenter, Height * 0.5f - FMath::Cos(Angle) * Thickness * 0.5f);
	const FVector Size(Length / FMath::Cos(Angle), Width, Thickness);
	AddRotatedBox(Center, Size, FRotator(AngleDeg, 0.f, 0.f), Color);
	if (PlatformDepth > 0.f)
	{
		AddBox(FVector(X0 + Length, YCenter - Width * 0.5f, 0.f), FVector(X0 + Length + PlatformDepth, YCenter + Width * 0.5f, Height), PlatformColor);
	}
}

void AQLMapBase::AddLabel(const FVector& Position, const FString& Text, const FColor& Color, float Size, float Yaw)
{
	UTextRenderComponent* Label = NewPart<UTextRenderComponent>();
	Label->SetMobility(EComponentMobility::Static);
	Label->SetText(FText::FromString(Text));
	Label->SetWorldSize(Size * QL::UnitScale);
	Label->SetTextRenderColor(Color);
	Label->SetHorizontalAlignment(EHTA_Center);
	Label->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Label->SetRelativeLocationAndRotation(Q(Position), FRotator(0.f, Yaw, 0.f));
	Label->RegisterComponent();
}

void AQLMapBase::AddFloorWithHoles(const FBox2D& Outer, const TArray<FBox2D>& Holes, const FColor& Color)
{
	// split the floor into x slabs; inside each slab, cover every y range that no hole occupies
	TArray<double> Xs = { Outer.Min.X, Outer.Max.X };
	for (const FBox2D& H : Holes)
	{
		Xs.Add(H.Min.X);
		Xs.Add(H.Max.X);
	}
	Xs.Sort();
	for (int32 I = 0; I + 1 < Xs.Num(); ++I)
	{
		const double X0 = Xs[I], X1 = Xs[I + 1];
		if (X1 - X0 < 0.5)
		{
			continue;
		}
		TArray<FVector2D> Blocked;
		for (const FBox2D& H : Holes)
		{
			if (H.Min.X < X1 - 0.25 && H.Max.X > X0 + 0.25)
			{
				Blocked.Add(FVector2D(H.Min.Y, H.Max.Y));
			}
		}
		Blocked.Sort([](const FVector2D& A, const FVector2D& B) { return A.X < B.X; });
		double Y = Outer.Min.Y;
		for (const FVector2D& Range : Blocked)
		{
			if (Range.X > Y)
			{
				AddBox(FVector(X0, Y, -64.0), FVector(X1, Range.X, 0.0), Color);
			}
			Y = FMath::Max(Y, Range.Y);
		}
		if (Outer.Max.Y > Y)
		{
			AddBox(FVector(X0, Y, -64.0), FVector(X1, Outer.Max.Y, 0.0), Color);
		}
	}
}

void AQLMapBase::AddContents(const FVector& Min, const FVector& Max, EQLContentsType Type)
{
	UQLContentsComponent* Volume = NewPart<UQLContentsComponent>();
	Volume->ContentsType = Type;
	Volume->SetRelativeLocation(Q((Min + Max) * 0.5));
	Volume->SetBoxExtent(Q((Max - Min) * 0.5));
	Volume->RegisterComponent();
}

void AQLMapBase::AddTrigger(const FVector& Min, const FVector& Max, EQLTriggerType Type, const FVector& Target, float DestinationYaw)
{
	UQLTriggerComponent* Trigger = NewPart<UQLTriggerComponent>();
	Trigger->TriggerType = Type;
	Trigger->SetRelativeLocation(Q((Min + Max) * 0.5));
	Trigger->SetBoxExtent(Q((Max - Min) * 0.5));
	Trigger->Target = GetActorTransform().TransformPosition(Q(Target));
	Trigger->DestinationRotation = FRotator(0.f, DestinationYaw + GetActorRotation().Yaw, 0.f);
	Trigger->RegisterComponent();
}

UPointLightComponent* AQLMapBase::AddLight(const FVector& Position, const FColor& Color, float RadiusU, float Intensity)
{
	UPointLightComponent* Light = NewPart<UPointLightComponent>();
	Light->SetMobility(EComponentMobility::Movable);
	Light->SetRelativeLocation(Q(Position));
	Light->SetLightColor(Color);
	Light->SetAttenuationRadius(static_cast<float>(RadiusU * QL::UnitScale));
	Light->SetIntensity(Intensity);
	Light->SetCastShadows(false);
	Light->RegisterComponent();
	return Light;
}
