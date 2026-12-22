#include "QLItems.h"
#include "QLBspMap.h"

#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "Net/UnrealNetwork.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLMeshComponent.h"
#include "QLEffects.h"
#include "QLLightGrid.h"
#include "QLMd3.h"
#include "QLGameState.h"
#include "QLShotTrace.h"
#include "QLPawn.h"
#include "QLCombatComponent.h"
#include "QLVolumes.h"
#include "QLQuakeAssets.h"
#include "QLQuakeFx.h"

namespace
{
	constexpr double PredictionRevertSeconds = 0.5;
	constexpr float BobAmplitude = 4.f;
	constexpr float SpinDegreesPerSecond = 360.f / 2.048f; // Quake: one turn every 2048 ms

	// the Quake Live models of an item (all drawn together, e.g. the cross and the glass sphere of health)
	TArray<const TCHAR*> QuakeModelsFor(QMove::ItemId Item)
	{
		using QMove::ItemId;
		switch (Item)
		{
		case ItemId::Shotgun: return { TEXT("models/weapons2/shotgun/shotgun.md3") };
		case ItemId::GrenadeLauncher: return { TEXT("models/weapons2/grenadel/grenadel.md3") };
		case ItemId::RocketLauncher: return { TEXT("models/weapons2/rocketl/rocketl.md3") };
		case ItemId::LightningGun: return { TEXT("models/weapons2/lightning/lightning.md3") };
		case ItemId::Railgun: return { TEXT("models/weapons2/railgun/railgun.md3") };
		case ItemId::PlasmaGun: return { TEXT("models/weapons2/plasma/plasma.md3") };
		case ItemId::Machinegun: return { TEXT("models/weapons2/machinegun/machinegun.md3"), TEXT("models/weapons2/machinegun/machinegun_barrel.md3") };
		case ItemId::Bullets: return { TEXT("models/powerups/ammo/machinegunam.md3") };
		case ItemId::Shells: return { TEXT("models/powerups/ammo/shotgunam.md3") };
		case ItemId::Grenades: return { TEXT("models/powerups/ammo/grenadeam.md3") };
		case ItemId::Rockets: return { TEXT("models/powerups/ammo/rocketam.md3") };
		case ItemId::Lightning: return { TEXT("models/powerups/ammo/lightningam.md3") };
		case ItemId::Slugs: return { TEXT("models/powerups/ammo/railgunam.md3") };
		case ItemId::Cells: return { TEXT("models/powerups/ammo/plasmaam.md3") };
		case ItemId::HealthSmall: return { TEXT("models/powerups/health/small_cross.md3"), TEXT("models/powerups/health/small_sphere.md3") };
		case ItemId::HealthMedium: return { TEXT("models/powerups/health/medium_cross.md3"), TEXT("models/powerups/health/medium_sphere.md3") };
		case ItemId::HealthLarge: return { TEXT("models/powerups/health/large_cross.md3"), TEXT("models/powerups/health/large_sphere.md3") };
		case ItemId::HealthMega: return { TEXT("models/powerups/health/mega_cross.md3"), TEXT("models/powerups/health/mega_sphere.md3") };
		case ItemId::ArmorShard: return { TEXT("models/powerups/armor/shard.md3") }; // Quake Live has no shader for shard_sphere
		case ItemId::ArmorGreen: return { TEXT("models/powerups/armor/armor_grn.md3") };
		case ItemId::ArmorYellow: return { TEXT("models/powerups/armor/armor_yel.md3") };
		case ItemId::ArmorRed: return { TEXT("models/powerups/armor/armor_red.md3") };
		case ItemId::Quad: return { TEXT("models/powerups/instant/quad.md3"), TEXT("models/powerups/instant/quad_ring.md3") };
		case ItemId::Haste: return { TEXT("models/powerups/instant/haste.md3"), TEXT("models/powerups/instant/haste_ring.md3") };
		case ItemId::Regeneration: return { TEXT("models/powerups/instant/regen.md3"), TEXT("models/powerups/instant/regen_ring.md3") };
		case ItemId::BattleSuit: return { TEXT("models/powerups/instant/enviro.md3"), TEXT("models/powerups/instant/enviro_ring.md3") };
		case ItemId::Invisibility: return { TEXT("models/powerups/instant/invis.md3"), TEXT("models/powerups/instant/invis_ring.md3") };
		case ItemId::Flight: return { TEXT("models/powerups/instant/flight.md3"), TEXT("models/powerups/instant/flight_ring.md3") };
		case ItemId::Teleporter: return { TEXT("models/powerups/holdable/teleporter.md3") };
		case ItemId::Medkit: return { TEXT("models/powerups/holdable/medkit.md3") };
		default: return {};
		}
	}
}

