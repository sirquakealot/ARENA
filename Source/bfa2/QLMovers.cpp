#include "QLMovers.h"

#include "QLBrushCollision.h"
#include "QLBspMap.h"

using QLMover::EPhase;
using QLMover::EType;

namespace
{
	bool Binary(EType Type) { return Type == EType::Door || Type == EType::Plat || Type == EType::Button; }

	const TCHAR* StartSound(EType Type)
	{
		switch (Type)
		{
		case EType::Door: return TEXT("sound/movers/doors/dr1_strt.wav");
		case EType::Plat: return TEXT("sound/movers/plats/pt1_strt.wav");
		case EType::Button: return TEXT("sound/movers/switches/butn2.wav");
		default: return nullptr;
		}
	}

	const TCHAR* EndSound(EType Type)
	{
		switch (Type)
		{
		case EType::Door: return TEXT("sound/movers/doors/dr1_end.wav");
		case EType::Plat: return TEXT("sound/movers/plats/pt1_end.wav");
		default: return nullptr;
		}
	}
}

double FQLMovers::FracAt(const FMover& M, double Time) const
{
	// before its start time a mover holds where it starts from
	const double Moved = FMath::Max(Time - M.StartTime, 0.0) / FMath::Max(M.Duration, 0.001);
	switch (M.State)
	{
	case EPhase::Pos1: return 0.0;
	case EPhase::Pos2: return 1.0;
	case EPhase::ToPos2: return FMath::Clamp(M.StartFrac + Moved, 0.0, 1.0);
	case EPhase::ToPos1: return FMath::Clamp(M.StartFrac - Moved, 0.0, 1.0);
	}
	return 0.0;
}

FVector FQLMovers::OffsetAt(int32 Index, double Time) const
{
	const FMover& M = Movers[Index];
	switch (M.Type)
	{
	case EType::Bobbing:
		return M.Axis * FMath::Sin(UE_DOUBLE_TWO_PI * (Time / FMath::Max(M.Period, 0.001) + M.Phase));
	case EType::Rotating:
	case EType::Pendulum:
		return FVector::ZeroVector;
	case EType::Train:
	{
		if (M.Stops.Num() == 0)
		{
			return FVector::ZeroVector;
		}
		double T = FMath::Max(Time, 0.0);
		if (M.bLoop && M.Period > 0.0)
		{
			T = FMath::Fmod(T, M.Period);
		}
		for (int32 S = 0; S < M.Stops.Num(); ++S)
		{
			const FMover::FStop& Stop = M.Stops[S];
			if (T < Stop.Wait)
			{
				return Stop.Offset;
			}
			T -= Stop.Wait;
			const bool bLast = S + 1 >= M.Stops.Num();
			if (bLast && !M.bLoop)
			{
				return Stop.Offset;
			}
			if (T < Stop.Move)
			{
				return FMath::Lerp(Stop.Offset, M.Stops[bLast ? 0 : S + 1].Offset, T / FMath::Max(Stop.Move, 0.001));
			}
			T -= Stop.Move;
		}
		return M.bLoop ? M.Stops[0].Offset : M.Stops.Last().Offset;
	}
	default:
		return FMath::Lerp(M.Pos1, M.Pos2, FracAt(M, Time));
	}
}

