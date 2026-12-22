#include "QLHUD.h"

#include "Camera/PlayerCameraManager.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "HAL/IConsoleManager.h"
#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "QLBspMap.h"
#include "QLChat.h"
#include "QLCombatComponent.h"
#include "QLEffects.h"
#include "QLItems.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLMovementComponent.h"
#include "Engine/NetConnection.h"
#include "GameFramework/PlayerState.h"
#include "QLGameState.h"
#include "Camera/PlayerCameraManager.h"
#include "QLPawn.h"
#include "QLPlayerController.h"
#include "QLPlayerState.h"
#include "QLQuakeAssets.h"
#include "QLQuakeHud.h"
#include "QLMapDownload.h"
#include "QLVoice.h"
#include "QLQuakeSounds.h"
#include "QLShotTrace.h"
#include "QLFlag.h"
#include "RenderTimer.h"
#include "DynamicRHI.h"
#include "RHI.h"

namespace
{
	int32 CvarInt(const TCHAR* Name)
	{
		const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name);
		return Var ? Var->GetInt() : -1;
	}

	// Quake Live HUD icons per weapon slot (gauntlet .. plasma gun)
	const TCHAR* const WeaponIcons[] = {
		nullptr, TEXT("icons/iconw_gauntlet"), TEXT("icons/iconw_machinegun"), TEXT("icons/iconw_shotgun"), TEXT("icons/iconw_grenade"),
		TEXT("icons/iconw_rocket"), TEXT("icons/iconw_lightning"), TEXT("icons/iconw_railgun"), TEXT("icons/iconw_plasma"),
	};
	const TCHAR* const AmmoIcons[] = {
		nullptr, nullptr, TEXT("icons/icona_machinegun"), TEXT("icons/icona_shotgun"), TEXT("icons/icona_grenade"),
		TEXT("icons/icona_rocket"), TEXT("icons/icona_lightning"), TEXT("icons/icona_railgun"), TEXT("icons/icona_plasma"),
	};
	// in QMove::Powerup bit order: haste, flight, quad, battle suit, regeneration, invisibility
	const TCHAR* const PowerupIcons[] = {
		TEXT("icons/haste"), TEXT("icons/flight"), TEXT("icons/quad"), TEXT("icons/envirosuit"), TEXT("icons/regen"), TEXT("icons/invis"),
	};

	const TCHAR* ItemIcon(QMove::ItemId Item)
	{
		using QMove::ItemId;
		switch (Item)
		{
		case ItemId::HealthMega: return TEXT("icons/iconh_mega");
		case ItemId::ArmorGreen: return TEXT("icons/iconr_green");
		case ItemId::ArmorYellow: return TEXT("icons/iconr_yellow");
		case ItemId::ArmorRed: return TEXT("icons/iconr_red");
		case ItemId::Quad: return TEXT("icons/quad");
		case ItemId::Haste: return TEXT("icons/haste");
		case ItemId::Regeneration: return TEXT("icons/regen");
		case ItemId::BattleSuit: return TEXT("icons/envirosuit");
		case ItemId::Invisibility: return TEXT("icons/invis");
		case ItemId::Flight: return TEXT("icons/flight");
		default: return nullptr;
		}
	}
}

bool AQLHUD::DrawIcon(const TCHAR* Path, float X, float Y, float Size, float Alpha)
{
	UTexture2D* Texture = Path ? FQLQuakeAssets::Get().LoadQuakeImage(Path, true) : nullptr;
	if (!Texture)
	{
		return false;
	}
	DrawTexture(Texture, X, Y, Size, Size, 0.f, 0.f, 1.f, 1.f, FLinearColor(1.f, 1.f, 1.f, Alpha));
	return true;
}

void AQLHUD::RecordFrame()
{
	const double Now = FPlatformTime::Seconds();
	if (LastFrameSeconds > 0.0)
	{
		const double Ms = (Now - LastFrameSeconds) * 1000.0;
		FrameTimes.Add(Ms);
		FrameTimeSum += Ms;
		while (FrameTimes.Num() > 1 && FrameTimeSum - FrameTimes[0] > 1000.0)
		{
			FrameTimeSum -= FrameTimes[0];
			FrameTimes.RemoveAt(0, EAllowShrinking::No);
		}
	}
	LastFrameSeconds = Now;
}

void AQLHUD::DrawLine(const FString& Text, float X, float& Y, const FColor& Color)
{
	UFont* Font = GEngine->GetSmallFont();
	Canvas->SetDrawColor(Color);
	Canvas->DrawText(Font, Text, X, Y, 1.f, 1.f);
	Y += 16.f;
}

namespace
{
	// the ammo a weapon counts as full for cg_lowAmmoWarningPercentile (Quake Live: 25 shots for the slow weapons,
	// 150 for the fast ones)
	int32 FullAmmo(int32 Slot)
	{
		using QMove::Weapon;
		switch (static_cast<Weapon>(Slot))
		{
		case Weapon::Machinegun: case Weapon::LightningGun: case Weapon::PlasmaGun: return 150;
		default: return 25;
		}
	}

	// 0 enough, 1 low, 2 empty (weapons without ammo never warn)
	int32 AmmoLevel(const QMove::PlayerMoveState& S, int32 Weapon)
	{
		if (Weapon <= 1 || Weapon >= QMove::NumWeaponSlots || S.Ammo[Weapon] < 0)
		{
			return 0;
		}
		if (S.Ammo[Weapon] == 0)
		{
			return 2;
		}
		return S.Ammo[Weapon] < FMath::Max(1, FMath::RoundToInt32(FullAmmo(Weapon) * QLCvars::LowAmmoPercentile())) ? 1 : 0;
	}
}

void AQLHUD::DrawFriends(const AQLPawn* Own)
{
	const AQLGameState* GameState = GetWorld()->GetGameState<AQLGameState>();
	if (!Own || !GameState || !GameState->IsTeamMode() || !PlayerOwner || !PlayerOwner->PlayerCameraManager)
	{
		return;
	}
	// the teammates' health as seen: a drop is a hit, a death marks the spot (cg_drawHitFriendTime, cg_drawDeadFriendTime)
	const double NowSeconds = FPlatformTime::Seconds();
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		const AQLPawn* Mate = *It;
		if (Mate == Own || !Own->IsTeammate(Mate) || !Mate->GetCombat())
		{
			continue;
		}
		FFriendSeen& Seen = FriendsSeen.FindOrAdd(Mate);
		const int32 Health = Mate->GetCombat()->GetHealth();
		const bool bDead = Mate->GetCombat()->IsDead();
		if (Health < Seen.Health && !bDead)
		{
			Seen.HitSeconds = NowSeconds;
		}
		if (bDead && !Seen.bDead)
		{
			DeadFriends.Add(FDeadFriend{ Mate->GetActorLocation(), NowSeconds });
		}
		Seen.Health = Health;
		Seen.bDead = bDead;
	}
	DeadFriends.RemoveAll([&](const FDeadFriend& D) { return NowSeconds - D.Seconds > QLCvars::DrawDeadFriendSeconds(); });
	if (!QLCvars::DrawFriend() || !QLCvars::DrawSprites())
	{
		return;
	}
	for (const FDeadFriend& Dead : DeadFriends)
	{
		const FVector Screen = Canvas->Project(Dead.Where + FVector(0.0, 0.0, 16.0 * QL::UnitScale));
		if (Screen.Z > 0.0)
		{
			const float Size = 16.f * Canvas->ClipY / 480.f;
			DrawIcon(TEXT("sprites/friend_hit"), Screen.X - Size * 0.5f, Screen.Y - Size * 0.5f, Size, 0.45f);
		}
	}
	const FVector Eye = PlayerOwner->PlayerCameraManager->GetCameraLocation();
	const float HalfFov = FMath::DegreesToRadians(PlayerOwner->PlayerCameraManager->GetFOVAngle() * 0.5f);
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		const AQLPawn* Mate = *It;
		if (Mate == Own || !Own->IsTeammate(Mate) || !Mate->GetCombat() || Mate->GetCombat()->IsDead() || Mate->GetQLMovement()->IsSpectator())
		{
			continue;
		}
		// 14 u over the head, 16 u big in the world, between cg_teammatePOIsMinWidth and MaxWidth
		const FVector Head = Mate->GetActorLocation() + FVector(0.0, 0.0, (28.0 + 14.0) * QL::UnitScale);
		const FVector Screen = Canvas->Project(Head);
		if (Screen.Z <= 0.0)
		{
			continue; // behind the camera
		}
		const double Dist = FMath::Max(FVector::Dist(Eye, Head), 1.0);
		const FVector2D Width = QLCvars::TeammatePOIWidth() * (Canvas->ClipY / 480.f);
		const float Size = FMath::Clamp(static_cast<float>(16.0 * QL::UnitScale / (Dist * FMath::Tan(HalfFov)) * Canvas->ClipX * 0.5),
			static_cast<float>(Width.X), static_cast<float>(FMath::Max(Width.X, Width.Y)));
		// cg_drawHitFriendTime: the hit icon for a moment after he was hurt
		const FFriendSeen* Seen = FriendsSeen.Find(Mate);
		const bool bHit = Seen && FPlatformTime::Seconds() - Seen->HitSeconds < QLCvars::DrawHitFriendSeconds();
		DrawIcon(bHit ? TEXT("sprites/friend_hit") : TEXT("sprites/friend"), Screen.X - Size * 0.5f, Screen.Y - Size * 0.5f, Size, 0.9f);
		// cg_teammateNames: the name above the triangle
		if (QLCvars::TeammateNames())
		{
			UFont* Font = GEngine->GetSmallFont();
			const FString Name = Mate->GetDisplayName();
			float W = 0.f, H = 0.f;
			Canvas->StrLen(Font, Name, W, H);
			Canvas->SetDrawColor(FColor(0, 0, 0, 200));
			Canvas->DrawText(Font, Name, Screen.X - W * 0.5f + 1.f, Screen.Y - Size * 0.5f - H + 1.f, 1.f, 1.f);
			Canvas->SetDrawColor(FColor(255, 255, 255, 230));
			Canvas->DrawText(Font, Name, Screen.X - W * 0.5f, Screen.Y - Size * 0.5f - H, 1.f, 1.f);
		}
	}
}

void AQLHUD::DrawCrosshairName(const AQLPawn* Own)
{
	if (!Own || !PlayerOwner || !PlayerOwner->PlayerCameraManager)
	{
		return;
	}
	// the nearest living player along the view, in sight (the hit volumes of g_hitboxes)
	const FVector EyeUE = PlayerOwner->PlayerCameraManager->GetCameraLocation();
	const QMove::Vec3 Eye = QL::ToQuake(EyeUE);
	const QMove::Vec3 Dir = QL::ToQuakeDir(PlayerOwner->PlayerCameraManager->GetCameraRotation().Vector());
	const QMove::HitShape Shape = QLCvars::GetHitShape();
	const AQLPawn* Best = nullptr;
	float BestDist = 8192.f;
	// a spectator looks out of the followed player's eyes: that player is not "in sight"
	const AQLPawn* Watched = Own->GetQLMovement() ? Own->GetQLMovement()->GetWatchedPawn() : nullptr;
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		const AQLPawn* Other = *It;
		if (Other == Own || Other == Watched || !Other->GetCombat() || Other->GetCombat()->IsDead() || Other->GetQLMovement()->IsSpectator()
			|| (Other->GetQLMovement()->GetMoveState().Powerups & QMove::Powerup::Invisibility))
		{
			continue;
		}
		const QMove::PlayerMoveState& S = Other->GetQLMovement()->GetMoveState();
		float Dist = 0.f;
		if (QMove::RayPlayer(Eye, Dir, BestDist, S.Origin + S.Mins(), S.Origin + S.Maxs(), Shape, Dist))
		{
			Best = Other;
			BestDist = Dist;
		}
	}
	if (Best)
	{
		FQLShotTraceProvider Shot(GetWorld());
		const bool bSeen = Shot.Visible(Eye, Eye + Dir * FMath::Max(BestDist - 1.f, 0.f));
		const float Alpha = bSeen ? QLCvars::CrosshairNameOpacity(Own->IsTeammate(Best)) : 0.f;
		if (Alpha > 0.f)
		{
			CrosshairName = Best->GetDisplayName();
			CrosshairNameAlpha = Alpha;
			CrosshairNameSeconds = FPlatformTime::Seconds();
			// cg_drawCrosshairTeamHealth: a teammate's health / armor under the name
			CrosshairHealth = (Own->IsTeammate(Best) && QLCvars::CrosshairTeamHealth() > 0.f)
				? FString::Printf(TEXT("%d / %d"), FMath::Max(0, Best->GetCombat()->GetHealth()), Best->GetCombat()->GetArmor()) : FString();
		}
	}
	const double Age = FPlatformTime::Seconds() - CrosshairNameSeconds;
	if (CrosshairName.IsEmpty() || Age > 1.0)
	{
		return;
	}
	const float Fade = Age < 0.5 ? 1.f : static_cast<float>(1.0 - (Age - 0.5) / 0.5);
	DrawCenterText(CrosshairName, Canvas->ClipY * 0.5f + Canvas->ClipY * 0.06f, FColor(255, 255, 255, static_cast<uint8>(255.f * CrosshairNameAlpha * Fade)), false);
	if (!CrosshairHealth.IsEmpty())
	{
		const float Size = QLCvars::CrosshairTeamHealth();
		UFont* Font = GEngine->GetSmallFont();
		float W = 0.f, H = 0.f;
		Canvas->StrLen(Font, CrosshairHealth, W, H);
		Canvas->SetDrawColor(FColor(140, 255, 140, static_cast<uint8>(230.f * Fade)));
		Canvas->DrawText(Font, CrosshairHealth, Canvas->ClipX * 0.5f - W * Size * 0.5f, Canvas->ClipY * 0.56f + 18.f, Size, Size);
	}
}

