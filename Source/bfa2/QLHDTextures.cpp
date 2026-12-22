#include "QLHDTextures.h"

#include "Engine/Texture2D.h"
#include "HAL/FileManager.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLQuakeAssets.h"

namespace
{
	FString HDDir()
	{
		return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("HD"));
	}

	// a JPG / PNG from disk as BGRA8, halved until it fits MaxSize
	bool LoadImageFile(const FString& Path, int32 MaxSize, TArray<FColor>& Pixels, int32& Width, int32& Height)
	{
		TArray<uint8> Data;
		if (Path.IsEmpty() || !FFileHelper::LoadFileToArray(Data, *Path))
		{
			return false;
		}
		IImageWrapperModule& Wrappers = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
		const EImageFormat Format = Wrappers.DetectImageFormat(Data.GetData(), Data.Num());
		TSharedPtr<IImageWrapper> Wrapper = Wrappers.CreateImageWrapper(Format);
		TArray64<uint8> Raw;
		if (!Wrapper.IsValid() || !Wrapper->SetCompressed(Data.GetData(), Data.Num()) || !Wrapper->GetRaw(ERGBFormat::BGRA, 8, Raw))
		{
			UE_LOG(LogQL, Warning, TEXT("HD texture %s could not be decoded"), *Path);
			return false;
		}
		Width = static_cast<int32>(Wrapper->GetWidth());
		Height = static_cast<int32>(Wrapper->GetHeight());
		Pixels.SetNumUninitialized(Width * Height);
		FMemory::Memcpy(Pixels.GetData(), Raw.GetData(), static_cast<SIZE_T>(Width) * Height * 4);
		while (Width > MaxSize || Height > MaxSize)
		{
			const int32 NW = FMath::Max(Width / 2, 1), NH = FMath::Max(Height / 2, 1);
			TArray<FColor> Half;
			Half.SetNumUninitialized(NW * NH);
			for (int32 Y = 0; Y < NH; ++Y)
			{
				for (int32 X = 0; X < NW; ++X)
				{
					const FColor& A = Pixels[(Y * 2) * Width + X * 2];
					const FColor& B = Pixels[(Y * 2) * Width + FMath::Min(X * 2 + 1, Width - 1)];
					const FColor& C = Pixels[FMath::Min(Y * 2 + 1, Height - 1) * Width + X * 2];
					const FColor& D = Pixels[FMath::Min(Y * 2 + 1, Height - 1) * Width + FMath::Min(X * 2 + 1, Width - 1)];
					Half[Y * NW + X] = FColor((A.R + B.R + C.R + D.R + 2) / 4, (A.G + B.G + C.G + D.G + 2) / 4, (A.B + B.B + C.B + D.B + 2) / 4,
						(A.A + B.A + C.A + D.A + 2) / 4);
				}
			}
			Pixels = MoveTemp(Half);
			Width = NW;
			Height = NH;
		}
		return true;
	}

	// the file of the folder whose name ends with Suffix ("_Color.jpg" ...)
	FString FindMap(const FString& Folder, const TCHAR* Suffix)
	{
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *(Folder / TEXT("*")), true, false);
		for (const FString& File : Files)
		{
			const FString Base = FPaths::GetBaseFilename(File);
			if (Base.EndsWith(Suffix, ESearchCase::IgnoreCase))
			{
				return Folder / File;
			}
		}
		return FString();
	}
}

FQLHDTextures& FQLHDTextures::Get()
{
	static FQLHDTextures Instance;
	return Instance;
}

void FQLHDTextures::Reset()
{
	bLoaded = false;
	Entries.Reset();
	Sets.Reset();
}

