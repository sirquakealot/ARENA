#include "QLMovementComponent.h"

#include "Components/BoxComponent.h"
#include "Engine/World.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "EngineUtils.h"
#include "Net/UnrealNetwork.h"
#include "AudioMixerBlueprintLibrary.h"
#include "QLBspMap.h"
#include "QLBot.h"
#include "QLCombatComponent.h"
#include "QLEffects.h"
#include "QLQuakeSounds.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLDiag.h"
#include "QLGameState.h"
#include "QLPlayerState.h"
#include "QLPawn.h"
#include "QLPlayerController.h"
#include "QLVolumes.h"
#include "QLMovers.h"
#include "QMoveNet.h"
#include "QPmove.h"
#include "QRules.h"
#include "QLDynamicLights.h"
#include "QLServerLog.h"

namespace
{
	constexpr double StepSmoothMs = 200.0;      // step-up view smoothing
	constexpr float MaxStepChange = 32.f;       // at most this far below while steps pile up
	constexpr float CrouchViewSpeed = 140.f;    // u/s: 14 u in 100 ms
	constexpr double LandDeflectMs = 150.0;
	constexpr double LandReturnMs = 300.0;
	constexpr double CorrectionSmoothMs = 100.0;
	constexpr float CorrectionSnapDistance = 64.f;
	constexpr double MaxExtrapolationMs = 50.0;
	constexpr double ClockWindowMs = 1000.0;
	constexpr double WarmupMs = 3000.0;
	constexpr float MaxPitch = 88.f;
	// Every packet repeats all commands the server hasn't acknowledged yet (at least 4, at most 32 = 250 ms),
	// so lost or reordered packets don't lose commands.
	constexpr int32 MinRedundantCommands = 4;
	constexpr int32 MaxCommandsPerPacket = 32;

	enum : uint8
	{
		RepDucked = 1 << 0,
		RepDead = 1 << 1,
		RepSpectator = 1 << 2,
		RepOnGround = 1 << 3, // for the other players' models (legs animation)
		RepSwimming = 1 << 4,
		RepFiring = 1 << 5,   // attack held with a usable weapon (firing loops: gauntlet, lightning gun)
	};

	float LerpAngle(float A, float B, float Alpha)
	{
		return A + FRotator::NormalizeAxis(B - A) * Alpha;
	}
}

UQLMovementComponent::UQLMovementComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
	bAutoUpdateTickRegistration = false;
	bUpdateOnlyIfRendered = false;
	bConstrainToPlane = false;
	SetIsReplicatedByDefault(true);
	Clock.SetTickRate(QL::TickRate);
}

void UQLMovementComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME_CONDITION(UQLMovementComponent, RepMove, COND_SkipOwner);
	DOREPLIFETIME_CONDITION(UQLMovementComponent, MoverClockOffset, COND_OwnerOnly);
}

void UQLMovementComponent::BeginPlay()
{
	Super::BeginPlay();
	Trace.Init(GetWorld(), GetOwner());
	QLCvars::ReadMoveSettings(Settings);
	History.SetNum(HistorySize);
}

void UQLMovementComponent::Spawn(const FVector& BoxCenter, float Yaw)
{
	// the command clock keeps running across respawns (remote interpolation and acks rely on it), and the
	// angle reset counter keeps counting (the owner snaps its view to the new angles)
	const double CommandTime = State.CommandTime;
	const uint8 ResetCount = State.AngleResetCount;
	State = QMove::PlayerMoveState();
	State.CommandTime = CommandTime;
	State.AngleResetCount = ResetCount;
	State.Origin = QL::ToQuake(BoxCenter) - QL::BoxCenterOffset(QMove::Box::MaxsZStanding);
	State.Flags = QMove::PmFlag::Respawned;
	QMove::ForceViewAngles(State, 0.f, Yaw);
	if (PawnOwner && PawnOwner->HasAuthority())
	{
		if (UQLCombatComponent* Combat = GetCombat())
		{
			Combat->ResetForSpawn(State); // health, armor, weapons and ammo (sections 15, 16, 21)
		}
	}
	ViewState = State;
	PreviousTickState = State;
	Clock.Reset();
	ViewPitch = 0.f;
	ViewYaw = Yaw;
	// a client's own spawn here is only a guess (BeginPlay with the replicated actor rotation, which is zero): it must
	// not count as an angle reset, or the server's reset (the spawn point's view) looks already seen when its state
	// arrives - every joining player looked east (yaw 0), often into a wall
	if (PawnOwner && !PawnOwner->HasAuthority())
	{
		State.AngleResetCount = ResetCount;
		ViewState.AngleResetCount = ResetCount;
		PreviousTickState.AngleResetCount = ResetCount;
	}
	SeenAngleResetCount = State.AngleResetCount;
	// the local player (offline, listen host) starts the new life with its spawn weapon, not the last life's choice
	// (a client does this when the respawn's angle reset arrives, see TickLocal)
	if (AQLPlayerController* Local = PawnOwner ? Cast<AQLPlayerController>(PawnOwner->GetController()) : nullptr; Local && Local->IsLocalController())
	{
		Local->ResetWeaponSelection(State.OwnedWeapons);
	}
	ResetViewSmoothing();
	PlaceActor(State);
	if (PawnOwner && PawnOwner->HasAuthority())
	{
		UpdateRepMove();
	}
}

void UQLMovementComponent::SetViewAngles(float Pitch, float Yaw)
{
	ViewPitch = FMath::Clamp(Pitch, -MaxPitch, MaxPitch);
	ViewYaw = FRotator::NormalizeAxis(Yaw);
}

AQLPlayerController* UQLMovementComponent::GetLocalController() const
{
	AQLPlayerController* Controller = PawnOwner ? Cast<AQLPlayerController>(PawnOwner->GetController()) : nullptr;
	return (Controller && Controller->IsLocalController()) ? Controller : nullptr;
}

UQLCombatComponent* UQLMovementComponent::GetCombat() const
{
	const AQLPawn* Pawn = Cast<AQLPawn>(PawnOwner);
	return Pawn ? Pawn->GetCombat() : nullptr;
}

void UQLMovementComponent::UpdateSettings()
{
	// the server's values decide; clients predict with the replicated copy
	if (PawnOwner->HasAuthority())
	{
		QLCvars::ReadMoveSettings(Settings);
		return;
	}
	const AQLGameState* GameState = GetWorld() ? GetWorld()->GetGameState<AQLGameState>() : nullptr;
	if (!GameState || !GameState->GetMoveSettings(Settings))
	{
		QLCvars::ReadMoveSettings(Settings);
	}
}

void UQLMovementComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (!UpdatedComponent || !PawnOwner)
	{
		return;
	}
	if (AQLPawn* QLPawn = Cast<AQLPawn>(PawnOwner))
	{
		QLPawn->UpdateRaceCollision();
		QLPawn->UpdateFog();
	}

	// Real elapsed time, not the world's DeltaTime: UE clamps very short frames up to 0.5 ms, which
	// would make the 128 Hz clock run fast at thousands of fps (and the server reject the extra commands).
	const double NowSeconds = FPlatformTime::Seconds();
	const double FrameMs = LastTickSeconds > 0.0 ? FMath::Clamp((NowSeconds - LastTickSeconds) * 1000.0, 0.0, 500.0)
		: static_cast<double>(DeltaTime) * 1000.0;
	LastTickSeconds = NowSeconds;
	RealTimeMs += FrameMs;
	UpdateSettings();
	CountSecond();

	if (AQLPlayerController* Controller = GetLocalController())
	{
		TickLocal(Controller, FrameMs);
	}
	else if (PawnOwner->HasAuthority())
	{
		const AQLPawn* Pawn = Cast<AQLPawn>(PawnOwner);
		if (Pawn && Pawn->IsDummy())
		{
			TickDummy(FrameMs);
		}
		else if (AQLBotController* Bot = Cast<AQLBotController>(PawnOwner->GetController()))
		{
			TickBot(Bot, FrameMs);
		}
		else
		{
			TickServerRemote(FrameMs);
		}
	}
	else
	{
		TickSimulatedProxy();
	}
}

// -------------------------------------------------------------------------------------------------
// Local player (offline, listen host, client prediction)

