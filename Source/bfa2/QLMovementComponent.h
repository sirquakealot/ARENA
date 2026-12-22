// Runs the Quake movement core for a pawn (section 7.1, 7.3, 7.10, 8, 9).
//
// Roles:
//  - local player with authority (offline, listen-server host): simulates directly
//  - local player on a client: predicts every tick, sends the last 4 commands to the server,
//    reconciles with the server's acknowledged state (replays unacknowledged commands)
//  - remote client's pawn on the server: runs that client's commands as they arrive (authoritative),
//    limited to real time (speedhack protection), acknowledges every batch
//  - other players on a client: snapshot interpolation about 2 ticks behind, short extrapolation
//
// Fixed 128 Hz ticks from a real-time accumulator; any render frame rate. Mouse look every frame.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PawnMovementComponent.h"
#include "QLTraceProvider.h"
#include "QMoveSettings.h"
#include "QMoveTypes.h"
#include "QTickClock.h"
#include "QWeapons.h"
#include "QLMovementComponent.generated.h"

class AQLPlayerController;
class UQLCombatComponent;
class UQLTriggerComponent;

// Compact state of a player for everyone else (not sent to the owner).
USTRUCT()
struct FQLRepMove
{
	GENERATED_BODY()

	// the player's command time (ms): advances exactly one tick per processed command
	UPROPERTY()
	double CmdTime = 0.0;

	// server clock when this state was sent (lag compensation: clients send back what they showed)
	UPROPERTY()
	double ServerTime = 0.0;

	UPROPERTY()
	FVector3f Origin = FVector3f::ZeroVector;

	UPROPERTY()
	FVector3f Velocity = FVector3f::ZeroVector;

	UPROPERTY()
	uint16 Pitch = 0;

	UPROPERTY()
	uint16 Yaw = 0;

	// bit 0 ducked, bit 1 dead, bit 2 spectator / noclip
	UPROPERTY()
	uint8 Flags = 0;

	UPROPERTY()
	uint8 Weapon = 0;

	// QMove::Powerup bits (glow shells, invisibility)
	UPROPERTY()
	uint8 Powerups = 0;

	// the current weapon's ammo (0..200, 255 = infinite), for the HUD of a spectator who follows this player
	UPROPERTY()
	uint8 Ammo = 0;

	// the latest movement event with a sound (footstep, jump, landing, water, weapon change), so the other
	// players hear it: a new EventSeq means a new event; surface 0 normal, 1 metal, 2 energy, 3 silent
	UPROPERTY()
	uint8 EventSeq = 0;

	UPROPERTY()
	uint8 Event = 0;

	UPROPERTY()
	uint8 EventSurface = 0;
};

UCLASS(ClassGroup = (QL), meta = (BlueprintSpawnableComponent))
class BFA2_API UQLMovementComponent : public UPawnMovementComponent
{
	GENERATED_BODY()

public:
	UQLMovementComponent();

	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	// Puts the player at a spawn point. BoxCenter = actor location (UE cm).
	void Spawn(const FVector& BoxCenter, float Yaw);

	const QMove::PlayerMoveState& GetMoveState() const { return State; }
	QMove::PlayerMoveState& GetMutableMoveState() { return State; }
	const QMove::PlayerMoveState& GetViewState() const { return ViewState; }
	const QMove::MoveSettings& GetSettings() const { return Settings; }
	// Test: the player to a spot (Quake units), standing normally or flying (screenshots at a fixed place).
	void TestSpot(const FVector& QuakePos, float Yaw, float Pitch, bool bNormal);

	FVector GetEyeLocation() const { return EyeLocation; }
	FRotator GetViewRotation() const { return FRotator(ViewPitch, ViewYaw, 0.f); }
	// The player whose eyes this player looks through: dead in a round mode, or a spectator following
	// someone (null = own view).
	const class AQLPawn* GetFollowTarget() const { return FollowTarget.Get(); }
	// The player whose eyes the view is in right now (following as a spectator, or out in a round mode), else null.
	const class AQLPawn* GetWatchedPawn() const { return Watching.Get(); }
	// "follow <name>" (client side): watch that player once this player is a spectator
	void RequestFollow(const FString& Name) { PendingFollow = Name; }
	void SetViewAngles(float Pitch, float Yaw);
	FQLTraceProvider& GetTrace() { return Trace; }
	// The mover time (seconds, see MoverClockOffset) of this player's latest state plus the time since; false before
	// the server sent the offset.
	bool GetMoverClock(double& OutSeconds, bool bSinceState = true) const;

