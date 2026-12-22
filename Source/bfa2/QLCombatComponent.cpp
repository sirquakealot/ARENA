#include "QLCombatComponent.h"
#include "QLPlayerState.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "Net/UnrealNetwork.h"
#include "QItems.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLCorpse.h"
#include "QLPortal.h"
#include "QLDiag.h"
#include "QLEffects.h"
#include "QLQuakeFx.h"
#include "QLQuakeSounds.h"
#include "Containers/Ticker.h"
#include "QLGameMode.h"
#include "QLGameState.h"
#include "QLItems.h"
#include "QLMovementComponent.h"
#include "QLMovers.h"
#include "QLPawn.h"
#include "QLPlayerController.h"
#include "QLShotTrace.h"
#include "QLVolumes.h"
#include "QLServerLog.h"
#include "QRules.h"

namespace
{
	constexpr int32 GibHealth = -40;
	constexpr double RespawnDelay = 1.7;
	constexpr double EnvironmentDamageInterval = 0.7;
	constexpr double HazardCreditSeconds = 3.0;

	bool IsSolidPlayer(const AQLPawn* Pawn)
	{
		if (!Pawn || !Pawn->GetQLMovement())
		{
			return false;
		}
		const QMove::PmType Type = Pawn->GetQLMovement()->GetMoveState().Type;
		return Type == QMove::PmType::Normal;
	}

	// what shots and splash hit: living players, and dead bodies that are still whole (com_blood 1: they can be shot
	// apart, Quake III)
	// race: the other players are ghosts (Quake Live's race: no player collision, no telefrags, others' shots pass)
	bool IsRaceGhost(const AQLPawn* Pawn, const AActor* Shooter)
	{
		const UWorld* World = Pawn ? Pawn->GetWorld() : nullptr;
		const AQLGameState* State = World ? World->GetGameState<AQLGameState>() : nullptr;
		return Pawn != Shooter && State && State->IsRace();
	}

	bool IsShootable(const AQLPawn* Pawn, const AActor* Shooter)
	{
		if (IsRaceGhost(Pawn, Shooter))
		{
			return false;
		}
		if (IsSolidPlayer(Pawn))
		{
			return true;
		}
		const UQLCombatComponent* Combat = Pawn ? Pawn->GetCombat() : nullptr;
		return Combat && Combat->IsDead() && !Combat->IsGibbed() && QLCvars::ComBlood()
			&& Pawn->GetQLMovement()->GetMoveState().Type == QMove::PmType::Dead;
	}

	void PlayerBox(const AQLPawn* Pawn, QMove::Vec3& Min, QMove::Vec3& Max)
	{
		const QMove::PlayerMoveState& S = Pawn->GetQLMovement()->GetMoveState();
		Min = S.Origin + S.Mins();
		Max = S.Origin + S.Maxs();
	}

	EQLSound FireSound(uint8 Weapon)
	{
		return static_cast<EQLSound>(FMath::Clamp<int32>(Weapon - 1, 0, static_cast<int32>(EQLSound::FirePlasma)));
	}

	EQLDeathCause DirectCause(uint8 Weapon)
	{
		switch (static_cast<QMove::Weapon>(Weapon))
		{
		case QMove::Weapon::GrenadeLauncher: return EQLDeathCause::Grenade;
		case QMove::Weapon::PlasmaGun: return EQLDeathCause::Plasma;
		default: return EQLDeathCause::Rocket;
		}
	}

	EQLDeathCause SplashCause(uint8 Weapon)
	{
		switch (static_cast<QMove::Weapon>(Weapon))
		{
		case QMove::Weapon::GrenadeLauncher: return EQLDeathCause::GrenadeSplash;
		case QMove::Weapon::PlasmaGun: return EQLDeathCause::PlasmaSplash;
		default: return EQLDeathCause::RocketSplash;
		}
	}

	void ViewVectors(float Pitch, float Yaw, QMove::Vec3& F, QMove::Vec3& R, QMove::Vec3& U)
	{
		QMove::AngleVectors(Pitch, Yaw, &F, &R, &U);
	}
}

UQLCombatComponent::UQLCombatComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PostPhysics;
	SetIsReplicatedByDefault(true);
}

void UQLCombatComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UQLCombatComponent, Health);
	DOREPLIFETIME(UQLCombatComponent, Armor);
	DOREPLIFETIME(UQLCombatComponent, MaxHealth);
	DOREPLIFETIME(UQLCombatComponent, bDead);
	DOREPLIFETIME(UQLCombatComponent, bGibbed);
	DOREPLIFETIME_CONDITION(UQLCombatComponent, HoldableItem, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(UQLCombatComponent, PowerupEnds, COND_OwnerOnly);
}

double UQLCombatComponent::ServerClockSeconds() const
{
	const AGameStateBase* GameState = GetWorld() ? GetWorld()->GetGameState() : nullptr;
	return GameState ? GameState->GetServerWorldTimeSeconds() : Now();
}

float UQLCombatComponent::GetPowerupSecondsLeft(int32 BitIndex) const
{
	if (BitIndex < 0 || BitIndex >= NumPowerups)
	{
		return 0.f;
	}
	return static_cast<float>(FMath::Max(PowerupEnds[BitIndex] - ServerClockSeconds(), 0.0));
}

const FString& UQLCombatComponent::GetPickupText(double& OutAgeSeconds) const
{
	OutAgeSeconds = FPlatformTime::Seconds() - PickupTextSeconds;
	return PickupText;
}

void UQLCombatComponent::ServerAddPowerup(QMove::PlayerMoveState& S, uint32 Bit, double Seconds)
{
	const int32 Index = static_cast<int32>(FMath::CountTrailingZeros(Bit));
	if (Index < 0 || Index >= NumPowerups)
	{
		return;
	}
	// picking up a powerup you already have adds its time (Quake III)
	PowerupEnds[Index] = FMath::Max(PowerupEnds[Index], ServerClockSeconds()) + Seconds;
	S.Powerups |= Bit;
}

AQLPawn* UQLCombatComponent::GetQLPawn() const
{
	return Cast<AQLPawn>(GetOwner());
}

UQLMovementComponent* UQLCombatComponent::GetMovement() const
{
	const AQLPawn* Pawn = GetQLPawn();
	return Pawn ? Pawn->GetQLMovement() : nullptr;
}

double UQLCombatComponent::Now() const
{
	return GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
}

void UQLCombatComponent::RefreshWeaponSettings()
{
	if (GetOwner() && GetOwner()->HasAuthority())
	{
		QLCvars::ReadWeaponSettings(Weapons);
		return;
	}
	const AQLGameState* GameState = GetWorld() ? GetWorld()->GetGameState<AQLGameState>() : nullptr;
	if (!GameState || !GameState->GetWeaponSettings(Weapons))
	{
		QLCvars::ReadWeaponSettings(Weapons);
	}
}

float UQLCombatComponent::GetDamageFlash() const
{
	return FMath::Clamp(1.f - static_cast<float>((FPlatformTime::Seconds() - DamageFlashTime) / 0.35), 0.f, 1.f);
}

float UQLCombatComponent::GetHitMarker() const
{
	return FMath::Clamp(1.f - static_cast<float>((FPlatformTime::Seconds() - HitMarkerTime) / 0.15), 0.f, 1.f);
}

float UQLCombatComponent::GetDamageDirection(FVector& OutTowardsSource) const
{
	OutTowardsSource = DamageFrom;
	if (DamageFrom.IsNearlyZero())
	{
		return 0.f;
	}
	return FMath::Clamp(1.f - static_cast<float>((FPlatformTime::Seconds() - DamageFlashTime) / 1.0), 0.f, 1.f);
}

FRotator UQLCombatComponent::GetViewKick() const
{
	// quick kick, linear return within 0.25 s
	const float Alpha = FMath::Clamp(1.f - static_cast<float>((FPlatformTime::Seconds() - DamageFlashTime) / 0.25), 0.f, 1.f);
	return KickAmount * (Alpha * QLCvars::KickScale());
}

double UQLCombatComponent::GetSecondsSinceDeath() const
{
	return FPlatformTime::Seconds() - DeathRealSeconds;
}

// -------------------------------------------------------------------------------------------------
// Spawn

void UQLCombatComponent::ResetForSpawn(QMove::PlayerMoveState& S)
{
	const FQLRules Rules = QLCvars::GetRules();
	MaxHealth = Rules.MaxHealth;
	Health = Rules.MaxHealth + Rules.HealthBonus;
	Armor = Rules.StartingArmor;
	bDead = false;
	bGibbed = false;
	VampiricRemainder = 0.f;
	LastAttacker = nullptr;
	Killer = nullptr;
	NextTickDown = Now() + 1.0;
	HoldableItem = 0;
	for (double& End : PowerupEnds)
	{
		End = 0.0;
	}

	S.OwnedWeapons = Rules.StartingWeapons != 0 ? Rules.StartingWeapons : QMove::WeaponBit(1);
	for (int32 W = 1; W < QMove::NumWeaponSlots; ++W)
	{
		const bool bOwned = (S.OwnedWeapons & QMove::WeaponBit(W)) != 0;
		S.Ammo[W] = static_cast<int16>(!bOwned ? 0 : ((Rules.bInfiniteAmmo || W == 1) ? -1 : FMath::Clamp(Rules.StartingAmmo[W], -1, 200)));
	}
	S.Weapon = 1;
	if (S.OwnedWeapons & QMove::WeaponBit(2))
	{
		S.Weapon = 2;
	}
	else
	{
		for (int32 W = QMove::NumWeaponSlots - 1; W >= 1; --W)
		{
			if (S.OwnedWeapons & QMove::WeaponBit(W)) { S.Weapon = static_cast<uint8>(W); break; }
		}
	}
	S.WeaponStateValue = QMove::WeaponState::Ready;
	S.WeaponTime = 0.0;
	S.Powerups = 0;
}

// -------------------------------------------------------------------------------------------------
// Per command (server, shooter prediction)

AQLPawn* UQLCombatComponent::TraceGauntlet(const QMove::PlayerMoveState& S, const QMove::Vec3& Forward) const
{
	const QMove::Vec3 Start = QMove::MuzzlePoint(S, Forward);
	FQLShotTraceProvider Shot(GetWorld());
	QMove::TraceResult World;
	Shot.Trace(World, Start, Start + Forward * QMove::GauntletRange, QMove::Vec3(), QMove::Vec3());
	const float Reach = QMove::GauntletRange * World.Fraction;
	AQLPawn* Best = nullptr;
	float BestDist = Reach;
	// the server checks the others where this player saw them (lag compensation, like all hitscan)
	const bool bRewind = GetOwner()->HasAuthority() && GetMovement();
	const double RewindTime = bRewind ? GetMovement()->GetShotRewindTime() : 0.0;
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		if (*It == GetOwner() || !IsShootable(*It, GetOwner()))
		{
			continue;
		}
		QMove::Vec3 Min, Max;
		if (!bRewind || !It->GetQLMovement()->GetBoxAtTime(RewindTime, Min, Max))
		{
			PlayerBox(*It, Min, Max);
		}
		float Dist = 0.f;
		if (QMove::RayPlayer(Start, Forward, BestDist, Min, Max, QLCvars::GetHitShape(), Dist) && Dist <= BestDist)
		{
			Best = *It;
			BestDist = Dist;
		}
	}
	return Best;
}

void UQLCombatComponent::BeforeStep(QMove::PlayerMoveState& S, const QMove::UserCmd& Cmd)
{
	GauntletTarget = nullptr;
	S.bGauntletHit = false;
	if (S.Type != QMove::PmType::Normal || S.Weapon != static_cast<uint8>(QMove::Weapon::Gauntlet) || !(Cmd.Buttons & QMove::Button::Attack))
	{
		return;
	}
	QMove::Vec3 F, R, U;
	ViewVectors(QMove::NormalizeAngle180(QMove::ShortToAngle(Cmd.Angles[0])), QMove::ShortToAngle(Cmd.Angles[1]), F, R, U);
	GauntletTarget = TraceGauntlet(S, F);
	S.bGauntletHit = GauntletTarget.IsValid();
}