void UQLMovementComponent::TickLocal(AQLPlayerController* Controller, double FrameMs)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(QLTickLocal);
	const bool bClient = !PawnOwner->HasAuthority();
	TickTestAudio();
	if (!bClient)
	{
		TickTestShots(Controller);
	}
	else if (!bWorldReady)
	{
		// a Quake map is still loading on this client: no movement and no commands until its collision exists
		bWorldReady = true;
		for (TActorIterator<AQLBspMap> It(GetWorld()); It; ++It)
		{
			bWorldReady &= It->IsLoaded();
		}
		if (!bWorldReady)
		{
			return;
		}
	}

	// the server (or a teleporter) forced new view angles
	if (State.AngleResetCount != SeenAngleResetCount)
	{
		SeenAngleResetCount = State.AngleResetCount;
		// the forced angles (a server reset comes back with the later commands' old view in ViewPitch / ViewYaw)
		SetViewAngles(State.ForcedPitch, State.ForcedYaw);
		ResetViewSmoothing();
		// respawned (not a teleporter): start with the spawn weapon. Online the server has often cleared the respawn
		// flag again by the time its state arrives, so coming back from death or spectating counts too.
		if ((State.Flags & QMove::PmFlag::Respawned) || TypeBeforeAngleReset != QMove::PmType::Normal)
		{
			Controller->ResetWeaponSelection(State.OwnedWeapons);
		}
	}
	TypeBeforeAngleReset = State.Type;

	// mouse look: every rendered frame, before the movement step and the camera update
	ApplyMouseLook(Controller);

	// lag compensation: the server time of the other players as they are on screen now
	OwnViewTime = ComputeViewTime();

	int32 Due = Clock.Advance(FrameMs);
	if (bClient && QLCvars::TestSpeedhack() > 0)
	{
		Due *= 1 + QLCvars::TestSpeedhack(); // test only: a cheating client running too fast
	}
	for (int32 I = 0; I < Due; ++I)
	{
		PreviousTickState = State;
		ApplyTestInput(Controller);
		QMove::UserCmd Cmd = BuildCommand(QL::TickMs, Controller);
		Cmd.Sequence = ++CommandSequence;
		const uint8 ResetBefore = State.AngleResetCount;
		SimulateCommand(State, Cmd, true);
		if (State.AngleResetCount != ResetBefore)
		{
			PreviousTickState = State; // teleported: no interpolation across it
		}
		if (bClient)
		{
			History[Cmd.Sequence % HistorySize] = FPredictedTick{ Cmd, State };
			SendCommands();
		}
		Controller->ClearLatchedButtons();
		if (RealTimeMs > WarmupMs)
		{
			TestHighestZ = FMath::Max(TestHighestZ, State.Origin.Z + QMove::Box::MinsZ);
		}
	}
	TicksLastFrame = Due;
	if (!bClient && Due > 0)
	{
		UpdateRepMove();
	}

	const double Leftover = Clock.GetLeftoverMs();
	ViewState = State;
	PartialStepOffset = 0.f;
	if (QLCvars::ViewMode() == 1)
	{
		// interpolate between the last two ticks (smoother, up to one tick later)
		const float Alpha = static_cast<float>(Leftover / QL::TickMs);
		ViewState.Origin = PreviousTickState.Origin + (State.Origin - PreviousTickState.Origin) * Alpha;
	}
	else if (Leftover > 0.01)
	{
		// partial-tick prediction: advance a throwaway copy by the leftover time with the newest input
		QMove::StepOptions Options;
		Options.bPartial = true;
		QMove::StepOutput PartialOut;
		QMove::Step(ViewState, BuildCommand(Leftover, Controller), Settings, Trace, &PartialOut, Options);
		// a step up already in this partial tick: until the real tick takes it (and eases it over 200 ms), the
		// view stays at the height before the step; otherwise it would jump up for a few frames and come back
		// down when the easing starts (everything on screen slid up and down on stairs)
		for (int32 I = 0; I < PartialOut.NumEvents; ++I)
		{
			if (PartialOut.Events[I].Type == QMove::MoveEvent::Step && PartialOut.Events[I].Value > 2.f)
			{
				PartialStepOffset -= PartialOut.Events[I].Value;
			}
		}
	}
	ViewState.Origin += CurrentCorrectionOffset();

	PlaceActor(State);
	UpdateView(Controller);

	// automated network test: report and quit after cl_testDuration seconds
	const float Duration = QLCvars::TestDuration();
	if (Duration > 0.f && !bTestReported && RealTimeMs > Duration * 1000.0)
	{
		bTestReported = true;
		UE_LOG(LogQL, Display, TEXT("QLNET client summary: %s, %.1f s, %u commands, acks/s %.1f, corrections %d (after %.0f s warm-up: %d), last error %.3f u"),
			bClient ? TEXT("client") : TEXT("server/offline"), RealTimeMs / 1000.0, CommandSequence, AcksPerSecond, Corrections,
			WarmupMs / 1000.0, CorrectionsAfterWarmup, LastCorrectionError);
		if (const UQLCombatComponent* Combat = GetCombat())
		{
			if (QLCvars::TestInput() == 2)
			{
				UE_LOG(LogQL, Display, TEXT("QLNET shooter test (weapon %d): %d shots fired at the target, %d hits confirmed by the server"),
					QLCvars::TestWeapon(), Combat->GetTestShotsFired(), Combat->GetTestHitsConfirmed());
			}
			else if (QLCvars::TestInput() == 3)
			{
				UE_LOG(LogQL, Display, TEXT("QLNET rocket jump test: %d rockets, highest point %.1f u above the floor, now at %.1f (%s)"),
					Combat->GetTestShotsFired(), TestHighestZ, State.Origin.Z + QMove::Box::MinsZ, State.OnGround() ? TEXT("on the ground") : TEXT("in the air"));
			}
		}
		for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
		{
			if (*It == PawnOwner)
			{
				continue;
			}
			const UQLMovementComponent* Remote = It->GetQLMovement();
			if (It->IsDummy() && It->HasAuthority())
			{
				const QMove::PlayerMoveState& R = Remote->GetMoveState();
				UE_LOG(LogQL, Display, TEXT("QLNET %s: health %d, %s, origin (%.0f %.0f %.0f)"), *It->GetDisplayName(), It->GetCombat()->GetHealth(),
					R.Type == QMove::PmType::Dead ? TEXT("dead") : TEXT("alive"), R.Origin.X, R.Origin.Y, R.Origin.Z);
				continue;
			}
			UE_LOG(LogQL, Display, TEXT("QLNET remote player %d: %.1f snapshots/s, interpolation delay %.1f ms, extrapolated %.1f %% of frames"),
				It->GetEntityId(), Remote->GetRemoteSnapshotsPerSecond(), Remote->GetRemoteInterpDelayMs(), Remote->GetRemoteExtrapolatedPercent());
		}
		Controller->ConsoleCommand(TEXT("quit"));
	}
}

void UQLMovementComponent::ApplyMouseLook(AQLPlayerController* Controller)
{
	const FVector2D Counts = Controller->ConsumeMouseCounts();
	// the mouse speed for Quake Live's acceleration (counts per millisecond of this frame)
	const double Now = FPlatformTime::Seconds();
	const double FrameMs = FMath::Clamp((Now - LastMouseLookSeconds) * 1000.0, 0.05, 100.0);
	LastMouseLookSeconds = Now;
	if (Counts.IsZero())
	{
		return;
	}
	const float Sensitivity = QLCvars::MouseSensitivity(Counts.Size() / FrameMs) * Controller->GetZoomSensitivityScale();
	SetViewAngles(ViewPitch + static_cast<float>(Counts.Y) * QLCvars::MPitch() * Sensitivity,
		ViewYaw + static_cast<float>(Counts.X) * QLCvars::MYaw() * Sensitivity);
}

uint32 UQLMovementComponent::ComputeViewTime() const
{
	// the server time of the other players as drawn on this machine (average over all of them)
	double Sum = 0.0;
	int32 Count = 0;
	for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
	{
		double Shown = 0.0;
		if (*It != PawnOwner && It->GetQLMovement() && It->GetQLMovement()->GetShownServerTime(Shown))
		{
			Sum += Shown;
			++Count;
		}
	}
	return Count > 0 ? QL::ClockTo16(Sum / Count) : 0u;
}

namespace
{
	constexpr uint32 RocketJumpCycle = 320; // cl_testInput 3: one rocket jump every 2.5 s
}

void UQLMovementComponent::ApplyTestInput(AQLPlayerController* Controller)
{
	// cl_testReady: be ready in every warmup (again after a match), as soon as the server knows this player
	if (QLCvars::TestReady() && RealTimeMs - TestReadySentMs > 2000.0)
	{
		const AQLGameState* GameState = GetWorld()->GetGameState<AQLGameState>();
		const AQLPlayerState* Own = Controller->GetPlayerState<AQLPlayerState>();
		if (GameState && Own && !Own->bReady && GameState->GetMatchState() == EQLMatchState::Warmup)
		{
			TestReadySentMs = RealTimeMs;
			Controller->Readyup();
		}
	}
	// cl_testKillAt: one suicide at a fixed time (breaks a tie in the overtime test)
	if (QLCvars::TestKillAt() > 0.f && !bTestKilled && RealTimeMs > QLCvars::TestKillAt() * 1000.0)
	{
		bTestKilled = true;
		UE_LOG(LogQL, Display, TEXT("QLNET test kill at %.1f s"), RealTimeMs / 1000.0);
		Controller->Kill();
	}
	switch (QLCvars::TestInput())
	{
	case 1:
		// circles of ~300 u radius around the spawn area (stays in the open)
		SetViewAngles(0.f, static_cast<float>(CommandSequence + 1) * 0.5f);
		break;
	case 2:
	{
		// rail shooter: from a fixed spot, aim at the other player exactly where it is drawn
		if (!bTestPositioned && FirstAckRealMs >= 0.0 && RealTimeMs - FirstAckRealMs > 1000.0)
		{
			bTestPositioned = true;
			Controller->SetViewPos(-200.f, 360.f, 24.625f, 180.f);
		}
		const QMove::Vec3 Eye = State.Origin + QMove::Vec3(0.f, 0.f, State.ViewHeight);
		float Best = 1.0e9f;
		for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
		{
			const QMove::PlayerMoveState& T = It->GetQLMovement()->GetMoveState();
			if (*It == PawnOwner || T.Type != QMove::PmType::Normal)
			{
				continue;
			}
			const QMove::Vec3 Delta = T.Origin + (T.Mins() + T.Maxs()) * 0.5f - Eye;
			if (QMove::Length(Delta) < Best)
			{
				Best = QMove::Length(Delta);
				SetViewAngles(QMove::RadToDeg(std::atan2(Delta.Z, QMove::Length2D(Delta))), QMove::RadToDeg(std::atan2(Delta.Y, Delta.X)));
			}
		}
		break;
	}
	case 3:
		// rocket jumper: look down for the shot, otherwise run in a wide circle
		SetViewAngles(CommandSequence % RocketJumpCycle == 0 ? -88.f : 0.f, static_cast<float>(CommandSequence + 1) * 0.3f);
		break;
	case 5:
		// stair walker: in front of the 16 u stairs of the physics test map, then up them holding forward
		if (!bTestPositioned && RealTimeMs > 1000.0 && (FirstAckRealMs >= 0.0 || PawnOwner->HasAuthority()))
		{
			bTestPositioned = true;
			Controller->SetViewPos(1450.f, -700.f, 24.625f, 0.f);
		}
		SetViewAngles(0.f, 0.f);
		break;
	case 6:
		// lift rider (theedge): onto the big platform at the bottom, stand while it goes up, step off at 12 s
		if (!bTestPositioned && RealTimeMs > 1000.0 && (FirstAckRealMs >= 0.0 || PawnOwner->HasAuthority()))
		{
			bTestPositioned = true;
			Controller->SetViewPos(1728.f, -1024.f, 465.f, 90.f);
		}
		SetViewAngles(0.f, 90.f);
		if (bTestPositioned && RealTimeMs - LastLiftLogMs > 500.0)
		{
			LastLiftLogMs = RealTimeMs;
			UE_LOG(LogQL, Display, TEXT("QLNET lift test %.1f s: z %.2f, ground %d, corrections %d, last error %.3f u"), RealTimeMs / 1000.0, State.Origin.Z,
				State.GroundEntity, Corrections, LastCorrectionError);
		}
		break;
	case 4:
		// item runner: from the start of the item row on the physics test map, run along all items
		if (!bTestPositioned && RealTimeMs > 1000.0 && (FirstAckRealMs >= 0.0 || PawnOwner->HasAuthority()))
		{
			bTestPositioned = true;
			Controller->SetViewPos(-1500.f, 2200.f, 24.625f, 0.f);
		}
		SetViewAngles(0.f, 0.f);
		// after the row: rocket launcher in hand, then die -> the weapon drops with its rockets
		if (bTestPositioned && State.Origin.X > 2600.f && State.Weapon != static_cast<uint8>(QMove::Weapon::RocketLauncher))
		{
			Controller->Weapon(static_cast<int32>(QMove::Weapon::RocketLauncher));
		}
		if (bTestPositioned && !bTestKilled && State.Origin.X > 3200.f && State.Weapon == static_cast<uint8>(QMove::Weapon::RocketLauncher))
		{
			bTestKilled = true;
			if (const UQLCombatComponent* Combat = GetCombat())
			{
				FString Ammo;
				for (int32 W = 2; W < QMove::NumWeaponSlots; ++W)
				{
					Ammo += FString::Printf(TEXT(" %d"), State.Ammo[W]);
				}
				UE_LOG(LogQL, Display, TEXT("QLNET item test: health %d, armor %d, weapons 0x%02X, ammo mg..pg%s, powerups 0x%02X, holdable %d"),
					Combat->GetHealth(), Combat->GetArmor(), State.OwnedWeapons, *Ammo, State.Powerups, Combat->GetHoldable());
			}
			Controller->Kill();
		}
		break;
	default:
		break;
	}
}

