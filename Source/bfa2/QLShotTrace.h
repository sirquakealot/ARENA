// Point traces for shots and projectiles: world geometry only (Visibility channel). Players are tested
// separately against their boxes (lag compensation needs their past positions), PlayerClip never stops shots.

#pragma once

#include "CoreMinimal.h"
#include "QMoveTypes.h"

class UWorld;

class BFA2_API FQLShotTraceProvider final : public QMove::ITraceProvider
{
public:
	explicit FQLShotTraceProvider(UWorld* InWorld) : World(InWorld) {}

	virtual void Trace(QMove::TraceResult& Out, const QMove::Vec3& Start, const QMove::Vec3& End,
		const QMove::Vec3& Mins, const QMove::Vec3& Maxs) override;
	virtual uint32_t PointContents(const QMove::Vec3& Point) override;

	// Line of sight between two points (world only).
	bool Visible(const QMove::Vec3& From, const QMove::Vec3& To);

private:
	UWorld* World = nullptr;
};