void FQLMovers::UpdatePositions(double Time)
{
	if (SoundPhase.Num() != Movers.Num())
	{
		SoundPhase.Init(EPhase::Pos1, Movers.Num());
		for (int32 I = 0; I < Movers.Num(); ++I)
		{
			SoundPhase[I] = Movers[I].State == EPhase::Pos2 || Movers[I].State == EPhase::ToPos1 ? EPhase::Pos2 : EPhase::Pos1;
		}
	}
	for (int32 I = 0; I < Movers.Num(); ++I)
	{
		FMover& M = Movers[I];
		switch (M.Type)
		{
		case EType::Bobbing:
			M.Offset = OffsetAt(I, Time);
			break;
		case EType::Rotating:
			M.Rotation = FRotator(FMath::Fmod(M.Axis.X * Time, 360.0), FMath::Fmod(M.Axis.Y * Time, 360.0), FMath::Fmod(M.Axis.Z * Time, 360.0));
			break;
		case EType::Pendulum:
			M.Rotation = M.BaseRotation;
			M.Rotation.Roll += M.Axis.Z * FMath::Sin(UE_DOUBLE_TWO_PI * (Time / FMath::Max(M.Period, 0.001) + M.Phase));
			break;
		case EType::Train:
			M.Offset = OffsetAt(I, Time);
			break;
		default:
		{
			const double Frac = FracAt(M, Time);
			M.Frac = Frac;
			M.Offset = FMath::Lerp(M.Pos1, M.Pos2, Frac);
			// sounds: a start when it leaves an end, a stop when it arrives (on every machine from the same state)
			const bool bMoving = (M.State == EPhase::ToPos2 && Frac < 1.0) || (M.State == EPhase::ToPos1 && Frac > 0.0);
			const EPhase Heard = bMoving ? M.State : (Frac >= 1.0 ? EPhase::Pos2 : EPhase::Pos1);
			if (Heard != SoundPhase[I])
			{
				const bool bStart = Heard == EPhase::ToPos2 || Heard == EPhase::ToPos1;
				const bool bArrive = (Heard == EPhase::Pos1 || Heard == EPhase::Pos2) && (SoundPhase[I] == EPhase::ToPos2 || SoundPhase[I] == EPhase::ToPos1);
				const TCHAR* Sound = bStart ? StartSound(M.Type) : bArrive ? EndSound(M.Type) : nullptr;
				if (Sound)
				{
					Sounds.Add({ M.Bounds.GetCenter() + M.Offset, Sound });
				}
				SoundPhase[I] = Heard;
			}
			break;
		}
		}
	}
}

void FQLMovers::Start(int32 Index, EPhase Phase, double Time)
{
	// a start lies a little ahead (StartDelay): no player's movement has run that time yet (it would be inside the mover
	// afterwards), and the clients hear of it before their prediction gets there
	FMover& M = Movers[Index];
	M.StartFrac = FracAt(M, Time + StartDelay);
	M.State = Phase;
	M.StartTime = Time + StartDelay;
}

void FQLMovers::UseOne(int32 Index, double Time, int32 Activator)
{
	FMover& M = Movers[Index];
	switch (M.State)
	{
	case EPhase::Pos1:
		Start(Index, EPhase::ToPos2, Time);
		if (!M.Target.IsEmpty() && M.Type != EType::Plat)
		{
			Fire(M.Target, Time, 1, Activator);
		}
		break;
	case EPhase::Pos2:
		M.StartTime = Time; // open again: the wait starts over
		break;
	case EPhase::ToPos1:
		Start(Index, EPhase::ToPos2, Time); // closing: back open
		break;
	case EPhase::ToPos2:
		break;
	}
}

void FQLMovers::Use(int32 Index, double Time, int32 Activator)
{
	const int32 Team = Movers[Index].Team;
	if (Team < 0)
	{
		UseOne(Index, Time, Activator);
		return;
	}
	for (int32 I = 0; I < Movers.Num(); ++I)
	{
		if (Movers[I].Team == Team)
		{
			UseOne(I, Time, Activator);
		}
	}
}

void FQLMovers::Damage(const FVector& Point, double Radius, double Amount)
{
	for (int32 I = 0; I < Movers.Num(); ++I)
	{
		FMover& M = Movers[I];
		if (M.Health <= 0.0 || M.Type != EType::Door)
		{
			continue;
		}
		// Quake: the splash falls off with the distance to the door's box; a bullet must hit it (2 u)
		const double Dist = FMath::Sqrt(M.Bounds.ShiftBy(M.Offset).ComputeSquaredDistanceToPoint(Point));
		const double Taken = Radius > 0.0 ? (Dist < Radius ? Amount * (1.0 - Dist / Radius) : 0.0) : (Dist < 2.0 ? Amount : 0.0);
		if (Taken <= 0.0)
		{
			continue;
		}
		M.Damage += Taken;
		if (M.Damage >= M.Health)
		{
			M.Damage = 0.0; // back to full health, like Quake
			ShotDoors.AddUnique(I);
		}
	}
}

