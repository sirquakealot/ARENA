#include "QLBspFile.h"

namespace
{
	enum ELump
	{
		LumpEntities = 0,
		LumpTextures = 1,
		LumpPlanes = 2,
		LumpModels = 7,
		LumpBrushes = 8,
		LumpBrushSides = 9,
		LumpVertices = 10,
		LumpMeshVerts = 11,
		LumpFogs = 12,
		LumpFaces = 13,
		LumpLightmaps = 14,
		LumpLightGrid = 15,
		NumLumps = 17,
	};

	int32 ReadInt(const uint8* P) { int32 V; FMemory::Memcpy(&V, P, 4); return V; }
	float ReadFloat(const uint8* P) { float V; FMemory::Memcpy(&V, P, 4); return V; }
	FVector3f ReadVec(const uint8* P) { return FVector3f(ReadFloat(P), ReadFloat(P + 4), ReadFloat(P + 8)); }

	FString ReadName(const uint8* P, int32 Max)
	{
		int32 Len = 0;
		while (Len < Max && P[Len] != 0)
		{
			++Len;
		}
		return FString(Len, reinterpret_cast<const ANSICHAR*>(P));
	}
}

FQ3BspVertex FQ3BspVertex::operator*(float S) const
{
	FQ3BspVertex V;
	V.Position = Position * S;
	V.TexCoord = TexCoord * S;
	V.LightmapCoord = LightmapCoord * S;
	V.Normal = Normal * S;
	// colors are blended separately (see TessellatePatch)
	V.Color = Color;
	return V;
}

FQ3BspVertex FQ3BspVertex::operator+(const FQ3BspVertex& O) const
{
	FQ3BspVertex V;
	V.Position = Position + O.Position;
	V.TexCoord = TexCoord + O.TexCoord;
	V.LightmapCoord = LightmapCoord + O.LightmapCoord;
	V.Normal = Normal + O.Normal;
	V.Color = Color;
	return V;
}

const FString& FQ3BspEntity::Get(const TCHAR* Key) const
{
	static const FString Empty;
	const FString* Value = Keys.Find(Key);
	return Value ? *Value : Empty;
}

FVector FQ3BspEntity::Origin() const
{
	TArray<FString> Parts;
	Get(TEXT("origin")).ParseIntoArrayWS(Parts);
	if (Parts.Num() < 3)
	{
		return FVector::ZeroVector;
	}
	return FVector(FCString::Atod(*Parts[0]), FCString::Atod(*Parts[1]), FCString::Atod(*Parts[2]));
}

float FQ3BspEntity::Angle() const
{
	if (Has(TEXT("angles")))
	{
		TArray<FString> Parts;
		Get(TEXT("angles")).ParseIntoArrayWS(Parts);
		return Parts.Num() >= 2 ? FCString::Atof(*Parts[1]) : 0.f;
	}
	return FCString::Atof(*Get(TEXT("angle")));
}

int32 FQ3BspEntity::Int(const TCHAR* Key, int32 Default) const
{
	const FString& Value = Get(Key);
	return Value.IsEmpty() ? Default : FCString::Atoi(*Value);
}

int32 FQ3BspEntity::ModelIndex() const
{
	const FString& Model = Get(TEXT("model"));
	return Model.StartsWith(TEXT("*")) ? FCString::Atoi(*Model + 1) : -1;
}

void FQ3BspFile::ParseEntities(const FString& Text)
{
	const TCHAR* P = *Text;
	FQ3BspEntity* Current = nullptr;
	FString PendingKey;
	bool bHaveKey = false;
	while (*P)
	{
		if (*P == TEXT('{'))
		{
			Current = &Entities.AddDefaulted_GetRef();
			bHaveKey = false;
			++P;
		}
		else if (*P == TEXT('}'))
		{
			Current = nullptr;
			++P;
		}
		else if (*P == TEXT('"'))
		{
			++P;
			const TCHAR* Start = P;
			while (*P && *P != TEXT('"'))
			{
				++P;
			}
			const FString Token(static_cast<int32>(P - Start), Start);
			P += *P ? 1 : 0;
			if (!Current)
			{
				continue;
			}
			if (!bHaveKey)
			{
				PendingKey = Token.ToLower();
				bHaveKey = true;
			}
			else
			{
				Current->Keys.Add(PendingKey, Token);
				bHaveKey = false;
			}
		}
		else
		{
			++P;
		}
	}
}

