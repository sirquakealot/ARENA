#include "QLLightGrid.h"

#include "QLBspFile.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "Engine/World.h"

FQLLightGrid& FQLLightGrid::Get()
{
	static FQLLightGrid Instance;
	static bool bHooked = false;
	if (!bHooked)
	{
		// a map change drops the grid (our own arenas have none)
		bHooked = true;
		FWorldDelegates::OnWorldCleanup.AddLambda([](UWorld*, bool, bool) { Instance.Clear(); });
	}
	return Instance;
}

void FQLLightGrid::Clear()
{
	Cells.Reset();
	Bounds = FIntVector::ZeroValue;
}

void FQLLightGrid::Build(const FQ3BspFile& Bsp, int32 ColorShift)
{
	Clear();
	if (Bsp.Models.Num() == 0 || Bsp.LightGrid.Num() < 8)
	{
		return;
	}
	// the cell size from the worldspawn ("gridsize" "64 64 128" is Quake III's default)
	Size = FVector(64.0, 64.0, 128.0);
	for (const FQ3BspEntity& Entity : Bsp.Entities)
	{
		if (Entity.Get(TEXT("classname")) == TEXT("worldspawn"))
		{
			TArray<FString> Parts;
			Entity.Get(TEXT("gridsize")).ParseIntoArrayWS(Parts);
			if (Parts.Num() == 3)
			{
				Size = FVector(FCString::Atof(*Parts[0]), FCString::Atof(*Parts[1]), FCString::Atof(*Parts[2])).ComponentMax(FVector(1.0));
			}
			break;
		}
	}
	// the grid covers the world model's bounds, snapped inward to whole cells
	const FVector Mins(Bsp.Models[0].Mins);
	const FVector Maxs(Bsp.Models[0].Maxs);
	int32 B[3];
	for (int32 I = 0; I < 3; ++I)
	{
		Origin[I] = Size[I] * FMath::CeilToDouble(Mins[I] / Size[I]);
		const double Top = Size[I] * FMath::FloorToDouble(Maxs[I] / Size[I]);
		B[I] = FMath::Max(0, FMath::FloorToInt32((Top - Origin[I]) / Size[I]) + 1);
	}
	const int64 Count = static_cast<int64>(B[0]) * B[1] * B[2];
	if (Count <= 0 || Count * 8 != Bsp.LightGrid.Num())
	{
		UE_LOG(LogQL, Warning, TEXT("Quake map: light grid of %d bytes does not fit %d x %d x %d cells (model light from above)"), Bsp.LightGrid.Num(), B[0], B[1], B[2]);
		return;
	}
	Bounds = FIntVector(B[0], B[1], B[2]);
	Cells = Bsp.LightGrid;
	// the same brightness shift as the lightmaps, the hue kept when a channel goes over 255
	if (ColorShift > 0)
	{
		for (int32 Cell = 0; Cell < Cells.Num(); Cell += 8)
		{
			for (int32 Part = 0; Part < 6; Part += 3)
			{
				int32 C[3] = { Cells[Cell + Part] << ColorShift, Cells[Cell + Part + 1] << ColorShift, Cells[Cell + Part + 2] << ColorShift };
				const int32 Max = FMath::Max3(C[0], C[1], C[2]);
				for (int32 K = 0; K < 3; ++K)
				{
					Cells[Cell + Part + K] = static_cast<uint8>(Max > 255 ? C[K] * 255 / Max : C[K]);
				}
			}
		}
	}
	UE_LOG(LogQL, Display, TEXT("Quake map: light grid %d x %d x %d cells of %.0f x %.0f x %.0f u"), B[0], B[1], B[2], Size.X, Size.Y, Size.Z);
}

FQLModelLight FQLLightGrid::Sample(const FVector& PositionUE) const
{
	FQLModelLight Out;
	const float Extra = QLCvars::AmbientScale();
	if (!IsValid())
	{
		Out.Ambient += FVector(Extra);
		return Out;
	}
	// cell coordinates of the point in the map file's axes (Quake units, y mirrored to the game's), blended over
	// the 8 cells around it
	const FVector P(PositionUE.X / QL::UnitScale, -PositionUE.Y / QL::UnitScale, PositionUE.Z / QL::UnitScale);
	FIntVector Base;
	FVector Frac;
	for (int32 I = 0; I < 3; ++I)
	{
		const double V = (P[I] - Origin[I]) / Size[I];
		const double F = FMath::FloorToDouble(V);
		Frac[I] = V - F;
		Base[I] = FMath::Clamp(static_cast<int32>(F), 0, Bounds[I] - 1);
	}
	FVector Ambient = FVector::ZeroVector;
	FVector Directed = FVector::ZeroVector;
	FVector Direction = FVector::ZeroVector;
	double Total = 0.0;
	for (int32 Corner = 0; Corner < 8; ++Corner)
	{
		double Factor = 1.0;
		FIntVector C = Base;
		for (int32 I = 0; I < 3; ++I)
		{
			if (Corner & (1 << I))
			{
				Factor *= Frac[I];
				C[I] += 1;
			}
			else
			{
				Factor *= 1.0 - Frac[I];
			}
		}
		if (C.X >= Bounds.X || C.Y >= Bounds.Y || C.Z >= Bounds.Z || Factor <= 0.0)
		{
			continue;
		}
		const uint8* Cell = &Cells[(static_cast<int64>(C.Z) * Bounds.Y * Bounds.X + static_cast<int64>(C.Y) * Bounds.X + C.X) * 8];
		if (Cell[0] + Cell[1] + Cell[2] == 0)
		{
			continue; // inside a wall
		}
		Total += Factor;
		Ambient += FVector(Cell[0], Cell[1], Cell[2]) * Factor;
		Directed += FVector(Cell[3], Cell[4], Cell[5]) * Factor;
		// the direction as longitude (byte 6) and latitude (byte 7), 256 steps per full turn
		const double Lng = Cell[6] * (2.0 * UE_DOUBLE_PI / 256.0);
		const double Lat = Cell[7] * (2.0 * UE_DOUBLE_PI / 256.0);
		Direction += FVector(FMath::Cos(Lat) * FMath::Sin(Lng), FMath::Sin(Lat) * FMath::Sin(Lng), FMath::Cos(Lng)) * Factor;
	}
	if (Total <= 0.0)
	{
		Out.Ambient += FVector(Extra);
		return Out;
	}
	Ambient /= Total;
	Directed /= Total;
	// Quake III scales the ambient part by 0.6; r_ambientScale adds a floor so models never go black
	Out.Ambient = Ambient * 0.6 + FVector(Extra);
	Out.Directed = Directed;
	const FVector Dir = FVector(Direction.X, -Direction.Y, Direction.Z).GetSafeNormal();
	Out.Dir = Dir.IsNearlyZero() ? FVector::UpVector : Dir;
	return Out;
}

FColor FQLLightGrid::Shade(const FQLModelLight& Light, const FVector& NormalUE)
{
	const double D = FMath::Max(0.0, FVector::DotProduct(NormalUE, Light.Dir));
	const FVector C = Light.Ambient + Light.Directed * D;
	return FColor(static_cast<uint8>(FMath::Clamp(C.X, 0.0, 255.0)), static_cast<uint8>(FMath::Clamp(C.Y, 0.0, 255.0)),
		static_cast<uint8>(FMath::Clamp(C.Z, 0.0, 255.0)), 255);
}