QMove::UserCmd UQLMovementComponent::BuildCommand(double Msec, const AQLPlayerController* Controller) const
{
	QMove::UserCmd Cmd;
	Cmd.Sequence = CommandSequence;
	Cmd.Msec16 = QMove::MsecToCmd(Msec);
	Cmd.Angles[0] = QMove::AngleToShort(ViewPitch);
	Cmd.Angles[1] = QMove::AngleToShort(ViewYaw);
	Cmd.Weapon = State.Weapon;
	Cmd.ViewTime = OwnViewTime;

	switch (QLCvars::TestInput())
	{
	case 1:
		// automated network test: running and auto hopping in circles, a short crouch every 3 s
		Cmd.ForwardMove = 127;
		Cmd.UpMove = (CommandSequence % 384) < 38 ? -127 : 127;
		Cmd.Buttons = QMove::Button::AutoHop;
		return Cmd;
	case 2:
		// standing shooter (cl_testWeapon, default railgun)
		Cmd.Weapon = static_cast<uint8>(QLCvars::TestWeapon());
		// after a spawn, firing starts only once attack was released (Quake rule)
		Cmd.Buttons = (State.Flags & QMove::PmFlag::Respawned) ? 0u : static_cast<uint32>(QMove::Button::Attack);
		return Cmd;
	case 3:
		// rocket jump: fire at the own feet and jump in the same tick (or cl_testJumpDelay commands later)
		Cmd.Weapon = static_cast<uint8>(QMove::Weapon::RocketLauncher);
		Cmd.ForwardMove = 127;
		if (CommandSequence % RocketJumpCycle == 0)
		{
			Cmd.Buttons = QMove::Button::Attack;
		}
		if (CommandSequence % RocketJumpCycle == static_cast<uint32>(QLCvars::TestJumpDelay()))
		{
			Cmd.UpMove = 127;
		}
		return Cmd;
	case 5:
		// stair walker: forward after the positioning (and a moment to stand)
		Cmd.ForwardMove = (bTestPositioned && RealTimeMs > 2500.0) ? 127 : 0;
		return Cmd;
	case 6:
		// lift rider: still, then a few steps off the platform
		Cmd.ForwardMove = (bTestPositioned && RealTimeMs > 12000.0 && RealTimeMs < 12400.0) ? 127 : 0;
		return Cmd;

	case 4:
		// item runner: walk forward once in place
		Cmd.ForwardMove = bTestPositioned ? 127 : 0;
		if (const uint8 Selected = Controller->GetButtonState().SelectedWeapon)
		{
			Cmd.Weapon = Selected;
		}
		return Cmd;
	default:
		break;
	}

	const FQLButtonState Buttons = Controller->GetButtonState();
	const int32 Full = Buttons.bWalk ? 64 : 127;
	Cmd.ForwardMove = static_cast<int8>((Buttons.bForward ? Full : 0) - (Buttons.bBack ? Full : 0));
	Cmd.RightMove = static_cast<int8>((Buttons.bMoveRight ? Full : 0) - (Buttons.bMoveLeft ? Full : 0));
	Cmd.UpMove = static_cast<int8>((Buttons.bJump ? 127 : 0) - (Buttons.bCrouch ? 127 : 0));
	if (Buttons.bAttack) { Cmd.Buttons |= QMove::Button::Attack; }
	if (Buttons.bUse) { Cmd.Buttons |= QMove::Button::UseItem; }
	if (Buttons.bWalk) { Cmd.Buttons |= QMove::Button::Walk; }
	if (QLCvars::AutoHop()) { Cmd.Buttons |= QMove::Button::AutoHop; }
	if (Buttons.SelectedWeapon != 0) { Cmd.Weapon = Buttons.SelectedWeapon; }
	return Cmd;
}

void UQLMovementComponent::SimulateCommand(QMove::PlayerMoveState& S, const QMove::UserCmd& Cmd, bool bFirstTime)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(QLSimulateCommand);
	UQLCombatComponent* Combat = GetCombat();
	QMove::StepOutput Out;
	const bool bUsePressed = bFirstTime && (Cmd.Buttons & QMove::Button::UseItem) && !(LastButtons & QMove::Button::UseItem);
	if (bFirstTime)
	{
		LastButtons = Cmd.Buttons;
		ProcessingViewTime = Cmd.ViewTime;
		if (Combat)
		{
			Combat->BeforeStep(S, Cmd); // gauntlet: would it hit something this tick?
		}
	}
	// doors and platforms at this command's time (the server keeps its clock offset in step with its own time)
	const double CommandMs = Cmd.Msec();
	if (GetOwner() && GetOwner()->HasAuthority() && bFirstTime)
	{
		const UWorld* World = GetWorld();
		const AGameStateBase* GameState = World ? World->GetGameState() : nullptr;
		const double Now = GameState ? GameState->GetServerWorldTimeSeconds() : (World ? World->GetTimeSeconds() : 0.0);
		if (FMath::Abs(Now - ((S.CommandTime + CommandMs) / 1000.0 + MoverClockOffset)) > 0.25)
		{
			MoverClockOffset = Now - (S.CommandTime + CommandMs) / 1000.0;
		}
	}
	double MoverTime = -1.0;
	if (MoverClockOffset > -1.0e8)
	{
		MoverTime = S.CommandTime / 1000.0 + MoverClockOffset;
		CarryWithMover(S, MoverTime, MoverTime + CommandMs / 1000.0);
		MoverTime += CommandMs / 1000.0;
	}
	Trace.SetMoverTime(MoverTime);
	QMove::Step(S, Cmd, Settings, Trace, bFirstTime ? &Out : nullptr);
	if (bFirstTime)
	{
		// +use with no holdable item, alive and in the game: Quake III's "use nothing" click (heard by the others too)
		if (bUsePressed && Combat && Combat->GetHoldable() == 0 && !Combat->IsDead() && S.Type == QMove::PmType::Normal
			&& Out.NumEvents < QMove::StepOutput::MaxEvents)
		{
			QMove::EventRecord& Event = Out.Events[Out.NumEvents++];
			Event.Type = QMove::MoveEvent::UseNothing;
		}
		HandleEvents(Out);
	}
	TouchTriggers(S, bFirstTime);
	if (Combat)
	{
		// Quake order: movement, triggers, then the weapon events of the command (shots start where
		// the player is after this tick); projectiles of this player advance with its commands
		if (bFirstTime)
		{
			Combat->AfterStep(S, Cmd, Out);
		}
		else
		{
			Combat->ReplayStep(S, Cmd.Sequence);
		}
	}
}

void UQLMovementComponent::CarryWithMover(QMove::PlayerMoveState& S, double FromSeconds, double ToSeconds)
{
	const UWorld* World = GetWorld();
	const UQLWorldSubsystem* Volumes = World ? World->GetSubsystem<UQLWorldSubsystem>() : nullptr;
	const FQLMovers* Movers = Volumes ? Volumes->GetMovers() : nullptr;
	FVector From, To;
	if (Movers && QLMover::IsMoverEntity(S.GroundEntity) && Movers->OffsetOf(S.GroundEntity, FromSeconds, From) && Movers->OffsetOf(S.GroundEntity, ToSeconds, To))
	{
		const FVector Moved = To - From;
		S.Origin = S.Origin + QMove::Vec3(static_cast<float>(Moved.X), static_cast<float>(Moved.Y), static_cast<float>(Moved.Z));
	}
}

bool UQLMovementComponent::GetMoverClock(double& OutSeconds, bool bSinceState) const
{
	if (MoverClockOffset < -1.0e8)
	{
		return false;
	}
	OutSeconds = (State.CommandTime + (bSinceState ? Clock.GetLeftoverMs() : 0.0)) / 1000.0 + MoverClockOffset;
	return true;
}

