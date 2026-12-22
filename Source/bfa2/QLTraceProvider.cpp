#include "QLTraceProvider.h"

#include "CollisionQueryParams.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "QLBrushCollision.h"
#include "QLCore.h"
#include "QLMovers.h"
#include "QLPawn.h"
#include "QLVolumes.h"

namespace
{
	uint32 SurfaceFlagsFor(const UPrimitiveComponent* Component)
	{
		if (!Component || Component->ComponentTags.Num() == 0)
		{
			return 0;
		}
		static const FName Slick(TEXT("QL.Slick"));
		static const FName NoDamage(TEXT("QL.NoDamage"));
		static const FName Metal(TEXT("QL.Metal"));
		static const FName Energy(TEXT("QL.Energy"));
		static const FName NoSteps(TEXT("QL.NoSteps"));
		uint32 Flags = 0;
		if (Component->ComponentHasTag(Slick)) { Flags |= QMove::Surface::Slick; }
		if (Component->ComponentHasTag(NoDamage)) { Flags |= QMove::Surface::NoDamage; }
		if (Component->ComponentHasTag(Metal)) { Flags |= QMove::Surface::MetalSteps; }
		if (Component->ComponentHasTag(Energy)) { Flags |= QMove::Surface::EnergySteps; }
		if (Component->ComponentHasTag(NoSteps)) { Flags |= QMove::Surface::NoSteps; }
		return Flags;
	}

	// Box contacts can report two normals. ImpactNormal is the hit surface's own normal (Chaos picks the
	// face that opposes the sweep most), which matches Quake's brush planes: standing on a ledge edge gives
	// the walkable top face, running into a step gives its front face. Hit.Normal (the shape-to-shape
	// direction, diagonal at edges) is only used when ImpactNormal does not oppose the sweep.
	FVector PickNormal(const FHitResult& Hit, const FVector& SweepDir)
	{
		const FVector Impact = Hit.ImpactNormal.GetSafeNormal();
		if (!Impact.IsZero() && FVector::DotProduct(Impact, SweepDir) < -UE_KINDA_SMALL_NUMBER)
		{
			return Impact;
		}
		const FVector Contact = Hit.Normal.GetSafeNormal();
		return Contact.IsZero() ? -SweepDir : Contact;
	}
}

void FQLTraceProvider::SetWorldOnly()
{
	bWorldOnly = true;
	IgnoredPlayers.Reset();
	if (World)
	{
		for (TActorIterator<AQLPawn> It(World); It; ++It)
		{
			IgnoredPlayers.Add(*It);
		}
	}
}

void FQLTraceProvider::AddIgnored(FCollisionQueryParams& Params) const
{
	if (bWorldOnly)
	{
		Params.AddIgnoredActors(IgnoredPlayers);
	}
}

int32 FQLTraceProvider::EntityFor(const AActor* Actor)
{
	if (const AQLPawn* Pawn = Cast<AQLPawn>(Actor))
	{
		return Pawn->GetEntityId();
	}
	return QMove::EntityWorld;
}

