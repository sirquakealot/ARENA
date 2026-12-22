#include "QLBot.h"

#include "Engine/World.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "EngineUtils.h"
#include "QLBspMap.h"
#include "QLCombatComponent.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLFlag.h"
#include "QLGameState.h"
#include "QLItems.h"
#include "QLMovementComponent.h"
#include "QLPawn.h"
#include "QLPlayerState.h"
#include "QLTraceProvider.h"
#include "QLVolumes.h"
#include "QLServerLog.h"
#include "QItems.h"
#include "QRules.h"
#include "QWeapons.h"

namespace
{
	using QMove::Vec3;
	using QMove::Weapon;

	// Personalities (section 31): original names and lines.
	const FQLBotProfile Profiles[] = {
		{ TEXT("Vexa"), 7, 0.35f, 0.6f, 0.85f, { TEXT("Clean shot."), TEXT("Stay down."), TEXT("Next.") }, { TEXT("Lucky."), TEXT("Noted.") } },
		{ TEXT("Brakk"), 5, 0.9f, 0.05f, 1.1f, { TEXT("BOOM!"), TEXT("Splash and done."), TEXT("Too slow!") }, { TEXT("Again!"), TEXT("Grr.") } },
		{ TEXT("Sable"), 6, 0.7f, 0.15f, 0.95f, { TEXT("Fried."), TEXT("Zap."), TEXT("Shocking.") }, { TEXT("Hm."), TEXT("Fine.") } },
		{ TEXT("Torque"), 3, 0.85f, 0.05f, 1.1f, { TEXT("Point blank."), TEXT("Up close and personal."), TEXT("Gotcha.") }, { TEXT("Ow."), TEXT("Cheap.") } },
		{ TEXT("Nyx"), 8, 0.6f, 0.2f, 1.f, { TEXT("Sparkles."), TEXT("Pew pew."), TEXT("Lights out.") }, { TEXT("Rude."), TEXT("I'll be back.") } },
		{ TEXT("Halcyon"), 7, 0.25f, 0.8f, 0.9f, { TEXT("Patience pays."), TEXT("From afar."), TEXT("Seen you.") }, { TEXT("Hmph."), TEXT("Well played.") } },
		{ TEXT("Kessler"), 4, 0.5f, 0.3f, 1.05f, { TEXT("Bank shot."), TEXT("Watch your step."), TEXT("Tick tock.") }, { TEXT("Argh."), TEXT("Next time.") } },
		{ TEXT("Wren"), 5, 0.55f, 0.25f, 0.9f, { TEXT("Gg."), TEXT("Nice try."), TEXT("Too easy.") }, { TEXT("Gg."), TEXT("Nice one.") } },
	};

	// Skill levels (section 30): 1 very easy .. 5 nightmare (never perfect).
	const FQLBotSkill Skills[5] = {
		//  reaction  aim error  turn    lead   timing  strafe  switch  dodge  track lag
		{ 700.f, 8.f, 220.f, 0.f, false, false, 1500.f, 0.1f, 260.f },
		{ 480.f, 5.5f, 360.f, 0.35f, false, false, 1000.f, 0.3f, 200.f },
		{ 320.f, 3.5f, 560.f, 0.65f, true, false, 600.f, 0.5f, 150.f },
		{ 210.f, 2.2f, 820.f, 0.85f, true, true, 300.f, 0.75f, 110.f },
		{ 130.f, 1.3f, 1150.f, 0.95f, true, true, 150.f, 0.9f, 80.f },
	};

	// without an enemy: the weapon to hold (rockets first, like most players)
	float IdleWeaponScore(uint8 W)
	{
		static const float Rank[QMove::NumWeaponSlots] = { 0.f, 0.05f, 0.3f, 0.35f, 0.25f, 1.f, 0.8f, 0.85f, 0.6f };
		return W < QMove::NumWeaponSlots ? Rank[W] : 0.f;
	}

	// how well a weapon suits a distance (section 29: the right weapon for the distance)
	float WeaponScore(uint8 W, float Distance)
	{
		const float Near = Distance < 200.f ? 1.f : 0.f;
		const float Mid = Distance >= 200.f && Distance < 650.f ? 1.f : 0.f;
		const float Far = Distance >= 650.f ? 1.f : 0.f;
		switch (static_cast<Weapon>(W))
		{
		case Weapon::Gauntlet: return Distance < 48.f ? 1.2f : 0.f;
		case Weapon::Machinegun: return 0.3f * Near + 0.35f * Mid + 0.3f * Far;
		case Weapon::Shotgun: return 1.f * Near + 0.45f * Mid + 0.05f * Far;
		case Weapon::GrenadeLauncher: return 0.4f * Near + 0.55f * Mid + 0.1f * Far;
		case Weapon::RocketLauncher: return 0.85f * Near + 0.95f * Mid + 0.45f * Far;
		case Weapon::LightningGun: return Distance > 760.f ? 0.f : 0.9f * Near + 0.95f * Mid + 0.6f * Far;
		case Weapon::Railgun: return 0.45f * Near + 0.8f * Mid + 1.f * Far;
		case Weapon::PlasmaGun: return 0.8f * Near + 0.75f * Mid + 0.3f * Far;
		default: return 0.f;
		}
	}

	float AngleDiff(float To, float From)
	{
		return QMove::NormalizeAngle180(To - From);
	}

	Vec3 BoxCenter(const QMove::PlayerMoveState& S)
	{
		return S.Origin + Vec3(0.f, 0.f, (QMove::Box::MinsZ + S.BoxMaxsZ) * 0.5f);
	}

	void DirToAngles(const Vec3& D, float& OutPitch, float& OutYaw)
	{
		OutYaw = QMove::RadToDeg(std::atan2(D.Y, D.X));
		OutPitch = QMove::RadToDeg(std::atan2(D.Z, QMove::Length2D(D)));
	}

	FQLTraceProvider& SightTrace(UWorld* World)
	{
		static FQLTraceProvider Trace;
		Trace.Init(World, nullptr);
		Trace.SetWorldOnly();
		return Trace;
	}
}

// -------------------------------------------------------------------------------------------------
// Navigation graph of the world

const FQLNavGraph* UQLBotNavSubsystem::GetGraph(const QMove::MoveSettings& Settings)
{
	if (Graph.IsBuilt())
	{
		return &Graph;
	}
	if (bStarted)
	{
		return nullptr; // still building (Tick)
	}
	UWorld* World = GetWorld();
	for (TActorIterator<AQLBspMap> It(World); It; ++It)
	{
		if (!It->IsLoaded())
		{
			return nullptr; // the Quake map is still loading
		}
	}
	TArray<QMove::Vec3> Seeds;
	FQLNavGraph::GatherSeeds(World, Seeds);
	if (Seeds.Num() == 0)
	{
		return nullptr;
	}
	bStarted = Graph.BeginBuild(World, Settings, Seeds);
	return nullptr;
}

void UQLBotNavSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (Graph.IsBuilding())
	{
		const QLServerLog::FScope ServerTiming(QLServerLog::ESection::BotNav);
		// a dedicated server has time to spare between its ticks; a playing machine keeps its frame rate
		Graph.ContinueBuild(GetWorld() && GetWorld()->GetNetMode() == NM_DedicatedServer ? 6.0 : 2.0);
	}
}

TStatId UQLBotNavSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UQLBotNavSubsystem, STATGROUP_Tickables);
}

// -------------------------------------------------------------------------------------------------
// Bot

AQLBotController::AQLBotController()
{
	PrimaryActorTick.bCanEverTick = false;
}

int32 AQLBotController::NumProfiles()
{
	return UE_ARRAY_COUNT(Profiles);
}

