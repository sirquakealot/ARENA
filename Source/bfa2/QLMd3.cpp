#include "QLMd3.h"
#include "QLCvars.h"

#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "QLMeshComponent.h"
#include "QLCore.h"
#include "QLLightGrid.h"
#include "QLMd3Smooth.h"
#include "QLQuakeAssets.h"
#include "QLQuakeFS.h"

namespace
{

	TMap<FString, TSharedPtr<const FQLMd3>> Cache;

	int32 ReadInt(const uint8* P) { int32 V; FMemory::Memcpy(&V, P, 4); return V; }
	float ReadFloat(const uint8* P) { float V; FMemory::Memcpy(&V, P, 4); return V; }
	int16 ReadShort(const uint8* P) { int16 V; FMemory::Memcpy(&V, P, 2); return V; }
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

	bool InRange(int64 Offset, int64 Size, int32 FileSize)
	{
		return Offset >= 0 && Size >= 0 && Offset + Size <= FileSize;
	}

	bool Parse(const TArray<uint8>& Data, FQLMd3& Out)
	{
		const int32 Size = Data.Num();
		if (Size < 108 || FMemory::Memcmp(Data.GetData(), "IDP3", 4) != 0 || ReadInt(&Data[4]) != 15)
		{
			return false;
		}
		const uint8* H = Data.GetData();
		Out.NumFrames = ReadInt(H + 76);
		const int32 NumTags = ReadInt(H + 80);
		const int32 NumSurfaces = ReadInt(H + 84);
		const int32 OfsFrames = ReadInt(H + 92);
		const int32 OfsTags = ReadInt(H + 96);
		const int32 OfsSurfaces = ReadInt(H + 100);
		if (Out.NumFrames <= 0 || Out.NumFrames > 4096 || NumTags < 0 || NumSurfaces < 0
			|| !InRange(OfsFrames, int64(Out.NumFrames) * 56, Size) || !InRange(OfsTags, int64(Out.NumFrames) * NumTags * 112, Size))
		{
			return false;
		}
		for (int32 F = 0; F < Out.NumFrames; ++F)
		{
			const uint8* Frame = H + OfsFrames + F * 56;
			Out.FrameBounds.Add(FBox3f(ReadVec(Frame), ReadVec(Frame + 12)));
		}
		Out.Tags.SetNum(Out.NumFrames);
		for (int32 F = 0; F < Out.NumFrames; ++F)
		{
			for (int32 T = 0; T < NumTags; ++T)
			{
				const uint8* Tag = H + OfsTags + (F * NumTags + T) * 112;
				FQLMd3Tag& Out1 = Out.Tags[F].AddDefaulted_GetRef();
				Out1.Name = ReadName(Tag, 64);
				Out1.Origin = ReadVec(Tag + 64);
				for (int32 A = 0; A < 3; ++A)
				{
					Out1.Axis[A] = ReadVec(Tag + 76 + A * 12);
				}
			}
		}
		int32 Offset = OfsSurfaces;
		for (int32 S = 0; S < NumSurfaces; ++S)
		{
			if (!InRange(Offset, 108, Size) || FMemory::Memcmp(H + Offset, "IDP3", 4) != 0)
			{
				return false;
			}
			const uint8* Surf = H + Offset;
			const int32 Frames = ReadInt(Surf + 72);
			const int32 NumShaders = ReadInt(Surf + 76);
			const int32 NumVerts = ReadInt(Surf + 80);
			const int32 NumTris = ReadInt(Surf + 84);
			const int32 OfsTris = ReadInt(Surf + 88);
			const int32 OfsShaders = ReadInt(Surf + 92);
			const int32 OfsST = ReadInt(Surf + 96);
			const int32 OfsXyz = ReadInt(Surf + 100);
			const int32 OfsEnd = ReadInt(Surf + 104);
			if (Frames != Out.NumFrames || NumVerts < 0 || NumTris < 0 || OfsEnd <= 0
				|| !InRange(int64(Offset) + OfsTris, int64(NumTris) * 12, Size) || !InRange(int64(Offset) + OfsST, int64(NumVerts) * 8, Size)
				|| !InRange(int64(Offset) + OfsXyz, int64(NumVerts) * Frames * 8, Size) || !InRange(int64(Offset) + OfsShaders, int64(NumShaders) * 68, Size))
			{
				return false;
			}
			FQLMd3Surface& Surface = Out.Surfaces.AddDefaulted_GetRef();
			Surface.Name = ReadName(Surf + 4, 64);
			Surface.Shader = NumShaders > 0 ? ReadName(Surf + OfsShaders, 64) : FString();
			for (int32 T = 0; T < NumTris * 3; ++T)
			{
				const int32 Index = ReadInt(Surf + OfsTris + T * 4);
				Surface.Indices.Add(FMath::Clamp(Index, 0, FMath::Max(NumVerts - 1, 0)));
			}
			for (int32 V = 0; V < NumVerts; ++V)
			{
				Surface.UVs.Add(FVector2f(ReadFloat(Surf + OfsST + V * 8), ReadFloat(Surf + OfsST + V * 8 + 4)));
			}
			Surface.Positions.SetNum(Frames);
			Surface.Normals.SetNum(Frames);
			for (int32 F = 0; F < Frames; ++F)
			{
				for (int32 V = 0; V < NumVerts; ++V)
				{
					const uint8* X = Surf + OfsXyz + (F * NumVerts + V) * 8;
					Surface.Positions[F].Add(FVector3f(ReadShort(X), ReadShort(X + 2), ReadShort(X + 4)) / 64.f);
					// normal packed as latitude / longitude, 8 bits each
					const float Lat = X[7] * (2.f * PI / 255.f);
					const float Lng = X[6] * (2.f * PI / 255.f);
					Surface.Normals[F].Add(FVector3f(FMath::Cos(Lat) * FMath::Sin(Lng), FMath::Sin(Lat) * FMath::Sin(Lng), FMath::Cos(Lng)));
				}
			}
			Offset += OfsEnd;
		}
		return true;
	}

