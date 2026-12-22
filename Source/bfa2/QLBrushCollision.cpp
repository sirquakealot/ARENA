#include "QLBrushCollision.h"

void FQLBrushCollision::AddBrush(const TArray<FQLBrushPlane>& InPlanes, const FBox& Bounds, uint32 Contents)
{
	FBrush& Brush = Brushes.AddDefaulted_GetRef();
	Brush.FirstPlane = Planes.Num();
	Brush.NumPlanes = InPlanes.Num();
	Brush.Bounds = Bounds;
	Brush.Contents = Contents;
	Planes.Append(InPlanes);
}

void FQLBrushCollision::AddBoxBrush(const FBox& Box, uint32 Contents, uint32 SurfaceFlags)
{
	// the axial sides in the order Quake brushes list them (-x, +x, -y, +y, -z, +z)
	TArray<FQLBrushPlane> Sides = {
		{ FVector(-1.0, 0.0, 0.0), -Box.Min.X, SurfaceFlags }, { FVector(1.0, 0.0, 0.0), Box.Max.X, SurfaceFlags },
		{ FVector(0.0, -1.0, 0.0), -Box.Min.Y, SurfaceFlags }, { FVector(0.0, 1.0, 0.0), Box.Max.Y, SurfaceFlags },
		{ FVector(0.0, 0.0, -1.0), -Box.Min.Z, SurfaceFlags }, { FVector(0.0, 0.0, 1.0), Box.Max.Z, SurfaceFlags },
	};
	AddBrush(Sides, Box, Contents);
}

bool FQLHeightField::HeightAt(double X, double Y, double& OutZ) const
{
	if (!IsValid())
	{
		return false;
	}
	const double FX = (X - Origin.X) / Spacing;
	const double FY = (Y - Origin.Y) / Spacing;
	if (FX < 0.0 || FY < 0.0 || FX > NumX - 1 || FY > NumY - 1)
	{
		return false;
	}
	const int32 CX = FMath::Min(FMath::FloorToInt32(FX), NumX - 2);
	const int32 CY = FMath::Min(FMath::FloorToInt32(FY), NumY - 2);
	const double U = FX - CX;
	const double V = FY - CY;
	const double H00 = H(CX, CY), H10 = H(CX + 1, CY), H11 = H(CX + 1, CY + 1), H01 = H(CX, CY + 1);
	// triangle A (P00, P10, P11) where U >= V, triangle B (P00, P11, P01) where V > U
	OutZ = U >= V ? H00 + U * (H10 - H00) + V * (H11 - H10) : H00 + V * (H01 - H00) + U * (H11 - H01);
	return true;
}

void FQLBrushCollision::SetHeightField(FQLHeightField&& Field)
{
	Terrain = MoveTemp(Field);
	TerrainCellMax.Reset();
	PrismCache.Reset();
	if (!Terrain.IsValid())
	{
		return;
	}
	const int32 CellsX = Terrain.NumX - 1;
	const int32 CellsY = Terrain.NumY - 1;
	TerrainCellMax.SetNumUninitialized(CellsX * CellsY);
	for (int32 Y = 0; Y < CellsY; ++Y)
	{
		for (int32 X = 0; X < CellsX; ++X)
		{
			TerrainCellMax[Y * CellsX + X] = FMath::Max(FMath::Max(Terrain.H(X, Y), Terrain.H(X + 1, Y)), FMath::Max(Terrain.H(X, Y + 1), Terrain.H(X + 1, Y + 1)));
		}
	}
	PrismCache.SetNum(PrismCacheSize);
}

