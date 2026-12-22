// UE implementation of the movement core's collision interface (section 7.9).

#pragma once

#include "CoreMinimal.h"
#include "QMoveTypes.h"

class AActor;
class UWorld;
struct FHitResult;

class BFA2_API FQLTraceProvider final : public QMove::ITraceProvider
{
public:
	void Init(UWorld* InWorld, const AActor* InMover)
	{
		World = InWorld;
		Mover = InMover;
	}

	// Only the map: players are ignored (bot navigation). On Quake maps only the brushes are traced.
	void SetWorldOnly();
	// World only as the bot navigation sees it: platforms down where they wait (see FQLMovers::TraceNavigation).
	void SetNavigation() { SetWorldOnly(); bNavigation = true; }
	// The time doors and platforms are traced at (seconds, see FQLMovers); < 0 = where they are drawn now.
	void SetMoverTime(double Seconds) { MoverTime = Seconds; }

	// Box sweep: Quake map brushes (exact Quake traces) plus the PlayerMove channel. Returns the Quake trace semantics: fraction, end position
	// pulled back to 0.125 u in front of the surface, startsolid / allsolid, hit normal, entity, surface flags.
	virtual void Trace(QMove::TraceResult& Out, const QMove::Vec3& Start, const QMove::Vec3& End,
		const QMove::Vec3& Mins, const QMove::Vec3& Maxs) override;

	virtual uint32_t PointContents(const QMove::Vec3& Point) override;

	// Entity number of an actor for the movement code: 0 = world, players use their entity id.
	static int32 EntityFor(const AActor* Actor);

private:
	// The engine sweep (maps built from boxes, other players).
	void TraceEngine(QMove::TraceResult& Out, const QMove::Vec3& Start, const QMove::Vec3& End, const QMove::Vec3& Mins, const QMove::Vec3& Maxs);

	UWorld* World = nullptr;
	const AActor* Mover = nullptr;
	bool bWorldOnly = false;
	bool bNavigation = false;
	double MoverTime = -1.0;
	TArray<const AActor*> IgnoredPlayers;

	void AddIgnored(struct FCollisionQueryParams& Params) const;
};
