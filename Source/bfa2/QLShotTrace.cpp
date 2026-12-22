#include "QLShotTrace.h"

#include "CollisionQueryParams.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "QLBrushCollision.h"
#include "QLCore.h"
#include "QLMovers.h"
#include "QLVolumes.h"
#include "QLPawn.h"

namespace
{
	void IgnorePlayers(UWorld* World, FCollisionQueryParams& Params)
	{
		for (TActorIterator<AQLPawn> It(World); It; ++It)
		{
			Params.AddIgnoredActor(*It);
		}
	}
}

void FQLShotTraceProvider::Trace(QMove::TraceResult& Out, const QMove::Vec3& Start, const QMove::Vec3& End,
	const QMove::Vec3& Mins, const QMove::Vec3& Maxs)
{
	Out = QMove::TraceResult();
	Out.EndPos = End;
	if (!World)
	{
		return;
	}
	// a Quake map: its solid brushes with Quake's own trace
	const UQLWorldSubsystem* Subsystem = World->GetSubsystem<UQLWorldSubsystem>();
	if (const FQLBrushCollision* Brushes = Subsystem ? Subsystem->GetBrushCollision() : nullptr)
	{
		FQLBrushHit BrushHit;
		Brushes->Trace(BrushHit, FVector(Start.X, Start.Y, Start.Z), FVector(End.X, End.Y, End.Z), FVector::ZeroVector, FVector::ZeroVector, QMove::Contents::Solid);
		if (const FQLMovers* Movers = Subsystem->GetMovers())
		{
			int32 Entity = QMove::EntityWorld; // a door is world for shots
			Movers->Trace(BrushHit, Entity, FVector(Start.X, Start.Y, Start.Z), FVector(End.X, End.Y, End.Z), FVector::ZeroVector, FVector::ZeroVector, QMove::Contents::Solid);
		}
		if (BrushHit.bStartSolid)
		{
			Out.bStartSolid = true;
			Out.bAllSolid = BrushHit.bAllSolid;
		}
		if (BrushHit.Fraction < 1.0 || BrushHit.bAllSolid)
		{
			Out.Fraction = static_cast<float>(BrushHit.Fraction);
			Out.EndPos = Start + (End - Start) * Out.Fraction;
			Out.Normal = QMove::Vec3(static_cast<float>(BrushHit.Normal.X), static_cast<float>(BrushHit.Normal.Y), static_cast<float>(BrushHit.Normal.Z));
			Out.Entity = QMove::EntityWorld;
			Out.SurfaceFlags = BrushHit.SurfaceFlags;
		}
		return;
	}
	FCollisionQueryParams Params(SCENE_QUERY_STAT(QLShot), false);
	IgnorePlayers(World, Params);
	FHitResult Hit;
	const FVector From = QL::ToUE(Start);
	const FVector To = QL::ToUE(End);
	if (!World->LineTraceSingleByChannel(Hit, From, To, ECC_Visibility, Params))
	{
		return;
	}
	if (Hit.bStartPenetrating)
	{
		Out.bStartSolid = true;
		Out.bAllSolid = true;
		Out.Fraction = 0.f;
		Out.EndPos = Start;
		return;
	}
	const double Length = (To - From).Size();
	const double Back = QMove::SurfaceEpsilon * QL::UnitScale;
	Out.Fraction = static_cast<float>(FMath::Clamp((Hit.Time * Length - Back) / FMath::Max(Length, 1e-6), 0.0, 0.99999));
	Out.EndPos = Start + (End - Start) * Out.Fraction;
	Out.Normal = QL::ToQuakeDir(Hit.ImpactNormal.GetSafeNormal());
	Out.Entity = QMove::EntityWorld;
}

uint32_t FQLShotTraceProvider::PointContents(const QMove::Vec3& Point)
{
	return 0;
}

bool FQLShotTraceProvider::Visible(const QMove::Vec3& From, const QMove::Vec3& To)
{
	QMove::TraceResult Result;
	Trace(Result, From, To, QMove::Vec3(), QMove::Vec3());
	return Result.Fraction >= 0.99999f || QMove::Length(Result.EndPos - To) < 1.f;
}