const FQLBrushCollision::FPrism& FQLBrushCollision::GetPrism(int32 CellX, int32 CellY, int32 Half) const
{
	const int32 CellsX = Terrain.NumX - 1;
	const int64 Triangle = (static_cast<int64>(CellY) * CellsX + CellX) * 2 + Half;
	FPrism& Prism = PrismCache[static_cast<int32>(Triangle & (PrismCacheSize - 1))];
	if (Prism.Triangle == Triangle)
	{
		return Prism;
	}
	Prism.Triangle = Triangle;
	Prism.NumPlanes = 0;
	const double S = Terrain.Spacing;
	const double X0 = Terrain.Origin.X + CellX * S;
	const double Y0 = Terrain.Origin.Y + CellY * S;
	const FVector P00(X0, Y0, Terrain.H(CellX, CellY));
	const FVector P10(X0 + S, Y0, Terrain.H(CellX + 1, CellY));
	const FVector P11(X0 + S, Y0 + S, Terrain.H(CellX + 1, CellY + 1));
	const FVector P01(X0, Y0 + S, Terrain.H(CellX, CellY + 1));
	const FVector A = P00;
	const FVector B = Half == 0 ? P10 : P11;
	const FVector C = Half == 0 ? P11 : P01;
	const FVector Corners[6] = { A, B, C, FVector(A.X, A.Y, Terrain.Bottom), FVector(B.X, B.Y, Terrain.Bottom), FVector(C.X, C.Y, Terrain.Bottom) };
	Prism.Bounds = FBox(ForceInit);
	for (const FVector& Corner : Corners)
	{
		Prism.Bounds += Corner;
	}
	// supporting planes only (every corner on or behind), so extra bevels never cut into the prism
	auto Add = [&](FVector Normal)
	{
		if (Prism.NumPlanes >= MaxPrismPlanes || !Normal.Normalize())
		{
			return;
		}
		for (int32 I = 0; I < Prism.NumPlanes; ++I)
		{
			if (FVector::DotProduct(Prism.Planes[I].Normal, Normal) > 0.9999)
			{
				return;
			}
		}
		double Dist = -DBL_MAX;
		for (const FVector& Corner : Corners)
		{
			Dist = FMath::Max(Dist, FVector::DotProduct(Corner, Normal));
		}
		Prism.Planes[Prism.NumPlanes++] = { Normal, Dist, Terrain.SurfaceFlags };
	};
	// the surface first, so it wins when the box comes straight at it
	FVector Up = FVector::CrossProduct(B - A, C - A);
	if (Up.Z < 0.0)
	{
		Up = -Up;
	}
	Add(Up);
	Add(FVector(0.0, 0.0, -1.0));
	const FVector Edges[3][3] = { { A, B, C }, { B, C, A }, { C, A, B } };
	for (const auto& Edge : Edges)
	{
		// vertical side through the edge, facing away from the third corner
		FVector Side = FVector::CrossProduct(Edge[1] - Edge[0], FVector::ZAxisVector);
		if (FVector::DotProduct(Side, Edge[2] - Edge[0]) > 0.0)
		{
			Side = -Side;
		}
		Add(Side);
	}
	// bevels so a box corner cannot catch on the expanded planes near edges (like the facets)
	const FVector Axes[3] = { FVector::XAxisVector, FVector::YAxisVector, FVector::ZAxisVector };
	for (const FVector& Axis : Axes)
	{
		Add(Axis);
		Add(-Axis);
	}
	for (const auto& Edge : Edges)
	{
		const FVector Dir = (Edge[1] - Edge[0]).GetSafeNormal();
		for (const FVector& Axis : Axes)
		{
			const FVector Bevel = FVector::CrossProduct(Dir, Axis);
			if (Bevel.SizeSquared() > 1.0e-4)
			{
				Add(Bevel);
				Add(-Bevel);
			}
		}
	}
	return Prism;
}