void AQLHUD::DrawPlums(const UQLCombatComponent* Combat)
{
	if (!Combat)
	{
		return;
	}
	// rising 80 u/s, fading over the last half of 1 s (Quake III's score plums)
	UFont* Font = GEngine->GetMediumFont();
	const double Now = FPlatformTime::Seconds();
	for (const UQLCombatComponent::FPlum& Plum : Combat->GetPlums())
	{
		const double Age = Now - Plum.Seconds;
		if (Age < 0.0 || Age > 1.0)
		{
			continue;
		}
		const FVector Screen = Canvas->Project(Plum.Where + FVector(0.0, 0.0, (36.0 + 80.0 * Age) * QL::UnitScale));
		if (Screen.Z <= 0.0)
		{
			continue;
		}
		FColor Color = FColor::White;
		if (!Plum.bScore && QLCvars::DamagePlumColorStyle() == 1)
		{
			Color = Plum.Value >= 75 ? FColor(255, 60, 40) : (Plum.Value >= 50 ? FColor(255, 150, 40) : (Plum.Value >= 25 ? FColor(255, 230, 60) : FColor::White));
		}
		const uint8 A = static_cast<uint8>(255.f * FMath::Clamp(static_cast<float>(2.0 - Age * 2.0), 0.f, 1.f));
		const FString Text = FString::FromInt(Plum.Value);
		float W = 0.f, H = 0.f;
		Canvas->StrLen(Font, Text, W, H);
		Canvas->SetDrawColor(FColor(0, 0, 0, A));
		Canvas->DrawText(Font, Text, Screen.X - W * 0.5f + 1.f, Screen.Y - H * 0.5f + 1.f, 1.f, 1.f);
		Canvas->SetDrawColor(FColor(Color.R, Color.G, Color.B, A));
		Canvas->DrawText(Font, Text, Screen.X - W * 0.5f, Screen.Y - H * 0.5f, 1.f, 1.f);
	}
}

void AQLHUD::DrawTeamOverlay(const AQLPawn* Own)
{
	const AQLGameState* GameState = GetWorld()->GetGameState<AQLGameState>();
	if (!Own || !QLCvars::DrawTeamOverlay() || !GameState || !GameState->IsTeamMode())
	{
		return;
	}
	TArray<const AQLPawn*> Mates;
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		if ((*It == Own && QLCvars::SelfOnTeamOverlay()) || (*It != Own && Own->IsTeammate(*It) && !It->GetQLMovement()->IsSpectator()))
		{
			Mates.Add(*It);
		}
	}
	if (Mates.Num() == 0)
	{
		return;
	}
	const FVector4 Look = QLCvars::TeamOverlay();
	const int32 Style = QLCvars::TeamOverlayStyle();
	// Quake Live's overlay shows where each teammate is: the nearest target_location of the map
	if (!LocationMap.IsValid())
	{
		if (TActorIterator<AQLBspMap> First(GetWorld()); First)
		{
			LocationMap = *First;
		}
	}
	const bool bLocations = Style != 1 && LocationMap.IsValid() && LocationMap->HasLocations();
	const float Scale = Canvas->ClipY / 480.f;
	const float TextScale = static_cast<float>(Look.Z) / 0.16f;
	UFont* Font = GEngine->GetSmallFont();
	const float Row = (Style == 2 ? 18.f : 14.f) * TextScale * Scale;
	const float Width = (bLocations ? 320.f : 220.f) * TextScale * Scale;
	const float HealthX = bLocations ? 0.58f : 0.5f;
	const float X = Look.X > 0.0 ? static_cast<float>(Look.X) * Scale : Canvas->ClipX - Width - 8.f;
	const float Y0 = Look.Y > 0.0 ? static_cast<float>(Look.Y) * Scale : 8.f;
	DrawRect(FLinearColor(0.f, 0.f, 0.f, static_cast<float>(Look.W) * 0.6f), X, Y0, Width, Row * Mates.Num() + 4.f);
	float Y = Y0 + 2.f;
	for (const AQLPawn* Mate : Mates)
	{
		const UQLCombatComponent* C = Mate->GetCombat();
		const QMove::PlayerMoveState& S = Mate->GetQLMovement()->GetMoveState();
		const bool bDead = C->IsDead();
		Canvas->SetDrawColor(bDead ? FColor(150, 150, 150) : FColor::White);
		Canvas->DrawText(Font, Mate->GetDisplayName().Left(14), X + 4.f, Y, TextScale, TextScale);
		if (bLocations)
		{
			Canvas->SetDrawColor(FColor(200, 200, 200));
			Canvas->DrawText(Font, LocationMap->LocationName(QL::ToQuake(Mate->GetActorLocation())).Left(16), X + Width * 0.28f, Y, TextScale, TextScale);
		}
		const int32 Health = C->GetHealth();
		Canvas->SetDrawColor(Health > 66 ? FColor::White : (Health > 25 ? FColor(255, 230, 60) : FColor(255, 70, 60)));
		Canvas->DrawText(Font, bDead ? FString(TEXT("dead")) : FString::Printf(TEXT("%d / %d"), FMath::Max(Health, 0), C->GetArmor()), X + Width * HealthX, Y, TextScale, TextScale);
		if (Style == 2 && !bDead)
		{
			// health (red) and armor (yellow) as bars under the numbers, 200 = full
			const float BarW = Width * (0.78f - HealthX) - 4.f;
			const float BarY = Y + Row - 4.f * Scale;
			DrawRect(FLinearColor(0.f, 0.f, 0.f, 0.5f), X + Width * HealthX, BarY, BarW, 3.f * Scale);
			DrawRect(FLinearColor(0.9f, 0.15f, 0.1f, 0.9f), X + Width * HealthX, BarY, BarW * FMath::Clamp(Health / 200.f, 0.f, 1.f), 1.5f * Scale);
			DrawRect(FLinearColor(1.f, 0.85f, 0.1f, 0.9f), X + Width * HealthX, BarY + 1.5f * Scale, BarW * FMath::Clamp(C->GetArmor() / 200.f, 0.f, 1.f), 1.5f * Scale);
		}
		DrawIcon(WeaponIcons[FMath::Clamp<int32>(S.Weapon, 0, UE_ARRAY_COUNT(WeaponIcons) - 1)], X + Width * 0.78f, Y, Row - 2.f, bDead ? 0.4f : 1.f);
		if (S.Powerups & QMove::Powerup::Quad)
		{
			DrawIcon(TEXT("icons/quad"), X + Width - Row, Y, Row - 2.f, 1.f);
		}
		Y += Row;
	}
}

void AQLHUD::DrawInputCmds()
{
	const AQLPlayerController* PC = Cast<AQLPlayerController>(PlayerOwner);
	if (!PC || !QLCvars::DrawInputCmds())
	{
		return;
	}
	const FQLButtonState B = PC->GetButtonState();
	const FVector Place = QLCvars::InputCmdsPlace();
	const float Scale = Canvas->ClipY / 480.f;
	const float Size = Place.Z * Scale;
	const float CX = Canvas->ClipX * 0.5f + (static_cast<float>(Place.X) - 320.f) * Scale;
	const float CY = static_cast<float>(Place.Y) * Scale;
	// a key: lit when pressed (W A S D as arrows around the middle, jump above, crouch below, attack to the right)
	auto Key = [&](float X, float Y, bool bOn, const TCHAR* Label)
	{
		DrawRect(bOn ? FLinearColor(1.f, 1.f, 1.f, 0.8f) : FLinearColor(0.f, 0.f, 0.f, 0.35f), X - Size * 0.45f, Y - Size * 0.45f, Size * 0.9f, Size * 0.9f);
		UFont* Font = GEngine->GetSmallFont();
		float W = 0.f, H = 0.f;
		Canvas->StrLen(Font, Label, W, H);
		Canvas->SetDrawColor(bOn ? FColor::Black : FColor(220, 220, 220));
		Canvas->DrawText(Font, Label, X - W * 0.5f, Y - H * 0.5f, 1.f, 1.f);
	};
	Key(CX, CY - Size, B.bForward, TEXT("W"));
	Key(CX - Size, CY, B.bMoveLeft, TEXT("A"));
	Key(CX, CY, B.bBack, TEXT("S"));
	Key(CX + Size, CY, B.bMoveRight, TEXT("D"));
	Key(CX - Size, CY - Size, B.bJump, TEXT("J"));
	Key(CX + Size, CY - Size, B.bCrouch, TEXT("C"));
	Key(CX + Size * 2.f, CY, B.bAttack, TEXT("F"));
}

void AQLHUD::DrawPowerupMarkers(const AQLPawn* Own)
{
	const int32 Mode = QLCvars::PowerupPOIs();
	if (Mode == 0 || !PlayerOwner || !PlayerOwner->PlayerCameraManager)
	{
		return;
	}
	struct FMark { uint32 Bit; const TCHAR* Icon; };
	static const FMark Marks[] = {
		{ QMove::Powerup::Quad, TEXT("icons/quad") }, { QMove::Powerup::BattleSuit, TEXT("icons/envirosuit") }, { QMove::Powerup::Haste, TEXT("icons/haste") },
		{ QMove::Powerup::Regeneration, TEXT("icons/regen") }, { QMove::Powerup::Flight, TEXT("icons/flight") },
	};
	const FVector Eye = PlayerOwner->PlayerCameraManager->GetCameraLocation();
	const FVector2D Width = QLCvars::POIWidth() * (Canvas->ClipY / 480.f);
	FQLShotTraceProvider Shot(GetWorld());
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		const AQLPawn* Carrier = *It;
		const bool bSelf = Carrier == Own;
		if ((bSelf && !(QLCvars::DrawSpriteSelf() && Carrier->IsThirdPerson())) || !Carrier->GetCombat() || Carrier->GetCombat()->IsDead())
		{
			continue;
		}
		const uint32 Powerups = Carrier->GetQLMovement()->GetMoveState().Powerups;
		if (Powerups & QMove::Powerup::Invisibility)
		{
			continue; // invisible players give themselves away only by the shimmer
		}
		const FVector Head = Carrier->GetActorLocation() + FVector(0.0, 0.0, (28.0 + 22.0) * QL::UnitScale);
		const FVector Screen = Canvas->Project(Head);
		if (Screen.Z <= 0.0 || (Mode == 1 && !bSelf && !Shot.Visible(QL::ToQuake(Eye), QL::ToQuake(Head))))
		{
			continue;
		}
		// near: cg_poiMaxWidth, far (2000 u): cg_poiMinWidth
		const float Dist = static_cast<float>(FVector::Dist(Eye, Head) / QL::UnitScale);
		const float Size = FMath::Lerp(static_cast<float>(Width.Y), static_cast<float>(Width.X), FMath::Clamp(Dist / 2000.f, 0.f, 1.f));
		float X = Screen.X - Size * 0.5f;
		for (const FMark& Mark : Marks)
		{
			if (Powerups & Mark.Bit)
			{
				DrawIcon(Mark.Icon, X, Screen.Y - Size, Size, 0.9f);
				X += Size;
			}
		}
	}
}

void AQLHUD::DrawAttackerAndFrag(const UQLCombatComponent* Combat)
{
	if (!Combat)
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	// cg_drawAttacker: who hit you last, top right for 10 s
	double AttackerSeconds = 0.0;
	const FString& Attacker = Combat->GetLastAttacker(AttackerSeconds);
	if (QLCvars::DrawAttacker() && !Attacker.IsEmpty() && Now - AttackerSeconds < 10.0 && !Combat->IsDead())
	{
		UFont* Font = GEngine->GetSmallFont();
		float W = 0.f, H = 0.f;
		const FString Text = FString::Printf(TEXT("Attacker: %s"), *Attacker);
		Canvas->StrLen(Font, Text, W, H);
		Canvas->SetDrawColor(FColor(255, 255, 255, 200));
		Canvas->DrawText(Font, Text, Canvas->ClipX - W - 16.f, Canvas->ClipY * 0.18f, 1.f, 1.f);
	}
	// cg_drawFragMessages: "You fragged X" and the place, 2 s
	double FragSeconds = 0.0;
	const FString& Victim = Combat->GetLastFrag(FragSeconds);
	if (QLCvars::DrawFragMessages() && !Victim.IsEmpty() && Now - FragSeconds < 2.0)
	{
		DrawCenterText(FString::Printf(TEXT("You fragged %s"), *Victim), Canvas->ClipY * 0.3f, FColor(255, 255, 255), false);
		const AGameStateBase* GameState = GetWorld()->GetGameState();
		const APlayerState* Own = PlayerOwner ? PlayerOwner->PlayerState.Get() : nullptr;
		if (GameState && Own)
		{
			int32 Place = 1;
			for (const APlayerState* Other : GameState->PlayerArray)
			{
				Place += (Other != Own && Other->GetScore() > Own->GetScore()) ? 1 : 0;
			}
			const int32 Teen = Place % 100;
			const TCHAR* Suffix = (Teen >= 11 && Teen <= 13) ? TEXT("th") : (Place % 10 == 1 ? TEXT("st") : (Place % 10 == 2 ? TEXT("nd") : (Place % 10 == 3 ? TEXT("rd") : TEXT("th"))));
			DrawCenterText(FString::Printf(TEXT("%d%s place with %d"), Place, Suffix, FMath::RoundToInt32(Own->GetScore())), Canvas->ClipY * 0.3f + 22.f,
				FColor(220, 220, 220), false);
		}
	}
}

void AQLHUD::DrawAmmoWarning(const UQLMovementComponent* Movement)
{
	const QMove::PlayerMoveState& S = Movement->GetViewState();
	const int32 Level = (S.Type == QMove::PmType::Normal) ? AmmoLevel(S, S.Weapon) : 0;
	// the sound once when the weapon in hand runs low (not on every switch to it)
	if (Level > AmmoWarnLevel && S.Weapon == AmmoWarnWeapon && Level == 1 && QLCvars::DrawAmmoWarning() > 0)
	{
		const int32 Sound = QLCvars::LowAmmoSound();
		if (Sound > 0)
		{
			QLSound::Play(GetWorld(), Sound == 1 ? TEXT("sound/weapons/lowammo.ogg") : TEXT("sound/weapons/noammo.ogg"), FVector::ZeroVector, true, 1.f);
		}
	}
	AmmoWarnWeapon = S.Weapon;
	AmmoWarnLevel = Level;
	const int32 Mode = QLCvars::DrawAmmoWarning();
	if (Mode == 0 || Level == 0)
	{
		return;
	}
	const FString Text = Level == 2 ? TEXT("OUT OF AMMO") : TEXT("LOW AMMO WARNING");
	const FColor Color = Level == 2 ? FColor(255, 70, 60) : FColor(255, 220, 90);
	if (Mode == 1)
	{
		DrawCenterText(Text, Canvas->ClipY * 0.22f, Color, true);
	}
	else
	{
		DrawCenterText(Text, Canvas->ClipY * 0.24f, Color, false);
	}
}