	// Buttons of the last command simulated for the first time (respawn by click).
	uint32 GetLastButtons() const { return LastButtons; }
	// Attack held with a usable weapon (gauntlet / lightning gun firing loops, spinning barrels).
	bool IsFiring() const;
	static bool FiringNow(const QMove::PlayerMoveState& S, uint32 Buttons);

	// Server-side changes (applied on the server, the owner gets them with the next acknowledgement).
	void DebugSelfRocket();
	void ToggleNoclip();
	void SetSpectator(bool bSpectate);
	// Intermission: living players stand still and cannot shoot (PmType::Freeze) until they respawn.
	void SetFrozen(bool bFreeze);
	bool IsSpectator() const { return State.Type == QMove::PmType::Spectator; }

	// Server: the state was changed outside a command (damage knockback, death): place the box, send it.
	void OnServerStateChanged();

	// Server, lag compensation (section 9): the server time (ms) the current command's shooter saw the
	// other players at, capped at sv_maxRewind, and this player's box at a server time.
	double GetShotRewindTime() const;
	bool GetBoxAtTime(double ServerTimeMs, QMove::Vec3& OutMin, QMove::Vec3& OutMax) const;

	// Client: server time of the state this (remote) player is drawn at right now.
	bool GetShownServerTime(double& OutMs) const { OutMs = ShownServerTimeMs; return bHasShownServerTime; }

	// Diagnostics for the HUD / net graph
	// the own player: the view's speed (partial tick); everyone else (bots, a followed player): the simulated state
	float GetHorizontalSpeed() const;
	int32 GetTicksLastFrame() const { return TicksLastFrame; }
	double GetLeftoverMs() const { return Clock.GetLeftoverMs(); }
	int32 GetCorrections() const { return Corrections; }
	float GetLastCorrectionError() const { return LastCorrectionError; }
	float GetAcksPerSecond() const { return AcksPerSecond; }
	int32 GetPendingCommands() const { return static_cast<int32>(CommandSequence - LastAckedSequence); }
	int32 GetRejectedCommands() const { return RejectedCommands; }
	// Server, a remote player (sv_perfLog): its commands since the last call - run, rejected (faster than real time),
	// missing (never arrived, not even as a copy in a later packet) - and the longest time without a command packet
	struct FServerCommandStats
	{
		int32 Processed = 0;
		int32 Rejected = 0;
		int32 Missing = 0;
		double LongestSilenceMs = 0.0;
	};
	FServerCommandStats TakeServerCommandStats()
	{
		const FServerCommandStats Out = ServerCommandStats;
		ServerCommandStats = FServerCommandStats();
		return Out;
	}
	float GetRemoteInterpDelayMs() const { return static_cast<float>(InterpDelayMs); }
	float GetRemoteSnapshotsPerSecond() const { return RemoteSnapshotsPerSecond; }
	int32 GetRemoteExtrapolatedFrames() const { return RemoteExtrapolatedFrames; }
	// client: ms since the server's last acknowledgement arrived (lagometer)
	double GetMsSinceLastAck() const { return LastAckRealMs < 0.0 ? 0.0 : RealTimeMs - LastAckRealMs; }
	float GetRemoteExtrapolatedPercent() const { return RemoteFrames > 0 ? 100.f * RemoteExtrapolatedFrames / RemoteFrames : 0.f; }

	// Network: client -> server, all commands the server hasn't acknowledged yet (4..32, against loss and reordering)
	UFUNCTION(Server, Unreliable)
	void ServerMoveCommands(const TArray<uint8>& Commands);

	// Network: server -> owning client, the authoritative state after the given command
	UFUNCTION(Client, Unreliable)
	void ClientAckMove(uint32 Sequence, const TArray<uint8>& StateBytes);

protected:
	UPROPERTY(ReplicatedUsing = OnRep_RepMove)
	FQLRepMove RepMove;