void FQLMovers::Fire(const FString& TargetName, double Time, int32 Depth, int32 Activator)
{
	if (TargetName.IsEmpty() || Depth > 8)
	{
		return;
	}
	for (int32 I = 0; I < Movers.Num(); ++I)
	{
		if (Binary(Movers[I].Type) && Movers[I].TargetName == TargetName)
		{
			Use(I, Time, Activator);
		}
	}
	if (Activator >= 0 && PlayerActions.Contains(TargetName))
	{
		FiredActions.Add({ Activator, TargetName });
	}
	if (const TArray<int32>* Speakers = SpeakerTargets.Find(TargetName))
	{
		for (const int32 Speaker : *Speakers)
		{
			FiredSpeakers.Add({ Speaker, Activator });
		}
	}
	for (FTimer& Timer : Timers)
	{
		if (Timer.TargetName == TargetName)
		{
			Timer.bOn = !Timer.bOn; // firing a func_timer switches it on or off
			Timer.NextTime = Time;
		}
	}
	if (const FDelay* Delay = Delays.Find(TargetName))
	{
		const double After = FMath::Max(Delay->Wait + FMath::FRandRange(-1.0, 1.0) * Delay->Random, 0.0);
		for (const FString& Next : Delay->Targets)
		{
			if (PendingFires.Num() < 1024) // a map whose delays keep multiplying
			{
				PendingFires.Add({ Time + After, Next, Activator });
			}
		}
	}
	if (const TArray<FString>* Passed = Relays.Find(TargetName))
	{
		for (const FString& Next : *Passed)
		{
			if (RandomRelays.Contains(TargetName + TEXT("\n") + Next))
			{
				FireOne(Next, Time, Depth + 1, Activator);
			}
			else
			{
				Fire(Next, Time, Depth + 1, Activator);
			}
		}
	}
}

void FQLMovers::FireOne(const FString& TargetName, double Time, int32 Depth, int32 Activator)
{
	if (TargetName.IsEmpty() || Depth > 8)
	{
		return;
	}
	// the candidates: every entity with this name on its own (relays and delays as one entry per target)
	TArray<int32> MoverChoices;
	for (int32 I = 0; I < Movers.Num(); ++I)
	{
		if (Binary(Movers[I].Type) && Movers[I].TargetName == TargetName)
		{
			MoverChoices.Add(I);
		}
	}
	const TArray<int32>* Speakers = SpeakerTargets.Find(TargetName);
	const TArray<FString>* Passed = Relays.Find(TargetName);
	const int32 NumSpeakers = Speakers ? Speakers->Num() : 0;
	const int32 NumPassed = Passed ? Passed->Num() : 0;
	const int32 NumRest = (Delays.Contains(TargetName) || PlayerActions.Contains(TargetName)) ? 1 : 0;
	const int32 Total = MoverChoices.Num() + NumSpeakers + NumPassed + NumRest;
	if (Total == 0)
	{
		Fire(TargetName, Time, Depth, Activator); // timers and the like
		return;
	}
	int32 Pick = FMath::RandRange(0, Total - 1);
	if (Pick < MoverChoices.Num())
	{
		Use(MoverChoices[Pick], Time, Activator);
		return;
	}
	Pick -= MoverChoices.Num();
	if (Pick < NumSpeakers)
	{
		FiredSpeakers.Add({ (*Speakers)[Pick], Activator });
		return;
	}
	Pick -= NumSpeakers;
	if (Pick < NumPassed)
	{
		const FString Next = (*Passed)[Pick];
		if (RandomRelays.Contains(TargetName + TEXT("\n") + Next))
		{
			FireOne(Next, Time, Depth + 1, Activator);
		}
		else
		{
			Fire(Next, Time, Depth + 1, Activator);
		}
		return;
	}
	if (Activator >= 0 && PlayerActions.Contains(TargetName))
	{
		FiredActions.Add({ Activator, TargetName });
	}
	if (const FDelay* Delay = Delays.Find(TargetName))
	{
		const double After = FMath::Max(Delay->Wait + FMath::FRandRange(-1.0, 1.0) * Delay->Random, 0.0);
		for (const FString& Next : Delay->Targets)
		{
			if (PendingFires.Num() < 1024) // a map whose delays keep multiplying
			{
				PendingFires.Add({ Time + After, Next, Activator });
			}
		}
	}
}