namespace
{
	// the Quake Live icon of an item (cg_simpleItems, like the HUD's icons)
	const TCHAR* IconFor(QMove::ItemId Item)
	{
		using QMove::ItemId;
		switch (Item)
		{
		case ItemId::Shotgun: return TEXT("icons/iconw_shotgun");
		case ItemId::GrenadeLauncher: return TEXT("icons/iconw_grenade");
		case ItemId::RocketLauncher: return TEXT("icons/iconw_rocket");
		case ItemId::LightningGun: return TEXT("icons/iconw_lightning");
		case ItemId::Railgun: return TEXT("icons/iconw_railgun");
		case ItemId::PlasmaGun: return TEXT("icons/iconw_plasma");
		case ItemId::Machinegun: return TEXT("icons/iconw_machinegun");
		case ItemId::Bullets: return TEXT("icons/icona_machinegun");
		case ItemId::Shells: return TEXT("icons/icona_shotgun");
		case ItemId::Grenades: return TEXT("icons/icona_grenade");
		case ItemId::Rockets: return TEXT("icons/icona_rocket");
		case ItemId::Lightning: return TEXT("icons/icona_lightning");
		case ItemId::Slugs: return TEXT("icons/icona_railgun");
		case ItemId::Cells: return TEXT("icons/icona_plasma");
		case ItemId::HealthSmall: return TEXT("icons/iconh_green");
		case ItemId::HealthMedium: return TEXT("icons/iconh_yellow");
		case ItemId::HealthLarge: return TEXT("icons/iconh_red");
		case ItemId::HealthMega: return TEXT("icons/iconh_mega");
		case ItemId::ArmorShard: return TEXT("icons/iconr_shard");
		case ItemId::ArmorGreen: return TEXT("icons/iconr_green");
		case ItemId::ArmorYellow: return TEXT("icons/iconr_yellow");
		case ItemId::ArmorRed: return TEXT("icons/iconr_red");
		case ItemId::Quad: return TEXT("icons/quad");
		case ItemId::Haste: return TEXT("icons/haste");
		case ItemId::Regeneration: return TEXT("icons/regen");
		case ItemId::BattleSuit: return TEXT("icons/envirosuit");
		case ItemId::Invisibility: return TEXT("icons/invis");
		case ItemId::Flight: return TEXT("icons/flight");
		case ItemId::Teleporter: return TEXT("icons/teleporter");
		case ItemId::Medkit: return TEXT("icons/medkit");
		default: return nullptr;
		}
	}
}

AQLItem::AQLItem()
{
	PrimaryActorTick.bCanEverTick = true;
	bReplicates = true;
	bAlwaysRelevant = true;
	SetReplicatingMovement(false);
	SetNetUpdateFrequency(10.f); // changes are rare; every change forces an update

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;

	Mesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Mesh"));
	Mesh->SetupAttachment(Root);
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetCastShadow(false);
	Mesh->SetCanEverAffectNavigation(false);

	Light = CreateDefaultSubobject<UPointLightComponent>(TEXT("Light"));
	Light->SetupAttachment(Mesh);
	Light->SetCastShadows(false);
	Light->SetIntensity(0.f);
}

void AQLItem::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AQLItem, ItemIdValue);
	DOREPLIFETIME(AQLItem, bAvailable);
	DOREPLIFETIME(AQLItem, RespawnAt);
	DOREPLIFETIME(AQLItem, bDropped);
	DOREPLIFETIME(AQLItem, DroppedAmmo);
}

void AQLItem::Setup(QMove::ItemId InId, float InWait, float InCount)
{
	ItemIdValue = static_cast<uint8>(InId);
	MapWait = InWait;
	MapCount = InCount;
}