void AQLHUD::DrawHUD()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(QLDrawHUD);
	Super::DrawHUD();
	RecordFrame();
	if (!Canvas || !QLCvars::Draw2D())
	{
		return; // cg_draw2D 0: no HUD at all
	}

	const AQLPawn* QLPawn = Cast<AQLPawn>(GetOwningPawn());
	const UQLMovementComponent* Movement = QLPawn ? QLPawn->GetQLMovement() : nullptr;
	const UQLCombatComponent* Combat = QLPawn ? QLPawn->GetCombat() : nullptr;

	DrawFriends(QLPawn);
	DrawCrosshairName(QLPawn);
	DrawPlums(Combat);
	DrawAttackerAndFrag(Combat);
	DrawPowerupMarkers(QLPawn);
	DrawTeamOverlay(QLPawn);
	DrawInputCmds();
	DrawChat();
	DrawVote();
	DrawRace(QLPawn);
	// voice chat: who is talking, the own microphone, a microphone problem
	{
		float VoiceY = Canvas->ClipY * 0.55f;
		if (QLVoice::IsTalking())
		{
			DrawLine(TEXT("VOICE  you are talking"), 12.f, VoiceY, FColor(120, 230, 140));
		}
		for (const FString& Talker : QLVoice::Talkers())
		{
			DrawLine(TEXT("VOICE  ") + QLChat::StripColors(Talker), 12.f, VoiceY, FColor(255, 220, 120));
		}
		if (const FString Problem = QLVoice::Problem(); !Problem.IsEmpty())
		{
			DrawLine(TEXT("VOICE  ") + Problem, 12.f, VoiceY, FColor(255, 120, 100));
		}
	}
	// a map being downloaded from the server (or why it failed)
	if (const FString Download = QLMapDownload::StatusText(); !Download.IsEmpty())
	{
		float DlY = Canvas->ClipY * 0.42f;
		DrawLine(Download, Canvas->ClipX * 0.5f - 260.f, DlY, FColor(255, 220, 120));
	}
	// cg_hudFiles names a HUD whose files are not in baseq3/ui: say so for a while (the built-in HUD is drawn)
	if (FQLQuakeHud::Get().IsMissing() && GetWorld() && GetWorld()->GetTimeSeconds() < 25.f)
	{
		const IConsoleVariable* HudVar = IConsoleManager::Get().FindConsoleVariable(TEXT("cg_hudFiles"));
		float HintY = Canvas->ClipY * 0.16f;
		DrawLine(FString::Printf(TEXT("Your HUD %s is not in the game's baseq3/ui folder: Options -> Import Configs -> add the HUD file (built-in HUD until then)"),
			HudVar ? *HudVar->GetString() : TEXT("")), Canvas->ClipX * 0.5f - 420.f, HintY, FColor(255, 200, 90));
	}
	// r_teleporterFlash: a white flash for a quarter second when the own view jumps (teleporter, spawn)
	if (QLPawn && Movement)
	{
		const FVector Pos = QLPawn->GetActorLocation();
		if (bHaveLastViewPos && FVector::Dist(Pos, LastViewPos) > 160.0 * QL::UnitScale && Movement->GetMoveState().Type == QMove::PmType::Normal)
		{
			TeleportFlashSeconds = FPlatformTime::Seconds();
		}
		LastViewPos = Pos;
		bHaveLastViewPos = true;
		const double Age = FPlatformTime::Seconds() - TeleportFlashSeconds;
		if (QLCvars::TeleporterFlash() && Age < 0.25)
		{
			DrawRect(FLinearColor(1.f, 1.f, 1.f, 0.8f * static_cast<float>(1.0 - Age / 0.25)), 0.f, 0.f, Canvas->ClipX, Canvas->ClipY);
		}
	}
	DrawScreenDamage(Combat);
	if (!Movement || Movement->GetMoveState().Type != QMove::PmType::Dead || QLCvars::ForceDrawCrosshair())
	{
		DrawCrosshair(Combat);
	}
	// cg_damageIndicator: a red mark on a circle around the crosshair, towards the source of the last hit
	FVector From = FVector::ZeroVector;
	const float DirAlpha = (Combat && Movement && QLCvars::DamageIndicator()) ? Combat->GetDamageDirection(From) : 0.f;
	if (DirAlpha > 0.f)
	{
		const float Relative = FMath::DegreesToRadians(FMath::RadiansToDegrees(FMath::Atan2(From.Y, From.X)) - Movement->GetViewRotation().Yaw);
		const float Radius = 90.f;
		const float PX = Canvas->ClipX * 0.5f + FMath::Sin(Relative) * Radius;
		const float PY = Canvas->ClipY * 0.5f - FMath::Cos(Relative) * Radius;
		DrawRect(FLinearColor(1.f, 0.1f, 0.1f, 0.8f * DirAlpha), PX - 7.f, PY - 7.f, 14.f, 14.f);
	}
	// the player's Quake Live HUD (cg_hudFiles) draws health, armor, ammo, scores, timers, the kill feed ...;
	// the built-in parts it covers are left out
	const bool bQuakeHud = FQLQuakeHud::Get().IsActive();
	// a spectator following someone (or out in a round mode) sees that player's health, armor, weapon and ammo, like
	// Quake Live
	const AQLPawn* Watched = Movement ? Movement->GetWatchedPawn() : nullptr;
	const UQLMovementComponent* StatusMovement = Watched && Watched->GetCombat() ? Watched->GetQLMovement() : Movement;
	const UQLCombatComponent* StatusCombat = Watched && Watched->GetCombat() ? Watched->GetCombat() : Combat;
	if (bQuakeHud)
	{
		FQLQuakeHud::Get().Draw(Canvas, BuildQuakeHudState(StatusMovement, StatusCombat));
	}
	if (StatusMovement && StatusCombat && QLCvars::DrawStatus())
	{
		DrawStatus(StatusMovement, StatusCombat, bQuakeHud);
	}
	// the kill feed: the Quake Live HUD's own, or the built-in one in Quake Live's style; other messages as text
	bool bObitsDrawn = bQuakeHud && FQLQuakeHud::Get().Draws(TEXT("CG_PLAYER_OBIT"));
	if (!bObitsDrawn)
	{
		bObitsDrawn = FQLQuakeHud::Get().DrawBuiltInObits(Canvas, BuildQuakeHudState(Movement, Combat));
	}
	DrawObituaries(bObitsDrawn);
	DrawMatch(bQuakeHud);
	if (Movement)
	{
		DrawAmmoWarning(Movement);
	}

	float Y = 20.f;
	if (QLCvars::DrawFps() && FrameTimeSum > 0.0)
	{
		DrawLine(FString::Printf(TEXT("%.0f fps"), FrameTimes.Num() * 1000.0 / FrameTimeSum), Canvas->ClipX - 90.f, Y, FColor::White);
	}
	if (!Movement)
	{
		return;
	}
	if (QLCvars::DrawSpeed())
	{
		DrawSpeed(Watched && Watched->GetQLMovement() ? Watched->GetQLMovement() : Movement);
	}
	// the debug lines start below the kill feed (top left, like Quake Live's)
	Y = FMath::Max(20.f, FQLQuakeHud::Get().GetObitBottom());
	if (QLCvars::DebugMove())
	{
		DrawDebugMove(Movement, Y);
	}
	if (QLCvars::DrawLatency())
	{
		DrawLatency(Movement, Y);
	}
	if (QLCvars::NetGraph())
	{
		DrawNetGraph(Movement, Y);
	}
	DrawLagometer(Movement);
}

void AQLHUD::DrawScreenDamage(const UQLCombatComponent* Combat)
{
	if (!Combat)
	{
		return;
	}
	// the whole screen flashes (cg_damageFlash opacity, cg_damageFlashColor), fading in 0.35 s
	bool bOff = false;
	const float Flash = Combat->GetDamageFlash() * QLCvars::DamageFlash();
	if (Flash > 0.f)
	{
		FLinearColor Color = QLCvars::ParseColor(QLCvars::DamageFlashColor(), bOff);
		if (!bOff)
		{
			Color.A = Flash;
			DrawRect(Color, 0.f, 0.f, Canvas->ClipX, Canvas->ClipY);
		}
	}
	// Quake Live's hit cue (viewDamageBlend, gfx/damage/damage_screen): a big soft blot 8 u in front of the eye,
	// shifted up to 8 u toward where the hit came from, its radius 3 x the kick (15..30 u), fading in 0.5 s;
	// tinted by cg_screenDamage (own damage cg_screenDamage_Self, teammates cg_screenDamage_Team)
	float X = 0.f, Y = 0.f, Size = 0.f;
	uint8 Kind = 0;
	const float Fade = Combat->GetScreenDamage(X, Y, Size, Kind);
	if (Fade <= 0.f)
	{
		return;
	}
	const FString ColorCvar = Kind == 1 ? QLCvars::ScreenDamageSelf() : (Kind == 2 ? QLCvars::ScreenDamageTeam() : QLCvars::ScreenDamage());
	FLinearColor Color = QLCvars::ParseColor(ColorCvar, bOff);
	if (bOff)
	{
		return;
	}
	Color.A = (Kind == 2 ? QLCvars::ScreenDamageAlphaTeam() : QLCvars::ScreenDamageAlpha()) * Fade;
	// with the gibs DLC and cg_blood: Quake Live's blood version (viewBloodBlend, dlc_gibs/blood_screen); an empty
	// image (the XL pack has one) keeps the plain cue
	UTexture2D* Texture = QLCvars::Blood() ? FQLQuakeAssets::Get().LoadQuakeImage(TEXT("dlc_gibs/blood_screen"), true) : nullptr;
	if (!Texture || Texture->GetSizeX() < 16)
	{
		Texture = FQLQuakeAssets::Get().LoadQuakeImage(TEXT("gfx/damage/damage_screen"), true);
	}
	if (!Texture)
	{
		DrawRect(FLinearColor(Color.R, Color.G, Color.B, Color.A * 0.3f), 0.f, 0.f, Canvas->ClipX, Canvas->ClipY);
		return;
	}
	// the view's half width at 8 u in front of the eye: 8 * tan(fov / 2)
	const float HalfFov = FMath::DegreesToRadians(FMath::Clamp(PlayerOwner && PlayerOwner->PlayerCameraManager ? PlayerOwner->PlayerCameraManager->GetFOVAngle() : 100.f, 30.f, 170.f) * 0.5f);
	const float PixelsPerUnit = Canvas->ClipX * 0.5f / (8.f * FMath::Tan(HalfFov));
	// Quake III's radius (3 x the kick at 8 u) is wider than the view: the image's middle filled the screen as a
	// grey veil with an edge; a third of it shows the blot itself
	const float Radius = Size * 0.9f * PixelsPerUnit;
	const float CX = Canvas->ClipX * 0.5f + X * 8.f * PixelsPerUnit;
	const float CY = Canvas->ClipY * 0.5f - Y * 8.f * PixelsPerUnit;
	DrawTexture(Texture, CX - Radius, CY - Radius, Radius * 2.f, Radius * 2.f, 0.f, 0.f, 1.f, 1.f, Color, BLEND_Translucent);
}

namespace
{
	// Quake Live's crosshair color bar (cg_crosshairColor 1-26): around the hue circle from red, then white and grey
	FLinearColor CrosshairPalette(int32 Index)
	{
		if (Index >= 26)
		{
			return FLinearColor(0.5f, 0.5f, 0.5f);
		}
		if (Index == 25)
		{
			return FLinearColor::White;
		}
		static const float Anchors[][2] = { { 1.f, 0.f }, { 4.f, 30.f }, { 7.f, 60.f }, { 10.f, 90.f }, { 13.f, 120.f }, { 16.f, 180.f }, { 19.f, 240.f },
			{ 22.f, 280.f }, { 24.f, 320.f } };
		float Hue = 0.f;
		for (int32 I = 0; I + 1 < UE_ARRAY_COUNT(Anchors); ++I)
		{
			if (Index >= Anchors[I][0] && Index <= Anchors[I + 1][0])
			{
				Hue = FMath::GetMappedRangeValueClamped(FVector2f(Anchors[I][0], Anchors[I + 1][0]), FVector2f(Anchors[I][1], Anchors[I + 1][1]), static_cast<float>(Index));
			}
		}
		return FLinearColor(Hue, 1.f, 1.f).HSVToLinearRGB();
	}
}

void AQLHUD::DrawCrosshair(const UQLCombatComponent* Combat)
{
	// cg_crosshairX / Y move it (640x480 pixels)
	const FVector2D Offset = QLCvars::CrosshairOffset() * (Canvas->ClipY / 480.f);
	const float CX = Canvas->ClipX * 0.5f + static_cast<float>(Offset.X);
	const float CY = Canvas->ClipY * 0.5f + static_cast<float>(Offset.Y);
	// cg_drawCrosshair 1-29: Quake Live's crosshair image, cg_crosshairSize at 480 lines, the color bar color;
	// on a hit (cg_crosshairHitStyle) the hit color and / or a pulse for cg_crosshairHitTime
	const int32 Style = QLCvars::DrawCrosshair();
	if (Style == 0)
	{
		return;
	}
	if (UTexture2D* Image = FQLQuakeAssets::Get().LoadQuakeImage(FString::Printf(TEXT("gfx/2d/crosshair%d"), Style), true))
	{
		const double SinceHit = Combat ? FPlatformTime::Seconds() - Combat->GetLastHitSeconds() : 1000.0;
		const float HitTime = QLCvars::CrosshairHitSeconds();
		const float HitPart = SinceHit < HitTime ? 1.f - static_cast<float>(SinceHit / HitTime) : 0.f;
		const int32 HitStyle = QLCvars::CrosshairHitStyle();
		const bool bColorFlash = HitStyle == 1 || HitStyle == 2 || HitStyle == 7 || HitStyle == 8;
		const bool bPulse = HitStyle >= 6;
		const float Brightness = QLCvars::CrosshairBrightness();
		FLinearColor Color = CrosshairPalette(QLCvars::CrosshairColor()) * Brightness;
		// cg_crosshairHealth: white above 66 health, yellow above 25, red below (Quake III)
		if (QLCvars::CrosshairHealth() && Combat)
		{
			const int32 Health = Combat->GetHealth();
			Color = (Health > 66 ? FLinearColor::White : (Health > 25 ? FLinearColor(1.f, 1.f, 0.f) : FLinearColor(1.f, 0.f, 0.f))) * Brightness;
		}
		if (bColorFlash && HitPart > 0.f)
		{
			Color = FMath::Lerp(Color, CrosshairPalette(QLCvars::CrosshairHitColor()) * Brightness, HitPart > 0.f ? 1.f : 0.f);
		}
		Color.A = 1.f;
		// cg_crosshairPulse: an item pickup makes it bigger for a moment (Quake III: 1.5 times, back in 0.2 s)
		double PickupAge = 1000.0;
		if (Combat)
		{
			Combat->GetPickupText(PickupAge);
		}
		const float PickupPulse = (QLCvars::CrosshairPulse() && PickupAge < 0.2) ? 1.f + 0.5f * static_cast<float>(1.0 - PickupAge / 0.2) : 1.f;
		const float Size = QLCvars::CrosshairSize() * Canvas->ClipY / 480.f * (bPulse ? 1.f + 0.5f * HitPart : 1.f) * PickupPulse;
		DrawTexture(Image, FMath::RoundToFloat(CX - Size * 0.5f), FMath::RoundToFloat(CY - Size * 0.5f), Size, Size, 0.f, 0.f, 1.f, 1.f, Color, BLEND_Translucent);
		return;
	}
	// hit indicator: the crosshair turns red for a moment when the server confirms a hit
	const float Hit = Combat ? Combat->GetHitMarker() : 0.f;
	const FLinearColor Color = FMath::Lerp(FLinearColor(0.2f, 1.f, 0.2f, 1.f), FLinearColor(1.f, 0.15f, 0.15f, 1.f), Hit);
	const float Gap = 2.f + 2.f * Hit;
	DrawRect(Color, CX - 1.f, CY - 5.f - Gap, 2.f, 5.f);
	DrawRect(Color, CX - 1.f, CY + Gap, 2.f, 5.f);
	DrawRect(Color, CX - 5.f - Gap, CY - 1.f, 5.f, 2.f);
	DrawRect(Color, CX + Gap, CY - 1.f, 5.f, 2.f);
}