void FQLBrushCollision::TraceTerrain(FQLBrushHit& Out, const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs, bool bPoint) const
{
	const FQLHeightField& T = Terrain;
	const int32 CellsX = T.NumX - 1;
	const int32 CellsY = T.NumY - 1;
	FBox Swept(Start + Mins, Start + Maxs);
	Swept += End + Mins;
	Swept += End + Maxs;
	Swept = Swept.ExpandBy(1.0);
	if (Swept.Max.Z < T.Bottom)
	{
		return;
	}
	auto Range = [&](const FBox& Box, FIntPoint& Min, FIntPoint& Max)
	{
		Min.X = FMath::FloorToInt32((Box.Min.X - T.Origin.X) / T.Spacing);
		Min.Y = FMath::FloorToInt32((Box.Min.Y - T.Origin.Y) / T.Spacing);
		Max.X = FMath::FloorToInt32((Box.Max.X - T.Origin.X) / T.Spacing);
		Max.Y = FMath::FloorToInt32((Box.Max.Y - T.Origin.Y) / T.Spacing);
		if (Max.X < 0 || Max.Y < 0 || Min.X >= CellsX || Min.Y >= CellsY)
		{
			return false;
		}
		Min.X = FMath::Max(Min.X, 0);
		Min.Y = FMath::Max(Min.Y, 0);
		Max.X = FMath::Min(Max.X, CellsX - 1);
		Max.Y = FMath::Min(Max.Y, CellsY - 1);
		return true;
	};
	const FVector Delta = End - Start;
	// the lowest point of the box's bottom while the moving box is over square (X, Y) (+1 u margin); DBL_MAX if never
	auto LowestOver = [&](int32 X, int32 Y)
	{
		double T0 = 0.0, T1 = 1.0;
		for (int32 Axis = 0; Axis < 2; ++Axis)
		{
			const double Lo = (Axis == 0 ? T.Origin.X + X * T.Spacing : T.Origin.Y + Y * T.Spacing) - 1.0;
			const double Hi = Lo + T.Spacing + 2.0;
			const double S0 = Start[Axis] + Mins[Axis];
			const double S1 = Start[Axis] + Maxs[Axis];
			if (FMath::Abs(Delta[Axis]) < 1.0e-9)
			{
				if (S1 < Lo || S0 > Hi)
				{
					return DBL_MAX;
				}
				continue;
			}
			double A = (Lo - S1) / Delta[Axis];
			double B = (Hi - S0) / Delta[Axis];
			if (A > B)
			{
				Swap(A, B);
			}
			T0 = FMath::Max(T0, A);
			T1 = FMath::Min(T1, B);
			if (T0 > T1)
			{
				return DBL_MAX;
			}
		}
		return FMath::Min(Start.Z + T0 * Delta.Z, Start.Z + T1 * Delta.Z) + Mins.Z - 1.0;
	};
	auto TestCell = [&](int32 X, int32 Y)
	{
		// the box stays above the square's highest point
		if (LowestOver(X, Y) > TerrainCellMax[Y * CellsX + X])
		{
			return;
		}
		for (int32 Half = 0; Half < 2 && !Out.bAllSolid; ++Half)
		{
			const FPrism& Prism = GetPrism(X, Y, Half);
			if (Swept.Intersect(Prism.Bounds))
			{
				TraceConvex(Out, Prism.Planes, Prism.NumPlanes, -1, Start, End, Mins, Maxs, bPoint);
			}
		}
	};
	FIntPoint Min, Max;
	if (!Range(Swept, Min, Max))
	{
		return;
	}
	if (int64(Max.X - Min.X + 1) * (Max.Y - Min.Y + 1) <= 16)
	{
		for (int32 Y = Min.Y; Y <= Max.Y && !Out.bAllSolid; ++Y)
		{
			for (int32 X = Min.X; X <= Max.X; ++X)
			{
				TestCell(X, Y);
			}
		}
		return;
	}
	// long move or shot: walk along it half a square at a time, each square once
	const double Length = (End - Start).Size();
	const int32 Steps = FMath::CeilToInt32(Length / (T.Spacing * 0.5)) + 1;
	const double Margin = 2.0 * (T.Spacing + (Maxs - Mins).GetMax()) / FMath::Max(Length, 1.0);
	FIntPoint PrevMin(1, 1), PrevMax(0, 0); // empty
	for (int32 I = 0; I <= Steps && !Out.bAllSolid; ++I)
	{
		const double Alpha = static_cast<double>(I) / Steps;
		if (Out.Fraction < Alpha - Margin)
		{
			break; // everything further on lies behind the hit
		}
		const double Next = static_cast<double>(FMath::Min(I + 1, Steps)) / Steps;
		FBox Box(FMath::Lerp(Start, End, Alpha) + Mins, FMath::Lerp(Start, End, Alpha) + Maxs);
		Box += FMath::Lerp(Start, End, Next) + Mins;
		Box += FMath::Lerp(Start, End, Next) + Maxs;
		Box = Box.ExpandBy(1.0);
		FIntPoint StepMin, StepMax;
		if (!Range(Box, StepMin, StepMax))
		{
			continue;
		}
		for (int32 Y = StepMin.Y; Y <= StepMax.Y && !Out.bAllSolid; ++Y)
		{
			for (int32 X = StepMin.X; X <= StepMax.X; ++X)
			{
				if (X >= PrevMin.X && X <= PrevMax.X && Y >= PrevMin.Y && Y <= PrevMax.Y)
				{
					continue; // tested in the previous step
				}
				TestCell(X, Y);
			}
		}
		PrevMin = StepMin;
		PrevMax = StepMax;
	}
}