	UFUNCTION()
	void OnRep_RepMove();

private:
	struct FPredictedTick
	{
		QMove::UserCmd Cmd;
		QMove::PlayerMoveState After;
	};

	struct FRemoteSnapshot
	{
		double CmdTime = 0.0;
		double ServerTime = 0.0;
		QMove::Vec3 Origin;
		QMove::Vec3 Velocity;
		float Pitch = 0.f;
		float Yaw = 0.f;
		uint8 Flags = 0;
	};

	static constexpr int32 HistorySize = 256;

	// Doors and platforms for a command are where they are at its mover time: CommandTime / 1000 + MoverClockOffset
	// (seconds of server world time). The server sets the offset (again when the commands drift more than 0.25 s from
	// its clock) and sends it to the owner, so both trace and carry the same positions for the same command. Standing
	// on a mover carries the player by how far it moved during the command.
	UPROPERTY(Replicated)
	double MoverClockOffset = -1.0e9;
	double LastLiftLogMs = 0.0; // cl_testInput 6
	void CarryWithMover(QMove::PlayerMoveState& S, double FromSeconds, double ToSeconds);

	// movement events for the other players (server) and the last one played (clients)
	uint8 PendingEventSeq = 0;
	uint8 PendingEvent = 0;
	uint8 PendingEventSurface = 0;
	uint8 PlayedEventSeq = 0;
	bool bHavePlayedEventSeq = false;

	QMove::PlayerMoveState State;      // committed (offline / server: authoritative, client: predicted)
	QMove::PlayerMoveState ViewState;  // State advanced by the leftover time, for rendering only
	QMove::PlayerMoveState PreviousTickState;
	QMove::MoveSettings Settings;
	QMove::FixedTickClock Clock;
	FQLTraceProvider Trace;
	uint32 CommandSequence = 0;
	uint8 SeenAngleResetCount = 0;
	QMove::PmType TypeBeforeAngleReset = QMove::PmType::Normal; // dead / spectating before an angle reset = a respawn
	uint32 LastButtons = 0;

	// lag compensation: server side box history and the view time of the command being processed,
	// client side the view time sent with the next commands and (remote players) the shown server time
	QMove::BoxHistory BoxHistory;
	uint32 ProcessingViewTime = 0;
	uint32 OwnViewTime = 0;
	double ShownServerTimeMs = 0.0;
	bool bHasShownServerTime = false;
	double LastCommandRealMs = 0.0;

	// automated tests (cl_testInput 2 = rail shooter, 3 = rocket jumper)
	bool bTestPositioned = false;
	// dead: the view turned to the killer once (Quake III's STAT_DEAD_YAW) and then held still
	FRotator DeadViewRotation = FRotator::ZeroRotator;
	bool bDeadViewSet = false;
	// round modes: the living player a dead player watches; spectators: the player they follow
	TWeakObjectPtr<class AQLPawn> FollowTarget;
	TWeakObjectPtr<class AQLPawn> Watching; // the followed player whose eyes the view is in this frame
	// spectators (client side): Fire follows the next player, Jump goes back to the free camera
	bool bSpectatorFollow = false;
	FString PendingFollow;
	bool bAttackWasHeld = false;
	bool bJumpWasHeld = false;
	double TestFollowPressMs = -1.0e9;
	double TestReadySentMs = -1.0e9;
	bool bTestKilled = false;
	double FirstAckRealMs = -1.0;
	double LastAckRealMs = -1.0;
	float TestHighestZ = 0.f;
	// client: false while a Quake map (AQLBspMap) is still loading
	bool bWorldReady = false;
	// automated screenshots (cl_testShots)
	int32 TestShotIndex = -1;
	bool bTestShotTaken = false;
	int32 TestShotArmedShots = -1;  // cl_testShotDelay: shots fired when the spot was reached
	double TestShotFiredMs = -1.0;  // and when the next shot came
	void TickTestShots(AQLPlayerController* Controller);
	// automated sound recording (cl_testRecordAudio)
	double AudioRecordStartMs = -1.0;
	bool bAudioRecorded = false;
	void TickTestAudio();

	float ViewPitch = 0.f;
	float ViewYaw = 0.f;
	FVector EyeLocation = FVector::ZeroVector;

