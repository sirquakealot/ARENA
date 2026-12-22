// Bots (sections 29-32): players that run on the server and move only by producing UserCmds for the shared
// movement code, exactly like a client's commands. Navigation: FQLNavGraph (QLBotNav). Decisions at 10 Hz,
// one command per 128 Hz movement tick. They see along clear lines (map collision, no seeing through walls),
// hear shots, footsteps and jumps, remember where an enemy was last, pick items by value, distance and respawn
// time, choose weapons by distance, lead projectiles, aim rockets at the feet, strafe and jump to dodge, and
// retreat for health or out of sight when weak.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Controller.h"
#include "Subsystems/WorldSubsystem.h"
#include "QLBotNav.h"
#include "QMoveTypes.h"
#include "QLBot.generated.h"

class AQLItem;
class AQLPawn;

// Personality (section 31): noticeable in play through weapon choice, aggression and camping.
struct FQLBotProfile
{
	const TCHAR* Name = TEXT("");
	uint8 FavoriteWeapon = 0;
	float Aggression = 0.5f;  // 0..1: takes fights, chases
	float Camping = 0.2f;     // 0..1: waits at strong spots
	float Accuracy = 1.f;     // aim error factor (below 1 = better than the skill level)
	const TCHAR* KillLines[3] = {};
	const TCHAR* DeathLines[2] = {};
};

// Skill levels 1-5 (section 30).
struct FQLBotSkill
{
	float ReactionMs = 300.f;   // from first sight to the first shot
	float AimErrorDeg = 3.f;    // wandering aim error
	float TurnSpeed = 600.f;    // degrees per second
	float LeadQuality = 0.7f;   // 0 = aims at the target, 1 = exact lead
	bool bItemTiming = true;    // walks to items that are about to respawn
	bool bStrafeJump = false;   // strafe jumps and hops on long runs
	float SwitchDelayMs = 600.f;
	float Dodge = 0.5f;         // how much it strafes and jumps under fire
	float TrackLagMs = 120.f;   // continuous weapons (lightning, machinegun) follow the target this late
};

UCLASS()
class BFA2_API UQLBotNavSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	// The map's navigation graph once it is built, null before that. The first call (the first bot) starts the
	// build once the map is loaded; it runs a few milliseconds per frame, so the game does not stall, and the
	// bots wait for it (about 1-3 s).
	const FQLNavGraph* GetGraph(const QMove::MoveSettings& Settings);

	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

private:
	FQLNavGraph Graph;
	bool bStarted = false;
};

UCLASS()
class BFA2_API AQLBotController : public AController
{
	GENERATED_BODY()

public:
	AQLBotController();

	static int32 NumProfiles();
	static const FQLBotProfile& GetProfile(int32 Index);
	static const FQLBotSkill& GetSkillLevel(int32 Skill);

	void Setup(int32 ProfileIndex, int32 InSkill);
	int32 GetSkill() const { return Skill; }
	int32 GetProfileIndex() const { return ProfileIndex; }

	// Server, every movement tick of its pawn: the command (view angles, moves, buttons, weapon).
	void BuildCommand(const QMove::PlayerMoveState& S, double CommandTimeMs, QMove::UserCmd& Cmd);

	// Game events (server)
	void OnDamaged(AQLPawn* Attacker);
	void OnKilledSomeone(AQLPawn* Victim);
	void OnDied(AQLPawn* Killer);

	// what it does right now (bot_debug)
	const FString& GetActivity() const { return Activity; }

private:
	int32 ProfileIndex = 0;
	int32 Skill = 3;
	FQLBotSkill SkillLevel;
	FRandomStream Random;

	// navigation
	FQLBotPathFollower Follower;
	TWeakObjectPtr<AQLItem> GoalItem;
	int32 GoalNode = -1;
	double GoalSetMs = -1.0e9;
	double NextThinkMs = 0.0;
	int32 Replans = 0;
	TMap<TWeakObjectPtr<AQLItem>, int32> ItemNodes;
	TArray<float> TravelSeconds; // from the node it stands on, refreshed with each decision
	int32 TravelFromNode = -1;
	bool bTravelRocketJumps = false;
	FString Activity;

