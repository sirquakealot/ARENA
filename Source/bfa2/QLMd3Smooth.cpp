#include "QLMd3Smooth.h"
#include "QLMd3.h"


namespace
{
	// two normals count as the same if they are closer than ~2.5 degrees (md3 packs them into 8 + 8 bits)
	constexpr float SameNormalDot = 0.999f;

	// A vertex normal that leans far away from any triangle using that vertex was averaged over a hard corner
	// (low-poly weapons: one smoothing group over a box, a groove or a cap). Bending edges by it would blow the part
	// up like a balloon (what TruForm did to Quake III's guns): flat sides got a roof, grooves filled up. So such a
	// vertex bends no edge: fully up to 30 degrees, fading out to none at 50 degrees (gradually, so animated models
	// never jump between frames). The players' bodies stay below.
	// Weapons are hard surfaces seen from up close: a box with bevelled normals looks exactly like a coarse tube
	// to this test (the plasma gun's body leans 25-40 degrees at its corners and got a roof), so they bend only up
	// to 20 degrees, none from 32: real tubes of 8 or more sides still get round, boxes stay flat.
	struct FBendLimits
	{
		float FullDot;
		float NoneDot;
	};
	constexpr FBendLimits OrganicBend{ 0.866f, 0.643f }; // cos 30, cos 50
	constexpr FBendLimits HardBend{ 0.940f, 0.848f };    // cos 20, cos 32

	float BendWeight(const FVector3f& VertexNormal, const FVector3f& FaceNormal, const FBendLimits& Limits)
	{
		const float Dot = FMath::Abs(FVector3f::DotProduct(VertexNormal, FaceNormal));
		const float T = FMath::Clamp((Dot - Limits.NoneDot) / (Limits.FullDot - Limits.NoneDot), 0.f, 1.f);
		return T * T * (3.f - 2.f * T);
	}

	// how an edge's new point is placed
	enum class EEdgeRule : uint8
	{
		Smooth,   // one surface around the edge (or its border): PN curve from the shared normals
		Crease,   // two sides with different normals: the hard edge's own curve
		Straight, // more than two triangles on the edge: the plain middle (never opens a gap)
		Border,   // an open edge (one triangle): stays straight, exactly where Quake Live has it - the outlines of
		          // panels laid onto a weapon (they would lift off or sink in) and the seams at neck and waist
	};

	struct FSide
	{
		int32 A = 0; // md3 vertex at the edge's Lo end
		int32 B = 0; // md3 vertex at the edge's Hi end
	};

	struct FEdge
	{
		int32 Lo = 0; // welded points (a representative md3 vertex)
		int32 Hi = 0;
		TArray<FSide, TInlineAllocator<2>> Sides;
		TArray<FIntPoint, TInlineAllocator<2>> Tris; // the triangles on this edge (X) and their side (Y)
		EEdgeRule Rule = EEdgeRule::Smooth;
	};

	struct FNewVertex
	{
		int32 Edge = 0;
		int32 A = 0; // md3 vertices of its side (UV and normals come from them)
		int32 B = 0;
		int32 Side = 0; // index in the edge's Sides
	};

	uint64 PairKey(int32 X, int32 Y)
	{
		return (uint64(uint32(FMath::Min(X, Y))) << 32) | uint64(uint32(FMath::Max(X, Y)));
	}

	// PN triangles: the cubic along the edge whose end tangents lie in the planes of the end normals; its middle
	// (Bend0 / Bend1: how much each end may bend it, see BendWeight)
	FVector3f PnMiddle(const FVector3f& P0, const FVector3f& P1, const FVector3f& N0, const FVector3f& N1, float Bend0, float Bend1)
	{
		const FVector3f D = P1 - P0;
		const float W01 = FVector3f::DotProduct(D, N0) * Bend0;
		const float W10 = FVector3f::DotProduct(-D, N1) * Bend1;
		return (P0 + P1) * 0.5f - (N0 * W01 + N1 * W10) * 0.125f;
	}

	// PN triangles' quadratic normal at the middle of the edge
	FVector3f PnNormal(const FVector3f& P0, const FVector3f& P1, const FVector3f& N0, const FVector3f& N1)
	{
		const FVector3f D = P1 - P0;
		const FVector3f H = N0 + N1;
		const float LenSq = D.SizeSquared();
		FVector3f N = H;
		if (LenSq > 1e-8f)
		{
			N -= D * (2.f * FVector3f::DotProduct(D, H) / LenSq);
		}
		return N.SizeSquared() > 1e-8f ? N.GetSafeNormal() : N0;
	}