const FQLBotProfile& AQLBotController::GetProfile(int32 Index)
{
	return Profiles[((Index % NumProfiles()) + NumProfiles()) % NumProfiles()];
}

const FQLBotSkill& AQLBotController::GetSkillLevel(int32 InSkill)
{
	return Skills[FMath::Clamp(InSkill, 1, 5) - 1];
}

void AQLBotController::Setup(int32 InProfile, int32 InSkill)
{
	ProfileIndex = ((InProfile % NumProfiles()) + NumProfiles()) % NumProfiles();
	Skill = FMath::Clamp(InSkill, 1, 5);
	SkillLevel = GetSkillLevel(Skill);
	Random.Initialize(static_cast<int32>(FPlatformTime::Cycles()) ^ (ProfileIndex * 7919));
}

AQLPawn* AQLBotController::GetQLPawn() const
{
	return Cast<AQLPawn>(GetPawn());
}

const FQLNavGraph* AQLBotController::GetGraph() const
{
	const AQLPawn* MyPawn = GetQLPawn();
	UQLBotNavSubsystem* Nav = GetWorld() ? GetWorld()->GetSubsystem<UQLBotNavSubsystem>() : nullptr;
	return (Nav && MyPawn) ? Nav->GetGraph(MyPawn->GetQLMovement()->GetSettings()) : nullptr;
}

void AQLBotController::Say(const TCHAR* Line) const
{
	AQLGameState* GameState = GetWorld() ? GetWorld()->GetGameState<AQLGameState>() : nullptr;
	if (GameState && Line && PlayerState)
	{
		GameState->MulticastObituary(FString::Printf(TEXT("%s: %s"), *PlayerState->GetPlayerName(), Line));
	}
}

void AQLBotController::OnDamaged(AQLPawn* Attacker)
{
	if (Attacker && Attacker != GetQLPawn())
	{
		LastAttacker = Attacker;
		LastAttackedMs = GetWorld()->GetTimeSeconds() * 1000.0;
	}
}

void AQLBotController::OnKilledSomeone(AQLPawn* Victim)
{
	if (Victim == Enemy.Get())
	{
		Enemy = nullptr;
		bEnemyVisible = false;
	}
	if (Random.FRand() < 0.3f)
	{
		Say(GetProfile(ProfileIndex).KillLines[Random.RandRange(0, 2)]);
	}
}

void AQLBotController::OnDied(AQLPawn* Killer)
{
	Follower.Clear();
	GoalItem = nullptr;
	GoalNode = -1;
	Enemy = nullptr;
	bEnemyVisible = false;
	if (Killer && Killer != GetQLPawn() && Random.FRand() < 0.2f)
	{
		Say(GetProfile(ProfileIndex).DeathLines[Random.RandRange(0, 1)]);
	}
}

