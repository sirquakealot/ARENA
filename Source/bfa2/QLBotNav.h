// Bot navigation (section 32): a graph of standing spots generated from the map with the movement code's own
// collision. Recast cannot see the Quake brush collision and knows nothing of Quake movement, so the graph is
// probed the way the movement step moves: walking (ramps, steps up to pmove_stepHeight), drops from ledges,
// and jump pads and teleporters simulated with the movement core. Nodes lie on a 32 u grid; a cell can hold
// several floors above each other.

#pragma once

#include "CoreMinimal.h"
#include "QLTraceProvider.h"
#include "QMoveSettings.h"
#include "QMoveTypes.h"

class UWorld;
struct FQLNavBuilder;

enum class EQLNavLinkType : uint8
{
	Walk,     // both ways usually (the way back is its own link)
	Drop,     // down from a ledge, one way
	JumpPad,  // onto the pad, the pad throws the player to the landing node
	Teleport, // into the teleporter, out at the destination
	Jump,     // a running jump from this node (onto a ledge, over a gap), one way
	RocketJump, // from a standstill: jump and a rocket at the feet, up to a high item or spawn (skilled bots only)
	Lift,     // a platform (func_plat): stand on it at the bottom and ride it up
};

struct FQLNavLink
{
	int32 To = -1;
	EQLNavLinkType Type = EQLNavLinkType::Walk;
	float Seconds = 0.f; // travel time at running speed (flights: simulated)
};

struct FQLNavNode
{
	QMove::Vec3 Origin;    // origin of a player standing there
	int32 FirstLink = 0;
	int32 NumLinks = 0;
	bool bTrigger = false; // touches a jump pad or teleporter: the only way on is its link
	bool bEdge = false;    // lava, slime or a deadly drop right next to it (costs more, approached slowly)
};

class BFA2_API FQLNavGraph
{
public:
	FQLNavGraph();
	~FQLNavGraph();
	FQLNavGraph(const FQLNavGraph&) = delete;
	FQLNavGraph& operator=(const FQLNavGraph&) = delete;

	// Floods the map from the seed points (spawn points, items, teleporter exits: anywhere above a floor).
	// Returns the number of nodes.
	// ItemSpots: where items stand (rocket jump targets); null = the items of the running game.
	int32 Build(UWorld* World, const QMove::MoveSettings& Settings, const TArray<QMove::Vec3>& Seeds, const TArray<QMove::Vec3>* ItemSpots = nullptr);
	// The same spread over frames: BeginBuild, then ContinueBuild once per frame with a time budget until it
	// returns true (built). The graph is usable only when built.
	bool BeginBuild(UWorld* World, const QMove::MoveSettings& Settings, const TArray<QMove::Vec3>& Seeds, const TArray<QMove::Vec3>* ItemSpots = nullptr);
	bool ContinueBuild(double BudgetMs);
	bool IsBuilding() const { return Builder.IsValid(); }
	// Seeds of a running game: player starts, items, teleporter destinations.
	static void GatherSeeds(UWorld* World, TArray<QMove::Vec3>& OutSeeds);

	bool IsBuilt() const { return bReady && Nodes.Num() > 0; }
	int32 NumNodes() const { return Nodes.Num(); }
	int32 NumLinks() const { return Links.Num(); }
	double GetBuildMs() const { return BuildMs; }
	const FQLNavNode& GetNode(int32 Index) const { return Nodes[Index]; }
	TConstArrayView<FQLNavLink> GetLinks(int32 Node) const { return TConstArrayView<FQLNavLink>(Links.GetData() + Nodes[Node].FirstLink, Nodes[Node].NumLinks); }
	int32 CountLinks(EQLNavLinkType Type) const;

	// The node of a player at Origin: the nearest one in the cells around it with a floor near the feet,
	// -1 if there is none within MaxDistance.
	int32 FindNode(const QMove::Vec3& Origin, float MaxDistance = 64.f) const;