void UQLCombatComponent::AfterStep(QMove::PlayerMoveState& S, const QMove::UserCmd& Cmd, const QMove::StepOutput& Out)
{
	RefreshWeaponSettings();
	AQLPawn* Pawn = GetQLPawn();
	const bool bAuthority = Pawn->HasAuthority();
	const FQLRules Rules = QLCvars::GetRules();

	// Quake order: touch items first (the shots of this tick were decided by the movement step)
	if (S.Type == QMove::PmType::Normal && !bDead)
	{
		TouchItems(S, Cmd.Sequence);
	}
	// holdable item on +use (server)
	const bool bUsePressed = (Cmd.Buttons & QMove::Button::UseItem) && !(PreviousButtons & QMove::Button::UseItem);
	PreviousButtons = Cmd.Buttons;
	if (bAuthority && bUsePressed && HoldableItem != 0 && S.Type == QMove::PmType::Normal && !bDead)
	{
		UseHoldable(S);
	}

	for (int32 I = 0; I < Out.NumEvents; ++I)
	{
		const QMove::EventRecord& Event = Out.Events[I];
		switch (Event.Type)
		{
		case QMove::MoveEvent::FireWeapon:
			Fire(S, Cmd, static_cast<uint8>(Event.Value));
			break;
		case QMove::MoveEvent::FallMedium:
		case QMove::MoveEvent::FallFar:
			if (bAuthority && !(Rules.DmFlags & QMove::DmFlag::NoFallingDamage))
			{
				ServerDamage(nullptr, Event.Type == QMove::MoveEvent::FallFar ? 10.f : 5.f, QMove::Vec3(), 0.f, false, EQLDeathCause::Falling);
			}
			break;
		case QMove::MoveEvent::NoAmmo:
			if (AQLPlayerController* Controller = Cast<AQLPlayerController>(Pawn->GetController()); Controller && Controller->IsLocalController())
			{
				if (QLCvars::SwitchOnEmpty())
				{
					Controller->SelectBestWeapon(S);
				}
				QLFx::Sound(GetWorld(), EQLSound::NoAmmo, Pawn->GetActorLocation(), true);
			}
			break;
		default:
			break;
		}
	}

	if (bAuthority && !bDead && S.Type == QMove::PmType::Normal)
	{
		// hazards (section 22)
		if (S.WaterLevel > 0 && (S.WaterType & (QMove::Contents::Lava | QMove::Contents::Slime)) && Now() >= NextEnvironmentDamage)
		{
			NextEnvironmentDamage = Now() + EnvironmentDamageInterval;
			const bool bLava = (S.WaterType & QMove::Contents::Lava) != 0;
			ServerDamage(nullptr, (bLava ? 30.f : 10.f) * S.WaterLevel, QMove::Vec3(), 0.f, false, bLava ? EQLDeathCause::Lava : EQLDeathCause::Slime);
		}
		if (!bDead && (GetMovement()->GetTrace().PointContents(S.Origin) & QMove::Contents::Void))
		{
			ServerKill(nullptr, EQLDeathCause::Void);
		}
	}

	TickOwnProjectiles(S, Cmd.Sequence);
}

void UQLCombatComponent::ReplayStep(QMove::PlayerMoveState& S, uint32 Sequence)
{
	// the replay repeats what the prediction did in this command: item pickups, then the own knockback
	if (const TArray<FPredictedPickup>* Pickups = PredictedPickups.Find(Sequence))
	{
		for (const FPredictedPickup& Pickup : *Pickups)
		{
			QMove::ItemTarget T;
			T.OwnedWeapons = S.OwnedWeapons;
			FMemory::Memcpy(T.Ammo, S.Ammo, sizeof(T.Ammo));
			T.Powerups = S.Powerups;
			QMove::ApplyPickup(QMove::GetItemDef(static_cast<QMove::ItemId>(Pickup.Item)), T, Pickup.DroppedAmmo);
			S.OwnedWeapons = T.OwnedWeapons;
			FMemory::Memcpy(S.Ammo, T.Ammo, sizeof(S.Ammo));
			S.Powerups = T.Powerups;
		}
	}
	if (const FImpulse* Impulse = PredictedImpulses.Find(Sequence))
	{
		QMove::ApplyKnockback(S, Impulse->Dir, Impulse->Knockback, Weapons.Knockback);
	}
}

void UQLCombatComponent::ForgetPredictionsUpTo(uint32 Sequence)
{
	for (auto It = PredictedImpulses.CreateIterator(); It; ++It)
	{
		if (It.Key() <= Sequence)
		{
			It.RemoveCurrent();
		}
	}
	for (auto It = PredictedPickups.CreateIterator(); It; ++It)
	{
		if (It.Key() <= Sequence)
		{
			It.RemoveCurrent();
		}
	}
}

// -------------------------------------------------------------------------------------------------
// Items (sections 15-18)

void UQLCombatComponent::TouchItems(QMove::PlayerMoveState& S, uint32 Sequence)
{
	AQLPawn* Pawn = GetQLPawn();
	const bool bAuthority = Pawn->HasAuthority();
	const bool bLocal = Pawn->IsLocallyControlled();
	const UQLWorldSubsystem* Subsystem = GetWorld()->GetSubsystem<UQLWorldSubsystem>();
	if ((!bAuthority && !bLocal) || !Subsystem || Subsystem->GetItems().Num() == 0)
	{
		return;
	}
	const QMove::Vec3 Min = S.Origin + S.Mins();
	const QMove::Vec3 Max = S.Origin + S.Maxs();
	const TArray<TWeakObjectPtr<AQLItem>> Items = Subsystem->GetItems(); // a taken dropped item unregisters itself
	for (const TWeakObjectPtr<AQLItem>& Weak : Items)
	{
		AQLItem* Item = Weak.Get();
		if (!Item || !Item->IsTouchable() || !QMove::PlayerTouchesItem(Min, Max, Item->GetQuakeOrigin()))
		{
			continue;
		}
		const QMove::ItemDef& Def = Item->GetDef();
		QMove::ItemTarget T;
		T.Health = Health;
		T.Armor = Armor;
		T.MaxHealth = MaxHealth;
		T.OwnedWeapons = S.OwnedWeapons;
		FMemory::Memcpy(T.Ammo, S.Ammo, sizeof(T.Ammo));
		T.Powerups = S.Powerups;
		T.HoldableItem = HoldableItem;
		if (!QMove::CanPickup(Def, T))
		{
			continue;
		}
		const int32 DroppedAmmo = Item->GetDroppedAmmo();
		QMove::ApplyPickup(Def, T, DroppedAmmo);
		// weapons, ammo and powerups are part of the movement state: the owner predicts them exactly
		S.OwnedWeapons = T.OwnedWeapons;
		FMemory::Memcpy(S.Ammo, T.Ammo, sizeof(S.Ammo));
		S.Powerups = T.Powerups;
		if (bAuthority)
		{
			Health = T.Health;
			Armor = T.Armor;
			HoldableItem = T.HoldableItem;
			if (Def.Category == QMove::ItemCategory::Powerup)
			{
				// a dropped powerup keeps the time its carrier had left
				// a map's own powerup time ("count": race maps hand out haste for 999 s)
				const double Seconds = (Item->IsDropped() && DroppedAmmo > 0) ? static_cast<double>(DroppedAmmo)
					: Item->GetMapCount() > 0.f ? static_cast<double>(Item->GetMapCount())
					: (Def.Id == QMove::ItemId::Flight ? QMove::FlightDurationMs : QMove::PowerupDurationMs) / 1000.0;
				ServerAddPowerup(S, static_cast<uint32>(Def.Param), Seconds);
				if (AQLGameState* GameState = GetWorld()->GetGameState<AQLGameState>())
				{
					GameState->MulticastObituary(FString::Printf(TEXT("%s got the %s!"), *Pawn->GetDisplayName(), ANSI_TO_TCHAR(Def.Name)));
				}
			}
			if (QLCvars::LogShots())
			{
				UE_LOG(LogQL, Display, TEXT("QLNET pickup: %s took %s, now %d health, %d armor"), *Pawn->GetDisplayName(), ANSI_TO_TCHAR(Def.Name), Health, Armor);
			}
			Item->ServerTaken(Pawn);
		}
		else
		{
			Item->PredictTaken();
			PredictedPickups.FindOrAdd(Sequence).Add(FPredictedPickup{ static_cast<uint8>(Def.Id), DroppedAmmo });
		}
		if (bLocal)
		{
			// cg_autoswitch: a weapon picked up for the first time goes into the hand
			if (Def.Category == QMove::ItemCategory::Weapon && !(T.OwnedWeapons & QMove::WeaponBit(Def.Param)) && QLCvars::AutoSwitch())
			{
				if (AQLPlayerController* Controller = Cast<AQLPlayerController>(Pawn->GetController()))
				{
					Controller->Weapon(Def.Param);
				}
			}
			PickupText = ANSI_TO_TCHAR(Def.Name);
			PickupTextSeconds = FPlatformTime::Seconds();
			QLFx::PickupSound(GetWorld(), Def.Id, Pawn->GetActorLocation(), true);
		}
	}
}

void UQLCombatComponent::UseHoldable(QMove::PlayerMoveState& S)
{
	AQLPawn* Pawn = GetQLPawn();
	const uint8 Used = HoldableItem;
	HoldableItem = 0;
	if (Used == QMove::Holdable::Medkit)
	{
		// health back to the maximum + spawn bonus (125 by default)
		const FQLRules Rules = QLCvars::GetRules();
		Health = FMath::Max(Health, Rules.MaxHealth + Rules.HealthBonus);
		QLFx::Sound(GetWorld(), EQLSound::PowerupPickup, Pawn->GetActorLocation());
	}
	else if (Used == QMove::Holdable::Teleporter)
	{
		// to a random spawn point far away (telefrags whoever stands there)
		AQLGameMode* GameMode = GetWorld()->GetAuthGameMode<AQLGameMode>();
		FVector BoxCenter;
		float Yaw = 0.f;
		if (GameMode && GameMode->FindTeleportDestination(Pawn, BoxCenter, Yaw))
		{
			QLFx::Flash(GetWorld(), Pawn->GetActorLocation(), FLinearColor(0.2f, 1.f, 0.9f), 30.f, 200.f, 0.3f);
			QMove::TeleportPlayer(S, QL::ToQuake(BoxCenter) - QL::BoxCenterOffset(QMove::Box::MaxsZStanding), 0.f, Yaw);
			GetMovement()->OnServerStateChanged();
			ServerTelefragOthers();
			QLFx::Sound(GetWorld(), EQLSound::Teleport, BoxCenter);
		}
	}
}

void UQLCombatComponent::DropWeapon(const QMove::PlayerMoveState& S)
{
	// the weapon in hand drops with its ammo (section 21), not when everybody spawns with all weapons;
	// the gauntlet and the machinegun never drop (Quake III)
	const FQLRules Rules = QLCvars::GetRules();
	const int32 W = S.Weapon;
	if ((Rules.StartingWeapons & 0xFF) == 0xFF || W <= static_cast<int32>(QMove::Weapon::Machinegun) || W >= QMove::NumWeaponSlots || S.Ammo[W] == 0)
	{
		return;
	}
	const QMove::ItemId Id = QMove::WeaponItem(W);
	if (Id == QMove::ItemId::None)
	{
		return;
	}
	const FTransform Transform(QL::ToUE(S.Origin));
	AQLItem* Item = GetWorld()->SpawnActorDeferred<AQLItem>(AQLItem::StaticClass(), Transform, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!Item)
	{
		return;
	}
	const FVector Toss = FRotator(0.f, S.ViewYaw, 0.f).Vector() * 150.0 + FVector(0.0, 0.0, 200.0);
	const int32 Ammo = S.Ammo[W] < 0 ? QMove::GetItemDef(Id).Quantity : S.Ammo[W];
	Item->SetupDropped(Id, Ammo, Toss);
	Item->FinishSpawning(Transform);
	if (QLCvars::LogShots())
	{
		UE_LOG(LogQL, Display, TEXT("QLNET drop: %s dropped the %s with %d ammo"), *GetQLPawn()->GetDisplayName(), ANSI_TO_TCHAR(QMove::GetItemDef(Id).Name), Ammo);
	}
}