void AQLBotController::BuildCommand(const QMove::PlayerMoveState& S, double CommandTimeMs, QMove::UserCmd& Cmd)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(QLBotBuildCommand);
	const double NowMs = GetWorld()->GetTimeSeconds() * 1000.0;
	const float Dt = static_cast<float>(QL::TickMs / 1000.0);
	// spawn and teleport set new view angles
	if (!bViewInitialized || S.AngleResetCount != SeenAngleReset)
	{
		ViewPitch = S.ViewPitch;
		ViewYaw = S.ViewYaw;
		SeenAngleReset = S.AngleResetCount;
		bViewInitialized = true;
	}
	LastCommandMs = NowMs;
	Cmd.Weapon = S.Weapon;

	if (S.Type == QMove::PmType::Dead)
	{
		// click to respawn after a short look at the scene
		if (DeadSinceMs < 0.0)
		{
			DeadSinceMs = NowMs + Random.FRandRange(300.f, 1500.f);
		}
		if (NowMs - DeadSinceMs > 1700.0)
		{
			Cmd.Buttons |= QMove::Button::Attack;
		}
		Cmd.Angles[0] = QMove::AngleToShort(ViewPitch);
		Cmd.Angles[1] = QMove::AngleToShort(ViewYaw);
		return;
	}
	DeadSinceMs = -1.0;
	if (S.Type != QMove::PmType::Normal)
	{
		// spectating (queue) or frozen (countdown, intermission): no input
		Follower.Clear();
		Cmd.Angles[0] = QMove::AngleToShort(ViewPitch);
		Cmd.Angles[1] = QMove::AngleToShort(ViewYaw);
		return;
	}

	if (NowMs >= NextThinkMs)
	{
		NextThinkMs = NowMs + 100.0;
		Think(S, NowMs);
	}

	// the path: where to run
	float MoveYaw = ViewYaw;
	int8 Forward = 0, Right = 0, Up = 0;
	if (NowMs < UnstuckUntilMs && !Follower.HasPath())
	{
		// plans kept failing: run a random way and hop for a moment
		MoveYaw = UnstuckYaw;
		Forward = 127;
		Up = S.OnGround() && Random.FRand() < 0.05f ? 127 : 0;
	}
	if (Follower.HasPath())
	{
		const FQLBotPathFollower::EStatus Status = Follower.Update(S, NowMs, MoveYaw, Forward, Right, Up);
		if (Status == FQLBotPathFollower::EStatus::Stuck || Status == FQLBotPathFollower::EStatus::Lost)
		{
			if (QLCvars::BotDebug() && NowMs - LastReplanLogMs > 250.0)
			{
				LastReplanLogMs = NowMs;
				const Vec3 Steer = Follower.GetSteerPoint();
				UE_LOG(LogQL, Display, TEXT("QLBOT %s: %s at (%.0f %.0f %.0f) %s, steering to (%.0f %.0f %.0f), goal node %d, replans %d"),
					PlayerState ? *PlayerState->GetPlayerName() : TEXT("?"), Status == FQLBotPathFollower::EStatus::Stuck ? TEXT("stuck") : TEXT("lost"),
					S.Origin.X, S.Origin.Y, S.Origin.Z, S.OnGround() ? TEXT("on the ground") : TEXT("in the air"), Steer.X, Steer.Y, Steer.Z, GoalNode, Replans + 1);
			}
			Follower.Clear();
			GoalNode = -1;
			++Replans;
			// a new plan right away, unless the plans keep failing: then wander off for a moment first
			RecentReplans = (NowMs - LastReplanMs < 1000.0) ? RecentReplans + 1 : 1;
			LastReplanMs = NowMs;
			NextThinkMs = RecentReplans > 4 ? NowMs + 600.0 : NowMs;
			if (RecentReplans > 4)
			{
				GoalItem = nullptr;
				Activity = TEXT("unstuck");
				UnstuckYaw = Random.FRandRange(-180.f, 180.f);
				UnstuckUntilMs = NowMs + 600.0;
			}
		}
	}

	bool bFire = false;
	Aim(S, NowMs, Dt, MoveYaw, bFire);
	// a rocket jump: on the take-off, rocket launcher ready, looking down toward the landing: jump and fire
	bool bRocketJump = false;
	if (Follower.WantsRocketJump())
	{
		bFire = false;
		const bool bReady = S.Weapon == static_cast<uint8>(Weapon::RocketLauncher) && S.WeaponStateValue == QMove::WeaponState::Ready
			&& S.Ammo[S.Weapon] != 0;
		if (bReady && FMath::Abs(AngleDiff(FQLBotPathFollower::RocketJumpPitch, ViewPitch)) < 5.f && FMath::Abs(AngleDiff(MoveYaw, ViewYaw)) < 5.f)
		{
			bRocketJump = true;
			bFire = true;
			Up = 127;
			if (QLCvars::BotDebug())
			{
				UE_LOG(LogQL, Display, TEXT("QLBOT %s: rocket jump at (%.0f %.0f %.0f), health %d"), PlayerState ? *PlayerState->GetPlayerName() : TEXT("?"),
					S.Origin.X, S.Origin.Y, S.Origin.Z, GetQLPawn()->GetCombat()->GetHealth());
			}
		}
	}

	// where to go in the world: along the path, and around the enemy in a fight
	Vec3 Wish = Forward != 0 ? Vec3(std::cos(QMove::DegToRad(MoveYaw)), std::sin(QMove::DegToRad(MoveYaw)), 0.f) : Vec3();
	const AQLPawn* Target = Enemy.Get();
	// long runs on the path: strafe jumping (skill 4-5), not in a fight in sight and not on jumps, drops or flights
	bool bStrafeJumping = false;
	if (SkillLevel.bStrafeJump && Forward != 0 && Follower.HasPath() && Follower.GetStatus() == FQLBotPathFollower::EStatus::Moving
		&& !(Target && bEnemyVisible) && Up == 0)
	{
		// on the ground: how far the path runs on straight (checked once per landing); in the air: toward the
		// point the path follower steers at
		Vec3 RunEnd = Follower.GetSteerPoint();
		float AheadDistance = 0.f;
		if (S.OnGround() && (bHopping || NowMs >= NextRunCheckMs))
		{
			NextRunCheckMs = NowMs + 100.0; // the traces of a long run: not every tick while running
			AheadDistance = Follower.StraightRunAhead(S.Origin, RunEnd);
		}
		const Vec3 Ahead = (S.OnGround() ? RunEnd : Follower.GetSteerPoint()) - S.Origin;
		Vec3 Toward(Ahead.X, Ahead.Y, 0.f);
		QMove::Normalize(Toward);
		bStrafeJumping = StrafeJump(S, Toward, AheadDistance, Wish, Up);
	}
	else
	{
		bHopping = false;
	}
	// strafe around the enemy on the ground (in the air only where the path steers; a jump pad flight stays untouched)
	if (!bStrafeJumping && !Follower.WantsRocketJump() && Target && bEnemyVisible && (S.OnGround() || Forward != 0))
	{
		if (NowMs >= NextStrafeChangeMs)
		{
			StrafeSign = Random.FRand() < 0.5f ? -1.f : 1.f;
			NextStrafeChangeMs = NowMs + Random.FRandRange(350.f, 1200.f) / (0.5f + SkillLevel.Dodge);
		}
		Vec3 ToEnemy = Target->GetQLMovement()->GetMoveState().Origin - S.Origin;
		ToEnemy.Z = 0.f;
		QMove::Normalize(ToEnemy);
		const Vec3 Side = Vec3(-ToEnemy.Y, ToEnemy.X, 0.f) * StrafeSign;
		Wish = QMove::Length2D(Wish) > 0.f ? Wish * (1.f - 0.6f * SkillLevel.Dodge) + Side * SkillLevel.Dodge : Side;
		// jumps to dodge (better bots more often)
		if (S.OnGround() && SkillLevel.Dodge > 0.25f && NowMs >= NextDodgeJumpMs)
		{
			Up = 127;
			NextDodgeJumpMs = NowMs + Random.FRandRange(700.f, 2600.f) / SkillLevel.Dodge;
		}
	}
	// another player right in the way (head-on in a corridor, a teammate standing on the path): keep to the right
	// and pass; two bots meeting both step aside the same way (one already on the right side: to the left)
	if (Forward != 0 && Follower.HasPath() && !bStrafeJumping && QMove::Length2D(Wish) > 0.01f)
	{
		Vec3 Dir(Wish.X, Wish.Y, 0.f);
		QMove::Normalize(Dir);
		const Vec3 RightDir(Dir.Y, -Dir.X, 0.f);
		for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
		{
			const AQLPawn* Other = *It;
			if (Other == GetQLPawn() || Other->GetCombat()->IsDead() || Other->GetQLMovement()->IsSpectator())
			{
				continue;
			}
			const Vec3 D = Other->GetQLMovement()->GetMoveState().Origin - S.Origin;
			const float Along = D.X * Dir.X + D.Y * Dir.Y;
			const float Across = D.X * RightDir.X + D.Y * RightDir.Y;
			if (std::fabs(D.Z) < 56.f && Along > 0.f && Along < 80.f && std::fabs(Across) < 34.f)
			{
				Wish = Dir * 0.35f + RightDir * (Across > 8.f ? -1.f : 1.f);
				break;
			}
		}
	}
	if (QMove::Length2D(Wish) > 0.01f)
	{
		const float Rel = QMove::DegToRad(QMove::RadToDeg(std::atan2(Wish.Y, Wish.X)) - ViewYaw);
		const float Fw = std::cos(Rel);
		const float Rt = std::sin(Rel);
		const float Scale = 127.f / FMath::Max(FMath::Abs(Fw), FMath::Abs(Rt));
		Cmd.ForwardMove = static_cast<int8>(FMath::Clamp(FMath::RoundToInt32(Fw * Scale), -127, 127));
		Cmd.RightMove = static_cast<int8>(FMath::Clamp(FMath::RoundToInt32(Rt * Scale), -127, 127));
	}
	if (bRocketJump)
	{
		// exactly the move the graph simulated: forward toward the landing, view yaw on it
		Wish = Vec3(std::cos(QMove::DegToRad(MoveYaw)), std::sin(QMove::DegToRad(MoveYaw)), 0.f);
		const float Rel = QMove::DegToRad(MoveYaw - ViewYaw);
		Cmd.ForwardMove = static_cast<int8>(FMath::Clamp(FMath::RoundToInt32(std::cos(Rel) * 127.f), -127, 127));
		Cmd.RightMove = static_cast<int8>(FMath::Clamp(FMath::RoundToInt32(std::sin(Rel) * 127.f), -127, 127));
	}
	Cmd.UpMove = Up;
	if (Up > 0)
	{
		Cmd.Buttons |= QMove::Button::AutoHop;
	}
	Cmd.Angles[0] = QMove::AngleToShort(ViewPitch);
	Cmd.Angles[1] = QMove::AngleToShort(ViewYaw);

	// a rocket jump ahead: the rocket launcher in hand in time
	if (Follower.IsRocketJumpAhead() && (S.OwnedWeapons & QMove::WeaponBit(static_cast<uint8>(Weapon::RocketLauncher))))
	{
		WantedWeapon = static_cast<uint8>(Weapon::RocketLauncher);
	}
	// the weapon it wants, if it has it with ammo
	if (WantedWeapon != 0 && (S.OwnedWeapons & QMove::WeaponBit(WantedWeapon)) && S.Ammo[WantedWeapon] != 0)
	{
		Cmd.Weapon = WantedWeapon;
	}
	// fire (never while the respawn block is on: attack must be released first)
	if (bFire && !(S.Flags & QMove::PmFlag::Respawned))
	{
		Cmd.Buttons |= QMove::Button::Attack;
	}
}

bool AQLBotController::CanRocketJump(const QMove::PlayerMoveState& S) const
{
	// skill 4-5 with a rocket launcher and rockets, and the health for the own splash (unless self damage is off)
	const AQLPawn* MyPawn = GetQLPawn();
	const uint8 RL = static_cast<uint8>(Weapon::RocketLauncher);
	if (Skill < 4 || !MyPawn || !(S.OwnedWeapons & QMove::WeaponBit(RL)) || S.Ammo[RL] == 0)
	{
		return false;
	}
	const bool bNoSelfDamage = (QLCvars::GetRules().DmFlags & QMove::DmFlag::NoSelfDamage) != 0;
	return bNoSelfDamage || MyPawn->GetCombat()->GetHealth() + MyPawn->GetCombat()->GetArmor() / 2 >= 90;
}