void UQLMovementComponent::TouchTriggers(QMove::PlayerMoveState& S, bool bFirstTime)
{
	const UWorld* World = GetWorld();
	const UQLWorldSubsystem* Volumes = World ? World->GetSubsystem<UQLWorldSubsystem>() : nullptr;
	if (!Volumes || S.Type == QMove::PmType::Noclip || S.Type == QMove::PmType::Spectator)
	{
		if (bFirstTime)
		{
			LastJumpPad = nullptr;
		}
		return;
	}
	const FBox PlayerBox(QL::ToUE(S.Origin + S.Mins()), QL::ToUE(S.Origin + S.Maxs()));
	Volumes->FindTouchedTriggers(PlayerBox, TouchedTriggers);
	const UQLTriggerComponent* PadThisTick = nullptr;
	for (UQLTriggerComponent* Trigger : TouchedTriggers)
	{
		if (Trigger->TriggerType == EQLTriggerType::JumpPad)
		{
			// velocity is replaced (not added) so the top of the arc is exactly the target
			const QMove::Vec3 PadCenter = QL::ToQuake(Trigger->GetTouchBox().GetCenter());
			const float ComingZ = S.Velocity.Z;
			S.Velocity = QMove::JumpPadLaunchVelocity(PadCenter, QL::ToQuake(Trigger->Target), Settings.Gravity);
			// the sound like Quake III (BG_TouchJumpPad): once when the player comes onto a pad it did not touch in the
			// previous tick. Before it only sounded when the player was not rising - so no sound when jumping into a
			// tall pad trigger or jumping again when landing on it (overkill, user 23.11.)
			if (bFirstTime && Trigger != LastJumpPad)
			{
				QLFx::Sound(GetWorld(), EQLSound::JumpPad, QL::ToUE(S.Origin), PawnOwner && PawnOwner->IsLocallyControlled());
				UE_LOG(LogQL, Verbose, TEXT("QLPAD sound: pad at (%.0f %.0f %.0f), came in with vz %.0f"), PadCenter.X, PadCenter.Y, PadCenter.Z, ComingZ);
			}
			PadThisTick = Trigger;
		}
		else if (Trigger->TriggerType == EQLTriggerType::Teleporter)
		{
			if (bFirstTime)
			{
				QLSound::Play(GetWorld(), TEXT("sound/world/teleout.ogg"), QL::ToUE(S.Origin), false);
			}
			if (Trigger->bPortal)
			{
				// a portal: out along the other portal's normal at the speed you came in with; a wall portal turns
				// the view out of the wall, a floor or ceiling portal keeps it
				const QMove::Vec3 A = QL::ToQuake(Trigger->Target);
				const QMove::Vec3 B = QL::ToQuake(Trigger->Target + Trigger->ExitDir * 100.0);
				QMove::Vec3 Out = B - A;
				QMove::Normalize(Out);
				const float Speed = FMath::Max(QMove::Length(S.Velocity), 320.f);
				const bool bWall = FMath::Abs(Out.Z) < 0.7f;
				QMove::TeleportPlayer(S, A, bWall ? 0.f : S.ViewPitch, bWall ? Trigger->DestinationRotation.Yaw : S.ViewYaw, 0.f);
				S.Velocity = Out * Speed;
			}
			else
			{
				QMove::TeleportPlayer(S, QL::ToQuake(Trigger->Target), Trigger->DestinationRotation.Pitch, Trigger->DestinationRotation.Yaw);
			}
			if (bFirstTime)
			{
				QLFx::Sound(GetWorld(), EQLSound::Teleport, QL::ToUE(S.Origin), PawnOwner && PawnOwner->IsLocallyControlled());
			}
			break;
		}
	}
	if (bFirstTime)
	{
		LastJumpPad = PadThisTick;
	}
}

void UQLMovementComponent::HandleEvents(const QMove::StepOutput& Out)
{
	for (int32 I = 0; I < Out.NumEvents; ++I)
	{
		const QMove::EventRecord& Event = Out.Events[I];
		float Dip = 0.f;
		switch (Event.Type)
		{
		case QMove::MoveEvent::FallShort: Dip = 4.f; break;
		case QMove::MoveEvent::FallMedium: Dip = 6.f; break;
		case QMove::MoveEvent::FallFar: Dip = 8.f; break;
		default: break;
		}
		if (Dip > 0.f && QLCvars::LandDip())
		{
			LandDip = Dip;
			LandStartMs = RealTimeMs;
		}
		// every step up, on the ground or in the air (stair jumps), eases the view up over 200 ms like
		// Quake III; a step before the last one is done adds to it, at most 32 u below
		if (Event.Type == QMove::MoveEvent::Step && Event.Value > 2.f)
		{
			StepOffsetStart = FMath::Max(CurrentStepOffset() - Event.Value, -MaxStepChange);
			StepStartMs = RealTimeMs;
		}
		// PQL / dmflags 32: no footsteps (not for the own ears, not passed on)
		const AQLGameState* RulesState = GetWorld()->GetNetMode() == NM_Client ? GetWorld()->GetGameState<AQLGameState>() : nullptr;
		if (Event.Type == QMove::MoveEvent::Footstep && (RulesState ? RulesState->NoFootsteps() : QLCvars::NoFootsteps()))
		{
			continue;
		}
		// jumps, footsteps, landings, water, weapon change (own sounds are not placed in the room)
		if (PawnOwner && GetWorld()->GetNetMode() != NM_DedicatedServer)
		{
			const QLSound::FEmitterScope StepEmitter(PawnOwner);
			const AQLPawn* QLPawn = Cast<AQLPawn>(PawnOwner);
			QLFx::MoveSound(GetWorld(), Event.Type, Event.Surface, PawnOwner->GetActorLocation(), PawnOwner->IsLocallyControlled(),
				QLPawn ? QLPawn->GetSoundModel() : FString(TEXT("sarge")), QLPawn ? QLPawn->GetFootsteps() : FString());
		}
		// the server passes the ones with a sound on to the other players (RepMove)
		using QMove::MoveEvent;
		const bool bAudible = Event.Type == MoveEvent::Footstep || Event.Type == MoveEvent::FootSplash || Event.Type == MoveEvent::Jump
			|| Event.Type == MoveEvent::FallShort || Event.Type == MoveEvent::FallMedium || Event.Type == MoveEvent::FallFar
			|| Event.Type == MoveEvent::WaterEnter || Event.Type == MoveEvent::WaterLeave || Event.Type == MoveEvent::WaterUnder
			|| Event.Type == MoveEvent::ChangeWeapon || Event.Type == MoveEvent::UseNothing;
		if (PawnOwner && PawnOwner->HasAuthority() && bAudible)
		{
			++PendingEventSeq;
			PendingEvent = static_cast<uint8>(Event.Type);
			PendingEventSurface = (Event.Surface & QMove::Surface::NoSteps) ? 3 : (Event.Surface & QMove::Surface::MetalSteps) ? 1
				: (Event.Surface & QMove::Surface::EnergySteps) ? 2 : 0;
		}
	}
}

// -------------------------------------------------------------------------------------------------
// Client -> server commands, server processing, acknowledgement and reconciliation

void UQLMovementComponent::SendCommands()
{
	const uint32 Unacknowledged = CommandSequence - LastAckedSequence;
	const uint32 Count = FMath::Clamp<uint32>(Unacknowledged, MinRedundantCommands, MaxCommandsPerPacket);
	const uint32 First = CommandSequence > Count ? CommandSequence - Count + 1 : 1;
	TArray<uint8> Packet;
	Packet.Reserve(static_cast<int32>(Count) * QMove::CmdBytes);
	for (uint32 Seq = First; Seq <= CommandSequence; ++Seq)
	{
		const FPredictedTick& Tick = History[Seq % HistorySize];
		uint8 Bytes[QMove::CmdBytes];
		if (Tick.Cmd.Sequence == Seq && QMove::WriteCmd(Tick.Cmd, Bytes, sizeof(Bytes)) == QMove::CmdBytes)
		{
			Packet.Append(Bytes, QMove::CmdBytes);
		}
	}
	ServerMoveCommands(Packet);
}

void UQLMovementComponent::ServerMoveCommands_Implementation(const TArray<uint8>& Commands)
{
	if (!PawnOwner || !PawnOwner->HasAuthority())
	{
		return;
	}
	const QLServerLog::FScope ServerTiming(QLServerLog::ESection::Players);
	const int32 Count = FMath::Min(Commands.Num() / static_cast<int32>(QMove::CmdBytes), MaxCommandsPerPacket);
	bool bHandled = false;
	for (int32 I = 0; I < Count; ++I)
	{
		QMove::UserCmd Cmd;
		if (!QMove::ReadCmd(Cmd, Commands.GetData() + I * QMove::CmdBytes, QMove::CmdBytes))
		{
			break;
		}
		if (Cmd.Sequence <= LastProcessedSequence)
		{
			continue; // duplicate (redundancy)
		}
		if (LastProcessedSequence > 0 && Cmd.Sequence > LastProcessedSequence + 1)
		{
			ServerCommandStats.Missing += static_cast<int32>(Cmd.Sequence - LastProcessedSequence - 1);
		}
		if (LastProcessedSequence > 0 && Cmd.Sequence > LastProcessedSequence + 1 && ++GapLogCount <= 12)
		{
			uint32 FirstInPacket = 0;
			QMove::UserCmd First;
			if (QMove::ReadCmd(First, Commands.GetData(), QMove::CmdBytes))
			{
				FirstInPacket = First.Sequence;
			}
			UE_LOG(LogQL, Display, TEXT("QLNET server: command gap %u..%u missing (packet has %d commands from %u)"),
				LastProcessedSequence + 1, Cmd.Sequence - 1, Count, FirstInPacket);
		}
		bHandled = true;
		LastProcessedSequence = Cmd.Sequence;

		// A client can't run faster than real time; time it lost (lag spikes, stalls) is not handed back later.
		if (CommandBudgetMs + 0.001 < QL::TickMs)
		{
			++RejectedCommands;
			++RejectedThisSecond;
			++ServerCommandStats.Rejected;
			continue;
		}
		CommandBudgetMs -= QL::TickMs;
		Cmd.Msec16 = QMove::MsecToCmd(QL::TickMs); // every command is exactly one tick
		SimulateCommand(State, Cmd, true);
		++ProcessedThisSecond;
		++ServerCommandStats.Processed;
	}
	if (!bHandled)
	{
		return;
	}
	LastCommandRealMs = RealTimeMs;
	const double PacketSeconds = FPlatformTime::Seconds();
	if (LastCommandPacketSeconds > 0.0)
	{
		ServerCommandStats.LongestSilenceMs = FMath::Max(ServerCommandStats.LongestSilenceMs, (PacketSeconds - LastCommandPacketSeconds) * 1000.0);
	}
	LastCommandPacketSeconds = PacketSeconds;

	PlaceActor(State);
	UpdateRepMove();
	if (GetNetMode() == NM_ListenServer)
	{
		// the host draws remote players through the same interpolation buffer as clients do
		FRemoteSnapshot Snap;
		Snap.CmdTime = State.CommandTime;
		Snap.ServerTime = RepMove.ServerTime;
		Snap.Origin = State.Origin;
		Snap.Velocity = State.Velocity;
		Snap.Pitch = State.ViewPitch;
		Snap.Yaw = State.ViewYaw;
		Snap.Flags = RepMove.Flags;
		PushRemoteSnapshot(Snap);
	}

	uint8 Bytes[QMove::MaxStateBytes];
	const size_t Size = QMove::WriteState(State, Bytes, sizeof(Bytes));
	ClientAckMove(LastProcessedSequence, TArray<uint8>(Bytes, static_cast<int32>(Size)));
}