void FQLBrushCollision::AddFacet(const FVector& A, const FVector& B, const FVector& C, const FVector& FrontNormal, double Thickness, uint32 SurfaceFlags, uint32 Contents)
{
	FVector N = FVector::CrossProduct(B - A, C - A);
	if (N.SizeSquared() < 1.0e-8)
	{
		return;
	}
	N.Normalize();
	if (FVector::DotProduct(N, FrontNormal) < 0.0)
	{
		N = -N;
	}
	const FVector Back = -N * Thickness;
	const FVector Corners[6] = { A, B, C, A + Back, B + Back, C + Back };
	TArray<FQLBrushPlane> Sides;
	auto Add = [&](FVector Normal)
	{
		Normal.Normalize();
		for (const FQLBrushPlane& Existing : Sides)
		{
			if (FVector::DotProduct(Existing.Normal, Normal) > 0.9999)
			{
				return;
			}
		}
		// a supporting plane: every corner lies on or behind it
		double Dist = -DBL_MAX;
		for (const FVector& Corner : Corners)
		{
			Dist = FMath::Max(Dist, FVector::DotProduct(Corner, Normal));
		}
		Sides.Add({ Normal, Dist, SurfaceFlags });
	};
	// the surface itself first, so it wins when the box comes straight at it
	Add(N);
	Add(-N);
	const FVector Edges[3][3] = { { A, B, C }, { B, C, A }, { C, A, B } };
	for (const auto& Edge : Edges)
	{
		FVector Out = FVector::CrossProduct(Edge[1] - Edge[0], N);
		if (FVector::DotProduct(Out, Edge[2] - Edge[0]) > 0.0)
		{
			Out = -Out;
		}
		if (Out.SizeSquared() > 1.0e-10)
		{
			Add(Out);
		}
	}
	// bevels so a box corner cannot catch on the expanded planes near edges
	const FVector Axes[3] = { FVector::XAxisVector, FVector::YAxisVector, FVector::ZAxisVector };
	for (const FVector& Axis : Axes)
	{
		Add(Axis);
		Add(-Axis);
	}
	for (const auto& Edge : Edges)
	{
		const FVector Dir = (Edge[1] - Edge[0]).GetSafeNormal();
		for (const FVector& Axis : Axes)
		{
			const FVector Bevel = FVector::CrossProduct(Dir, Axis);
			if (Bevel.SizeSquared() > 1.0e-4)
			{
				Add(Bevel);
				Add(-Bevel);
			}
		}
	}
	FBox Bounds(ForceInit);
	for (const FVector& Corner : Corners)
	{
		Bounds += Corner;
	}
	AddBrush(Sides, Bounds, Contents);
	Brushes.Last().BackPlane = Brushes.Last().FirstPlane + 1; // Sides[1] is -N (added second, never merged with N)
}