void UQLCombatComponent::DropPowerups(const QMove::PlayerMoveState& S)
{
	// Quake III: a dying player drops the powerups with the time left (g_dropPowerups), not in Team Deathmatch
	if (!QLCvars::DropPowerups() || QLCvars::GameType() == 3 || S.Powerups == 0)
	{
		return;
	}
	const double Clock = ServerClockSeconds();
	int32 Dropped = 0;
	for (int32 Index = 0; Index < NumPowerups; ++Index)
	{
		const uint32 Bit = 1u << Index;
		const int32 Left = FMath::CeilToInt32(PowerupEnds[Index] - Clock);
		if (!(S.Powerups & Bit) || Left < 1)
		{
			continue;
		}
		QMove::ItemId Id = QMove::ItemId::None;
		for (int32 I = 1; I < static_cast<int32>(QMove::ItemId::Count); ++I)
		{
			const QMove::ItemDef& Def = QMove::GetItemDef(static_cast<QMove::ItemId>(I));
			if (Def.Category == QMove::ItemCategory::Powerup && static_cast<uint32>(Def.Param) == Bit)
			{
				Id = Def.Id;
				break;
			}
		}
		if (Id == QMove::ItemId::None)
		{
			continue;
		}
		const FTransform Transform(QL::ToUE(S.Origin));
		AQLItem* Item = GetWorld()->SpawnActorDeferred<AQLItem>(AQLItem::StaticClass(), Transform, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (!Item)
		{
			continue;
		}
		const FVector Toss = FRotator(0.f, S.ViewYaw + 45.f * (++Dropped), 0.f).Vector() * 150.0 + FVector(0.0, 0.0, 200.0);
		Item->SetupDropped(Id, Left, Toss); // the "ammo" of a dropped powerup is its seconds left
		Item->FinishSpawning(Transform);
		if (QLCvars::LogShots())
		{
			UE_LOG(LogQL, Display, TEXT("QLNET drop: %s dropped the %s with %d s left"), *GetQLPawn()->GetDisplayName(), ANSI_TO_TCHAR(QMove::GetItemDef(Id).Name), Left);
		}
	}
}

void UQLCombatComponent::ServerTickPowerups(QMove::PlayerMoveState& S)
{
	const double Clock = ServerClockSeconds();
	bool bChanged = false;
	for (int32 I = 0; I < NumPowerups; ++I)
	{
		const uint32 Bit = 1u << I;
		if ((S.Powerups & Bit) && Clock >= PowerupEnds[I])
		{
			S.Powerups &= ~Bit;
			PowerupEnds[I] = 0.0;
			bChanged = true;
		}
	}
	if (bChanged)
	{
		GetMovement()->OnServerStateChanged();
	}
	// regeneration: once per second (section 18)
	if ((S.Powerups & QMove::Powerup::Regeneration) && Now() >= NextRegenTick)
	{
		NextRegenTick = Now() + 1.0;
		Health = QMove::RegenerationTick(Health, MaxHealth);
	}
}

// -------------------------------------------------------------------------------------------------
// Firing

void UQLCombatComponent::Fire(QMove::PlayerMoveState& S, const QMove::UserCmd& Cmd, uint8 Weapon)
{
	if (S.Type != QMove::PmType::Normal)
	{
		return;
	}
	AQLPawn* Pawn = GetQLPawn();
	const bool bAuthority = Pawn->HasAuthority();
	const bool bLocal = Pawn->IsLocallyControlled();
	QMove::Vec3 F, R, U;
	ViewVectors(S.ViewPitch, S.ViewYaw, F, R, U);
	const QMove::Vec3 Muzzle = QMove::MuzzlePoint(S, F);
	const float Quad = (S.Powerups & QMove::Powerup::Quad) ? Weapons.QuadFactor : 1.f;
	const uint32 Seed = Cmd.Sequence * 31u + static_cast<uint32>(Pawn->GetEntityId());

	bool bHitscan = true;
	switch (static_cast<QMove::Weapon>(Weapon))
	{
	case QMove::Weapon::Gauntlet:
		if (bAuthority && GauntletTarget.IsValid())
		{
			GauntletTarget->GetCombat()->ServerDamage(Pawn, Weapons.DamageGauntlet * Quad, F, Weapons.KnockGauntlet, false, EQLDeathCause::Gauntlet);
		}
		break;
	case QMove::Weapon::Machinegun:
	{
		const QMove::Vec3 Dir = QMove::MachinegunDirection(F, R, U, Weapons.SpreadMachinegun, Seed);
		const float Damage = Weapons.DamageMachinegun;
		FireHitscan(S, Weapon, Muzzle, &Dir, &Damage, 1, QMove::HitscanRange, Weapons.KnockMachinegun, 1, EQLDeathCause::Machinegun, Quad);
		break;
	}
	case QMove::Weapon::Shotgun:
	{
		QMove::Vec3 Dirs[QMove::ShotgunPellets];
		float Damages[QMove::ShotgunPellets];
		QMove::ShotgunDirections(F, R, U, Weapons.SpreadShotgun, Dirs);
		for (int32 I = 0; I < QMove::ShotgunPellets; ++I)
		{
			Damages[I] = I < QMove::ShotgunInnerPellets ? Weapons.DamageShotgun : Weapons.DamageShotgunOuter;
		}
		FireHitscan(S, Weapon, Muzzle, Dirs, Damages, QMove::ShotgunPellets, QMove::HitscanRange, Weapons.KnockShotgun, 1, EQLDeathCause::Shotgun, Quad);
		break;
	}
	case QMove::Weapon::LightningGun:
	{
		const float Damage = Weapons.DamageLightning;
		FireHitscan(S, Weapon, Muzzle, &F, &Damage, 1, Weapons.RangeLightning, Weapons.KnockLightning, 1, EQLDeathCause::Lightning, Quad);
		break;
	}
	case QMove::Weapon::Railgun:
	{
		// the portal gun: a portal where the shot meets the wall, no damage
		if (const AQLPlayerState* Holder = GetQLPawn()->GetPlayerState<AQLPlayerState>(); Holder && Holder->bPortalGun)
		{
			if (GetQLPawn()->HasAuthority())
			{
				FQLShotTraceProvider Shot(GetWorld());
				QMove::TraceResult Hit;
				Shot.Trace(Hit, Muzzle, Muzzle + F * QMove::HitscanRange, QMove::Vec3(), QMove::Vec3());
				if (!Hit.bStartSolid && Hit.Fraction < 1.f)
				{
					AQLPortal::Shoot(GetQLPawn(), QL::ToUE(Hit.EndPos), QL::ToUEDir(Hit.Normal));
				}
			}
			break;
		}
		const float Damage = Weapons.DamageRailgun;
		FireHitscan(S, Weapon, Muzzle, &F, &Damage, 1, QMove::HitscanRange, Weapons.KnockRailgun, QMove::RailgunMaxHits, EQLDeathCause::Railgun, Quad);
		break;
	}
	case QMove::Weapon::GrenadeLauncher:
	case QMove::Weapon::RocketLauncher:
	case QMove::Weapon::PlasmaGun:
		bHitscan = false;
		LaunchProjectile(S, Weapon, Muzzle, F, Cmd.Sequence);
		break;
	default:
		return;
	}

	// cg_predictLocalRailShots 0: the own rail trail only when the server's shot arrives (MulticastHitscan)
	const bool bWaitForServer = Weapon == static_cast<uint8>(QMove::Weapon::Railgun) && !QLCvars::PredictLocalRailShots();
	if (bLocal)
	{
		++TestShotsFired;
		if (!bWaitForServer)
		{
			DrawShotEffects(Weapon, Muzzle, F, R, U, Seed, true);
		}
	}
	if (bAuthority && bHitscan)
	{
		MulticastHitscan(Weapon, QL::ToUE(Muzzle), QMove::AngleToShort(S.ViewPitch), QMove::AngleToShort(S.ViewYaw), Seed);
	}
}

void UQLCombatComponent::FireHitscan(const QMove::PlayerMoveState& S, uint8 Weapon, const QMove::Vec3& Start, const QMove::Vec3* Dirs,
	const float* Damages, int32 Count, float Range, float Knock, int32 MaxHits, EQLDeathCause Cause, float Quad)
{
	AQLPawn* Pawn = GetQLPawn();
	if (!Pawn->HasAuthority())
	{
		return; // damage is decided by the server
	}

	// lag compensation: the other players where this shooter saw them (capped at sv_maxRewind)
	const double RewindTime = GetMovement()->GetShotRewindTime();
	struct FTarget { AQLPawn* Pawn; QMove::Vec3 Min; QMove::Vec3 Max; };
	TArray<FTarget, TInlineAllocator<16>> Targets;
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		if (*It == Pawn || !IsShootable(*It, Pawn))
		{
			continue;
		}
		FTarget T{ *It, QMove::Vec3(), QMove::Vec3() };
		if (!It->GetQLMovement()->GetBoxAtTime(RewindTime, T.Min, T.Max))
		{
			PlayerBox(*It, T.Min, T.Max);
		}
		Targets.Add(T);
	}

	AQLGameMode* GameMode = GetWorld()->GetAuthGameMode<AQLGameMode>();
	if (GameMode)
	{
		GameMode->OnShotFired(Pawn);
	}
	bool bAnyHit = false;
	FQLShotTraceProvider Shot(GetWorld());
	const QMove::HitShape Shape = QLCvars::GetHitShape();
	const UQLWorldSubsystem* Volumes = GetWorld()->GetSubsystem<UQLWorldSubsystem>();
	FQLMovers* Movers = Volumes ? Volumes->GetMutableMovers() : nullptr;
	for (int32 I = 0; I < Count; ++I)
	{
		const QMove::Vec3& Dir = Dirs[I];
		QMove::TraceResult Wall;
		Shot.Trace(Wall, Start, Start + Dir * Range, QMove::Vec3(), QMove::Vec3());
		const float WallDist = Range * Wall.Fraction;
		if (Wall.Fraction < 1.f && Movers)
		{
			Movers->Damage(FVector(Wall.EndPos.X, Wall.EndPos.Y, Wall.EndPos.Z), 0.0, Damages[I] * Quad); // doors that open when shot
		}

		TArray<TPair<float, AQLPawn*>, TInlineAllocator<8>> Hits;
		for (const FTarget& T : Targets)
		{
			float Dist = 0.f;
			if (QMove::RayPlayer(Start, Dir, WallDist, T.Min, T.Max, Shape, Dist))
			{
				Hits.Add(TPair<float, AQLPawn*>(Dist, T.Pawn));
			}
		}
		Hits.Sort([](const TPair<float, AQLPawn*>& A, const TPair<float, AQLPawn*>& B) { return A.Key < B.Key; });
		for (int32 H = 0; H < FMath::Min(Hits.Num(), MaxHits); ++H)
		{
			// a hit counts (accuracy, Impressive) only on a living player, not on a dead body (com_blood)
			bAnyHit |= !Hits[H].Value->GetCombat()->IsDead();
			Hits[H].Value->GetCombat()->ServerDamage(Pawn, Damages[I] * Quad, Dir, Knock, false, Cause);
		}
		if (Count == 1 && QLCvars::LogShots())
		{
			UE_LOG(LogQL, Display, TEXT("QLNET shot: player %d weapon %d rewind %.1f ms, %d hit(s)"), Pawn->GetEntityId(), Weapon,
				QL::ServerClockMs() - RewindTime, FMath::Min(Hits.Num(), MaxHits));
		}
	}
	if (GameMode)
	{
		if (bAnyHit)
		{
			GameMode->OnShotHit(Pawn);
		}
		if (Weapon == static_cast<uint8>(QMove::Weapon::Railgun))
		{
			GameMode->OnRailShot(Pawn, bAnyHit);
		}
	}
}

void UQLCombatComponent::LaunchProjectile(QMove::PlayerMoveState& S, uint8 Weapon, const QMove::Vec3& Muzzle, const QMove::Vec3& Forward, uint32 Id)
{
	AQLPawn* Pawn = GetQLPawn();
	const bool bAuthority = Pawn->HasAuthority();
	const bool bLocal = Pawn->IsLocallyControlled();
	if (!bAuthority && !bLocal)
	{
		return;
	}
	FLiveProjectile P;
	P.Sim = QMove::LaunchProjectile(Weapon, Muzzle, Forward, Weapons, Id, Pawn->GetEntityId());
	P.bPredicted = !bAuthority;
	if (bAuthority)
	{
		MulticastProjectile(Id, Weapon, QL::ToUE(P.Sim.Pos), FVector(P.Sim.Vel.X, P.Sim.Vel.Y, P.Sim.Vel.Z));
		if (AQLGameMode* GameMode = GetWorld()->GetAuthGameMode<AQLGameMode>())
		{
			GameMode->OnShotFired(Pawn);
		}
	}
	if (GetWorld()->GetNetMode() != NM_DedicatedServer)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		if (AQLProjectileVisual* Visual = GetWorld()->SpawnActor<AQLProjectileVisual>(AQLProjectileVisual::StaticClass(), FTransform(QL::ToUE(P.Sim.Pos)), Params))
		{
			Visual->Setup(Weapon);
			TintGrenade(Visual, Weapon);
			P.Visual = Visual;
		}
	}
	Projectiles.Add(P);
	// 50 ms prestep right away (Quake III), same on server and in the prediction
	if (!StepOne(Projectiles.Last(), QMove::ProjectilePrestepMs, &S, Id))
	{
		Projectiles.RemoveAt(Projectiles.Num() - 1);
	}
}

void UQLCombatComponent::TickOwnProjectiles(QMove::PlayerMoveState& S, uint32 Sequence)
{
	for (int32 I = Projectiles.Num() - 1; I >= 0; --I)
	{
		if (Projectiles[I].bRemote || Projectiles[I].Sim.Id == Sequence)
		{
			continue; // launched this tick: the prestep already moved it
		}
		if (!StepOne(Projectiles[I], QL::TickMs, &S, Sequence))
		{
			Projectiles.RemoveAt(I);
		}
	}
}

void UQLCombatComponent::AdvanceProjectilesRealtime(double Ms)
{
	// the shooter's commands stopped arriving: keep its rockets moving for everyone else
	for (int32 I = Projectiles.Num() - 1; I >= 0; --I)
	{
		if (!Projectiles[I].bRemote && !Projectiles[I].bPredicted && !StepOne(Projectiles[I], Ms, nullptr, 0))
		{
			Projectiles.RemoveAt(I);
		}
	}
}