namespace
{
	FString Clock(double Seconds)
	{
		const int32 Total = FMath::Max(0, FMath::CeilToInt32(Seconds));
		return FString::Printf(TEXT("%d:%02d"), Total / 60, Total % 60);
	}

	FString Ordinal(int32 N)
	{
		const int32 Teen = N % 100;
		const TCHAR* Suffix = (Teen >= 11 && Teen <= 13) ? TEXT("th") : (N % 10 == 1 ? TEXT("st") : (N % 10 == 2 ? TEXT("nd") : (N % 10 == 3 ? TEXT("rd") : TEXT("th"))));
		return FString::Printf(TEXT("%d%s"), N, Suffix);
	}

	// the players of the match, highest score first
	TArray<const AQLPlayerState*> Ranked(const AGameStateBase* GameState)
	{
		TArray<const AQLPlayerState*> Out;
		for (const APlayerState* State : GameState->PlayerArray)
		{
			if (const AQLPlayerState* QLState = Cast<AQLPlayerState>(State))
			{
				Out.Add(QLState);
			}
		}
		const AQLGameState* QLState = Cast<AQLGameState>(GameState);
		if (QLState && QLState->IsRace())
		{
			// race: the best time first, players without a time last
			Out.Sort([](const AQLPlayerState& A, const AQLPlayerState& B)
			{
				const double TA = A.RaceBest > 0.0 ? A.RaceBest : 1.0e12, TB = B.RaceBest > 0.0 ? B.RaceBest : 1.0e12;
				return TA < TB;
			});
			return Out;
		}
		Out.Sort([](const AQLPlayerState& A, const AQLPlayerState& B) { return A.GetScore() > B.GetScore(); });
		return Out;
	}

	const TCHAR* MedalIcon(EQLAnnounce Line)
	{
		switch (Line)
		{
		case EQLAnnounce::Excellent: return TEXT("menu/medals/medal_excellent");
		case EQLAnnounce::Impressive: return TEXT("menu/medals/medal_impressive");
		case EQLAnnounce::Humiliation: return TEXT("menu/medals/medal_gauntlet");
		case EQLAnnounce::Perfect: return TEXT("menu/medals/medal_perfect");
		case EQLAnnounce::FirstFrag: return TEXT("menu/medals/medal_firstfrag");
		case EQLAnnounce::Midair: return TEXT("menu/medals/medal_midair");
		case EQLAnnounce::Assist: return TEXT("menu/medals/medal_assist");
		case EQLAnnounce::Defense: return TEXT("menu/medals/medal_defense");
		default: return nullptr;
		}
	}
}

void AQLHUD::DrawMatch(bool bQuakeHud)
{
	const AQLGameState* GameState = GetWorld() ? GetWorld()->GetGameState<AQLGameState>() : nullptr;
	const AQLPlayerController* PC = Cast<AQLPlayerController>(PlayerOwner);
	if (!GameState || !PC)
	{
		return;
	}
	const double ServerNow = GameState->GetServerWorldTimeSeconds();
	const EQLMatchState State = GameState->GetMatchState();
	UFont* Medium = GEngine->GetMediumFont();
	const AQLPlayerState* Own = PC->GetPlayerState<AQLPlayerState>();

	// the clock and the state of the match (top center)
	FString Top;
	FColor TopColor = FColor::White;
	switch (State)
	{
	case EQLMatchState::Warmup:
		Top = GameState->IsWaitingForPlayers() ? FString::Printf(TEXT("%s WARMUP   waiting for players"), *GameState->GetFactoryName())
			: FString::Printf(TEXT("%s WARMUP   %s   ready %d / %d"), *GameState->GetFactoryName(), (Own && Own->bReady) ? TEXT("you are ready") : TEXT("F3 = ready"),
				GameState->GetReadyPlayers(), GameState->GetNeededReady());
		TopColor = FColor(255, 220, 120);
		break;
	case EQLMatchState::Countdown:
		Top = FString::Printf(TEXT("Match begins in %d"), FMath::Max(1, FMath::CeilToInt32(GameState->GetPhaseEnd() - ServerNow)));
		TopColor = FColor(255, 220, 120);
		break;
	case EQLMatchState::Playing:
		if (GameState->IsRoundMode() && GameState->IsTeamMode())
		{
			// Clan Arena: round, team round wins, players alive and health + armor per team, round time
			const EQLRoundPhase Phase = GameState->GetRoundPhase();
			Top = FString::Printf(TEXT("RED %d - %d BLUE   "), GameState->GetTeamScore(1), GameState->GetTeamScore(2));
			Top += Phase == EQLRoundPhase::Countdown
				? FString::Printf(TEXT("Round %d begins in %d"), GameState->GetRoundNumber(), FMath::Max(1, FMath::CeilToInt32(GameState->GetRoundPhaseEnd() - ServerNow)))
				: FString::Printf(TEXT("Round %d   alive %d : %d   health %d : %d"), GameState->GetRoundNumber(), GameState->GetTeamAlive(1), GameState->GetTeamAlive(2),
					GameState->GetTeamHealth(1), GameState->GetTeamHealth(2));
			if (Phase == EQLRoundPhase::Fight && GameState->GetRoundPhaseEnd() > 0.0)
			{
				Top += TEXT("   ") + Clock(GameState->GetRoundPhaseEnd() - ServerNow);
			}
		}
		else if (GameState->IsRoundMode())
		{
			// Battle Royale: round, players alive, the last-two penalty
			const EQLRoundPhase Phase = GameState->GetRoundPhase();
			Top = Phase == EQLRoundPhase::Countdown
				? FString::Printf(TEXT("Round %d begins in %d"), GameState->GetRoundNumber(), FMath::Max(1, FMath::CeilToInt32(GameState->GetRoundPhaseEnd() - ServerNow)))
				: FString::Printf(TEXT("Round %d   %d alive   %s"), GameState->GetRoundNumber(), GameState->GetAlivePlayers(), *Clock(ServerNow - GameState->GetMatchStart()));
			if (GameState->GetLast2NextHit() > 0.0)
			{
				Top += FString::Printf(TEXT("   last two: penalty in %d s"), FMath::Max(0, FMath::CeilToInt32(GameState->GetLast2NextHit() - ServerNow)));
				TopColor = FColor(255, 160, 80);
			}
		}
		else if (GameState->IsSuddenDeath())
		{
			Top = FString::Printf(TEXT("%s   SUDDEN DEATH"), *Clock(ServerNow - GameState->GetMatchStart()));
			TopColor = FColor(255, 90, 90);
		}
		else if (GameState->GetPhaseEnd() > 0.0)
		{
			Top = QLCvars::LevelTimerCountsDown() ? Clock(GameState->GetPhaseEnd() - ServerNow) : Clock(ServerNow - GameState->GetMatchStart());
			if (GameState->GetOvertimePeriods() > 0)
			{
				Top += TEXT("   OVERTIME");
				TopColor = FColor(255, 160, 80);
			}
		}
		else
		{
			Top = Clock(ServerNow - GameState->GetMatchStart());
		}
		break;
	case EQLMatchState::Intermission:
		Top = GameState->GetWinner() == TEXT("Draw") ? FString(TEXT("Draw")) : GameState->GetWinner() + TEXT(" wins the match");
		TopColor = FColor(255, 230, 140);
		break;
	}
	// TDM and CTF: the team scores in front of the clock
	if (State == EQLMatchState::Playing && GameState->IsTeamMode() && !GameState->IsRoundMode())
	{
		Top = FString::Printf(TEXT("RED %d - %d BLUE   "), GameState->GetTeamScore(1), GameState->GetTeamScore(2)) + Top;
	}
	// a Quake Live HUD has its own clock and round display during the match
	if (bQuakeHud && State == EQLMatchState::Playing)
	{
		Top.Reset();
	}
	DrawCenterText(Top, 14.f, TopColor, State == EQLMatchState::Intermission);
	// CTF: where the flags are (a Quake Live HUD has its flag icons) and a hint for the carrier
	FString FlagText[2];
	const AQLPawn* OwnPawn = PlayerOwner ? Cast<AQLPawn>(PlayerOwner->GetPawn()) : nullptr;
	const AQLFlag* OwnFlag = nullptr;
	for (TActorIterator<AQLFlag> It(GetWorld()); It; ++It)
	{
		const AQLFlag* Flag = *It;
		const bool bRed = Flag->GetTeam() == EQLTeam::Red;
		FString Where;
		switch (Flag->GetState())
		{
		case EQLFlagState::AtBase:
			Where = TEXT("at base");
			break;
		case EQLFlagState::Carried:
			Where = Flag->GetCarrier() ? FString::Printf(TEXT("taken by %s"), *Flag->GetCarrier()->GetDisplayName()) : FString(TEXT("taken"));
			break;
		case EQLFlagState::Dropped:
			Where = FString::Printf(TEXT("dropped, back in %d s"), FMath::Max(0, FMath::CeilToInt32(Flag->GetDroppedTime() + QLCvars::FlagReturnTime() - ServerNow)));
			break;
		}
		FlagText[bRed ? 0 : 1] = FString::Printf(TEXT("%s flag %s"), bRed ? TEXT("Red") : TEXT("Blue"), *Where);
		if (OwnPawn && Flag->GetCarrier() == OwnPawn)
		{
			OwnFlag = Flag;
		}
	}
	if (!bQuakeHud && (!FlagText[0].IsEmpty() || !FlagText[1].IsEmpty()) && State != EQLMatchState::Intermission)
	{
		DrawCenterText(FlagText[0] + TEXT("      ") + FlagText[1], 36.f, FColor(225, 225, 240), false);
	}
	if (OwnFlag)
	{
		DrawCenterText(FString::Printf(TEXT("You have the %s flag - bring it to your base!"), OwnFlag->GetTeam() == EQLTeam::Red ? TEXT("RED") : TEXT("BLUE")),
			Canvas->ClipY * 0.7f, FColor(255, 230, 120), false);
	}

	// Duel (top right): both players with their scores, the own line highlighted (the queue sees it too)
	if (GameState->IsDuel() && (State == EQLMatchState::Playing || State == EQLMatchState::Intermission) && !bQuakeHud)
	{
		const TArray<const AQLPlayerState*> Duelists = Ranked(GameState).FilterByPredicate([](const AQLPlayerState* S) { return !S->bQueued; });
		for (int32 I = 0; I < FMath::Min(2, Duelists.Num()); ++I)
		{
			Canvas->SetDrawColor(Duelists[I] == Own ? FColor(255, 230, 140) : FColor::White);
			Canvas->DrawText(Medium, FString::Printf(TEXT("%3d   %s"), FMath::RoundToInt32(Duelists[I]->GetScore()), *Duelists[I]->GetPlayerName()),
				Canvas->ClipX - 300.f, 46.f + I * 24.f, 1.f, 1.f);
		}
	}

	// rank and leader (top right): "2nd place with 12", the leader's score, the fraglimit
	if (Own && (State == EQLMatchState::Playing || State == EQLMatchState::Intermission) && !GameState->IsTeamMode() && !GameState->IsDuel() && !bQuakeHud)
	{
		const TArray<const AQLPlayerState*> Players = Ranked(GameState);
		const int32 MyScore = FMath::RoundToInt32(Own->GetScore());
		const int32 Better = Players.FilterByPredicate([MyScore](const AQLPlayerState* S) { return FMath::RoundToInt32(S->GetScore()) > MyScore; }).Num();
		const bool bTied = Players.FilterByPredicate([MyScore](const AQLPlayerState* S) { return FMath::RoundToInt32(S->GetScore()) == MyScore; }).Num() > 1;
		const int32 Leader = Players.Num() > 0 ? FMath::RoundToInt32(Players[0]->GetScore()) : MyScore;
		const FString Rank = GameState->IsRoundMode()
			? FString::Printf(TEXT("%s%s place with %d of %d round wins"), bTied ? TEXT("Tied for ") : TEXT(""), *Ordinal(Better + 1), MyScore, GameState->GetWinRounds())
			: FString::Printf(TEXT("%s%s place with %d"), bTied ? TEXT("Tied for ") : TEXT(""), *Ordinal(Better + 1), MyScore);
		Canvas->SetDrawColor(Better == 0 ? FColor(255, 230, 140) : FColor::White);
		Canvas->DrawText(Medium, Rank, Canvas->ClipX - 300.f, 46.f, 1.f, 1.f);
		Canvas->SetDrawColor(FColor(200, 200, 200));
		// the fraglimit counts frags (the score also has the damage points)
		int32 LeaderFrags = Own->Frags;
		for (const AQLPlayerState* S : Players)
		{
			LeaderFrags = FMath::Max(LeaderFrags, S->Frags);
		}
		Canvas->DrawText(Medium, GameState->GetFragLimit() > 0 && !GameState->IsRoundMode() ? FString::Printf(TEXT("leader %d frags   fraglimit %d"), LeaderFrags, GameState->GetFragLimit())
			: FString::Printf(TEXT("leader %d"), Leader), Canvas->ClipX - 300.f, 70.f, 1.f, 1.f);
	}

	// round modes: out of this round / in the queue / watching someone
	if (GameState->IsRoundMode() && State == EQLMatchState::Playing)
	{
		const AQLPawn* Pawn = Cast<AQLPawn>(GetOwningPawn());
		const UQLMovementComponent* Movement = Pawn ? Pawn->GetQLMovement() : nullptr;
		if (Own && Own->bQueued && Own->QueuePosition == 0)
		{
			DrawCenterText(TEXT("In the queue: you play from the next round on"), Canvas->ClipY * 0.72f, FColor(255, 220, 120), false);
		}
		else if (Movement && Movement->GetMoveState().Type == QMove::PmType::Dead)
		{
			const AQLPawn* Followed = Movement->GetFollowTarget();
			DrawCenterText(Followed ? FString::Printf(TEXT("You are out - watching %s"), *Followed->GetDisplayName()) : FString(TEXT("You are out until the next round")),
				Canvas->ClipY * 0.72f, FColor(255, 220, 120), false);
		}
	}

	// Duel: your place in the queue
	if (Own && Own->QueuePosition > 0)
	{
		DrawCenterText(FString::Printf(TEXT("Duel queue: you are number %d"), Own->QueuePosition), Canvas->ClipY * 0.72f, FColor(255, 220, 120), false);
	}

	// spectators: whom you follow, and how to switch
	{
		const AQLPawn* Pawn = Cast<AQLPawn>(GetOwningPawn());
		const UQLMovementComponent* Movement = Pawn ? Pawn->GetQLMovement() : nullptr;
		if (Movement && Movement->IsSpectator())
		{
			const AQLPawn* Followed = Movement->GetFollowTarget();
			DrawCenterText(Followed ? FString::Printf(TEXT("Following %s   (Fire = next player, Jump = free camera)"), *Followed->GetDisplayName())
				: FString(TEXT("Spectator   (Fire = follow a player)")), Canvas->ClipY * 0.72f + 28.f, FColor(200, 200, 200), false);
		}
	}

	// announcer text ("FIGHT!", "Excellent", "1 frag left") in the middle for 1.5 s, with the medal
	double AnnounceTime = 0.0;
	const FString& Announce = GameState->GetAnnounceText(AnnounceTime);
	const double Age = FPlatformTime::Seconds() - AnnounceTime;
	if (!Announce.IsEmpty() && Age < 1.5)
	{
		const uint8 Alpha = static_cast<uint8>(255.0 * FMath::Clamp(1.5 - Age, 0.0, 1.0));
		DrawCenterText(Announce, Canvas->ClipY * 0.25f, FColor(255, 240, 200, Alpha), true);
	}
	double MedalTime = 0.0;
	const EQLAnnounce Personal = PC->GetLastPersonal(MedalTime);
	if (FPlatformTime::Seconds() - MedalTime < 2.0 && QLCvars::DrawRewards())
	{
		DrawIcon(MedalIcon(Personal), Canvas->ClipX * 0.5f - 32.f, Canvas->ClipY * 0.25f - 72.f, 64.f);
	}

	if (State == EQLMatchState::Intermission || PC->IsScoreboardHeld())
	{
		DrawScoreboard();
	}
}