void FQLBrushCollision::CellsFor(const FBox& Box, FIntVector& OutMin, FIntVector& OutMax) const
{
	auto Cell = [&](const FVector& P, int32 Axis)
	{
		return FMath::Clamp(FMath::FloorToInt32((P[Axis] - GridOrigin[Axis]) / CellSize[Axis]), 0, GridSize[Axis] - 1);
	};
	OutMin = FIntVector(Cell(Box.Min, 0), Cell(Box.Min, 1), Cell(Box.Min, 2));
	OutMax = FIntVector(Cell(Box.Max, 0), Cell(Box.Max, 1), Cell(Box.Max, 2));
}

void FQLBrushCollision::Finish()
{
	FBox All(ForceInit);
	for (const FBrush& Brush : Brushes)
	{
		All += Brush.Bounds;
	}
	if (!All.IsValid)
	{
		GridSize = FIntVector(1, 1, 1);
		CellSize = FVector(BaseCellSize);
		CellStart.Init(0, 2);
		Stamp.Reset();
		return;
	}
	GridOrigin = All.Min - FVector(1.0);
	const FVector Extent = All.Max - GridOrigin + FVector(1.0);
	// 128 u cells up to 512 per axis (every Quake map); a bigger map gets 512 larger cells on that axis
	for (int32 Axis = 0; Axis < 3; ++Axis)
	{
		const int32 Wanted = FMath::Max(FMath::CeilToInt32(Extent[Axis] / BaseCellSize), 1);
		GridSize[Axis] = FMath::Min(Wanted, 512);
		CellSize[Axis] = Wanted <= 512 ? BaseCellSize : Extent[Axis] / 512.0;
	}
	// and at most 4M cells: taller cells on huge maps
	constexpr int64 MaxCells = 4 * 1024 * 1024;
	if (int64(GridSize.X) * GridSize.Y * GridSize.Z > MaxCells)
	{
		GridSize.Z = static_cast<int32>(FMath::Max<int64>(1, MaxCells / (int64(GridSize.X) * GridSize.Y)));
		CellSize.Z = Extent.Z / GridSize.Z;
	}
	const int32 NumCells = GridSize.X * GridSize.Y * GridSize.Z;

	// two passes: count per cell, then fill
	TArray<int32> Count;
	Count.Init(0, NumCells + 1);
	Huge.Reset();
	auto ForCells = [&](const FBrush& Brush, int32 Index, TFunctionRef<void(int32)> Visit)
	{
		FIntVector Min, Max;
		CellsFor(Brush.Bounds, Min, Max);
		for (int32 Z = Min.Z; Z <= Max.Z; ++Z)
		{
			for (int32 Y = Min.Y; Y <= Max.Y; ++Y)
			{
				for (int32 X = Min.X; X <= Max.X; ++X)
				{
					Visit(CellIndex(X, Y, Z));
				}
			}
		}
	};
	TArray<bool> IsHuge;
	IsHuge.Init(false, Brushes.Num());
	for (int32 I = 0; I < Brushes.Num(); ++I)
	{
		FIntVector Min, Max;
		CellsFor(Brushes[I].Bounds, Min, Max);
		const int64 Cells = int64(Max.X - Min.X + 1) * (Max.Y - Min.Y + 1) * (Max.Z - Min.Z + 1);
		if (Cells > 2048)
		{
			IsHuge[I] = true;
			Huge.Add(I);
			continue;
		}
		ForCells(Brushes[I], I, [&](int32 Cell) { ++Count[Cell]; });
	}
	CellStart.SetNumZeroed(NumCells + 1);
	for (int32 Cell = 0; Cell < NumCells; ++Cell)
	{
		CellStart[Cell + 1] = CellStart[Cell] + Count[Cell];
	}
	CellBrushes.SetNumUninitialized(CellStart[NumCells]);
	TArray<int32> Fill = CellStart;
	for (int32 I = 0; I < Brushes.Num(); ++I)
	{
		if (!IsHuge[I])
		{
			ForCells(Brushes[I], I, [&](int32 Cell) { CellBrushes[Fill[Cell]++] = I; });
		}
	}
	Stamp.Init(0, Brushes.Num());
	StampCounter = 0;
}