	// Fastest path (A*): OutPath = the nodes from From to To. False if To cannot be reached. Rocket jump links
	// only with bRocketJumps.
	bool FindPath(int32 From, int32 To, TArray<int32>& OutPath, float* OutSeconds = nullptr, bool bRocketJumps = false) const;
	// Travel time from one node to every node (Dijkstra), negative = unreachable.
	void TravelTimes(int32 From, TArray<float>& OutSeconds, bool bRocketJumps = false) const;

	static constexpr float Spacing = 32.f;

	static FIntPoint CellOf(const QMove::Vec3& P);

	// Is the straight run from a standing spot to another one safe (no wall, a floor all the way, no drop)?
	bool CanRunStraight(const QMove::Vec3& From, const QMove::Vec3& To) const;

private:
	TArray<FQLNavNode> Nodes;
	TArray<FQLNavLink> Links;
	TMap<FIntPoint, TArray<int32>> Cells;
	double BuildMs = 0.0;
	TUniquePtr<FQLNavBuilder> Builder; // while a time-sliced build runs
	bool bReady = false;
	void FinishBuild();
	// FindNode checks the line to a node (no node behind a wall)
	mutable FQLTraceProvider NavTrace;
	float StepHeight = 22.f;
};

// Follows a path of nodes with movement commands (section 32: the next path point becomes the view yaw and
// forwardmove; no direct movement). Straight stretches are cut short when the run is safe. Used by the bots
// and by the navigation test, so both move exactly alike.
class BFA2_API FQLBotPathFollower
{
public:
	enum class EStatus : uint8
	{
		Moving,
		Arrived, // at the last node, then running to the final point until the caller is done
		Stuck,   // no progress: plan again
		Lost,    // off the path (pushed, fell): plan again
		Idle,
	};

	void SetPath(const FQLNavGraph* InGraph, const TArray<int32>& InPath, const QMove::Vec3& InFinalPoint, double NowMs);
	void Clear() { Path.Reset(); Status = EStatus::Idle; }
	bool HasPath() const { return Path.Num() > 0; }
	EStatus GetStatus() const { return Status; }
	int32 GetGoalNode() const { return Path.Num() > 0 ? Path.Last() : -1; }

	// One movement tick: the yaw to look along and the moves (forward, right, up; -127..127).
	EStatus Update(const QMove::PlayerMoveState& S, double NowMs, float& OutYaw, int8& OutForward, int8& OutRight, int8& OutUp);

	// The point the bot runs at right now (debugging, aiming the view while running).
	const QMove::Vec3& GetSteerPoint() const { return SteerPoint; }

	// A rocket jump on the path: the next link (or the one after) is one. At its take-off, standing still and
	// facing the landing, the caller jumps and fires the rocket down (RocketJumpPitch) when WantsRocketJump().
	bool IsRocketJumpAhead() const;
	bool WantsRocketJump() const { return bRocketJumpNow; }
	static constexpr float RocketJumpPitch = -85.f;

	// How far the path runs on straight ahead from Pos (plain walking, no turn over 25 degrees, a safe straight
	// run): 0 if it turns or ends soon. OutPoint = where that straight stretch ends. For strafe jumping.
	float StraightRunAhead(const QMove::Vec3& Pos, QMove::Vec3& OutPoint) const;

private:
	const FQLNavGraph* Graph = nullptr;
	TArray<int32> Path;
	QMove::Vec3 FinalPoint;
	QMove::Vec3 SteerPoint;
	int32 Next = 0;              // index in Path of the node being run to
	EStatus Status = EStatus::Idle;
	double ProgressCheckMs = 0.0;
	float ProgressBest = 1.0e9f; // nearest distance to the current node since the last check
	double JumpUntilMs = 0.0;
	double LastShortcutMs = -1.0e9;
	int32 JumpIndex = -1;        // path index of the landing of the jump ahead
	bool bRocketJumpNow = false;
	double RocketWaitSinceMs = -1.0;
	double LiftWaitSinceMs = -1.0;
	uint8 JumpPhase = 0;         // 0 to the run-up point, 1 through the take-off, 2 in the air
	double JumpStartMs = 0.0;

	EQLNavLinkType LinkTypeInto(int32 PathIndex) const;
};