	// a hard edge: the curve along the crease (where the two sides' planes meet at each end); Hermite middle
	FVector3f CreaseMiddle(const FVector3f& P0, const FVector3f& P1, const FVector3f& N0a, const FVector3f& N0b, const FVector3f& N1a,
		const FVector3f& N1b, float Bend0, float Bend1)
	{
		const FVector3f D = P1 - P0;
		const float Len = D.Size();
		if (Len < 1e-4f)
		{
			return (P0 + P1) * 0.5f;
		}
		const FVector3f Dir = D / Len;
		auto Tangent = [&Dir](const FVector3f& Na, const FVector3f& Nb)
		{
			FVector3f T = FVector3f::CrossProduct(Na, Nb);
			if (T.Size() < 0.1f)
			{
				return Dir; // the sides almost agree here: no crease direction, keep the chord
			}
			T.Normalize();
			if (FVector3f::DotProduct(T, Dir) < 0.f)
			{
				T = -T;
			}
			return FVector3f::DotProduct(T, Dir) < 0.7f ? Dir : T; // far off the chord: something odd, stay straight
		};
		const FVector3f T0 = FMath::Lerp(Dir, Tangent(N0a, N0b), Bend0);
		const FVector3f T1 = FMath::Lerp(Dir, Tangent(N1a, N1b), Bend1);
		return (P0 + P1) * 0.5f + (T0 - T1) * (Len * 0.125f);
	}