bool FQLMovers::Blocked(const FMover& M, double Time, const TArray<FPlayerBox>& Players, int32 Entity) const
{
	if (!M.Collision.IsValid())
	{
		return false;
	}
	for (const FPlayerBox& P : Players)
	{
		// where the player's own movement sees the mover (its commands run at their own time, which can be a little
		// off the server's): a rider is never inside it there, so only someone really in the way stops it
		const FVector Offset = FMath::Lerp(M.Pos1, M.Pos2, FracAt(M, P.MoverTime < 0.0 ? Time : P.MoverTime));
		if (P.GroundEntity == Entity || !M.Bounds.ShiftBy(Offset).Intersect(FBox(P.Min, P.Max)))
		{
			continue; // riders are carried
		}
		const FVector Center = (P.Min + P.Max) * 0.5;
		FQLBrushHit Hit;
		M.Collision->Trace(Hit, Center - Offset, Center - Offset, P.Min - Center, P.Max - Center, QMove::Contents::Solid | QMove::Contents::PlayerClip);
		if (Hit.bStartSolid)
		{
			return true;
		}
	}
	return false;
}

bool FQLMovers::ServerTick(double Time, const TArray<FPlayerBox>& Players)
{
	// how far the players' own mover clocks run ahead of the server (commands arrive in bursts), plus 0.1 s for the
	// news to reach the clients
	double Lead = 0.0;
	for (const FPlayerBox& P : Players)
	{
		Lead = FMath::Max(Lead, P.MoverTime < 0.0 ? 0.0 : P.MoverTime - Time);
	}
	StartDelay = FMath::Min(Lead, 0.25) + 0.1;

	TArray<EPhase> Before;
	TArray<double> BeforeTime;
	for (const FMover& M : Movers)
	{
		Before.Add(M.State);
		BeforeTime.Add(M.StartTime);
	}

	// trigger_always: once at the start
	if (!bStarted)
	{
		bStarted = true;
		for (const FString& Start : StartTargets)
		{
			Fire(Start, Time);
		}
	}
	// func_timer and target_delay
	for (FTimer& Timer : Timers)
	{
		if (Timer.bOn && Time >= Timer.NextTime)
		{
			Timer.NextTime = Time + FMath::Max(Timer.Wait + FMath::FRandRange(-1.0, 1.0) * Timer.Random, 0.05);
			Fire(Timer.Target, Time);
		}
	}
	// the due ones first: what they fire again (a delay that fires itself) waits for the next tick
	TArray<FPendingFire> Due;
	for (int32 I = 0; I < PendingFires.Num();)
	{
		if (Time >= PendingFires[I].Time)
		{
			Due.Add(PendingFires[I]);
			PendingFires.RemoveAtSwap(I);
			continue;
		}
		++I;
	}
	for (const FPendingFire& Fired : Due)
	{
		Fire(Fired.Target, Time, 1, Fired.Activator);
	}

	// doors that were shot open
	for (const int32 Door : ShotDoors)
	{
		Use(Door, Time);
	}
	ShotDoors.Reset();

	// triggers and buttons touched by players
	for (FTrigger& T : Triggers)
	{
		bool bTouched = false;
		int32 Activator = -1;
		for (const FPlayerBox& P : Players)
		{
			if (P.bTouchesTriggers && T.Box.Intersect(FBox(P.Min, P.Max)))
			{
				bTouched = true;
				Activator = P.Player;
				break;
			}
		}
		if (!bTouched)
		{
			continue;
		}
		if (T.Door >= 0)
		{
			const EPhase State = Movers[T.Door].State;
			if (State == EPhase::Pos1 || State == EPhase::ToPos1 || (State == EPhase::Pos2 && Movers[T.Door].Wait >= 0.0))
			{
				Use(T.Door, Time); // opens, or stays open while someone stands in the doorway
			}
		}
		else if (T.Plat >= 0)
		{
			if (Movers[T.Plat].State == EPhase::Pos1)
			{
				UseOne(T.Plat, Time);
			}
		}
		else if (Time >= T.NextTime)
		{
			Fire(T.Target, Time, 0, Activator);
			T.NextTime = T.Wait < 0.0 ? TNumericLimits<double>::Max() : Time + T.Wait;
		}
	}
	for (int32 I = 0; I < Movers.Num(); ++I)
	{
		FMover& M = Movers[I];
		const int32 Entity = QLMover::EntityBase + I;
		if (M.Type == EType::Button && M.State == EPhase::Pos1 && M.TargetName.IsEmpty())
		{
			const FBox Touch = M.Bounds.ShiftBy(M.Offset).ExpandBy(2.0);
			for (const FPlayerBox& P : Players)
			{
				if (P.bTouchesTriggers && Touch.Intersect(FBox(P.Min, P.Max)))
				{
					UseOne(I, Time, P.Player);
					break;
				}
			}
		}
		if (M.Type == EType::Plat && M.State == EPhase::Pos2)
		{
			for (const FPlayerBox& P : Players)
			{
				if (P.GroundEntity == Entity)
				{
					M.StartTime = Time; // stays up while someone rides it
					break;
				}
			}
		}
	}

	// moves: arrive, wait, go back; a mover running into a player (not one riding it) turns around
	for (int32 I = 0; I < Movers.Num(); ++I)
	{
		FMover& M = Movers[I];
		if (!Binary(M.Type))
		{
			continue;
		}
		const int32 Entity = QLMover::EntityBase + I;
		if (M.State == EPhase::ToPos2 || M.State == EPhase::ToPos1)
		{
			const double Frac = FracAt(M, Time);
			if (!M.bCrusher && M.Type != EType::Button && Blocked(M, Time, Players, Entity))
			{
				// stays where it was and goes back (its team with it)
				const EPhase Back = M.State == EPhase::ToPos2 ? EPhase::ToPos1 : EPhase::ToPos2;
				for (int32 J = 0; J < Movers.Num(); ++J)
				{
					if (J == I || (M.Team >= 0 && Movers[J].Team == M.Team))
					{
						Movers[J].StartFrac = Movers[J].Frac;
						Movers[J].State = Back;
						Movers[J].StartTime = Time;
					}
				}
				continue;
			}
			if (M.State == EPhase::ToPos2 && Frac >= 1.0)
			{
				M.State = EPhase::Pos2;
				M.StartTime = Time;
			}
			else if (M.State == EPhase::ToPos1 && Frac <= 0.0)
			{
				M.State = EPhase::Pos1;
				M.StartTime = Time;
			}
		}
		else if (M.State == EPhase::Pos2 && M.Wait >= 0.0 && Time - M.StartTime >= M.Wait)
		{
			Start(I, EPhase::ToPos1, Time);
		}
	}

	bool bChanged = false;
	for (int32 I = 0; I < Movers.Num(); ++I)
	{
		// a longer wait at an end needs no update: the clients don't time it
		bChanged |= Movers[I].State != Before[I] || (Movers[I].State != EPhase::Pos2 && Movers[I].StartTime != BeforeTime[I]);
	}
	return bChanged;
}