bool UQLCombatComponent::StepOne(FLiveProjectile& P, double Ms, QMove::PlayerMoveState* OwnerState, uint32 Sequence)
{
	const UQLMovementComponent* Movement = GetMovement();
	const float Gravity = Movement ? Movement->GetSettings().Gravity : 800.f;
	FQLShotTraceProvider Shot(GetWorld());
	const QMove::Vec3 OldPos = P.Sim.Pos;
	QMove::Vec3 Normal;
	const QMove::ProjectileEvent Event = QMove::StepProjectile(P.Sim, Ms, Gravity, Shot, Weapons, &Normal);
	P.LastStepSeconds = FPlatformTime::Seconds();

	// the server checks the players along the way (the shooter itself is never hit by its own projectile)
	if (!P.bPredicted && !P.bRemote && GetOwner()->HasAuthority())
	{
		QMove::Vec3 Delta = P.Sim.Pos - OldPos;
		const float Length = QMove::Normalize(Delta);
		AQLPawn* Hit = nullptr;
		float Best = Length;
		for (TActorIterator<AQLPawn> It(GetWorld()); It && Length > 0.f; ++It)
		{
			if (*It == GetOwner() || !IsShootable(*It, GetOwner()))
			{
				continue;
			}
			QMove::Vec3 Min, Max;
			PlayerBox(*It, Min, Max);
			float Dist = 0.f;
			if (QMove::RayPlayer(OldPos, Delta, Best, Min, Max, QLCvars::GetHitShape(), Dist) && Dist <= Best)
			{
				Hit = *It;
				Best = Dist;
			}
		}
		if (Hit)
		{
			P.Sim.Pos = OldPos + Delta * Best;
			Explode(P, Hit, OwnerState, Sequence);
			return false;
		}
	}

	if (Event == QMove::ProjectileEvent::HitWorld || Event == QMove::ProjectileEvent::Expired)
	{
		if (P.bRemote)
		{
			P.bStopped = true; // wait for the server's explosion
			return true;
		}
		Explode(P, nullptr, OwnerState, Sequence);
		return false;
	}
	if (Event == QMove::ProjectileEvent::Bounced && GetWorld()->GetNetMode() != NM_DedicatedServer)
	{
		QLFx::Sound(GetWorld(), EQLSound::Bounce, QL::ToUE(P.Sim.Pos));
	}
	// the server, the shooter and every other machine fly it the same way
	if (Weapons.ProjectileTeleport != 0.f || Weapons.GrenadeJumpPads != 0.f)
	{
		ProjectileTriggers(P, OldPos, Gravity);
	}
	return true;
}

void UQLCombatComponent::ProjectileTriggers(FLiveProjectile& P, const QMove::Vec3& OldPos, float Gravity)
{
	const UQLWorldSubsystem* Volumes = GetWorld()->GetSubsystem<UQLWorldSubsystem>();
	if (!Volumes)
	{
		return;
	}
	// the stretch flown this step (a fast projectile does not jump over a thin trigger)
	const FVector A = QL::ToUE(OldPos);
	const FVector B = QL::ToUE(P.Sim.Pos);
	TArray<UQLTriggerComponent*> Touched;
	Volumes->FindTouchedTriggers(FBox(A.ComponentMin(B), A.ComponentMax(B)).ExpandBy(QL::UnitScale), Touched);	const bool bGrenade = P.Sim.Weapon == static_cast<uint8>(QMove::Weapon::GrenadeLauncher);
	const bool bEffects = GetWorld()->GetNetMode() != NM_DedicatedServer;
	for (UQLTriggerComponent* Trigger : Touched)
	{
		if (Trigger->TriggerType == EQLTriggerType::Teleporter && Weapons.ProjectileTeleport != 0.f)
		{
			// g_projectileTeleport: out at the destination, on in its direction at the same speed
			const float Speed = QMove::Length(P.Sim.Vel);
			QMove::Vec3 Facing;
			QMove::AngleVectors(Trigger->DestinationRotation.Pitch, Trigger->DestinationRotation.Yaw, &Facing, nullptr, nullptr);
			// the flight direction (UE) and the turn from one frame (into the entry) to another (out of the exit):
			// in at some angle = out at the same angle, up stays up (like the game Portal)
			const QMove::Vec3 Ahead = P.Sim.Pos + P.Sim.Vel * (100.f / FMath::Max(Speed, 1.f));
			const FVector Dir = (QL::ToUE(Ahead) - QL::ToUE(P.Sim.Pos)).GetSafeNormal();
			auto Frame = [](const FVector& Forward, const FVector& UpHint, FVector& F, FVector& U, FVector& R)
			{
				F = Forward.GetSafeNormal();
				U = (UpHint - F * FVector::DotProduct(UpHint, F)).GetSafeNormal();
				if (U.IsNearlyZero())
				{
					U = FVector::CrossProduct(F, FVector::RightVector).GetSafeNormal();
				}
				R = FVector::CrossProduct(F, U);
			};
			auto Turn = [&Frame, &Dir](const FVector& Into, const FVector& IntoUp, const FVector& OutOf, const FVector& OutUp, FVector& Out)
			{
				FVector A1, A2, A3, B1, B2, B3;
				Frame(Into, IntoUp, A1, A2, A3);
				Frame(OutOf, OutUp, B1, B2, B3);
				const FVector Turned = B1 * FVector::DotProduct(Dir, A1) + B2 * FVector::DotProduct(Dir, A2) + B3 * FVector::DotProduct(Dir, A3);
				if (FVector::DotProduct(Turned, B1) > 0.05)
				{
					Out = Turned.GetSafeNormal();
				}
			};
			if (Trigger->bPortal)
			{
				// a portal: from this portal to the other (g_portalKeepAngle 0: straight out along the other's normal)
				FVector Out = Trigger->ExitDir;
				if (Weapons.PortalKeepAngle != 0.f)
				{
					Turn(-Trigger->EntryNormal, Trigger->EntryUp, Trigger->ExitDir, Trigger->ExitUp, Out);
				}
				Facing = QL::ToQuake(Trigger->Target + Out * 100.0) - QL::ToQuake(Trigger->Target);
				QMove::Normalize(Facing);
			}
			else if (Weapons.TeleportKeepAngle != 0.f && !Dir.IsNearlyZero())
			{
				// g_teleportKeepAngle: a map teleporter turns the flight the same way - the side of its box the
				// projectile flew into becomes the destination's direction, so a shot in at 30 degrees to the left and
				// 10 up leaves 30 to the left and 10 up (in through the top or bottom: its own direction across, up / down kept)
				const FBox Box = Trigger->GetTouchBox();
				const FVector From = QL::ToUE(OldPos);
				int32 EntryAxis = -1;
				double Latest = -1.0e30;
				for (int32 Axis = 0; Axis < 3; ++Axis)
				{
					if (FMath::Abs(Dir[Axis]) > 1.0e-4)
					{
						const double T = ((Dir[Axis] > 0.0 ? Box.Min[Axis] : Box.Max[Axis]) - From[Axis]) / Dir[Axis];
						if (T > Latest)
						{
							Latest = T;
							EntryAxis = Axis;
						}
					}
				}
				FVector Into(Dir.X, Dir.Y, 0.0); // the side faces: straight into that face, level
				if (EntryAxis == 0 || EntryAxis == 1)
				{
					Into = FVector::ZeroVector;
					Into[EntryAxis] = Dir[EntryAxis] > 0.0 ? 1.0 : -1.0;
				}
				const FVector OutOf = QL::ToUEDir(Facing);
				FVector Out = OutOf;
				if (!Into.IsNearlyZero())
				{
					Turn(Into, FVector::UpVector, OutOf, FVector::UpVector, Out);
				}
				Facing = QL::ToQuake(Trigger->Target + Out * 100.0) - QL::ToQuake(Trigger->Target);
				QMove::Normalize(Facing);
			}
			const QMove::Vec3 In = P.Sim.Vel * (1.f / FMath::Max(Speed, 1.f));
			UE_LOG(LogQL, Display, TEXT("QLPROJTELE %s: in (%.3f %.3f %.3f) out (%.3f %.3f %.3f)"), Trigger->bPortal ? TEXT("portal") : TEXT("teleporter"),
				In.X, In.Y, In.Z, Facing.X, Facing.Y, Facing.Z);
			P.Sim.Pos = QL::ToQuake(Trigger->Target);
			P.Sim.Pos.Z += 1.f;
			P.Sim.Vel = Facing * Speed;
			P.Sim.bResting = false;
			if (bEffects)
			{
				QLFx::Sound(GetWorld(), EQLSound::Teleport, QL::ToUE(P.Sim.Pos));
			}
			return;
		}
		if (bGrenade && Trigger->TriggerType == EQLTriggerType::JumpPad && Weapons.GrenadeJumpPads != 0.f)
		{
			// g_grenadeJumpPads: thrown to the pad's target like a player (the velocity replaced every step on the pad)
			const bool bLaunch = P.Sim.Vel.Z < 1.f;
			P.Sim.Vel = QMove::JumpPadLaunchVelocity(QL::ToQuake(Trigger->GetTouchBox().GetCenter()), QL::ToQuake(Trigger->Target), Gravity);
			P.Sim.bResting = false;
			if (bLaunch && bEffects)
			{
				QLFx::Sound(GetWorld(), EQLSound::JumpPad, B);
			}
		}
	}
}

void UQLCombatComponent::Explode(FLiveProjectile& P, AQLPawn* DirectHit, QMove::PlayerMoveState* OwnerState, uint32 Sequence)
{
	float Direct = 0.f, Splash = 0.f, Radius = 0.f, Knock = 0.f, KnockSelf = 0.f;
	QMove::ProjectileValues(P.Sim.Weapon, Weapons, Direct, Splash, Radius, Knock, KnockSelf);
	const QMove::Vec3 Point = DirectHit ? P.Sim.Pos : QMove::ExplosionPoint(P.Sim, Weapons);
	const float Quad = (OwnerState && (OwnerState->Powerups & QMove::Powerup::Quad)) ? Weapons.QuadFactor : 1.f;
	const float SplashKnock = QMove::SplashKnockbackBase(P.Sim.Weapon, Weapons);
	AQLPawn* Pawn = GetQLPawn();

	if (!P.bPredicted && !P.bRemote && Pawn->HasAuthority())
	{
		AQLGameMode* GameMode = GetWorld()->GetAuthGameMode<AQLGameMode>();
		const bool bDirectAlive = DirectHit && !DirectHit->GetCombat()->IsDead(); // before the hit (it may kill)
		if (DirectHit)
		{
			// a rocket or grenade straight into a player in the air: "Midair"
			const bool bAirborne = !DirectHit->GetQLMovement()->GetMoveState().OnGround() && !DirectHit->GetCombat()->IsDead();
			DirectHit->GetCombat()->ServerDamage(Pawn, Direct * Quad, QMove::Normalized(P.Sim.Vel), Knock, false, DirectCause(P.Sim.Weapon));
			if (GameMode && bAirborne && (P.Sim.Weapon == static_cast<uint8>(QMove::Weapon::RocketLauncher)
				|| P.Sim.Weapon == static_cast<uint8>(QMove::Weapon::GrenadeLauncher)))
			{
				GameMode->OnMidair(Pawn);
			}
		}
		const int32 SplashHits = RadiusDamage(Point, Splash * Quad, SplashKnock * Quad, Radius, Knock, KnockSelf, DirectHit, SplashCause(P.Sim.Weapon), Quad);
		if (GameMode && (bDirectAlive || SplashHits > 0))
		{
			GameMode->OnShotHit(Pawn);
		}
		MulticastExplode(P.Sim.Id, P.Sim.Weapon, QL::ToUE(Point));
	}
	else if (P.bPredicted && OwnerState)
	{
		PredictSelfSplash(*OwnerState, Point, SplashKnock * Quad, Radius, KnockSelf, Quad, Sequence);
	}

	if (P.Visual.IsValid())
	{
		P.Visual->Destroy();
	}
	if (GetWorld()->GetNetMode() != NM_DedicatedServer && (Pawn->IsLocallyControlled() || Pawn->HasAuthority()))
	{
		QLFx::Explosion(GetWorld(), QL::ToUE(Point), FMath::Max(Radius, 30.f), P.Sim.Weapon);
	}
}

int32 UQLCombatComponent::RadiusDamage(const QMove::Vec3& Point, float Splash, float SplashKnock, float Radius, float Knock, float KnockSelf, AQLPawn* Ignore,
	EQLDeathCause Cause, float Quad)
{
	AQLPawn* Pawn = GetQLPawn();
	int32 Others = 0;
	FQLShotTraceProvider Shot(GetWorld());
	const UQLWorldSubsystem* Volumes = GetWorld()->GetSubsystem<UQLWorldSubsystem>();
	if (FQLMovers* Movers = Volumes && Pawn && Pawn->HasAuthority() ? Volumes->GetMutableMovers() : nullptr)
	{
		Movers->Damage(FVector(Point.X, Point.Y, Point.Z), Radius, Splash); // doors that open when shot
	}
	TArray<AQLPawn*, TInlineAllocator<16>> Victims;
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		if (*It != Ignore && IsShootable(*It, Pawn))
		{
			Victims.Add(*It);
		}
	}
	for (AQLPawn* Target : Victims)
	{
		const QMove::PlayerMoveState& S = Target->GetQLMovement()->GetMoveState();
		const float Dist = QMove::DistanceToBox(Point, S.Origin + S.Mins(), S.Origin + S.Maxs());
		const float Points = QMove::SplashPoints(Splash, Radius, Dist);
		// the push falls off like the damage, from its own value (Quake Live keeps Quake III's rocket push)
		const float KnockPoints = QMove::SplashPoints(SplashKnock, Radius, Dist);
		if (Points <= 0.f && KnockPoints <= 0.f)
		{
			continue;
		}
		// never through walls: the center or one of four corners must be visible
		const QMove::Vec3 Center = S.Origin + (S.Mins() + S.Maxs()) * 0.5f;
		bool bVisible = Shot.Visible(Point, Center);
		for (int32 C = 0; C < 4 && !bVisible; ++C)
		{
			bVisible = Shot.Visible(Point, Center + QMove::Vec3((C & 1) ? 15.f : -15.f, (C & 2) ? 15.f : -15.f, 0.f));
		}
		if (!bVisible)
		{
			continue;
		}
		const bool bSelf = Target == Pawn;
		const bool bAlive = !Target->GetCombat()->IsDead(); // dead bodies (com_blood) never count as hits
		const QMove::Vec3 Dir = QMove::SplashKnockbackDir(S.Origin, Point, bSelf ? Weapons.KnockbackZSelf : Weapons.KnockbackZ);
		Target->GetCombat()->ServerDamage(Pawn, Points, Dir, bSelf ? KnockSelf : Knock, true, Cause, KnockPoints);
		Others += (Target != Pawn && bAlive) ? 1 : 0;
	}
	return Others;
}