bool FQ3BspFile::Parse(const TArray<uint8>& Data, FString& OutError)
{
	if (Data.Num() < 8 + NumLumps * 8 || FMemory::Memcmp(Data.GetData(), "IBSP", 4) != 0)
	{
		OutError = TEXT("not a Quake III map (IBSP)");
		return false;
	}
	Version = ReadInt(&Data[4]);
	if (Version != 46 && Version != 47)
	{
		OutError = FString::Printf(TEXT("IBSP version %d (only 46 = Quake III and 47 = Quake Live)"), Version);
		return false;
	}
	int32 Offset[NumLumps];
	int32 Length[NumLumps];
	for (int32 L = 0; L < NumLumps; ++L)
	{
		Offset[L] = ReadInt(&Data[8 + L * 8]);
		Length[L] = ReadInt(&Data[12 + L * 8]);
		if (Offset[L] < 0 || Length[L] < 0 || static_cast<int64>(Offset[L]) + Length[L] > Data.Num())
		{
			OutError = FString::Printf(TEXT("lump %d outside the file"), L);
			return false;
		}
	}
	auto Lump = [&](int32 L, int32 Size, int32& OutCount) -> const uint8*
	{
		OutCount = Length[L] / Size;
		return Data.GetData() + Offset[L];
	};
	int32 Count = 0;

	{
		const uint8* P = Data.GetData() + Offset[LumpEntities];
		ParseEntities(FString(Length[LumpEntities], reinterpret_cast<const ANSICHAR*>(P)));
	}
	const uint8* P = Lump(LumpTextures, 72, Count);
	for (int32 I = 0; I < Count; ++I, P += 72)
	{
		FQ3BspTexture& T = Textures.AddDefaulted_GetRef();
		T.Name = ReadName(P, 64);
		T.Flags = ReadInt(P + 64);
		T.Contents = ReadInt(P + 68);
	}
	P = Lump(LumpPlanes, 16, Count);
	for (int32 I = 0; I < Count; ++I, P += 16)
	{
		Planes.Add({ ReadVec(P), ReadFloat(P + 12) });
	}
	P = Lump(LumpModels, 40, Count);
	for (int32 I = 0; I < Count; ++I, P += 40)
	{
		Models.Add({ ReadVec(P), ReadVec(P + 12), ReadInt(P + 24), ReadInt(P + 28), ReadInt(P + 32), ReadInt(P + 36) });
	}
	P = Lump(LumpBrushes, 12, Count);
	for (int32 I = 0; I < Count; ++I, P += 12)
	{
		Brushes.Add({ ReadInt(P), ReadInt(P + 4), ReadInt(P + 8) });
	}
	P = Lump(LumpBrushSides, 8, Count);
	for (int32 I = 0; I < Count; ++I, P += 8)
	{
		BrushSides.Add({ ReadInt(P), ReadInt(P + 4) });
	}
	P = Lump(LumpVertices, 44, Count);
	Vertices.Reserve(Count);
	for (int32 I = 0; I < Count; ++I, P += 44)
	{
		FQ3BspVertex& V = Vertices.AddDefaulted_GetRef();
		V.Position = ReadVec(P);
		V.TexCoord = FVector2f(ReadFloat(P + 12), ReadFloat(P + 16));
		V.LightmapCoord = FVector2f(ReadFloat(P + 20), ReadFloat(P + 24));
		V.Normal = ReadVec(P + 28);
		V.Color = FColor(P[40], P[41], P[42], P[43]);
	}
	P = Lump(LumpMeshVerts, 4, Count);
	MeshVerts.Reserve(Count);
	for (int32 I = 0; I < Count; ++I, P += 4)
	{
		MeshVerts.Add(ReadInt(P));
	}
	P = Lump(LumpFogs, 72, Count);
	for (int32 I = 0; I < Count; ++I, P += 72)
	{
		Fogs.Add({ ReadName(P, 64), ReadInt(P + 64), ReadInt(P + 68) });
	}
	P = Lump(LumpFaces, 104, Count);
	Faces.Reserve(Count);
	for (int32 I = 0; I < Count; ++I, P += 104)
	{
		FQ3BspFace& F = Faces.AddDefaulted_GetRef();
		F.Texture = ReadInt(P);
		F.Fog = ReadInt(P + 4);
		F.Type = ReadInt(P + 8);
		F.FirstVertex = ReadInt(P + 12);
		F.NumVertices = ReadInt(P + 16);
		F.FirstMeshVert = ReadInt(P + 20);
		F.NumMeshVerts = ReadInt(P + 24);
		F.Lightmap = ReadInt(P + 28);
		F.Normal = ReadVec(P + 84);
		F.PatchWidth = ReadInt(P + 96);
		F.PatchHeight = ReadInt(P + 100);
	}
	constexpr int32 LightmapBytes = LightmapSize * LightmapSize * 3;
	P = Lump(LumpLightmaps, LightmapBytes, Count);
	for (int32 I = 0; I < Count; ++I, P += LightmapBytes)
	{
		Lightmaps.Emplace(P, LightmapBytes);
	}
	// the light grid: 8 bytes per cell (ambient RGB, directed RGB, direction longitude / latitude)
	LightGrid.Append(Data.GetData() + Offset[LumpLightGrid], Length[LumpLightGrid] - Length[LumpLightGrid] % 8);

	// sanity checks so the builder can index without further tests. Like Quake, a broken face does not reject the
	// map: a lightmap number past the lump (maps compiled with external lightmaps, midair1) means vertex light, a
	// face with vertex indices outside the data is left out (type 0 is drawn by nobody)
	if (Textures.Num() == 0 && Faces.Num() > 0)
	{
		OutError = TEXT("faces without any textures");
		return false;
	}
	for (FQ3BspFog& Fog : Fogs)
	{
		if (Fog.Brush < 0 || Fog.Brush >= Brushes.Num())
		{
			Fog.Brush = -1;
		}
		else if (Fog.VisibleSide >= Brushes[Fog.Brush].NumSides)
		{
			Fog.VisibleSide = -1;
		}
	}
	for (FQ3BspFace& F : Faces)
	{
		if (F.Lightmap >= Lightmaps.Num())
		{
			F.Lightmap = -1;
		}
		if (F.Fog >= Fogs.Num() || (F.Fog >= 0 && Fogs[F.Fog].Brush < 0))
		{
			F.Fog = -1;
		}
		if (F.Texture < 0 || F.Texture >= Textures.Num() || F.FirstVertex < 0 || F.FirstVertex + F.NumVertices > Vertices.Num()
			|| F.FirstMeshVert < 0 || F.FirstMeshVert + F.NumMeshVerts > MeshVerts.Num())
		{
			F.Type = 0;
			F.Texture = 0;
			F.FirstVertex = F.NumVertices = F.FirstMeshVert = F.NumMeshVerts = 0;
		}
	}
	for (const FQ3BspBrush& B : Brushes)
	{
		if (B.FirstSide < 0 || B.FirstSide + B.NumSides > BrushSides.Num() || B.Texture < 0 || B.Texture >= Textures.Num())
		{
			OutError = TEXT("brush with indices outside the map data");
			return false;
		}
	}
	for (const FQ3BspBrushSide& S : BrushSides)
	{
		if (S.Plane < 0 || S.Plane >= Planes.Num())
		{
			OutError = TEXT("brush side with a plane outside the map data");
			return false;
		}
	}
	if (Models.Num() == 0)
	{
		OutError = TEXT("no world model");
		return false;
	}
	return true;
}