void FQLBrushCollision::TraceBrush(FQLBrushHit& Out, const FBrush& Brush, const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs, bool bPoint) const
{
	TraceConvex(Out, &Planes[Brush.FirstPlane], Brush.NumPlanes, Brush.BackPlane >= 0 ? Brush.BackPlane - Brush.FirstPlane : -1, Start, End, Mins, Maxs, bPoint);
}

void FQLBrushCollision::TraceConvex(FQLBrushHit& Out, const FQLBrushPlane* BrushPlanes, int32 NumPlanes, int32 BackPlane, const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs, bool bPoint)
{
	double EnterFrac = -1.0;
	double LeaveFrac = 1.0;
	const FQLBrushPlane* ClipPlane = nullptr;
	bool bStartOut = false;
	bool bGetOut = false;
	for (int32 I = 0; I < NumPlanes; ++I)
	{
		const FQLBrushPlane& P = BrushPlanes[I];
		// the plane pushed out by the box: the box corner furthest back along the normal touches it first
		double Dist = P.Dist;
		if (!bPoint)
		{
			const FVector Offset(P.Normal.X < 0.0 ? Maxs.X : Mins.X, P.Normal.Y < 0.0 ? Maxs.Y : Mins.Y, P.Normal.Z < 0.0 ? Maxs.Z : Mins.Z);
			Dist -= FVector::DotProduct(Offset, P.Normal);
		}
		const double D1 = FVector::DotProduct(Start, P.Normal) - Dist;
		const double D2 = FVector::DotProduct(End, P.Normal) - Dist;
		bGetOut |= D2 > 0.0;
		bStartOut |= D1 > 0.0;
		// in front of this plane for the whole move: the move never touches the brush
		if (D1 > 0.0 && (D2 >= SurfaceEpsilon || D2 >= D1))
		{
			return;
		}
		// behind it for the whole move
		if (D1 <= 0.0 && D2 <= 0.0)
		{
			continue;
		}
		if (D1 > D2)
		{
			// entering through this plane, stopping 0.125 u in front of it
			const double F = (D1 - SurfaceEpsilon) / (D1 - D2);
			if (F > EnterFrac)
			{
				EnterFrac = F;
				ClipPlane = &P;
			}
		}
		else
		{
			const double F = (D1 + SurfaceEpsilon) / (D1 - D2);
			LeaveFrac = FMath::Min(LeaveFrac, F);
		}
	}
	const bool bFacet = BackPlane >= 0;
	if (!bStartOut)
	{
		if (bFacet)
		{
			return; // inside a facet: no hit (see FBrush::BackPlane)
		}
		Out.bStartSolid = true;
		if (!bGetOut)
		{
			Out.bAllSolid = true;
			Out.Fraction = 0.0;
		}
		return;
	}
	if (bFacet && ClipPlane == &BrushPlanes[BackPlane])
	{
		return; // a facet never blocks from its back side
	}
	if (ClipPlane && EnterFrac < LeaveFrac && EnterFrac > -1.0 && EnterFrac < Out.Fraction)
	{
		Out.Fraction = FMath::Max(EnterFrac, 0.0);
		Out.Normal = ClipPlane->Normal;
		Out.SurfaceFlags = ClipPlane->SurfaceFlags;
	}
}

void FQLBrushCollision::Trace(FQLBrushHit& Out, const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs, uint32 Mask) const
{
	Out = FQLBrushHit();
	const bool bPoint = Mins.IsZero() && Maxs.IsZero();
	TraceBrushes(Out, Start, End, Mins, Maxs, Mask, bPoint);
	if (Terrain.IsValid() && (Terrain.Contents & Mask) != 0 && !Out.bAllSolid)
	{
		TraceTerrain(Out, Start, End, Mins, Maxs, bPoint);
	}
}