void UQLCombatComponent::PredictSelfSplash(QMove::PlayerMoveState& S, const QMove::Vec3& Point, float SplashKnock, float Radius, float KnockSelf, float Quad, uint32 Sequence)
{
	if (S.Type != QMove::PmType::Normal)
	{
		return;
	}
	const float Dist = QMove::DistanceToBox(Point, S.Origin + S.Mins(), S.Origin + S.Maxs());
	const float Points = QMove::SplashPoints(SplashKnock, Radius, Dist);
	if (Points <= 0.f)
	{
		return;
	}
	FQLShotTraceProvider Shot(GetWorld());
	const QMove::Vec3 Center = S.Origin + (S.Mins() + S.Maxs()) * 0.5f;
	bool bVisible = Shot.Visible(Point, Center);
	for (int32 C = 0; C < 4 && !bVisible; ++C)
	{
		bVisible = Shot.Visible(Point, Center + QMove::Vec3((C & 1) ? 15.f : -15.f, (C & 2) ? 15.f : -15.f, 0.f));
	}
	if (!bVisible)
	{
		return;
	}
	// the same knockback the server will apply to us in this command (rocket jumps feel instant)
	const QMove::Vec3 Dir = QMove::SplashKnockbackDir(S.Origin, Point, Weapons.KnockbackZSelf);
	const float Knockback = QMove::KnockbackFromDamage(Points, KnockSelf, Weapons.MaxKnockback);
	QMove::ApplyKnockback(S, Dir, Knockback, Weapons.Knockback);
	PredictedImpulses.Add(Sequence, FImpulse{ Dir, Knockback });
}

// -------------------------------------------------------------------------------------------------
// Damage, death

void UQLCombatComponent::ServerDamage(AQLPawn* Attacker, float Damage, const QMove::Vec3& Dir, float KnockFactor, bool bSplash, EQLDeathCause Cause, float KnockDamage)
{
	AQLPawn* Pawn = GetQLPawn();
	UQLMovementComponent* Movement = GetMovement();
	if (Pawn->HasAuthority() && bDead && !bGibbed && Movement && QLCvars::ComBlood() && Damage > 0.f)
	{
		// a dead body (com_blood 1): it bursts once its health is below -40 (Quake III's gib health)
		Health -= FMath::Max(1, FMath::RoundToInt32(Damage));
		if (Health <= GibHealth)
		{
			bGibbed = true;
			const QMove::PlayerMoveState& Body = Movement->GetMoveState();
			MulticastDeath(true, QL::ToUE(Body.Origin), QL::ToUE(Body.Velocity), 0, FVector::UpVector);
		}
		return;
	}
	if (!Pawn->HasAuthority() || bDead || !Movement)
	{
		return;
	}
	QMove::PlayerMoveState& S = Movement->GetMutableMoveState();
	if (S.Type != QMove::PmType::Normal)
	{
		return;
	}
	RefreshWeaponSettings();
	const AQLGameState* RaceState = GetWorld()->GetGameState<AQLGameState>();
	if (RaceState && RaceState->IsRace())
	{
		if (Attacker != Pawn)
		{
			return; // race: other players' shots do nothing
		}
		// the own rocket / plasma jump: the push only
		const float SelfKnock = KnockFactor > 0.f ? QMove::KnockbackFromDamage(KnockDamage >= 0.f ? KnockDamage : Damage, KnockFactor, Weapons.MaxKnockback) : 0.f;
		if (SelfKnock > 0.f && QMove::Length(Dir) > 0.f)
		{
			QMove::ApplyKnockback(S, Dir, SelfKnock, Weapons.Knockback);
			Movement->OnServerStateChanged();
		}
		return;
	}

	// knockback first: it is applied even if the damage is blocked later (section 11, 20)
	const float Knockback = KnockFactor > 0.f ? QMove::KnockbackFromDamage(KnockDamage >= 0.f ? KnockDamage : Damage, KnockFactor, Weapons.MaxKnockback) : 0.f;
	if (Knockback > 0.f && QMove::Length(Dir) > 0.f)
	{
		QMove::ApplyKnockback(S, Dir, Knockback, Weapons.Knockback);
		Movement->OnServerStateChanged();
	}

	const FQLRules Rules = QLCvars::GetRules();
	QMove::DamageRequest Request;
	Request.Damage = Damage;
	// g_railLowHealthDamage (Quake Live as the user knows it): the rail does 100 to a target with 100 health or less;
	// only the hit, the knockback above stays that of g_damage_rg
	if (const float RailLow = QLCvars::RailLowHealthDamage(); Cause == EQLDeathCause::Railgun && RailLow > 0.f && static_cast<float>(Health) <= RailLow)
	{
		Request.Damage = FMath::Max(Damage, RailLow);
	}
	Request.bSelf = Attacker == Pawn;
	Request.bTeammate = Pawn->IsTeammate(Attacker);
	Request.bFriendlyFire = Rules.bFriendlyFire;
	Request.bSplash = bSplash;
	// the battle suit blocks falling, lava and slime damage like splash (section 18)
	Request.bFalling = Cause == EQLDeathCause::Falling || Cause == EQLDeathCause::Lava || Cause == EQLDeathCause::Slime;
	Request.bBattleSuit = (S.Powerups & QMove::Powerup::BattleSuit) != 0;
	Request.DmFlags = Rules.DmFlags;
	Request.Health = Health;
	Request.Armor = Armor;
	const QMove::DamageResult Result = QMove::ComputeDamage(Request);
	if (Result.bBlocked)
	{
		return;
	}

	const int32 HealthBefore = Health;
	const int32 ArmorBefore = Armor;
	Armor -= Result.ArmorLoss;
	Health -= Result.HealthLoss;
	const int32 Total = Result.ArmorLoss + Result.HealthLoss;
	if (AQLGameMode* GameMode = GetWorld()->GetAuthGameMode<AQLGameMode>())
	{
		// the score points count only what the target had left (no overkill)
		GameMode->OnDamage(Pawn, Attacker, Total, FMath::Min(Total, FMath::Max(0, HealthBefore) + FMath::Max(0, ArmorBefore)));
	}

	if (Attacker && Attacker != Pawn)
	{
		LastAttacker = Attacker;
		LastAttackTime = Now();
		UQLCombatComponent* AttackerCombat = Attacker->GetCombat();
		// vampiric damage (section 19): living attackers, not from teammates, the world or telefrags
		if (Rules.Vampiric > 0.f && AttackerCombat && !AttackerCombat->IsDead() && Cause != EQLDeathCause::Telefrag)
		{
			const int32 Before = AttackerCombat->Health;
			AttackerCombat->Heal(Rules.Vampiric * static_cast<float>(QMove::EffectiveDamage(Result, HealthBefore)));
			if (AQLGameMode* GameMode = GetWorld()->GetAuthGameMode<AQLGameMode>())
			{
				GameMode->OnLeech(Attacker, AttackerCombat->Health - Before);
			}
		}
		if (AttackerCombat)
		{
			AttackerCombat->ClientHitConfirm(Total, Pawn->GetActorLocation(), static_cast<uint8>(Cause));
		}
	}
	const uint8 Kind = !Attacker ? 3 : (Attacker == Pawn ? 1 : (Pawn->IsTeammate(Attacker) ? 2 : 0));
	ClientDamaged(FVector(Dir.X, Dir.Y, Dir.Z).GetSafeNormal(), Total, Kind, Attacker && Attacker != Pawn ? Attacker->GetPlayerState() : nullptr);
	if (Now() - LastPainSound > 0.35 && Health > 0)
	{
		LastPainSound = Now();
		const float Fraction = static_cast<float>(Health) / static_cast<float>(FMath::Max(MaxHealth, 1));
		MulticastPain(Fraction > 0.75f ? 0 : (Fraction > 0.5f ? 1 : (Fraction > 0.25f ? 2 : 3)));
	}
	if (QLCvars::LogShots())
	{
		UE_LOG(LogQL, Display, TEXT("QLNET damage: %s took %d health + %d armor (%s %d) from %s, now %d health, %d armor"), *Pawn->GetDisplayName(),
			Result.HealthLoss, Result.ArmorLoss, bSplash ? TEXT("splash") : TEXT("direct"), FMath::RoundToInt(Damage),
			Attacker ? *Attacker->GetDisplayName() : TEXT("the world"), Health, Armor);
	}

	if (Health <= 0)
	{
		LastHitDir = QL::ToUEDir(Dir).GetSafeNormal();
		Die(Attacker, Cause, Health <= GibHealth);
	}
}

void UQLCombatComponent::Heal(float Amount)
{
	VampiricRemainder += Amount;
	const int32 Whole = FMath::FloorToInt32(VampiricRemainder);
	VampiricRemainder -= Whole;
	Health = FMath::Min(Health + Whole, FMath::Max(Health, 2 * MaxHealth));
}

void UQLCombatComponent::ServerSlap(int32 Amount)
{
	if (bDead || !GetOwner()->HasAuthority() || Amount <= 0)
	{
		return;
	}
	const int32 FromArmor = FMath::Min(Armor, Amount);
	Armor -= FromArmor;
	Health = FMath::Max(1, Health - (Amount - FromArmor));
	MulticastPain(3);
	if (AQLGameMode* GameMode = GetWorld()->GetAuthGameMode<AQLGameMode>())
	{
		GameMode->OnDamage(GetQLPawn(), nullptr, Amount);
	}
}

void UQLCombatComponent::ServerKill(AQLPawn* Attacker, EQLDeathCause Cause)
{
	if (bDead || !GetOwner()->HasAuthority())
	{
		return;
	}
	const bool bGib = Cause == EQLDeathCause::Telefrag || Cause == EQLDeathCause::Suicide;
	Health = bGib ? -999 : FMath::Min(Health, 0);
	Die(Attacker, Cause, bGib);
}

void UQLCombatComponent::Die(AQLPawn* Attacker, EQLDeathCause Cause, bool bGib)
{
	AQLPawn* Pawn = GetQLPawn();
	UQLMovementComponent* Movement = GetMovement();
	bDead = true;
	bGibbed = bGib;
	DeathTime = Now();
	DeathRealSeconds = FPlatformTime::Seconds();

	// a hazard death right after an enemy hit counts for that enemy (section 6)
	const bool bHazard = Cause == EQLDeathCause::Falling || Cause == EQLDeathCause::Lava || Cause == EQLDeathCause::Slime || Cause == EQLDeathCause::Void;
	if ((!Attacker || Attacker == Pawn) && bHazard && LastAttacker.IsValid() && Now() - LastAttackTime <= HazardCreditSeconds)
	{
		Attacker = LastAttacker.Get();
	}
	Killer = Attacker;

	QMove::PlayerMoveState& S = Movement->GetMutableMoveState();
	DropWeapon(S);
	DropPowerups(S);
	S.Type = QMove::PmType::Dead;
	S.Powerups = 0;
	HoldableItem = 0;
	for (double& End : PowerupEnds)
	{
		End = 0.0;
	}
	Movement->OnServerStateChanged();

	if (AQLGameMode* GameMode = GetWorld()->GetAuthGameMode<AQLGameMode>())
	{
		GameMode->OnPlayerKilled(Pawn, Attacker, Cause);
	}
	if (Attacker && Attacker != Pawn && !Pawn->IsTeammate(Attacker))
	{
		if (UQLCombatComponent* AttackerCombat = Attacker->GetCombat())
		{
			const APlayerState* AttackerState = Attacker->GetPlayerState();
			AttackerCombat->ClientFragConfirm(Pawn->GetDisplayName(), Pawn->GetActorLocation(), AttackerState ? FMath::RoundToInt32(AttackerState->GetScore()) : 0);
		}
	}
	MulticastDeath(bGib, QL::ToUE(S.Origin), QL::ToUE(S.Velocity), static_cast<uint8>(Cause), LastHitDir);
	LastHitDir = FVector::ZeroVector;
	ClientDied(Attacker);
}