bool AQLBotController::StrafeJump(const QMove::PlayerMoveState& S, const Vec3& Toward, float DistanceAhead, Vec3& OutWish, int8& OutUp)
{
	const Vec3 Flat(S.Velocity.X, S.Velocity.Y, 0.f);
	const float Speed = QMove::Length2D(Flat);
	if (S.OnGround())
	{
		// a hop only where the straight run ahead is long and safe, from running speed, and not faster than the
		// path can be followed
		bHopping = DistanceAhead > 300.f && Speed > 250.f && Speed < 560.f && QMove::Dot(Flat, Toward) > 0.9f * Speed;
		if (!bHopping)
		{
			return false;
		}
		OutUp = 127; // jumps this tick, before ground friction (auto hop)
		HopSide = -HopSide;
	}
	else if (!bHopping)
	{
		return false;
	}
	// Quake's air acceleration adds at most wishspeed - (speed along the wish direction), capped at
	// accelerate * wishspeed * frametime: the most speed comes from the angle where both limits meet. Turn the
	// wish direction that far from the velocity, on the side that steers toward the path.
	const AQLPawn* MyPawn = GetQLPawn();
	const QMove::MoveSettings& Settings = MyPawn->GetQLMovement()->GetSettings();
	const float WishSpeed = Settings.Speed;
	const float AccelSpeed = Settings.AirAccel * WishSpeed * static_cast<float>(QL::TickMs / 1000.0);
	const Vec3 VelDir = Speed > 1.f ? Flat * (1.f / Speed) : Toward;
	float Angle = 0.f;
	if (Speed > WishSpeed - AccelSpeed)
	{
		Angle = std::acos(FMath::Clamp((WishSpeed - AccelSpeed) / Speed, -1.f, 1.f));
	}
	const float Cross = VelDir.X * Toward.Y - VelDir.Y * Toward.X;
	const float Off = QMove::RadToDeg(std::asin(FMath::Clamp(Cross, -1.f, 1.f)));
	const float Side = FMath::Abs(Off) < 3.f ? HopSide : (Off > 0.f ? 1.f : -1.f);
	const float C = std::cos(Angle * Side);
	const float Sn = std::sin(Angle * Side);
	OutWish = Vec3(VelDir.X * C - VelDir.Y * Sn, VelDir.X * Sn + VelDir.Y * C, 0.f);
	return true;
}

bool AQLBotController::FlagGoal(const QMove::PlayerMoveState& S, int32& OutNode, Vec3& OutPoint, float& OutScore, FString& OutActivity) const
{
	AQLPawn* Self = GetQLPawn();
	const FQLNavGraph* Graph = GetGraph();
	const EQLTeam Team = Self ? Self->GetTeam() : EQLTeam::None;
	if (!Graph || Team == EQLTeam::None)
	{
		return false;
	}
	const AQLFlag* OwnFlag = AQLFlag::Find(GetWorld(), Team);
	const AQLFlag* EnemyFlag = AQLFlag::Find(GetWorld(), Team == EQLTeam::Red ? EQLTeam::Blue : EQLTeam::Red);
	if (!OwnFlag || !EnemyFlag)
	{
		return false;
	}
	auto Target = [&](const FVector& Where, float Value, const TCHAR* What)
	{
		const Vec3 Point = QL::ToQuake(Where);
		const int32 Node = Graph->FindNode(Point, 160.f);
		if (Node < 0 || !TravelSeconds.IsValidIndex(Node) || TravelSeconds[Node] < 0.f)
		{
			return false;
		}
		OutNode = Node;
		OutPoint = Point;
		OutScore = Value / (TravelSeconds[Node] + 1.5f);
		OutActivity = What;
		return true;
	};
	// carrying the enemy flag: home (and wait there while the own flag is away)
	if (EnemyFlag->GetCarrier() == Self)
	{
		return Target(OwnFlag->GetBaseLocation(), 100000.f, TEXT("bring the flag home"));
	}
	// the own flag is away: return it where it lies, or hunt its carrier
	if (OwnFlag->GetState() == EQLFlagState::Dropped)
	{
		return Target(OwnFlag->GetActorLocation(), 400.f, TEXT("return the flag"));
	}
	if (const AQLPawn* Thief = OwnFlag->GetCarrier())
	{
		if (Target(Thief->GetActorLocation(), 300.f, TEXT("hunt the flag carrier")))
		{
			return true;
		}
	}
	// roles: the first, third ... player of the team attacks, the others defend (a lone player attacks)
	int32 Before = 0;
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		if (*It != Self && Self->IsTeammate(*It) && !It->GetQLMovement()->IsSpectator() && It->GetEntityId() < Self->GetEntityId())
		{
			++Before;
		}
	}
	const bool bAttacker = Before % 2 == 0;
	if (bAttacker)
	{
		if (EnemyFlag->GetState() != EQLFlagState::Carried)
		{
			return Target(EnemyFlag->GetActorLocation(), 250.f, TEXT("attack the flag"));
		}
		if (const AQLPawn* Mate = EnemyFlag->GetCarrier())
		{
			return Target(Mate->GetActorLocation(), 60.f, TEXT("escort the carrier"));
		}
		return false;
	}
	// defenders: back when the base is more than a few seconds away (near it: items and fights as usual)
	const int32 BaseNode = Graph->FindNode(QL::ToQuake(OwnFlag->GetBaseLocation()), 160.f);
	if (BaseNode >= 0 && TravelSeconds.IsValidIndex(BaseNode) && TravelSeconds[BaseNode] > 4.f)
	{
		return Target(OwnFlag->GetBaseLocation(), 150.f, TEXT("defend the base"));
	}
	return false;
}

bool AQLBotController::FollowTeam(const QMove::PlayerMoveState& S, double NowMs)
{
	AQLPawn* Self = GetQLPawn();
	const FQLNavGraph* Graph = GetGraph();
	if (!Self || !Graph || Self->GetTeam() == EQLTeam::None)
	{
		return false;
	}
	// the leader: the living teammate (or this bot) that joined first; the others stay close to it
	AQLPawn* Leader = Self;
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		AQLPawn* Other = *It;
		if (Other != Self && Self->IsTeammate(Other) && !Other->GetCombat()->IsDead()
			&& Other->GetQLMovement()->GetMoveState().Type == QMove::PmType::Normal && Other->GetEntityId() < Leader->GetEntityId())
		{
			Leader = Other;
		}
	}
	if (Leader == Self)
	{
		return false; // leads: roams like a lone bot, the team follows
	}
	const Vec3 LeaderPos = Leader->GetQLMovement()->GetMoveState().Origin;
	if (QMove::Length(LeaderPos - S.Origin) < 220.f)
	{
		Activity = FString::Printf(TEXT("with %s"), *Leader->GetDisplayName());
		if (Follower.HasPath() && Follower.GetStatus() == FQLBotPathFollower::EStatus::Arrived)
		{
			Follower.Clear();
		}
		return true;
	}
	const int32 Node = Graph->FindNode(LeaderPos, 128.f);
	if (Node >= 0 && (GoalNode != Node || !Follower.HasPath()) && NowMs - GoalSetMs > 400.0)
	{
		if (PlanTo(S, Node, LeaderPos, NowMs))
		{
			GoalItem = nullptr;
			Activity = FString::Printf(TEXT("follow %s"), *Leader->GetDisplayName());
		}
	}
	return Node >= 0;
}