void FQ3BspFile::TessellatePatch(const FQ3BspFace& Face, int32 MaxLevel, TArray<FQ3BspVertex>& OutVertices, TArray<int32>& OutIndices, float Tolerance) const
{
	const int32 W = Face.PatchWidth;
	const int32 H = Face.PatchHeight;
	if (W < 3 || H < 3 || W * H > Face.NumVertices || (W & 1) == 0 || (H & 1) == 0)
	{
		return;
	}
	const FQ3BspVertex* Control = &Vertices[Face.FirstVertex];
	auto Blend = [](const FQ3BspVertex& A, const FQ3BspVertex& B, const FQ3BspVertex& C, float T)
	{
		const float B0 = (1.f - T) * (1.f - T), B1 = 2.f * T * (1.f - T), B2 = T * T;
		FQ3BspVertex V = A * B0 + B * B1 + C * B2;
		V.Color = FColor(
			static_cast<uint8>(FMath::Clamp(A.Color.R * B0 + B.Color.R * B1 + C.Color.R * B2, 0.f, 255.f)),
			static_cast<uint8>(FMath::Clamp(A.Color.G * B0 + B.Color.G * B1 + C.Color.G * B2, 0.f, 255.f)),
			static_cast<uint8>(FMath::Clamp(A.Color.B * B0 + B.Color.B * B1 + C.Color.B * B2, 0.f, 255.f)),
			static_cast<uint8>(FMath::Clamp(A.Color.A * B0 + B.Color.A * B1 + C.Color.A * B2, 0.f, 255.f)));
		return V;
	};
	for (int32 PY = 0; PY + 2 < H; PY += 2)
	{
		for (int32 PX = 0; PX + 2 < W; PX += 2)
		{
			int32 Level = MaxLevel;
			if (Tolerance > 0.f)
			{
				// how far the curve bulges from the flat piece between its corners (the Bezier point is half way to the control point)
				const FVector3f C00 = Control[PY * W + PX].Position, C20 = Control[PY * W + PX + 2].Position;
				const FVector3f C02 = Control[(PY + 2) * W + PX].Position, C22 = Control[(PY + 2) * W + PX + 2].Position;
				float Bulge = 0.f;
				for (int32 J = 0; J < 3; ++J)
				{
					for (int32 I = 0; I < 3; ++I)
					{
						const float U = I * 0.5f, V = J * 0.5f;
						const FVector3f Flat = (C00 * (1.f - U) + C20 * U) * (1.f - V) + (C02 * (1.f - U) + C22 * U) * V;
						Bulge = FMath::Max(Bulge, (Control[(PY + J) * W + PX + I].Position - Flat).Size() * 0.5f);
					}
				}
				// the error of a straight segment shrinks with the square of the number of steps
				Level = FMath::Clamp(FMath::CeilToInt(FMath::Sqrt(Bulge / Tolerance)), 1, MaxLevel);
			}
			const int32 First = OutVertices.Num();
			for (int32 J = 0; J <= Level; ++J)
			{
				const float V = static_cast<float>(J) / Level;
				// the three rows of this 3x3 piece, blended along u, then the result along v
				FQ3BspVertex Rows[3];
				for (int32 R = 0; R < 3; ++R)
				{
					const FQ3BspVertex* Row = Control + (PY + R) * W + PX;
					Rows[R] = Row[0];
				}
				for (int32 I = 0; I <= Level; ++I)
				{
					const float U = static_cast<float>(I) / Level;
					for (int32 R = 0; R < 3; ++R)
					{
						const FQ3BspVertex* Row = Control + (PY + R) * W + PX;
						Rows[R] = Blend(Row[0], Row[1], Row[2], U);
					}
					FQ3BspVertex Point = Blend(Rows[0], Rows[1], Rows[2], V);
					Point.Normal = Point.Normal.GetSafeNormal();
					OutVertices.Add(Point);
				}
			}
			const int32 Stride = Level + 1;
			for (int32 J = 0; J < Level; ++J)
			{
				for (int32 I = 0; I < Level; ++I)
				{
					const int32 A = First + J * Stride + I;
					OutIndices.Append({ A, A + Stride, A + 1, A + 1, A + Stride, A + Stride + 1 });
				}
			}
		}
	}
}