void AQLHUD::DrawScoreboard()
{
	const AQLGameState* GameState = GetWorld() ? GetWorld()->GetGameState<AQLGameState>() : nullptr;
	if (!GameState)
	{
		return;
	}
	TArray<const AQLPlayerState*> Players = Ranked(GameState);
	if (GameState->IsTeamMode())
	{
		Players.StableSort([](const AQLPlayerState& A, const AQLPlayerState& B) { return static_cast<uint8>(A.Team) < static_cast<uint8>(B.Team); });
	}
	// the queue at the bottom, next one first
	Players.StableSort([](const AQLPlayerState& A, const AQLPlayerState& B)
	{
		return A.bQueued != B.bQueued ? !A.bQueued : (A.bQueued && A.QueuePosition < B.QueuePosition);
	});
	const double ServerNow = GameState->GetServerWorldTimeSeconds();
	UFont* Font = GEngine->GetMediumFont();
	if (GameState->IsTeamMode())
	{
		DrawTeamScoreboard(Players);
		return;
	}
	const float Width = 980.f;
	const float Row = 26.f;
	const float X = Canvas->ClipX * 0.5f - Width * 0.5f;
	float Y = Canvas->ClipY * 0.3f;
	DrawRect(FLinearColor(0.f, 0.f, 0.f, 0.6f), X - 12.f, Y - 10.f, Width + 24.f, Row * (Players.Num() + 1) + 20.f);
	// name, score, damage given / taken, ping, time, kills, deaths, accuracy, leech, medals (score and damage first)
	const float Columns[] = { 0.f, 290.f, 360.f, 490.f, 550.f, 610.f, 660.f, 710.f, 780.f, 850.f };
	const TCHAR* const Titles[] = { TEXT("Name"), GameState->IsRace() ? TEXT("Best") : GameState->IsRoundMode() ? TEXT("Wins") : TEXT("Score"), TEXT("Dmg +/-"), TEXT("Ping"),
		TEXT("Time"), TEXT("K"), TEXT("D"), TEXT("Acc"), TEXT("Leech"), TEXT("Medals") };
	Canvas->SetDrawColor(FColor(255, 220, 120));
	for (int32 C = 0; C < UE_ARRAY_COUNT(Columns); ++C)
	{
		Canvas->DrawText(Font, Titles[C], X + Columns[C], Y, 1.f, 1.f);
	}
	const APlayerState* Own = PlayerOwner ? PlayerOwner->PlayerState.Get() : nullptr;
	for (const AQLPlayerState* S : Players)
	{
		Y += Row;
		if (S->Team == EQLTeam::Red || S->Team == EQLTeam::Blue)
		{
			DrawRect(S->Team == EQLTeam::Red ? FLinearColor(1.f, 0.1f, 0.1f, 0.18f) : FLinearColor(0.15f, 0.3f, 1.f, 0.2f), X - 6.f, Y - 2.f, Width + 12.f, Row);
		}
		if (S == Own)
		{
			DrawRect(FLinearColor(1.f, 1.f, 1.f, 0.12f), X - 6.f, Y - 2.f, Width + 12.f, Row);
		}
		int32 Medals = 0;
		for (int32 M = 0; M < static_cast<int32>(EQLMedal::Count); ++M)
		{
			Medals += S->GetMedalCount(static_cast<EQLMedal>(M));
		}
		const FString Plain = QLChat::StripColors(S->GetPlayerName());
		const FString Name = !S->bQueued ? Plain
			: (S->QueuePosition > 0 ? FString::Printf(TEXT("%s  (queue %d)"), *Plain, S->QueuePosition) : Plain + TEXT("  (next round)"));
		const FString Cells[] = {
			Name, GameState->IsRace() ? (S->RaceBest > 0.0 ? FString::Printf(TEXT("%.3f"), S->RaceBest / 1000.0) : FString(TEXT("-")))
				: FString::FromInt(FMath::RoundToInt32(S->GetScore())), FString::Printf(TEXT("%d / %d"), S->DamageGiven, S->DamageTaken),
			S->IsABot() ? FString(TEXT("BOT")) : FString::FromInt(FMath::RoundToInt32(S->GetPingInMilliseconds())),
			FString::FromInt(FMath::Max(0, FMath::FloorToInt32((ServerNow - S->JoinTime) / 60.0))), FString::FromInt(S->Kills), FString::FromInt(S->Deaths),
			FString::Printf(TEXT("%d%%"), S->GetAccuracy()), FString::FromInt(S->Leeched),
			FString::Printf(TEXT("E%d I%d H%d M%d"), S->GetMedalCount(EQLMedal::Excellent), S->GetMedalCount(EQLMedal::Impressive),
				S->GetMedalCount(EQLMedal::Humiliation), S->GetMedalCount(EQLMedal::Midair))
				+ (S->GetMedalCount(EQLMedal::Capture) + S->GetMedalCount(EQLMedal::Assist) + S->GetMedalCount(EQLMedal::Defense) > 0
					? FString::Printf(TEXT("  C%d A%d D%d"), S->GetMedalCount(EQLMedal::Capture), S->GetMedalCount(EQLMedal::Assist), S->GetMedalCount(EQLMedal::Defense))
					: FString()),
		};
		Canvas->SetDrawColor(S->bQueued ? FColor(160, 160, 160)
			: (S->bReady && GameState->GetMatchState() == EQLMatchState::Warmup ? FColor(140, 255, 140) : FColor::White));
		for (int32 C = 0; C < UE_ARRAY_COUNT(Columns); ++C)
		{
			Canvas->DrawText(Font, Cells[C], X + Columns[C], Y, 1.f, 1.f);
		}
	}
}

void AQLHUD::DrawTeamScoreboard(const TArray<const AQLPlayerState*>& Players)
{
	// team modes: red on the left, blue on the right (each sorted by score), the team score on top; spectators and the
	// queue below in the middle
	const AQLGameState* GameState = GetWorld()->GetGameState<AQLGameState>();
	UFont* Font = GEngine->GetMediumFont();
	const APlayerState* Own = PlayerOwner ? PlayerOwner->PlayerState.Get() : nullptr;
	const float Width = 600.f;
	const float Gap = 30.f;
	const float Row = 26.f;
	const float Left = Canvas->ClipX * 0.5f - Width - Gap * 0.5f;
	const float Top = Canvas->ClipY * 0.25f;
	// name, score, damage given, ping, kills, deaths, accuracy (user, 17.11.: score and damage first)
	const float Columns[] = { 0.f, 250.f, 320.f, 400.f, 465.f, 510.f, 555.f };
	const TCHAR* const Titles[] = { TEXT("Name"), TEXT("Score"), TEXT("Dmg"), TEXT("Ping"), TEXT("K"), TEXT("D"), TEXT("Acc") };
	float Bottom = Top;
	for (int32 Side = 0; Side < 2; ++Side)
	{
		const EQLTeam Team = Side == 0 ? EQLTeam::Red : EQLTeam::Blue;
		TArray<const AQLPlayerState*> Members = Players.FilterByPredicate([Team](const AQLPlayerState* S) { return S->Team == Team && !S->bQueued; });
		Members.StableSort([](const AQLPlayerState& A, const AQLPlayerState& B) { return A.GetScore() > B.GetScore(); });
		const float X = Left + Side * (Width + Gap);
		float Y = Top;
		const FLinearColor Tint = Side == 0 ? FLinearColor(1.f, 0.1f, 0.1f, 0.25f) : FLinearColor(0.15f, 0.3f, 1.f, 0.28f);
		DrawRect(FLinearColor(0.f, 0.f, 0.f, 0.6f), X - 12.f, Y - 10.f, Width + 24.f, Row * (Members.Num() + 2) + 20.f);
		DrawRect(Tint, X - 6.f, Y - 4.f, Width + 12.f, Row + 4.f);
		Canvas->SetDrawColor(FColor::White);
		Canvas->DrawText(GEngine->GetMediumFont(), FString::Printf(TEXT("%s   %d"), Side == 0 ? TEXT("RED") : TEXT("BLUE"), GameState->GetTeamScore(Side + 1)),
			X, Y, 1.f, 1.f);
		Y += Row + 4.f;
		Canvas->SetDrawColor(FColor(255, 220, 120));
		for (int32 C = 0; C < UE_ARRAY_COUNT(Columns); ++C)
		{
			Canvas->DrawText(Font, Titles[C], X + Columns[C], Y, 1.f, 1.f);
		}
		for (const AQLPlayerState* S : Members)
		{
			Y += Row;
			DrawRect(Tint * FLinearColor(1.f, 1.f, 1.f, 0.6f), X - 6.f, Y - 2.f, Width + 12.f, Row);
			if (S == Own)
			{
				DrawRect(FLinearColor(1.f, 1.f, 1.f, 0.12f), X - 6.f, Y - 2.f, Width + 12.f, Row);
			}
			const FString Cells[] = {
				QLChat::StripColors(S->GetPlayerName()), FString::FromInt(FMath::RoundToInt32(S->GetScore())), FString::FromInt(S->DamageGiven),
				S->IsABot() ? FString(TEXT("BOT")) : FString::FromInt(FMath::RoundToInt32(S->GetPingInMilliseconds())),
				FString::FromInt(S->Kills), FString::FromInt(S->Deaths), FString::Printf(TEXT("%d%%"), S->GetAccuracy()),
			};
			Canvas->SetDrawColor(S->bReady && GameState->GetMatchState() == EQLMatchState::Warmup ? FColor(140, 255, 140) : FColor::White);
			for (int32 C = 0; C < UE_ARRAY_COUNT(Columns); ++C)
			{
				Canvas->DrawText(Font, Cells[C], X + Columns[C], Y, 1.f, 1.f);
			}
		}
		Bottom = FMath::Max(Bottom, Y + Row);
	}
	// spectators and the queue
	const TArray<const AQLPlayerState*> Others = Players.FilterByPredicate([](const AQLPlayerState* S)
	{
		return S->bQueued || (S->Team != EQLTeam::Red && S->Team != EQLTeam::Blue);
	});
	if (Others.Num() > 0)
	{
		FString Line = TEXT("Spectators: ");
		for (int32 I = 0; I < Others.Num(); ++I)
		{
			Line += (I > 0 ? TEXT(", ") : TEXT("")) + Others[I]->GetPlayerName();
		}
		DrawCenterText(Line, Bottom + 24.f, FColor(180, 180, 180), false);
	}
}

void AQLHUD::DrawCenterText(const FString& Text, float Y, const FColor& Color, bool bLarge)
{
	UFont* Font = bLarge ? GEngine->GetLargeFont() : GEngine->GetMediumFont();
	float W = 0.f, H = 0.f;
	Canvas->StrLen(Font, Text, W, H);
	Canvas->SetDrawColor(FColor(0, 0, 0, Color.A));
	Canvas->DrawText(Font, Text, Canvas->ClipX * 0.5f - W * 0.5f + 1.f, Y + 1.f, 1.f, 1.f);
	Canvas->SetDrawColor(Color);
	Canvas->DrawText(Font, Text, Canvas->ClipX * 0.5f - W * 0.5f, Y, 1.f, 1.f);
}