double AQLItem::RespawnSeconds() const
{
	if (MapWait > 0.f)
	{
		return MapWait;
	}
	const FQLRules Rules = QLCvars::GetRules();
	return QMove::ItemRespawnMs(GetDef(), Rules.bTeamMode, Rules.WeaponRespawnMs) / 1000.0;
}

void AQLItem::SetupDropped(QMove::ItemId InId, int32 Ammo, const FVector& QuakeVelocity)
{
	ItemIdValue = static_cast<uint8>(InId);
	bDropped = true;
	DroppedAmmo = Ammo;
	DropVelocity = QMove::Vec3(static_cast<float>(QuakeVelocity.X), static_cast<float>(QuakeVelocity.Y), static_cast<float>(QuakeVelocity.Z));
	SetReplicatingMovement(true); // a dropped weapon flies and lands
}

double AQLItem::ServerTimeSeconds() const
{
	const AGameStateBase* GameState = GetWorld() ? GetWorld()->GetGameState() : nullptr;
	return GameState ? GameState->GetServerWorldTimeSeconds() : (GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0);
}

void AQLItem::BeginPlay()
{
	Super::BeginPlay();
	if (UQLWorldSubsystem* Subsystem = GetWorld()->GetSubsystem<UQLWorldSubsystem>())
	{
		Subsystem->RegisterItem(this);
	}
	if (HasAuthority())
	{
		DroppedAtSeconds = ServerTimeSeconds();
		// powerups first appear 30-60 s after the start (section 17)
		if (GetDef().Category == QMove::ItemCategory::Powerup && !bDropped)
		{
			bAvailable = false;
			bInitialDelay = true;
			RespawnAt = ServerTimeSeconds() + FMath::FRandRange(30.0, 60.0);
		}
	}
	SetupVisual();
}

void AQLItem::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UQLWorldSubsystem* Subsystem = GetWorld() ? GetWorld()->GetSubsystem<UQLWorldSubsystem>() : nullptr)
	{
		Subsystem->UnregisterItem(this);
	}
	Super::EndPlay(EndPlayReason);
}

QMove::Vec3 AQLItem::GetQuakeOrigin() const
{
	return QL::ToQuake(GetActorLocation());
}

bool AQLItem::IsTouchable() const
{
	if (!bAvailable || ItemIdValue == 0)
	{
		return false;
	}
	return HasAuthority() || FPlatformTime::Seconds() - PredictedTakenSeconds > PredictionRevertSeconds;
}

bool AQLItem::IsTimed() const
{
	using QMove::ItemId;
	const ItemId Id = GetItemId();
	return !bDropped && (Id == ItemId::HealthMega || Id == ItemId::ArmorRed || Id == ItemId::ArmorYellow || Id == ItemId::ArmorGreen
		|| GetDef().Category == QMove::ItemCategory::Powerup);
}

bool AQLItem::IsCategoryEnabled() const
{
	return bDropped ? GetDef().Category == QMove::ItemCategory::Weapon || CategoryEnabled(GetDef().Category) : CategoryEnabled(GetDef().Category);
}

bool AQLItem::CategoryEnabled(QMove::ItemCategory Category)
{
	const FQLRules Rules = QLCvars::GetRules();
	switch (Category)
	{
	case QMove::ItemCategory::Weapon: return Rules.bSpawnWeapons;
	case QMove::ItemCategory::Ammo: return Rules.bSpawnAmmo;
	case QMove::ItemCategory::Health: return Rules.bSpawnHealth;
	case QMove::ItemCategory::Armor: return Rules.bSpawnArmor;
	case QMove::ItemCategory::Powerup:
	case QMove::ItemCategory::Holdable: return Rules.bSpawnPowerups;
	default: return false;
	}
}