bool FQ3BspFile::BrushPoints(const FQ3BspBrush& Brush, TArray<FVector>& OutPoints) const
{
	OutPoints.Reset();
	const int32 N = Brush.NumSides;
	for (int32 A = 0; A < N; ++A)
	{
		const FQ3BspPlane& PA = Planes[BrushSides[Brush.FirstSide + A].Plane];
		const FVector NA(PA.Normal);
		for (int32 B = A + 1; B < N; ++B)
		{
			const FQ3BspPlane& PB = Planes[BrushSides[Brush.FirstSide + B].Plane];
			const FVector NB(PB.Normal);
			const FVector AB = FVector::CrossProduct(NA, NB);
			if (AB.SizeSquared() < 1.0e-10)
			{
				continue;
			}
			for (int32 C = B + 1; C < N; ++C)
			{
				const FQ3BspPlane& PC = Planes[BrushSides[Brush.FirstSide + C].Plane];
				const FVector NC(PC.Normal);
				const double Det = FVector::DotProduct(NA, FVector::CrossProduct(NB, NC));
				if (FMath::Abs(Det) < 1.0e-8)
				{
					continue;
				}
				const FVector Point = (FVector::CrossProduct(NB, NC) * PA.Dist + FVector::CrossProduct(NC, NA) * PB.Dist + AB * PC.Dist) / Det;
				bool bInside = true;
				for (int32 S = 0; S < N && bInside; ++S)
				{
					const FQ3BspPlane& PS = Planes[BrushSides[Brush.FirstSide + S].Plane];
					bInside = FVector::DotProduct(FVector(PS.Normal), Point) - PS.Dist <= 0.01;
				}
				if (bInside && !OutPoints.ContainsByPredicate([&](const FVector& Q) { return FVector::DistSquared(Q, Point) < 1.0e-4; }))
				{
					OutPoints.Add(Point);
				}
			}
		}
	}
	return OutPoints.Num() >= 4;
}