FQLHudState AQLHUD::BuildQuakeHudState(const UQLMovementComponent* Movement, const UQLCombatComponent* Combat) const
{
	FQLHudState St;
	const AQLGameState* GameState = GetWorld() ? GetWorld()->GetGameState<AQLGameState>() : nullptr;
	const AQLPlayerState* Own = PlayerOwner ? PlayerOwner->GetPlayerState<AQLPlayerState>() : nullptr;
	if (Movement && Combat)
	{
		const QMove::PlayerMoveState& S = Movement->GetMoveState();
		St.Health = Combat->GetHealth();
		St.Armor = Combat->GetArmor();
		St.MaxHealth = Combat->GetMaxHealth();
		St.Weapon = S.Weapon;
		St.Ammo = (S.Weapon > 0 && S.Weapon < QMove::NumWeaponSlots) ? S.Ammo[S.Weapon] : 0;
		St.Powerups = S.Powerups;
		for (int32 I = 0; I < UQLCombatComponent::NumPowerups; ++I)
		{
			St.PowerupSeconds[I] = Combat->GetPowerupSecondsLeft(I);
		}
		St.Holdable = Combat->GetHoldable();
		St.bDead = S.Type == QMove::PmType::Dead;
		St.bSpectator = S.Type == QMove::PmType::Spectator;
	}
	if (!GameState)
	{
		return St;
	}
	// the Quake Live game type from what the server tells everyone (cg_gametype of the HUD files)
	St.bTeamGame = GameState->IsTeamMode();
	St.bRoundMode = GameState->IsRoundMode();
	for (TActorIterator<AQLFlag> It(GetWorld()); It; ++It)
	{
		(It->GetTeam() == EQLTeam::Red ? St.RedFlag : St.BlueFlag) = static_cast<int32>(It->GetState());
	}
	const bool bFlags = St.RedFlag >= 0 || St.BlueFlag >= 0;
	St.GameType = GameState->IsDuel() ? 1 : (St.bTeamGame ? (St.bRoundMode ? 4 : (bFlags ? 5 : 3)) : 0);
	St.Team = Own ? static_cast<int32>(Own->Team) : 0;
	St.RedScore = GameState->GetTeamScore(1);
	St.BlueScore = GameState->GetTeamScore(2);
	St.RedAlive = GameState->GetTeamAlive(1);
	St.BlueAlive = GameState->GetTeamAlive(2);
	St.FragLimit = GameState->GetFragLimit();
	St.Round = GameState->GetRoundNumber();
	St.bOvertime = GameState->GetOvertimePeriods() > 0;
	St.bSuddenDeath = GameState->IsSuddenDeath();
	TArray<int32> Scores;
	for (const APlayerState* State : GameState->PlayerArray)
	{
		Scores.Add(FMath::RoundToInt32(State->GetScore()));
	}
	Scores.Sort([](int32 A, int32 B) { return A > B; });
	St.Score = Own ? FMath::RoundToInt32(Own->GetScore()) : 0;
	St.FirstScore = Scores.Num() > 0 ? Scores[0] : 0;
	St.SecondScore = Scores.Num() > 1 ? Scores[1] : 0;
	St.Rank = 1 + Scores.FilterByPredicate([&St](int32 V) { return V > St.Score; }).Num();
	const double Now = GameState->GetServerWorldTimeSeconds();
	if (GameState->GetMatchState() == EQLMatchState::Playing)
	{
		// cg_levelTimerDirection 1: down to the time limit, 0: the time played
		St.LevelTime = (GameState->GetPhaseEnd() > 0.0 && QLCvars::LevelTimerCountsDown()) ? Clock(GameState->GetPhaseEnd() - Now) : Clock(Now - GameState->GetMatchStart());
		St.RoundTime = GameState->GetRoundPhaseEnd() > 0.0 ? Clock(GameState->GetRoundPhaseEnd() - Now) : St.LevelTime;
	}
	const double RealNow = FPlatformTime::Seconds();
	for (const AQLGameState::FObituary& Entry : GameState->GetObituaries())
	{
		if (Entry.Victim.IsEmpty())
		{
			continue;
		}
		FQLHudState::FObit& Obit = St.Obits.AddDefaulted_GetRef();
		Obit.Killer = Entry.Killer;
		Obit.Victim = Entry.Victim;
		Obit.Weapon = Entry.Weapon;
		Obit.KillerTeam = Entry.KillerTeam;
		Obit.VictimTeam = Entry.VictimTeam;
		Obit.Age = RealNow - Entry.Time;
	}
	return St;
}

void AQLHUD::DrawStatus(const UQLMovementComponent* Movement, const UQLCombatComponent* Combat, bool bQuakeHud)
{
	const QMove::PlayerMoveState& S = Movement->GetMoveState();
	UFont* Large = GEngine->GetLargeFont();
	const float Bottom = Canvas->ClipY - 60.f;

	if (S.Type == QMove::PmType::Dead)
	{
		const AQLPawn* Killer = Combat->GetKiller();
		const AQLPawn* Self = Cast<AQLPawn>(GetOwningPawn());
		const FString By = (Killer && Killer != Self) ? FString::Printf(TEXT("Fragged by %s"), *Killer->GetDisplayName()) : FString(TEXT("You died"));
		DrawCenterText(By, Canvas->ClipY * 0.3f, FColor(255, 80, 80), true);
		const double Since = Combat->GetSecondsSinceDeath();
		DrawCenterText(Since < 1.7 ? FString::Printf(TEXT("respawn in %.1f s"), 1.7 - Since) : FString(TEXT("click to respawn")),
			Canvas->ClipY * 0.3f + 40.f, FColor::White, false);
	}
	if (S.Type == QMove::PmType::Spectator)
	{
		DrawCenterText(TEXT("SPECTATOR - type 'join' to play"), Canvas->ClipY * 0.3f, FColor::White, false);
		return;
	}

	// the weapon bar and the pickup message stay; the Quake Live HUD has the numbers and icons
	const float BarY = Bottom - 34.f;
	if (bQuakeHud)
	{
		// above the Quake Live HUD's numbers (they start at 86 % of the height)
		DrawWeaponBar(S, Canvas->ClipY * 0.84f - 30.f * FMath::Max(Canvas->ClipY / 1080.f, 0.6f));
		double Age = 0.0;
		const FString& Picked = Combat->GetPickupText(Age);
		if (!Picked.IsEmpty() && Age < 2.0 && QLCvars::DrawItemPickups())
		{
			DrawCenterText(Picked, BarY - 34.f, FColor(255, 255, 210), false);
		}
		return;
	}

	// health (red low, white normal, blue above the maximum) and armor
	const int32 Health = Combat->GetHealth();
	const int32 Max = Combat->GetMaxHealth();
	const FColor HealthColor = Health > Max ? FColor(110, 170, 255) : (Health <= Max / 4 ? FColor(255, 60, 60) : FColor::White);
	constexpr float IconSize = 30.f;
	const float IconY = Bottom + 3.f;
	DrawIcon(Health > Max ? TEXT("icons/iconh_mega") : TEXT("icons/iconh_yellow"), Canvas->ClipX * 0.5f - 160.f - IconSize - 6.f, IconY, IconSize);
	Canvas->SetDrawColor(HealthColor);
	Canvas->DrawText(Large, FString::Printf(TEXT("%d"), FMath::Max(Health, 0)), Canvas->ClipX * 0.5f - 160.f, Bottom, 1.6f, 1.6f);
	const int32 Armor = Combat->GetArmor();
	DrawIcon(Armor > 100 ? TEXT("icons/iconr_red") : TEXT("icons/iconr_yellow"), Canvas->ClipX * 0.5f + 100.f - IconSize - 6.f, IconY, IconSize,
		Armor > 0 ? 1.f : 0.35f);
	Canvas->SetDrawColor(FColor(255, 220, 90));
	Canvas->DrawText(Large, FString::Printf(TEXT("%d"), Armor), Canvas->ClipX * 0.5f + 100.f, Bottom, 1.6f, 1.6f);

	// ammo of the current weapon (infinite = "inf")
	if (S.Weapon > 0 && S.Weapon < QMove::NumWeaponSlots)
	{
		const int16 Ammo = S.Ammo[S.Weapon];
		DrawIcon(AmmoIcons[FMath::Min<int32>(S.Weapon, 8)], Canvas->ClipX * 0.5f - 30.f - IconSize - 6.f, IconY, IconSize);
		const FString AmmoText = Ammo < 0 ? FString(TEXT("inf")) : FString::Printf(TEXT("%d"), Ammo);
		Canvas->SetDrawColor(Ammo == 0 ? FColor(255, 60, 60) : FColor::White);
		Canvas->DrawText(Large, AmmoText, Canvas->ClipX * 0.5f - 30.f, Bottom, 1.6f, 1.6f);
	}

	DrawWeaponBar(S, BarY);

	// active powerups with the seconds left, the holdable item (right side)
	static const TCHAR* const PowerupNames[] = { TEXT("Haste"), TEXT("Flight"), TEXT("Quad Damage"), TEXT("Battle Suit"), TEXT("Regeneration"), TEXT("Invisibility") };
	UFont* Medium = GEngine->GetMediumFont();
	float PY = Canvas->ClipY - 140.f;
	for (int32 I = 0; I < UQLCombatComponent::NumPowerups; ++I)
	{
		if (S.Powerups & (1u << I))
		{
			DrawIcon(PowerupIcons[I], Canvas->ClipX - 296.f, PY - 2.f, 28.f);
			Canvas->SetDrawColor(FColor(150, 200, 255));
			Canvas->DrawText(Medium, FString::Printf(TEXT("%s %d"), PowerupNames[I], FMath::CeilToInt(Combat->GetPowerupSecondsLeft(I))), Canvas->ClipX - 260.f, PY, 1.f, 1.f);
			PY -= 26.f;
		}
	}
	if (Combat->GetHoldable() != QMove::Holdable::None)
	{
		DrawIcon(Combat->GetHoldable() == QMove::Holdable::Medkit ? TEXT("icons/medkit") : TEXT("icons/teleporter"), Canvas->ClipX - 296.f,
			Canvas->ClipY - 102.f, 28.f);
		Canvas->SetDrawColor(FColor(150, 255, 230));
		Canvas->DrawText(Medium, Combat->GetHoldable() == QMove::Holdable::Medkit ? TEXT("Medkit (use)") : TEXT("Teleporter (use)"),
			Canvas->ClipX - 260.f, Canvas->ClipY - 100.f, 1.f, 1.f);
	}

	// pickup message
	double PickupAge = 0.0;
	const FString& Pickup = Combat->GetPickupText(PickupAge);
	if (!Pickup.IsEmpty() && PickupAge < 2.0 && QLCvars::DrawItemPickups())
	{
		DrawCenterText(Pickup, BarY - 34.f, FColor(255, 255, 210), false);
	}
}

void AQLHUD::DrawWeaponBar(const QMove::PlayerMoveState& S, float BarY)
{
	// cg_weaponBar: 0 off, 1 a column at the left edge, 2 at the right edge, 3 a row at the bottom, 4 Quake III's
	// classic row above the status bar for 1.5 s after a switch; cg_drawFullWeaponBar 1 = all weapons (missing ones
	// dimmed), 0 = the owned ones. The current weapon is highlighted.
	const int32 Style = QLCvars::WeaponBar();
	const double Now = FPlatformTime::Seconds();
	if (S.Weapon != BarWeapon)
	{
		BarWeapon = S.Weapon;
		BarWeaponSeconds = Now;
	}
	if (Style == 0 || (Style == 4 && Now - BarWeaponSeconds > 1.5))
	{
		return;
	}
	static const TCHAR* const Names[] = { TEXT(""), TEXT("G"), TEXT("MG"), TEXT("SG"), TEXT("GL"), TEXT("RL"), TEXT("LG"), TEXT("RG"), TEXT("PG") };
	const bool bFull = QLCvars::DrawFullWeaponBar();
	TArray<int32> Shown;
	for (int32 W = 1; W < QMove::NumWeaponSlots; ++W)
	{
		if (bFull || (S.OwnedWeapons & QMove::WeaponBit(W)))
		{
			Shown.Add(W);
		}
	}
	if (Shown.Num() == 0)
	{
		return;
	}
	UFont* Small = GEngine->GetSmallFont();
	const float Scale = FMath::Max(Canvas->ClipY / 1080.f, 0.6f);
	const float CellW = 54.f * Scale, CellH = 26.f * Scale, Gap = 4.f * Scale;
	const bool bColumn = Style == 1 || Style == 2;
	float X = 0.f, Y = 0.f;
	if (bColumn)
	{
		X = Style == 1 ? 6.f * Scale : Canvas->ClipX - CellW - 6.f * Scale;
		Y = Canvas->ClipY * 0.5f - (Shown.Num() * (CellH + Gap)) * 0.5f;
	}
	else
	{
		X = Canvas->ClipX * 0.5f - (Shown.Num() * (CellW + Gap) - Gap) * 0.5f;
		Y = Style == 4 ? Canvas->ClipY * 0.72f : BarY;
	}
	const float Fade = Style == 4 ? FMath::Clamp(static_cast<float>((1.5 - (Now - BarWeaponSeconds)) / 0.3), 0.f, 1.f) : 1.f;
	for (const int32 W : Shown)
	{
		const bool bOwned = (S.OwnedWeapons & QMove::WeaponBit(W)) != 0;
		const bool bCurrent = W == S.Weapon;
		const FLinearColor Color = QLFx::WeaponColor(static_cast<uint8>(W));
		DrawRect(FLinearColor(Color.R, Color.G, Color.B, (bCurrent ? 0.55f : 0.18f) * Fade), X, Y, CellW, CellH);
		const int16 Ammo = bOwned ? S.Ammo[W] : 0;
		const float Alpha = (!bOwned || Ammo == 0 ? 0.35f : 1.f) * Fade;
		// cg_lowAmmoWeaponBarWarning: red when empty (1), also yellow when low (2)
		const int32 BarWarn = QLCvars::LowAmmoWeaponBar();
		const int32 Level = bOwned ? AmmoLevel(S, W) : 0;
		const FColor TextColor = (BarWarn >= 1 && Level == 2) ? FColor(255, 60, 50) : ((BarWarn >= 2 && Level == 1) ? FColor(255, 220, 60) : FColor::White);
		Canvas->SetDrawColor(FColor(TextColor.R, TextColor.G, TextColor.B, static_cast<uint8>(255.f * (Level == 2 && BarWarn >= 1 ? FMath::Max(Alpha, 0.8f * Fade) : Alpha))));
		const float Icon = CellH - 2.f * Scale;
		if (DrawIcon(WeaponIcons[W], X + 2.f * Scale, Y + Scale, Icon, Alpha))
		{
			// the Quake Live weapon icon and the ammo
			if (bOwned && Ammo >= 0)
			{
				Canvas->DrawText(Small, FString::FromInt(Ammo), X + Icon + 4.f * Scale, Y + CellH * 0.5f - 7.f, 1.f, 1.f);
			}
		}
		else
		{
			Canvas->DrawText(Small, FString::Printf(TEXT("%s %s"), Names[W], (!bOwned || Ammo < 0) ? TEXT("") : *FString::FromInt(Ammo)), X + 4.f, Y + CellH * 0.5f - 7.f, 1.f, 1.f);
		}
		if (bColumn)
		{
			Y += CellH + Gap;
		}
		else
		{
			X += CellW + Gap;
		}
	}
}