void FQLHDTextures::Load()
{
	bLoaded = true;
	Entries.Reset();
	FString Text;
	const FString ListPath = HDDir() / TEXT("hd_textures.txt");
	if (!FFileHelper::LoadFileToString(Text, *ListPath))
	{
		UE_LOG(LogQL, Display, TEXT("HD textures: no list at %s"), *ListPath);
		return;
	}
	TArray<FString> Lines;
	Text.ParseIntoArrayLines(Lines);
	for (FString Line : Lines)
	{
		int32 Hash = INDEX_NONE;
		if (Line.FindChar(TEXT('#'), Hash))
		{
			Line.LeftInline(Hash);
		}
		TArray<FString> W;
		Line.ParseIntoArrayWS(W);
		if (W.Num() < 2)
		{
			continue;
		}
		// shader asset [scale=2] [tint=r,g,b] [relief=1] [diffuse=0.1] [rough=1] [masked]
		FQLHDEntry Entry;
		Entry.Asset = W[1];
		for (int32 I = 2; I < W.Num(); ++I)
		{
			FString Key, Value;
			if (!W[I].Split(TEXT("="), &Key, &Value))
			{
				Entry.bMasked |= W[I].Equals(TEXT("masked"), ESearchCase::IgnoreCase);
				continue;
			}
			TArray<FString> Parts;
			Value.ParseIntoArray(Parts, TEXT(","));
			auto Num = [&Parts](int32 I, float Default) { return Parts.IsValidIndex(I) ? FCString::Atof(*Parts[I]) : Default; };
			if (Key == TEXT("scale")) { Entry.Scale = FVector2f(Num(0, 1.f), Num(1, Num(0, 1.f))); }
			else if (Key == TEXT("tint")) { Entry.Tint = FLinearColor(Num(0, 1.f), Num(1, 1.f), Num(2, 1.f)); }
			else if (Key == TEXT("relief")) { Entry.Relief = Num(0, 1.f); }
			else if (Key == TEXT("diffuse")) { Entry.Diffuse = Num(0, 0.1f); }
			else if (Key == TEXT("rough")) { Entry.Rough = Num(0, 1.f); }
		}
		Entries.Add(W[0].ToLower(), Entry);
	}
	UE_LOG(LogQL, Display, TEXT("HD textures: %d entries in %s"), Entries.Num(), *ListPath);
}

bool FQLHDTextures::IsEnabled()
{
	if (!QLCvars::HDTextures())
	{
		return false;
	}
	if (!bLoaded)
	{
		Load();
	}
	return Entries.Num() > 0;
}

const FQLHDEntry* FQLHDTextures::Find(const FString& ShaderName)
{
	return IsEnabled() ? Entries.Find(ShaderName.ToLower()) : nullptr;
}

const FQLHDEntry* FQLHDTextures::Generated(const FQ3Shader& Shader)
{
	const FString Key = Shader.Name.ToLower();
	if (const FQLHDEntry* Found = GeneratedEntries.Find(Key))
	{
		return Found->Asset.IsEmpty() ? nullptr : Found;
	}
	FQLHDEntry Entry;
	Entry.Asset = TEXT("@gen:") + Shader.Image;
	Entry.Relief = 1.6f;
	Entry.Diffuse = 0.15f;
	Entry.Rough = 1.f;
	// metal surfaces shine (Quake's names: base_wall/metal..., gothic_metal, steel)
	Entry.GenMetal = (Key.Contains(TEXT("metal")) || Key.Contains(TEXT("steel"))) ? 0.6f : 0.f;
	FQLHDEntry& Stored = GeneratedEntries.Add(Key, Entry);
	if (!GetSet(Stored).bOk)
	{
		Stored.Asset.Reset();
		return nullptr;
	}
	return &Stored;
}

const FQLHDEntry* FQLHDTextures::GeneratedImage(const FString& Image, float MetalAmount)
{
	const FString Key = TEXT("image:") + Image.ToLower() + FString::Printf(TEXT("#%.2f"), MetalAmount);
	if (const FQLHDEntry* Found = GeneratedEntries.Find(Key))
	{
		return Found->Asset.IsEmpty() ? nullptr : Found;
	}
	FQLHDEntry Entry;
	Entry.Asset = TEXT("@gen:") + Image;
	Entry.Relief = 1.2f;
	Entry.Diffuse = 0.2f;
	Entry.Rough = 0.8f;
	Entry.GenMetal = MetalAmount;
	FQLHDEntry& Stored = GeneratedEntries.Add(Key, Entry);
	if (!GetSet(Stored).bOk)
	{
		Stored.Asset.Reset();
		return nullptr;
	}
	return &Stored;
}