void AQLItem::ServerTaken(AQLPawn* By)
{
	if (bDropped)
	{
		Destroy();
		return;
	}
	const FQLRules Rules = QLCvars::GetRules();
	bAvailable = false;
	if (GetDef().Id == QMove::ItemId::HealthMega && By && QLCvars::MegaRespawnAfterBonus())
	{
		// no timer yet (the HUD shows "-"): it starts in ServerTick once the bonus health is gone
		MegaHolder = By;
		bWaitForHolder = true;
		RespawnAt = 0.0;
		ForceNetUpdate();
		OnRep_Available();
		return;
	}
	RespawnAt = ServerTimeSeconds() + RespawnSeconds();
	ForceNetUpdate();
	OnRep_Available();
}

void AQLItem::ServerResetForMatch()
{
	if (bDropped)
	{
		Destroy();
		return;
	}
	if (!IsCategoryEnabled())
	{
		// switched off by the factory (Clan Arena: no items): stays away at the match start too
		bDisabled = true;
		bAvailable = false;
		RespawnAt = 0.0;
	}
	else if (GetDef().Category == QMove::ItemCategory::Powerup)
	{
		bAvailable = false;
		bInitialDelay = true;
		RespawnAt = ServerTimeSeconds() + FMath::FRandRange(30.0, 60.0);
	}
	else if (!bAvailable)
	{
		bAvailable = true;
		RespawnAt = 0.0;
		OnRep_Available();
	}
	ForceNetUpdate();
}

void AQLItem::PredictTaken()
{
	PredictedTakenSeconds = FPlatformTime::Seconds();
}

void AQLItem::OnRep_Available()
{
	if (bAvailable && GetWorld() && GetWorld()->GetNetMode() != NM_DedicatedServer && HasActorBegunPlay())
	{
		// respawn (section 17): the Quake Live model grows from nothing within a second (cg_itemFx 4), the
		// placeholder flashes; and the respawn sound
		if (QuakeMesh)
		{
			GrowStartSeconds = FPlatformTime::Seconds();
		}
		else
		{
			QLFx::Flash(GetWorld(), GetActorLocation() + FVector(0.0, 0.0, 10.0 * QL::UnitScale), GetColor(), 24.f, 120.f, 0.4f);
		}
		QLFx::Sound(GetWorld(), EQLSound::ItemRespawn, GetActorLocation());
	}
}

void AQLItem::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (HasAuthority())
	{
		ServerTick(DeltaSeconds);
	}
	UpdateVisual(DeltaSeconds);
	if (GetNetMode() != NM_DedicatedServer)
	{
		AQLBspMap::UpdateActorFog(this, GetActorLocation(), bFogged);
	}
}