void FQLMovers::TraceAt(FQLBrushHit& InOut, int32& InOutEntity, int32 Index, const FVector& Offset, const FVector& Start, const FVector& End, const FVector& Mins,
	const FVector& Maxs, uint32 Mask) const
{
	const FMover& M = Movers[Index];
	if (!M.Collision.IsValid())
	{
		return;
	}
	FBox Swept(ForceInit);
	Swept += Start + Mins;
	Swept += Start + Maxs;
	Swept += End + Mins;
	Swept += End + Maxs;
	if (!M.Bounds.ShiftBy(Offset).Intersect(Swept.ExpandBy(1.0)))
	{
		return;
	}
	FQLBrushHit Hit;
	M.Collision->Trace(Hit, Start - Offset, End - Offset, Mins, Maxs, Mask);
	if (Hit.bAllSolid || Hit.Fraction < InOut.Fraction)
	{
		const bool bStartSolid = InOut.bStartSolid;
		InOut = Hit;
		InOut.bStartSolid |= bStartSolid;
		InOutEntity = QLMover::EntityBase + Index;
	}
	else if (Hit.bStartSolid)
	{
		InOut.bStartSolid = true;
	}
}

void FQLMovers::Trace(FQLBrushHit& InOut, int32& InOutEntity, const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs, uint32 Mask,
	double Time) const
{
	for (int32 I = 0; I < Movers.Num(); ++I)
	{
		if (Movers[I].Collision.IsValid())
		{
			TraceAt(InOut, InOutEntity, I, Time < 0.0 ? Movers[I].Offset : OffsetAt(I, Time), Start, End, Mins, Maxs, Mask);
		}
	}
}

