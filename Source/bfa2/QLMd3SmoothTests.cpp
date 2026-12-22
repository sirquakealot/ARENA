// r_lodBias -3 (QLMd3Smooth): every player and weapon model of Quake Live subdivided once must keep its corners and its
// tags in every frame, get exactly 4 times the triangles and open no gaps: the open edges of the mesh welded by position
// at most double (each one is split in two), a crack would add more. Also logs how far the new points move off the old
// flat triangles. Needs Quake Live (pak00.pk3).
// Run: UnrealEditor-Cmd.exe bfa2.uproject -ExecCmds="Automation RunTests QL.Models.Smooth;Quit" -unattended -nullrhi -nosound

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/IConsoleManager.h"
#include "QLMeshComponent.h"
#include "QLLightGrid.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLMd3.h"
#include "QLMd3Smooth.h"
#include "QLQuakeFS.h"

namespace QLSmoothTest
{
	uint64 PairKey(int32 X, int32 Y)
	{
		return (uint64(uint32(FMath::Min(X, Y))) << 32) | uint64(uint32(FMath::Max(X, Y)));
	}

	// edges used by exactly one triangle, the vertices welded by their position in Frame
	int32 OpenEdges(const FQLMd3Surface& S, int32 Frame)
	{
		TMap<FIntVector, int32> Ids;
		TArray<int32> Id;
		for (const FVector3f& P : S.Positions[Frame])
		{
			const FIntVector Key(FMath::RoundToInt32(P.X * 4096.f), FMath::RoundToInt32(P.Y * 4096.f), FMath::RoundToInt32(P.Z * 4096.f));
			const int32* Found = Ids.Find(Key);
			Id.Add(Found ? *Found : Ids.Add(Key, Ids.Num()));
		}
		TMap<uint64, int32> Uses;
		for (int32 K = 0; K + 2 < S.Indices.Num(); K += 3)
		{
			for (int32 E = 0; E < 3; ++E)
			{
				const int32 A = Id[S.Indices[K + E]], B = Id[S.Indices[K + (E + 1) % 3]];
				if (A != B)
				{
					++Uses.FindOrAdd(PairKey(A, B));
				}
			}
		}
		int32 Open = 0;
		for (const TPair<uint64, int32>& Use : Uses)
		{
			Open += Use.Value == 1 ? 1 : 0;
		}
		return Open;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FQLMd3SmoothTest, "QL.Models.Smooth", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FQLMd3SmoothTest::RunTest(const FString& Parameters)
{
	using namespace QLSmoothTest;
	if (!FQLQuakeFS::Get().HasQuakeLiveFiles())
	{
		AddInfo(TEXT("no Quake Live files: skipped"));
		return true;
	}
	IConsoleVariable* LodBias = IConsoleManager::Get().FindConsoleVariable(TEXT("r_lodBias"));
	const int32 OldBias = LodBias ? LodBias->GetInt() : -2;
	if (LodBias)
	{
		LodBias->Set(-2, ECVF_SetByCode);
	}

	TArray<FString> Paths = FQLQuakeFS::Get().List(TEXT("models/players"), TEXT(".md3"));
	Paths.Append(FQLQuakeFS::Get().List(TEXT("models/weapons2"), TEXT(".md3")));
	int32 Models = 0, Failed = 0, Logged = 0;
	int64 TrisBefore = 0, TrisAfter = 0;
	double MaxMs = 0.0, MaxBulge = 0.0;
	FString SlowestModel, MostBulged;
	for (const FString& Path : Paths)
	{
		const FString Lower = Path.ToLower();
		if (Lower.EndsWith(TEXT("_flash.md3")) || Lower.EndsWith(TEXT("_hand.md3")))
		{
			continue;
		}
		const TSharedPtr<const FQLMd3> Base = FQLMd3::Load(Lower);
		if (!Base.IsValid())
		{
			continue;
		}
		const double Start = FPlatformTime::Seconds();
		const TSharedPtr<FQLMd3> Smooth = QLMd3Smooth::Subdivide(*Base, 1, Lower.StartsWith(TEXT("models/weapons2/")));
		const double Ms = (FPlatformTime::Seconds() - Start) * 1000.0;
		if (Ms > MaxMs)
		{
			MaxMs = Ms;
			SlowestModel = Lower;
		}
		++Models;
		FString Problem;
		if (Smooth->NumFrames != Base->NumFrames || Smooth->Surfaces.Num() != Base->Surfaces.Num() || Smooth->Tags.Num() != Base->Tags.Num())
		{
			Problem = TEXT("frames / surfaces / tags changed");
		}
		for (int32 F = 0; F < Base->Tags.Num() && Problem.IsEmpty(); ++F)
		{
			for (int32 T = 0; T < Base->Tags[F].Num() && Problem.IsEmpty(); ++T)
			{
				if (Base->Tags[F][T].Origin != Smooth->Tags[F][T].Origin || Base->Tags[F][T].Axis[0] != Smooth->Tags[F][T].Axis[0])
				{
					Problem = FString::Printf(TEXT("tag %s moved in frame %d"), *Base->Tags[F][T].Name, F);
				}
			}
		}
		for (int32 S = 0; S < Base->Surfaces.Num() && Problem.IsEmpty(); ++S)
		{
			const FQLMd3Surface& A = Base->Surfaces[S];
			const FQLMd3Surface& B = Smooth->Surfaces[S];
			TrisBefore += A.Indices.Num() / 3;
			TrisAfter += B.Indices.Num() / 3;
			if (B.Indices.Num() != A.Indices.Num() * 4)
			{
				Problem = FString::Printf(TEXT("surface %s: %d triangles, wanted %d"), *A.Name, B.Indices.Num() / 3, A.Indices.Num() * 4 / 3);
				break;
			}
			for (int32 F = 0; F < A.Positions.Num() && Problem.IsEmpty(); ++F)
			{
				for (int32 V = 0; V < A.Positions[F].Num(); ++V)
				{
					if (A.Positions[F][V] != B.Positions[F][V] || A.Normals[F][V] != B.Normals[F][V])
					{
						Problem = FString::Printf(TEXT("surface %s: corner %d moved in frame %d"), *A.Name, V, F);
						break;
					}
				}
			}
			// gaps: first, middle and last frame
			for (const int32 F : { 0, A.Positions.Num() / 2, A.Positions.Num() - 1 })
			{
				const int32 OpenA = OpenEdges(A, F);
				const int32 OpenB = OpenEdges(B, F);
				// (fewer is fine: copies one grid step apart now share their new point and close that seam)
				if (Problem.IsEmpty() && OpenB > 2 * OpenA)
				{
					Problem = FString::Printf(TEXT("surface %s frame %d: %d open edges, at most %d wanted (a gap)"), *A.Name, F, OpenB, 2 * OpenA);
				}
			}
			// how far the new points left the old flat triangle (relative to the edge), frame 0
			const int32 NumOld = A.UVs.Num();
			for (int32 K = 0; K + 11 < B.Indices.Num(); K += 12)
			{
				// the first of the four triangles is (a, ab, ca): ab is the new point of the edge a-b
				const int32 Va = B.Indices[K], Vb = B.Indices[K + 4], Vab = B.Indices[K + 1];
				if (Vab < NumOld)
				{
					continue;
				}
				const FVector3f& Pa = B.Positions[0][Va];
				const FVector3f& Pb = B.Positions[0][Vb];
				const double Len = (Pb - Pa).Size();
				if (Len > 0.5)
				{
					const double Bulge = (B.Positions[0][Vab] - (Pa + Pb) * 0.5f).Size() / Len;
					if (Bulge > MaxBulge)
					{
						MaxBulge = Bulge;
						MostBulged = FString::Printf(TEXT("%s %s"), *Lower, *A.Name);
					}
				}
			}
		}
		if (!Problem.IsEmpty())
		{
			++Failed;
			if (Logged++ < 10)
			{
				AddError(FString::Printf(TEXT("%s: %s"), *Lower, *Problem));
				UE_LOG(LogQL, Display, TEXT("FAIL QL.Models.Smooth %s: %s"), *Lower, *Problem);
			}
		}
	}
	TestTrue(TEXT("Quake Live has player and weapon models"), Models > 20);

	// how far the new points move (Quake units) on the weapons, per surface: weapons are seen up close
	for (const FString& Path : Paths)
	{
		const FString Lower = Path.ToLower();
		if (!Lower.StartsWith(TEXT("models/weapons2/")) || Lower.EndsWith(TEXT("_flash.md3")) || Lower.EndsWith(TEXT("_hand.md3")))
		{
			continue;
		}
		const TSharedPtr<const FQLMd3> Base = FQLMd3::Load(Lower);
		if (!Base.IsValid())
		{
			continue;
		}
		const TSharedPtr<FQLMd3> Smooth = QLMd3Smooth::Subdivide(*Base, 1, true);
		for (int32 S = 0; S < Smooth->Surfaces.Num(); ++S)
		{
			const FQLMd3Surface& B = Smooth->Surfaces[S];
			double Max = 0.0, Sum = 0.0;
			int32 Count = 0;
			FString Where;
			for (int32 K = 0; K + 11 < B.Indices.Num(); K += 12)
			{
				const int32 Va = B.Indices[K], Vb = B.Indices[K + 4], Vab = B.Indices[K + 1];
				const FVector3f Mid = (B.Positions[0][Va] + B.Positions[0][Vb]) * 0.5f;
				const double Off = (B.Positions[0][Vab] - Mid).Size();
				Sum += Off;
				++Count;
				if (Off > Max)
				{
					Max = Off;
					Where = FString::Printf(TEXT("edge %.1f u long at (%.1f %.1f %.1f)"), (B.Positions[0][Vb] - B.Positions[0][Va]).Size(), Mid.X, Mid.Y, Mid.Z);
				}
			}
			UE_LOG(LogQL, Display, TEXT("QL.Models.Smooth offsets %s %s: %d triangles, max %.2f u (%s), mean %.3f u"), *Lower, *B.Name,
				Base->Surfaces[S].Indices.Num() / 3, Max, *Where, Count > 0 ? Sum / Count : 0.0);
		}
	}

	// the cvar path: r_lodBias -3 hands out the smoother copy, -2 the file itself again
	if (LodBias)
	{
		const FString Probe = TEXT("models/weapons2/railgun/railgun.md3");
		const TSharedPtr<const FQLMd3> Plain = FQLMd3::Load(Probe);
		LodBias->Set(-3, ECVF_SetByCode);
		const TSharedPtr<const FQLMd3> Finer = FQLMd3::Load(Probe);
		LodBias->Set(-2, ECVF_SetByCode);
		const TSharedPtr<const FQLMd3> Again = FQLMd3::Load(Probe);
		TestTrue(TEXT("r_lodBias -3 loads the smoother railgun"), Plain.IsValid() && Finer.IsValid() && Finer != Plain
			&& Finer->Surfaces.Num() > 0 && Finer->Surfaces[0].Indices.Num() == Plain->Surfaces[0].Indices.Num() * 4);
		TestTrue(TEXT("r_lodBias -2 loads the file again"), Again == Plain);
		LodBias->Set(OldBias, ECVF_SetByCode);
	}

	// the price per frame: one animated player (lower + upper + head of sarge, lit) moved to a new blended frame,
	// as UQLPlayerModelComponent does every frame for every player; game thread only (no render thread here)
	for (const bool bSmooth : { false, true })
	{
		double Us = 0.0;
		int32 Vertices = 0;
		for (const TCHAR* Part : { TEXT("lower"), TEXT("upper"), TEXT("head") })
		{
			const TSharedPtr<const FQLMd3> Base = FQLMd3::Load(FString::Printf(TEXT("models/players/sarge/%s.md3"), Part));
			if (!Base.IsValid())
			{
				continue;
			}
			const TSharedPtr<const FQLMd3> Model = bSmooth ? TSharedPtr<const FQLMd3>(QLMd3Smooth::Subdivide(*Base, 1)) : Base;
			UQLMeshComponent* Mesh = NewObject<UQLMeshComponent>(GetTransientPackage());
			TArray<FQLMd3Section> Sections;
			QLMd3::AddAnimated(Mesh, *Model, QLMd3::LoadSkin(FString::Printf(TEXT("models/players/sarge/%s_default.skin"), Part)), Mesh, 1.f, Sections);
			for (const FQLMd3Section& Section : Sections)
			{
				Vertices += Model->Surfaces[Section.Surface].UVs.Num();
			}
			const FQLModelLight Light;
			constexpr int32 Rounds = 400;
			const double Start = FPlatformTime::Seconds();
			for (int32 R = 0; R < Rounds; ++R)
			{
				const int32 Frame = R % FMath::Max(Model->NumFrames - 1, 1);
				QLMd3::UpdateFrame(Mesh, *Model, Sections, Frame, Frame + 1, 0.37f, &Light);
			}
			Us += (FPlatformTime::Seconds() - Start) * 1e6 / Rounds;
		}
		UE_LOG(LogQL, Display, TEXT("QL.Models.Smooth cost r_lodBias %s: one player %.0f us per frame (%d vertices in its sections), 11 players %.2f ms"),
			bSmooth ? TEXT("-3") : TEXT("-2"), Us, Vertices, Us * 11.0 / 1000.0);
	}

	UE_LOG(LogQL, Display, TEXT("%s QL.Models.Smooth: %d models, %d failed, %lld -> %lld triangles, slowest %.1f ms (%s), largest bulge %.3f of the edge (%s)"),
		Failed == 0 ? TEXT("PASS") : TEXT("FAIL"), Models, Failed, TrisBefore, TrisAfter, MaxMs, *SlowestModel, MaxBulge, *MostBulged);
	return Failed == 0;
}

#endif