void AQLItem::ServerTick(float DeltaSeconds)
{
	const double Now = ServerTimeSeconds();

	// factory switches (g_spawnItem*): disabled items are gone until they are enabled again
	if (!IsCategoryEnabled())
	{
		if (!bDisabled)
		{
			bDisabled = true;
			bAvailable = false;
			RespawnAt = 0.0;
			ForceNetUpdate();
		}
		return;
	}
	if (bDisabled)
	{
		bDisabled = false;
		bAvailable = true;
		ForceNetUpdate();
		OnRep_Available();
	}

	if (bWaitForHolder)
	{
		const AQLPawn* Holder = MegaHolder.Get();
		const UQLCombatComponent* Combat = Holder ? Holder->GetCombat() : nullptr;
		if (!Combat || Combat->IsDead() || Combat->GetHealth() <= Combat->GetMaxHealth())
		{
			bWaitForHolder = false;
			MegaHolder = nullptr;
			RespawnAt = Now + RespawnSeconds();
			ForceNetUpdate();
			if (QLCvars::LogShots())
			{
				UE_LOG(LogQL, Display, TEXT("QLNET item: mega health timer starts (%.0f s)"), RespawnAt - Now);
			}
		}
	}
	if (bInitialDelay && !QLCvars::GetRules().bPowerupStartDelay)
	{
		RespawnAt = FMath::Min(RespawnAt, Now); // g_powerupStartDelay 0: no first-spawn delay
	}
	if (!bAvailable && RespawnAt > 0.0 && Now >= RespawnAt)
	{
		bAvailable = true;
		bInitialDelay = false;
		RespawnAt = 0.0;
		ForceNetUpdate();
		OnRep_Available();
		if (QLCvars::LogShots())
		{
			UE_LOG(LogQL, Display, TEXT("QLNET item: %s respawned"), ANSI_TO_TCHAR(GetDef().Name));
		}
		if (GetDef().Category == QMove::ItemCategory::Powerup)
		{
			if (AQLGameState* GameState = GetWorld()->GetGameState<AQLGameState>())
			{
				GameState->MulticastObituary(FString::Printf(TEXT("The %s has spawned"), ANSI_TO_TCHAR(GetDef().Name)));
			}
		}
	}

	if (bDropped)
	{
		// a dropped weapon falls (gravity 800) until it rests on a floor, and disappears after 30 s
		if (!bResting)
		{
			const float Dt = FMath::Min(DeltaSeconds, 0.05f);
			const QMove::Vec3 Pos = GetQuakeOrigin();
			DropVelocity.Z -= 800.f * Dt;
			const QMove::Vec3 Bottom(0.f, 0.f, -QMove::ItemHalfSize);
			FQLShotTraceProvider Shot(GetWorld());
			QMove::TraceResult Hit;
			Shot.Trace(Hit, Pos + Bottom, Pos + Bottom + DropVelocity * Dt, QMove::Vec3(), QMove::Vec3());
			QMove::Vec3 NewPos = Hit.EndPos - Bottom;
			if (Hit.Fraction < 1.f || Hit.bStartSolid)
			{
				if (Hit.Normal.Z > 0.7f || Hit.bStartSolid)
				{
					bResting = true;
					if (QLCvars::LogShots())
					{
						const bool bPowerup = GetDef().Category == QMove::ItemCategory::Powerup;
						UE_LOG(LogQL, Display, TEXT("QLNET item: dropped %s landed at (%.0f %.0f %.0f), %d %s, gone in %d s"), ANSI_TO_TCHAR(GetDef().Name),
							NewPos.X, NewPos.Y, NewPos.Z, DroppedAmmo, bPowerup ? TEXT("s left") : TEXT("ammo"),
							bPowerup ? FMath::Min(DroppedAmmo, 30) : 30);
					}
				}
				else
				{
					DropVelocity = QMove::Vec3(-DropVelocity.X * 0.5f, -DropVelocity.Y * 0.5f, DropVelocity.Z); // bounce off walls
				}
			}
			SetActorLocation(QL::ToUE(NewPos));
		}
		// a dropped powerup lasts only as long as its time left (Quake III), anything else 30 s
		const double Lifetime = (GetDef().Category == QMove::ItemCategory::Powerup && DroppedAmmo > 0)
			? FMath::Min(static_cast<double>(DroppedAmmo), QMove::DroppedItemLifetimeMs / 1000.0) : QMove::DroppedItemLifetimeMs / 1000.0;
		if (Now - DroppedAtSeconds > Lifetime)
		{
			Destroy();
		}
	}
}

FLinearColor AQLItem::GetColor() const
{
	using QMove::ItemId;
	const QMove::ItemDef& Def = GetDef();
	switch (Def.Category)
	{
	case QMove::ItemCategory::Weapon:
	case QMove::ItemCategory::Ammo:
		return QLFx::WeaponColor(static_cast<uint8>(Def.Param));
	case QMove::ItemCategory::Health:
		return Def.Id == ItemId::HealthMega ? FLinearColor(0.2f, 0.45f, 1.f)
			: (Def.Id == ItemId::HealthSmall ? FLinearColor(0.3f, 1.f, 0.3f) : (Def.Id == ItemId::HealthMedium ? FLinearColor(1.f, 0.9f, 0.2f) : FLinearColor(1.f, 0.55f, 0.1f)));
	case QMove::ItemCategory::Armor:
		return Def.Id == ItemId::ArmorRed ? FLinearColor(1.f, 0.1f, 0.1f)
			: (Def.Id == ItemId::ArmorYellow ? FLinearColor(1.f, 0.85f, 0.1f) : FLinearColor(0.2f, 0.9f, 0.2f));
	case QMove::ItemCategory::Powerup:
		switch (Def.Id)
		{
		case ItemId::Quad: return FLinearColor(0.2f, 0.4f, 1.f);
		case ItemId::Haste: return FLinearColor(1.f, 0.6f, 0.1f);
		case ItemId::Regeneration: return FLinearColor(1.f, 0.15f, 0.15f);
		case ItemId::BattleSuit: return FLinearColor(1.f, 0.8f, 0.2f);
		case ItemId::Invisibility: return FLinearColor(0.8f, 0.8f, 0.9f);
		default: return FLinearColor(0.7f, 0.3f, 1.f);
		}
	case QMove::ItemCategory::Holdable:
		return Def.Id == ItemId::Medkit ? FLinearColor(1.f, 1.f, 1.f) : FLinearColor(0.2f, 1.f, 0.9f);
	default:
		return FLinearColor::White;
	}
}