void AQLBotController::Think(const QMove::PlayerMoveState& S, double NowMs)
{
	Perceive(S, NowMs);
	ChooseWeapon(S, NowMs);
	ChooseGoal(S, NowMs);
	if (QLCvars::BotDebug() && NowMs >= NextDebugMs)
	{
		NextDebugMs = NowMs + 1000.0;
		const AQLPawn* MyPawn = GetQLPawn();
		FString Goal;
		if (const AQLItem* Item = GoalItem.Get())
		{
			const Vec3 ItemPos = Item->GetQuakeOrigin();
			Goal = FString::Printf(TEXT(" [item at (%.0f %.0f %.0f) %s, %.0f u away, path %d]"), ItemPos.X, ItemPos.Y, ItemPos.Z,
				Item->IsAvailable() ? TEXT("there") : TEXT("respawning"), QMove::Length(ItemPos - S.Origin), static_cast<int32>(Follower.GetStatus()));
		}
		UE_LOG(LogQL, Display, TEXT("QLBOT %s: %s%s, at (%.0f %.0f %.0f) speed %.0f%s, health %d armor %d, weapon %d (owned 0x%02X), enemy %s%s, replans %d"),
			PlayerState ? *PlayerState->GetPlayerName() : TEXT("?"), *Activity, *Goal, S.Origin.X, S.Origin.Y, S.Origin.Z,
			QMove::Length2D(S.Velocity), bHopping ? TEXT(" hopping") : TEXT(""),
			MyPawn ? MyPawn->GetCombat()->GetHealth() : 0, MyPawn ? MyPawn->GetCombat()->GetArmor() : 0, S.Weapon, S.OwnedWeapons,
			Enemy.IsValid() ? *Enemy->GetDisplayName() : TEXT("none"), bEnemyVisible ? TEXT(" (in sight)") : TEXT(""), Replans);
	}
}

bool AQLBotController::CanSee(const Vec3& Eye, const AQLPawn* Target) const
{
	const QMove::PlayerMoveState& T = Target->GetQLMovement()->GetMoveState();
	FQLTraceProvider& Trace = SightTrace(GetWorld());
	// the eyes, the middle or the feet of the target: any clear line
	const Vec3 Points[3] = { T.Origin + Vec3(0.f, 0.f, T.ViewHeight), BoxCenter(T), T.Origin + Vec3(0.f, 0.f, QMove::Box::MinsZ + 6.f) };
	for (const Vec3& P : Points)
	{
		QMove::TraceResult Line;
		Trace.Trace(Line, Eye, P, Vec3(), Vec3());
		if (!Line.bStartSolid && Line.Fraction >= 1.f)
		{
			return true;
		}
	}
	return false;
}

void AQLBotController::Perceive(const QMove::PlayerMoveState& S, double NowMs)
{
	AQLPawn* Self = GetQLPawn();
	const Vec3 Eye = S.Origin + Vec3(0.f, 0.f, S.ViewHeight);
	Vec3 ViewDir;
	QMove::AngleVectors(ViewPitch, ViewYaw, &ViewDir, nullptr, nullptr);
	const float Aggression = GetProfile(ProfileIndex).Aggression;

	AQLPawn* Best = nullptr;
	float BestScore = -1.f;
	bool bBestVisible = false;
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		AQLPawn* Other = *It;
		if (Other == Self || (!Other->IsDummy() && !Other->GetPlayerState()))
		{
			continue; // not in the game (yet)
		}
		const QMove::PlayerMoveState& T = Other->GetQLMovement()->GetMoveState();
		if (T.Type == QMove::PmType::Spectator || Other->GetCombat()->IsDead() || Self->IsTeammate(Other))
		{
			continue;
		}
		const Vec3 ToTarget = BoxCenter(T) - Eye;
		const float Distance = QMove::Length(ToTarget);
		const bool bInvisible = (T.Powerups & QMove::Powerup::Invisibility) != 0;
		// sight: a wide field of view (about 200 degrees) and a clear line; invisible players only up close
		const bool bSeen = QMove::Dot(QMove::Normalized(ToTarget), ViewDir) > -0.17f && (!bInvisible || Distance < 192.f) && CanSee(Eye, Other);
		// hearing: shots, running footsteps, jumps, and whoever just hit us
		const bool bFiring = T.WeaponStateValue == QMove::WeaponState::Firing;
		const bool bHeard = (bFiring && Distance < 1500.f) || (T.OnGround() && QMove::Length2D(T.Velocity) > 250.f && Distance < 600.f)
			|| (!T.OnGround() && T.Velocity.Z > 200.f && Distance < 800.f) || (Other == LastAttacker.Get() && NowMs - LastAttackedMs < 1500.0);
		if (!bSeen && !bHeard)
		{
			continue;
		}
		// near, visible, weak, the one already fought
		const float Weak = 1.f + Aggression * (100.f - FMath::Min(Other->GetCombat()->GetHealth(), 100)) / 100.f;
		const float Score = 1000.f / (Distance + 100.f) * (bSeen ? 3.f : 1.f) * (Other == Enemy.Get() ? 1.5f : 1.f) * Weak;
		if (Score > BestScore)
		{
			Best = Other;
			BestScore = Score;
			bBestVisible = bSeen;
		}
	}
	if (Best)
	{
		if (bBestVisible && (!bEnemyVisible || Best != Enemy.Get()))
		{
			EnemySeenSinceMs = NowMs; // the reaction time starts
		}
		Enemy = Best;
		bEnemyVisible = bBestVisible;
		const QMove::PlayerMoveState& T = Best->GetQLMovement()->GetMoveState();
		EnemyLastPos = T.Origin;
		EnemyLastVel = T.Velocity;
		EnemyLastSeenMs = NowMs;
	}
	else
	{
		bEnemyVisible = false;
		if (Enemy.IsValid() && (NowMs - EnemyLastSeenMs > 6000.0 || Enemy->GetCombat()->IsDead()))
		{
			Enemy = nullptr;
		}
	}
}

void AQLBotController::ChooseWeapon(const QMove::PlayerMoveState& S, double NowMs)
{
	if (NowMs < NextWeaponSwitchMs)
	{
		return;
	}
	// in a fight the weapon for the distance; without an enemy a strong all-round weapon with some ammo, so the
	// next fight does not start with a switch
	const bool bIdle = !Enemy.IsValid();
	const float Distance = bIdle ? 600.f : QMove::Length(EnemyLastPos - S.Origin);
	const uint8 Favorite = GetProfile(ProfileIndex).FavoriteWeapon;
	auto Score = [&](uint8 W)
	{
		if (W == 0 || !(S.OwnedWeapons & QMove::WeaponBit(W)) || S.Ammo[W] == 0)
		{
			return -1.f;
		}
		const float Base = bIdle ? IdleWeaponScore(W) * ((S.Ammo[W] < 0 || S.Ammo[W] > 5) ? 1.f : 0.3f) : WeaponScore(W, Distance);
		return Base * (W == Favorite ? 1.25f : 1.f);
	};
	uint8 Best = 0;
	float BestScore = 0.f;
	for (uint8 W = 1; W < QMove::NumWeaponSlots; ++W)
	{
		const float Value = Score(W);
		if (Value > BestScore)
		{
			Best = W;
			BestScore = Value;
		}
	}
	const uint8 Current = WantedWeapon != 0 ? WantedWeapon : S.Weapon;
	if (Best != 0 && Best != Current && (Score(Current) < 0.f || BestScore > Score(Current) * 1.15f))
	{
		WantedWeapon = Best;
		NextWeaponSwitchMs = NowMs + SkillLevel.SwitchDelayMs * Random.FRandRange(0.7f, 1.3f);
	}
}