void FQLMovers::TraceNavigation(FQLBrushHit& InOut, const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs, uint32 Mask) const
{
	int32 Entity = 0;
	for (int32 I = 0; I < Movers.Num(); ++I)
	{
		if (Movers[I].Type == EType::Plat)
		{
			TraceAt(InOut, Entity, I, Movers[I].Pos1, Start, End, Mins, Maxs, Mask);
		}
	}
}

uint32 FQLMovers::PointContents(const FVector& Point, double Time) const
{
	uint32 Result = 0;
	for (int32 I = 0; I < Movers.Num(); ++I)
	{
		const FMover& M = Movers[I];
		if (!M.Collision.IsValid())
		{
			continue;
		}
		const FVector Offset = Time < 0.0 ? M.Offset : OffsetAt(I, Time);
		if (M.Bounds.ShiftBy(Offset).IsInsideOrOn(Point))
		{
			Result |= M.Collision->PointContents(Point - Offset);
		}
	}
	return Result;
}

bool FQLMovers::OffsetOf(int32 Entity, double Time, FVector& OutOffset) const
{
	const int32 Index = Entity - QLMover::EntityBase;
	if (!Movers.IsValidIndex(Index))
	{
		return false;
	}
	OutOffset = Time < 0.0 ? Movers[Index].Offset : OffsetAt(Index, Time);
	return true;
}

void FQLMovers::WriteStates(TArray<FQLMoverStateRep>& Out) const
{
	Out.Reset();
	for (const FMover& M : Movers)
	{
		if (Binary(M.Type))
		{
			FQLMoverStateRep& Rep = Out.AddDefaulted_GetRef();
			Rep.Phase = static_cast<uint8>(M.State);
			Rep.StartFrac = static_cast<float>(M.StartFrac);
			Rep.StartTime = M.StartTime;
		}
	}
}

void FQLMovers::ReadStates(const TArray<FQLMoverStateRep>& In)
{
	int32 Next = 0;
	for (FMover& M : Movers)
	{
		if (Binary(M.Type) && In.IsValidIndex(Next))
		{
			const FQLMoverStateRep& Rep = In[Next++];
			M.State = static_cast<EPhase>(FMath::Min<uint8>(Rep.Phase, 3));
			M.StartFrac = Rep.StartFrac;
			M.StartTime = Rep.StartTime;
		}
	}
}