void AQLItem::SetupVisual()
{
	if (bVisualSetup || ItemIdValue == 0 || (GetWorld() && GetWorld()->GetNetMode() == NM_DedicatedServer))
	{
		return;
	}
	bVisualSetup = true;
	const QMove::ItemDef& Def = GetDef();
	const FLinearColor Color = GetColor();

	// the Quake Live model if the Quake files are there
	const TArray<const TCHAR*> Models = QuakeModelsFor(Def.Id);
	TSharedPtr<const FQLMd3> First = Models.Num() > 0 ? FQLMd3::Load(Models[0]) : nullptr;
	if (First.IsValid())
	{
		QuakeMesh = NewObject<UQLMeshComponent>(this, TEXT("QuakeMesh"), RF_Transient);
		QuakeMesh->SetupAttachment(Root);
		QuakeMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		QuakeMesh->SetCastShadow(false);
		// weapons lie 1.5 times bigger and centered on the spot, like Quake III
		const bool bWeapon = Def.Category == QMove::ItemCategory::Weapon;
		const double Scale = bWeapon ? 1.5 : 1.0;
		const FVector Center = bWeapon ? QLMd3::FromQ3(First->FrameBounds[0].GetCenter()) * Scale : FVector::ZeroVector;
		const FTransform Place(FQuat::Identity, -Center, FVector(Scale));
		const float Brightness = FMath::Pow(2.f, QLCvars::Exposure());
		for (const TCHAR* Path : Models)
		{
			if (TSharedPtr<const FQLMd3> Model = FQLMd3::Load(Path))
			{
				// a barrel (machinegun) sits on the gun's tag_barrel
				const FQLMd3Tag* Barrel = FCString::Strstr(Path, TEXT("_barrel")) ? First->FindTag(TEXT("tag_barrel")) : nullptr;
				// a powerup's ring gets its own mesh: it spins against the powerup (Quake Live)
				UQLMeshComponent* Target = QuakeMesh;
				if (FCString::Strstr(Path, TEXT("_ring")) && !RingMesh)
				{
					RingMesh = NewObject<UQLMeshComponent>(this, TEXT("RingMesh"), RF_Transient);
					RingMesh->SetupAttachment(QuakeMesh);
					RingMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
					RingMesh->SetCastShadow(false);
					RingModel = QuakeModels.Num();
					Target = RingMesh;
				}
				QLMd3::AddToMesh(Target, *Model, 0, Barrel ? QLMd3::TagTransform(*Barrel) * Place : Place, this, Brightness, FString(), 0.0, nullptr,
					&QuakeSections.AddDefaulted_GetRef());
				QuakeModels.Add(Model);
			}
		}
		QuakeMesh->RegisterComponent();
		if (RingMesh)
		{
			RingMesh->RegisterComponent();
		}
		Mesh->SetVisibility(false);
		Light->AttachToComponent(QuakeMesh, FAttachmentTransformRules::KeepRelativeTransform);
	}
	const TCHAR* Shape = TEXT("Cube");
	FVector SizeU(10.0);
	float LightIntensity = 0.f;
	switch (Def.Category)
	{
	case QMove::ItemCategory::Weapon: SizeU = FVector(24.0, 5.0, 6.0); break;
	case QMove::ItemCategory::Ammo: SizeU = FVector(9.0); break;
	case QMove::ItemCategory::Health:
		Shape = TEXT("Sphere");
		SizeU = FVector(Def.Id == QMove::ItemId::HealthMega ? 22.0 : (Def.Id == QMove::ItemId::HealthSmall ? 8.0 : 14.0));
		LightIntensity = Def.Id == QMove::ItemId::HealthMega ? 3000.f : 0.f;
		break;
	case QMove::ItemCategory::Armor:
		SizeU = Def.Id == QMove::ItemId::ArmorShard ? FVector(6.0) : FVector(18.0, 18.0, 22.0);
		LightIntensity = Def.Id == QMove::ItemId::ArmorRed ? 2000.f : 0.f;
		break;
	case QMove::ItemCategory::Powerup:
		Shape = TEXT("Sphere");
		SizeU = FVector(20.0);
		LightIntensity = 6000.f;
		break;
	case QMove::ItemCategory::Holdable:
		Shape = TEXT("Cylinder");
		SizeU = FVector(12.0, 12.0, 14.0);
		break;
	default:
		break;
	}
	if (!QuakeMesh)
	{
		Mesh->SetStaticMesh(QLFx::BasicMesh(Shape));
		Mesh->SetRelativeScale3D(SizeU * QL::UnitScale / 100.0);
		Mesh->SetMaterial(0, QLFx::ColorMaterial(this, Color));
	}
	Light->SetLightColor(Color);
	Light->SetAttenuationRadius(static_cast<float>(160.0 * QL::UnitScale));
	Light->SetIntensity(LightIntensity);
	Light->SetVisibility(LightIntensity > 0.f);
}

