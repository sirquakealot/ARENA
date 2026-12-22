#include "QLQuakeAssets.h"

#include "Engine/Texture2D.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Containers/Ticker.h"
#include "Engine/World.h"
#include "Misc/FileHelper.h"
#include "Modules/ModuleManager.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLQuakeFS.h"
#include "TextureResource.h"
#include "UObject/Package.h"

namespace
{
	struct FToken
	{
		FString Text;
		int32 Line = 0;
	};

	// Quake shader script tokens: whitespace separated, // and /* */ comments, braces on their own, "quoted".
	void Tokenize(const FString& Source, TArray<FToken>& Out)
	{
		const TCHAR* P = *Source;
		int32 Line = 0;
		while (*P)
		{
			if (*P == TEXT('\n'))
			{
				++Line;
				++P;
				continue;
			}
			if (FChar::IsWhitespace(*P))
			{
				++P;
				continue;
			}
			if (P[0] == TEXT('/') && P[1] == TEXT('/'))
			{
				while (*P && *P != TEXT('\n'))
				{
					++P;
				}
				continue;
			}
			if (P[0] == TEXT('/') && P[1] == TEXT('*'))
			{
				P += 2;
				while (*P && !(P[0] == TEXT('*') && P[1] == TEXT('/')))
				{
					Line += *P == TEXT('\n') ? 1 : 0;
					++P;
				}
				P += *P ? 2 : 0;
				continue;
			}
			FToken& Token = Out.AddDefaulted_GetRef();
			Token.Line = Line;
			if (*P == TEXT('{') || *P == TEXT('}'))
			{
				Token.Text = FString(1, P);
				++P;
				continue;
			}
			if (*P == TEXT('"'))
			{
				++P;
				const TCHAR* Start = P;
				while (*P && *P != TEXT('"') && *P != TEXT('\n'))
				{
					++P;
				}
				Token.Text = FString(static_cast<int32>(P - Start), Start);
				P += *P == TEXT('"') ? 1 : 0;
				continue;
			}
			const TCHAR* Start = P;
			while (*P && !FChar::IsWhitespace(*P) && *P != TEXT('{') && *P != TEXT('}'))
			{
				++P;
			}
			Token.Text = FString(static_cast<int32>(P - Start), Start);
		}
	}

	enum class EStageBlend : uint8 { None, Add, Blend, Filter, Darken };

	struct FStage
	{
		FString Image;
		bool bLightmap = false;
		bool bClamp = false;
		bool bAlphaTest = false;
		bool bVertexColor = false;
		bool bIdentity = false;    // rgbGen identity / identityLighting
		bool bEnvironment = false; // tcGen environment: a reflection, not the surface's own image
		EStageBlend Blend = EStageBlend::None;
		FVector2f Scale = FVector2f(1.f, 1.f);
		FVector2f Scroll = FVector2f::ZeroVector;
		float Rotate = 0.f;
		float WaveBase = 1.f, WaveAmp = 0.f, WavePhase = 0.f, WaveFreq = 0.f;
		uint8 WaveForm = 0;
		bool bAlphaWave = false;
		bool bEntityColor = false;
		bool bLightingDiffuse = false;
		TArray<FString> AnimFrames;
		float AnimFps = 0.f;
		bool bStretch = false;
		float StretchBase = 1.f, StretchAmp = 0.f, StretchPhase = 0.f, StretchFreq = 0.f;
		uint8 StretchForm = 0;
	};

	uint8 ParseWaveForm(const FString& Name)
	{
		if (Name == TEXT("triangle")) { return 1; }
		if (Name == TEXT("square")) { return 2; }
		if (Name == TEXT("sawtooth")) { return 3; }
		if (Name == TEXT("inversesawtooth")) { return 4; }
		return 0; // sin, noise
	}

	// "<func> <base> <amp> <phase> <freq>" starting at Words[First]
	void ParseWave(const TArray<FString>& Words, int32 First, FStage& Stage)
	{
		if (Words.Num() <= First + 4)
		{
			return;
		}
		Stage.WaveForm = ParseWaveForm(Words[First]);
		Stage.WaveBase = FCString::Atof(*Words[First + 1]);
		// noise drawn as a gentle flicker
		Stage.WaveAmp = Words[First] == TEXT("noise") ? FCString::Atof(*Words[First + 2]) * 0.3f : FCString::Atof(*Words[First + 2]);
		Stage.WavePhase = FCString::Atof(*Words[First + 3]);
		Stage.WaveFreq = FCString::Atof(*Words[First + 4]);
	}

	EStageBlend ParseBlend(const TArray<FString>& Args)
	{
		if (Args.Num() == 1)
		{
			if (Args[0] == TEXT("add")) { return EStageBlend::Add; }
			if (Args[0] == TEXT("filter")) { return EStageBlend::Filter; }
			if (Args[0] == TEXT("blend")) { return EStageBlend::Blend; }
			return EStageBlend::None;
		}
		if (Args.Num() < 2)
		{
			return EStageBlend::None;
		}
		const FString& Src = Args[0];
		const FString& Dst = Args[1];
		if (Src == TEXT("gl_one") && Dst == TEXT("gl_zero")) { return EStageBlend::None; }
		if (Dst == TEXT("gl_one")) { return EStageBlend::Add; }
		if ((Src == TEXT("gl_dst_color") && Dst == TEXT("gl_zero")) || (Src == TEXT("gl_zero") && Dst == TEXT("gl_src_color"))) { return EStageBlend::Filter; }
		if (Src == TEXT("gl_zero") && Dst == TEXT("gl_one_minus_src_color")) { return EStageBlend::Darken; }
		return EStageBlend::Blend;
	}

