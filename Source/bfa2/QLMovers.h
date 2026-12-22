// Moving parts of Quake maps: doors, platforms (lifts), buttons, bobbing and rotating parts.
//  - func_door: opens when a player comes near (an invisible trigger around it, 120 u deep on its thin side) or when
//    a button / trigger fires it (targetname); stays open "wait" seconds (2, -1 = for good), "lip" 8, "speed" 400,
//    spawnflags 1 = starts open; doors with the same "team" move together; a door that runs into a player goes back
//  - func_plat: waits at the bottom ("height", or its own height - lip 8, below where it is built), goes up when a
//    player steps on, stays up 1 s after the last rider got off, "speed" 200
//  - func_button: pressed by touching it, moves in by its size - lip 4 at "speed" 40, fires its target, back after 1 s
//  - trigger_multiple / trigger_once fire their target; target_relay / target_delay pass it on
//  - func_bobbing: up and down (spawnflags 1 = x, 2 = y) by "height" 32 every "speed" 4 s, "phase" 0..1
//  - func_rotating: turns around its origin brush at "speed" 100 degrees a second (drawn only, the collision stays)
//  - func_train: from path_corner to path_corner ("speed" 100, a corner's own "speed" for the way on from it, its
//    "wait" there), round and round; solid, riders are carried
//  - func_pendulum: swings "speed" 30 degrees each way around its origin brush, the time of a pendulum as long as the
//    part hangs down (drawn only, the collision stays)
//  - a func_door with "health" opens when it is shot (that much damage); like Quake it gets no trigger of its own
//  - what a trigger, button or spawn point fires can act on the player who set it off (Quake's activator):
//    target_give hands him the items it targets (those items are not on the map themselves), target_remove_powerups
//    takes his powerups; the game applies them (TakePlayerActions)
//  - target_speaker (not looping) plays when fired (TakeFiredSpeakers), func_timer fires its target every "wait"
//    +- "random" seconds while on (spawnflags 1 = on from the start; firing it switches it), target_delay passes it
//    on after "wait" +- "random" seconds, a target_relay with spawnflags 4 (RANDOM) fires only one of the entities
//    it targets, trigger_always fires its target once when the map starts (Quake III's entity descriptions)
//
// The server runs the doors, platforms and buttons and replicates their state (AQLBspMap::MoverStates); every
// machine computes the positions from that state and a time. A player's movement uses the time of its command
// (its CommandTime + a clock offset the server sends, UQLMovementComponent::MoverClock), so the client's prediction
// and the server trace and carry exactly the same positions for the same command. Movement and shot traces add the
// movers (FQLTraceProvider / FQLShotTraceProvider). Game Quake units (UE axes).

#pragma once

#include "CoreMinimal.h"
#include "QMoveTypes.h"

class FQLBrushCollision;
struct FQLBrushHit;

namespace QLMover
{
	// entity ids of movers in traces (players are their PlayerId + 1)
	constexpr int32 EntityBase = 1 << 20;
	inline bool IsMoverEntity(int32 Entity) { return Entity >= EntityBase; }

	enum class EType : uint8 { Door, Plat, Button, Bobbing, Rotating, Train, Pendulum };
	// where a door / platform / button is: at rest (Pos1), on the way, or at the other end (Pos2)
	enum class EPhase : uint8 { Pos1, ToPos2, Pos2, ToPos1 };
}

struct FQLMoverStateRep;

// an item a target_give hands out (QMove::ItemId; Count = the map's "count", a powerup's seconds, < 0 = default)
struct FQLMapGive
{
	uint8 Item = 0;
	float Count = -1.f;
};