void AQLHUD::DrawObituaries(bool bOnlyMessages)
{
	const AQLGameState* GameState = GetWorld() ? GetWorld()->GetGameState<AQLGameState>() : nullptr;
	if (!GameState)
	{
		return;
	}
	UFont* Font = GEngine->GetSmallFont();
	const double Now = FPlatformTime::Seconds();
	float Y = 140.f;
	for (const AQLGameState::FObituary& Entry : GameState->GetObituaries())
	{
		// with a Quake Live HUD the kills are its kill feed; messages (bot lines ...) stay here
		if (Now - Entry.Time > 6.0 || (bOnlyMessages && !Entry.Victim.IsEmpty()))
		{
			continue;
		}
		float W = 0.f, H = 0.f;
		Canvas->StrLen(Font, Entry.Text, W, H);
		Canvas->SetDrawColor(FColor(255, 240, 200));
		Canvas->DrawText(Font, Entry.Text, Canvas->ClipX - W - 20.f, Y, 1.f, 1.f);
		Y += 16.f;
	}
}

void AQLHUD::DrawSpeed(const UQLMovementComponent* Movement)
{
	const FString Text = FString::Printf(TEXT("%d"), FMath::RoundToInt(Movement->GetHorizontalSpeed()));
	UFont* Font = GEngine->GetLargeFont();
	float W = 0.f, H = 0.f;
	Canvas->StrLen(Font, Text, W, H);
	Canvas->SetDrawColor(FColor::White);
	Canvas->DrawText(Font, Text, Canvas->ClipX * 0.5f - W * 0.5f, Canvas->ClipY * 0.62f, 1.f, 1.f);
}

void AQLHUD::DrawDebugMove(const UQLMovementComponent* Movement, float& Y)
{
	const QMove::PlayerMoveState& S = Movement->GetMoveState();
	const QMove::MoveSettings& Settings = Movement->GetSettings();
	const FColor C(255, 230, 120);
	const float X = 20.f;
	const double Now = S.CommandTime;

	// the movement that runs (the server's values; a PQL factory also runs PQL on a VQL setting)
	DrawLine(FString::Printf(TEXT("movement %s   air control %.0f   strafe accel %.0f   wish speed %.0f   tick %.0f Hz"), Settings.AirControl != 0.f ? TEXT("PQL") : TEXT("VQL"),
		Settings.AirControl, Settings.StrafeAccel, Settings.WishSpeed, QL::TickRate), X, Y, C);
	DrawLine(FString::Printf(TEXT("origin  %8.2f %8.2f %8.2f"), S.Origin.X, S.Origin.Y, S.Origin.Z), X, Y, C);
	DrawLine(FString::Printf(TEXT("velocity %7.1f %7.1f %7.1f   horizontal %.1f u/s"), S.Velocity.X, S.Velocity.Y, S.Velocity.Z,
		QMove::Length2D(S.Velocity)), X, Y, C);
	DrawLine(FString::Printf(TEXT("ground %s  walking %s  steep plane %s  ducked %s  water %d"),
		S.OnGround() ? TEXT("yes") : TEXT("no"), S.bWalking ? TEXT("yes") : TEXT("no"),
		(S.bGroundPlane && !S.bWalking) ? TEXT("yes") : TEXT("no"), (S.Flags & QMove::PmFlag::Ducked) ? TEXT("yes") : TEXT("no"),
		static_cast<int32>(S.WaterLevel)), X, Y, C);
	DrawLine(FString::Printf(TEXT("timer %.0f ms%s%s   since jump %.0f ms   since step %.0f ms   slide used %.0f ms"),
		S.PmTime, (S.Flags & QMove::PmFlag::TimeKnockback) ? TEXT(" [knockback]") : TEXT(""), (S.Flags & QMove::PmFlag::TimeLand) ? TEXT(" [land]") : TEXT(""),
		FMath::Min(Now - S.LastJumpTime, 99999.0), FMath::Min(Now - S.LastStepTime, 99999.0), S.CrouchSlideUsed), X, Y, C);
	DrawLine(FString::Printf(TEXT("last jump %.1f u/s = %.0f%s%s%s"), S.LastJumpVelocity, Settings.JumpVelocity,
		(S.LastJumpBonus & QMove::JumpBonus::Ramp) ? *FString::Printf(TEXT(" + ramp %.1f"), S.LastJumpRampPart) : TEXT(""),
		(S.LastJumpBonus & QMove::JumpBonus::Chain) ? *FString::Printf(TEXT(" + chain %.1f"), S.LastJumpChainPart) : TEXT(""),
		(S.LastJumpBonus & QMove::JumpBonus::Step) ? *FString::Printf(TEXT(" + step %.1f"), S.LastJumpStepPart) : TEXT("")), X, Y, C);
	DrawLine(FString::Printf(TEXT("ground normal %.3f %.3f %.3f   last hit normal %.3f %.3f %.3f   last fall delta %.1f"),
		S.GroundNormal.X, S.GroundNormal.Y, S.GroundNormal.Z, S.LastHitNormal.X, S.LastHitNormal.Y, S.LastHitNormal.Z, S.LastFallDelta), X, Y, C);
	DrawLine(FString::Printf(TEXT("prediction corrections %d (last error %.3f u)"), Movement->GetCorrections(), Movement->GetLastCorrectionError()), X, Y, C);
	Y += 8.f;
}

void AQLHUD::DrawLatency(const UQLMovementComponent* Movement, float& Y)
{
	const FColor C(150, 220, 255);
	const float X = 20.f;

	double Avg = 0.0, Worst = 0.0, Low1 = 0.0;
	if (FrameTimes.Num() > 0)
	{
		TArray<double> Sorted = FrameTimes;
		Sorted.Sort();
		Avg = FrameTimeSum / FrameTimes.Num();
		Worst = Sorted.Last();
		// 1 % low = average of the slowest 1 % of frames
		const int32 Count = FMath::Max(1, Sorted.Num() / 100);
		for (int32 I = 0; I < Count; ++I)
		{
			Low1 += Sorted[Sorted.Num() - 1 - I];
		}
		Low1 /= Count;
	}
	const double GameMs = FPlatformTime::ToMilliseconds(GGameThreadTime);
	const double RenderMs = FPlatformTime::ToMilliseconds(GRenderThreadTime);
	const double GpuMs = FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles());

	DrawLine(FString::Printf(TEXT("fps %.0f   frame %.2f ms (worst %.2f, 1%% low %.0f fps)"),
		Avg > 0.0 ? 1000.0 / Avg : 0.0, Avg, Worst, Low1 > 0.0 ? 1000.0 / Low1 : 0.0), X, Y, C);
	DrawLine(FString::Printf(TEXT("sim ticks this frame %d   leftover %.2f ms (shown via partial-tick prediction)"),
		Movement->GetTicksLastFrame(), Movement->GetLeftoverMs()), X, Y, C);
	DrawLine(FString::Printf(TEXT("game %.2f ms   render %.2f ms   gpu %.2f ms   ~input to present %.1f ms"),
		GameMs, RenderMs, GpuMs, GameMs + RenderMs + GpuMs), X, Y, C);
	DrawLine(FString::Printf(TEXT("t.MaxFPS %d  r.VSync %d  r.OneFrameThreadLag %d  r.GTSyncType %d  cl_viewMode %d   Reflex: not installed"),
		CvarInt(TEXT("t.MaxFPS")), CvarInt(TEXT("r.VSync")), CvarInt(TEXT("r.OneFrameThreadLag")), CvarInt(TEXT("r.GTSyncType")),
		QLCvars::ViewMode()), X, Y, C);
	const APlayerState* PS = PlayerOwner ? PlayerOwner->PlayerState : nullptr;
	if (GetNetMode() == NM_Client && PS)
	{
		DrawLine(FString::Printf(TEXT("ping %.0f ms"), PS->GetPingInMilliseconds()), X, Y, C);
	}
	else
	{
		DrawLine(GetNetMode() == NM_Standalone ? TEXT("ping -   (offline)") : TEXT("ping -   (host)"), X, Y, C);
	}
	Y += 8.f;
}

void AQLHUD::NetStats(float& OutPing, float& OutJitter, float& OutLossIn, float& OutLossOut, int32& OutPacketsIn, int32& OutPacketsOut)
{
	const APlayerState* PS = PlayerOwner ? PlayerOwner->PlayerState : nullptr;
	const UNetConnection* Connection = PlayerOwner ? PlayerOwner->GetNetConnection() : nullptr;
	const double Now = FPlatformTime::Seconds();
	OutPing = (GetNetMode() == NM_Client && PS) ? PS->GetPingInMilliseconds() : 0.f;
	if (PingHistory.Num() == 0 || PingHistory.Last().Key != Now)
	{
		PingHistory.Add(TPair<double, float>(Now, OutPing));
	}
	while (PingHistory.Num() > 1 && Now - PingHistory[0].Key > 2.0)
	{
		PingHistory.RemoveAt(0, 1, EAllowShrinking::No);
	}
	float Mean = 0.f;
	for (const TPair<double, float>& P : PingHistory) { Mean += P.Value; }
	Mean /= PingHistory.Num();
	float Variance = 0.f;
	for (const TPair<double, float>& P : PingHistory) { Variance += FMath::Square(P.Value - Mean); }
	OutJitter = FMath::Sqrt(Variance / PingHistory.Num());
	OutLossIn = OutLossOut = 0.f;
	OutPacketsIn = OutPacketsOut = 0;
	if (Connection)
	{
		OutPacketsIn = Connection->InPacketsPerSecond;
		OutPacketsOut = Connection->OutPacketsPerSecond;
		OutLossIn = 100.f * Connection->InPacketsLost / FMath::Max(1, Connection->InPacketsPerSecond + Connection->InPacketsLost);
		OutLossOut = 100.f * Connection->OutPacketsLost / FMath::Max(1, Connection->OutPacketsPerSecond + Connection->OutPacketsLost);
	}
}

void AQLHUD::SampleLagometer(const UQLMovementComponent* Movement)
{
	// one column per frame. Top: the other players' interpolation delay (blue), yellow when one of them had to be
	// extrapolated (no new state in time), red when the own prediction was corrected (height = the error).
	// Bottom: the ping (green), yellow when the server's acknowledgement is late, red when none came for 50 ms.
	FLagSample Sample;
	float Interp = 0.f;
	int32 Extrapolated = 0;
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		if (It->GetQLMovement() && It->GetQLMovement() != Movement)
		{
			Interp = FMath::Max(Interp, It->GetQLMovement()->GetRemoteInterpDelayMs());
			Extrapolated += It->GetQLMovement()->GetRemoteExtrapolatedFrames();
		}
	}
	const int32 Corrections = Movement->GetCorrections();
	if (LagCorrections >= 0 && Corrections > LagCorrections)
	{
		Sample.Frame = FMath::Max(Movement->GetLastCorrectionError() * 10.f, 8.f);
		Sample.FrameColor = 2;
	}
	else
	{
		Sample.Frame = Interp;
		Sample.FrameColor = Extrapolated > LagExtrapolated ? 1 : 0;
	}
	LagCorrections = Corrections;
	LagExtrapolated = Extrapolated;
	if (GetNetMode() == NM_Client)
	{
		const APlayerState* PS = PlayerOwner ? PlayerOwner->PlayerState : nullptr;
		Sample.Net = PS ? PS->GetPingInMilliseconds() : 0.f;
		const double SinceAck = Movement->GetMsSinceLastAck();
		Sample.NetColor = SinceAck > 50.0 ? 2 : (SinceAck > 25.0 ? 1 : 3);
	}
	else
	{
		Sample.Net = 0.f;
		Sample.NetColor = 3;
	}
	LagSamples.Add(Sample);
	if (LagSamples.Num() > 256)
	{
		LagSamples.RemoveAt(0, LagSamples.Num() - 256, EAllowShrinking::No);
	}
}