float AQLBotController::ItemValue(const AQLItem* Item, const QMove::PlayerMoveState& S) const
{
	const AQLPawn* MyPawn = GetQLPawn();
	const UQLCombatComponent* Combat = MyPawn->GetCombat();
	QMove::ItemTarget Target;
	Target.Health = Combat->GetHealth();
	Target.Armor = Combat->GetArmor();
	Target.MaxHealth = Combat->GetMaxHealth();
	Target.OwnedWeapons = S.OwnedWeapons;
	for (int32 W = 0; W < QMove::NumWeaponSlots; ++W)
	{
		Target.Ammo[W] = S.Ammo[W];
	}
	Target.Powerups = S.Powerups;
	Target.HoldableItem = Combat->GetHoldable();
	const QMove::ItemDef& Def = Item->GetDef();
	if (!QMove::CanPickup(Def, Target))
	{
		return 0.f;
	}
	const int32 Max = Target.MaxHealth;
	const uint8 Favorite = GetProfile(ProfileIndex).FavoriteWeapon;
	switch (Def.Category)
	{
	case QMove::ItemCategory::Health:
		if (Def.Id == QMove::ItemId::HealthMega)
		{
			return 55.f + FMath::Max(0, Max - Target.Health) * 0.6f;
		}
		return FMath::Min(Def.Param, FMath::Max(0, (Def.Param <= 5 ? 2 * Max : Max) - Target.Health)) * (Target.Health < Max / 2 ? 1.6f : 0.8f);
	case QMove::ItemCategory::Armor:
		return Def.Id == QMove::ItemId::ArmorRed ? 65.f : Def.Id == QMove::ItemId::ArmorYellow ? 42.f : Def.Id == QMove::ItemId::ArmorGreen ? 20.f : 5.f;
	case QMove::ItemCategory::Weapon:
	{
		if (Target.OwnedWeapons & QMove::WeaponBit(Def.Param))
		{
			return Target.Ammo[Def.Param] >= 0 && Target.Ammo[Def.Param] < 20 ? 8.f : 2.f;
		}
		static const float Base[QMove::NumWeaponSlots] = { 0.f, 0.f, 8.f, 28.f, 28.f, 62.f, 58.f, 58.f, 45.f };
		return Base[FMath::Clamp(Def.Param, 0, QMove::NumWeaponSlots - 1)] * (Def.Param == Favorite ? 1.3f : 1.f);
	}
	case QMove::ItemCategory::Ammo:
		if (!(Target.OwnedWeapons & QMove::WeaponBit(Def.Param)) || Target.Ammo[Def.Param] < 0)
		{
			return 1.f;
		}
		return 14.f * (1.f - FMath::Min(Target.Ammo[Def.Param], 100) / 100.f);
	case QMove::ItemCategory::Powerup:
		return Def.Id == QMove::ItemId::Quad ? 120.f : 90.f;
	case QMove::ItemCategory::Holdable:
		return 18.f;
	default:
		return 0.f;
	}
}

int32 AQLBotController::NodeOfItem(AQLItem* Item)
{
	if (const int32* Known = ItemNodes.Find(Item))
	{
		return *Known;
	}
	const FQLNavGraph* Graph = GetGraph();
	const int32 Node = Graph ? Graph->FindNode(Item->GetQuakeOrigin() + Vec3(0.f, 0.f, 9.125f), 64.f) : -1;
	ItemNodes.Add(Item, Node);
	return Node;
}

int32 AQLBotController::FindCoverNode(const QMove::PlayerMoveState& S) const
{
	const FQLNavGraph* Graph = GetGraph();
	const AQLPawn* Target = Enemy.Get();
	if (!Graph || !Target || TravelSeconds.Num() != Graph->NumNodes())
	{
		return -1;
	}
	const QMove::PlayerMoveState& T = Target->GetQLMovement()->GetMoveState();
	const Vec3 EnemyEye = T.Origin + Vec3(0.f, 0.f, T.ViewHeight);
	FQLTraceProvider& Trace = SightTrace(GetWorld());
	int32 Best = -1;
	float BestScore = -1.f;
	FRandomStream Pick(static_cast<int32>(GetWorld()->GetTimeSeconds() * 10.0) ^ ProfileIndex);
	for (int32 Try = 0; Try < 60; ++Try)
	{
		const int32 Node = Pick.RandRange(0, Graph->NumNodes() - 1);
		const float Seconds = TravelSeconds[Node];
		if (Seconds < 0.4f || Seconds > 3.f)
		{
			continue;
		}
		const Vec3 Spot = Graph->GetNode(Node).Origin + Vec3(0.f, 0.f, 26.f);
		QMove::TraceResult Line;
		Trace.Trace(Line, EnemyEye, Spot, Vec3(), Vec3());
		if (Line.Fraction >= 1.f)
		{
			continue; // the enemy would see it
		}
		const float Score = QMove::Length(Spot - EnemyEye) / (Seconds + 0.5f);
		if (Score > BestScore)
		{
			Best = Node;
			BestScore = Score;
		}
	}
	return Best;
}

bool AQLBotController::PlanTo(const QMove::PlayerMoveState& S, int32 Node, const Vec3& FinalPoint, double NowMs)
{
	const FQLNavGraph* Graph = GetGraph();
	const int32 Here = Graph ? Graph->FindNode(S.Origin, 96.f) : -1;
	TArray<int32> Path;
	if (Here < 0 || Node < 0 || !Graph->FindPath(Here, Node, Path, nullptr, CanRocketJump(S)))
	{
		return false;
	}
	Follower.SetPath(Graph, Path, FinalPoint, NowMs);
	GoalNode = Node;
	GoalSetMs = NowMs;
	return true;
}