class BFA2_API FQLMovers
{
public:
	struct FMover
	{
		QLMover::EType Type = QLMover::EType::Door;
		int32 Model = 0;
		FBox Bounds = FBox(ForceInit); // where it is built
		FVector Pos1 = FVector::ZeroVector; // offsets from where it is built
		FVector Pos2 = FVector::ZeroVector;
		double Duration = 1.0; // seconds from one end to the other
		double Wait = 2.0;     // seconds at Pos2 before going back (< 0: never)
		bool bCrusher = false;
		int32 Team = -1;       // doors that move together share the team id (the first one's index)
		FString TargetName, Target;
		// bobbing / rotating
		FVector Axis = FVector::ZeroVector; // bobbing: the full swing; rotating: degrees per second (pitch, yaw, roll)
		double Period = 4.0, Phase = 0.0;
		FVector Pivot = FVector::ZeroVector;
		FRotator BaseRotation = FRotator::ZeroRotator; // pendulum: its "angles"
		// train: the way as stops (offsets) with the wait there and the time to the next one; Period = once round
		struct FStop
		{
			FVector Offset = FVector::ZeroVector;
			double Wait = 0.0;
			double Move = 0.0;
		};
		TArray<FStop> Stops;
		bool bLoop = false;
		// a door that opens when shot: the damage it takes (Health), what it got so far
		double Health = 0.0;
		double Damage = 0.0;
		TSharedPtr<FQLBrushCollision> Collision; // its brushes where it is built (null: not solid)

		bool IsTurning() const { return Type == QLMover::EType::Rotating || Type == QLMover::EType::Pendulum; }

		// state (replicated for doors, platforms and buttons)
		QLMover::EPhase State = QLMover::EPhase::Pos1;
		double StartTime = 0.0;  // server seconds when the current move or wait began
		double StartFrac = 0.0;  // 0 = Pos1, 1 = Pos2 at StartTime
		// now (UpdatePositions)
		FVector Offset = FVector::ZeroVector;
		FRotator Rotation = FRotator::ZeroRotator;
		double Frac = 0.0;
	};

	struct FTrigger
	{
		FBox Box = FBox(ForceInit);
		int32 Door = -1;          // a door's own trigger (opens it and its team)
		int32 Plat = -1;          // a platform's trigger (sends it up when it is at the bottom)
		FString Target;           // trigger_multiple: fires this
		double Wait = 0.5;        // trigger_multiple: seconds before it fires again (< 0: once)
		double NextTime = 0.0;
	};

	TArray<FMover> Movers;
	TArray<FTrigger> Triggers;
	TMap<FString, TArray<FString>> Relays; // target_relay / target_delay: targetname -> its targets

	// what a targetname does to the player who fired it (target_give, target_remove_powerups)
	struct FPlayerAction
	{
		TArray<FQLMapGive> Give;
		bool bRemovePowerups = false;
	};
	TMap<FString, FPlayerAction> PlayerActions;
	TMap<FString, TArray<int32>> SpeakerTargets; // targetname -> one-shot speakers (indices of the map's list)
	struct FTimer
	{
		FString TargetName, Target;
		double Wait = 1.0, Random = 0.0;
		bool bOn = false;
		double NextTime = 0.0;
	};
	TArray<FTimer> Timers;
	struct FDelay
	{
		TArray<FString> Targets;
		double Wait = 1.0, Random = 0.0;
	};
	TMap<FString, FDelay> Delays; // target_delay: targetname -> targets and delay
	TSet<FString> RandomRelays;   // target_relay RANDOM ("<targetname>\n<target>"): fires one of the entities with that target's name
	TArray<FString> StartTargets; // trigger_always: fired once in the first ServerTick

	bool IsEmpty() const { return Movers.Num() == 0 && Triggers.Num() == 0 && Timers.Num() == 0 && StartTargets.Num() == 0; }

	// Positions for a server time (seconds); every machine, every frame (drawing, shots, sounds).
	void UpdatePositions(double Time);
	// Where a door / platform / button / bobbing part is at a time (from the current state).
	FVector OffsetAt(int32 Index, double Time) const;

	// Server: triggers touched by the boxes (game Quake units), timed returns, blocking.
	struct FPlayerBox
	{
		FVector Min, Max;
		int32 GroundEntity = -1;
		bool bTouchesTriggers = true; // alive players (not spectators)
		double MoverTime = -1.0;      // the time its own movement sees the movers at (< 0: the server time)
		int32 Player = -1;            // its entity id: the activator of what it sets off (< 0: none)
	};
	// returns true when a state changed (replicate)
	bool ServerTick(double Time, const TArray<FPlayerBox>& Players);