void FQLTraceProvider::Trace(QMove::TraceResult& Out, const QMove::Vec3& Start, const QMove::Vec3& End,
	const QMove::Vec3& Mins, const QMove::Vec3& Maxs)
{
	Out = QMove::TraceResult();
	Out.EndPos = End;
	if (!World)
	{
		return;
	}
	const UQLWorldSubsystem* Subsystem = World->GetSubsystem<UQLWorldSubsystem>();
	const FQLBrushCollision* Brushes = Subsystem ? Subsystem->GetBrushCollision() : nullptr;
	if (!Brushes)
	{
		TraceEngine(Out, Start, End, Mins, Maxs);
		return;
	}
	// a Quake map: its brushes with Quake's own trace, everything else (players) with the engine sweep
	auto ToVec = [](const QMove::Vec3& V) { return FVector(V.X, V.Y, V.Z); };
	FQLBrushHit BrushHit;
	Brushes->Trace(BrushHit, ToVec(Start), ToVec(End), ToVec(Mins), ToVec(Maxs), QMove::Contents::Solid | QMove::Contents::PlayerClip);
	// doors and platforms where they are now (bot navigation leaves them out: doors open for it, lifts are links)
	int32 BrushEntity = QMove::EntityWorld;
	if (const FQLMovers* Movers = Subsystem->GetMovers(); Movers && !bWorldOnly)
	{
		Movers->Trace(BrushHit, BrushEntity, ToVec(Start), ToVec(End), ToVec(Mins), ToVec(Maxs), QMove::Contents::Solid | QMove::Contents::PlayerClip, MoverTime);
	}
	else if (Movers && bNavigation)
	{
		Movers->TraceNavigation(BrushHit, ToVec(Start), ToVec(End), ToVec(Mins), ToVec(Maxs), QMove::Contents::Solid | QMove::Contents::PlayerClip);
	}
	if (BrushHit.bAllSolid)
	{
		Out.bStartSolid = true;
		Out.bAllSolid = true;
		Out.Fraction = 0.f;
		Out.EndPos = Start;
		return;
	}
	const QMove::Vec3 BrushEnd = Start + (End - Start) * static_cast<float>(BrushHit.Fraction);
	if (bWorldOnly)
	{
		// the brushes are the whole map
		Out.bStartSolid = BrushHit.bStartSolid;
		Out.Fraction = static_cast<float>(BrushHit.Fraction);
		Out.EndPos = BrushHit.Fraction < 1.0 ? BrushEnd : End;
		if (BrushHit.Fraction < 1.0)
		{
			Out.Normal = QMove::Vec3(static_cast<float>(BrushHit.Normal.X), static_cast<float>(BrushHit.Normal.Y), static_cast<float>(BrushHit.Normal.Z));
			Out.Entity = QMove::EntityWorld;
			Out.SurfaceFlags = BrushHit.SurfaceFlags;
		}
		return;
	}
	TraceEngine(Out, Start, BrushHit.Fraction < 1.0 ? BrushEnd : End, Mins, Maxs);
	if (Out.bAllSolid)
	{
		return;
	}
	Out.bStartSolid |= BrushHit.bStartSolid;
	if (BrushHit.Fraction < 1.0 && Out.Fraction >= 1.f)
	{
		// the brush was the first thing in the way
		Out.Fraction = static_cast<float>(BrushHit.Fraction);
		Out.EndPos = BrushEnd;
		Out.Normal = QMove::Vec3(static_cast<float>(BrushHit.Normal.X), static_cast<float>(BrushHit.Normal.Y), static_cast<float>(BrushHit.Normal.Z));
		Out.Entity = BrushEntity;
		Out.SurfaceFlags = BrushHit.SurfaceFlags;
	}
	else if (BrushHit.Fraction < 1.0)
	{
		// something else (a player) stopped the shortened move first: rescale to the whole move
		Out.Fraction = static_cast<float>(Out.Fraction * BrushHit.Fraction);
	}
}