	FString StripExtension(const FString& Path)
	{
		const int32 Slash = Path.Find(TEXT("/"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		const int32 Dot = Path.Find(TEXT("."), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		return Dot > Slash ? Path.Left(Dot) : Path;
	}

	FString SanitizeName(const FString& Name)
	{
		FString Out = TEXT("Q3_");
		for (TCHAR C : Name)
		{
			Out.AppendChar(FChar::IsAlnum(C) ? C : TEXT('_'));
		}
		return Out.Left(120);
	}
}

FQLQuakeAssets& FQLQuakeAssets::Get()
{
	static FQLQuakeAssets Instance;
	return Instance;
}

void FQLQuakeAssets::Reset()
{
	bShadersParsed = false;
	Shaders.Reset();
	ResetImages();
}

void FQLQuakeAssets::ResetImages()
{
	Images.Reset();
	MissingImages.Reset();
}

// -------------------------------------------------------------------------------------------------
// Shader scripts

void FQLQuakeAssets::ParseShaderScripts()
{
	if (bShadersParsed)
	{
		return;
	}
	bShadersParsed = true;
	const TArray<FString> Scripts = FQLQuakeFS::Get().List(TEXT("scripts"), TEXT(".shader"));
	for (const FString& Script : Scripts)
	{
		TArray<uint8> Data;
		if (FQLQuakeFS::Get().ReadFile(Script, Data))
		{
			FString Text;
			FFileHelper::BufferToString(Text, Data.GetData(), Data.Num());
			ParseShaderText(Text);
		}
	}
	UE_LOG(LogQL, Display, TEXT("Quake shaders: %d from %d scripts"), Shaders.Num(), Scripts.Num());
}

void FQLQuakeAssets::ParseShaderText(const FString& Text)
{
	TArray<FToken> T;
	Tokenize(Text, T);
	int32 I = 0;
	const int32 N = T.Num();

	// the tokens of the current line, stopping at a brace
	auto ReadLine = [&](TArray<FString>& Words)
	{
		Words.Reset();
		const int32 Line = T[I].Line;
		while (I < N && T[I].Line == Line && T[I].Text != TEXT("{") && T[I].Text != TEXT("}"))
		{
			Words.Add(T[I].Text.ToLower());
			++I;
		}
	};

	TArray<FString> Words;
	while (I < N)
	{
		const FString Name = T[I].Text.ToLower();
		++I;
		if (Name == TEXT("{") || Name == TEXT("}") || I >= N || T[I].Text != TEXT("{"))
		{
			continue;
		}
		++I; // {

		FQ3Shader Shader;
		Shader.Name = Name;
		Shader.bFromScript = true;
		TArray<FStage> Stages;
		while (I < N && T[I].Text != TEXT("}"))
		{
			if (T[I].Text == TEXT("{"))
			{
				++I;
				FStage& Stage = Stages.AddDefaulted_GetRef();
				while (I < N && T[I].Text != TEXT("}"))
				{
					if (T[I].Text == TEXT("{"))
					{
						++I; // malformed, skip
						continue;
					}
					ReadLine(Words);
					if (Words.Num() == 0)
					{
						continue;
					}
					const FString& Key = Words[0];
					if ((Key == TEXT("map") || Key == TEXT("clampmap")) && Words.Num() > 1)
					{
						if (Words[1] == TEXT("$lightmap"))
						{
							Stage.bLightmap = true;
						}
						else if (!Words[1].StartsWith(TEXT("$")) && !Words[1].StartsWith(TEXT("*")))
						{
							Stage.Image = Words[1];
							Stage.bClamp = Key == TEXT("clampmap");
						}
					}
					else if (Key == TEXT("animmap") && Words.Num() > 2)
					{
						Stage.Image = Words[2];
						Stage.AnimFps = FCString::Atof(*Words[1]);
						for (int32 Frame = 2; Frame < Words.Num() && Stage.AnimFrames.Num() < 8; ++Frame)
						{
							Stage.AnimFrames.Add(Words[Frame]);
						}
					}
					else if (Key == TEXT("blendfunc"))
					{
						Words.RemoveAt(0);
						Stage.Blend = ParseBlend(Words);
					}
					else if (Key == TEXT("alphafunc"))
					{
						Stage.bAlphaTest = true;
					}
					else if (Key == TEXT("tcgen") && Words.Num() > 1)
					{
						Stage.bEnvironment = Words[1] == TEXT("environment");
					}
					else if (Key == TEXT("rgbgen") && Words.Num() > 1)
					{
						Stage.bVertexColor = Words[1] == TEXT("vertex") || Words[1] == TEXT("exactvertex");
						Stage.bIdentity = Words[1] == TEXT("identity") || Words[1] == TEXT("identitylighting");
						Stage.bEntityColor |= Stage.bVertexColor || Words[1] == TEXT("entity");
						Stage.bLightingDiffuse = Words[1] == TEXT("lightingdiffuse");
						if (Words[1] == TEXT("wave"))
						{
							ParseWave(Words, 2, Stage);
							Stage.bAlphaWave = false;
						}
					}
					else if (Key == TEXT("alphagen") && Words.Num() > 1)
					{
						Stage.bEntityColor |= Words[1] == TEXT("vertex") || Words[1] == TEXT("entity");
						if (Words[1] == TEXT("wave") && Stage.WaveAmp == 0.f)
						{
							ParseWave(Words, 2, Stage);
							Stage.bAlphaWave = true;
						}
					}
					else if (Key == TEXT("tcmod") && Words.Num() > 2)
					{
						if (Words[1] == TEXT("scale") && Words.Num() > 3)
						{
							Stage.Scale.X *= FCString::Atof(*Words[2]);
							Stage.Scale.Y *= FCString::Atof(*Words[3]);
						}
						else if (Words[1] == TEXT("scroll") && Words.Num() > 3)
						{
							Stage.Scroll.X += FCString::Atof(*Words[2]);
							Stage.Scroll.Y += FCString::Atof(*Words[3]);
						}
						else if (Words[1] == TEXT("rotate"))
						{
							Stage.Rotate += FCString::Atof(*Words[2]);
						}
						else if (Words[1] == TEXT("stretch") && Words.Num() > 6)
						{
							Stage.bStretch = true;
							Stage.StretchForm = ParseWaveForm(Words[2]);
							Stage.StretchBase = FCString::Atof(*Words[3]);
							Stage.StretchAmp = FCString::Atof(*Words[4]);
							Stage.StretchPhase = FCString::Atof(*Words[5]);
							Stage.StretchFreq = FCString::Atof(*Words[6]);
						}
					}
				}
				++I; // }
				continue;
			}
			ReadLine(Words);
			if (Words.Num() == 0)
			{
				continue;
			}
			const FString& Key = Words[0];
			if (Key == TEXT("surfaceparm") && Words.Num() > 1)
			{
				Shader.bNoDraw |= Words[1] == TEXT("nodraw");
				Shader.bSky |= Words[1] == TEXT("sky");
			}
			else if (Key == TEXT("nopicmip"))
			{
				Shader.bNoPicmip = true;
			}
			else if (Key == TEXT("polygonoffset"))
			{
				Shader.bPolygonOffset = true;
			}
			else if (Key == TEXT("deformvertexes") && Words.Num() > 7 && Words[1] == TEXT("wave"))
			{
				Shader.WaveDiv = FCString::Atof(*Words[2]);
				Shader.WaveBase = FCString::Atof(*Words[4]);
				Shader.WaveAmp = FCString::Atof(*Words[5]);
				Shader.WavePhase = FCString::Atof(*Words[6]);
				Shader.WaveFreq = FCString::Atof(*Words[7]);
			}
			else if (Key == TEXT("cull") && Words.Num() > 1)
			{
				Shader.bTwoSided = Words[1] == TEXT("none") || Words[1] == TEXT("disable") || Words[1] == TEXT("twosided");
			}
			else if ((Key == TEXT("q3map_sun") || Key == TEXT("q3map_sunext") || Key == TEXT("q3map_sunex")) && Words.Num() >= 7)
			{
				Shader.bSun = true;
				Shader.SunColor = FLinearColor(FCString::Atof(*Words[1]), FCString::Atof(*Words[2]), FCString::Atof(*Words[3]));
				Shader.SunIntensity = FCString::Atof(*Words[4]);
				Shader.SunDegrees = FCString::Atof(*Words[5]);
				Shader.SunElevation = FCString::Atof(*Words[6]);
			}
			else if (Key == TEXT("q3map_surfacelight") && Words.Num() > 1)
			{
				Shader.SurfaceLight = FCString::Atof(*Words[1]);
			}
			else if (Key == TEXT("q3map_lightimage") && Words.Num() > 1)
			{
				Shader.LightImage = Words[1];
			}
			else if (Key == TEXT("skyparms") && Words.Num() > 1)
			{
				if (Words[1] != TEXT("-"))
				{
					Shader.SkyBox = Words[1];
				}
				if (Words.Num() > 2 && Words[2].IsNumeric())
				{
					Shader.CloudHeight = FCString::Atof(*Words[2]);
				}
			}
			else if (Key == TEXT("fogparms"))
			{
				// fogparms ( r g b ) <distance to opaque>; the parentheses may stick to the numbers
				TArray<float> Numbers;
				for (int32 W = 1; W < Words.Num(); ++W)
				{
					TArray<FString> Parts;
					Words[W].Replace(TEXT("("), TEXT(" ")).Replace(TEXT(")"), TEXT(" ")).ParseIntoArrayWS(Parts);
					for (const FString& Part : Parts)
					{
						Numbers.Add(FCString::Atof(*Part));
					}
				}
				if (Numbers.Num() >= 4)
				{
					Shader.bFog = true;
					Shader.FogColor = FLinearColor(Numbers[0], Numbers[1], Numbers[2]);
					Shader.FogDistance = Numbers[3];
				}
			}
		}
		++I; // }

		// reduce the stages to one layer
		// the surface's own image: the first image stage that is not a reflection (armor: reflection first, then
		// the texture blended over it)
		const FStage* Base = Stages.FindByPredicate([](const FStage& S) { return !S.Image.IsEmpty() && !S.bEnvironment; });
		if (!Base)
		{
			Base = Stages.FindByPredicate([](const FStage& S) { return !S.Image.IsEmpty(); });
		}
		const bool bHasLightmap = Stages.ContainsByPredicate([](const FStage& S) { return S.bLightmap; });
		if (Stages.Num() == 0 && !Shader.bSky)
		{
			Shader.bNoDraw = true; // only surface parameters (caulk, clip, triggers)
		}
		Shader.Image = Base ? Base->Image : Name;
		Shader.bClamp = Base && Base->bClamp;
		const EStageBlend First = Stages.Num() > 0 ? Stages[0].Blend : EStageBlend::None;
		if (First == EStageBlend::Add)
		{
			Shader.Blend = EQ3Blend::Additive;
		}
		else if (First == EStageBlend::Blend || First == EStageBlend::Filter || First == EStageBlend::Darken)
		{
			Shader.Blend = EQ3Blend::Translucent;
		}
		else
		{
			Shader.Blend = Stages.ContainsByPredicate([](const FStage& S) { return S.bAlphaTest; }) ? EQ3Blend::Masked : EQ3Blend::Opaque;
		}
		Shader.bLightmapped = bHasLightmap;
		Shader.bVertexColor = Base && Base->bVertexColor;

		// the layers, Quake's drawing order: what comes before the lightmap stage is multiplied by the
		// lightmap; a texture filtered over a leading lightmap is the lit base; glows after it stay unlit
		const int32 Lightmap = Stages.IndexOfByPredicate([](const FStage& S) { return S.bLightmap; });
		for (int32 Index = 0; Index < Stages.Num() && Shader.Layers.Num() < 4; ++Index)
		{
			const FStage& S = Stages[Index];
			if (S.Image.IsEmpty())
			{
				continue;
			}
			FQ3Layer Layer;
			Layer.Image = S.Image;
			Layer.bClamp = S.bClamp;
			Layer.bEnvironment = S.bEnvironment;
			Layer.bVertexColor = S.bVertexColor;
			Layer.bIdentity = S.bIdentity;
			Layer.Scale = S.Scale;
			Layer.Scroll = S.Scroll;
			Layer.Rotate = S.Rotate;
			Layer.WaveBase = S.WaveBase;
			Layer.WaveAmp = S.WaveAmp;
			Layer.WavePhase = S.WavePhase;
			Layer.WaveFreq = S.WaveFreq;
			Layer.WaveForm = S.WaveForm;
			Layer.bAlphaWave = S.bAlphaWave;
			Layer.bStretch = S.bStretch;
			Layer.StretchBase = S.StretchBase;
			Layer.StretchAmp = S.StretchAmp;
			Layer.StretchPhase = S.StretchPhase;
			Layer.StretchFreq = S.StretchFreq;
			Layer.StretchForm = S.StretchForm;
			Layer.bEntityColor = S.bEntityColor;
			Layer.bLightingDiffuse = S.bLightingDiffuse;
			Layer.bPicmip = !Shader.bNoPicmip;
			Layer.AnimFrames = S.AnimFrames;
			Layer.AnimFps = S.AnimFps;
			const bool bFirst = Shader.Layers.Num() == 0;
			Layer.bDarken = S.Blend == EStageBlend::Darken;
			const bool bOverLightmap = Lightmap >= 0 && Lightmap < Index && S.Blend == EStageBlend::Filter;
			if (bFirst)
			{
				Layer.Blend = bOverLightmap ? (S.bAlphaTest ? EQ3Blend::Masked : EQ3Blend::Opaque)
					: S.Blend == EStageBlend::Add ? EQ3Blend::Additive
					: S.Blend == EStageBlend::Blend || S.Blend == EStageBlend::Darken ? EQ3Blend::Translucent
					: S.Blend == EStageBlend::Filter ? EQ3Blend::Modulate
					: S.bAlphaTest ? EQ3Blend::Masked : EQ3Blend::Opaque;
			}
			else
			{
				if (S.Blend == EStageBlend::None && !S.bAlphaTest)
				{
					continue; // an opaque stage over others (rare tricks): leave it out
				}
				Layer.Blend = S.Blend == EStageBlend::Add ? EQ3Blend::Additive
					: S.Blend == EStageBlend::Filter ? EQ3Blend::Modulate
					: S.Blend == EStageBlend::None ? EQ3Blend::Masked : EQ3Blend::Translucent;
			}
			Layer.bLit = Lightmap >= 0 && (Lightmap > Index || bOverLightmap) && Layer.Blend != EQ3Blend::Modulate && !Layer.bDarken;
			Shader.Layers.Add(Layer);
		}
		if (Shader.Layers.Num() > 0)
		{
			// the single-layer description follows the first layer (sky boxes, simple uses)
			Shader.Image = Shader.Layers[0].Image;
			Shader.Blend = Shader.Layers[0].Blend == EQ3Blend::Modulate ? EQ3Blend::Translucent : Shader.Layers[0].Blend;
			Shader.bClamp = Shader.Layers[0].bClamp;
		}
		if (!Shaders.Contains(Name))
		{
			Shaders.Add(Name, Shader);
		}
	}
}

void FQLQuakeAssets::AddShader(const FQ3Shader& Shader)
{
	ParseShaderScripts();
	Shaders.Add(Shader.Name.ToLower(), Shader);
}

bool FQLQuakeAssets::ReadImagePixels(const FString& Path, TArray<FColor>& Pixels, int32& Width, int32& Height)
{
	return DecodeImage(StripExtension(Path.ToLower().Replace(TEXT("\\"), TEXT("/"))), Pixels, Width, Height);
}

void FQLQuakeAssets::AddShaderText(const FString& Text)
{
	ParseShaderScripts();
	ParseShaderText(Text);
}

FQ3Shader FQLQuakeAssets::FindShader(const FString& Name)
{
	ParseShaderScripts();
	const FString Key = Name.ToLower();
	if (const FQ3Shader* Found = Shaders.Find(Key))
	{
		return *Found;
	}
	// implicit shader: the image of the same name with the lightmap
	FQ3Shader Implicit;
	Implicit.Name = Key;
	Implicit.Image = Key;
	FQ3Layer& Layer = Implicit.Layers.AddDefaulted_GetRef();
	Layer.Image = Key;
	return Implicit;
}

// -------------------------------------------------------------------------------------------------
// Images

UTexture2D* FQLQuakeAssets::CreateTexture(const TArray<FColor>& Pixels, int32 Width, int32 Height, bool bClamp, bool bMips, const FString& DebugName,
	TextureFilter Filter, TextureGroup Group, bool bSRGB)
{
	const FName ObjectName = MakeUniqueObjectName(GetTransientPackage(), UTexture2D::StaticClass(), FName(*SanitizeName(DebugName)));
	UTexture2D* Texture = UTexture2D::CreateTransient(Width, Height, PF_B8G8R8A8, ObjectName);
	if (!Texture)
	{
		return nullptr;
	}
	Texture->SRGB = bSRGB;
	Texture->Filter = Filter;
	Texture->LODGroup = Group;
	Texture->AddressX = bClamp ? TA_Clamp : TA_Wrap;
	Texture->AddressY = bClamp ? TA_Clamp : TA_Wrap;
	Texture->NeverStream = true;

	FTexturePlatformData* Platform = Texture->GetPlatformData();
	{
		FTexture2DMipMap& Mip = Platform->Mips[0];
		void* Dest = Mip.BulkData.Lock(LOCK_READ_WRITE);
		FMemory::Memcpy(Dest, Pixels.GetData(), static_cast<SIZE_T>(Width) * Height * 4);
		Mip.BulkData.Unlock();
	}
	if (bMips)
	{
		// box-filtered mip chain down to 1x1
		TArray<FColor> Previous = Pixels;
		int32 W = Width;
		int32 H = Height;
		while (W > 1 || H > 1)
		{
			const int32 NW = FMath::Max(W / 2, 1);
			const int32 NH = FMath::Max(H / 2, 1);
			TArray<FColor> Next;
			Next.SetNumUninitialized(NW * NH);
			for (int32 Y = 0; Y < NH; ++Y)
			{
				for (int32 X = 0; X < NW; ++X)
				{
					const int32 X0 = FMath::Min(X * 2, W - 1), X1 = FMath::Min(X * 2 + 1, W - 1);
					const int32 Y0 = FMath::Min(Y * 2, H - 1), Y1 = FMath::Min(Y * 2 + 1, H - 1);
					const FColor& A = Previous[Y0 * W + X0];
					const FColor& B = Previous[Y0 * W + X1];
					const FColor& C = Previous[Y1 * W + X0];
					const FColor& D = Previous[Y1 * W + X1];
					Next[Y * NW + X] = FColor(
						static_cast<uint8>((A.R + B.R + C.R + D.R + 2) / 4), static_cast<uint8>((A.G + B.G + C.G + D.G + 2) / 4),
						static_cast<uint8>((A.B + B.B + C.B + D.B + 2) / 4), static_cast<uint8>((A.A + B.A + C.A + D.A + 2) / 4));
				}
			}
			FTexture2DMipMap* Mip = new FTexture2DMipMap(NW, NH, 1);
			Platform->Mips.Add(Mip);
			Mip->BulkData.Lock(LOCK_READ_WRITE);
			void* Dest = Mip->BulkData.Realloc(static_cast<int64>(NW) * NH * 4);
			FMemory::Memcpy(Dest, Next.GetData(), static_cast<SIZE_T>(NW) * NH * 4);
			Mip->BulkData.Unlock();
			Previous = MoveTemp(Next);
			W = NW;
			H = NH;
		}
	}
	Texture->UpdateResource();
	return Texture;
}

namespace
{
	// TGA as Quake reads it: uncompressed or RLE, true color (24 / 32 bit) or grayscale (8 bit), any origin. Our
	// own reader: the engine's asserts on valid files with a TGA 2.0 footer (the 8-bit detail textures of satanic)
	// and gives 24-bit images alpha 0. False for anything else (color-mapped images, truncated files).
	bool DecodeTga(const TArray<uint8>& Data, TArray<FColor>& Pixels, int32& Width, int32& Height)
	{
		if (Data.Num() < 18)
		{
			return false;
		}
		const int32 IdLength = Data[0];
		const int32 ColorMapType = Data[1];
		const int32 Type = Data[2];
		Width = Data[12] | (Data[13] << 8);
		Height = Data[14] | (Data[15] << 8);
		const int32 Bits = Data[16];
		const bool bTopDown = (Data[17] & 0x20) != 0;
		const bool bGray = Type == 3 || Type == 11;
		const bool bRle = Type == 10 || Type == 11;
		if (ColorMapType != 0 || !(Type == 2 || Type == 3 || Type == 10 || Type == 11) || Width <= 0 || Height <= 0
			|| (bGray ? Bits != 8 : (Bits != 24 && Bits != 32)))
		{
			return false;
		}
		const int32 Bytes = Bits / 8;
		const int64 Count = static_cast<int64>(Width) * Height;
		Pixels.SetNumUninitialized(static_cast<int32>(Count));
		int64 Pos = 18 + IdLength;
		auto ReadPixel = [&](FColor& Out) -> bool
		{
			if (Pos + Bytes > Data.Num())
			{
				return false;
			}
			const uint8* P = Data.GetData() + Pos;
			Out = bGray ? FColor(P[0], P[0], P[0], 255) : FColor(P[2], P[1], P[0], Bytes == 4 ? P[3] : 255);
			Pos += Bytes;
			return true;
		};
		for (int64 I = 0; I < Count;)
		{
			if (!bRle)
			{
				if (!ReadPixel(Pixels[static_cast<int32>(I++)]))
				{
					return false;
				}
				continue;
			}
			if (Pos >= Data.Num())
			{
				return false;
			}
			const uint8 Header = Data[static_cast<int32>(Pos++)];
			const int32 Run = (Header & 0x7f) + 1;
			if (Header & 0x80)
			{
				FColor C;
				if (!ReadPixel(C))
				{
					return false;
				}
				for (int32 K = 0; K < Run && I < Count; ++K)
				{
					Pixels[static_cast<int32>(I++)] = C;
				}
			}
			else
			{
				for (int32 K = 0; K < Run && I < Count; ++K)
				{
					if (!ReadPixel(Pixels[static_cast<int32>(I++)]))
					{
						return false;
					}
				}
			}
		}
		// stored bottom-up unless the descriptor says top-down
		if (!bTopDown)
		{
			for (int32 Y = 0; Y < Height / 2; ++Y)
			{
				for (int32 X = 0; X < Width; ++X)
				{
					Swap(Pixels[Y * Width + X], Pixels[(Height - 1 - Y) * Width + X]);
				}
			}
		}
		return true;
	}
}

bool FQLQuakeAssets::DecodeImage(const FString& Base, TArray<FColor>& Pixels, int32& Width, int32& Height)
{
	IImageWrapperModule& Wrappers = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	const TCHAR* Extensions[] = { TEXT(".tga"), TEXT(".png"), TEXT(".jpg") };
	for (const TCHAR* Ext : Extensions)
	{
		TArray<uint8> Data;
		if (!FQLQuakeFS::Get().ReadFile(Base + Ext, Data) || Data.Num() == 0)
		{
			continue;
		}
		EImageFormat Format = Wrappers.DetectImageFormat(Data.GetData(), Data.Num());
		if (Format == EImageFormat::Invalid && FCString::Strcmp(Ext, TEXT(".tga")) == 0)
		{
			Format = EImageFormat::TGA;
		}
		if (Format == EImageFormat::TGA)
		{
			// never the engine's TGA reader (see DecodeTga)
			if (DecodeTga(Data, Pixels, Width, Height))
			{
				if (!Pixels.ContainsByPredicate([](const FColor& C) { return C.A != 0; }))
				{
					for (FColor& C : Pixels)
					{
						C.A = 255; // an alpha channel that is 0 everywhere carries nothing (see below)
					}
				}
				return true;
			}
			UE_LOG(LogQL, Warning, TEXT("Quake image %s%s is not a TGA Quake can read (color-mapped or cut off)"), *Base, Ext);
			continue;
		}
		TSharedPtr<IImageWrapper> Wrapper = Wrappers.CreateImageWrapper(Format);
		TArray64<uint8> Raw;
		if (!Wrapper.IsValid() || !Wrapper->SetCompressed(Data.GetData(), Data.Num()) || !Wrapper->GetRaw(ERGBFormat::BGRA, 8, Raw))
		{
			UE_LOG(LogQL, Warning, TEXT("Quake image %s%s could not be decoded"), *Base, Ext);
			continue;
		}
		Width = static_cast<int32>(Wrapper->GetWidth());
		Height = static_cast<int32>(Wrapper->GetHeight());
		Pixels.SetNumUninitialized(Width * Height);
		FMemory::Memcpy(Pixels.GetData(), Raw.GetData(), static_cast<SIZE_T>(Width) * Height * 4);
		// an alpha channel that is 0 everywhere carries nothing (some exports): opaque, so additive layers
		// (color x alpha, see M_Q3Additive) still glow
		if (!Pixels.ContainsByPredicate([](const FColor& C) { return C.A != 0; }))
		{
			for (FColor& C : Pixels)
			{
				C.A = 255;
			}
		}
		return true;
	}
	return false;
}

UTexture2D* FQLQuakeAssets::LoadQuakeImage(const FString& Path, bool bClamp, int32 Picmip)
{
	const FString Base = StripExtension(Path.ToLower().Replace(TEXT("\\"), TEXT("/")));
	// map and model textures: r_textureMode's filter, Picmip times halved (r_picmip)
	const int32 Mode = Picmip >= 0 ? QLCvars::TextureMode() : -1;
	// r_anisotropy with trilinear filtering: anisotropic with smooth mips (texture group Project01, DefaultDeviceProfiles.ini)
	const bool bAniso = Mode == 2 && QLCvars::Anisotropy() > 0;
	const FString Key = Base + (bClamp ? TEXT("#clamp") : TEXT("")) + (Picmip >= 0 ? FString::Printf(TEXT("#w%d_%d%s"), Picmip, Mode, bAniso ? TEXT("a") : TEXT("")) : FString())
		+ (QLCvars::HDWeaponTextures() && Base.StartsWith(TEXT("models/weapons")) ? TEXT("#hd") : TEXT(""));
	if (const TStrongObjectPtr<UTexture2D>* Found = Images.Find(Key))
	{
		return Found->Get();
	}
	if (MissingImages.Contains(Key))
	{
		return nullptr;
	}
	TArray<FColor> Pixels;
	int32 Width = 0, Height = 0;
	if (!DecodeImage(Base, Pixels, Width, Height))
	{
		MissingImages.Add(Key);
		return nullptr;
	}
	for (int32 Step = 0; Step < Picmip && (Width > 1 || Height > 1); ++Step)
	{
		// one level smaller (box filter), like Quake's picmip
		const int32 NW = FMath::Max(Width / 2, 1);
		const int32 NH = FMath::Max(Height / 2, 1);
		TArray<FColor> Half;
		Half.SetNumUninitialized(NW * NH);
		for (int32 Y = 0; Y < NH; ++Y)
		{
			for (int32 X = 0; X < NW; ++X)
			{
				const int32 X0 = FMath::Min(X * 2, Width - 1), X1 = FMath::Min(X * 2 + 1, Width - 1);
				const int32 Y0 = FMath::Min(Y * 2, Height - 1), Y1 = FMath::Min(Y * 2 + 1, Height - 1);
				const FColor& A = Pixels[Y0 * Width + X0];
				const FColor& B = Pixels[Y0 * Width + X1];
				const FColor& C = Pixels[Y1 * Width + X0];
				const FColor& D = Pixels[Y1 * Width + X1];
				Half[Y * NW + X] = FColor(static_cast<uint8>((A.R + B.R + C.R + D.R + 2) / 4), static_cast<uint8>((A.G + B.G + C.G + D.G + 2) / 4),
					static_cast<uint8>((A.B + B.B + C.B + D.B + 2) / 4), static_cast<uint8>((A.A + B.A + C.A + D.A + 2) / 4));
			}
		}
		Pixels = MoveTemp(Half);
		Width = NW;
		Height = NH;
	}
	const TextureFilter Filter = bAniso ? TF_Default : (Mode == 0 ? TF_Nearest : (Mode == 1 ? TF_Bilinear : (Mode == 2 ? TF_Trilinear : TF_Default)));
	UTexture2D* Texture = CreateTexture(Pixels, Width, Height, bClamp, true, Base, Filter, bAniso ? TEXTUREGROUP_Project01 : TEXTUREGROUP_World);
	Images.Add(Key, TStrongObjectPtr<UTexture2D>(Texture));
	return Texture;
}

UTexture2D* FQLQuakeAssets::LoadDarkenImage(const FString& Path, bool bClamp)
{
	const FString Base = StripExtension(Path.ToLower().Replace(TEXT("\\"), TEXT("/")));
	const FString Key = Base + (bClamp ? TEXT("#darken") : TEXT("#darkenwrap"));
	if (const TStrongObjectPtr<UTexture2D>* Found = Images.Find(Key))
	{
		return Found->Get();
	}
	if (MissingImages.Contains(Key))
	{
		return nullptr;
	}
	TArray<FColor> Pixels;
	int32 Width = 0, Height = 0;
	if (!DecodeImage(Base, Pixels, Width, Height))
	{
		MissingImages.Add(Key);
		return nullptr;
	}
	for (FColor& C : Pixels)
	{
		C = FColor(0, 0, 0, FMath::Max3(C.R, C.G, C.B));
	}
	UTexture2D* Texture = CreateTexture(Pixels, Width, Height, bClamp, true, Key);
	Images.Add(Key, TStrongObjectPtr<UTexture2D>(Texture));
	return Texture;
}

UMaterialInstanceDynamic* FQLQuakeAssets::MakeTranslucentColor(UObject* Outer, const FLinearColor& Color)
{
	FQ3Layer Layer;
	Layer.Image = TEXT("*white");
	Layer.Blend = EQ3Blend::Translucent;
	Layer.bLit = false;
	Layer.bPicmip = false;
	UMaterialInstanceDynamic* Material = MakeLayerMaterial(Outer, Layer, nullptr, 1.f);
	if (Material)
	{
		Material->SetTextureParameterValue(TEXT("Base"), White());
		Material->SetVectorParameterValue(TEXT("Tint"), Color);
	}
	return Material;
}

UTexture2D* FQLQuakeAssets::White()
{
	if (!WhiteTexture.IsValid())
	{
		WhiteTexture.Reset(CreateTexture({ FColor::White }, 1, 1, false, false, TEXT("white")));
	}
	return WhiteTexture.Get();
}

UTexture2D* FQLQuakeAssets::Missing()
{
	if (!MissingTexture.IsValid())
	{
		TArray<FColor> Pixels;
		for (int32 Y = 0; Y < 8; ++Y)
		{
			for (int32 X = 0; X < 8; ++X)
			{
				Pixels.Add(((X ^ Y) & 1) ? FColor(96, 96, 96) : FColor(150, 150, 150));
			}
		}
		MissingTexture.Reset(CreateTexture(Pixels, 8, 8, false, true, TEXT("missing")));
	}
	return MissingTexture.Get();
}

// -------------------------------------------------------------------------------------------------
// Materials

UMaterialInterface* FQLQuakeAssets::BaseMaterial(EQ3Blend Blend)
{
	const int32 Index = static_cast<int32>(Blend);
	if (!Bases[Index].IsValid())
	{
		const TCHAR* Paths[] = {
			TEXT("/Game/QL/M_Q3Opaque.M_Q3Opaque"),
			TEXT("/Game/QL/M_Q3Masked.M_Q3Masked"),
			TEXT("/Game/QL/M_Q3Translucent.M_Q3Translucent"),
			TEXT("/Game/QL/M_Q3Additive.M_Q3Additive"),
			TEXT("/Game/QL/M_Q3Modulate.M_Q3Modulate"),
		};
		UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, Paths[Index]);
		if (!Material)
		{
			UE_LOG(LogQL, Error, TEXT("%s is missing: run Tools/CreateQuakeMapSupport.py"), Paths[Index]);
			Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
		}
		Bases[Index].Reset(Material);
	}
	return Bases[Index].Get();
}

UMaterialInstanceDynamic* FQLQuakeAssets::MakeMaterial(UObject* Outer, const FQ3Shader& Shader, UTexture2D* Lightmap, float Brightness)
{
	UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(BaseMaterial(Shader.Blend), Outer);
	UTexture2D* Image = LoadQuakeImage(Shader.Image, Shader.bClamp, Shader.bNoPicmip ? -1 : QLCvars::Picmip());
	Material->SetTextureParameterValue(TEXT("Base"), Image ? Image : Missing());
	Material->SetTextureParameterValue(TEXT("Lightmap"), Lightmap ? Lightmap : White());
	Material->SetScalarParameterValue(TEXT("Brightness"), Brightness);
	return Material;
}

namespace
{
	float EvalWave(uint8 Form, float Base, float Amp, float Phase, float Freq, double T)
	{
		const float X = static_cast<float>(FMath::Frac(Phase + T * Freq));
		float F = FMath::Sin(X * 2.f * PI);
		switch (Form)
		{
		case 1: F = X < 0.25f ? X * 4.f : (X < 0.75f ? 2.f - X * 4.f : X * 4.f - 4.f); break;
		case 2: F = X < 0.5f ? 1.f : -1.f; break;
		case 3: F = X; break;
		case 4: F = 1.f - X; break;
		default: break;
		}
		return Base + Amp * F;
	}
}

float FQ3Layer::WaveAt(double T) const
{
	return EvalWave(WaveForm, WaveBase, WaveAmp, WavePhase, WaveFreq, T);
}

float FQ3Layer::StretchAt(double T) const
{
	return bStretch ? FMath::Max(EvalWave(StretchForm, StretchBase, StretchAmp, StretchPhase, StretchFreq, T), 0.01f) : 1.f;
}

UMaterialInstanceDynamic* FQLQuakeAssets::MakeLayerMaterial(UObject* Outer, const FQ3Layer& Layer, UTexture2D* Lightmap, float Brightness, double TimeOffset)
{
	UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(BaseMaterial(Layer.Blend), Outer);
	const int32 Picmip = Layer.bPicmip ? QLCvars::Picmip() : -1;
	UTexture2D* Image = Layer.bDarken ? LoadDarkenImage(Layer.Image, Layer.bClamp) : LoadQuakeImage(Layer.Image, Layer.bClamp, Picmip);
	Material->SetTextureParameterValue(TEXT("Base"), Image ? Image : Missing());
	Material->SetTextureParameterValue(TEXT("Lightmap"), Layer.bLit && Lightmap ? Lightmap : White());
	// a multiplying layer works on what is already on screen: no exposure compensation
	Material->SetScalarParameterValue(TEXT("Brightness"), Layer.Blend == EQ3Blend::Modulate ? 1.f : Brightness);
	Material->SetVectorParameterValue(TEXT("TcScale"), FLinearColor(Layer.Scale.X, Layer.Scale.Y, 0.f, 0.f));
	Material->SetVectorParameterValue(TEXT("TcScroll"), FLinearColor(Layer.Scroll.X, Layer.Scroll.Y, 0.f, 0.f));
	Material->SetScalarParameterValue(TEXT("TcRotate"), Layer.Rotate);
	Material->SetScalarParameterValue(TEXT("EnvMix"), Layer.bEnvironment ? 1.f : 0.f);
	// an alphaGen wave is left to the effects (Tint alpha); the material's wave only scales the color
	Material->SetScalarParameterValue(TEXT("WaveBase"), Layer.bAlphaWave ? 1.f : Layer.WaveBase);
	Material->SetScalarParameterValue(TEXT("WaveAmp"), Layer.bAlphaWave ? 0.f : Layer.WaveAmp);
	Material->SetScalarParameterValue(TEXT("WavePhase"), Layer.WavePhase);
	Material->SetScalarParameterValue(TEXT("WaveFreq"), Layer.WaveFreq);
	Material->SetScalarParameterValue(TEXT("WaveForm"), Layer.WaveForm);
	Material->SetScalarParameterValue(TEXT("TimeOffset"), static_cast<float>(TimeOffset));
	if (Layer.AnimFrames.Num() > 1 && Layer.AnimFps > 0.f)
	{
		FAnimatedMaterial& Entry = Animated.AddDefaulted_GetRef();
		Entry.Material = Material;
		Entry.Fps = Layer.AnimFps;
		Entry.TimeOffset = TimeOffset;
		for (const FString& Frame : Layer.AnimFrames)
		{
			UTexture2D* Texture = LoadQuakeImage(Frame, Layer.bClamp, Picmip);
			Entry.Frames.Add(TStrongObjectPtr<UTexture2D>(Texture ? Texture : White()));
		}
		Material->SetTextureParameterValue(TEXT("Base"), Entry.Frames[0].Get());
		if (!bAnimatorRegistered)
		{
			bAnimatorRegistered = true;
			FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
			{
				FQLQuakeAssets::Get().TickAnimatedMaterials();
				return true;
			}));
		}
	}
	return Material;
}

void FQLQuakeAssets::TickAnimatedMaterials()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(QLAnimatedMaterials);
	for (int32 I = Animated.Num() - 1; I >= 0; --I)
	{
		FAnimatedMaterial& Entry = Animated[I];
		UMaterialInstanceDynamic* Material = Entry.Material.Get();
		// gone, or its effect / model destroyed: the material itself only goes at the next garbage collection (up to a
		// minute later), so in a busy match the rocket explosions and plasma balls piled up into thousands of entries
		// that were still animated every frame (user 23.11.: "more fps", 0.26 ms per frame with 8 bots)
		if (!Material || !IsValid(Material->GetOuter()))
		{
			Animated.RemoveAtSwap(I);
			continue;
		}
		const UWorld* World = Material->GetWorld();
		if (!World)
		{
			continue;
		}
		// Quake: frame = shader time x fps, looping
		const double T = FMath::Max(World->GetTimeSeconds() - Entry.TimeOffset, 0.0);
		const int32 Frame = static_cast<int32>(T * Entry.Fps) % Entry.Frames.Num();
		if (Frame != Entry.Shown)
		{
			Entry.Shown = Frame;
			Material->SetTextureParameterValue(TEXT("Base"), Entry.Frames[Frame].Get());
		}
	}
}