void AQLBotController::ChooseGoal(const QMove::PlayerMoveState& S, double NowMs)
{
	const FQLNavGraph* Graph = GetGraph();
	AQLPawn* MyPawn = GetQLPawn();
	if (!Graph || !MyPawn)
	{
		Activity = TEXT("waiting for the navigation");
		return;
	}
	if (!S.OnGround() && Follower.HasPath())
	{
		return; // decide again after landing
	}
	const int32 Here = Graph->FindNode(S.Origin, 96.f);
	if (Here < 0)
	{
		Activity = TEXT("off the navigation");
		return;
	}
	const bool bRocketJumps = CanRocketJump(S);
	if (Here != TravelFromNode || TravelSeconds.Num() != Graph->NumNodes() || bRocketJumps != bTravelRocketJumps)
	{
		Graph->TravelTimes(Here, TravelSeconds, bRocketJumps);
		TravelFromNode = Here;
		bTravelRocketJumps = bRocketJumps;
	}
	const FQLBotProfile& Profile = GetProfile(ProfileIndex);
	const UQLCombatComponent* Combat = MyPawn->GetCombat();
	const FQLRules Rules = QLCvars::GetRules();
	const double WorldSeconds = GetWorld()->GetTimeSeconds();
	const bool bFighting = Enemy.IsValid() && NowMs - EnemyLastSeenMs < 3000.0;

	// weak: fight on with vampiric damage (it heals), otherwise get health or get out of sight
	const int32 Health = Combat->GetHealth();
	const float RetreatBelow = Rules.Vampiric > 0.f ? 25.f : 45.f + 35.f * (1.f - Profile.Aggression);
	bRetreating = bFighting && Health < RetreatBelow;

	// the best item: value per travel time, items about to respawn when it times them
	AQLItem* BestItem = nullptr;
	float BestItemScore = 0.f;
	if (const UQLWorldSubsystem* Volumes = GetWorld()->GetSubsystem<UQLWorldSubsystem>())
	{
		for (const TWeakObjectPtr<AQLItem>& Weak : Volumes->GetItems())
		{
			AQLItem* Item = Weak.Get();
			if (!Item)
			{
				continue;
			}
			const int32 Node = NodeOfItem(Item);
			if (Node < 0 || TravelSeconds[Node] < 0.f)
			{
				continue;
			}
			float Value = ItemValue(Item, S);
			if (Value <= 0.f)
			{
				continue;
			}
			const QMove::ItemCategory Category = Item->GetDef().Category;
			if (bRetreating)
			{
				Value *= (Category == QMove::ItemCategory::Health || Category == QMove::ItemCategory::Armor) ? 3.f : 0.2f;
			}
			else if (bFighting && Category != QMove::ItemCategory::Powerup && Category != QMove::ItemCategory::Health)
			{
				Value *= 0.6f; // the fight first
			}
			float Seconds = TravelSeconds[Node];
			if (!Item->IsAvailable())
			{
				const double Left = Item->GetRespawnTime() - WorldSeconds;
				if (!SkillLevel.bItemTiming || Item->GetRespawnTime() <= 0.0 || Left > Seconds + 6.0)
				{
					continue;
				}
				Seconds = FMath::Max(Seconds, static_cast<float>(Left)) + 0.5f;
			}
			// stay with the current goal unless something is clearly better
			const float Score = Value / (Seconds + 1.5f) * (Item == GoalItem.Get() ? 1.25f : 1.f);
			if (Score > BestItemScore)
			{
				BestItem = Item;
				BestItemScore = Score;
			}
		}
	}

	// chase: aggressive bots go after the enemy (more so after weak ones)
	float ChaseScore = 0.f;
	int32 ChaseNode = -1;
	if (bFighting && !bRetreating && Enemy.IsValid())
	{
		ChaseNode = Graph->FindNode(EnemyLastPos, 96.f);
		if (ChaseNode >= 0 && TravelSeconds[ChaseNode] >= 0.f)
		{
			const float Weak = 1.f + (100.f - FMath::Min(Enemy->GetCombat()->GetHealth(), 100)) / 100.f;
			ChaseScore = 30.f * Profile.Aggression * Weak / (TravelSeconds[ChaseNode] + 1.5f);
			// a fight in sight: keep the distance of the weapon rather than running into it
			if (bEnemyVisible && TravelSeconds[ChaseNode] < 1.5f)
			{
				ChaseScore *= 0.3f;
			}
		}
	}

	// CTF: the flags before items and chases (the carrier runs home even when weak)
	{
		int32 FlagNode = -1;
		Vec3 FlagPoint;
		float FlagScore = 0.f;
		FString FlagActivity;
		if (FlagGoal(S, FlagNode, FlagPoint, FlagScore, FlagActivity) && FlagScore > FMath::Max(BestItemScore, ChaseScore)
			&& (!bRetreating || FlagScore > 1000.f))
		{
			// moving targets (a carrier) are planned again every second
			if (GoalNode != FlagNode || !Follower.HasPath() || (NowMs - GoalSetMs > 1000.0 && FlagActivity.Contains(TEXT("carrier"))))
			{
				if (PlanTo(S, FlagNode, FlagPoint, NowMs))
				{
					GoalItem = nullptr;
					const Vec3 NodeAt = Graph->GetNode(FlagNode).Origin;
					Activity = FString::Printf(TEXT("%s [node %d at (%.0f %.0f %.0f) for (%.0f %.0f %.0f)]"), *FlagActivity, FlagNode, NodeAt.X, NodeAt.Y, NodeAt.Z,
						FlagPoint.X, FlagPoint.Y, FlagPoint.Z);
				}
			}
			return;
		}
	}

	// out of sight when weak and there is no health to get
	if (bRetreating && BestItemScore < 8.f)
	{
		const int32 Cover = FindCoverNode(S);
		if (Cover >= 0 && (GoalNode != Cover || !Follower.HasPath()))
		{
			if (PlanTo(S, Cover, Graph->GetNode(Cover).Origin, NowMs))
			{
				GoalItem = nullptr;
				Activity = TEXT("retreat to cover");
			}
		}
		return;
	}

	if (ChaseScore > BestItemScore && ChaseNode >= 0)
	{
		if (GoalNode != ChaseNode || !Follower.HasPath())
		{
			if (PlanTo(S, ChaseNode, EnemyLastPos, NowMs))
			{
				GoalItem = nullptr;
				Activity = FString::Printf(TEXT("chase %s"), *Enemy->GetDisplayName());
			}
		}
		return;
	}

	if (BestItem)
	{
		const int32 Node = NodeOfItem(BestItem);
		if (BestItem != GoalItem.Get() || !Follower.HasPath() || Follower.GetGoalNode() != Node)
		{
			if (PlanTo(S, Node, BestItem->GetQuakeOrigin(), NowMs))
			{
				GoalItem = BestItem;
				Activity = FString::Printf(TEXT("%s %s"), bRetreating ? TEXT("retreat to") : TEXT("get"), UTF8_TO_TCHAR(BestItem->GetDef().ShortName));
			}
		}
		// at the item and it is not there yet (timed): wait (camping bots like to)
		return;
	}

	// team modes (Clan Arena has no items): stay with the team
	if (!bFighting && FollowTeam(S, NowMs))
	{
		return;
	}

	// nothing to get: roam somewhere a few seconds away (campers stay longer)
	if (!Follower.HasPath() || Follower.GetStatus() == FQLBotPathFollower::EStatus::Arrived)
	{
		if (Follower.GetStatus() == FQLBotPathFollower::EStatus::Arrived && NowMs - GoalSetMs < 2000.0 + 8000.0 * Profile.Camping)
		{
			Activity = TEXT("wait");
			return;
		}
		for (int32 Try = 0; Try < 40; ++Try)
		{
			const int32 Node = Random.RandRange(0, Graph->NumNodes() - 1);
			if (TravelSeconds[Node] > 2.f && TravelSeconds[Node] < 9.f && PlanTo(S, Node, Graph->GetNode(Node).Origin, NowMs))
			{
				GoalItem = nullptr;
				Activity = TEXT("roam");
				break;
			}
		}
	}
}

QMove::Vec3 AQLBotController::LaggedEnemyCenter(const AQLPawn* Target, double NowMs)
{
	const Vec3 Now = BoxCenter(Target->GetQLMovement()->GetMoveState());
	if (TrackedEnemy.Get() != Target)
	{
		TrackedEnemy = const_cast<AQLPawn*>(Target);
		EnemyTrack.Reset();
	}
	if (EnemyTrack.Num() == 0 || NowMs - EnemyTrack.Last().Ms >= 5.0)
	{
		EnemyTrack.Add(FTrackSample{ NowMs, Now });
	}
	while (EnemyTrack.Num() > 2 && NowMs - EnemyTrack[1].Ms > SkillLevel.TrackLagMs)
	{
		EnemyTrack.RemoveAt(0, EAllowShrinking::No);
	}
	// the position TrackLagMs ago, blended between the two samples around it (a teleport resets it)
	const double Want = NowMs - SkillLevel.TrackLagMs;
	for (int32 I = EnemyTrack.Num() - 1; I > 0; --I)
	{
		const FTrackSample& A = EnemyTrack[I - 1];
		const FTrackSample& B = EnemyTrack[I];
		if (A.Ms <= Want && Want <= B.Ms)
		{
			if (QMove::Length(B.Center - A.Center) > 200.f)
			{
				return Now;
			}
			const float F = B.Ms > A.Ms ? static_cast<float>((Want - A.Ms) / (B.Ms - A.Ms)) : 1.f;
			return A.Center + (B.Center - A.Center) * F;
		}
	}
	return EnemyTrack[0].Center;
}