void UQLMovementComponent::ClientAckMove_Implementation(uint32 Sequence, const TArray<uint8>& StateBytes)
{
	if (Sequence <= LastAckedSequence || Sequence > CommandSequence)
	{
		return; // old or reordered acknowledgement
	}
	QMove::PlayerMoveState Server = State;
	if (!QMove::ReadState(Server, StateBytes.GetData(), StateBytes.Num()))
	{
		return;
	}
	LastAckedSequence = Sequence;
	LastAckRealMs = RealTimeMs;
	++AcksThisSecond;
	if (FirstAckRealMs < 0.0)
	{
		FirstAckRealMs = RealTimeMs;
	}
	UQLCombatComponent* Combat = GetCombat();
	if (Combat)
	{
		Combat->ForgetPredictionsUpTo(Sequence); // the server's state contains them now
	}

	FPredictedTick& Acked = History[Sequence % HistorySize];
	const bool bHaveTick = Acked.Cmd.Sequence == Sequence;
	if (bHaveTick && QMove::SameSimulationState(Acked.After, Server))
	{
		return; // the prediction was exact
	}

	// correction: restart from the server's state and replay the commands it hasn't seen yet
	const QMove::Vec3 OldOrigin = State.Origin;
	const uint8 OldResetCount = State.AngleResetCount;
	LastCorrectionError = bHaveTick ? QMove::Length(Acked.After.Origin - Server.Origin) : 0.f;
	++Corrections;
	if (RealTimeMs > WarmupMs)
	{
		++CorrectionsAfterWarmup;
		if (QLCvars::TestInput() && bHaveTick && CorrectionsAfterWarmup <= 40)
		{
			const QMove::PlayerMoveState& P = Acked.After;
			QL_ECHO_LOG(TEXT("QLNET correction %d at command %u: origin %.4f u, velocity %.4f u/s, cmdtime %.3f/%.3f, flags %u/%u, pmtime %.3f/%.3f, ground %d/%d, walking %d/%d, jump %.3f/%.3f, step %.3f/%.3f"),
				CorrectionsAfterWarmup, Sequence, LastCorrectionError, QMove::Length(P.Velocity - Server.Velocity), P.CommandTime, Server.CommandTime,
				P.Flags, Server.Flags, P.PmTime, Server.PmTime, P.GroundEntity, Server.GroundEntity, P.bWalking ? 1 : 0, Server.bWalking ? 1 : 0,
				P.LastJumpTime, Server.LastJumpTime, P.LastStepTime, Server.LastStepTime);
		}
	}

	QMove::PlayerMoveState Replay = Server;
	if (bHaveTick)
	{
		Acked.After = Server;
	}
	for (uint32 Seq = Sequence + 1; Seq <= CommandSequence; ++Seq)
	{
		FPredictedTick& Tick = History[Seq % HistorySize];
		if (Tick.Cmd.Sequence != Seq)
		{
			break;
		}
		Replay.bGauntletHit = Tick.After.bGauntletHit; // the gauntlet decision of the original prediction
		SimulateCommand(Replay, Tick.Cmd, false);
		Tick.After = Replay;
	}
	State = Replay;

	// small corrections are smoothed out visually over 100 ms; teleports and big errors snap
	const QMove::Vec3 Delta = OldOrigin - State.Origin;
	if (State.AngleResetCount == OldResetCount && QMove::Length(Delta) < CorrectionSnapDistance)
	{
		CorrectionOffsetStart = CurrentCorrectionOffset() + Delta;
		CorrectionStartMs = RealTimeMs;
	}
	else
	{
		CorrectionOffsetStart = QMove::Vec3();
		CorrectionStartMs = -1.0e9;
	}
}

QMove::Vec3 UQLMovementComponent::CurrentCorrectionOffset() const
{
	const double Elapsed = RealTimeMs - CorrectionStartMs;
	return Elapsed < CorrectionSmoothMs ? CorrectionOffsetStart * static_cast<float>(1.0 - Elapsed / CorrectionSmoothMs) : QMove::Vec3();
}

void UQLMovementComponent::TickServerRemote(double FrameMs)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(QLTickServerRemote);
	const QLServerLog::FScope ServerTiming(QLServerLog::ESection::Players);
	// real time the client may spend on commands; a small buffer absorbs jitter, nothing more is saved up
	CommandBudgetMs = FMath::Min(CommandBudgetMs + FrameMs, static_cast<double>(QLCvars::MaxCmdBufferMs()));

	// the player's projectiles fly with its commands; if they stop arriving, keep them moving in real time
	if (RealTimeMs - LastCommandRealMs > 100.0)
	{
		if (UQLCombatComponent* Combat = GetCombat())
		{
			Combat->AdvanceProjectilesRealtime(FrameMs);
		}
	}

	// listen server: the authoritative box stays where the commands put it; only the body is drawn smoothly
	FRemoteSnapshot Shown;
	if (GetNetMode() == NM_ListenServer && InterpolateRemote(Shown))
	{
		if (AQLPawn* Pawn = Cast<AQLPawn>(PawnOwner))
		{
			Pawn->UpdatePowerupVisuals(State.Powerups);
			Pawn->UpdateBody(Shown.Yaw, State.Type != QMove::PmType::Spectator);
			Pawn->SetBodyCenter(QL::ToUE(Shown.Origin + QL::BoxCenterOffset(State.BoxMaxsZ)));
			// the model at the smoothly drawn position, with the server's state
			QMove::PlayerMoveState ShownState = State;
			ShownState.Origin = Shown.Origin;
			ShownState.Velocity = Shown.Velocity;
			ShownState.ViewYaw = Shown.Yaw;
			ShownState.ViewPitch = Shown.Pitch;
			Pawn->UpdatePlayerModel(ShownState);
			Pawn->UpdateWeaponHum(State.Weapon, State.Type == QMove::PmType::Normal, IsFiring());
		}
	}
}

void UQLMovementComponent::TickDummy(double FrameMs)
{
	// target dummy: idle commands at 128 Hz on the server (falls, gets pushed, stands in lava ...)
	const int32 Due = Clock.Advance(FrameMs);
	for (int32 I = 0; I < Due; ++I)
	{
		QMove::UserCmd Cmd;
		Cmd.Sequence = ++CommandSequence;
		Cmd.Msec16 = QMove::MsecToCmd(QL::TickMs);
		Cmd.Angles[0] = QMove::AngleToShort(State.ViewPitch);
		Cmd.Angles[1] = QMove::AngleToShort(State.ViewYaw);
		Cmd.Weapon = State.Weapon;
		// sv_dummyMove: running in circles (radius about 290 u), 2 = with bunny hops
		if (const int32 Move = QLCvars::DummyMove(); Move > 0 && State.Type == QMove::PmType::Normal)
		{
			Cmd.ForwardMove = 127;
			Cmd.Angles[1] = QMove::AngleToShort(State.ViewYaw + 0.5f);
			if (Move >= 2)
			{
				Cmd.UpMove = 127;
				Cmd.Buttons |= QMove::Button::AutoHop;
			}
		}
		SimulateCommand(State, Cmd, true);
	}
	if (Due > 0)
	{
		PlaceActor(State);
		UpdateRepMove();
	}
	if (AQLPawn* Pawn = Cast<AQLPawn>(PawnOwner))
	{
		Pawn->UpdatePowerupVisuals(State.Powerups);
		Pawn->UpdateBody(State.ViewYaw, State.Type != QMove::PmType::Spectator);
		Pawn->SetBodyCenter(QL::ToUE(State.Origin + QL::BoxCenterOffset(State.BoxMaxsZ)));
		Pawn->UpdatePlayerModel(State);
	}
}

void UQLMovementComponent::TickBot(AQLBotController* Bot, double FrameMs)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(QLTickBot);
	const QLServerLog::FScope ServerTiming(QLServerLog::ESection::Bots);
	// a bot (section 29): its brain makes one command per 128 Hz tick, run like any player's command on the
	// server; it sees the others as they are now (no lag compensation needed)
	const int32 Due = Clock.Advance(FrameMs);
	for (int32 I = 0; I < Due; ++I)
	{
		QMove::UserCmd Cmd;
		Cmd.Sequence = ++CommandSequence;
		Cmd.Msec16 = QMove::MsecToCmd(QL::TickMs);
		Cmd.Angles[0] = QMove::AngleToShort(State.ViewPitch);
		Cmd.Angles[1] = QMove::AngleToShort(State.ViewYaw);
		Cmd.Weapon = State.Weapon;
		Bot->BuildCommand(State, State.CommandTime, Cmd);
		Cmd.ViewTime = QL::ClockTo16(QL::ServerClockMs());
		SimulateCommand(State, Cmd, true);
	}
	if (Due > 0)
	{
		PlaceActor(State);
		UpdateRepMove();
	}
	if (AQLPawn* Pawn = Cast<AQLPawn>(PawnOwner))
	{
		Pawn->UpdatePowerupVisuals(State.Powerups);
		Pawn->UpdateBody(State.ViewYaw, State.Type != QMove::PmType::Spectator);
		Pawn->SetBodyCenter(QL::ToUE(State.Origin + QL::BoxCenterOffset(State.BoxMaxsZ)));
		Pawn->UpdatePlayerModel(State);
		Pawn->UpdateWeaponHum(State.Weapon, State.Type == QMove::PmType::Normal, IsFiring());
	}
}

void UQLMovementComponent::OnServerStateChanged()
{
	PlaceActor(State);
	UpdateRepMove();
}

double UQLMovementComponent::GetShotRewindTime() const
{
	const double Now = QL::ServerClockMs();
	return Now - QMove::RewindMs(QL::ClockTo16(Now), ProcessingViewTime, static_cast<double>(QLCvars::GetRules().MaxRewindMs));
}