void UQLCombatComponent::ServerGive(uint32 WeaponBits, uint32 PowerupBit)
{
	QMove::PlayerMoveState& S = GetMovement()->GetMutableMoveState();
	S.OwnedWeapons |= WeaponBits;
	for (int32 W = 1; W < QMove::NumWeaponSlots; ++W)
	{
		if (WeaponBits & QMove::WeaponBit(W))
		{
			S.Ammo[W] = W == 1 ? -1 : 200;
		}
	}
	if (PowerupBit)
	{
		ServerAddPowerup(S, PowerupBit, (PowerupBit == QMove::Powerup::Flight ? QMove::FlightDurationMs : QMove::PowerupDurationMs) / 1000.0);
	}
	GetMovement()->OnServerStateChanged();
}

void UQLCombatComponent::ServerGiveItems(const TArray<FQLMapGive>& Items)
{
	if (bDead || Items.Num() == 0)
	{
		return;
	}
	QMove::PlayerMoveState& S = GetMovement()->GetMutableMoveState();
	bool bGiven = false;
	for (const FQLMapGive& Give : Items)
	{
		const QMove::ItemDef& Def = QMove::GetItemDef(static_cast<QMove::ItemId>(Give.Item));
		if (Def.Category == QMove::ItemCategory::None || !AQLItem::CategoryEnabled(Def.Category))
		{
			continue;
		}
		QMove::ItemTarget T;
		T.Health = Health;
		T.Armor = Armor;
		T.MaxHealth = MaxHealth;
		T.OwnedWeapons = S.OwnedWeapons;
		FMemory::Memcpy(T.Ammo, S.Ammo, sizeof(T.Ammo));
		T.Powerups = S.Powerups;
		T.HoldableItem = HoldableItem;
		if (!QMove::CanPickup(Def, T))
		{
			continue;
		}
		QMove::ApplyPickup(Def, T);
		S.OwnedWeapons = T.OwnedWeapons;
		FMemory::Memcpy(S.Ammo, T.Ammo, sizeof(S.Ammo));
		S.Powerups = T.Powerups;
		Health = T.Health;
		Armor = T.Armor;
		HoldableItem = T.HoldableItem;
		if (Def.Category == QMove::ItemCategory::Powerup)
		{
			ServerAddPowerup(S, static_cast<uint32>(Def.Param), Give.Count > 0.f ? static_cast<double>(Give.Count)
				: (Def.Id == QMove::ItemId::Flight ? QMove::FlightDurationMs : QMove::PowerupDurationMs) / 1000.0);
		}
		bGiven = true;
	}
	if (bGiven)
	{
		GetMovement()->OnServerStateChanged();
	}
}

void UQLCombatComponent::ServerRemovePowerups()
{
	QMove::PlayerMoveState& S = GetMovement()->GetMutableMoveState();
	if (S.Powerups == 0)
	{
		return;
	}
	S.Powerups = 0;
	for (double& End : PowerupEnds)
	{
		End = 0.0;
	}
	GetMovement()->OnServerStateChanged();
}

void UQLCombatComponent::TestExplosionAt(const QMove::Vec3& Point, uint8 Weapon)
{
	float Direct = 0.f, Splash = 0.f, Radius = 0.f, Knock = 0.f, KnockSelf = 0.f;
	QMove::ProjectileValues(Weapon, Weapons, Direct, Splash, Radius, Knock, KnockSelf);
	RadiusDamage(Point, Splash, QMove::SplashKnockbackBase(Weapon, Weapons), Radius, Knock, KnockSelf, nullptr, SplashCause(Weapon), 1.f);
}

void UQLCombatComponent::ServerTelefragOthers()
{
	AQLPawn* Pawn = GetQLPawn();
	QMove::Vec3 Min, Max;
	PlayerBox(Pawn, Min, Max);
	TArray<AQLPawn*, TInlineAllocator<4>> Victims;
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		if (*It == Pawn || !IsSolidPlayer(*It) || IsRaceGhost(*It, Pawn))
		{
			continue;
		}
		QMove::Vec3 OMin, OMax;
		PlayerBox(*It, OMin, OMax);
		if (Min.X < OMax.X && Max.X > OMin.X && Min.Y < OMax.Y && Max.Y > OMin.Y && Min.Z < OMax.Z && Max.Z > OMin.Z)
		{
			Victims.Add(*It);
		}
	}
	for (AQLPawn* Victim : Victims)
	{
		Victim->GetCombat()->ServerKill(Pawn, EQLDeathCause::Telefrag);
	}
}

void UQLCombatComponent::ServerTickRules()
{
	AQLPawn* Pawn = GetQLPawn();
	if (bDead)
	{
		// respawn: attack after 1.7 s, or forced after 20 s (section 21)
		const double Dead = Now() - DeathTime;
		const bool bWantsRespawn = Pawn->IsDummy() || (GetMovement()->GetLastButtons() & (QMove::Button::Attack | QMove::Button::UseItem)) != 0;
		const double ForcedRespawn = QLCvars::GetRules().ForceRespawnSeconds;
		if ((Dead >= RespawnDelay && bWantsRespawn) || (ForcedRespawn > 0.0 && Dead >= FMath::Max(ForcedRespawn, RespawnDelay)))
		{
			if (AQLGameMode* GameMode = GetWorld()->GetAuthGameMode<AQLGameMode>())
			{
				GameMode->RespawnPlayer(Pawn);
			}
		}
		return;
	}
	QMove::PlayerMoveState& S = GetMovement()->GetMutableMoveState();
	ServerTickPowerups(S);
	// health and armor above the maximum tick down 1 per second (health not while regenerating)
	if (Now() >= NextTickDown)
	{
		NextTickDown = Now() + 1.0;
		if (Health > MaxHealth && !(S.Powerups & QMove::Powerup::Regeneration)) { --Health; }
		if (Armor > MaxHealth) { --Armor; }
	}
}

// -------------------------------------------------------------------------------------------------
// Effects (local only)