	FString StripExtension(const FString& Path)
	{
		const int32 Slash = Path.Find(TEXT("/"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		const int32 Dot = Path.Find(TEXT("."), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		return Dot > Slash ? Path.Left(Dot) : Path;
	}
}

const FQLMd3Tag* FQLMd3::FindTag(const FString& TagName, int32 Frame) const
{
	if (!Tags.IsValidIndex(Frame))
	{
		return nullptr;
	}
	return Tags[Frame].FindByPredicate([&](const FQLMd3Tag& Tag) { return Tag.Name.Equals(TagName, ESearchCase::IgnoreCase); });
}

namespace
{
	TMap<FString, TSharedPtr<const FQLMd3>> SmoothCache;

	TSharedPtr<const FQLMd3> LoadFile(const FString& Key)
	{
		if (const TSharedPtr<const FQLMd3>* Found = Cache.Find(Key))
		{
			return *Found;
		}
		TSharedPtr<FQLMd3> Model;
		TArray<uint8> Data;
		if (FQLQuakeFS::Get().ReadFile(Key, Data))
		{
			Model = MakeShared<FQLMd3>();
			if (!Parse(Data, *Model))
			{
				UE_LOG(LogQL, Warning, TEXT("Quake model %s could not be read"), *Key);
				Model.Reset();
			}
		}
		Cache.Add(Key, Model);
		return Model;
	}

	// r_lodBias -3 makes the player models and the weapons smoother (not the muzzle flashes, not the hand's tags)
	bool Smoothable(const FString& Key)
	{
		return Key.StartsWith(TEXT("models/players/"))
			|| (Key.StartsWith(TEXT("models/weapons2/")) && !Key.EndsWith(TEXT("_flash.md3")) && !Key.EndsWith(TEXT("_hand.md3")));
	}
}

TSharedPtr<const FQLMd3> FQLMd3::Load(const FString& GamePath)
{
	const FString Key = GamePath.ToLower();
	if (!QLCvars::SmoothModels() || !Smoothable(Key))
	{
		return LoadFile(Key);
	}
	if (const TSharedPtr<const FQLMd3>* Found = SmoothCache.Find(Key))
	{
		return *Found;
	}
	TSharedPtr<const FQLMd3> Model = LoadFile(Key);
	if (Model.IsValid())
	{
		const double Start = FPlatformTime::Seconds();
		int32 TrisBefore = 0, TrisAfter = 0;
		for (const FQLMd3Surface& Surface : Model->Surfaces)
		{
			TrisBefore += Surface.Indices.Num() / 3;
		}
		Model = QLMd3Smooth::Subdivide(*Model, 1, Key.StartsWith(TEXT("models/weapons2/")));
		for (const FQLMd3Surface& Surface : Model->Surfaces)
		{
			TrisAfter += Surface.Indices.Num() / 3;
		}
		UE_LOG(LogQL, Display, TEXT("r_lodBias -3: %s %d -> %d triangles, %d frames (%.1f ms)"), *Key, TrisBefore, TrisAfter, Model->NumFrames,
			(FPlatformTime::Seconds() - Start) * 1000.0);
	}
	SmoothCache.Add(Key, Model);
	return Model;
}

void FQLMd3::ResetCache()
{
	Cache.Reset();
	SmoothCache.Reset();
}

namespace QLMd3
{
	FTransform TagTransform(const FQLMd3Tag& Tag)
	{
		// mirroring y: the tag's x and z axes mirror, its y axis mirrors and flips (keeps it a rotation)
		const FVector X = FromQ3(Tag.Axis[0]);
		const FVector Y = -FromQ3(Tag.Axis[1]);
		const FVector Z = FromQ3(Tag.Axis[2]);
		return FTransform(FMatrix(X, Y, Z, FromQ3(Tag.Origin)));
	}

	int32 AddToMesh(UQLMeshComponent* Mesh, const FQLMd3& Model, int32 Frame, const FTransform& Transform, UObject* MaterialOuter, float Brightness,
		const FString& ShaderOverride, double TimeOffset, TArray<FQ3Layer>* OutLayers, TArray<FQLMd3Section>* OutSections)
	{
		FQLQuakeAssets& Assets = FQLQuakeAssets::Get();
		Frame = FMath::Clamp(Frame, 0, Model.NumFrames - 1);
		int32 Added = 0;
		for (int32 SurfaceIndex = 0; SurfaceIndex < Model.Surfaces.Num(); ++SurfaceIndex)
		{
			const FQLMd3Surface& Surface = Model.Surfaces[SurfaceIndex];
			const TArray<FVector3f>& Positions = Surface.Positions[Frame];
			const TArray<FVector3f>& Normals = Surface.Normals[Frame];
			TArray<FVector> Vertices;
			TArray<FVector> VertexNormals;
			TArray<FVector2D> UV0;
			TArray<FColor> Colors;
			for (int32 V = 0; V < Positions.Num(); ++V)
			{
				Vertices.Add(Transform.TransformPosition(FromQ3(Positions[V])) * QL::UnitScale);
				VertexNormals.Add(Transform.TransformVectorNoScale(FromQ3(Normals[V])).GetSafeNormal());
				UV0.Add(FVector2D(Surface.UVs[V].X, Surface.UVs[V].Y));
				Colors.Add(FColor::White);
			}
			// the y mirror flips the winding; front faces must look along the vertex normals
			TArray<int32> Indices;
			for (int32 K = 0; K + 2 < Surface.Indices.Num(); K += 3)
			{
				const int32 A = Surface.Indices[K], B = Surface.Indices[K + 1], C = Surface.Indices[K + 2];
				const FVector Geometric = FVector::CrossProduct(Vertices[B] - Vertices[A], Vertices[C] - Vertices[A]);
				const FVector Wanted = VertexNormals[A] + VertexNormals[B] + VertexNormals[C];
				if (FVector::DotProduct(Geometric, Wanted) > 0.0)
				{
					Indices.Append({ A, C, B });
				}
				else
				{
					Indices.Append({ A, B, C });
				}
			}
			FQ3Shader Shader = Assets.FindShader(!ShaderOverride.IsEmpty() ? ShaderOverride : Surface.Shader.IsEmpty() ? Surface.Name : StripExtension(Surface.Shader));
			if (ShaderOverride.IsEmpty() && !Shader.bFromScript && Shader.Layers.Num() > 0)
			{
				Shader.Layers[0].Image = Surface.Shader; // the file name as written in the model
			}
			// each shader stage as its own section, lifted a hair off the one below
			for (int32 Layer = 0; Layer < FMath::Max(Shader.Layers.Num(), 1); ++Layer)
			{
				TArray<FVector> Lifted = Vertices;
				for (int32 V = 0; V < Lifted.Num() && Layer > 0; ++V)
				{
					Lifted[V] += VertexNormals[V] * (0.05 * Layer * QL::UnitScale);
				}
				const int32 Section = Mesh->GetNumSections();
				Mesh->CreateMeshSection(Section, Lifted, Indices, VertexNormals, UV0, Colors, TArray<FProcMeshTangent>(), false);
				Mesh->SetMaterial(Section, Shader.Layers.IsValidIndex(Layer)
					? Assets.MakeLayerMaterial(MaterialOuter, Shader.Layers[Layer], nullptr, Brightness, TimeOffset)
					: Assets.MakeMaterial(MaterialOuter, Shader, nullptr, Brightness));
				if (OutLayers)
				{
					OutLayers->Add(Shader.Layers.IsValidIndex(Layer) ? Shader.Layers[Layer] : FQ3Layer());
				}
				if (OutSections)
				{
					// Quake III lights models without a shader script by the grid, scripts with rgbGen lightingDiffuse
					const bool bLit = !Shader.bFromScript || (Shader.Layers.IsValidIndex(Layer) && Shader.Layers[Layer].bLightingDiffuse);
					OutSections->Add({ Section, SurfaceIndex, 0.05f * Layer, bLit, Transform.GetRotation(), Frame });
				}
				++Added;
			}
		}
		return Added;
	}

	TMap<FString, FString> LoadSkin(const FString& GamePath)
	{
		TMap<FString, FString> Skin;
		TArray<uint8> Data;
		if (!FQLQuakeFS::Get().ReadFile(GamePath.ToLower(), Data))
		{
			return Skin;
		}
		FString Text;
		FFileHelper::BufferToString(Text, Data.GetData(), Data.Num());
		TArray<FString> Lines;
		Text.ParseIntoArrayLines(Lines);
		for (const FString& Line : Lines)
		{
			FString Surface, Shader;
			if (Line.Split(TEXT(","), &Surface, &Shader))
			{
				Surface.TrimStartAndEndInline();
				Shader.TrimStartAndEndInline();
				if (!Surface.IsEmpty() && !Surface.StartsWith(TEXT("tag_")))
				{
					Skin.Add(Surface.ToLower(), Shader);
				}
			}
		}
		return Skin;
	}

	int32 AddAnimated(UQLMeshComponent* Mesh, const FQLMd3& Model, const TMap<FString, FString>& Skin, UObject* MaterialOuter,
		float Brightness, TArray<FQLMd3Section>& OutSections)
	{
		FQLQuakeAssets& Assets = FQLQuakeAssets::Get();
		int32 Added = 0;
		for (int32 SurfaceIndex = 0; SurfaceIndex < Model.Surfaces.Num(); ++SurfaceIndex)
		{
			const FQLMd3Surface& Surface = Model.Surfaces[SurfaceIndex];
			FString ShaderPath = Surface.Shader;
			if (const FString* FromSkin = Skin.Find(Surface.Name.ToLower()))
			{
				ShaderPath = *FromSkin;
			}
			if (ShaderPath.IsEmpty() || ShaderPath.Equals(TEXT("nodraw"), ESearchCase::IgnoreCase))
			{
				continue;
			}
			TArray<FVector> Vertices;
			TArray<FVector> Normals;
			TArray<FVector2D> UV0;
			TArray<FColor> Colors;
			for (int32 V = 0; V < Surface.Positions[0].Num(); ++V)
			{
				Vertices.Add(FromQ3(Surface.Positions[0][V]) * QL::UnitScale);
				Normals.Add(FromQ3(Surface.Normals[0][V]).GetSafeNormal());
				UV0.Add(FVector2D(Surface.UVs[V].X, Surface.UVs[V].Y));
				Colors.Add(FColor::White);
			}
			// the y mirror flips the winding; front faces must look along the vertex normals
			TArray<int32> Indices;
			for (int32 K = 0; K + 2 < Surface.Indices.Num(); K += 3)
			{
				const int32 A = Surface.Indices[K], B = Surface.Indices[K + 1], C = Surface.Indices[K + 2];
				const FVector Geometric = FVector::CrossProduct(Vertices[B] - Vertices[A], Vertices[C] - Vertices[A]);
				const bool bFlip = FVector::DotProduct(Geometric, Normals[A] + Normals[B] + Normals[C]) > 0.0;
				Indices.Append(bFlip ? TArray<int32>{ A, C, B } : TArray<int32>{ A, B, C });
			}
			FQ3Shader Shader = Assets.FindShader(StripExtension(ShaderPath));
			if (!Shader.bFromScript && Shader.Layers.Num() > 0)
			{
				Shader.Layers[0].Image = ShaderPath;
			}
			for (int32 Layer = 0; Layer < FMath::Max(Shader.Layers.Num(), 1); ++Layer)
			{
				const int32 Section = Mesh->GetNumSections();
				Mesh->CreateMeshSection(Section, Vertices, Indices, Normals, UV0, Colors, TArray<FProcMeshTangent>(), false);
				Mesh->SetMaterial(Section, Shader.Layers.IsValidIndex(Layer)
					? Assets.MakeLayerMaterial(MaterialOuter, Shader.Layers[Layer], nullptr, Brightness)
					: Assets.MakeMaterial(MaterialOuter, Shader, nullptr, Brightness));
				// Quake III lights models without a shader script by the grid, scripts with rgbGen lightingDiffuse
				const bool bLit = !Shader.bFromScript || (Shader.Layers.IsValidIndex(Layer) && Shader.Layers[Layer].bLightingDiffuse);
				FQLMd3Section& NewSection = OutSections.Add_GetRef({ Section, SurfaceIndex, 0.05f * Layer, bLit });
				if (Shader.Layers.IsValidIndex(Layer))
				{
					NewSection.bEntityColor = Shader.Layers[Layer].bEntityColor;
					NewSection.bHeadTexture = StripExtension(Shader.Layers[Layer].Image).ToLower().EndsWith(TEXT("_h"));
				}
				++Added;
			}
		}
		return Added;
	}

	void UpdateFrame(UQLMeshComponent* Mesh, const FQLMd3& Model, const TArray<FQLMd3Section>& Sections, int32 A, int32 B, float Lerp,
		const FQLModelLight* Light)
	{
		const FQuat ToWorld = Mesh->GetComponentQuat();
		TArray<FColor> Lit;
		A = FMath::Clamp(A, 0, Model.NumFrames - 1);
		B = FMath::Clamp(B, 0, Model.NumFrames - 1);
		TArray<FVector> Vertices;
		TArray<FVector> Normals;
		const TArray<FVector2D> NoUV;
		const TArray<FColor> NoColors;
		const TArray<FProcMeshTangent> NoTangents;
		int32 LastSurface = -1;
		for (const FQLMd3Section& Ref : Sections)
		{
			const FQLMd3Surface& Surface = Model.Surfaces[Ref.Surface];
			if (Ref.Surface != LastSurface)
			{
				// the layers of one surface share the blended frame
				LastSurface = Ref.Surface;
				const TArray<FVector3f>& PA = Surface.Positions[A];
				const TArray<FVector3f>& PB = Surface.Positions[B];
				const TArray<FVector3f>& NA = Surface.Normals[A];
				const TArray<FVector3f>& NB = Surface.Normals[B];
				Vertices.SetNumUninitialized(PA.Num());
				Normals.SetNumUninitialized(PA.Num());
				for (int32 V = 0; V < PA.Num(); ++V)
				{
					Vertices[V] = FromQ3(FMath::Lerp(PA[V], PB[V], Lerp)) * QL::UnitScale;
					Normals[V] = FromQ3(FMath::Lerp(NA[V], NB[V], Lerp)).GetSafeNormal();
				}
				Lit.Reset();
			}
			// lit layers: the vertex colors from the light grid (shared by the layers of the surface)
			const TArray<FColor>* Colors = &NoColors;
			if (Light && Ref.bLit)
			{
				if (Lit.Num() != Normals.Num())
				{
					Lit.SetNumUninitialized(Normals.Num());
					for (int32 V = 0; V < Normals.Num(); ++V)
					{
						Lit[V] = FQLLightGrid::Shade(*Light, ToWorld.RotateVector(Normals[V]));
					}
				}
				Colors = &Lit;
			}
			if (Ref.Lift > 0.f)
			{
				TArray<FVector> Lifted = Vertices;
				for (int32 V = 0; V < Lifted.Num(); ++V)
				{
					Lifted[V] += Normals[V] * (Ref.Lift * QL::UnitScale);
				}
				Mesh->UpdateMeshSection(Ref.Section, Lifted, Normals, NoUV, *Colors, NoTangents);
			}
			else
			{
				Mesh->UpdateMeshSection(Ref.Section, Vertices, Normals, NoUV, *Colors, NoTangents);
			}
		}
	}

	void ApplyLight(UQLMeshComponent* Mesh, const FQLMd3& Model, const TArray<FQLMd3Section>& Sections, const FQLModelLight& Light)
	{
		// only the colors change, and only they are sent
		const FQuat ToWorld = Mesh->GetComponentQuat();
		TArray<FColor> Colors;
		for (const FQLMd3Section& Ref : Sections)
		{
			if (!Ref.bLit || !Model.Surfaces.IsValidIndex(Ref.Surface))
			{
				continue;
			}
			const FProcMeshSection* Section = Mesh->GetProcMeshSection(Ref.Section);
			const TArray<FVector3f>& Normals = Model.Surfaces[Ref.Surface].Normals[FMath::Clamp(Ref.Frame, 0, Model.NumFrames - 1)];
			if (!Section || Section->ProcVertexBuffer.Num() != Normals.Num())
			{
				continue;
			}
			const FQuat Rotation = ToWorld * Ref.Rotation;
			Colors.SetNumUninitialized(Normals.Num());
			bool bChanged = false;
			for (int32 V = 0; V < Normals.Num(); ++V)
			{
				Colors[V] = FQLLightGrid::Shade(Light, Rotation.RotateVector(FromQ3(Normals[V]).GetSafeNormal()));
				bChanged |= Colors[V] != Section->ProcVertexBuffer[V].Color;
			}
			if (bChanged)
			{
				Mesh->UpdateMeshSectionColors(Ref.Section, Colors);
			}
		}
	}

	bool LerpTag(const FQLMd3& Model, const FString& TagName, int32 A, int32 B, float Lerp, FTransform& Out)
	{
		const FQLMd3Tag* TA = Model.FindTag(TagName, FMath::Clamp(A, 0, Model.NumFrames - 1));
		const FQLMd3Tag* TB = Model.FindTag(TagName, FMath::Clamp(B, 0, Model.NumFrames - 1));
		if (!TA || !TB)
		{
			return false;
		}
		FQLMd3Tag Blend;
		Blend.Origin = FMath::Lerp(TA->Origin, TB->Origin, Lerp);
		// blend the axes and make them orthonormal again
		const FVector3f X = FMath::Lerp(TA->Axis[0], TB->Axis[0], Lerp).GetSafeNormal();
		FVector3f Z = FMath::Lerp(TA->Axis[2], TB->Axis[2], Lerp);
		FVector3f Y = (Z ^ X).GetSafeNormal();
		Z = (X ^ Y).GetSafeNormal();
		Blend.Axis[0] = X;
		Blend.Axis[1] = Y;
		Blend.Axis[2] = Z;
		Out = TagTransform(Blend);
		return true;
	}
}