bool UQLMovementComponent::GetBoxAtTime(double ServerTimeMs, QMove::Vec3& OutMin, QMove::Vec3& OutMax) const
{
	return BoxHistory.At(ServerTimeMs, OutMin, OutMax);
}

bool UQLMovementComponent::FiringNow(const QMove::PlayerMoveState& S, uint32 Buttons)
{
	if (!(Buttons & QMove::Button::Attack) || S.Type != QMove::PmType::Normal || S.Weapon == 0
		|| S.WeaponStateValue == QMove::WeaponState::Dropping || S.WeaponStateValue == QMove::WeaponState::Raising)
	{
		return false;
	}
	return S.Weapon == static_cast<uint8>(QMove::Weapon::Gauntlet) || S.Ammo[S.Weapon] != 0;
}

bool UQLMovementComponent::IsFiring() const
{
	// the own player and the server: the last command; the others on a client: the server's flag
	return FiringNow(State, LastButtons) || (RepMove.Flags & RepFiring) != 0;
}

void UQLMovementComponent::UpdateRepMove()
{
	FQLRepMove New;
	New.CmdTime = State.CommandTime;
	New.ServerTime = QL::ServerClockMs();
	New.Origin = FVector3f(State.Origin.X, State.Origin.Y, State.Origin.Z);
	New.Velocity = FVector3f(State.Velocity.X, State.Velocity.Y, State.Velocity.Z);
	New.Pitch = QMove::AngleToShort(State.ViewPitch);
	New.Yaw = QMove::AngleToShort(State.ViewYaw);
	New.Flags = static_cast<uint8>(((State.Flags & QMove::PmFlag::Ducked) ? RepDucked : 0)
		| (State.Type == QMove::PmType::Dead ? RepDead : 0)
		| ((State.Type == QMove::PmType::Spectator || State.Type == QMove::PmType::Noclip) ? RepSpectator : 0)
		| (State.OnGround() ? RepOnGround : 0) | (State.WaterLevel >= 2 ? RepSwimming : 0)
		| (FiringNow(State, LastButtons) ? RepFiring : 0));
	New.Weapon = State.Weapon;
	New.Powerups = static_cast<uint8>(State.Powerups & 0xFF);
	const int16 Ammo = State.Weapon < QMove::NumWeaponSlots ? State.Ammo[State.Weapon] : 0;
	New.Ammo = static_cast<uint8>(Ammo < 0 ? 255 : FMath::Clamp<int32>(Ammo, 0, 200));
	New.EventSeq = PendingEventSeq;
	New.Event = PendingEvent;
	New.EventSurface = PendingEventSurface;
	RepMove = New;
	// lag compensation: exactly the boxes the clients get, stamped with the same server time
	BoxHistory.Record(New.ServerTime, State.Origin + State.Mins(), State.Origin + State.Maxs(), State.AngleResetCount);
	if (PawnOwner)
	{
		PawnOwner->ForceNetUpdate(); // every new state goes out with this frame (UE would otherwise skip frames)
	}
}

// -------------------------------------------------------------------------------------------------
// Other players on a client: snapshot interpolation

void UQLMovementComponent::OnRep_RepMove()
{
	FRemoteSnapshot Snap;
	Snap.CmdTime = RepMove.CmdTime;
	Snap.ServerTime = RepMove.ServerTime;
	Snap.Origin = QMove::Vec3(RepMove.Origin.X, RepMove.Origin.Y, RepMove.Origin.Z);
	Snap.Velocity = QMove::Vec3(RepMove.Velocity.X, RepMove.Velocity.Y, RepMove.Velocity.Z);
	Snap.Pitch = QMove::NormalizeAngle180(QMove::ShortToAngle(RepMove.Pitch));
	Snap.Yaw = QMove::ShortToAngle(RepMove.Yaw);
	Snap.Flags = RepMove.Flags;
	PushRemoteSnapshot(Snap);

	// another player's footstep, jump, landing ...: played where the player is (the first state only sets the count)
	if (bHavePlayedEventSeq && RepMove.EventSeq != PlayedEventSeq && GetWorld()->GetNetMode() != NM_DedicatedServer)
	{
		static const uint32 Surfaces[4] = { 0u, QMove::Surface::MetalSteps, QMove::Surface::EnergySteps, QMove::Surface::NoSteps };
		const QLSound::FEmitterScope StepEmitter(PawnOwner); // jumps, landings ... move with the player
		const AQLPawn* QLPawn = Cast<AQLPawn>(PawnOwner);
		QLFx::MoveSound(GetWorld(), static_cast<QMove::MoveEvent>(RepMove.Event), Surfaces[RepMove.EventSurface & 3],
			QL::ToUE(Snap.Origin), false, QLPawn ? QLPawn->GetSoundModel() : FString(TEXT("sarge")), QLPawn ? QLPawn->GetFootsteps() : FString());
	}
	PlayedEventSeq = RepMove.EventSeq;
	bHavePlayedEventSeq = true;
}

void UQLMovementComponent::PushRemoteSnapshot(const FRemoteSnapshot& Snap)
{
	if (Snapshots.Num() > 0 && Snap.CmdTime <= Snapshots.Last().CmdTime)
	{
		return;
	}
	++RemoteSnapshotsThisSecond;
	Snapshots.Add(Snap);
	if (Snapshots.Num() > 64)
	{
		Snapshots.RemoveAt(0, 1, EAllowShrinking::No);
	}

	// map the player's command clock to local time: the least delayed snapshot of the last second
	// gives the offset, the spread of the samples is the jitter the buffer has to absorb
	const double Sample = Snap.CmdTime - RealTimeMs;
	ClockSamples.Add(TPair<double, double>(RealTimeMs, Sample));
	while (ClockSamples.Num() > 1 && RealTimeMs - ClockSamples[0].Key > ClockWindowMs)
	{
		ClockSamples.RemoveAt(0, 1, EAllowShrinking::No);
	}
	double MaxSample = -1.0e12, SumSample = 0.0;
	for (const TPair<double, double>& S : ClockSamples)
	{
		MaxSample = FMath::Max(MaxSample, S.Value);
		SumSample += S.Value;
	}
	const double Jitter = MaxSample - SumSample / ClockSamples.Num();
	ClockOffsetMs = MaxSample;
	InterpDelayMs = 2.0 * QL::TickMs + FMath::Clamp(Jitter * 1.5, 0.0, 50.0);
}

void UQLMovementComponent::TickSimulatedProxy()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(QLTickSimulatedProxy);
	FRemoteSnapshot Shown;
	if (!InterpolateRemote(Shown))
	{
		return;
	}
	State.Origin = Shown.Origin;
	State.Velocity = Shown.Velocity;
	State.ViewPitch = Shown.Pitch;
	State.ViewYaw = Shown.Yaw;
	State.BoxMaxsZ = (Shown.Flags & RepDead) ? QMove::Box::MaxsZDead : ((Shown.Flags & RepDucked) ? QMove::Box::MaxsZCrouched : QMove::Box::MaxsZStanding);
	State.Type = (Shown.Flags & RepSpectator) ? QMove::PmType::Spectator : ((Shown.Flags & RepDead) ? QMove::PmType::Dead : QMove::PmType::Normal);
	State.Powerups = RepMove.Powerups;
	// shown only (the model's animation): ground, water, weapon
	State.GroundEntity = (Shown.Flags & RepOnGround) ? 0 : QMove::EntityNone;
	State.WaterLevel = (Shown.Flags & RepSwimming) ? 3 : 0;
	State.Weapon = RepMove.Weapon;
	if (State.Weapon < QMove::NumWeaponSlots)
	{
		State.Ammo[State.Weapon] = RepMove.Ammo == 255 ? -1 : static_cast<int16>(RepMove.Ammo); // a spectator's HUD
	}
	ViewState = State;
	PlaceActor(State);
	if (AQLPawn* Pawn = Cast<AQLPawn>(PawnOwner))
	{
		Pawn->UpdatePowerupVisuals(State.Powerups);
		Pawn->UpdateBody(Shown.Yaw, State.Type != QMove::PmType::Spectator);
		Pawn->UpdatePlayerModel(State);
		Pawn->UpdateWeaponHum(RepMove.Weapon, State.Type == QMove::PmType::Normal, IsFiring());
	}
}

bool UQLMovementComponent::InterpolateRemote(FRemoteSnapshot& Shown)
{
	if (Snapshots.Num() == 0)
	{
		return false;
	}
	// cl_timeNudge: later (+) or earlier (-, extrapolated) than the measured delay
	const double RenderTime = RealTimeMs + ClockOffsetMs - FMath::Max(InterpDelayMs + QLCvars::TimeNudge(), 0.0);

	Shown = Snapshots[0];
	const FRemoteSnapshot& Newest = Snapshots.Last();
	++RemoteFrames;
	if (RenderTime >= Newest.CmdTime)
	{
		++RemoteExtrapolatedFrames;
		// no newer snapshot yet: extrapolate a little, then hold
		Shown = Newest;
		const float Dt = static_cast<float>(FMath::Min(RenderTime - Newest.CmdTime, MaxExtrapolationMs) * 0.001);
		Shown.Origin += Newest.Velocity * Dt;
		Shown.ServerTime += Dt * 1000.0;
	}
	else if (RenderTime > Snapshots[0].CmdTime)
	{
		for (int32 I = 1; I < Snapshots.Num(); ++I)
		{
			if (Snapshots[I].CmdTime >= RenderTime)
			{
				const FRemoteSnapshot& A = Snapshots[I - 1];
				const FRemoteSnapshot& B = Snapshots[I];
				const float Alpha = static_cast<float>((RenderTime - A.CmdTime) / FMath::Max(B.CmdTime - A.CmdTime, 0.001));
				Shown = B;
				Shown.Origin = A.Origin + (B.Origin - A.Origin) * Alpha;
				Shown.Velocity = A.Velocity + (B.Velocity - A.Velocity) * Alpha;
				Shown.Pitch = LerpAngle(A.Pitch, B.Pitch, Alpha);
				Shown.Yaw = LerpAngle(A.Yaw, B.Yaw, Alpha);
				Shown.ServerTime = A.ServerTime + (B.ServerTime - A.ServerTime) * Alpha;
				break;
			}
		}
	}
	// what this machine shows of the player, in server time (sent back with the commands)
	ShownServerTimeMs = Shown.ServerTime;
	bHasShownServerTime = Shown.ServerTime > 0.0;
	return true;
}