	// Fires every mover / relay with this targetname; Activator = the entity id of the player who set it off (< 0: none).
	void Fire(const FString& TargetName, double Time, int32 Depth = 0, int32 Activator = -1);

	// Server: the player actions fired since the last call (activator entity id, targetname of the action).
	TArray<TPair<int32, FString>> TakePlayerActions() { TArray<TPair<int32, FString>> Out = MoveTemp(FiredActions); FiredActions.Reset(); return Out; }
	// Server: the one-shot speakers fired since the last call (speaker index, activator entity id or -1).
	TArray<TPair<int32, int32>> TakeFiredSpeakers() { TArray<TPair<int32, int32>> Out = MoveTemp(FiredSpeakers); FiredSpeakers.Reset(); return Out; }

	// Server: a shot or explosion (radius 0: a bullet's impact) damaged what is near the point; doors that open when
	// shot take it (they open in the next ServerTick).
	void Damage(const FVector& Point, double Radius, double Amount);

	// Traces against the movers where they are at Time (< 0: where UpdatePositions put them), merged into a world trace
	// like Quake does (the nearest hit wins; start solid adds up). OutEntity becomes the mover's entity id when one is
	// the nearest hit.
	void Trace(FQLBrushHit& InOut, int32& InOutEntity, const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs, uint32 Mask,
		double Time = -1.0) const;
	// Bot navigation: only the platforms, at the bottom where they wait (doors count as open); the graph links them
	// to the top (EQLNavLinkType::Lift)
	void TraceNavigation(FQLBrushHit& InOut, const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs, uint32 Mask) const;
	uint32 PointContents(const FVector& Point, double Time = -1.0) const;
	// where the mover of an entity id is at Time (false: not a mover)
	bool OffsetOf(int32 Entity, double Time, FVector& OutOffset) const;

	// replication
	void WriteStates(TArray<FQLMoverStateRep>& Out) const;
	void ReadStates(const TArray<FQLMoverStateRep>& In);

	// the sounds of a mover starting and stopping (game paths), for what changed in the last UpdatePositions
	struct FSoundEvent
	{
		FVector Location;
		const TCHAR* Sound;
	};
	TArray<FSoundEvent> TakeSounds() { TArray<FSoundEvent> Out = MoveTemp(Sounds); Sounds.Reset(); return Out; }

private:
	void Use(int32 Index, double Time, int32 Activator = -1);       // a door / platform / button is triggered (and its team)
	void UseOne(int32 Index, double Time, int32 Activator = -1);
	void Start(int32 Index, QLMover::EPhase Phase, double Time);
	double FracAt(const FMover& M, double Time) const;
	bool Blocked(const FMover& M, double Time, const TArray<FPlayerBox>& Players, int32 Entity) const;
	void TraceAt(FQLBrushHit& InOut, int32& InOutEntity, int32 Index, const FVector& Offset, const FVector& Start, const FVector& End, const FVector& Mins,
		const FVector& Maxs, uint32 Mask) const;
	double StartDelay = 0.0; // seconds ahead that a start begins (ServerTick)
	TArray<int32> ShotDoors; // opened by Damage, used in the next ServerTick
	TArray<QLMover::EPhase> SoundPhase; // the phase each mover was last heard in
	TArray<FSoundEvent> Sounds;
	TArray<TPair<int32, FString>> FiredActions;
	TArray<TPair<int32, int32>> FiredSpeakers;
	struct FPendingFire
	{
		double Time = 0.0;
		FString Target;
		int32 Activator = -1;
	};
	TArray<FPendingFire> PendingFires; // target_delay
	bool bStarted = false;
	// a RANDOM relay: one of the entities with this targetname (a door, a speaker, a relay's target ...), not all
	void FireOne(const FString& TargetName, double Time, int32 Depth, int32 Activator);
};