void AQLHUD::DrawLagometer(const UQLMovementComponent* Movement)
{
	const FQLLagometer Look = QLCvars::Lagometer();
	if (Look.Style <= 0 || !Movement)
	{
		LagSamples.Reset();
		return;
	}
	SampleLagometer(Movement);
	float Ping = 0.f, Jitter = 0.f, LossIn = 0.f, LossOut = 0.f;
	int32 PacketsIn = 0, PacketsOut = 0;
	NetStats(Ping, Jitter, LossIn, LossOut, PacketsIn, PacketsOut);
	const float Fps = FrameTimeSum > 0.0 ? static_cast<float>(FrameTimes.Num() * 1000.0 / FrameTimeSum) : 0.f;
	const bool bOnline = GetNetMode() == NM_Client;
	const float Scale = Canvas->ClipY / 480.f * Look.Scale;
	UFont* Font = GEngine->GetSmallFont();
	const float TextScale = FMath::Max(Look.Scale, 0.5f);
	const float Line = 14.f * TextScale;

	// the text lines of each style
	TArray<FString> Lines;
	const FString PingText = bOnline ? FString::Printf(TEXT("%.0f ms"), Ping) : FString(GetNetMode() == NM_Standalone ? TEXT("offline") : TEXT("host"));
	if (Look.Style == 2)
	{
		Lines.Add(FString::Printf(TEXT("%s  %.1f%%"), *PingText, LossIn));
	}
	else if (Look.Style == 3)
	{
		const AQLGameState* GameState = GetWorld() ? GetWorld()->GetGameState<AQLGameState>() : nullptr;
		Lines.Add(FString::Printf(TEXT("ping %s   jitter %.1f ms"), *PingText, Jitter));
		Lines.Add(FString::Printf(TEXT("loss in %.1f%%  out %.1f%%"), LossIn, LossOut));
		Lines.Add(FString::Printf(TEXT("packets in %d  out %d /s"), PacketsIn, PacketsOut));
		Lines.Add(FString::Printf(TEXT("server %.0f Hz   acks %.0f/s"), GameState ? GameState->GetServerTickRate() : 0.f, Movement->GetAcksPerSecond()));
		Lines.Add(FString::Printf(TEXT("pending cmds %d   corrections %d"), Movement->GetPendingCommands(), Movement->GetCorrections()));
		Lines.Add(FString::Printf(TEXT("interp %.0f ms   extrapolated %.1f%%"), LagSamples.Num() > 0 ? LagSamples.Last().Frame : 0.f, Movement->GetRemoteExtrapolatedPercent()));
		Lines.Add(FString::Printf(TEXT("%.0f fps"), Fps));
	}
	else if (Look.Style >= 4)
	{
		Lines.Add(FString::Printf(TEXT("%s | jit %.1f | loss %.1f%% | %.0f fps"), *PingText, Jitter, LossIn, Fps));
	}

	const bool bGraph = Look.Style <= 3;
	const float GraphW = (Look.Style == 3 ? 128.f : 48.f) * Scale;
	const float GraphH = (Look.Style == 3 ? 64.f : 48.f) * Scale;
	float TextW = 0.f;
	for (const FString& L : Lines)
	{
		float W = 0.f, H = 0.f;
		Canvas->StrLen(Font, L, W, H);
		TextW = FMath::Max(TextW, W * TextScale);
	}
	const float BoxW = FMath::Max(bGraph ? GraphW : 0.f, TextW) + 4.f;
	const float BoxH = (bGraph ? GraphH : 0.f) + Lines.Num() * Line + 4.f;
	// cg_lagometerX / Y in 640x480 like Quake Live's HUD; negative = the bottom right corner above the status bar
	const float Virtual = Canvas->ClipY / 480.f;
	const float X = Look.X >= 0.f ? Look.X * Virtual + (Canvas->ClipX - 640.f * Virtual) * 0.5f : Canvas->ClipX - BoxW - 8.f;
	const float Y = Look.Y >= 0.f ? Look.Y * Virtual : Canvas->ClipY - BoxH - 110.f * Virtual;
	DrawRect(FLinearColor(0.f, 0.f, 0.f, Look.Opacity), X, Y, BoxW, BoxH);

	if (bGraph)
	{
		static const FLinearColor Colors[] = { FLinearColor(0.2f, 0.4f, 1.f), FLinearColor(1.f, 0.9f, 0.1f), FLinearColor(1.f, 0.15f, 0.1f), FLinearColor(0.1f, 1.f, 0.2f) };
		const int32 Columns = FMath::Max(1, FMath::FloorToInt32(GraphW));
		const float Half = GraphH * 0.5f;
		const float GX = X + 2.f + (BoxW - 4.f - GraphW) * 0.5f;
		const float Mid = Y + 2.f + Half;
		for (int32 C = 0; C < Columns && C < LagSamples.Num(); ++C)
		{
			const FLagSample& S = LagSamples[LagSamples.Num() - 1 - C];
			const float CX = GX + GraphW - 1.f - C;
			// top: up from the middle, 100 ms = the full half
			const float Top = FMath::Clamp(S.Frame / 100.f, 0.f, 1.f) * (Half - 1.f);
			if (Top > 0.f)
			{
				DrawRect(Colors[S.FrameColor], CX, Mid - Top, 1.f, Top);
			}
			// bottom: up from the bottom edge, 300 ms = the full half; a red column is always full
			const float Bottom = S.NetColor == 2 ? Half - 1.f : FMath::Clamp(S.Net / 300.f, 0.f, 1.f) * (Half - 1.f);
			if (Bottom > 0.f)
			{
				DrawRect(Colors[S.NetColor], CX, Mid + Half - Bottom, 1.f, Bottom);
			}
		}
		DrawRect(FLinearColor(1.f, 1.f, 1.f, 0.25f), GX, Mid, GraphW, 1.f);
	}
	float TY = Y + 2.f + (bGraph ? GraphH : 0.f);
	for (const FString& L : Lines)
	{
		Canvas->SetDrawColor(FColor::White);
		Canvas->DrawText(Font, L, X + 2.f, TY, TextScale, TextScale);
		TY += Line;
	}
}

void AQLHUD::DrawRace(const AQLPawn* Own)
{
	const AQLGameState* GameState = GetWorld() ? GetWorld()->GetGameState<AQLGameState>() : nullptr;
	const AQLPlayerState* State = Own ? Own->GetPlayerState<AQLPlayerState>() : nullptr;
	if (!GameState || !GameState->IsRace() || !State)
	{
		return;
	}
	TActorIterator<AQLBspMap> First(GetWorld());
	const AQLBspMap* Map = First ? *First : nullptr;
	const int32 Count = Map ? Map->GetRaceStageCount() : 0;
	const float Scale = FMath::Max(Canvas->ClipY / 720.f, 1.f);
	auto Clock = [](double Ms)
	{
		const int32 Whole = FMath::FloorToInt32(Ms / 1000.0);
		return FString::Printf(TEXT("%d:%02d.%03d"), Whole / 60, Whole % 60, FMath::FloorToInt32(FMath::Fmod(Ms, 1000.0)));
	};
	FString Line;
	if (Count < 2)
	{
		Line = TEXT("^3This map has no race checkpoints.");
	}
	else if (State->RaceStart > 0.0)
	{
		Line = FString::Printf(TEXT("^7%s   ^3%d / %d"), *Clock((GameState->GetServerWorldTimeSeconds() - State->RaceStart) * 1000.0), State->RaceNext, Count - 1);
	}
	else
	{
		Line = TEXT("^2Go to the start");
	}
	if (State->RaceBest > 0.0)
	{
		Line += FString::Printf(TEXT("   ^7best ^2%s"), *Clock(State->RaceBest));
	}
	if (State->RaceLast > 0.0)
	{
		Line += FString::Printf(TEXT("   ^7last %s"), *Clock(State->RaceLast));
	}
	float W = 0.f, H = 0.f;
	Canvas->StrLen(GEngine->GetSmallFont(), QLChat::StripColors(Line), W, H);
	DrawQuakeText(Line, Canvas->ClipX * 0.5f - W * Scale * 0.75f, 90.f * Scale, Scale * 1.5f, 1.f);
	// the checkpoint to go to: a marker on the screen with the distance
	// (race_point maps; the defrag timers' triggers have no single point)
	if (Count >= 2 && Map->GetRacePoints().Num() == Count && PlayerOwner && PlayerOwner->PlayerCameraManager)
	{
		const int32 Next = State->RaceStart > 0.0 ? FMath::Clamp(State->RaceNext, 0, Count - 1) : 0;
		const FVector Point = Map->GetRacePoints()[Next];
		const FVector World = Point * QL::UnitScale;
		const FVector Eye = PlayerOwner->PlayerCameraManager->GetCameraLocation();
		const FVector Ahead = PlayerOwner->PlayerCameraManager->GetCameraRotation().Vector();
		const FVector Screen = Canvas->Project(World);
		const float Dist = static_cast<float>(FVector::Dist(World, Eye) / QL::UnitScale);
		const FString Label = FString::Printf(TEXT("%s %.0f"), Next == 0 ? TEXT("START") : (Next == Count - 1 ? TEXT("FINISH") : TEXT("CHECKPOINT")), Dist);
		if (FVector::DotProduct(World - Eye, Ahead) > 0.0)
		{
			const float S = 10.f * Scale;
			DrawRect(FLinearColor(1.f, 0.8f, 0.1f, 0.85f), Screen.X - S * 0.5f, Screen.Y - S * 0.5f, S, S);
			DrawQuakeText(TEXT("^3") + Label, Screen.X + S, Screen.Y - S * 0.5f, Scale, 1.f);
		}
	}
}

float AQLHUD::DrawQuakeText(const FString& Text, float X, float Y, float Scale, float Alpha)
{
	static const FColor Colors[] = { FColor(0, 0, 0), FColor(255, 60, 60), FColor(60, 255, 60), FColor(255, 255, 60), FColor(70, 110, 255),
		FColor(60, 255, 255), FColor(255, 60, 255), FColor(255, 255, 255) };
	UFont* Font = GEngine->GetSmallFont();
	FColor Color = Colors[7];
	float Start = X;
	FString Run;
	auto Flush = [&]()
	{
		if (Run.IsEmpty())
		{
			return;
		}
		float W = 0.f, H = 0.f;
		Canvas->StrLen(Font, Run, W, H);
		// a dark shadow so it reads on bright walls
		Canvas->SetDrawColor(FColor(0, 0, 0, static_cast<uint8>(200 * Alpha)));
		Canvas->DrawText(Font, Run, X + 1.f, Y + 1.f, Scale, Scale);
		Canvas->SetDrawColor(FColor(Color.R, Color.G, Color.B, static_cast<uint8>(255 * Alpha)));
		Canvas->DrawText(Font, Run, X, Y, Scale, Scale);
		X += W * Scale;
		Run.Reset();
	};
	for (int32 C = 0; C < Text.Len(); ++C)
	{
		if (Text[C] == TEXT('^') && C + 1 < Text.Len() && FChar::IsDigit(Text[C + 1]))
		{
			Flush();
			Color = Colors[(Text[C + 1] - TEXT('0')) % 8];
			++C;
			continue;
		}
		Run.AppendChar(Text[C]);
	}
	Flush();
	return X - Start;
}

void AQLHUD::DrawChat()
{
	const AQLPlayerController* PC = Cast<AQLPlayerController>(PlayerOwner);
	const int32 MaxLines = QLCvars::ChatLines();
	if (!PC || MaxLines <= 0)
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	const float Life = QLCvars::ChatTime();
	const bool bTyping = QLChat::IsTyping();
	TArray<const AQLPlayerController::FChatLine*> Shown;
	const TArray<AQLPlayerController::FChatLine>& Lines = PC->GetChatLines();
	for (int32 I = Lines.Num() - 1; I >= 0 && Shown.Num() < MaxLines; --I)
	{
		// while typing the older lines come back
		if (bTyping || Now - Lines[I].Time < Life)
		{
			Shown.Add(&Lines[I]);
		}
	}
	const float Scale = FMath::Max(Canvas->ClipY / 720.f, 1.f);
	const float Row = 16.f * Scale;
	float Y = Canvas->ClipY - 150.f - Row * 1.5f;
	for (const AQLPlayerController::FChatLine* Line : Shown)
	{
		const double Age = Now - Line->Time;
		const float Alpha = bTyping ? 1.f : FMath::Clamp(static_cast<float>((Life - Age) / 1.0), 0.f, 1.f); // fades in the last second
		DrawQuakeText(Line->Kind == 2 ? TEXT("^3") + Line->Text : Line->Text, 16.f, Y, Scale, Alpha);
		Y -= Row;
	}
}

void AQLHUD::DrawVote()
{
	const AQLGameState* GameState = GetWorld() ? GetWorld()->GetGameState<AQLGameState>() : nullptr;
	if (!GameState || GameState->GetVoteText().IsEmpty())
	{
		return;
	}
	const double Left = FMath::Max(GameState->GetVoteEnd() - GameState->GetServerWorldTimeSeconds(), 0.0);
	const FString Text = FString::Printf(TEXT("^3VOTE (%.0f): ^7%s   ^2yes: %d   ^1no: %d   ^7(F1 / F2)"), Left, *GameState->GetVoteText(),
		GameState->GetVoteYes(), GameState->GetVoteNo());
	const float Scale = FMath::Max(Canvas->ClipY / 720.f, 1.f);
	float W = 0.f, H = 0.f;
	Canvas->StrLen(GEngine->GetSmallFont(), QLChat::StripColors(Text), W, H);
	DrawQuakeText(Text, Canvas->ClipX * 0.5f - W * Scale * 0.5f, 60.f * Scale, Scale, 1.f);
}

void AQLHUD::DrawNetGraph(const UQLMovementComponent* Movement, float& Y)
{
	const FColor C(170, 255, 170);
	const float X = 20.f;
	const AQLGameState* GameState = GetWorld() ? GetWorld()->GetGameState<AQLGameState>() : nullptr;
	const float ServerTick = GameState ? GameState->GetServerTickRate() : 0.f;

	if (GetNetMode() != NM_Client)
	{
		DrawLine(FString::Printf(TEXT("net: %s   tick %.0f Hz (measured %.0f)"),
			GetNetMode() == NM_Standalone ? TEXT("offline") : TEXT("listen server host"), QL::TickRate, ServerTick), X, Y, C);
		return;
	}

	float Ping = 0.f, Jitter = 0.f, LossIn = 0.f, LossOut = 0.f;
	int32 PacketsIn = 0, PacketsOut = 0;
	NetStats(Ping, Jitter, LossIn, LossOut, PacketsIn, PacketsOut);

	DrawLine(FString::Printf(TEXT("net: ping %.0f ms  jitter %.1f ms  loss in %.1f %% out %.1f %%  packets/s in %d out %d"),
		Ping, Jitter, LossIn, LossOut, PacketsIn, PacketsOut), X, Y, C);
	DrawLine(FString::Printf(TEXT("server tick %.0f Hz   acks %.0f/s   unacknowledged commands %d"),
		ServerTick, Movement->GetAcksPerSecond(), Movement->GetPendingCommands()), X, Y, C);
	DrawLine(FString::Printf(TEXT("prediction corrections %d   last error %.3f u   remote interpolation %.1f ms"),
		Movement->GetCorrections(), Movement->GetLastCorrectionError(), Movement->GetRemoteInterpDelayMs()), X, Y, C);
	Y += 8.f;
}

namespace
{
	// test: "testobits" puts sample kills into the kill feed (screenshots of the HUD)
	FAutoConsoleCommandWithWorldAndArgs TestObitsCommand(TEXT("testobits"), TEXT("Test: sample kills in the kill feed."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			AQLGameState* GameState = World ? World->GetGameState<AQLGameState>() : nullptr;
			if (!GameState)
			{
				return;
			}
			GameState->MulticastKill(TEXT("Vexa was railed by Anarki"), TEXT("Anarki"), TEXT("Vexa"), 7, 1, 2);
			GameState->MulticastKill(TEXT("Klesk ate Sarge's rocket"), TEXT("Sarge"), TEXT("Klesk"), 5, 2, 1);
			GameState->MulticastKill(TEXT("Doom was electrocuted by Visor"), TEXT("Visor"), TEXT("Doom"), 6, 0, 0);
			GameState->MulticastKill(TEXT("Mynx cratered"), TEXT(""), TEXT("Mynx"), 0, 0, 0);
		}));
}