bool AQLItem::SetupIcon()
{
	if (IconMesh || bIconTried)
	{
		return IconMesh != nullptr;
	}
	bIconTried = true;
	const TCHAR* Icon = IconFor(GetItemId());
	if (!Icon || !FQLQuakeAssets::Get().LoadQuakeImage(Icon, true))
	{
		return false;
	}
	FQ3Layer Layer;
	Layer.Image = Icon;
	Layer.Blend = EQ3Blend::Translucent;
	Layer.bLit = false;
	Layer.bPicmip = false;
	Layer.bClamp = true;
	UMaterialInstanceDynamic* Material = FQLQuakeAssets::Get().MakeLayerMaterial(this, Layer, nullptr, 1.f);
	if (!Material)
	{
		return false;
	}
	IconMesh = NewObject<UQLMeshComponent>(this, TEXT("IconMesh"), RF_Transient);
	IconMesh->SetupAttachment(Root);
	IconMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	IconMesh->SetCastShadow(false);
	IconMesh->SetUsingAbsoluteRotation(true);
	// a square of 1 u half size in the plane facing +X (scaled to cg_simpleItemsRadius)
	const double S = QL::UnitScale;
	const TArray<FVector> V = { FVector(0.0, S, S), FVector(0.0, -S, S), FVector(0.0, -S, -S), FVector(0.0, S, -S) };
	const TArray<FVector2D> UV = { FVector2D(0.0, 0.0), FVector2D(1.0, 0.0), FVector2D(1.0, 1.0), FVector2D(0.0, 1.0) };
	const TArray<int32> Tris = { 0, 1, 2, 0, 2, 3, 0, 2, 1, 0, 3, 2 };
	IconMesh->CreateMeshSection(0, V, Tris, {}, UV, {}, {}, false);
	IconMesh->SetMaterial(0, Material);
	IconMesh->RegisterComponent();
	IconMesh->SetVisibility(false);
	return true;
}