void FQLBrushCollision::TraceBrushes(FQLBrushHit& Out, const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs, uint32 Mask, bool bPoint) const
{
	if (Brushes.Num() == 0 || CellStart.Num() == 0)
	{
		return;
	}
	if (++StampCounter == 0)
	{
		Stamp.Init(0, Brushes.Num());
		StampCounter = 1;
	}
	auto Test = [&](int32 Index)
	{
		if (Stamp[Index] == StampCounter)
		{
			return;
		}
		Stamp[Index] = StampCounter;
		const FBrush& Brush = Brushes[Index];
		if ((Brush.Contents & Mask) == 0)
		{
			return;
		}
		// quick reject: the swept box misses the brush's bounds
		FBox Swept(Start + Mins, Start + Maxs);
		Swept += End + Mins;
		Swept += End + Maxs;
		if (!Swept.ExpandBy(1.0).Intersect(Brush.Bounds))
		{
			return;
		}
		TraceBrush(Out, Brush, Start, End, Mins, Maxs, bPoint);
	};
	auto TestCells = [&](const FBox& Box)
	{
		FIntVector Min, Max;
		CellsFor(Box, Min, Max);
		for (int32 Z = Min.Z; Z <= Max.Z && !Out.bAllSolid; ++Z)
		{
			for (int32 Y = Min.Y; Y <= Max.Y; ++Y)
			{
				for (int32 X = Min.X; X <= Max.X; ++X)
				{
					const int32 Cell = CellIndex(X, Y, Z);
					for (int32 K = CellStart[Cell]; K < CellStart[Cell + 1]; ++K)
					{
						Test(CellBrushes[K]);
					}
				}
			}
		}
	};

	for (int32 Index : Huge)
	{
		Test(Index);
	}
	FBox Swept(Start + Mins, Start + Maxs);
	Swept += End + Mins;
	Swept += End + Maxs;
	Swept = Swept.ExpandBy(1.0);
	const FVector Size = Swept.GetSize();
	const double Cells = FMath::Max(Size.X / CellSize.X, 1.0) * FMath::Max(Size.Y / CellSize.Y, 1.0) * FMath::Max(Size.Z / CellSize.Z, 1.0);
	if (Cells <= 64.0)
	{
		TestCells(Swept);
	}
	else
	{
		// long shot: walk along it half a cell at a time
		const double Length = (End - Start).Size();
		const int32 Steps = FMath::CeilToInt32(Length / (CellSize.GetMin() * 0.5)) + 1;
		for (int32 I = 0; I <= Steps && !Out.bAllSolid; ++I)
		{
			const FVector P = FMath::Lerp(Start, End, static_cast<double>(I) / Steps);
			TestCells(FBox(P + Mins, P + Maxs).ExpandBy(1.0));
		}
	}
}

uint32 FQLBrushCollision::PointContents(const FVector& Point) const
{
	uint32 Result = 0;
	double Ground = 0.0;
	if (Terrain.IsValid() && Point.Z >= Terrain.Bottom && Terrain.HeightAt(Point.X, Point.Y, Ground) && Point.Z <= Ground)
	{
		Result |= Terrain.Contents;
	}
	if (Brushes.Num() == 0 || CellStart.Num() == 0)
	{
		return Result;
	}
	auto Inside = [&](const FBrush& Brush)
	{
		// curved-surface facets have no inside (like Quake, whose point contents only know brushes)
		if (Brush.BackPlane >= 0 || !Brush.Bounds.IsInsideOrOn(Point))
		{
			return;
		}
		for (int32 I = 0; I < Brush.NumPlanes; ++I)
		{
			const FQLBrushPlane& P = Planes[Brush.FirstPlane + I];
			if (FVector::DotProduct(Point, P.Normal) > P.Dist)
			{
				return;
			}
		}
		Result |= Brush.Contents;
	};
	for (int32 Index : Huge)
	{
		Inside(Brushes[Index]);
	}
	FIntVector Min, Max;
	CellsFor(FBox(Point, Point), Min, Max);
	const int32 Cell = CellIndex(Min.X, Min.Y, Min.Z);
	for (int32 K = CellStart[Cell]; K < CellStart[Cell + 1]; ++K)
	{
		Inside(Brushes[CellBrushes[K]]);
	}
	return Result;
}