// -------------------------------------------------------------------------------------------------
// Placement, camera, helpers

void UQLMovementComponent::PlaceActor(const QMove::PlayerMoveState& S)
{
	UBoxComponent* Box = Cast<UBoxComponent>(UpdatedComponent);
	if (!Box)
	{
		return;
	}
	const FVector Extent = QL::BoxHalfExtentUE(S.BoxMaxsZ);
	if (!Box->GetUnscaledBoxExtent().Equals(Extent, 0.01))
	{
		Box->SetBoxExtent(Extent, false);
	}
	// spectators and noclip players don't block anyone
	const bool bSolid = S.Type != QMove::PmType::Spectator && S.Type != QMove::PmType::Noclip;
	const ECollisionEnabled::Type WantedCollision = bSolid ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision;
	if (Box->GetCollisionEnabled() != WantedCollision)
	{
		Box->SetCollisionEnabled(WantedCollision);
	}
	const FVector Center = QL::ToUE(S.Origin + QL::BoxCenterOffset(S.BoxMaxsZ));
	Box->SetWorldLocation(Center, false, nullptr, ETeleportType::TeleportPhysics);
	Velocity = QL::ToUE(S.Velocity);
}

float UQLMovementComponent::CurrentStepOffset() const
{
	const double Elapsed = RealTimeMs - StepStartMs;
	return Elapsed < StepSmoothMs ? StepOffsetStart * static_cast<float>(1.0 - Elapsed / StepSmoothMs) : 0.f;
}

float UQLMovementComponent::CurrentLandOffset() const
{
	const double Elapsed = RealTimeMs - LandStartMs;
	if (Elapsed < LandDeflectMs)
	{
		return -LandDip * static_cast<float>(Elapsed / LandDeflectMs);
	}
	if (Elapsed < LandDeflectMs + LandReturnMs)
	{
		return -LandDip * static_cast<float>(1.0 - (Elapsed - LandDeflectMs) / LandReturnMs);
	}
	return 0.f;
}

void UQLMovementComponent::ResetViewSmoothing()
{
	SmoothedViewHeight = State.ViewHeight;
	StepOffsetStart = 0.f;
	StepStartMs = -1.0e9;
	LandStartMs = -1.0e9;
	CorrectionStartMs = -1.0e9;
}

void UQLMovementComponent::UpdateView(AQLPlayerController* Controller)
{
	const QMove::PlayerMoveState& V = ViewState;

	// crouch transition
	const float FrameSeconds = GetWorld() ? GetWorld()->GetDeltaSeconds() : 0.f;
	SmoothedViewHeight = FMath::FInterpConstantTo(SmoothedViewHeight, V.ViewHeight, FrameSeconds, CrouchViewSpeed);

	const float EyeHeight = SmoothedViewHeight + FMath::Max(CurrentStepOffset() + PartialStepOffset, -MaxStepChange - 24.f) + CurrentLandOffset();
	EyeLocation = QL::ToUE(V.Origin + QMove::Vec3(0.f, 0.f, EyeHeight));
	// cl_testLogView <s>: every frame of the first seconds (camera height, ground, smoothing, weapon)
	if (RealTimeMs < QLCvars::TestLogView() * 1000.0)
	{
		UE_LOG(LogQL, Display, TEXT("QLVIEW %.1f ms: origin z %.3f, view z %.3f, eye %.3f (height %.2f step %.2f partial %.2f land %.2f), vz %.1f, %s, leftover %.2f ms, weapon %d state %d time %.0f, flags 0x%x, xy (%.1f %.1f), triggers %d, pmtime %.0f"),
			RealTimeMs, State.Origin.Z, V.Origin.Z, V.Origin.Z + EyeHeight, SmoothedViewHeight, CurrentStepOffset(), PartialStepOffset, CurrentLandOffset(), V.Velocity.Z,
			V.OnGround() ? TEXT("ground") : TEXT("air"), Clock.GetLeftoverMs(), V.Weapon, V.WeaponStateValue, V.WeaponTime, V.Flags, State.Origin.X, State.Origin.Y,
			TouchedTriggers.Num(), State.PmTime);
	}

	if (AQLPawn* Pawn = Cast<AQLPawn>(PawnOwner))
	{
		// dead: the camera turns to the killer (section 21) once, where the killer was at the death, and then stands still
		// (Quake III's STAT_DEAD_YAW; it does not follow the killer around); the aim angles stay untouched
		FRotator ViewRotation = GetViewRotation();
		const UQLCombatComponent* Combat = Pawn->GetCombat();
		const AQLPawn* Killer = Combat ? Combat->GetKiller() : nullptr;
		if (V.Type != QMove::PmType::Dead)
		{
			bDeadViewSet = false;
		}
		if (V.Type == QMove::PmType::Dead && Killer && Killer != Pawn)
		{
			if (!bDeadViewSet)
			{
				bDeadViewSet = true;
				DeadViewRotation = (Killer->GetActorLocation() - EyeLocation).Rotation();
			}
			ViewRotation = DeadViewRotation;
		}
		else if (Combat)
		{
			ViewRotation += Combat->GetViewKick(); // damage kick, camera only (cg_kickScale 0 = off)
		}
		// round modes: 1.5 s after dying, watch a living player through their eyes until the next round
		AQLPawn* Followed = nullptr;
		const AQLGameState* GameState = GetWorld()->GetGameState<AQLGameState>();
		if (V.Type == QMove::PmType::Dead && GameState && GameState->IsRoundMode() && Combat && Combat->GetSecondsSinceDeath() > 1.5)
		{
			// team modes: only teammates
			const bool bTeams = GameState->IsTeamMode();
			auto Watchable = [Pawn, bTeams](const AQLPawn* P)
			{
				return P && P != Pawn && !P->GetCombat()->IsDead() && !P->GetQLMovement()->IsSpectator() && (!bTeams || P->IsTeammate(Pawn));
			};
			if (!Watchable(FollowTarget.Get()))
			{
				FollowTarget = Watchable(Killer) ? const_cast<AQLPawn*>(Killer) : nullptr;
				for (TActorIterator<AQLPawn> It(GetWorld()); It && !FollowTarget.IsValid(); ++It)
				{
					if (Watchable(*It))
					{
						FollowTarget = *It;
					}
				}
			}
			Followed = FollowTarget.Get();
		}
		// spectators (duel queue, "team spec"): Fire follows the next player, Jump goes back to the free camera
		FQLButtonState Buttons = Controller ? Controller->GetButtonState() : FQLButtonState();
		if (V.Type == QMove::PmType::Spectator)
		{
			// cl_testFollow: a press every 2 s
			if (QLCvars::TestFollow() && RealTimeMs - TestFollowPressMs > 2000.0)
			{
				TestFollowPressMs = RealTimeMs;
				Buttons.bAttack = !bAttackWasHeld;
			}
			auto Watchable = [Pawn](const AQLPawn* P) { return P && P != Pawn && !P->GetQLMovement()->IsSpectator(); };
			if (Buttons.bJump && !bJumpWasHeld)
			{
				bSpectatorFollow = false;
			}
			if (!PendingFollow.IsEmpty())
			{
				for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
				{
					if (Watchable(*It) && It->GetDisplayName().Contains(PendingFollow))
					{
						FollowTarget = *It;
						bSpectatorFollow = true;
						UE_LOG(LogQL, Display, TEXT("QLVIEW spectator: following %s"), *It->GetDisplayName());
						break;
					}
				}
				PendingFollow.Reset();
			}
			if ((Buttons.bAttack && !bAttackWasHeld) || (bSpectatorFollow && !Watchable(FollowTarget.Get())))
			{
				// the next player by entity id, around the end to the first; nobody left: free camera
				const int32 CurrentId = FollowTarget.IsValid() ? FollowTarget->GetEntityId() : -1;
				AQLPawn* First = nullptr;
				AQLPawn* Next = nullptr;
				for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
				{
					if (!Watchable(*It))
					{
						continue;
					}
					const int32 Id = It->GetEntityId();
					First = (!First || Id < First->GetEntityId()) ? *It : First;
					Next = (Id > CurrentId && (!Next || Id < Next->GetEntityId())) ? *It : Next;
				}
				FollowTarget = Next ? Next : First;
				bSpectatorFollow = FollowTarget.IsValid();
				UE_LOG(LogQL, Display, TEXT("QLVIEW spectator: %s"), bSpectatorFollow ? *(TEXT("following ") + FollowTarget->GetDisplayName()) : TEXT("free camera"));
			}
			Followed = bSpectatorFollow ? FollowTarget.Get() : nullptr;
		}
		else
		{
			bSpectatorFollow = false;
		}
		bAttackWasHeld = Buttons.bAttack;
		bJumpWasHeld = Buttons.bJump;
		Watching = Followed;
		if (Followed)
		{
			const QMove::PlayerMoveState& T = Followed->GetQLMovement()->GetMoveState();
			const bool bDucked = T.BoxMaxsZ < QMove::Box::MaxsZStanding;
			EyeLocation = QL::ToUE(T.Origin + QMove::Vec3(0.f, 0.f, bDucked ? 12.f : 26.f));
			ViewRotation = FRotator(T.ViewPitch, T.ViewYaw, 0.f);
		}
		if (FollowTarget.IsValid() && FollowTarget.Get() != Followed)
		{
			FollowTarget->SetHiddenForLocalView(false);
		}
		if (!Followed)
		{
			FollowTarget = nullptr;
		}
		else
		{
			Followed->SetHiddenForLocalView(true); // we look out of its head
		}
		// cg_thirdPerson: not while watching someone else or as a spectator; the own model is drawn at the view's
		// position between the ticks like the camera
		const bool bAllowThirdPerson = !Followed && V.Type != QMove::PmType::Spectator;
		// cg_drawOwnLegs the same: at the tick positions the legs jumped against the camera (128 ticks, more frames)
		if (bAllowThirdPerson && (QLCvars::ThirdPerson() || QLCvars::DrawOwnLegs()))
		{
			Pawn->SetBodyCenter(QL::ToUE(V.Origin + QL::BoxCenterOffset(V.BoxMaxsZ)));
		}
		Pawn->UpdateFirstPersonView(EyeLocation, ViewRotation, bAllowThirdPerson);
		Pawn->UpdatePowerupVisuals(V.Powerups);
		Pawn->UpdateBody(ViewYaw, V.Type != QMove::PmType::Spectator);
		Pawn->UpdatePlayerModel(V);
		Pawn->UpdateViewModel(V.Weapon, V.WeaponStateValue, V.WeaponTime, V.Type == QMove::PmType::Normal);
		Pawn->UpdateWeaponEffects();
		Pawn->UpdateWeaponHum(V.Weapon, V.Type == QMove::PmType::Normal, IsFiring());
		QLDynamicLights::Update(GetWorld(), EyeLocation);
	}
	if (Controller)
	{
		Controller->SetControlRotation(GetViewRotation());
	}
}