void AQLItem::UpdateVisual(float DeltaSeconds)
{
	if (!GetWorld() || GetWorld()->GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	SetupVisual();
	const bool bAvailableHere = bAvailable && (HasAuthority() || FPlatformTime::Seconds() - PredictedTakenSeconds > PredictionRevertSeconds);
	// cg_simpleItems: the icon instead of the model
	const bool bIcon = bAvailableHere && QLCvars::SimpleItems() && SetupIcon();
	const bool bVisible = bAvailableHere && !bIcon;
	USceneComponent* Visual = QuakeMesh ? static_cast<USceneComponent*>(QuakeMesh) : static_cast<USceneComponent*>(Mesh);
	if (Visual->IsVisible() != bVisible)
	{
		Visual->SetVisibility(bVisible, true);
	}
	if (IconMesh && IconMesh->IsVisible() != bIcon)
	{
		IconMesh->SetVisibility(bIcon);
	}
	if (bIcon)
	{
		// Quake Live: the icon floats at the item (cg_simpleItemsHeightOffset), bobbing like the models (cg_simpleItemsBob)
		const double IconSeconds = FPlatformTime::Seconds();
		const float IconBob = (!bDropped && QLCvars::SimpleItemsBob())
			? BobAmplitude + static_cast<float>(FMath::Cos(FMath::Fmod(IconSeconds * 5.0 + 5.0, 2.0 * UE_DOUBLE_PI))) * BobAmplitude : 0.f;
		const float IconRadius = QLCvars::SimpleItemsRadius();
		IconMesh->SetRelativeLocation(FVector(0.0, 0.0, (IconBob + QLCvars::SimpleItemsHeightOffset()) * QL::UnitScale));
		IconMesh->SetRelativeScale3D(FVector(IconRadius));
		IconMesh->SetWorldRotation(QLQuakeFx::FacingCamera(GetWorld(), 0.f));
	}
	if (!bVisible)
	{
		return;
	}
	// floating and rotating presentation (cg_itemFx 1 bob, 2 rotate); the touch box stays on the floor
	const int32 ItemFx = QLCvars::ItemFx();
	if (ItemFx & 2)
	{
		SpinYaw = FMath::Fmod(SpinYaw + SpinDegreesPerSecond * DeltaSeconds, 360.f);
	}
	// spin, bob, growth and light only follow the time: an item certainly outside the picture is left as it is and
	// comes into view in the right position (performance, user 23.11.: every moved mesh is entered into the
	// renderer's scene anew, 33 items on campgrounds each frame)
	if (!QLQuakeFx::MaybeInView(GetWorld(), GetActorLocation(), 48.0 * QL::UnitScale))
	{
		return;
	}
	// in double: the platform clock counts from the PC start, as a float it moves in steps of up to 0.125 s
	const double Seconds = FPlatformTime::Seconds();
	if (QuakeMesh)
	{
		// Quake III: the model's origin is the item's origin, bobbing 0..8 u above it every 1.26 s
		const float Bob = (bDropped || !(ItemFx & 1)) ? 0.f
			: BobAmplitude + static_cast<float>(FMath::Cos(FMath::Fmod(Seconds * 5.0 + 5.0, 2.0 * UE_DOUBLE_PI))) * BobAmplitude;
		QuakeMesh->SetRelativeLocationAndRotation(FVector(0.0, 0.0, Bob * QL::UnitScale), FRotator(0.f, SpinYaw, 0.f));
		if (RingMesh)
		{
			RingMesh->SetRelativeRotation(FRotator(0.f, -2.f * SpinYaw, 0.f)); // the same speed the other way round
		}
		// respawned: grows from nothing within a second (cg_itemFx 4)
		const double Grow = (ItemFx & 4) ? FMath::Clamp(Seconds - GrowStartSeconds, 0.0, 1.0) : 1.0;
		QuakeMesh->SetRelativeScale3D(FVector(FMath::Max(Grow, 0.01)));
		// lit by the map's light grid (the shading follows the turning model, 30 times a second)
		if (Seconds >= NextLightSeconds)
		{
			NextLightSeconds = Seconds + 1.0 / 30.0;
			const FQLModelLight ItemLight = FQLLightGrid::Get().Sample(QuakeMesh->GetComponentLocation());
			for (int32 I = 0; I < QuakeModels.Num() && I < QuakeSections.Num(); ++I)
			{
				QLMd3::ApplyLight(I == RingModel && RingMesh ? RingMesh.Get() : QuakeMesh.Get(), *QuakeModels[I], QuakeSections[I], ItemLight);
			}
		}
		return;
	}
	const float Height = (QLCvars::GetRules().ItemHeight - QMove::ItemHalfSize) * 0.6f;
	const float Bob = bDropped ? 0.f : BobAmplitude * static_cast<float>(FMath::Sin(FMath::Fmod(Seconds * 2.0, 2.0 * UE_DOUBLE_PI)));
	Mesh->SetRelativeLocationAndRotation(FVector(0.0, 0.0, (Height + Bob) * QL::UnitScale), FRotator(0.f, SpinYaw, 0.f));
}