void AQLBotController::Aim(const QMove::PlayerMoveState& S, double NowMs, float DtSeconds, float MoveYaw, bool& bOutFire)
{
	bOutFire = false;
	const Vec3 Eye = S.Origin + Vec3(0.f, 0.f, S.ViewHeight);
	const AQLPawn* Target = Enemy.Get();
	const AQLPawn* Self = GetQLPawn();
	float WantPitch = 0.f;
	float WantYaw = MoveYaw;
	bool bAiming = false;
	Vec3 AimPoint;
	const uint8 Held = S.Weapon;
	if (Follower.WantsRocketJump() || (Follower.IsRocketJumpAhead() && S.OnGround() && QMove::Length2D(S.Velocity) < 120.f))
	{
		// about to rocket jump: down at the feet, toward the landing (no shooting at enemies now)
		WantPitch = FQLBotPathFollower::RocketJumpPitch;
	}
	else if (Target && bEnemyVisible)
	{
		const QMove::PlayerMoveState& T = Target->GetQLMovement()->GetMoveState();
		// the lightning gun and the machinegun follow the target a little late (a human tracking a strafing
		// player), the other weapons aim at where it is now
		const bool bContinuous = Held == static_cast<uint8>(Weapon::LightningGun) || Held == static_cast<uint8>(Weapon::Machinegun);
		AimPoint = bContinuous ? LaggedEnemyCenter(Target, NowMs) : BoxCenter(T);
		const QMove::WeaponSettings& W = Self->GetCombat()->GetWeaponSettings();
		const float Speed = Held == static_cast<uint8>(Weapon::RocketLauncher) ? W.VelocityRocket
			: Held == static_cast<uint8>(Weapon::PlasmaGun) ? W.VelocityPlasma
			: Held == static_cast<uint8>(Weapon::GrenadeLauncher) ? W.VelocityGrenade : 0.f;
		if (Speed > 0.f)
		{
			// lead the projectile; rockets at the feet of a player on the ground (better bots)
			const bool bFeet = (Held == static_cast<uint8>(Weapon::RocketLauncher) || Held == static_cast<uint8>(Weapon::GrenadeLauncher))
				&& T.OnGround() && Skill >= 3 && QMove::Length(AimPoint - Eye) > 160.f;
			const Vec3 Base = bFeet ? T.Origin + Vec3(0.f, 0.f, QMove::Box::MinsZ + 6.f) : AimPoint;
			Vec3 Predicted = Base;
			for (int32 I = 0; I < 2; ++I)
			{
				const float Time = QMove::Length(Predicted - Eye) / Speed;
				Predicted = Base + T.Velocity * (Time * SkillLevel.LeadQuality);
				if (!T.OnGround())
				{
					Predicted.Z -= 0.5f * 800.f * Time * Time * SkillLevel.LeadQuality;
				}
			}
			AimPoint = Predicted;
		}
		Vec3 Dir = AimPoint - Eye;
		if (Held == static_cast<uint8>(Weapon::GrenadeLauncher))
		{
			// the arc: launch angle for the distance, then undo the launcher's upward tilt
			const float X = QMove::Length2D(Dir);
			const float Y = Dir.Z;
			const float V = Speed;
			const float G = 800.f;
			const float Root = V * V * V * V - G * (G * X * X + 2.f * Y * V * V);
			if (Root >= 0.f && X > 1.f)
			{
				const float Theta = std::atan((V * V - std::sqrt(Root)) / (G * X));
				Vec3 Flat = Dir;
				Flat.Z = 0.f;
				QMove::Normalize(Flat);
				const Vec3 Launch = Flat * std::cos(Theta) + Vec3(0.f, 0.f, std::sin(Theta));
				const float A = 0.2f * Launch.Z + std::sqrt(0.04f * Launch.Z * Launch.Z + 0.96f);
				Dir = Launch * A - Vec3(0.f, 0.f, 0.2f);
			}
		}
		DirToAngles(Dir, WantPitch, WantYaw);
		// a wandering aim error, larger at fast targets
		if (NowMs >= NextAimErrorMs)
		{
			const float Size = SkillLevel.AimErrorDeg * GetProfile(ProfileIndex).Accuracy * (1.f + QMove::Length(T.Velocity) / 700.f);
			const float Angle = Random.FRandRange(0.f, 2.f * PI);
			const float Radius = Size * FMath::Sqrt(Random.FRand());
			AimErrorTarget = FVector2D(Radius * std::sin(Angle) * 0.6f, Radius * std::cos(Angle));
			NextAimErrorMs = NowMs + Random.FRandRange(150.f, 380.f);
		}
		AimError += (AimErrorTarget - AimError) * FMath::Min(1.f, DtSeconds * 6.f);
		WantPitch += static_cast<float>(AimError.X);
		WantYaw += static_cast<float>(AimError.Y);
		bAiming = true;
	}
	else if (Target && NowMs - EnemyLastSeenMs < 2500.0)
	{
		// where it was last seen or heard
		DirToAngles(EnemyLastPos + Vec3(0.f, 0.f, 20.f) - Eye, WantPitch, WantYaw);
	}

	// turn no faster than the skill allows
	const float MaxTurn = SkillLevel.TurnSpeed * DtSeconds;
	ViewYaw = QMove::NormalizeAngle180(ViewYaw + FMath::Clamp(AngleDiff(WantYaw, ViewYaw), -MaxTurn, MaxTurn));
	ViewPitch = FMath::Clamp(ViewPitch + FMath::Clamp(AngleDiff(WantPitch, ViewPitch), -MaxTurn, MaxTurn), -85.f, 85.f);

	if (!bAiming || NowMs - EnemySeenSinceMs < SkillLevel.ReactionMs)
	{
		return;
	}
	// fire when the view is on the target (projectiles need less precision); weapon ranges
	const float Distance = QMove::Length(AimPoint - Eye);
	if ((Held == static_cast<uint8>(Weapon::LightningGun) && Distance > 790.f) || (Held == static_cast<uint8>(Weapon::Gauntlet) && Distance > 56.f))
	{
		return;
	}
	float AimPitch = 0.f, AimYaw = 0.f;
	DirToAngles(AimPoint - Eye, AimPitch, AimYaw);
	const float Off = FMath::Sqrt(FMath::Square(AngleDiff(AimYaw, ViewYaw)) + FMath::Square(AngleDiff(AimPitch, ViewPitch)));
	const float TargetSize = QMove::RadToDeg(std::atan2(18.f, FMath::Max(Distance, 1.f)));
	float Tolerance = TargetSize * (1.9f - 0.15f * Skill);
	switch (static_cast<Weapon>(Held))
	{
	case Weapon::RocketLauncher:
	case Weapon::GrenadeLauncher:
	case Weapon::PlasmaGun:
		Tolerance = FMath::Max(Tolerance, 6.f);
		break;
	case Weapon::Machinegun:
	case Weapon::LightningGun:
	case Weapon::Shotgun:
		Tolerance = FMath::Max(Tolerance * 1.5f, 3.f);
		break;
	default:
		break;
	}
	if (Held == static_cast<uint8>(Weapon::GrenadeLauncher))
	{
		// the arc is aimed above the target: judge by the yaw only
		bOutFire = FMath::Abs(AngleDiff(WantYaw, ViewYaw)) < Tolerance;
		return;
	}
	bOutFire = Off < Tolerance;
}