void UQLMovementComponent::CountSecond()
{
	if (RealTimeMs - StatsSecondStartMs < 1000.0)
	{
		return;
	}
	const double Seconds = (RealTimeMs - StatsSecondStartMs) / 1000.0;
	AcksPerSecond = static_cast<float>(AcksThisSecond / Seconds);
	RemoteSnapshotsPerSecond = static_cast<float>(RemoteSnapshotsThisSecond / Seconds);
	RemoteSnapshotsThisSecond = 0;
	ProcessedPerSecond = static_cast<float>(ProcessedThisSecond / Seconds);
	RejectedPerSecond = static_cast<float>(RejectedThisSecond / Seconds);
	AcksThisSecond = 0;
	ProcessedThisSecond = 0;
	RejectedThisSecond = 0;
	StatsSecondStartMs = RealTimeMs;

	// dedicated server log, every 10 seconds per remote player
	const AQLPawn* Pawn = Cast<AQLPawn>(PawnOwner);
	if (Pawn && !Pawn->IsDummy() && !Cast<AQLBotController>(Pawn->GetController()) && Pawn->HasAuthority() && !GetLocalController() && ++ServerLogCounter % 10 == 0)
	{
		UE_LOG(LogQL, Display, TEXT("QLNET server: player %d: %.1f commands/s processed, %.1f/s rejected (total %d), budget %.1f ms"),
			Pawn ? Pawn->GetEntityId() : 0, ProcessedPerSecond, RejectedPerSecond, RejectedCommands, CommandBudgetMs);
	}
}

// -------------------------------------------------------------------------------------------------
// Server-side changes

void UQLMovementComponent::DebugSelfRocket()
{
	// a rocket at the own feet with the server's weapon values (Quake Live: push 100 x 1.10 -> 550 u/s)
	QMove::WeaponSettings W;
	QLCvars::ReadWeaponSettings(W);
	if (const UQLCombatComponent* Combat = GetCombat())
	{
		W = Combat->GetWeaponSettings();
	}
	float Direct = 0.f, Splash = 0.f, Radius = 0.f, Knock = 0.f, KnockSelf = 0.f;
	QMove::ProjectileValues(static_cast<uint8_t>(QMove::Weapon::RocketLauncher), W, Direct, Splash, Radius, Knock, KnockSelf);
	const QMove::Vec3 Feet = State.Origin + QMove::Vec3(0.f, 0.f, QMove::Box::MinsZ);
	const float Dist = QMove::DistanceToBox(Feet, State.Origin + State.Mins(), State.Origin + State.Maxs());
	const float Points = QMove::SplashPoints(QMove::SplashKnockbackBase(static_cast<uint8_t>(QMove::Weapon::RocketLauncher), W), Radius, Dist);
	const float Knockback = QMove::KnockbackFromDamage(Points, KnockSelf, W.MaxKnockback);
	QMove::ApplyKnockback(State, QMove::SplashKnockbackDir(State.Origin, Feet, W.KnockbackZSelf), Knockback, W.Knockback);
}

void UQLMovementComponent::ToggleNoclip()
{
	State.Type = State.Type == QMove::PmType::Noclip ? QMove::PmType::Normal : QMove::PmType::Noclip;
	State.Velocity = QMove::Vec3();
	PlaceActor(State);
	UpdateRepMove();
}

void UQLMovementComponent::TickTestAudio()
{
	const float Seconds = QLCvars::TestRecordAudio();
	if (Seconds <= 0.f || bAudioRecorded)
	{
		return;
	}
	if (AudioRecordStartMs < 0.0 && RealTimeMs > 3000.0)
	{
		AudioRecordStartMs = RealTimeMs;
		UAudioMixerBlueprintLibrary::StartRecordingOutput(GetWorld(), Seconds);
		UE_LOG(LogQL, Display, TEXT("QLNET audio test: recording %.1f s"), Seconds);
	}
	else if (AudioRecordStartMs >= 0.0 && RealTimeMs > AudioRecordStartMs + Seconds * 1000.0)
	{
		bAudioRecorded = true;
		UAudioMixerBlueprintLibrary::StopRecordingOutput(GetWorld(), EAudioRecordingExportType::WavFile, TEXT("QLAudioTest"), FString());
		UE_LOG(LogQL, Display, TEXT("QLNET audio test: saved"));
	}
}

void UQLMovementComponent::TestSpot(const FVector& QuakePos, float Yaw, float Pitch, bool bNormal)
{
	State.Type = bNormal ? QMove::PmType::Normal : QMove::PmType::Noclip;
	QMove::TeleportPlayer(State, QMove::Vec3(static_cast<float>(QuakePos.X), static_cast<float>(QuakePos.Y), static_cast<float>(QuakePos.Z) - 1.f), Pitch, Yaw, 0.f, 0.0);
	PlaceActor(State);
	UpdateRepMove();
}

void UQLMovementComponent::TickTestShots(AQLPlayerController* Controller)
{
	// cl_testShots: from 8 s on (loading, shaders), every 3 s noclip to the next spot and take a screenshot 2 s later
	const FString Spots = QLCvars::TestShots();
	const double SinceStartMs = RealTimeMs - 8000.0;
	if (Spots.IsEmpty() || SinceStartMs < 0.0)
	{
		return;
	}
	TArray<FString> Parts;
	Spots.ParseIntoArray(Parts, TEXT("|"));
	const int32 Index = static_cast<int32>(SinceStartMs / 3000.0);
	if (Index >= Parts.Num())
	{
		if (TestShotIndex < Parts.Num())
		{
			TestShotIndex = Parts.Num();
			Controller->ConsoleCommand(TEXT("quit"));
		}
		return;
	}
	if (Index != TestShotIndex)
	{
		TestShotIndex = Index;
		bTestShotTaken = false;
		// "spot~command;command": console commands run when the player arrives there (effects to look at); "+"
		// stands for a space (the value itself must not contain spaces)
		FString Spot = Parts[Index];
		FString Commands;
		if (Spot.Split(TEXT("~"), &Spot, &Commands))
		{
			TArray<FString> List;
			Commands.Replace(TEXT("+"), TEXT(" ")).ParseIntoArray(List, TEXT(";"));
			for (const FString& Command : List)
			{
				Controller->ConsoleCommand(Command.TrimStartAndEnd());
			}
		}
		TArray<FString> Values;
		Spot.Replace(TEXT("_"), TEXT(" ")).ParseIntoArrayWS(Values);
		float V[6] = { 0.f, 0.f, 0.f, 0.f, 0.f, 0.f };
		for (int32 I = 0; I < FMath::Min(Values.Num(), 6); ++I)
		{
			V[I] = FCString::Atof(*Values[I]);
		}
		// a 6th value of 1 = stand there normally (weapon in hand visible), otherwise fly (noclip)
		State.Type = V[5] != 0.f ? QMove::PmType::Normal : QMove::PmType::Noclip;
		QMove::TeleportPlayer(State, QMove::Vec3(V[0], V[1], V[2] - 1.f), V[4], V[3], 0.f, 0.0);
		PlaceActor(State);
		UpdateRepMove();
		UE_LOG(LogQL, Display, TEXT("QLNET test shot %d at (%.0f %.0f %.0f) yaw %.0f pitch %.0f"), Index, V[0], V[1], V[2], V[3], V[4]);
	}
	else if (!bTestShotTaken && QLCvars::TestShotDelay() > 0.f)
	{
		// weapon effects: the screenshot a fixed time after the next shot from this spot
		const int32 Fired = GetCombat() ? GetCombat()->GetTestShotsFired() : 0;
		if (SinceStartMs - Index * 3000.0 < 500.0)
		{
			TestShotArmedShots = Fired;
			TestShotFiredMs = -1.0;
			return;
		}
		if (TestShotFiredMs < 0.0 && Fired > TestShotArmedShots)
		{
			TestShotFiredMs = RealTimeMs;
		}
		if (TestShotFiredMs >= 0.0 && RealTimeMs - TestShotFiredMs >= QLCvars::TestShotDelay())
		{
			bTestShotTaken = true;
			Controller->ConsoleCommand(TEXT("HighResShot 1"));
		}
	}
	else if (!bTestShotTaken && SinceStartMs - Index * 3000.0 > FMath::Clamp(QLCvars::TestShotTime(), 50.f, 2900.f))
	{
		bTestShotTaken = true;
		Controller->ConsoleCommand(TEXT("HighResShot 1"));
	}
}

void UQLMovementComponent::SetFrozen(bool bFreeze)
{
	if (bFreeze ? State.Type != QMove::PmType::Normal : State.Type != QMove::PmType::Freeze)
	{
		return;
	}
	State.Type = bFreeze ? QMove::PmType::Freeze : QMove::PmType::Normal;
	State.Velocity = QMove::Vec3();
	PlaceActor(State);
	UpdateRepMove();
	OnServerStateChanged();
}

float UQLMovementComponent::GetHorizontalSpeed() const
{
	const AQLPawn* Pawn = Cast<AQLPawn>(PawnOwner);
	return QMove::Length2D(Pawn && Pawn->IsLocallyControlled() ? ViewState.Velocity : State.Velocity);
}

void UQLMovementComponent::SetSpectator(bool bSpectate)
{
	State.Type = bSpectate ? QMove::PmType::Spectator : QMove::PmType::Normal;
	State.Velocity = QMove::Vec3();
	PlaceActor(State);
	UpdateRepMove();
}