	// client prediction
	TArray<FPredictedTick> History;
	uint32 LastAckedSequence = 0;
	int32 Corrections = 0;
	float LastCorrectionError = 0.f;
	QMove::Vec3 CorrectionOffsetStart;
	double CorrectionStartMs = -1.0e9;
	int32 CorrectionsAfterWarmup = 0;
	int32 AcksThisSecond = 0;
	float AcksPerSecond = 0.f;
	double StatsSecondStartMs = 0.0;
	bool bTestReported = false;

	// server side of a remote client
	uint32 LastProcessedSequence = 0;
	double CommandBudgetMs = 2.0 * (1000.0 / 128.0);
	int32 RejectedCommands = 0;
	int32 ProcessedThisSecond = 0;
	int32 RejectedThisSecond = 0;
	float ProcessedPerSecond = 0.f;
	float RejectedPerSecond = 0.f;
	int32 ServerLogCounter = 0;
	int32 GapLogCount = 0;
	FServerCommandStats ServerCommandStats;
	double LastCommandPacketSeconds = 0.0; // platform clock

	// remote players (interpolation)
	TArray<FRemoteSnapshot> Snapshots;
	TArray<TPair<double, double>> ClockSamples; // (local time, cmd time - local time)
	double ClockOffsetMs = 0.0;
	double InterpDelayMs = 2.0 * (1000.0 / 128.0);
	int32 RemoteSnapshotsThisSecond = 0;
	float RemoteSnapshotsPerSecond = 0.f;
	int32 RemoteFrames = 0;
	int32 RemoteExtrapolatedFrames = 0;

	// real time, from the platform clock (see TickComponent)
	double LastTickSeconds = 0.0;
	double RealTimeMs = 0.0;
	double LastMouseLookSeconds = 0.0; // mouse acceleration: the time of the last mouse look
	float PartialStepOffset = 0.f;     // a step up taken only by the partial-tick view (undone until its tick)

	// visual smoothing only (never in the simulation)
	float SmoothedViewHeight = QMove::Box::ViewHeightStanding;
	float StepOffsetStart = 0.f;
	double StepStartMs = -1.0e9;
	float LandDip = 0.f;
	double LandStartMs = -1.0e9;

	int32 TicksLastFrame = 0;
	TArray<UQLTriggerComponent*> TouchedTriggers;
	// Quake III's jumppad_ent: the jump pad touched in the last tick that ran for the first time (only compared, never
	// used); a pad sounds when the player comes onto a pad it did not touch in that tick
	const UQLTriggerComponent* LastJumpPad = nullptr;

	AQLPlayerController* GetLocalController() const;
	UQLCombatComponent* GetCombat() const;
	void UpdateSettings();
	void TickLocal(AQLPlayerController* Controller, double FrameMs);
	void TickServerRemote(double FrameMs);
	void TickDummy(double FrameMs);
	void TickBot(class AQLBotController* Bot, double FrameMs);
	void TickSimulatedProxy();
	void ApplyTestInput(AQLPlayerController* Controller);
	uint32 ComputeViewTime() const;
	void PushRemoteSnapshot(const FRemoteSnapshot& Snap);
	bool InterpolateRemote(FRemoteSnapshot& Shown);

	void ApplyMouseLook(AQLPlayerController* Controller);
	QMove::UserCmd BuildCommand(double Msec, const AQLPlayerController* Controller) const;
	// bFirstTime: the command runs for the first time (events, firing, damage). Replays after a
	// correction only repeat the movement and the knockback the prediction already applied.
	void SimulateCommand(QMove::PlayerMoveState& S, const QMove::UserCmd& Cmd, bool bFirstTime);
	void TouchTriggers(QMove::PlayerMoveState& S, bool bFirstTime);
	void HandleEvents(const QMove::StepOutput& Out);
	void SendCommands();
	void UpdateRepMove();
	void PlaceActor(const QMove::PlayerMoveState& S);
	void UpdateView(AQLPlayerController* Controller);
	float CurrentStepOffset() const;
	float CurrentLandOffset() const;
	QMove::Vec3 CurrentCorrectionOffset() const;
	void ResetViewSmoothing();
	void CountSecond();
};