const FQLHDEntry* FQLHDTextures::GeneratedRealism(const FQ3Shader& Shader, bool bShiny)
{
	if (Shader.Layers.Num() == 0)
	{
		return nullptr;
	}
	const FString Key = TEXT("realism:") + Shader.Name.ToLower();
	if (const FQLHDEntry* Found = GeneratedEntries.Find(Key))
	{
		return Found->Asset.IsEmpty() ? nullptr : Found;
	}
	const FQ3Layer& Base = Shader.Layers[0];
	FQLHDEntry Entry;
	Entry.Asset = TEXT("@gen:") + Base.Image;
	Entry.Scale = Base.Scale; // tcMod scale of the surface's own stage
	Entry.bMasked = Base.Blend == EQ3Blend::Masked;
	Entry.Relief = 1.6f;
	Entry.Diffuse = 0.15f;
	// a stage with Quake's fake reflection (tcGen environment) marks a glossy surface: real reflections instead; the
	// others matter (the made gloss glittered in real sunlight)
	Entry.Rough = bShiny ? 0.45f : 1.f;
	const FString Name = Shader.Name.ToLower();
	const bool bMetalName = Name.Contains(TEXT("metal")) || Name.Contains(TEXT("steel")) || Name.Contains(TEXT("chrome"));
	Entry.GenMetal = bMetalName ? 0.6f : (bShiny ? 0.35f : 0.f);
	Entry.Detail = 0.2f;
	Entry.NormalScale = 0.7f;
	Entry.bSoftRelief = true;
	FQLHDEntry& Stored = GeneratedEntries.Add(Key, Entry);
	if (!GetSet(Stored).bOk)
	{
		Stored.Asset.Reset();
		return nullptr;
	}
	return &Stored;
}

UTexture2D* FQLHDTextures::DetailNormal()
{
	if (Detail.IsValid())
	{
		return Detail.Get();
	}
	// tiling value noise of four sizes (8, 16, 32, 64 cells across), as a height; the normal from its slope
	constexpr int32 Size = 256;
	auto Hash = [](int32 X, int32 Y, int32 Seed)
	{
		uint32 H = static_cast<uint32>(X) * 374761393u + static_cast<uint32>(Y) * 668265263u + static_cast<uint32>(Seed) * 2246822519u;
		H = (H ^ (H >> 13)) * 1274126177u;
		return static_cast<float>((H ^ (H >> 16)) & 0xffff) / 65535.f;
	};
	auto Noise = [&Hash](float X, float Y, int32 Cells, int32 Seed)
	{
		const int32 X0 = FMath::FloorToInt32(X), Y0 = FMath::FloorToInt32(Y);
		const float FX = X - X0, FY = Y - Y0;
		const float SX = FX * FX * (3.f - 2.f * FX), SY = FY * FY * (3.f - 2.f * FY);
		auto At = [&](int32 I, int32 J) { return Hash(((I % Cells) + Cells) % Cells, ((J % Cells) + Cells) % Cells, Seed); };
		return FMath::Lerp(FMath::Lerp(At(X0, Y0), At(X0 + 1, Y0), SX), FMath::Lerp(At(X0, Y0 + 1), At(X0 + 1, Y0 + 1), SX), SY);
	};
	TArray<float> Height;
	Height.SetNumZeroed(Size * Size);
	const int32 Octaves[4] = { 8, 16, 32, 64 };
	const float Amp[4] = { 0.45f, 0.3f, 0.17f, 0.08f };
	for (int32 Y = 0; Y < Size; ++Y)
	{
		for (int32 X = 0; X < Size; ++X)
		{
			float H = 0.f;
			for (int32 O = 0; O < 4; ++O)
			{
				const float Scale = static_cast<float>(Octaves[O]) / Size;
				H += Amp[O] * Noise(X * Scale, Y * Scale, Octaves[O], O + 1);
			}
			Height[Y * Size + X] = H;
		}
	}
	TArray<FColor> Pixels;
	Pixels.SetNumUninitialized(Size * Size);
	auto At = [&Height](int32 X, int32 Y) { return Height[((Y + Size) % Size) * Size + (X + Size) % Size]; };
	constexpr float Strength = 6.f;
	for (int32 Y = 0; Y < Size; ++Y)
	{
		for (int32 X = 0; X < Size; ++X)
		{
			FVector3f N(-(At(X + 1, Y) - At(X - 1, Y)) * Strength, -(At(X, Y + 1) - At(X, Y - 1)) * Strength, 1.f);
			N.Normalize();
			Pixels[Y * Size + X] = FColor(static_cast<uint8>((N.X * 0.5f + 0.5f) * 255.f), static_cast<uint8>((N.Y * 0.5f + 0.5f) * 255.f),
				static_cast<uint8>((N.Z * 0.5f + 0.5f) * 255.f), 255);
		}
	}
	Detail.Reset(FQLQuakeAssets::Get().CreateTexture(Pixels, Size, Size, false, true, TEXT("realism_detail_normal"), TF_Default, TEXTUREGROUP_Project01, false));
	return Detail.Get();
}