void UQLCombatComponent::DrawShotEffects(uint8 Weapon, const QMove::Vec3& Start, const QMove::Vec3& Forward, const QMove::Vec3& Right,
	const QMove::Vec3& Up, uint32 Seed, bool bOwnShot)
{
	UWorld* World = GetWorld();
	if (!World || World->GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	const FLinearColor Color = QLFx::WeaponColor(Weapon);
	const FVector StartUE = QL::ToUE(Start);
	const QLSound::FEmitterScope ShotEmitter(GetOwner()); // the shot's sound moves with the shooter
	if (Weapon == static_cast<uint8>(QMove::Weapon::LightningGun))
	{
		// the lightning gun fires every 50 ms: its sound only at the start of a burst (Quake III / Live), the
		// hum while it fires is the pawn's firing loop
		const double NowSeconds = FPlatformTime::Seconds();
		if (NowSeconds - LastLightningShot > 0.25)
		{
			QLFx::Sound(World, FireSound(Weapon), StartUE, bOwnShot);
		}
		LastLightningShot = NowSeconds;
	}
	else
	{
		QLFx::Sound(World, FireSound(Weapon), StartUE, bOwnShot);
	}

	// with the Quake files: Quake Live flashes, beams and impacts; otherwise the placeholders
	const bool bQuake = QLQuakeFx::Available();
	AQLPawn* Pawn = GetQLPawn();
	if (Pawn)
	{
		Pawn->OnWeaponFired();
	}
	// where the shot visibly leaves the gun: the view model's muzzle for the own shots, the player model's
	// for the others
	FVector MuzzleUE = StartUE + QL::ToUEDir(Forward) * 14.0 * QL::UnitScale;
	FVector ModelForward;
	const bool bViewMuzzle = bQuake && bOwnShot && Pawn && Pawn->GetMuzzleLocation(MuzzleUE);
	if (bQuake && !bOwnShot && Pawn)
	{
		Pawn->GetModelMuzzle(MuzzleUE, ModelForward);
	}
	if (bViewMuzzle)
	{
		if (QLCvars::MuzzleFlash())
		{
			if (Pawn->IsThirdPerson())
			{
				QLQuakeFx::MuzzleFlash(World, Weapon, MuzzleUE, QL::ToUEDir(Forward)); // on the own model's gun
			}
			else
			{
				Pawn->ShowMuzzleFlash(Weapon);
			}
		}
	}
	else if (bQuake)
	{
		if (!bOwnShot)
		{
			QLQuakeFx::MuzzleFlash(World, Weapon, MuzzleUE, QL::ToUEDir(Forward));
		}
	}
	else if (Weapon != static_cast<uint8>(QMove::Weapon::LightningGun))
	{
		QLFx::Flash(World, StartUE + QL::ToUEDir(Forward) * 8.0 * QL::UnitScale, Color, 3.f, 150.f, 0.05f);
	}

	FQLShotTraceProvider Shot(World);
	float CorpseDamage = 0.f; // a hitscan shot also hits the dead bodies lying around (AQLCorpse)
	bool bHitPlayer = false; // the last EndOf ended on a player
	const AActor* HitPawn = nullptr; // and on which one (null: a dead body)
	// Quake III: the hit effects on the player this machine looks through are not drawn in its own view (they
	// sat right in front of the victim's eyes); cg_ownHitEffects 1 shows them anyway
	const APlayerController* Viewer = World->GetFirstPlayerController();
	auto OnViewer = [&]() { return bHitPlayer && HitPawn && Viewer && Viewer->GetViewTarget() == HitPawn && !QLCvars::OwnHitEffects(); };
	FVector HitNormal = FVector::ZeroVector; // and the wall's normal if it ended on a wall
	auto EndOf = [&](const QMove::Vec3& Dir, float Range, bool bStopAtPlayers, bool& bHit)
	{
		QMove::TraceResult Wall;
		Shot.Trace(Wall, Start, Start + Dir * Range, QMove::Vec3(), QMove::Vec3());
		float Dist = Range * Wall.Fraction;
		bHit = Wall.Fraction < 1.f;
		bHitPlayer = false;
		HitPawn = nullptr;
		HitNormal = QL::ToUEDir(Wall.Normal);
		if (bStopAtPlayers)
		{
			for (TActorIterator<AQLPawn> It(World); It; ++It)
			{
				if (*It == GetOwner() || !IsShootable(*It, GetOwner()))
				{
					continue;
				}
				QMove::Vec3 Min, Max;
				PlayerBox(*It, Min, Max);
				float D = 0.f;
				if (QMove::RayPlayer(Start, Dir, Dist, Min, Max, QLCvars::GetHitShape(), D))
				{
					Dist = D;
					bHit = true;
					bHitPlayer = true;
					HitPawn = *It;
				}
			}
		}
		if (CorpseDamage > 0.f)
		{
			const float BodyDist = AQLCorpse::Hitscan(World, FVector(Start.X, Start.Y, Start.Z), FVector(Dir.X, Dir.Y, Dir.Z), Dist, CorpseDamage);
			if (BodyDist >= 0.f && bStopAtPlayers)
			{
				Dist = BodyDist; // the shot ends in the body (the rail goes on)
				bHit = true;
				bHitPlayer = true;
				HitPawn = nullptr;
			}
		}
		return Start + Dir * Dist;
	};

	bool bHit = false;
	switch (static_cast<QMove::Weapon>(Weapon))
	{
	case QMove::Weapon::Machinegun:
	{
		// cg_brassTime: a shell flies out to the right
		QLQuakeFx::Brass(World, MuzzleUE - QL::ToUEDir(Forward) * (10.0 * QL::UnitScale) + QL::ToUEDir(Right) * (4.0 * QL::UnitScale),
			QL::ToUEDir(Right) * FMath::FRandRange(60.0, 120.0) + QL::ToUEDir(Up) * FMath::FRandRange(80.0, 140.0) + QL::ToUEDir(Forward) * FMath::FRandRange(-20.0, 20.0));
		CorpseDamage = Weapons.DamageMachinegun;
		const QMove::Vec3 End = EndOf(QMove::MachinegunDirection(Forward, Right, Up, Weapons.SpreadMachinegun, Seed), QMove::HitscanRange, true, bHit);
		if (!bQuake)
		{
			QLFx::Beam(World, StartUE, QL::ToUE(End), Color, 0.35f, 0.04f);
			QLFx::Flash(World, QL::ToUE(End), Color, 1.5f, 40.f, 0.08f);
		}
		else if (bHit && OnViewer())
		{
			// hit me: nothing in my own view
		}
		else if (bHit)
		{
			QLQuakeFx::BulletImpact(World, QL::ToUE(End), bHitPlayer ? FVector::ZeroVector : HitNormal);
			// cg_impactSparks: on players and walls
			QLQuakeFx::HitSparks(World, QL::ToUE(End));
			if (bHitPlayer)
			{
				QLQuakeFx::Blood(World, QL::ToUE(End));
			}
			else
			{
				QLSound::PlayRandom(World, TEXT("sound/weapons/machinegun/ric%d.ogg"), 1, 3, QL::ToUE(End), false);
				QLQuakeFx::ImpactMark(World, Weapon, QL::ToUE(End), HitNormal, Color);
			}
		}
		break;
	}
	case QMove::Weapon::Shotgun:
	{
		// cg_brassTime: two shells; cg_smoke_SG: a puff of smoke at the muzzle
		for (int32 Shell = 0; Shell < 2; ++Shell)
		{
			QLQuakeFx::Brass(World, MuzzleUE - QL::ToUEDir(Forward) * (12.0 * QL::UnitScale) + QL::ToUEDir(Right) * (4.0 * QL::UnitScale),
				QL::ToUEDir(Right) * FMath::FRandRange(40.0, 100.0) + QL::ToUEDir(Up) * FMath::FRandRange(100.0, 160.0) - QL::ToUEDir(Forward) * FMath::FRandRange(0.0, 40.0));
		}
		if (QLCvars::SmokeSG())
		{
			QLQuakeFx::Puff(World, MuzzleUE + QL::ToUEDir(Forward) * (8.0 * QL::UnitScale), TEXT("shotgunSmokePuff"), 8.f, 24.f, 0.8f,
				QL::ToUEDir(Forward) * 20.0 + FVector(0.0, 0.0, 16.0), 0.5f);
		}
		QMove::Vec3 Dirs[QMove::ShotgunPellets];
		QMove::ShotgunDirections(Forward, Right, Up, Weapons.SpreadShotgun, Dirs);
		bool bBled = false;
		// cg_trueShotgun 0: the marks scatter at random like Quake III's (the hits are the server's pattern either way)
		if (!QLCvars::TrueShotgun())
		{
			for (QMove::Vec3& Dir : Dirs)
			{
				const float SpreadU = Weapons.SpreadShotgun * 16.f;
				Dir = QMove::Normalized(Forward * (QMove::HitscanRange * 16.f) + Right * FMath::FRandRange(-SpreadU, SpreadU) + Up * FMath::FRandRange(-SpreadU, SpreadU));
			}
		}
		for (const QMove::Vec3& Dir : Dirs)
		{
			CorpseDamage = Weapons.DamageShotgun;
			const QMove::Vec3 End = EndOf(Dir, QMove::HitscanRange, true, bHit);
			if (!bQuake)
			{
				QLFx::Flash(World, QL::ToUE(End), Color, 1.2f, 0.f, 0.12f);
			}
			else if (bHit && !OnViewer())
			{
				QLQuakeFx::BulletImpact(World, QL::ToUE(End), bHitPlayer ? FVector::ZeroVector : HitNormal);
				if (!bHitPlayer)
				{
					QLQuakeFx::ImpactMark(World, Weapon, QL::ToUE(End), HitNormal, Color);
					if (FMath::RandRange(0, 2) == 0)
					{
						QLQuakeFx::HitSparks(World, QL::ToUE(End)); // cg_impactSparks on walls: some pellets
					}
				}
				else if (!bBled)
				{
					bBled = true; // one blood spray (and one burst of sparks) per shot
					QLQuakeFx::Blood(World, QL::ToUE(End));
					QLQuakeFx::HitSparks(World, QL::ToUE(End));
				}
			}
		}
		break;
	}
	case QMove::Weapon::LightningGun:
	{
		CorpseDamage = Weapons.DamageLightning;
		const QMove::Vec3 End = EndOf(Forward, Weapons.RangeLightning, true, bHit);
		if (!bQuake)
		{
			QLFx::Beam(World, StartUE, QL::ToUE(End), Color, 0.8f, 0.06f);
			QLFx::Flash(World, QL::ToUE(End), Color, 2.f, 80.f, 0.06f);
			break;
		}
		if (bViewMuzzle)
		{
			// the own beam follows the view every frame (AQLPawn::UpdateWeaponEffects)
			Pawn->ShowLightningBeam(QMove::Length(End - Start));
		}
		else if (AQLQuakeEffect* Beam = LightningFx.Get(); Beam && LightningFxStyle == OthersLightningStyle())
		{
			Beam->SetBeam(MuzzleUE, QL::ToUE(End));
			Beam->ExtendLife(0.08f);
		}
		else
		{
			// a new burst, or a new cg_enemyLightningStyle / cg_lightningStyle in the middle of one
			if (LightningFx.IsValid())
			{
				LightningFx->Destroy();
			}
			LightningFxStyle = OthersLightningStyle();
			LightningFx = QLQuakeFx::LightningBeam(World, MuzzleUE, QL::ToUE(End), 0.08f, LightningFxStyle);
		}
		if (bHit && !OnViewer())
		{
			QLQuakeFx::LightningImpact(World, QL::ToUE(End), bHitPlayer ? FVector::ZeroVector : HitNormal);
			// a mark on walls at most every 150 ms (the gun fires every 50 ms); no impact crackle (Quake Live has
			// none, only the gun's own sound)
			const double Now = FPlatformTime::Seconds();
			if (!bHitPlayer && Now - LastLightningMark > 0.15)
			{
				LastLightningMark = Now;
				QLQuakeFx::ImpactMark(World, Weapon, QL::ToUE(End), HitNormal, Color);
			}
			// cg_impactSparks: every lightning hit, on players and walls
			QLQuakeFx::HitSparks(World, QL::ToUE(End));
		}
		break;
	}
	case QMove::Weapon::Railgun:
	{
		CorpseDamage = Weapons.DamageRailgun;
		const QMove::Vec3 End = EndOf(Forward, QMove::HitscanRange, false, bHit);
		if (!bQuake)
		{
			QLFx::Beam(World, StartUE, QL::ToUE(End), Color, 1.5f, 0.9f);
			QLFx::Flash(World, QL::ToUE(End), Color, 3.f, 100.f, 0.2f);
		}
		else
		{
			// the shooter's color1 / color2 (Quake Live's color bar)
			const AQLPlayerState* Shooter = Pawn ? Pawn->GetPlayerState<AQLPlayerState>() : nullptr;
			const bool bMine = Pawn && Pawn->IsLocallyControlled();
			FLinearColor Core = bMine ? QLCvars::ColorBar(QLCvars::Color1()) : (Shooter ? QLCvars::ColorBar(Shooter->RailColor1) : Color);
			FLinearColor Discs = bMine ? QLCvars::ColorBar(QLCvars::Color2()) : (Shooter ? QLCvars::ColorBar(Shooter->RailColor2) : Color);
			// cg_forceEnemyWeaponColor / cg_forceTeamWeaponColor: the others' trails in the bright skin colors
			const APlayerController* Local = World->GetFirstPlayerController();
			const AQLPawn* LocalPawn = Local ? Cast<AQLPawn>(Local->GetPawn()) : nullptr;
			const bool bTeammate = LocalPawn && Pawn && LocalPawn->IsTeammate(Pawn);
			if (!bMine && QLCvars::ForceWeaponColor(bTeammate) > 0)
			{
				Core = QLCvars::BrightColor(bTeammate, 0);
				Discs = QLCvars::BrightColor(bTeammate, 1);
			}
			QLQuakeFx::RailTrail(World, MuzzleUE, QL::ToUE(End), Core, bHit, HitNormal, Discs);
			if (bHit)
			{
				QLQuakeFx::ImpactMark(World, Weapon, QL::ToUE(End), HitNormal, Color);
			}
		}
		break;
	}
	default:
		break;
	}
}

void UQLCombatComponent::MulticastHitscan_Implementation(uint8 Weapon, FVector_NetQuantize Start, uint16 Pitch, uint16 Yaw, uint32 Seed)
{
	const AQLPawn* Pawn = GetQLPawn();
	const bool bOwnUnpredicted = Pawn && Pawn->IsLocallyControlled() && Weapon == static_cast<uint8>(QMove::Weapon::Railgun) && !QLCvars::PredictLocalRailShots();
	if (!Pawn || (Pawn->IsLocallyControlled() && !bOwnUnpredicted))
	{
		return; // the shooter drew it already
	}
	RefreshWeaponSettings();
	QMove::Vec3 F, R, U;
	ViewVectors(QMove::NormalizeAngle180(QMove::ShortToAngle(Pitch)), QMove::ShortToAngle(Yaw), F, R, U);
	DrawShotEffects(Weapon, QL::ToQuake(Start), F, R, U, Seed, false);
}

void UQLCombatComponent::MulticastProjectile_Implementation(uint32 Id, uint8 Weapon, FVector Pos, FVector Vel)
{
	const AQLPawn* Pawn = GetQLPawn();
	if (!Pawn || Pawn->HasAuthority() || Pawn->IsLocallyControlled())
	{
		return; // the server and the shooter have their own copy
	}
	FLiveProjectile P;
	P.Sim.Id = Id;
	P.Sim.Weapon = Weapon;
	P.Sim.Pos = QL::ToQuake(Pos);
	P.Sim.Vel = QMove::Vec3(static_cast<float>(Vel.X), static_cast<float>(Vel.Y), static_cast<float>(Vel.Z));
	P.bRemote = true;
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	if (AQLProjectileVisual* Visual = GetWorld()->SpawnActor<AQLProjectileVisual>(AQLProjectileVisual::StaticClass(), FTransform(Pos), Params))
	{
		Visual->Setup(Weapon);
		TintGrenade(Visual, Weapon);
		P.Visual = Visual;
	}
	RefreshWeaponSettings();
	Projectiles.Add(P);
	StepOne(Projectiles.Last(), QMove::ProjectilePrestepMs, nullptr, 0);
	{
		// own rockets / grenades / plasma: no direction; the others': moving with the shooter (it stayed behind)
		const QLSound::FEmitterScope ShotEmitter(GetOwner());
		QLFx::Sound(GetWorld(), FireSound(Weapon), Pos);
	}
	if (AQLPawn* Shooter = GetQLPawn())
	{
		Shooter->OnWeaponFired();
		FVector Muzzle, Forward;
		if (QLQuakeFx::Available() && Shooter->GetModelMuzzle(Muzzle, Forward))
		{
			QLQuakeFx::MuzzleFlash(GetWorld(), Weapon, Muzzle, Vel.GetSafeNormal());
		}
	}
}

void UQLCombatComponent::MulticastExplode_Implementation(uint32 Id, uint8 Weapon, FVector Pos)
{
	const AQLPawn* Pawn = GetQLPawn();
	if (!Pawn || Pawn->HasAuthority())
	{
		return; // the server (and a listen host) drew it already
	}
	float Direct = 0.f, Splash = 0.f, Radius = 100.f, Knock = 0.f, KnockSelf = 0.f;
	QMove::ProjectileValues(Weapon, Weapons, Direct, Splash, Radius, Knock, KnockSelf);
	for (int32 I = 0; I < Projectiles.Num(); ++I)
	{
		if (Projectiles[I].Sim.Id == Id)
		{
			if (Projectiles[I].Visual.IsValid())
			{
				Projectiles[I].Visual->Destroy();
			}
			Projectiles.RemoveAt(I);
			QLFx::Explosion(GetWorld(), Pos, FMath::Max(Radius, 30.f), Weapon);
			return;
		}
	}
	if (!Pawn->IsLocallyControlled())
	{
		QLFx::Explosion(GetWorld(), Pos, FMath::Max(Radius, 30.f), Weapon);
	}
	// the shooter's own copy exploded locally already
}

void UQLCombatComponent::MulticastDeath_Implementation(bool bGib, FVector_NetQuantize Pos, FVector_NetQuantize Vel, uint8 Cause, FVector_NetQuantizeNormal Dir)
{
	if (GetWorld()->GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	if (bGib)
	{
		QLFx::Gibs(GetWorld(), Pos, Vel);
	}
	else
	{
		// cg_gibStyle 2: the dead body looks like the weapon that killed it
		if (AQLPawn* Dead = Cast<AQLPawn>(GetOwner()))
		{
			Dead->OnDeathLook(Cause, Dir);
		}
		// death1..3 of the player's model
		const AQLPawn* Pawn = Cast<AQLPawn>(GetOwner());
		const FString Death = FString::Printf(TEXT("death%d"), FMath::RandRange(1, 3));
		const QLSound::FEmitterScope DeathEmitter(GetOwner());
		if (!QLFx::PlayerSound(GetWorld(), Pawn ? Pawn->GetSoundModel() : FString(TEXT("sarge")), *Death, Pos, false))
		{
			QLFx::Sound(GetWorld(), EQLSound::Death, Pos);
		}
	}
}

void UQLCombatComponent::MulticastPain_Implementation(uint8 Level)
{
	if (GetWorld()->GetNetMode() != NM_DedicatedServer && GetOwner())
	{
		const AQLPawn* Pawn = Cast<AQLPawn>(GetOwner());
		const QLSound::FEmitterScope PainEmitter(GetOwner());
		QLFx::PainSound(GetWorld(), Level, GetOwner()->GetActorLocation(), Pawn ? Pawn->GetSoundModel() : FString(TEXT("sarge")));
	}
}

namespace
{
	// cg_damagePlum's weapon names
	const TCHAR* PlumWeapon(EQLDeathCause Cause)
	{
		switch (Cause)
		{
		case EQLDeathCause::Gauntlet: return TEXT("g");
		case EQLDeathCause::Machinegun: return TEXT("mg");
		case EQLDeathCause::Shotgun: return TEXT("sg");
		case EQLDeathCause::Grenade: case EQLDeathCause::GrenadeSplash: return TEXT("gl");
		case EQLDeathCause::Rocket: case EQLDeathCause::RocketSplash: return TEXT("rl");
		case EQLDeathCause::Lightning: return TEXT("lg");
		case EQLDeathCause::Railgun: return TEXT("rg");
		case EQLDeathCause::Plasma: case EQLDeathCause::PlasmaSplash: return TEXT("pg");
		default: return nullptr;
		}
	}
}

void UQLCombatComponent::ClientHitConfirm_Implementation(int32 Damage, FVector_NetQuantize Where, uint8 Cause)
{
	// client RPCs also run on the host for bots and dummies (they have no connection): only the player at this
	// machine hears his own hits
	const AQLPawn* Pawn = GetQLPawn();
	if (!Pawn || !Pawn->IsLocallyControlled())
	{
		return;
	}
	++TestHitsConfirmed;
	HitMarkerTime = FPlatformTime::Seconds();
	// one hit sound for everything that hit in this frame, with the damage added up (Quake Live counts the hits of a
	// server frame: a shotgun blast is one sound at the pitch of its whole damage, not one per pellet)
	if (PendingHitDamage == 0)
	{
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateWeakLambda(this, [this](float)
		{
			if (GetOwner())
			{
				QLFx::HitSound(GetWorld(), PendingHitDamage, GetOwner()->GetActorLocation());
			}
			PendingHitDamage = 0;
			return false;
		}));
	}
	PendingHitDamage += FMath::Max(Damage, 1);
	// the target bleeds on every hit (rail, lightning, explosions, plasma, gauntlet); machinegun and shotgun bleed at
	// their exact impact already (the shot's own effects)
	const EQLDeathCause HitBy = static_cast<EQLDeathCause>(Cause);
	if (HitBy != EQLDeathCause::Machinegun && HitBy != EQLDeathCause::Shotgun && Damage > 0)
	{
		QLQuakeFx::Blood(GetWorld(), FVector(Where) + FVector(FMath::FRandRange(-6.f, 6.f), FMath::FRandRange(-6.f, 6.f), FMath::FRandRange(0.f, 14.f)) * QL::UnitScale);
	}
	// cg_damagePlum: the damage rises from the target; hits within 0.1 s (shotgun pellets, splash) add up
	const TCHAR* Weapon = PlumWeapon(static_cast<EQLDeathCause>(Cause));
	if (Weapon && QLCvars::DamagePlum(Weapon))
	{
		const double Now = FPlatformTime::Seconds();
		if (Plums.Num() > 0 && !Plums.Last().bScore && Now - Plums.Last().Seconds < 0.1 && FVector::Dist(Plums.Last().Where, Where) < 64.0 * QL::UnitScale)
		{
			Plums.Last().Value += Damage;
		}
		else
		{
			Plums.Add(FPlum{ FVector(Where), Damage, false, Now });
		}
	}
	Plums.RemoveAll([](const FPlum& P) { return FPlatformTime::Seconds() - P.Seconds > 1.5; });
}

void UQLCombatComponent::ClientFragConfirm_Implementation(const FString& VictimName, FVector_NetQuantize Where, int32 NewScore)
{
	const AQLPawn* Pawn = GetQLPawn();
	if (Pawn && Pawn->IsLocallyControlled())
	{
		QLFx::KillBeep(GetWorld(), GetOwner()->GetActorLocation());
		LastFragName = VictimName;
		LastFragSeconds = FPlatformTime::Seconds();
		if (QLCvars::ScorePlums())
		{
			// the score after the frag, from the server (the replicated score may come later)
			Plums.Add(FPlum{ FVector(Where) + FVector(0.0, 0.0, 16.0 * QL::UnitScale), NewScore, true, LastFragSeconds });
		}
	}
}

float UQLCombatComponent::GetScreenDamage(float& OutX, float& OutY, float& OutSize, uint8& OutKind) const
{
	OutX = ScreenDamageX;
	OutY = ScreenDamageY;
	OutSize = ScreenDamageSize;
	OutKind = ScreenDamageKind;
	// Quake III: the blob fades out within half a second
	return FMath::Clamp(1.f - static_cast<float>((FPlatformTime::Seconds() - DamageFlashTime) / 0.5), 0.f, 1.f);
}

void UQLCombatComponent::ClientDamaged_Implementation(FVector_NetQuantizeNormal Dir, int32 Damage, uint8 Kind, APlayerState* By)
{
	if (QLCvars::TestInput() != 0)
	{
		QLDiag::Echo(FString::Printf(TEXT("QLNET hit taken: %d damage by %s"), Damage, By ? *By->GetPlayerName() : TEXT("world")));
	}
	if (By)
	{
		LastAttackerName = By->GetPlayerName();
		LastAttackerSeconds = FPlatformTime::Seconds();
	}
	DamageFlashTime = FPlatformTime::Seconds();
	// Dir is the push direction (source -> victim): the indicator points back to the source
	DamageFrom = -FVector(Dir.X, Dir.Y, 0.0).GetSafeNormal();
	// the hit cue (Quake III's damage feedback): stronger for big hits at low health (5..10), shifted in the
	// view toward the side the hit came from
	const float Scale = Health < 40 ? 1.f : 40.f / FMath::Max(Health, 1);
	ScreenDamageSize = FMath::Clamp(static_cast<float>(Damage) * Scale, 5.f, 10.f);
	ScreenDamageKind = Kind;
	ScreenDamageX = 0.f;
	ScreenDamageY = 0.f;
	const FVector Towards = -FVector(Dir.X, Dir.Y, Dir.Z);
	if (const AQLPawn* Self = GetQLPawn(); Self && !Towards.IsNearlyZero() && Kind != 3)
	{
		const FRotationMatrix View(Self->GetViewRotation());
		float Front = static_cast<float>(FVector::DotProduct(Towards, View.GetScaledAxis(EAxis::X)));
		const float Right = static_cast<float>(FVector::DotProduct(Towards, View.GetScaledAxis(EAxis::Y)));
		const float Up = static_cast<float>(FVector::DotProduct(Towards, View.GetScaledAxis(EAxis::Z)));
		Front = FMath::Max(Front, 0.1f);
		ScreenDamageX = FMath::Clamp(Right / Front, -1.f, 1.f);
		ScreenDamageY = FMath::Clamp(Up / Front, -1.f, 1.f);
	}
	// view kick: pitch away from the hit, roll to the side it came from, stronger with more damage (max 10 deg)
	const float Strength = FMath::Min(static_cast<float>(Damage) * 0.25f, 10.f);
	KickAmount = FRotator::ZeroRotator;
	if (const AQLPawn* Pawn = GetQLPawn(); Pawn && !DamageFrom.IsNearlyZero())
	{
		const FRotator View = Pawn->GetViewRotation();
		const float Front = static_cast<float>(FVector::DotProduct(DamageFrom, FRotator(0.f, View.Yaw, 0.f).Vector()));
		const float Side = static_cast<float>(FVector::DotProduct(DamageFrom, FRotator(0.f, View.Yaw + 90.f, 0.f).Vector()));
		KickAmount = FRotator(Front * Strength, 0.f, -Side * Strength);
	}
	else
	{
		KickAmount = FRotator(-Strength * 0.5f, 0.f, 0.f);
	}
}

void UQLCombatComponent::ClientDied_Implementation(AQLPawn* InKiller)
{
	// also runs on the server for the host's own player and for dummies: only touch client-side values
	Killer = InKiller;
	DeathRealSeconds = FPlatformTime::Seconds();
}

// -------------------------------------------------------------------------------------------------

void UQLCombatComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	const QLServerLog::FScope ServerTiming(QLServerLog::ESection::Weapons);
	if (GetOwner()->HasAuthority())
	{
		ServerTickRules();
	}
	UpdateVisuals();
}