	// enemy and memory
	TWeakObjectPtr<AQLPawn> Enemy;
	bool bEnemyVisible = false;
	double EnemySeenSinceMs = 0.0;  // continuously visible since (reaction time)
	double EnemyLastSeenMs = -1.0e9;
	QMove::Vec3 EnemyLastPos;
	QMove::Vec3 EnemyLastVel;
	TWeakObjectPtr<AQLPawn> LastAttacker;
	double LastAttackedMs = -1.0e9;

	// aim and view
	float ViewPitch = 0.f;
	float ViewYaw = 0.f;
	bool bViewInitialized = false;
	uint8 SeenAngleReset = 0;
	FVector2D AimError = FVector2D::ZeroVector;      // pitch, yaw offset (degrees)
	FVector2D AimErrorTarget = FVector2D::ZeroVector;
	double NextAimErrorMs = 0.0;
	double LastCommandMs = 0.0;

	// strafe jumping on long runs (skill 4-5)
	bool bHopping = false;
	float HopSide = 1.f;
	double NextRunCheckMs = 0.0;

	// the enemy's recent positions (continuous weapons aim where it was TrackLagMs ago, like a human tracking)
	struct FTrackSample
	{
		double Ms = 0.0;
		QMove::Vec3 Center;
	};
	TArray<FTrackSample> EnemyTrack;
	TWeakObjectPtr<AQLPawn> TrackedEnemy;

	// combat
	uint8 WantedWeapon = 0;
	double NextWeaponSwitchMs = 0.0;
	float StrafeSign = 1.f;
	double NextStrafeChangeMs = 0.0;
	double NextDodgeJumpMs = 0.0;
	bool bRetreating = false;
	bool bFireHeld = false;

	// dead: click to respawn after a moment
	double DeadSinceMs = -1.0;
	double NextDebugMs = 0.0;
	double LastReplanLogMs = -1.0e9;
	double LastReplanMs = -1.0e9;
	int32 RecentReplans = 0;
	double UnstuckUntilMs = -1.0e9;
	float UnstuckYaw = 0.f;

	AQLPawn* GetQLPawn() const;
	const FQLNavGraph* GetGraph() const;
	void Think(const QMove::PlayerMoveState& S, double NowMs);
	void Perceive(const QMove::PlayerMoveState& S, double NowMs);
	bool CanSee(const QMove::Vec3& Eye, const AQLPawn* Target) const;
	void ChooseWeapon(const QMove::PlayerMoveState& S, double NowMs);
	void ChooseGoal(const QMove::PlayerMoveState& S, double NowMs);
	bool PlanTo(const QMove::PlayerMoveState& S, int32 Node, const QMove::Vec3& FinalPoint, double NowMs);
	float ItemValue(const AQLItem* Item, const QMove::PlayerMoveState& S) const;
	int32 NodeOfItem(AQLItem* Item);
	int32 FindCoverNode(const QMove::PlayerMoveState& S) const;
	void Aim(const QMove::PlayerMoveState& S, double NowMs, float DtSeconds, float MoveYaw, bool& bOutFire);
	// the target's center TrackLagMs ago (continuous weapons)
	QMove::Vec3 LaggedEnemyCenter(const AQLPawn* Target, double NowMs);
	// strafe jumping: the wish direction in the air that gains speed while turning toward Toward
	bool StrafeJump(const QMove::PlayerMoveState& S, const QMove::Vec3& Toward, float DistanceAhead, QMove::Vec3& OutWish, int8& OutUp);
	// skill 4-5, a rocket launcher with rockets and enough health: rocket jump links are allowed
	bool CanRocketJump(const QMove::PlayerMoveState& S) const;
	// team modes without a fight: a spot next to the team's leader (or the leader's own goal)
	bool FollowTeam(const QMove::PlayerMoveState& S, double NowMs);
	// CTF: the flag goal (carrier: home; the own flag away: return it / hunt its carrier; attackers: the enemy
	// flag; defenders: back to the base) as a node, point and score like the items; false: none
	bool FlagGoal(const QMove::PlayerMoveState& S, int32& OutNode, QMove::Vec3& OutPoint, float& OutScore, FString& OutActivity) const;
	void Say(const TCHAR* Line) const;
};