const FQLHDTextures::FSet& FQLHDTextures::GetSet(const FQLHDEntry& Entry)
{
	const FString Key = Entry.Asset + (Entry.bMasked ? TEXT("#masked") : TEXT("")) + (Entry.GenMetal > 0.f ? TEXT("#metal") : TEXT(""))
		+ (Entry.bSoftRelief ? TEXT("#soft") : TEXT(""));
	if (const FSet* Found = Sets.Find(Key))
	{
		return *Found;
	}
	FSet& Set = Sets.Add(Key);
	// r_ue5Graphics: the Quake texture itself, its relief (normal map) and gloss made from its brightness
	if (Entry.Asset.StartsWith(TEXT("@gen:")))
	{
		const FString Image = Entry.Asset.Mid(5);
		TArray<FColor> Color;
		int32 W = 0, H = 0;
		if (!FQLQuakeAssets::Get().ReadImagePixels(Image, Color, W, H) || W < 8 || H < 8 || Color.Num() != W * H)
		{
			return Set;
		}
		TArray<float> Height;
		Height.SetNumUninitialized(W * H);
		for (int32 I = 0; I < W * H; ++I)
		{
			Height[I] = (0.299f * Color[I].R + 0.587f * Color[I].G + 0.114f * Color[I].B) / 255.f;
		}
		// a 3x3 blur first: the relief of the shapes (bricks, plates, cracks), not of every pixel's noise; r_realism blurs
		// three times (in real sunlight the pixel noise of gravel and stone glittered)
		for (int32 Pass = 0; Pass < (Entry.bSoftRelief ? 3 : 1); ++Pass)
		{
			TArray<float> Soft;
			Soft.SetNumUninitialized(W * H);
			for (int32 Y = 0; Y < H; ++Y)
			{
				for (int32 X = 0; X < W; ++X)
				{
					float Sum = 0.f;
					for (int32 DY = -1; DY <= 1; ++DY)
					{
						for (int32 DX = -1; DX <= 1; ++DX)
						{
							Sum += Height[((Y + DY + H) % H) * W + (X + DX + W) % W];
						}
					}
					Soft[Y * W + X] = Sum / 9.f;
				}
			}
			Height = MoveTemp(Soft);
		}
		auto At = [&](int32 X, int32 Y) { return Height[((Y + H) % H) * W + (X + W) % W]; }; // the textures tile
		// the slope over 2 pixels, as strong for every texture size (a 256 texture spans 256 Quake units)
		const float Strength = (Entry.bSoftRelief ? 6.f : 4.f) * static_cast<float>(W) / 256.f;
		TArray<FColor> Normal, RMA;
		Normal.SetNumUninitialized(W * H);
		RMA.SetNumUninitialized(W * H);
		const uint8 Metal = static_cast<uint8>(FMath::Clamp(Entry.GenMetal, 0.f, 1.f) * 255.f);
		for (int32 Y = 0; Y < H; ++Y)
		{
			for (int32 X = 0; X < W; ++X)
			{
				const float DX = (At(X + 1, Y) - At(X - 1, Y)) * Strength;
				const float DY = (At(X, Y + 1) - At(X, Y - 1)) * Strength;
				FVector3f N(-DX, -DY, 1.f);
				N.Normalize();
				Normal[Y * W + X] = FColor(static_cast<uint8>((N.X * 0.5f + 0.5f) * 255.f), static_cast<uint8>((N.Y * 0.5f + 0.5f) * 255.f),
					static_cast<uint8>((N.Z * 0.5f + 0.5f) * 255.f), 255);
				// bright parts smoother (gloss on edges and plates), dark cracks rough; cavities a little darker (AO)
				const float Hh = At(X, Y);
				const float Around = (At(X + 1, Y) + At(X - 1, Y) + At(X, Y + 1) + At(X, Y - 1)) * 0.25f;
				// r_realism: nearly even (bright grains glittered in the sun); RoughScale makes Quake's shiny ones glossy
				const float Rough = Entry.bSoftRelief ? FMath::Clamp(0.95f - 0.2f * Hh, 0.7f, 0.95f) : FMath::Clamp(0.95f - 0.45f * Hh, 0.35f, 0.95f);
				const float AO = FMath::Clamp(1.f - 1.5f * FMath::Max(Around - Hh, 0.f), 0.8f, 1.f);
				RMA[Y * W + X] = FColor(static_cast<uint8>(Rough * 255.f), Metal, static_cast<uint8>(AO * 255.f), 255);
			}
		}
		FQLQuakeAssets& Assets = FQLQuakeAssets::Get();
		const FString Name = FPaths::GetBaseFilename(Image);
		Set.Base.Reset(Assets.CreateTexture(Color, W, H, false, true, Name + TEXT("_ue5_color"), TF_Default, TEXTUREGROUP_Project01, true));
		Set.Normal.Reset(Assets.CreateTexture(Normal, W, H, false, true, Name + TEXT("_ue5_normal"), TF_Default, TEXTUREGROUP_Project01, false));
		Set.RMA.Reset(Assets.CreateTexture(RMA, W, H, false, true, Name + TEXT("_ue5_rma"), TF_Default, TEXTUREGROUP_Project01, false));
		Set.bOk = Set.Base.IsValid() && Set.Normal.IsValid() && Set.RMA.IsValid();
		return Set;
	}
	const FString Folder = HDDir() / Entry.Asset;
	const int32 MaxSize = QLCvars::HDTextureSize();
	FQLQuakeAssets& Assets = FQLQuakeAssets::Get();
	TArray<FColor> Color, Normal, Rough, Metal, AO, Opacity;
	int32 W = 0, H = 0, NW = 0, NH = 0, RW = 0, RH = 0, MW = 0, MH = 0, AW = 0, AH = 0, OW = 0, OH = 0;
	if (!LoadImageFile(FindMap(Folder, TEXT("_Color")), MaxSize, Color, W, H))
	{
		UE_LOG(LogQL, Warning, TEXT("HD textures: no color map in %s"), *Folder);
		return Set;
	}
	if (Entry.bMasked && LoadImageFile(FindMap(Folder, TEXT("_Opacity")), MaxSize, Opacity, OW, OH) && OW == W && OH == H)
	{
		for (int32 I = 0; I < Color.Num(); ++I)
		{
			Color[I].A = Opacity[I].R;
		}
	}
	// a flat normal and full roughness where a map is missing
	if (!LoadImageFile(FindMap(Folder, TEXT("_NormalDX")), MaxSize, Normal, NW, NH) || NW != W || NH != H)
	{
		Normal.Init(FColor(128, 128, 255, 255), W * H);
	}
	const bool bRough = LoadImageFile(FindMap(Folder, TEXT("_Roughness")), MaxSize, Rough, RW, RH) && RW == W && RH == H;
	const bool bMetal = LoadImageFile(FindMap(Folder, TEXT("_Metalness")), MaxSize, Metal, MW, MH) && MW == W && MH == H;
	const bool bAO = LoadImageFile(FindMap(Folder, TEXT("_AmbientOcclusion")), MaxSize, AO, AW, AH) && AW == W && AH == H;
	TArray<FColor> RMA;
	RMA.SetNumUninitialized(W * H);
	for (int32 I = 0; I < W * H; ++I)
	{
		RMA[I] = FColor(bRough ? Rough[I].R : 230, bMetal ? Metal[I].R : 0, bAO ? AO[I].R : 255, 255);
	}
	const FString Name = FPaths::GetBaseFilename(Entry.Asset);
	Set.Base.Reset(Assets.CreateTexture(Color, W, H, false, true, Name + TEXT("_hd_color"), TF_Default, TEXTUREGROUP_Project01, true));
	Set.Normal.Reset(Assets.CreateTexture(Normal, W, H, false, true, Name + TEXT("_hd_normal"), TF_Default, TEXTUREGROUP_Project01, false));
	Set.RMA.Reset(Assets.CreateTexture(RMA, W, H, false, true, Name + TEXT("_hd_rma"), TF_Default, TEXTUREGROUP_Project01, false));
	Set.bOk = Set.Base.IsValid() && Set.Normal.IsValid() && Set.RMA.IsValid();
	UE_LOG(LogQL, Display, TEXT("HD textures: %s %dx%d (normal %s, roughness %s, metal %s, AO %s)"), *Entry.Asset, W, H,
		NW == W ? TEXT("yes") : TEXT("flat"), bRough ? TEXT("yes") : TEXT("no"), bMetal ? TEXT("yes") : TEXT("no"), bAO ? TEXT("yes") : TEXT("no"));
	return Set;
}