int32 UQLCombatComponent::OthersLightningStyle() const
{
	// this player's beam as seen here: cg_lightningStyle for a teammate, cg_enemyLightningStyle for an enemy
	const AQLPawn* Shooter = GetQLPawn();
	const APlayerController* Local = GetWorld()->GetFirstPlayerController();
	const AQLPawn* Viewer = Local ? Cast<AQLPawn>(Local->GetPawn()) : nullptr;
	const bool bTeammate = Shooter && Viewer && Viewer != Shooter && Viewer->IsTeammate(Shooter);
	return bTeammate ? QLCvars::LightningStyle() : QLCvars::EnemyLightningStyle();
}

void UQLCombatComponent::FollowLightningBeam(const QMove::PlayerMoveState& S)
{
	// Quake III's CG_LightningBolt for the other players: the beam is drawn every frame from where the player is drawn
	// now, along its current aim, to what that hits - not only at its shots (20 a second), which left it behind a
	// falling player and jumped in steps while it turned
	AQLQuakeEffect* Beam = LightningFx.Get();
	UWorld* World = GetWorld();
	if (!Beam || !World || S.Type != QMove::PmType::Normal || S.Weapon != static_cast<uint8>(QMove::Weapon::LightningGun))
	{
		return;
	}
	QMove::Vec3 Forward;
	QMove::AngleVectors(S.ViewPitch, S.ViewYaw, &Forward, nullptr, nullptr);
	const bool bDucked = S.BoxMaxsZ < QMove::Box::MaxsZStanding;
	const QMove::Vec3 Eye = S.Origin + QMove::Vec3(0.f, 0.f, bDucked ? 12.f : 26.f);
	FQLShotTraceProvider Shot(World);
	QMove::TraceResult Wall;
	Shot.Trace(Wall, Eye, Eye + Forward * Weapons.RangeLightning, QMove::Vec3(), QMove::Vec3());
	float Dist = Weapons.RangeLightning * Wall.Fraction;
	for (TActorIterator<AQLPawn> It(World); It; ++It)
	{
		if (*It == GetOwner() || !IsShootable(*It, GetOwner()))
		{
			continue;
		}
		QMove::Vec3 Min, Max;
		PlayerBox(*It, Min, Max);
		float D = 0.f;
		if (QMove::RayPlayer(Eye, Forward, Dist, Min, Max, QLCvars::GetHitShape(), D))
		{
			Dist = D;
		}
	}
	FVector MuzzleUE = QL::ToUE(Eye + Forward * 14.f);
	if (const AQLPawn* Pawn = GetQLPawn())
	{
		FVector ModelForward;
		Pawn->GetModelMuzzle(MuzzleUE, ModelForward);
	}
	Beam->SetBeam(MuzzleUE, QL::ToUE(Eye + Forward * Dist));
}

void UQLCombatComponent::TintGrenade(AQLProjectileVisual* Visual, uint8 Weapon) const
{
	if (Weapon != static_cast<uint8>(QMove::Weapon::GrenadeLauncher))
	{
		return;
	}
	// cg_weaponColor_grenade (own), cg_grenadeTeamColor, cg_grenadeEnemyColor: from the view of the player here
	const AQLPawn* Shooter = GetQLPawn();
	const APlayerController* Local = GetWorld()->GetFirstPlayerController();
	const AQLPawn* Viewer = Local ? Cast<AQLPawn>(Local->GetPawn()) : nullptr;
	const int32 Whose = (Shooter && Shooter->IsLocallyControlled()) ? 0 : ((Viewer && Shooter && Viewer->IsTeammate(Shooter)) ? 1 : 2);
	Visual->SetTint(QLCvars::GrenadeColor(Whose));
}

void UQLCombatComponent::UpdateVisuals()
{
	if (GetWorld()->GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	const double NowSeconds = FPlatformTime::Seconds();
	const double FrameMs = static_cast<double>(GetWorld()->GetDeltaSeconds()) * 1000.0;
	for (int32 I = Projectiles.Num() - 1; I >= 0; --I)
	{
		FLiveProjectile& P = Projectiles[I];
		if (P.bRemote)
		{
			// someone else's projectile: fly it locally until the server says where it exploded
			if (!P.bStopped)
			{
				StepOne(P, FrameMs, nullptr, 0);
			}
			if (P.Sim.AgeMs > QMove::RocketLifetimeMs + 1000.0)
			{
				if (P.Visual.IsValid()) { P.Visual->Destroy(); }
				Projectiles.RemoveAt(I);
				continue;
			}
		}
		if (P.Visual.IsValid())
		{
			// between two ticks the visual keeps moving (smooth at any frame rate)
			const float Ahead = P.bRemote ? 0.f : static_cast<float>(FMath::Min(NowSeconds - P.LastStepSeconds, QL::TickMs / 1000.0));
			const QMove::Vec3 Pos = P.Sim.Pos + P.Sim.Vel * Ahead;
			P.Visual->SetActorLocationAndRotation(QL::ToUE(Pos), FVector(P.Sim.Vel.X, P.Sim.Vel.Y, P.Sim.Vel.Z).Rotation());
			// cg_bubbleTrail: under water a projectile leaves rising bubbles
			if (QLCvars::BubbleTrail() && NowSeconds >= NextBubbleSeconds)
			{
				const UQLWorldSubsystem* Volumes = GetWorld()->GetSubsystem<UQLWorldSubsystem>();
				if (Volumes && (Volumes->ContentsAt(QL::ToUE(Pos)) & QMove::Contents::Water))
				{
					NextBubbleSeconds = NowSeconds + 0.03;
					QLQuakeFx::Puff(GetWorld(), QL::ToUE(Pos) + FMath::VRand() * (3.0 * QL::UnitScale), TEXT("waterBubble"), 1.5f, 1.5f, 1.f,
						FVector(0.0, 0.0, FMath::FRandRange(30.f, 60.f)));
				}
			}
		}
	}
}