void FQLTraceProvider::TraceEngine(QMove::TraceResult& Out, const QMove::Vec3& Start, const QMove::Vec3& End,
	const QMove::Vec3& Mins, const QMove::Vec3& Maxs)
{
	Out = QMove::TraceResult();
	Out.EndPos = End;

	const QMove::Vec3 Center = (Mins + Maxs) * 0.5f;
	const FCollisionShape Shape = FCollisionShape::MakeBox(QL::ToUE((Maxs - Mins) * 0.5f));
	const FVector From = QL::ToUE(Start + Center);
	const FVector To = QL::ToUE(End + Center);

	FCollisionQueryParams Params(SCENE_QUERY_STAT(QLPlayerMove), false, Mover);
	Params.bFindInitialOverlaps = true;
	AddIgnored(Params);

	// zero-length trace = position test
	if (From.Equals(To, 1.e-6))
	{
		if (World->OverlapBlockingTestByChannel(From, FQuat::Identity, QL::PlayerMoveChannel, Shape, Params))
		{
			Out.bStartSolid = true;
			Out.bAllSolid = true;
			Out.Fraction = 0.f;
			Out.EndPos = Start;
		}
		return;
	}

	FVector Delta = To - From;
	const double Length = Delta.Size();
	const FVector Dir = Delta / Length;
	const double Epsilon = QMove::SurfaceEpsilon * QL::UnitScale;
	// a push out of the world (see below) moves the whole trace; the result is reported from the pushed start
	FVector Push = FVector::ZeroVector;

	for (int32 Attempt = 0; Attempt < 4; ++Attempt)
	{
		FHitResult Hit;
		if (!World->SweepSingleByChannel(Hit, From + Push, To + Push, FQuat::Identity, QL::PlayerMoveChannel, Shape, Params))
		{
			Out.EndPos = End + QL::ToQuake(Push);
			return;
		}

		if (Hit.bStartPenetrating)
		{
			UPrimitiveComponent* Inside = Hit.GetComponent();
			const bool bPlayer = Inside && Cast<AQLPawn>(Inside->GetOwner());
			const double DepthLimit = 4.0 * QL::UnitScale;
			if (!bPlayer && Push.Size() < DepthLimit && Hit.PenetrationDepth > 0.f && Hit.PenetrationDepth < DepthLimit && !Hit.Normal.IsNearlyZero())
			{
				// a hair inside the world (rounding at a surface): step out along the separating direction and
				// sweep again. Ignoring the touched part instead would let the box slide into every other wall of
				// that part (a Quake map part holds hundreds of brushes) and end stuck inside one.
				Push += Hit.Normal.GetSafeNormal() * (Hit.PenetrationDepth + Epsilon);
				continue;
			}
			// Quake semantics for players: one we start inside does not stop us from moving out of it.
			// If the end is still inside it (or it is the world), the whole move is in solid.
			Out.bStartSolid = true;
			if (!bPlayer || !Inside || Inside->OverlapComponent(To + Push, FQuat::Identity, Shape))
			{
				Out.bAllSolid = true;
				Out.Fraction = 0.f;
				Out.EndPos = Start;
				return;
			}
			Params.AddIgnoredComponent(Inside);
			continue;
		}

		// stop 0.125 u in front of the surface (measured along its normal), like Quake
		const FVector Normal = PickNormal(Hit, Dir);
		const double Moved = Hit.Time * Length;
		const double Approach = -FVector::DotProduct(Dir, Normal);
		double Back = FMath::Min(Approach > 1.e-3 ? Epsilon / Approach : Moved, Moved);

		// never end inside anything: if the stop point still touches a wall (a normal that does not match the
		// real face, edges of thin shapes), back off further along the move
		for (int32 Step = 0; Step < 4 && Back < Moved; ++Step)
		{
			const FVector Stop = From + Push + Dir * (Moved - Back);
			if (!World->OverlapBlockingTestByChannel(Stop, FQuat::Identity, QL::PlayerMoveChannel, Shape, Params))
			{
				break;
			}
			Back = FMath::Min(Back + Epsilon * 2.0, Moved);
		}

		Out.Fraction = static_cast<float>(FMath::Clamp((Moved - Back) / Length, 0.0, 1.0));
		if (Out.Fraction >= 1.f)
		{
			Out.Fraction = 0.99999f;
		}
		Out.EndPos = Start + (End - Start) * Out.Fraction + QL::ToQuake(Push);
		Out.Normal = QL::ToQuakeDir(Normal);
		Out.Entity = EntityFor(Hit.GetActor());
		Out.SurfaceFlags = SurfaceFlagsFor(Hit.GetComponent());
		return;
	}

	// still starting inside something after several attempts
	Out.bAllSolid = true;
	Out.Fraction = 0.f;
	Out.EndPos = Start;
}

uint32_t FQLTraceProvider::PointContents(const QMove::Vec3& Point)
{
	if (!World)
	{
		return 0;
	}
	const FVector WorldPoint = QL::ToUE(Point);
	uint32 Result = 0;
	if (const UQLWorldSubsystem* Volumes = World->GetSubsystem<UQLWorldSubsystem>())
	{
		Result |= Volumes->ContentsAt(WorldPoint);
	}

	if (const UQLWorldSubsystem* Subsystem = World->GetSubsystem<UQLWorldSubsystem>())
	{
		if (const FQLBrushCollision* Brushes = Subsystem->GetBrushCollision())
		{
			Result |= Brushes->PointContents(FVector(Point.X, Point.Y, Point.Z)) & (QMove::Contents::Solid | QMove::Contents::PlayerClip);
		}
		if (const FQLMovers* Movers = Subsystem->GetMovers(); Movers && !bWorldOnly)
		{
			Result |= Movers->PointContents(FVector(Point.X, Point.Y, Point.Z), MoverTime) & (QMove::Contents::Solid | QMove::Contents::PlayerClip);
		}
	}
	FCollisionQueryParams Params(SCENE_QUERY_STAT(QLPointContents), false, Mover);
	AddIgnored(Params);
	if (World->OverlapBlockingTestByChannel(WorldPoint, FQuat::Identity, QL::PlayerMoveChannel,
		FCollisionShape::MakeBox(FVector(0.25 * QL::UnitScale)), Params))
	{
		Result |= QMove::Contents::Solid;
	}
	return Result;
}