UMaterialInterface* FQLHDTextures::Parent(int32 Index)
{
	if (!Parents[Index].IsValid())
	{
		static const TCHAR* const Paths[4] = { TEXT("/Game/QL/M_Q3UE5.M_Q3UE5"), TEXT("/Game/QL/M_Q3HD.M_Q3HD"), TEXT("/Game/QL/M_Q3HDMasked.M_Q3HDMasked"),
			TEXT("/Game/QL/M_Q3UE5Masked.M_Q3UE5Masked") };
		Parents[Index].Reset(LoadObject<UMaterialInterface>(nullptr, Paths[Index]));
	}
	return Parents[Index].Get();
}

UMaterialInstanceDynamic* FQLHDTextures::MakeMaterial(UObject* Outer, const FQLHDEntry& Entry, UTexture2D* Lightmap, float Brightness)
{
	const FSet& Set = GetSet(Entry);
	if (!Set.bOk)
	{
		return nullptr;
	}
	// r_ue5Graphics: the material lit by the light grid (relief and highlights in the map's own light)
	const bool bGenerated = Entry.Asset.StartsWith(TEXT("@gen:"));
	// r_realism: see-through surfaces (grates) with their own masked, two-sided version
	UMaterialInterface* Parent = bGenerated ? FQLHDTextures::Parent(Entry.bMasked ? 3 : 0) : nullptr;
	if (!Parent)
	{
		Parent = FQLHDTextures::Parent(Entry.bMasked ? 2 : 1);
	}
	if (!Parent)
	{
		return nullptr;
	}
	UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(Parent, Outer);
	FQLQuakeAssets& Assets = FQLQuakeAssets::Get();
	Material->SetTextureParameterValue(TEXT("Base"), Set.Base.Get());
	Material->SetTextureParameterValue(TEXT("NormalTex"), Set.Normal.Get());
	Material->SetTextureParameterValue(TEXT("RMA"), Set.RMA.Get());
	Material->SetTextureParameterValue(TEXT("Lightmap"), Lightmap ? Lightmap : Assets.White());
	Material->SetVectorParameterValue(TEXT("TcScale"), FLinearColor(Entry.Scale.X, Entry.Scale.Y, 0.f, 0.f));
	Material->SetVectorParameterValue(TEXT("Tint"), Entry.Tint);
	Material->SetScalarParameterValue(TEXT("Brightness"), Brightness);
	Material->SetScalarParameterValue(TEXT("Relief"), Entry.Relief * QLCvars::HDRelief());
	Material->SetScalarParameterValue(TEXT("HDDiffuse"), Entry.Diffuse);
	Material->SetScalarParameterValue(TEXT("RoughScale"), Entry.Rough);
	if (bGenerated)
	{
		Material->SetScalarParameterValue(TEXT("SpecStrength"), QLCvars::UE5Specular());
	}
	if (bGenerated)
	{
		Material->SetScalarParameterValue(TEXT("NormalScale"), Entry.NormalScale);
	}
	if (bGenerated && Entry.Detail > 0.f)
	{
		Material->SetTextureParameterValue(TEXT("DetailTex"), DetailNormal());
		Material->SetScalarParameterValue(TEXT("DetailStrength"), Entry.Detail);
	}
	return Material;
}