	void SubdivideSurface(const FQLMd3Surface& In, FQLMd3Surface& Out, const FBendLimits& Limits)
	{
		const int32 NumVerts = In.UVs.Num();
		const int32 NumFrames = In.Positions.Num();
		bool bValid = NumVerts > 0 && NumFrames > 0 && In.Normals.Num() == NumFrames && In.Indices.Num() >= 3;
		for (int32 F = 0; bValid && F < NumFrames; ++F)
		{
			bValid = In.Positions[F].Num() == NumVerts && In.Normals[F].Num() == NumVerts;
		}
		if (!bValid)
		{
			Out = In;
			return;
		}

		// 1. the same point: md3 repeats a point for each UV / normal it has; the copies move together in every frame.
		// They may differ by one step of md3's 1/64 grid in some frames (each copy rounded on its own): still the same
		// point, or the two sides of a seam would get different new points there and open a slit
		TArray<int32> Weld;
		Weld.SetNumUninitialized(NumVerts);
		{
			constexpr float Tolerance = 1.f / 64.f + 1e-4f;
			auto Cell = [](const FVector3f& P)
			{
				return FIntVector(FMath::FloorToInt32(P.X * 8.f), FMath::FloorToInt32(P.Y * 8.f), FMath::FloorToInt32(P.Z * 8.f));
			};
			TMap<FIntVector, TArray<int32>> Cells; // first frame's position -> the points found there
			for (int32 V = 0; V < NumVerts; ++V)
			{
				const FIntVector Home = Cell(In.Positions[0][V]);
				int32 Found = INDEX_NONE;
				for (int32 DX = -1; DX <= 1 && Found == INDEX_NONE; ++DX)
				{
					for (int32 DY = -1; DY <= 1 && Found == INDEX_NONE; ++DY)
					{
						for (int32 DZ = -1; DZ <= 1 && Found == INDEX_NONE; ++DZ)
						{
							const TArray<int32>* Candidates = Cells.Find(Home + FIntVector(DX, DY, DZ));
							for (int32 K = 0; Candidates && K < Candidates->Num() && Found == INDEX_NONE; ++K)
							{
								const int32 C = (*Candidates)[K];
								bool bSame = true;
								for (int32 F = 0; F < NumFrames && bSame; ++F)
								{
									const FVector3f D = (In.Positions[F][C] - In.Positions[F][V]).GetAbs();
									bSame = D.GetMax() <= Tolerance;
								}
								Found = bSame ? C : INDEX_NONE;
							}
						}
					}
				}
				if (Found == INDEX_NONE)
				{
					Cells.FindOrAdd(Home).Add(V);
					Found = V;
				}
				Weld[V] = Found;
			}
		}

		// 2. the edges between welded points and their sides; a new vertex per md3 vertex pair
		const int32 NumTris = In.Indices.Num() / 3;
		TArray<FEdge> Edges;
		TMap<uint64, int32> EdgeOf;
		TArray<FNewVertex> NewVerts;
		TMap<uint64, int32> NewVertOf;
		TArray<int32> TriMid; // per triangle: new vertex of edge ab, bc, ca
		TriMid.SetNumUninitialized(NumTris * 3);
		for (int32 T = 0; T < NumTris; ++T)
		{
			for (int32 E = 0; E < 3; ++E)
			{
				int32 A = In.Indices[T * 3 + E];
				int32 B = In.Indices[T * 3 + (E + 1) % 3];
				const uint64 MdKey = PairKey(A, B);
				if (const int32* Known = NewVertOf.Find(MdKey))
				{
					TriMid[T * 3 + E] = *Known; // the same two md3 vertices: shared (also its side is known already)
					const FNewVertex& Shared = NewVerts[*Known - NumVerts];
					Edges[Shared.Edge].Tris.Add(FIntPoint(T, Shared.Side));
					continue;
				}
				if (Weld[A] > Weld[B])
				{
					Swap(A, B);
				}
				const uint64 WeldKey = PairKey(Weld[A], Weld[B]);
				int32 EdgeIndex;
				if (const int32* Found = EdgeOf.Find(WeldKey))
				{
					EdgeIndex = *Found;
				}
				else
				{
					EdgeIndex = Edges.Num();
					FEdge& NewEdge = Edges.AddDefaulted_GetRef();
					NewEdge.Lo = Weld[A];
					NewEdge.Hi = Weld[B];
					EdgeOf.Add(WeldKey, EdgeIndex);
				}
				const int32 SideIndex = Edges[EdgeIndex].Sides.Add({ A, B });
				Edges[EdgeIndex].Tris.Add(FIntPoint(T, SideIndex));
				const int32 NewIndex = NumVerts + NewVerts.Add({ EdgeIndex, A, B, SideIndex });
				NewVertOf.Add(MdKey, NewIndex);
				TriMid[T * 3 + E] = NewIndex;
			}
		}
		// a triangle seen twice with the same md3 vertices counts once per side (it shares the new vertex), so a
		// closed smooth edge has two sides when its two triangles use different copies and one when they share them;
		// either way the shared normals decide
		for (FEdge& Edge : Edges)
		{
			if (Edge.Tris.Num() == 1)
			{
				Edge.Rule = EEdgeRule::Border;
				continue;
			}
			if (Edge.Sides.Num() > 2)
			{
				Edge.Rule = EEdgeRule::Straight;
				continue;
			}
			if (Edge.Sides.Num() < 2)
			{
				continue;
			}
			const FSide& S0 = Edge.Sides[0];
			const FSide& S1 = Edge.Sides[1];
			bool bSame = true;
			for (int32 F = 0; F < NumFrames && bSame; ++F)
			{
				const TArray<FVector3f>& N = In.Normals[F];
				bSame = FVector3f::DotProduct(N[S0.A], N[S1.A]) > SameNormalDot && FVector3f::DotProduct(N[S0.B], N[S1.B]) > SameNormalDot;
			}
			Edge.Rule = bSame ? EEdgeRule::Smooth : EEdgeRule::Crease;
		}

		// 3. the subdivided surface: the old vertices unchanged, then the new ones
		const int32 TotalVerts = NumVerts + NewVerts.Num();
		Out.Name = In.Name;
		Out.Shader = In.Shader;
		Out.UVs = In.UVs;
		Out.UVs.Reserve(TotalVerts);
		for (const FNewVertex& New : NewVerts)
		{
			Out.UVs.Add((In.UVs[New.A] + In.UVs[New.B]) * 0.5f);
		}
		Out.Indices.Reset(NumTris * 12);
		for (int32 T = 0; T < NumTris; ++T)
		{
			const int32 A = In.Indices[T * 3], B = In.Indices[T * 3 + 1], C = In.Indices[T * 3 + 2];
			const int32 AB = TriMid[T * 3], BC = TriMid[T * 3 + 1], CA = TriMid[T * 3 + 2];
			// the winding of the original triangle in all four
			Out.Indices.Append({ A, AB, CA, AB, B, BC, CA, BC, C, AB, BC, CA });
		}
		Out.Positions.SetNum(NumFrames);
		Out.Normals.SetNum(NumFrames);
		TArray<FVector3f> Middle;
		Middle.SetNumUninitialized(Edges.Num());
		TArray<FVector3f> FaceNormal;
		FaceNormal.SetNumUninitialized(NumTris);
		TArray<float> VertexBend;
		for (int32 F = 0; F < NumFrames; ++F)
		{
			const TArray<FVector3f>& P = In.Positions[F];
			const TArray<FVector3f>& N = In.Normals[F];
			VertexBend.Init(1.f, NumVerts);
			for (int32 T = 0; T < NumTris; ++T)
			{
				const FVector3f& A = P[In.Indices[T * 3]];
				FaceNormal[T] = FVector3f::CrossProduct(P[In.Indices[T * 3 + 1]] - A, P[In.Indices[T * 3 + 2]] - A).GetSafeNormal();
				if (FaceNormal[T].IsZero())
				{
					continue; // a degenerate triangle says nothing
				}
				for (int32 C = 0; C < 3; ++C)
				{
					const int32 V = In.Indices[T * 3 + C];
					VertexBend[V] = FMath::Min(VertexBend[V], BendWeight(N[V], FaceNormal[T], Limits));
				}
			}
			for (int32 E = 0; E < Edges.Num(); ++E)
			{
				const FEdge& Edge = Edges[E];
				const FVector3f& P0 = P[Edge.Lo];
				const FVector3f& P1 = P[Edge.Hi];
				// how much each end may bend the edge: the least of its copies on this edge (each copy was checked
				// against the triangles that use it; across a hard edge the other copy's normal leans away on purpose)
				float Bend0 = 1.f, Bend1 = 1.f;
				for (const FSide& Side : Edge.Sides)
				{
					Bend0 = FMath::Min(Bend0, VertexBend[Side.A]);
					Bend1 = FMath::Min(Bend1, VertexBend[Side.B]);
				}
				switch (Edge.Rule)
				{
				case EEdgeRule::Smooth:
				{
					// one position for both sides: their (nearly equal) normals averaged
					FVector3f N0 = FVector3f::ZeroVector, N1 = FVector3f::ZeroVector;
					for (const FSide& Side : Edge.Sides)
					{
						N0 += N[Side.A];
						N1 += N[Side.B];
					}
					Middle[E] = PnMiddle(P0, P1, N0.GetSafeNormal(), N1.GetSafeNormal(), Bend0, Bend1);
					break;
				}
				case EEdgeRule::Crease:
					Middle[E] = CreaseMiddle(P0, P1, N[Edge.Sides[0].A], N[Edge.Sides[1].A], N[Edge.Sides[0].B], N[Edge.Sides[1].B], Bend0, Bend1);
					break;
				default:
					Middle[E] = (P0 + P1) * 0.5f;
					break;
				}
			}
			TArray<FVector3f>& OutP = Out.Positions[F];
			TArray<FVector3f>& OutN = Out.Normals[F];
			OutP = P;
			OutN = N;
			OutP.Reserve(TotalVerts);
			OutN.Reserve(TotalVerts);
			for (const FNewVertex& New : NewVerts)
			{
				OutP.Add(Middle[New.Edge]);
				// each side keeps its own shading (a hard edge stays hard)
				OutN.Add(Edges[New.Edge].Rule == EEdgeRule::Straight ? (N[New.A] + N[New.B]).GetSafeNormal()
					: PnNormal(P[New.A], P[New.B], N[New.A], N[New.B]));
			}
		}
	}
}

namespace QLMd3Smooth
{
	TSharedPtr<FQLMd3> Subdivide(const FQLMd3& In, int32 Levels, bool bHardSurface)
	{
		const FBendLimits& Limits = bHardSurface ? HardBend : OrganicBend;
		TSharedPtr<FQLMd3> Out = MakeShared<FQLMd3>(In);
		for (int32 Level = 0; Level < FMath::Clamp(Levels, 0, 3); ++Level)
		{
			for (FQLMd3Surface& Surface : Out->Surfaces)
			{
				FQLMd3Surface Finer;
				SubdivideSurface(Surface, Finer, Limits);
				Surface = MoveTemp(Finer);
			}
		}
		return Out;
	}
}
