#include "QLBspMap.h"

#include "Components/AudioComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/SphereReflectionCaptureComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Components/MeshComponent.h"
#include "HAL/IConsoleManager.h"
#include "Misc/PackageName.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "RHIGlobals.h"
#include "RenderUtils.h"
#include "Misc/Paths.h"
#include "Net/UnrealNetwork.h"
#include "QLMeshComponent.h"
#include "QItems.h"
#include "QLBrushCollision.h"
#include "QLBspFile.h"
#include "QLCore.h"
#include "QLLightGrid.h"
#include "QLMovementComponent.h"
#include "QLMovers.h"
#include "QLCombatComponent.h"
#include "QLItems.h"
#include "QLEffects.h"
#include "QLPawn.h"
#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "QLHDTextures.h"
#include "KismetProceduralMeshLibrary.h"
#include "QLPlayerState.h"
#include "QLCvars.h"
#include "QLFactories.h"
#include "QLQuakeAssets.h"
#include "QLQuakeFS.h"
#include "QLQuakeFx.h"
#include "QLMd3.h"
#include "QLQuakeSounds.h"
#include "QLMapDownload.h"
#include "QLDiag.h"
#include "Engine/NetDriver.h"
#include "Engine/NetConnection.h"
#include "GameFramework/PlayerController.h"
#include "QLTraceProvider.h"
#include "QLShotTrace.h"
#include "QLVolumes.h"
#include "TimerManager.h"

namespace
{
	// test only: every surface plain white x this value (no image, no lightmap), to measure the display brightness
	TAutoConsoleVariable<float> CVarCalibrate(TEXT("r_q3Calibrate"), 0.f, TEXT("Test: Quake map surfaces drawn plain white x this value (0 = off). Applies on map load."));

	// r_lumenSun without ray tracing: the light proxies made in the editor for 14 maps (/Game/MapSDF, QLExportMap -sdf).
	// Out of the game since 23.11. (user: the automatic ray traced maps look better; "nicht ganz loeschen, vielleicht will
	// ich die irgendwann wieder haben"): the assets lie in bfa2/Archive/MapSDF (README there), SpawnLightProxies stays.
	// Back: the folder to Content/MapSDF, the DirectoriesToAlwaysCook line in DefaultGame.ini, this to true.
	constexpr bool bLumenLightProxies = false;

	struct FSection
	{
		TArray<FVector> Positions;
		TArray<int32> Indices;
		TArray<FVector> Normals;
		TArray<FVector2D> UV0;
		TArray<FVector2D> UV1;
		TArray<FColor> Colors;
	};

	// Quake's overbright for lightmaps and vertex light: shift up, then scale back so the hue stays
	FColor ShiftLight(uint8 R, uint8 G, uint8 B, uint8 A, int32 Shift)
	{
		int32 Rs = R << Shift, Gs = G << Shift, Bs = B << Shift;
		const int32 Max = FMath::Max3(Rs, Gs, Bs);
		// overbright light is scaled down to the limit keeping its color (r_mapOverBrightCap, 255 = Quake III)
		const int32 Cap = FMath::Max(1, QLCvars::MapOverBrightCap());
		if (Max > Cap)
		{
			Rs = Rs * Cap / Max;
			Gs = Gs * Cap / Max;
			Bs = Bs * Cap / Max;
		}
		return FColor(static_cast<uint8>(Rs), static_cast<uint8>(Gs), static_cast<uint8>(Bs), A);
	}

	QMove::ItemId ItemForClass(const FString& ClassName)
	{
		using QMove::ItemId;
		static const TMap<FString, ItemId> Items = {
			{ TEXT("weapon_shotgun"), ItemId::Shotgun },
			{ TEXT("weapon_grenadelauncher"), ItemId::GrenadeLauncher },
			{ TEXT("weapon_rocketlauncher"), ItemId::RocketLauncher },
			{ TEXT("weapon_lightning"), ItemId::LightningGun },
			{ TEXT("weapon_railgun"), ItemId::Railgun },
			{ TEXT("weapon_plasmagun"), ItemId::PlasmaGun },
			{ TEXT("weapon_machinegun"), ItemId::Machinegun },
			{ TEXT("ammo_bullets"), ItemId::Bullets },
			{ TEXT("ammo_shells"), ItemId::Shells },
			{ TEXT("ammo_grenades"), ItemId::Grenades },
			{ TEXT("ammo_rockets"), ItemId::Rockets },
			{ TEXT("ammo_lightning"), ItemId::Lightning },
			{ TEXT("ammo_slugs"), ItemId::Slugs },
			{ TEXT("ammo_cells"), ItemId::Cells },
			{ TEXT("item_health_small"), ItemId::HealthSmall },
			{ TEXT("item_health"), ItemId::HealthMedium },
			{ TEXT("item_health_large"), ItemId::HealthLarge },
			{ TEXT("item_health_mega"), ItemId::HealthMega },
			{ TEXT("item_armor_shard"), ItemId::ArmorShard },
			{ TEXT("item_armor_jacket"), ItemId::ArmorGreen },
			{ TEXT("item_armor_combat"), ItemId::ArmorYellow },
			{ TEXT("item_armor_body"), ItemId::ArmorRed },
			{ TEXT("item_quad"), ItemId::Quad },
			{ TEXT("item_haste"), ItemId::Haste },
			{ TEXT("item_regen"), ItemId::Regeneration },
			{ TEXT("item_enviro"), ItemId::BattleSuit },
			{ TEXT("item_invis"), ItemId::Invisibility },
			{ TEXT("item_flight"), ItemId::Flight },
			{ TEXT("holdable_teleporter"), ItemId::Teleporter },
			{ TEXT("holdable_medkit"), ItemId::Medkit },
		};
		const ItemId* Found = Items.Find(ClassName);
		return Found ? *Found : ItemId::None;
	}

	// Quake Live maps place entities per game type: notfree / notteam, "gametype" and "not_gametype" lists
	bool InGameType(const FQ3BspEntity& Entity, int32 GameType)
	{
		static const TCHAR* const Names[] = { TEXT("ffa"), TEXT("duel"), TEXT("race"), TEXT("tdm"), TEXT("ca"), TEXT("ctf"), TEXT("1f"),
			TEXT("ob"), TEXT("har"), TEXT("ft"), TEXT("dom"), TEXT("ad"), TEXT("rr") };
		const bool bTeam = GameType >= 3;
		if ((bTeam && Entity.Int(TEXT("notteam"), 0) != 0) || (!bTeam && Entity.Int(TEXT("notfree"), 0) != 0))
		{
			return false;
		}
		auto Lists = [&](const TCHAR* Key)
		{
			TArray<FString> Parts;
			Entity.Get(Key).ToLower().ParseIntoArray(Parts, TEXT(" "));
			return Parts.Contains(Names[GameType]);
		};
		if (Entity.Has(TEXT("gametype")) && !Lists(TEXT("gametype")))
		{
			return false;
		}
		return !(Entity.Has(TEXT("not_gametype")) && Lists(TEXT("not_gametype")));
	}

	// The player's height at a spawn spot: 9 u above it like Quake. Our collision of curved surfaces follows the
	// curve more closely than Quake's, so a spot placed right on a hump of terrain (siberia) can end up a unit or
	// two inside it, where Quake's coarser patch is still below: then up in 1 u steps until the box is free.
	double FreeSpawnHeight(FQLTraceProvider& Trace, const FVector& Origin)
	{
		const QMove::Vec3 Mins(-QMove::Box::HalfWidth, -QMove::Box::HalfWidth, QMove::Box::MinsZ);
		const QMove::Vec3 Maxs(QMove::Box::HalfWidth, QMove::Box::HalfWidth, QMove::Box::MaxsZStanding);
		for (int32 Lift = 0; Lift <= 18; ++Lift)
		{
			const QMove::Vec3 At(static_cast<float>(Origin.X), static_cast<float>(Origin.Y), static_cast<float>(Origin.Z + 9.0 + Lift));
			QMove::TraceResult Here;
			Trace.Trace(Here, At, At, Mins, Maxs);
			if (!Here.bStartSolid)
			{
				return Origin.Z + 9.0 + Lift;
			}
		}
		return Origin.Z + 9.0; // inside a wall even higher up: as placed
	}

	// model bounds in game Quake units (the y flip swaps min and max)
	void ModelBox(const FQ3BspModel& Model, FVector& OutMin, FVector& OutMax)
	{
		OutMin = FVector(Model.Mins.X, -Model.Maxs.Y, Model.Mins.Z);
		OutMax = FVector(Model.Maxs.X, -Model.Mins.Y, Model.Maxs.Z);
	}
}

AQLBspMap::AQLBspMap()
{
	bReplicates = true;
	bAlwaysRelevant = true;
	SetNetUpdateFrequency(1.f); // mover changes are sent at once (ForceNetUpdate)
	PrimaryActorTick.bCanEverTick = true; // the movers
	// the map carries its light in the lightmaps; sun and sky light only light players and items
	Sun->SetRelativeRotation(FRotator(-60.f, 30.f, 0.f));
	Sun->SetIntensity(4.f);
	SkyLight->SetIntensity(1.5f);
}

void AQLBspMap::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AQLBspMap, BspName);
	DOREPLIFETIME(AQLBspMap, MoverStates);
}

void AQLBspMap::PostInitializeComponents()
{
	UWorld* World = GetWorld();
	if (World && World->IsGameWorld() && World->GetNetMode() != NM_Client)
	{
		const FString FromUrl = World->URL.GetOption(TEXT("bsp="), TEXT(""));
		if (!FromUrl.IsEmpty())
		{
			BspName = FromUrl;
		}
	}
	Super::PostInitializeComponents(); // builds in game worlds
}

void AQLBspMap::OnRep_BspName()
{
	Build();
}

FTransform AQLBspMap::SpotTransform(const FVector4& Spot) const
{
	const FVector Origin(Spot.X, Spot.Y, Spot.Z);
	const FVector BoxCenter = Origin + FVector(0.0, 0.0, QL::BoxCenterOffset(QMove::Box::MaxsZStanding).Z);
	return FTransform(FRotator(0.f, static_cast<float>(Spot.W), 0.f), GetActorTransform().TransformPosition(Q(BoxCenter)));
}

TArray<FTransform> AQLBspMap::GetSpawnTransforms() const
{
	TArray<FTransform> Result;
	for (const FVector4& Spot : Spawns)
	{
		Result.Add(SpotTransform(Spot));
	}
	return Result;
}

TArray<FTransform> AQLBspMap::GetTeamSpawnTransforms(EQLTeam Team, bool bMatchStart) const
{
	TArray<FTransform> Result;
	if (Team == EQLTeam::Red || Team == EQLTeam::Blue)
	{
		for (const FVector4& Spot : TeamSpawns[Team == EQLTeam::Red ? 0 : 1][bMatchStart ? 1 : 0])
		{
			Result.Add(SpotTransform(Spot));
		}
	}
	return Result;
}

bool AQLBspMap::GetFlagBase(EQLTeam Team, FVector& OutLocation, float& OutYaw) const
{
	const int32 Index = Team == EQLTeam::Red ? 0 : (Team == EQLTeam::Blue ? 1 : -1);
	if (Index < 0 || !bFlagBase[Index])
	{
		return false;
	}
	const FVector4& Base = FlagBases[Index];
	OutLocation = GetActorTransform().TransformPosition(Q(FVector(Base.X, Base.Y, Base.Z)));
	OutYaw = static_cast<float>(Base.W);
	return true;
}

void AQLBspMap::GetItemPlacements(TArray<FQLItemPlacement>& Out) const
{
	Out.Append(Items);
}

UQLMeshComponent* AQLBspMap::NewMeshPart()
{
	UQLMeshComponent* Part = NewObject<UQLMeshComponent>(this, NAME_None, RF_Transient | RF_TextExportTransient);
	AdoptPart(Part);
	Part->SetMobility(EComponentMobility::Static);
	Part->SetCastShadow(false);
	return Part;
}

UProceduralMeshComponent* AQLBspMap::NewPhysicsPart()
{
	// UE physics (gibs) needs the procedural mesh's collision; the game's own mesh has none
	UProceduralMeshComponent* Part = NewObject<UProceduralMeshComponent>(this, NAME_None, RF_Transient | RF_TextExportTransient);
	AdoptPart(Part);
	Part->SetMobility(EComponentMobility::Static);
	Part->SetCastShadow(false);
	Part->bUseAsyncCooking = false;
	return Part;
}

void AQLBspMap::Build()
{
	if (bLoaded || BspName.IsEmpty() || !GetWorld())
	{
		return;
	}
	const double StartSeconds = FPlatformTime::Seconds();
	// a map pack map (a pk3 with maps in baseq3) brings its own pk3 (and only that one) into the search path
	if (FQLQuakeFS::Get().ActivateMap(BspName))
	{
		FQLQuakeAssets::Get().Reset();
		QLSound::Reset();
		FQLMd3::ResetCache();
	}
	else
	{
		// another map: the previous map's images go (the cache would otherwise keep every texture of every map
		// played in this session); images still in use stay alive through their materials
		static FString LastMap;
		if (!LastMap.IsEmpty() && !LastMap.Equals(BspName, ESearchCase::IgnoreCase))
		{
			FQLQuakeAssets::Get().ResetImages();
		}
		LastMap = BspName;
	}
	const FString Path = FString::Printf(TEXT("maps/%s.bsp"), *BspName.ToLower());
	TArray<uint8> Data;
	if (!FQLQuakeFS::Get().ReadFile(Path, Data))
	{
		// a client without this map: get it from the server (only the server needs extra maps)
		if (GetNetMode() == NM_Client)
		{
			StartMapDownload();
			return;
		}
		UE_LOG(LogQL, Error, TEXT("Quake map %s not found (\"maplist\" lists the maps, \"fs_path\" the searched folders)"), *Path);
		return;
	}
	FQ3BspFile Bsp;
	FString Error;
	if (!Bsp.Parse(Data, Error))
	{
		UE_LOG(LogQL, Error, TEXT("Quake map %s: %s"), *Path, *Error);
		return;
	}
	bLoaded = true;

	// Brightness: lightmaps shifted like Quake (hue kept), the whole picture x 2^r_overBrightBits in gamma space
	// (like the old gamma ramp), and the fixed camera exposure (r_exposure, EV100) compensated.
	const int32 LightmapShift = FMath::Max(QLCvars::MapOverBrightBits() - QLCvars::OverBrightBits(), 0);
	const float Display = FMath::Pow(static_cast<float>(1 << QLCvars::OverBrightBits()), 2.2f);
	const float Brightness = Display * FMath::Pow(2.f, QLCvars::Exposure());

	// brush models of triggers are only volumes; everything else (world, func_*) is drawn and solid
	TSet<int32> TriggerModels;
	for (const FQ3BspEntity& Entity : Bsp.Entities)
	{
		if (Entity.Get(TEXT("classname")).StartsWith(TEXT("trigger_")) && Entity.ModelIndex() > 0)
		{
			TriggerModels.Add(Entity.ModelIndex());
		}
	}
	// an entity with an origin brush (turning parts, trains): the compiler stored its model relative to the origin;
	// a model that already lies around its "origin" was built in place
	ModelOrigin.Reset();
	for (const FQ3BspEntity& Entity : Bsp.Entities)
	{
		const int32 Model = Entity.ModelIndex();
		if (Model > 0 && Bsp.Models.IsValidIndex(Model) && Entity.Has(TEXT("origin")))
		{
			FVector Min, Max;
			ModelBox(Bsp.Models[Model], Min, Max);
			const FVector Origin = FromQ3(Entity.Origin());
			if (!FBox(Min, Max).ExpandBy(64.0).IsInside(Origin))
			{
				ModelOrigin.Add(Model, Origin);
			}
		}
	}
	// brush models of entities that belong to other game types ("gametype" "duel" on tornado): not there at all
	OffModels.Reset();
	const int32 GameType = QLCvars::GameType();
	for (const FQ3BspEntity& Entity : Bsp.Entities)
	{
		if (Entity.ModelIndex() > 0 && !InGameType(Entity, GameType))
		{
			OffModels.Add(Entity.ModelIndex());
		}
	}
	// doors, platforms and the like: own meshes and collision (a turning part keeps its collision in the world)
	BuildMovers(Bsp);
	TSet<int32> SolidModels;
	for (int32 M = 0; M < Bsp.Models.Num(); ++M)
	{
		const int32* Mover = MoverOfModel.Find(M);
		if (!TriggerModels.Contains(M) && !OffModels.Contains(M) && (!Mover || Movers->Movers[*Mover].IsTurning()))
		{
			SolidModels.Add(M);
		}
	}

	FQLHDTextures::Get().Reset(); // r_hdTextures: the list and the pack read fresh for every map
	// the light grid first: r_ue5Graphics gives every surface vertex its light direction from it
	FQLLightGrid::Get().Build(Bsp, LightmapShift);
	// r_realism: only where something is drawn (not on a dedicated server or the headless host)
	bRealism = QLCvars::Realism() && GetNetMode() != NM_DedicatedServer && FApp::CanEverRender();
	// r_lumenSun: only a map with a sky gets the sun from it
	bLumenSun = false;
	if (QLCvars::LumenSun() && GetNetMode() != NM_DedicatedServer)
	{
		for (const FQ3BspFace& Face : Bsp.Faces)
		{
			if (Bsp.Textures.IsValidIndex(Face.Texture) && (Bsp.Textures[Face.Texture].Flags & Q3Bsp::Surf::Sky))
			{
				bLumenSun = true;
				break;
			}
		}
	}
	BuildSurfaces(Bsp, Brightness * QLCvars::Intensity(), LightmapShift);
	if (QLCvars::UE5Graphics() > 0 && !bLumenSun)
	{
		// r_ue5Graphics: the lit surfaces get the map's baked light, its lamps and the explosions - the actor's own sun
		// and sky light would lay a flat grey over them
		Sun->SetVisibility(false);
		SkyLight->SetVisibility(false);
	}
	if (bHDLighting && SkyLight)
	{
		SkyLight->SourceType = ESkyLightSourceType::SLS_CapturedScene;
		SkyLight->RecaptureSky();
	}
	if (bHDLighting || bUE5Lights)
	{
		SpawnHDLights();
	}
	BuildCollision(Bsp, SolidModels);
	if (UQLWorldSubsystem* Subsystem = GetWorld()->GetSubsystem<UQLWorldSubsystem>())
	{
		Subsystem->SetMovers(Movers->IsEmpty() ? nullptr : Movers);
	}
	Movers->UpdatePositions(MoverTime()); // platforms down before the items are placed
	Movers->TakeSounds();
	BuildEntities(Bsp);
	BuildSky(Bsp, Brightness);
	if constexpr (bLumenLightProxies)
	{
		if (bLumenSun && !(QLCvars::LumenRayTracing() && GRHISupportsRayTracing && IsRayTracingAllowed()))
		{
			SpawnLightProxies(Bsp);
		}
	}
	if (bLumenSun)
	{
		// r_lumenSun: the sky lights the map (captured from the sky box) and a sun shines from a point of it
		SkyLight->SetVisibility(true);
		SkyLight->SourceType = ESkyLightSourceType::SLS_CapturedScene;
		SkyLight->SetIntensity(1.f);
		SkyLight->RecaptureSky();
		if (bRealism)
		{
			PlaceRealismSun();
		}
		else
		{
			RollLumenSun();
		}
	}
	// Quake has no air: the sky atmosphere's aerial perspective would lay its blue haze over the far sky box (r_fastSky 1
	// black came out navy) and over distant walls. The atmosphere itself stays: the sky light captures it for players
	// and items (without it the capture is black and the engine warns on screen).
	if (Atmosphere)
	{
		Atmosphere->SetAerialPespectiveViewDistanceScale(0.f);
		Atmosphere->SetAerialPerspectiveStartDepth(1000.f);
	}

	// the original look: no filmic tone curve, no bloom, no ambient occlusion
	PostProcess = NewObject<UPostProcessComponent>(this, NAME_None, RF_Transient | RF_TextExportTransient);
	AdoptPart(PostProcess);
	PostProcess->bUnbound = true;
	FPostProcessSettings& PP = PostProcess->Settings;
	PP.bOverride_ToneCurveAmount = true;
	PP.ToneCurveAmount = 0.f;
	PP.bOverride_BloomIntensity = true;
	PP.BloomIntensity = 0.f;
	PP.bOverride_AmbientOcclusionIntensity = true;
	PP.AmbientOcclusionIntensity = 0.f;
	PP.bOverride_BlueCorrection = true;
	PP.BlueCorrection = 0.f;
	PP.bOverride_ExpandGamut = true;
	PP.ExpandGamut = 0.f;
	PP.bOverride_LocalExposureHighlightContrastScale = true;
	PP.LocalExposureHighlightContrastScale = 1.f;
	PP.bOverride_LocalExposureShadowContrastScale = true;
	PP.LocalExposureShadowContrastScale = 1.f;
	if (QLCvars::UE5Graphics() > 0)
	{
		// r_ue5Graphics: the bright parts (lava, lamps, highlights) glow, corners and gaps darken, the glossy floors
		// reflect - the colors stay Quake's (no tone curve)
		PP.BloomIntensity = 0.45f;
		PP.bOverride_BloomThreshold = true;
		PP.BloomThreshold = 0.9f;
		PP.AmbientOcclusionIntensity = 0.65f;
		PP.bOverride_AmbientOcclusionRadius = true;
		PP.AmbientOcclusionRadius = 120.f;
		PP.bOverride_ScreenSpaceReflectionIntensity = true;
		PP.ScreenSpaceReflectionIntensity = 100.f;
		PP.bOverride_ScreenSpaceReflectionQuality = true;
		PP.ScreenSpaceReflectionQuality = 100.f;
		PP.bOverride_ScreenSpaceReflectionMaxRoughness = true;
		PP.ScreenSpaceReflectionMaxRoughness = 0.75f;
	}
	if (bRealism)
	{
		// r_realism: deeper corners and contact shadows, every glossy surface reflects (the camera's look is the pawn's)
		PP.AmbientOcclusionIntensity = 0.85f;
		PP.AmbientOcclusionRadius = 160.f;
		PP.ScreenSpaceReflectionMaxRoughness = 0.85f;
		PP.BloomIntensity = 0.6f;
		PP.BloomThreshold = 0.8f;
	}
	PostProcess->RegisterComponent();
	if (bRealism)
	{
		SetupRealism();
	}

	UE_LOG(LogQL, Display, TEXT("Quake map %s (IBSP %d) loaded in %.0f ms: %d faces, %d brushes, %d spawns, %d items"), *BspName, Bsp.Version,
		(FPlatformTime::Seconds() - StartSeconds) * 1000.0, Bsp.Faces.Num(), Bsp.Brushes.Num(), Spawns.Num(), Items.Num());
}

void AQLBspMap::BuildSurfaces(const FQ3BspFile& Bsp, float Brightness, int32 LightmapShift)
{
	FQLQuakeAssets& Assets = FQLQuakeAssets::Get();

	TArray<UTexture2D*> Lightmaps;
	for (int32 L = 0; L < Bsp.Lightmaps.Num(); ++L)
	{
		const TArray<uint8>& Source = Bsp.Lightmaps[L];
		constexpr int32 Size = FQ3BspFile::LightmapSize;
		TArray<FColor> Pixels;
		Pixels.SetNumUninitialized(Size * Size);
		for (int32 I = 0; I < Size * Size; ++I)
		{
			Pixels[I] = ShiftLight(Source[I * 3], Source[I * 3 + 1], Source[I * 3 + 2], 255, LightmapShift);
		}
		Lightmaps.Add(Assets.CreateTexture(Pixels, Size, Size, true, true, FString::Printf(TEXT("%s_lightmap%d"), *BspName, L)));
	}

	TArray<FQ3Shader> Shaders;
	for (const FQ3BspTexture& Texture : Bsp.Textures)
	{
		Shaders.Add(Assets.FindShader(Texture.Name));
	}

	// fog volumes (fogparms): their color as the materials draw it (Quake shows the color as written: neither the
	// display's overbright nor r_intensity is on it, only the camera exposure is compensated), the plane they are seen
	// through and their distance to opaque, both in cm
	struct FFogInfo
	{
		FLinearColor Color = FLinearColor::Transparent; // A 1 = a working fog
		FLinearColor Plane = FLinearColor::Transparent; // normal out of the fog, distance
		float Distance = 0.f;
	};
	TArray<FFogInfo> FogInfos;
	for (const FQ3BspFog& Fog : Bsp.Fogs)
	{
		FFogInfo& Info = FogInfos.AddDefaulted_GetRef();
		const FQ3Shader FogShader = Assets.FindShader(Fog.Shader);
		if (!FogShader.bFog || FogShader.FogDistance <= 0.f || Fog.Brush < 0)
		{
			continue;
		}
		const float Scale = FMath::Pow(2.f, QLCvars::Exposure());
		Info.Color = FLinearColor(FMath::Pow(FogShader.FogColor.R, 2.2f) * Scale, FMath::Pow(FogShader.FogColor.G, 2.2f) * Scale,
			FMath::Pow(FogShader.FogColor.B, 2.2f) * Scale, 1.f);
		Info.Distance = FogShader.FogDistance * QL::UnitScale;
		if (Fog.VisibleSide >= 0)
		{
			const FQ3BspBrush& Brush = Bsp.Brushes[Fog.Brush];
			const FQ3BspPlane& Plane = Bsp.Planes[Bsp.BrushSides[Brush.FirstSide + Fog.VisibleSide].Plane];
			const FVector Normal = FromQ3(Plane.Normal);
			Info.Plane = FLinearColor(Normal.X, Normal.Y, Normal.Z, Plane.Dist * QL::UnitScale);
		}
	}
	// the same fog for models standing in a fog brush (players, items)
	FogVolumes.Reset();
	for (int32 F = 0; F < Bsp.Fogs.Num(); ++F)
	{
		const FQ3BspFog& Fog = Bsp.Fogs[F];
		if (FogInfos[F].Color.A <= 0.f || !Bsp.Brushes.IsValidIndex(Fog.Brush))
		{
			continue;
		}
		FFogVolume& Volume = FogVolumes.AddDefaulted_GetRef();
		const FQ3BspBrush& Brush = Bsp.Brushes[Fog.Brush];
		for (int32 Side = 0; Side < Brush.NumSides; ++Side)
		{
			const FQ3BspPlane& Plane = Bsp.Planes[Bsp.BrushSides[Brush.FirstSide + Side].Plane];
			Volume.Planes.Add(FPlane(FromQ3(Plane.Normal), Plane.Dist));
		}
		Volume.Color = FogInfos[F].Color;
		Volume.Plane = FogInfos[F].Plane;
		Volume.Distance = FogInfos[F].Distance;
	}
	FogMap = this;
	auto ApplyFog = [&FogInfos](UMaterialInstanceDynamic* Material, int32 Fog)
	{
		if (Material && FogInfos.IsValidIndex(Fog))
		{
			Material->SetVectorParameterValue(TEXT("FogColor"), FogInfos[Fog].Color);
			Material->SetVectorParameterValue(TEXT("FogPlane"), FogInfos[Fog].Plane);
			Material->SetScalarParameterValue(TEXT("FogDistance"), FogInfos[Fog].Distance);
		}
	};

	const bool bVertexLit = QLCvars::VertexLight();
	const bool bHDEmitters = FQLHDTextures::Get().IsEnabled() || QLCvars::UE5Graphics() > 0;
	Emitters.Reset();
	// r_realism with godrays: the painted light beams go, the real light in the air takes their place
	const bool bHideBeams = bRealism && QLCvars::RealismGodrays();
	int32 HiddenBeams = 0;
	// r_realism: every surface the map compiler lets glow (q3map_surfacelight) becomes a light too, in the average color
	// of its light image (or its own image), brightest channel 1
	TMap<FString, FLinearColor> GlowColors;
	auto GlowColor = [&GlowColors, &Assets](const FQ3Shader& Shader)
	{
		const FString Image = !Shader.LightImage.IsEmpty() ? Shader.LightImage : Shader.Image;
		if (const FLinearColor* Known = GlowColors.Find(Image))
		{
			return *Known;
		}
		FLinearColor Sum(1.f, 0.93f, 0.82f);
		TArray<FColor> Pixels;
		int32 W = 0, H = 0;
		if (Assets.ReadImagePixels(Image, Pixels, W, H) && Pixels.Num() > 0)
		{
			FLinearColor Total = FLinearColor::Black;
			for (const FColor& Pixel : Pixels)
			{
				Total += FLinearColor(Pixel);
			}
			const float Max = FMath::Max3(Total.R, Total.G, Total.B);
			if (Max > 0.f)
			{
				Sum = FLinearColor(Total.R / Max, Total.G / Max, Total.B / Max);
			}
		}
		return GlowColors.Add(Image, Sum);
	};
	const bool bFullbright = QLCvars::Fullbright() && (GetNetMode() != NM_Client || QLCvars::Cheats());
	// one mesh section per (mover, or below 0 for the world: -1 - its piece; shader, lightmap, fog volume or -1)
	TMap<TTuple<int32, int32, int32, int32>, FSection> Sections;
	// r_mapChunks (performance, user 23.11.: "more fps", "automatic, and it must make sense online"): every map, also a
	// downloaded one, is cut into cubes of 1024 u when it loads on this PC (a face goes whole into the cube of its center).
	// Each piece is its own component, drawn through the renderer's cached draw commands like a static mesh: pieces out of
	// sight or behind walls are left out, nothing is rebuilt per frame. Only the picture: collision, traces, the game on
	// the server and the network do not depend on it (every PC cuts its own copy the same way).
	const bool bChunks = QLCvars::MapChunks();
	constexpr double ChunkSize = 1024.0;
	TMap<FIntVector, int32> ChunkIds;
	TArray<FQ3BspVertex> Patch;
	TArray<int32> PatchIndices;
	int32 Missing = 0;
	for (int32 M = 0; M < Bsp.Models.Num(); ++M)
	{
		if (OffModels.Contains(M))
		{
			continue; // an entity of another game type
		}
		const FQ3BspModel& Model = Bsp.Models[M];
		// a mover's faces go into its own meshes (a turning part's around its pivot)
		const int32* MoverIndex = MoverOfModel.Find(M);
		const int32 Group = MoverIndex ? *MoverIndex : -1;
		const FVector Shift = ModelOrigin.FindRef(M) - (MoverIndex && Movers->Movers[Group].IsTurning() ? Movers->Movers[Group].Pivot : FVector::ZeroVector);
		for (int32 FaceIndex = Model.FirstFace; FaceIndex < Model.FirstFace + Model.NumFaces && FaceIndex < Bsp.Faces.Num(); ++FaceIndex)
		{
			const FQ3BspFace& Face = Bsp.Faces[FaceIndex];
			const FQ3BspTexture& Texture = Bsp.Textures[Face.Texture];
			const FQ3Shader& Shader = Shaders[Face.Texture];
			int32 FaceGroup = Group;
			if ((Texture.Flags & (Q3Bsp::Surf::NoDraw | Q3Bsp::Surf::Sky | Q3Bsp::Surf::Hint | Q3Bsp::Surf::Skip)) || Shader.bNoDraw || Shader.bSky
				|| Texture.Name.Equals(TEXT("noshader"), ESearchCase::IgnoreCase))
			{
				continue;
			}
			if (bHideBeams && IsPaintedBeam(Shader))
			{
				++HiddenBeams;
				continue;
			}

			// the face's vertices and triangles
			const FQ3BspVertex* Verts = nullptr;
			int32 NumVerts = 0;
			TArray<int32> Local;
			if (Face.Type == static_cast<int32>(Q3Bsp::EFaceType::Polygon) || Face.Type == static_cast<int32>(Q3Bsp::EFaceType::Mesh))
			{
				Verts = &Bsp.Vertices[Face.FirstVertex];
				NumVerts = Face.NumVertices;
				for (int32 K = 0; K + 2 < Face.NumMeshVerts; K += 3)
				{
					const int32 A = Bsp.MeshVerts[Face.FirstMeshVert + K];
					const int32 B = Bsp.MeshVerts[Face.FirstMeshVert + K + 1];
					const int32 C = Bsp.MeshVerts[Face.FirstMeshVert + K + 2];
					if (A >= 0 && B >= 0 && C >= 0 && A < NumVerts && B < NumVerts && C < NumVerts)
					{
						Local.Append({ A, B, C });
					}
				}
			}
			else if (Face.Type == static_cast<int32>(Q3Bsp::EFaceType::Patch))
			{
				Patch.Reset();
				PatchIndices.Reset();
				Bsp.TessellatePatch(Face, 8, Patch, PatchIndices);
				Verts = Patch.GetData();
				NumVerts = Patch.Num();
				Local = PatchIndices;
			}
			if (!Verts || Local.Num() == 0)
			{
				continue;
			}
			if (bChunks && Group < 0)
			{
				// the world's face into the piece of its center
				FVector Center = FVector::ZeroVector;
				for (int32 V = 0; V < NumVerts; ++V)
				{
					Center += FromQ3(Verts[V].Position);
				}
				Center = Center / FMath::Max(NumVerts, 1) + Shift;
				const FIntVector Cell(FMath::FloorToInt32(Center.X / ChunkSize), FMath::FloorToInt32(Center.Y / ChunkSize), FMath::FloorToInt32(Center.Z / ChunkSize));
				const int32* Known = ChunkIds.Find(Cell);
				FaceGroup = -1 - (Known ? *Known : ChunkIds.Add(Cell, ChunkIds.Num()));
			}
			// r_hdTextures: glowing surfaces become lights (grouped in 256 u cells)
			if (bHDEmitters)
			{
				const FString Name = Shader.Name.ToLower();
				const bool bLava = Name.Contains(TEXT("lava"));
				const bool bLamp = Name.Contains(TEXT("base_light")) || Name.Contains(TEXT("spotlamp")) || Name.Contains(TEXT("/light")) || Name.Contains(TEXT("lamp"));
				const bool bGlow = bRealism && !bLava && !bLamp && Shader.SurfaceLight > 0.f;
				if (bLava || bLamp || bGlow)
				{
					// r_realism: a glowing surface counts by its compiler light (q3map_surfacelight; 300 = like a lamp)
					const double Weight = bGlow ? FMath::Clamp(Shader.SurfaceLight / 300.0, 0.25, 4.0) : 1.0;
					const FLinearColor Color = bGlow ? GlowColor(Shader) : (bLava ? FLinearColor(1.f, 0.38f, 0.1f) : FLinearColor(1.f, 0.93f, 0.82f));
					for (int32 K = 0; K + 2 < Local.Num(); K += 3)
					{
						const FVector A = FromQ3(Verts[Local[K]].Position), B = FromQ3(Verts[Local[K + 1]].Position), C = FromQ3(Verts[Local[K + 2]].Position);
						const FVector Cross = FVector::CrossProduct(B - A, C - A);
						const double Area = Cross.Size() * 0.5;
						if (Area < 1.0)
						{
							continue;
						}
						const FVector Center = (A + B + C) / 3.0;
						const FIntVector Cell(FMath::FloorToInt32(Center.X / 256.0), FMath::FloorToInt32(Center.Y / 256.0), FMath::FloorToInt32(Center.Z / 256.0) * 2 + (bLava ? 1 : 0));
						FEmitter& E = Emitters.FindOrAdd(Cell);
						const double Weighted = Area * Weight;
						E.Sum += Center * Weighted;
						E.Normal += FromQ3(Verts[Local[K]].Normal) * Weighted;
						E.Color += Color * static_cast<float>(Weighted);
						E.Area += Weighted;
					}
				}
			}

			// r_vertexLight: the vertex colors light every surface (no lightmaps); r_fullbright: no light at all
			const bool bLightmap = !bVertexLit && !bFullbright && Face.Lightmap >= 0 && Shader.bLightmapped;
			const bool bVertexLight = !bFullbright && (bVertexLit || Face.Lightmap < 0 || Shader.bVertexColor);
			// in a fog volume: only the world's faces (a moving part would carry the fog's plane along)
			const int32 Fog = FaceGroup < 0 && FogInfos.IsValidIndex(Face.Fog) && FogInfos[Face.Fog].Color.A > 0.f ? Face.Fog : -1;
			FSection& Section = Sections.FindOrAdd(TTuple<int32, int32, int32, int32>(FaceGroup, Face.Texture, bLightmap ? Face.Lightmap : -1, Fog));
			const int32 Base = Section.Positions.Num();
			for (int32 V = 0; V < NumVerts; ++V)
			{
				const FQ3BspVertex& Vertex = Verts[V];
				// a decal (polygonOffset: the eyetoeye logo, marks painted on floors) a quarter unit in front of the surface it lies
				// on, like Quake's depth offset; on the same plane both would flicker into each other
				const FVector Lift = Shader.bPolygonOffset ? FromQ3(Vertex.Normal).GetSafeNormal() * 0.25 : FVector::ZeroVector;
				Section.Positions.Add((FromQ3(Vertex.Position) + Shift + Lift) * QL::UnitScale);
				Section.Normals.Add(FromQ3(Vertex.Normal).GetSafeNormal());
				Section.UV0.Add(FVector2D(Vertex.TexCoord.X, Vertex.TexCoord.Y));
				Section.UV1.Add(FVector2D(Vertex.LightmapCoord.X, Vertex.LightmapCoord.Y));
				Section.Colors.Add(bVertexLight
					? ShiftLight(Vertex.Color.R, Vertex.Color.G, Vertex.Color.B, Vertex.Color.A, LightmapShift)
					: FColor(255, 255, 255, Vertex.Color.A));
			}
			// winding: the mirrored y flips it; front faces must look along the vertex normals
			for (int32 K = 0; K + 2 < Local.Num(); K += 3)
			{
				const int32 A = Base + Local[K], B = Base + Local[K + 1], C = Base + Local[K + 2];
				const FVector Geometric = FVector::CrossProduct(Section.Positions[B] - Section.Positions[A], Section.Positions[C] - Section.Positions[A]);
				const FVector Wanted = Section.Normals[A] + Section.Normals[B] + Section.Normals[C];
				if (FVector::DotProduct(Geometric, Wanted) > 0.0)
				{
					Section.Indices.Append({ A, C, B });
				}
				else
				{
					Section.Indices.Append({ A, B, C });
				}
			}
		}
	}

	// layer 0 (the base) in one component, every further shader stage in its own component on top,
	// drawn in stage order and lifted a hair off the surface so it never flickers against the base
	// (per mover: its own layer meshes, moved every frame)
	TMap<int32, TArray<UQLMeshComponent*>> GroupMeshes;
	auto LayerMesh = [&](int32 Group, int32 Layer)
	{
		TArray<UQLMeshComponent*>& LayerMeshes = GroupMeshes.FindOrAdd(Group);
		while (LayerMeshes.Num() <= Layer)
		{
			UQLMeshComponent* Part = NewMeshPart();
			Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			// r_lumenSun: the map's own surfaces throw the sun's shadows (roofs, walls); the stages on top do not.
			// r_realism: also the shadows of the lamps (lights made from glowing surfaces) on maps without a sky
			Part->SetCastShadow((bLumenSun || bRealism) && LayerMeshes.Num() == 0);
			if (Group >= 0)
			{
				Part->SetMobility(EComponentMobility::Movable);
			}
			else
			{
				Part->SetStaticDraw(bChunks); // the world's pieces never change: cached draw commands
			}
			// the map's stages in their order, all before the effects, players and items (priority 0): like Quake's
			// shader sort, a beam or explosion is never painted over by a translucent map stage (the LG beam
			// vanished behind multi-stage floors)
			Part->TranslucencySortPriority = -100 + LayerMeshes.Num();
			LayerMeshes.Add(Part);
		}
		return LayerMeshes[Layer];
	};
	int32 SectionCount = 0;
	const TArray<FVector2D> NoUV;
	const TArray<FProcMeshTangent> NoTangents;
	const float Calibrate = CVarCalibrate.GetValueOnGameThread();
	int32 HDSections = 0;
	int32 UE5Sections = 0;
	int32 RealismOverlays = 0;
	// one shader stage drawn the Quake way into the layer component MeshLayer (lifted a hair per layer)
	auto AddQuakeLayer = [&](int32 Group, const FSection& S, const FQ3Shader& Shader, int32 Layer, int32 MeshLayer, UTexture2D* Lightmap, int32 Fog)
	{
		UQLMeshComponent* Mesh = LayerMesh(Group, MeshLayer);
		TArray<FVector> Positions = S.Positions;
		if (MeshLayer > 0)
		{
			for (int32 V = 0; V < Positions.Num(); ++V)
			{
				Positions[V] += S.Normals[V] * (0.03 * MeshLayer * QL::UnitScale);
			}
		}
		const int32 Section = Mesh->GetNumSections();
		// rgbGen identity on a stage the lightmap does not light: white, not the vertex light (a vertex lit lamp or
		// fog surface was as dark as its vertex colors; the fog surface filtered everything below it nearly black)
		const bool bWhite = Shader.Layers.IsValidIndex(Layer) && Shader.Layers[Layer].bIdentity && !Shader.Layers[Layer].bLit;
		TArray<FColor> WhiteColors;
		if (bWhite)
		{
			WhiteColors = S.Colors;
			for (FColor& Color : WhiteColors)
			{
				Color.R = Color.G = Color.B = 255;
			}
		}
		Mesh->CreateMeshSection(Section, Positions, S.Indices, S.Normals, S.UV0, S.UV1, NoUV, NoUV, bWhite ? WhiteColors : S.Colors, NoTangents, false);
		UMaterialInstanceDynamic* Material = Shader.Layers.IsValidIndex(Layer)
			? Assets.MakeLayerMaterial(this, Shader.Layers[Layer], Lightmap, Brightness)
			: Assets.MakeMaterial(this, Shader, Lightmap, Brightness);
		if (Calibrate > 0.f)
		{
			Material->SetTextureParameterValue(TEXT("Base"), Assets.White());
			Material->SetTextureParameterValue(TEXT("Lightmap"), Assets.White());
			Material->SetScalarParameterValue(TEXT("Brightness"), Brightness * Calibrate);
		}
		else
		{
			ApplyFog(Material, Fog);
		}
		Mesh->SetMaterial(Section, Material);
		const FString& Image = Shader.Layers.IsValidIndex(Layer) ? Shader.Layers[Layer].Image : Shader.Image;
		Missing += Assets.LoadQuakeImage(Image, Shader.bClamp) ? 0 : 1;
		++SectionCount;
	};
	for (TPair<TTuple<int32, int32, int32, int32>, FSection>& Pair : Sections)
	{
		const int32 Group = Pair.Key.Get<0>();
		const FQ3Shader& Shader = Shaders[Pair.Key.Get<1>()];
		FSection& S = Pair.Value;
		UTexture2D* Lightmap = Pair.Key.Get<2>() >= 0 ? Lightmaps[Pair.Key.Get<2>()] : nullptr;
		const int32 Fog = Pair.Key.Get<3>();
		// r_hdTextures: a photo material in place of the shader's stages (the map's light stays); r_ue5Graphics: the
		// same lit material made from the shader's own texture (relief, gloss, reflections) for every simple surface;
		// r_realism: also for shaders with more stages (the surface lit, its glows and details drawn on top), grates
		// and scaled textures - the floors that stayed flat before
		const FQLHDEntry* HD = Calibrate > 0.f ? nullptr : FQLHDTextures::Get().Find(Shader.Name);
		bool bShiny = false;
		const bool bRealismLit = !HD && bRealism && Calibrate <= 0.f && RealismSurface(Shader, bShiny);
		if (!HD && Calibrate <= 0.f && QLCvars::UE5Graphics() > 0 && (bRealism ? bRealismLit : UE5Surface(Shader)))
		{
			HD = bRealism ? FQLHDTextures::Get().GeneratedRealism(Shader, bShiny) : FQLHDTextures::Get().Generated(Shader);
		}
		if (HD)
		{
			if (UMaterialInstanceDynamic* Material = FQLHDTextures::Get().MakeMaterial(this, *HD, Lightmap, Brightness))
			{
				ApplyFog(Material, Fog);
				TArray<FVector> TangentNormals;
				TArray<FProcMeshTangent> Tangents;
				UKismetProceduralMeshLibrary::CalculateTangentsForMesh(S.Positions, S.Indices, S.UV0, TangentNormals, Tangents);
				UQLMeshComponent* Mesh = LayerMesh(Group, 0);
				const int32 Section = Mesh->GetNumSections();
				const bool bGenerated = HD->Asset.StartsWith(TEXT("@gen:"));
				if (bGenerated)
				{
					// r_ue5Graphics: the light grid at every vertex - UV2 = direction x, y; UV3 = direction z, directed share
					TArray<FVector2D> LightXY, LightZ;
					LightXY.SetNumUninitialized(S.Positions.Num());
					LightZ.SetNumUninitialized(S.Positions.Num());
					const FTransform& ToWorld = Mesh->GetComponentTransform();
					for (int32 V = 0; V < S.Positions.Num(); ++V)
					{
						const FQLModelLight Light = FQLLightGrid::Get().Sample(ToWorld.TransformPosition(S.Positions[V]) + S.Normals[V] * (8.0 * QL::UnitScale));
						const double Ambient = Light.Ambient.X + Light.Ambient.Y + Light.Ambient.Z;
						const double Directed = Light.Directed.X + Light.Directed.Y + Light.Directed.Z;
						LightXY[V] = FVector2D(Light.Dir.X, Light.Dir.Y);
						LightZ[V] = FVector2D(Light.Dir.Z, Directed / FMath::Max(Ambient + Directed, 1.0));
					}
					Mesh->CreateMeshSection(Section, S.Positions, S.Indices, S.Normals, S.UV0, S.UV1, LightXY, LightZ, S.Colors, Tangents, false);
					++UE5Sections;
				}
				else
				{
					Mesh->CreateMeshSection(Section, S.Positions, S.Indices, S.Normals, S.UV0, S.UV1, NoUV, NoUV, S.Colors, Tangents, false);
					++HDSections;
				}
				if (bGenerated && bLumenSun)
				{
					// r_lumenSun: the sun and Lumen light the surface; the baked light only fills in. r_realism keeps
					// more of it (rooms away from the sun stayed nearly black; the eye adapts to the rest)
					Material->SetScalarParameterValue(TEXT("Brightness"), Brightness * (bRealism ? FMath::Max(QLCvars::LumenBaked(), 0.75f) : QLCvars::LumenBaked()));
					Material->SetScalarParameterValue(TEXT("HDDiffuse"), 1.f);
				}
				else if (bGenerated && bRealism)
				{
					// r_realism without a sky: the lamps' real light (with shadows) adds to the baked light
					Material->SetScalarParameterValue(TEXT("HDDiffuse"), 0.5f);
				}
				Mesh->SetMaterial(Section, Material);
				++SectionCount;
				if (bRealismLit)
				{
					// the shader's other stages on top the Quake way (glows, details, decals of the surface), except
					// Quake's fake reflection: the real reflections took its place
					int32 MeshLayer = 1;
					for (int32 Layer = 1; Layer < Shader.Layers.Num(); ++Layer)
					{
						if (!Shader.Layers[Layer].bEnvironment)
						{
							AddQuakeLayer(Group, S, Shader, Layer, MeshLayer++, Lightmap, Fog);
							++RealismOverlays;
						}
					}
				}
				continue;
			}
		}
		if (Calibrate > 0.f)
		{
			for (FColor& Color : S.Colors)
			{
				Color = FColor::White;
			}
		}
		const int32 NumLayers = Calibrate > 0.f ? 1 : FMath::Max(Shader.Layers.Num(), 1);
		for (int32 Layer = 0; Layer < NumLayers; ++Layer)
		{
			AddQuakeLayer(Group, S, Shader, Layer, Layer, Lightmap, Fog);
		}
	}
	MoverMeshes.Reset();
	for (TPair<int32, TArray<UQLMeshComponent*>>& Group : GroupMeshes)
	{
		for (UQLMeshComponent* Mesh : Group.Value)
		{
			if (Group.Key >= 0)
			{
				const FQLMovers::FMover& Mover = Movers->Movers[Group.Key];
				Mesh->SetRelativeLocation(Mover.Pivot * QL::UnitScale * (Mover.IsTurning() ? 1.0 : 0.0));
				MoverMeshes.FindOrAdd(Group.Key).Add(Mesh);
			}
			Mesh->RegisterComponent();
		}
	}
	int32 WorldLayers = 0;
	int32 WorldParts = 0;
	for (const TPair<int32, TArray<UQLMeshComponent*>>& Group : GroupMeshes)
	{
		if (Group.Key < 0)
		{
			WorldLayers = FMath::Max(WorldLayers, Group.Value.Num());
			WorldParts += Group.Value.Num();
		}
	}
	UE_LOG(LogQL, Display, TEXT("Quake map %s: %d mesh sections in %d layers, %d lightmaps, %d missing images, %d moving parts; r_mapChunks %d: %d pieces of %.0f u, %d world components"),
		*BspName, SectionCount, WorldLayers, Lightmaps.Num(), Missing, MoverMeshes.Num(), bChunks ? 1 : 0, ChunkIds.Num(), ChunkSize, WorldParts);
	if (HDSections > 0)
	{
		// the HD surfaces reflect the map itself: the sky light captures it once (no sun on the walls indoors)
		UE_LOG(LogQL, Display, TEXT("Quake map %s: %d sections with HD textures"), *BspName, HDSections);
		bHDLighting = true;
	}
	if (UE5Sections > 0)
	{
		// r_ue5Graphics: the glowing surfaces as real lights (with shadows); no captured sky light (it laid a milky sheen
		// over the baked light)
		UE_LOG(LogQL, Display, TEXT("Quake map %s: %d sections with UE5 graphics"), *BspName, UE5Sections);
		bUE5Lights = true;
	}
	if (bRealism)
	{
		UE_LOG(LogQL, Display, TEXT("Quake map %s: r_realism - %d lit sections, %d Quake stages on top of them, %d painted light beams hidden"),
			*BspName, UE5Sections, RealismOverlays, HiddenBeams);
	}
	// r_ue5Graphics: reflections and ambient occlusion while this map is up (undone in EndPlay)
	bUE5Rendering = QLCvars::UE5Graphics() > 0 && GetNetMode() != NM_DedicatedServer;
	SetUE5Rendering(bUE5Rendering);
	bLumenRendering = bLumenSun;
	// a ray tracing card traces the map itself; otherwise Lumen sees only the screen (the light proxies are archived)
	bLumenHardware = bLumenSun && QLCvars::LumenRayTracing() && GRHISupportsRayTracing && IsRayTracingAllowed();
	SetLumenRendering(bLumenRendering, bLumenHardware);
	UE_LOG(LogQL, Display, TEXT("Quake map %s: Lumen %s"), *BspName, !bLumenSun ? TEXT("off")
		: (bLumenHardware ? TEXT("with hardware ray tracing") : (bLumenLightProxies ? TEXT("with the light proxies") : TEXT("without ray tracing (screen traces)"))));
}

void AQLBspMap::BuildCollision(const FQ3BspFile& Bsp, const TSet<int32>& SolidModels)
{
	// Movement, shots and projectiles use Quake's own brush traces (FQLBrushCollision): exact brush planes,
	// side flags and the 0.125 u stop, like Quake. The engine only gets the solid brushes as convex hulls for
	// physics (gibs); they ignore the movement and shot channels.
	TSharedRef<FQLBrushCollision> Collision = MakeShared<FQLBrushCollision>();
	auto SurfaceFlags = [](int32 Q3Flags)
	{
		uint32 Flags = 0;
		Flags |= (Q3Flags & Q3Bsp::Surf::Slick) ? QMove::Surface::Slick : 0u;
		Flags |= (Q3Flags & Q3Bsp::Surf::NoDamage) ? QMove::Surface::NoDamage : 0u;
		Flags |= (Q3Flags & Q3Bsp::Surf::MetalSteps) ? QMove::Surface::MetalSteps : 0u;
		Flags |= (Q3Flags & Q3Bsp::Surf::NoSteps) ? QMove::Surface::NoSteps : 0u;
		return Flags;
	};

	// physics hulls, one engine part per 512 u cell (the broadphase then skips far cells)
	TMap<FIntVector, TArray<TArray<FVector>>> PhysicsCells;
	constexpr double CellSize = 512.0;

	int32 Liquids = 0, BrushCount = 0;
	TArray<FVector> Points;
	TArray<FQLBrushPlane> Sides;
	// the brushes of a model; bWorld: also liquids and physics hulls (movers only get Quake trace brushes)
	auto AddBrushes = [&](FQLBrushCollision& Target, int32 M, bool bWorld)
	{
		const FQ3BspModel& Model = Bsp.Models[M];
		const FVector Shift = ModelOrigin.FindRef(M);
		for (int32 B = Model.FirstBrush; B < Model.FirstBrush + Model.NumBrushes && B < Bsp.Brushes.Num(); ++B)
		{
			const FQ3BspBrush& Brush = Bsp.Brushes[B];
			const int32 Contents = Bsp.Textures[Brush.Texture].Contents;
			const bool bSolid = (Contents & Q3Bsp::Contents::Solid) != 0;
			const bool bClip = (Contents & Q3Bsp::Contents::PlayerClip) != 0;
			const bool bLiquid = (Contents & (Q3Bsp::Contents::Lava | Q3Bsp::Contents::Slime | Q3Bsp::Contents::Water)) != 0;
			if ((!bSolid && !bClip && !bLiquid) || !Bsp.BrushPoints(Brush, Points))
			{
				continue;
			}
			FBox Bounds(ForceInit);
			for (const FVector& P : Points)
			{
				Bounds += FromQ3(P) + Shift;
			}
			if (bLiquid && !bSolid)
			{
				if (bWorld)
				{
					const EQLContentsType Type = (Contents & Q3Bsp::Contents::Lava) ? EQLContentsType::Lava
						: (Contents & Q3Bsp::Contents::Slime) ? EQLContentsType::Slime : EQLContentsType::Water;
					AddContents(Bounds.Min, Bounds.Max, Type);
					++Liquids;
				}
				continue;
			}
			// the brush's planes in game axes (y mirrored: the plane distance stays the same)
			Sides.Reset();
			for (int32 S = Brush.FirstSide; S < Brush.FirstSide + Brush.NumSides; ++S)
			{
				const FQ3BspBrushSide& Side = Bsp.BrushSides[S];
				const FQ3BspPlane& Plane = Bsp.Planes[Side.Plane];
				const int32 Q3Flags = (Side.Texture >= 0 && Side.Texture < Bsp.Textures.Num()) ? Bsp.Textures[Side.Texture].Flags : 0;
				const FVector Normal = FromQ3(Plane.Normal);
				Sides.Add({ Normal, static_cast<double>(Plane.Dist) + FVector::DotProduct(Normal, Shift), SurfaceFlags(Q3Flags) });
			}
			Target.AddBrush(Sides, Bounds, (bSolid ? QMove::Contents::Solid : 0u) | (bClip ? QMove::Contents::PlayerClip : 0u));
			++BrushCount;
			if (bSolid && bWorld)
			{
				TArray<FVector> Hull;
				Hull.Reserve(Points.Num());
				for (const FVector& P : Points)
				{
					Hull.Add((FromQ3(P) + Shift) * QL::UnitScale);
				}
				const FVector Cell = Bounds.GetCenter() / CellSize;
				PhysicsCells.FindOrAdd(FIntVector(FMath::FloorToInt32(Cell.X), FMath::FloorToInt32(Cell.Y), FMath::FloorToInt32(Cell.Z))).Add(MoveTemp(Hull));
			}
		}
	};

	// curved surfaces: thin facet brushes (4 u behind the surface) per triangle of a curvature-based tessellation
	int32 Facets = 0;
	TArray<FQ3BspVertex> Patch;
	TArray<int32> Indices;
	auto AddFacets = [&](FQLBrushCollision& Target, int32 M)
	{
		const FQ3BspModel& Model = Bsp.Models[M];
		const FVector Shift = ModelOrigin.FindRef(M);
		for (int32 FaceIndex = Model.FirstFace; FaceIndex < Model.FirstFace + Model.NumFaces && FaceIndex < Bsp.Faces.Num(); ++FaceIndex)
		{
			const FQ3BspFace& Face = Bsp.Faces[FaceIndex];
			const FQ3BspTexture& Texture = Bsp.Textures[Face.Texture];
			if (Face.Type != static_cast<int32>(Q3Bsp::EFaceType::Patch) || !(Texture.Contents & (Q3Bsp::Contents::Solid | Q3Bsp::Contents::PlayerClip))
				|| (Texture.Flags & Q3Bsp::Surf::NonSolid))
			{
				continue;
			}
			Patch.Reset();
			Indices.Reset();
			Bsp.TessellatePatch(Face, 6, Patch, Indices, 2.f);
			const uint32 Contents = (Texture.Contents & Q3Bsp::Contents::Solid) ? QMove::Contents::Solid : QMove::Contents::PlayerClip;
			const uint32 Flags = SurfaceFlags(Texture.Flags);
			for (int32 K = 0; K + 2 < Indices.Num(); K += 3)
			{
				const FQ3BspVertex& A = Patch[Indices[K]];
				const FQ3BspVertex& B = Patch[Indices[K + 1]];
				const FQ3BspVertex& C = Patch[Indices[K + 2]];
				Target.AddFacet(FromQ3(A.Position) + Shift, FromQ3(B.Position) + Shift, FromQ3(C.Position) + Shift, FromQ3(A.Normal + B.Normal + C.Normal), 4.0, Flags, Contents);
				++Facets;
			}
		}
	};
	for (int32 M : SolidModels)
	{
		AddBrushes(*Collision, M, true);
		AddFacets(*Collision, M);
	}
	// doors, platforms, buttons, bobbing parts: their own brushes, traced where the part is now
	if (Movers.IsValid())
	{
		for (FQLMovers::FMover& Mover : Movers->Movers)
		{
			if (Mover.IsTurning())
			{
				continue; // turns only on screen, its brushes are part of the world
			}
			TSharedRef<FQLBrushCollision> Own = MakeShared<FQLBrushCollision>();
			AddBrushes(*Own, Mover.Model, false);
			AddFacets(*Own, Mover.Model);
			Own->Finish();
			if (Own->NumBrushes() > 0)
			{
				Mover.Collision = Own;
			}
		}
	}
	Collision->Finish();
	if (UQLWorldSubsystem* Subsystem = GetWorld()->GetSubsystem<UQLWorldSubsystem>())
	{
		Subsystem->SetBrushCollision(Collision);
	}

	for (TPair<FIntVector, TArray<TArray<FVector>>>& Pair : PhysicsCells)
	{
		UProceduralMeshComponent* Part = NewPhysicsPart();
		Part->SetVisibility(false);
		Part->bUseComplexAsSimpleCollision = false;
		Part->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
		Part->SetCollisionResponseToChannel(QL::PlayerMoveChannel, ECR_Ignore);
		Part->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
		Part->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
		Part->SetCollisionConvexMeshes(Pair.Value);
		Part->RegisterComponent();
	}
	UE_LOG(LogQL, Display, TEXT("Quake map %s: %d brushes and %d curve facets for Quake traces (%d planes), %d physics parts, %d liquid volumes"), *BspName,
		BrushCount, Facets, Collision->NumPlanes(), PhysicsCells.Num(), Liquids);
}

FString AQLBspMap::LocationName(const QMove::Vec3& Point) const
{
	const FVector P(Point.X, Point.Y, Point.Z);
	const TPair<FVector, FString>* Best = nullptr;
	double BestDist = TNumericLimits<double>::Max();
	for (const TPair<FVector, FString>& L : Locations)
	{
		const double Dist = FVector::DistSquared(L.Key, P);
		if (Dist < BestDist)
		{
			BestDist = Dist;
			Best = &L;
		}
	}
	return Best ? Best->Value : FString();
}

int32 AQLBspMap::GetRaceStageCount() const
{
	if (RacePoints.Num() >= 2)
	{
		return RacePoints.Num();
	}
	const bool bStart = RaceVolumes.ContainsByPredicate([](const FRaceVolume& V) { return V.Kind == 0; });
	const bool bFinish = RaceVolumes.ContainsByPredicate([](const FRaceVolume& V) { return V.Kind == 2; });
	return bStart && bFinish ? RaceCheckpoints + 2 : 0;
}

void AQLBspMap::BuildEntities(const FQ3BspFile& Bsp)
{
	Speakers.Reset();
	// race_point: the start has no targetname, each one targets the next, the finish targets nothing
	RacePoints.Reset();
	{
		TMap<FString, const FQ3BspEntity*> Points;
		const FQ3BspEntity* Start = nullptr;
		for (const FQ3BspEntity& Entity : Bsp.Entities)
		{
			if (Entity.Get(TEXT("classname")).Equals(TEXT("race_point"), ESearchCase::IgnoreCase))
			{
				if (Entity.Has(TEXT("targetname")))
				{
					Points.Add(Entity.Get(TEXT("targetname")).ToLower(), &Entity);
				}
				else if (!Start)
				{
					Start = &Entity;
				}
			}
		}
		for (const FQ3BspEntity* Point = Start; Point && RacePoints.Num() < 256;)
		{
			RacePoints.Add(FromQ3(Point->Origin()));
			const FQ3BspEntity* const* Next = Point->Has(TEXT("target")) ? Points.Find(Point->Get(TEXT("target")).ToLower()) : nullptr;
			Point = Next ? *Next : nullptr;
		}
		if (RacePoints.Num() > 0)
		{
			UE_LOG(LogQL, Display, TEXT("Quake map %s: race with %d points"), *BspName, RacePoints.Num());
		}
	}
	// defrag timers: trigger brushes that target a target_startTimer, target_checkpoint or target_stopTimer
	RaceVolumes.Reset();
	RaceCheckpoints = 0;
	{
		TMap<FString, uint8> TimerKind;
		TMap<FString, int32> CheckpointOf;
		for (const FQ3BspEntity& Entity : Bsp.Entities)
		{
			const FString Class = Entity.Get(TEXT("classname")).ToLower();
			const int32 Kind = Class == TEXT("target_starttimer") ? 0 : Class == TEXT("target_checkpoint") ? 1 : Class == TEXT("target_stoptimer") ? 2 : -1;
			if (Kind >= 0 && Entity.Has(TEXT("targetname")))
			{
				const FString Name = Entity.Get(TEXT("targetname")).ToLower();
				TimerKind.Add(Name, static_cast<uint8>(Kind));
				if (Kind == 1 && !CheckpointOf.Contains(Name))
				{
					CheckpointOf.Add(Name, RaceCheckpoints++);
				}
			}
		}
		for (const FQ3BspEntity& Entity : Bsp.Entities)
		{
			const int32 Model = Entity.ModelIndex();
			const FString Target = Entity.Get(TEXT("target")).ToLower();
			const uint8* Kind = Target.IsEmpty() ? nullptr : TimerKind.Find(Target);
			if (!Kind || Model <= 0 || !Bsp.Models.IsValidIndex(Model) || !Entity.Get(TEXT("classname")).StartsWith(TEXT("trigger_")))
			{
				continue;
			}
			const FVector A = FromQ3(Bsp.Models[Model].Mins);
			const FVector B = FromQ3(Bsp.Models[Model].Maxs);
			FRaceVolume& Volume = RaceVolumes.AddDefaulted_GetRef();
			Volume.Box = FBox(A.ComponentMin(B), A.ComponentMax(B));
			Volume.Kind = *Kind;
			Volume.Checkpoint = *Kind == 1 ? CheckpointOf.FindRef(Target) : -1;
		}
		if (RaceVolumes.Num() > 0)
		{
			UE_LOG(LogQL, Display, TEXT("Quake map %s: race with defrag timers (%d trigger volumes, %d checkpoints)"), *BspName, RaceVolumes.Num(), RaceCheckpoints);
		}
	}
	// target_location: the place names the team overlay shows (Quake color codes ^1 ... dropped)
	Locations.Reset();
	for (const FQ3BspEntity& Entity : Bsp.Entities)
	{
		if (Entity.Get(TEXT("classname")).Equals(TEXT("target_location"), ESearchCase::IgnoreCase) && Entity.Has(TEXT("message")))
		{
			const FString& Message = Entity.Get(TEXT("message"));
			FString Plain;
			for (int32 C = 0; C < Message.Len(); ++C)
			{
				if (Message[C] == TEXT('^') && C + 1 < Message.Len())
				{
					++C;
					continue;
				}
				Plain.AppendChar(Message[C]);
			}
			Locations.Add(TPair<FVector, FString>(FromQ3(Entity.Origin()), Plain.TrimStartAndEnd()));
		}
	}
	TMap<FString, const FQ3BspEntity*> ByName;
	TMultiMap<FString, const FQ3BspEntity*> Named;
	TSet<FString> Targeted;
	for (const FQ3BspEntity& Entity : Bsp.Entities)
	{
		if (Entity.Has(TEXT("targetname")))
		{
			ByName.Add(Entity.Get(TEXT("targetname")).ToLower(), &Entity);
			Named.Add(Entity.Get(TEXT("targetname")).ToLower(), &Entity);
		}
		if (Entity.Has(TEXT("target")))
		{
			Targeted.Add(Entity.Get(TEXT("target")).ToLower());
		}
	}
	// does firing this targetname reach an entity of that class (directly or through target_relay / target_delay)?
	TFunction<bool(const FString&, const TCHAR*, int32)> Reaches = [&](const FString& Name, const TCHAR* Class, int32 Depth)
	{
		TArray<const FQ3BspEntity*> Found;
		Named.MultiFind(Name, Found);
		for (const FQ3BspEntity* Next : Found)
		{
			const FString NextClass = Next->Get(TEXT("classname")).ToLower();
			if (NextClass == Class)
			{
				return true;
			}
			if (Depth < 8 && (NextClass == TEXT("target_relay") || NextClass == TEXT("target_delay")) && Reaches(Next->Get(TEXT("target")).ToLower(), Class, Depth + 1))
			{
				return true;
			}
		}
		return false;
	};
	SpotTargets.Reset();

	FQLTraceProvider Trace;
	Trace.Init(GetWorld(), nullptr);
	const QMove::Vec3 ItemMins(-QMove::ItemHalfSize, -QMove::ItemHalfSize, -QMove::ItemHalfSize);
	const QMove::Vec3 ItemMaxs(QMove::ItemHalfSize, QMove::ItemHalfSize, QMove::ItemHalfSize);

	TArray<FVector4> OtherSpawns;
	for (int32 T = 0; T < 2; ++T)
	{
		TeamSpawns[T][0].Reset();
		TeamSpawns[T][1].Reset();
		bFlagBase[T] = false;
	}
	int32 JumpPads = 0, Teleporters = 0, DeathZones = 0, GiftItems = 0;
	HurtZones.Reset();
	const int32 GameType = QLCvars::GameType();
	for (const FQ3BspEntity& Entity : Bsp.Entities)
	{
		const FString ClassName = Entity.Get(TEXT("classname")).ToLower();
		const FVector Origin = FromQ3(Entity.Origin());
		if (!InGameType(Entity, GameType))
		{
			continue;
		}

		if (ClassName == TEXT("team_ctf_redflag") || ClassName == TEXT("team_ctf_blueflag"))
		{
			// the flag stands on the floor like an item (its touch box center 15 u above it)
			FVector Center = Origin;
			QMove::TraceResult Down;
			const QMove::Vec3 Start(static_cast<float>(Origin.X), static_cast<float>(Origin.Y), static_cast<float>(Origin.Z) + 1.f);
			Trace.Trace(Down, Start, Start - QMove::Vec3(0.f, 0.f, 4096.f), ItemMins, ItemMaxs);
			if (!Down.bStartSolid && Down.Fraction < 1.f)
			{
				Center = FVector(Down.EndPos.X, Down.EndPos.Y, Down.EndPos.Z);
			}
			const int32 Index = ClassName == TEXT("team_ctf_redflag") ? 0 : 1;
			FlagBases[Index] = FVector4(Center.X, Center.Y, Center.Z, -Entity.Angle());
			bFlagBase[Index] = true;
			continue;
		}
		if (Entity.Has(TEXT("target")) && (ClassName == TEXT("info_player_deathmatch") || ClassName == TEXT("info_player_start")
			|| (ClassName.StartsWith(TEXT("team_ctf_")) && (ClassName.EndsWith(TEXT("spawn")) || ClassName.EndsWith(TEXT("player"))))))
		{
			// a spawn point fires its target at the player who spawns there (respawn freebies: target_give)
			SpotTargets.Add({ SpotTransform(FVector4(Origin.X, Origin.Y, FreeSpawnHeight(Trace, Origin), 0.0)).GetLocation(), Entity.Get(TEXT("target")).ToLower() });
		}
		if (ClassName.StartsWith(TEXT("team_ctf_")) && (ClassName.EndsWith(TEXT("spawn")) || ClassName.EndsWith(TEXT("player"))))
		{
			// CTF team spawns: *spawn for respawns, *player for the match start (and the fallback of maps without
			// deathmatch spawns)
			const FVector4 Spot(Origin.X, Origin.Y, FreeSpawnHeight(Trace, Origin), -Entity.Angle());
			TeamSpawns[ClassName.Contains(TEXT("red")) ? 0 : 1][ClassName.EndsWith(TEXT("player")) ? 1 : 0].Add(Spot);
			OtherSpawns.Add(Spot);
			continue;
		}
		if (ClassName == TEXT("info_player_deathmatch") || ClassName == TEXT("info_player_start"))
		{
			// Quake puts the player 9 u above the spawn spot and lets him drop
			const FVector4 Spot(Origin.X, Origin.Y, FreeSpawnHeight(Trace, Origin), -Entity.Angle());
			(ClassName == TEXT("info_player_deathmatch") ? Spawns : OtherSpawns).Add(Spot);
			continue;
		}

		const QMove::ItemId Item = ItemForClass(ClassName);
		if (Item != QMove::ItemId::None && Entity.Has(TEXT("targetname")) && Targeted.Contains(Entity.Get(TEXT("targetname")).ToLower()))
		{
			++GiftItems; // a targeted item is not on the map: a target_give hands it out (Quake III)
			continue;
		}
		if (Item != QMove::ItemId::None)
		{
			FVector Center = Origin;
			if ((Entity.Int(TEXT("spawnflags"), 0) & 1) == 0)
			{
				// drop to the floor like Quake (spawnflag 1 = suspended)
				QMove::TraceResult Down;
				const QMove::Vec3 Start(static_cast<float>(Origin.X), static_cast<float>(Origin.Y), static_cast<float>(Origin.Z) + 1.f);
				Trace.Trace(Down, Start, Start - QMove::Vec3(0.f, 0.f, 4096.f), ItemMins, ItemMaxs);
				if (!Down.bStartSolid && Down.Fraction < 1.f)
				{
					Center = FVector(Down.EndPos.X, Down.EndPos.Y, Down.EndPos.Z);
				}
			}
			// race maps set their own respawn ("wait") and powerup time ("count", e.g. haste for 999 s)
			Items.Add({ Item, Center, Entity.Has(TEXT("wait")) ? FCString::Atof(*Entity.Get(TEXT("wait"))) : -1.f,
				Entity.Has(TEXT("count")) ? FCString::Atof(*Entity.Get(TEXT("count"))) : -1.f });
			continue;
		}

		if (ClassName == TEXT("target_speaker"))
		{
			// looping ambience (spawnflags 1 = looped and on); the triggered one-shot speakers are left out
			const FString Noise = Entity.Get(TEXT("noise"));
			const int32 Flags = Entity.Int(TEXT("spawnflags"), 0);
			if ((Flags & 1) && !Noise.IsEmpty() && !Noise.StartsWith(TEXT("*")))
			{
				Speakers.Add({ Origin * QL::UnitScale, Noise, (Flags & 4) != 0 });
			}
			continue;
		}

		const int32 ModelIndex = Entity.ModelIndex();
		if (ModelIndex <= 0 || ModelIndex >= Bsp.Models.Num())
		{
			continue;
		}
		FVector Min, Max;
		ModelBox(Bsp.Models[ModelIndex], Min, Max);
		Min += ModelOrigin.FindRef(ModelIndex);
		Max += ModelOrigin.FindRef(ModelIndex);
		const FQ3BspEntity* const* Target = ByName.Find(Entity.Get(TEXT("target")).ToLower());
		if (ClassName == TEXT("trigger_push") && Target)
		{
			AddTrigger(Min, Max, EQLTriggerType::JumpPad, FromQ3((*Target)->Origin()), 0.f);
			++JumpPads;
		}
		else if (ClassName == TEXT("trigger_teleport") && Target)
		{
			AddTrigger(Min, Max, EQLTriggerType::Teleporter, FromQ3((*Target)->Origin()), -(*Target)->Angle());
			++Teleporters;
		}
		else if (ClassName == TEXT("trigger_hurt") && Entity.Int(TEXT("dmg"), 5) >= 100)
		{
			AddContents(Min, Max, EQLContentsType::Void);
			++DeathZones;
		}
		else if (ClassName == TEXT("trigger_hurt") && Entity.Int(TEXT("dmg"), 5) > 0 && !Entity.Has(TEXT("targetname")))
		{
			// the hurting ones (electric traps, fire): Quake III's description of trigger_hurt
			FHurtZone& Zone = HurtZones.AddDefaulted_GetRef();
			Zone.Box = FBox(Min, Max);
			Zone.Damage = static_cast<float>(Entity.Int(TEXT("dmg"), 5));
			Zone.Interval = (Entity.Int(TEXT("spawnflags"), 0) & 16) ? 1.0 : 0.1;
		}
		else if ((ClassName == TEXT("trigger_multiple") || ClassName == TEXT("trigger_once")) && Entity.Has(TEXT("target"))
			&& Reaches(Entity.Get(TEXT("target")).ToLower(), TEXT("target_kill"), 0))
		{
			AddContents(Min, Max, EQLContentsType::Void); // target_kill: kills whoever fires it
			++DeathZones;
		}
	}
	if (Spawns.Num() == 0)
	{
		Spawns = OtherSpawns;
	}
	UE_LOG(LogQL, Display, TEXT("Quake map %s: %d spawns, %d items, %d jump pads, %d teleporters, %d death zones, %d ambient sounds"), *BspName, Spawns.Num(),
		Items.Num(), JumpPads, Teleporters, DeathZones, Speakers.Num());
	if (HurtZones.Num() > 0)
	{
		UE_LOG(LogQL, Display, TEXT("Quake map %s: %d hurt zones (trigger_hurt below 100 damage)"), *BspName, HurtZones.Num());
	}
	if (GiftItems > 0 || SpotTargets.Num() > 0)
	{
		UE_LOG(LogQL, Display, TEXT("Quake map %s: %d items handed out by target_give, %d spawn points fire a target"), *BspName, GiftItems, SpotTargets.Num());
	}
	if (bFlagBase[0] || bFlagBase[1])
	{
		UE_LOG(LogQL, Display, TEXT("Quake map %s: CTF flags red %s blue %s, team spawns red %d + %d start, blue %d + %d start"), *BspName,
			bFlagBase[0] ? TEXT("yes") : TEXT("no"), bFlagBase[1] ? TEXT("yes") : TEXT("no"), TeamSpawns[0][0].Num(), TeamSpawns[0][1].Num(),
			TeamSpawns[1][0].Num(), TeamSpawns[1][1].Num());
	}
	SpeakerSounds.SetNum(Speakers.Num());
	if (Speakers.Num() > 0 && GetNetMode() != NM_DedicatedServer && FApp::CanEverRenderAudio())
	{
		GetWorldTimerManager().SetTimer(AmbientTimer, this, &AQLBspMap::UpdateAmbientSounds, 0.25f, true, 0.f);
	}
}

TWeakObjectPtr<AQLBspMap> AQLBspMap::FogMap;

bool AQLBspMap::FogAt(const UWorld* World, const FVector& WorldPoint, FLinearColor& OutColor, FLinearColor& OutPlane, float& OutDistance)
{
	const AQLBspMap* Map = FogMap.Get();
	if (!Map || Map->GetWorld() != World || Map->FogVolumes.Num() == 0)
	{
		return false;
	}
	const FVector Local = Map->GetActorTransform().InverseTransformPosition(WorldPoint) / QL::UnitScale;
	for (const FFogVolume& Volume : Map->FogVolumes)
	{
		bool bInside = Volume.Planes.Num() > 0;
		for (int32 P = 0; P < Volume.Planes.Num() && bInside; ++P)
		{
			bInside = Volume.Planes[P].PlaneDot(Local) <= 0.0;
		}
		if (bInside)
		{
			OutColor = Volume.Color;
			OutPlane = Volume.Plane;
			OutDistance = Volume.Distance;
			return true;
		}
	}
	return false;
}

void AQLBspMap::UpdateActorFog(AActor* Actor, const FVector& WorldPoint, bool& bInOutFogged)
{
	static IConsoleVariable* ModelFog = IConsoleManager::Get().RegisterConsoleVariable(TEXT("r_modelFog"), 1,
		TEXT("1 = players and items in a Quake fog volume are fogged like the map around them (Quake III), 0 = never."), ECVF_Default);
	FLinearColor Color = FLinearColor::Transparent, Plane = FLinearColor::Transparent;
	float Distance = 1.f;
	const bool bFog = Actor && ModelFog->GetInt() != 0 && FogAt(Actor->GetWorld(), WorldPoint, Color, Plane, Distance);
	if (!Actor || (!bFog && !bInOutFogged))
	{
		return;
	}
	bInOutFogged = bFog;
	TInlineComponentArray<UMeshComponent*> Meshes(Actor);
	for (UMeshComponent* Mesh : Meshes)
	{
		for (int32 I = 0; I < Mesh->GetNumMaterials(); ++I)
		{
			if (UMaterialInstanceDynamic* Material = Cast<UMaterialInstanceDynamic>(Mesh->GetMaterial(I)))
			{
				Material->SetVectorParameterValue(TEXT("FogColor"), Color);
				Material->SetVectorParameterValue(TEXT("FogPlane"), Plane);
				Material->SetScalarParameterValue(TEXT("FogDistance"), Distance);
			}
		}
	}
}

// r_ue5Graphics: a plain opaque lightmapped surface without effects (animated, scrolling, waving, see-through and
// sky shaders keep their Quake drawing)
bool AQLBspMap::UE5Surface(const FQ3Shader& Shader)
{
	if (Shader.Blend != EQ3Blend::Opaque || !Shader.bLightmapped || Shader.bSky || Shader.bFog || Shader.bNoDraw || Shader.bPolygonOffset
		|| Shader.WaveAmp != 0.f || Shader.Image.IsEmpty() || Shader.Image.StartsWith(TEXT("$")) || Shader.Layers.Num() > 2)
	{
		return false;
	}
	// exactly one image stage besides the lightmap, drawn plainly: a glow stage (lamps, lights), an environment
	// reflection or a second texture keeps the shader in Quake's drawing
	int32 Images = 0;
	for (const FQ3Layer& Layer : Shader.Layers)
	{
		if (Layer.Image.StartsWith(TEXT("$")))
		{
			continue; // $lightmap
		}
		++Images;
		if (!Layer.Scroll.IsNearlyZero() || Layer.Rotate != 0.f || Layer.AnimFrames.Num() > 0 || Layer.WaveAmp != 0.f || Layer.bStretch
			|| Layer.Scale != FVector2f(1.f, 1.f) || Layer.bEnvironment || Layer.Blend == EQ3Blend::Additive || Layer.Blend == EQ3Blend::Translucent
			|| Layer.Blend == EQ3Blend::Masked || !Layer.bLit)
		{
			return false;
		}
	}
	const FString Name = Shader.Name.ToLower();
	return Images <= 1 && !Name.Contains(TEXT("light")) && !Name.Contains(TEXT("lamp")) && !Name.Contains(TEXT("flare"));
}

void AQLBspMap::SpawnLightProxies(const FQ3BspFile& Bsp)
{
	// the cells written by "QLExportMap -sdf" (1024 u squares, SM_<map>_<x+50>_<y+50>): never drawn, only seen by Lumen
	for (UStaticMeshComponent* Old : LightProxies)
	{
		if (Old)
		{
			Old->DestroyComponent();
		}
	}
	LightProxies.Reset();
	if (Bsp.Models.Num() == 0)
	{
		return;
	}
	const double CellUE = 1024.0 * QL::UnitScale;
	const FVector A = FromQ3(Bsp.Models[0].Mins) * QL::UnitScale;
	const FVector B = FromQ3(Bsp.Models[0].Maxs) * QL::UnitScale;
	const FVector Min = A.ComponentMin(B), Max = A.ComponentMax(B);
	const FString Map = BspName.ToLower();
	for (int32 X = FMath::FloorToInt32(Min.X / CellUE); X <= FMath::FloorToInt32(Max.X / CellUE); ++X)
	{
		for (int32 Y = FMath::FloorToInt32(Min.Y / CellUE); Y <= FMath::FloorToInt32(Max.Y / CellUE); ++Y)
		{
			const FString Name = FString::Printf(TEXT("SM_%s_%d_%d"), *Map, X + 50, Y + 50);
			const FString Package = FString::Printf(TEXT("/Game/MapSDF/%s/%s"), *Map, *Name);
			if (!FPackageName::DoesPackageExist(Package))
			{
				continue;
			}
			UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *(Package + TEXT(".") + Name));
			if (!Mesh)
			{
				continue;
			}
			UStaticMeshComponent* Proxy = NewObject<UStaticMeshComponent>(this, NAME_None, RF_Transient);
			Proxy->SetStaticMesh(Mesh);
			Proxy->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Proxy->SetCastShadow(false);
			Proxy->SetRenderInMainPass(false);
			Proxy->SetRenderInDepthPass(false);
			Proxy->SetVisibleInRayTracing(false);
			Proxy->bAffectDistanceFieldLighting = true;
			Proxy->SetupAttachment(GetRootComponent());
			Proxy->RegisterComponent();
			LightProxies.Add(Proxy);
		}
	}
	UE_LOG(LogQL, Display, TEXT("Quake map %s: %d Lumen light proxies"), *BspName, LightProxies.Num());
}

void AQLBspMap::RollLumenSun()
{
	if (!bLumenSun || !Sun)
	{
		return;
	}
	// a random point high in the sky (35 - 75 degrees above the horizon), always the same strength
	const float Elevation = FMath::FRandRange(35.f, 75.f);
	const float Yaw = FMath::FRandRange(0.f, 360.f);
	Sun->SetVisibility(true);
	Sun->SetRelativeRotation(FRotator(-Elevation, Yaw, 0.f));
	Sun->SetIntensity(QLCvars::LumenSunIntensity());
	Sun->SetLightColor(FLinearColor(1.f, 0.96f, 0.9f));
	Sun->SetCastShadows(true);
	Sun->SetDynamicShadowDistanceMovableLight(20000.f);
	UE_LOG(LogQL, Display, TEXT("Quake map %s: Lumen sun at %.0f degrees above the horizon, yaw %.0f"), *BspName, Elevation, Yaw);
}

void AQLBspMap::PlaceRealismSun()
{
	if (!bLumenSun || !Sun)
	{
		return;
	}
	if (!bSkySun)
	{
		RollLumenSun(); // a sky without q3map_sun: a random point like r_lumenSun
		return;
	}
	Sun->SetVisibility(true);
	Sun->SetRelativeRotation(SkySunRotation);
	Sun->SetIntensity(QLCvars::LumenSunIntensity() * SkySunStrength);
	Sun->SetLightColor(SkySunColor);
	Sun->SetCastShadows(true);
	Sun->SetDynamicShadowDistanceMovableLight(20000.f);
	UE_LOG(LogQL, Display, TEXT("Quake map %s: r_realism sun from the sky shader at %.0f degrees above the horizon, yaw %.0f, color %s, x%.2f"),
		*BspName, -SkySunRotation.Pitch, SkySunRotation.Yaw, *SkySunColor.ToString(), SkySunStrength);
}

bool AQLBspMap::RealismSurface(const FQ3Shader& Shader, bool& bOutShiny)
{
	bOutShiny = false;
	if (!Shader.bLightmapped || Shader.bSky || Shader.bFog || Shader.bNoDraw || Shader.bPolygonOffset || Shader.WaveAmp != 0.f || Shader.Layers.Num() == 0)
	{
		return false;
	}
	// the first stage is the surface: an image lit by the lightmap, solid or see-through (grates), standing still
	const FQ3Layer& Base = Shader.Layers[0];
	if (Base.Image.IsEmpty() || Base.Image.StartsWith(TEXT("$")) || !Base.bLit || Base.bEnvironment || Base.bDarken
		|| (Base.Blend != EQ3Blend::Opaque && Base.Blend != EQ3Blend::Masked) || !Base.Scroll.IsNearlyZero() || Base.Rotate != 0.f
		|| Base.AnimFrames.Num() > 0 || Base.WaveAmp != 0.f || Base.bStretch || Base.Scale.X <= 0.f || Base.Scale.Y <= 0.f)
	{
		return false;
	}
	for (int32 Layer = 1; Layer < Shader.Layers.Num(); ++Layer)
	{
		bOutShiny |= Shader.Layers[Layer].bEnvironment;
	}
	// lamps and light panels keep Quake's glow
	const FString Name = Shader.Name.ToLower();
	return !Name.Contains(TEXT("light")) && !Name.Contains(TEXT("lamp")) && !Name.Contains(TEXT("flare"));
}

bool AQLBspMap::IsPaintedBeam(const FQ3Shader& Shader)
{
	// a glowing or dusty see-through surface without a lightmap
	if (Shader.bLightmapped || (Shader.Blend != EQ3Blend::Additive && Shader.Blend != EQ3Blend::Translucent))
	{
		return false;
	}
	const FString Name = Shader.Name.ToLower();
	// the beams that mean something in the game stay: jump pads, teleporters, portals, flag bases
	static const TCHAR* const Keep[] = { TEXT("jumppad"), TEXT("accelpad"), TEXT("teleport"), TEXT("portal"), TEXT("flag"), TEXT("pulse"),
		TEXT("support"), TEXT("lava"), TEXT("xray") };
	for (const TCHAR* Word : Keep)
	{
		if (Name.Contains(Word))
		{
			return false;
		}
	}
	FString Leaf = Name;
	int32 Slash = INDEX_NONE;
	if (Name.FindLastChar(TEXT('/'), Slash))
	{
		Leaf = Name.Mid(Slash + 1);
	}
	return Name.Contains(TEXT("godray")) || Name.Contains(TEXT("lightcone")) || Name.Contains(TEXT("light_cone")) || Name.Contains(TEXT("lightbeam"))
		|| Name.Contains(TEXT("sunbeam")) || Name.Contains(TEXT("dust_beam")) || Leaf.StartsWith(TEXT("beam")) || Leaf.StartsWith(TEXT("s_beam"))
		|| Leaf.EndsWith(TEXT("_beam"));
}

void AQLBspMap::SetupRealism()
{
	const bool bGodrays = QLCvars::RealismGodrays();
	// the engine: runtime reflection captures, reflections (Lumen's own only when the card traces the map: without ray
	// tracing Lumen sees only the screen, the captures see the whole room)
	bRealismRendering = true;
	SetRealismRendering(true, bLumenHardware);

	// the sun: rays through the gaps (light shafts around the sun on the screen) and light in the air
	if (bLumenSun && Sun)
	{
		Sun->SetEnableLightShaftOcclusion(bGodrays);
		Sun->SetOcclusionMaskDarkness(0.45f);
		// everything nearer than the sky box (32768 u out) blocks the sun
		Sun->SetOcclusionDepthRange(24000.f * QL::UnitScale);
		Sun->SetEnableLightShaftBloom(bGodrays);
		Sun->SetBloomScale(0.3f);
		Sun->SetBloomThreshold(0.3f);
		Sun->SetBloomTint((bSkySun ? SkySunColor : FLinearColor(1.f, 0.96f, 0.9f)).ToFColor(true));
		Sun->SetVolumetricScatteringIntensity(bGodrays ? 1.6f : 0.f);
	}
	for (UPointLightComponent* Light : HDLights)
	{
		if (Light)
		{
			Light->SetVolumetricScatteringIntensity(bGodrays ? 1.5f : 0.f);
		}
	}
	// the sun itself (Quake's sky boxes rarely paint it where q3map_sun puts it): a glowing disc inside the sky box,
	// where the rays, the bloom and the lens flares start; the map's walls and the clouds cover it like the real one
	if (bLumenSun && Sun)
	{
		static TStrongObjectPtr<UTexture2D> SunImage;
		if (!SunImage.IsValid())
		{
			constexpr int32 Size = 128;
			TArray<FColor> Pixels;
			Pixels.SetNumUninitialized(Size * Size);
			for (int32 Y = 0; Y < Size; ++Y)
			{
				for (int32 X = 0; X < Size; ++X)
				{
					const float R = FVector2f((X + 0.5f) / Size - 0.5f, (Y + 0.5f) / Size - 0.5f).Size() * 2.f;
					const float Core = 1.f - FMath::SmoothStep(0.07f, 0.11f, R);
					const float Glow = 0.55f * FMath::Exp(-R * 7.f) + 0.25f * FMath::Exp(-R * 2.5f);
					const float A = FMath::Clamp(Core + Glow, 0.f, 1.f) * (1.f - FMath::SmoothStep(0.85f, 1.f, R));
					Pixels[Y * Size + X] = FColor(255, 255, 255, static_cast<uint8>(A * 255.f));
				}
			}
			SunImage.Reset(FQLQuakeAssets::Get().CreateTexture(Pixels, Size, Size, true, true, TEXT("realism_sun"), TF_Default, TEXTUREGROUP_Effects, true));
		}
		UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(FQLQuakeAssets::Get().BaseMaterial(EQ3Blend::Additive), this);
		Material->SetTextureParameterValue(TEXT("Base"), SunImage.Get());
		Material->SetTextureParameterValue(TEXT("Lightmap"), FQLQuakeAssets::Get().White());
		Material->SetScalarParameterValue(TEXT("Brightness"), 18.f * (bSkySun ? SkySunStrength : 1.f));
		Material->SetVectorParameterValue(TEXT("Tint"), bSkySun ? SkySunColor : FLinearColor(1.f, 0.96f, 0.9f));
		SunDisc = NewObject<UStaticMeshComponent>(this, NAME_None, RF_Transient | RF_TextExportTransient);
		SunDisc->SetStaticMesh(QLFx::BasicMesh(TEXT("Plane")));
		SunDisc->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		SunDisc->SetCastShadow(false);
		SunDisc->SetupAttachment(GetRootComponent());
		// 30000 u out (inside the sky box, behind the cloud layers), about 10 degrees wide with its glow, facing the map
		const FVector Forward = Sun->GetRelativeRotation().Vector();
		SunDisc->SetRelativeLocation(Q(SkyCenter) - Forward * (30000.0 * QL::UnitScale));
		SunDisc->SetRelativeRotation(FRotationMatrix::MakeFromZ(Forward).Rotator());
		SunDisc->SetRelativeScale3D(FVector(2.0 * 30000.0 * QL::UnitScale * FMath::Tan(FMath::DegreesToRadians(5.0)) / 100.0));
		SunDisc->SetMaterial(0, Material);
		SunDisc->RegisterComponent();
	}
	if (bGodrays)
	{
		// a thin, even haze that shows where light goes (it has hardly any light of its own); the far sky box stays clear
		RealismFog = NewObject<UExponentialHeightFogComponent>(this, NAME_None, RF_Transient | RF_TextExportTransient);
		RealismFog->SetupAttachment(GetRootComponent());
		double Floor = 0.0;
		for (const FVector4& Spot : Spawns)
		{
			Floor = FMath::Min(Floor, Spot.Z - 256.0);
		}
		RealismFog->SetRelativeLocation(FVector(0.0, 0.0, Floor * QL::UnitScale));
		RealismFog->SetFogDensity(0.012f);
		RealismFog->SetFogHeightFalloff(0.01f);
		RealismFog->SetFogMaxOpacity(0.5f);
		RealismFog->SetFogInscatteringColor(FLinearColor(0.03f, 0.034f, 0.04f));
		RealismFog->SetFogCutoffDistance(20000.f * QL::UnitScale);
		RealismFog->SetVolumetricFog(true);
		RealismFog->SetVolumetricFogScatteringDistribution(0.45f);
		RealismFog->SetVolumetricFogAlbedo(FColor(235, 235, 235));
		RealismFog->SetVolumetricFogExtinctionScale(1.f);
		RealismFog->SetVolumetricFogDistance(4000.f * QL::UnitScale);
		RealismFog->RegisterComponent();
	}

	// reflections everywhere: runtime reflection captures (UE 5.8) at the spawn points and items - where players are -,
	// each rendered once after loading (a face per frame), at least 200 u apart, at most 64
	for (USphereReflectionCaptureComponent* Old : ReflectionCaptures)
	{
		if (Old)
		{
			Old->DestroyComponent();
		}
	}
	ReflectionCaptures.Reset();
	TArray<FVector> Points;
	for (const FVector4& Spot : Spawns)
	{
		Points.Add(FVector(Spot.X, Spot.Y, Spot.Z + 24.0));
	}
	for (int32 Team = 0; Team < 2; ++Team)
	{
		for (const FVector4& Spot : TeamSpawns[Team][0])
		{
			Points.Add(FVector(Spot.X, Spot.Y, Spot.Z + 24.0));
		}
	}
	for (const FQLItemPlacement& Item : Items)
	{
		Points.Add(Item.Position + FVector(0.0, 0.0, 48.0));
	}
	TArray<FVector> Chosen;
	for (const FVector& Point : Points)
	{
		if (Chosen.Num() >= 64)
		{
			break;
		}
		if (!Chosen.ContainsByPredicate([&Point](const FVector& Other) { return FVector::DistSquared(Point, Other) < 200.0 * 200.0; }))
		{
			Chosen.Add(Point);
		}
	}
	for (const FVector& Point : Chosen)
	{
		USphereReflectionCaptureComponent* Capture = NewObject<USphereReflectionCaptureComponent>(this, NAME_None, RF_Transient | RF_TextExportTransient);
		Capture->bRuntimeCapture = true;
		Capture->InfluenceRadius = static_cast<float>(1100.0 * QL::UnitScale);
		Capture->SetupAttachment(GetRootComponent());
		Capture->SetRelativeLocation(Q(Point));
		Capture->RegisterComponent();
		ReflectionCaptures.Add(Capture);
	}
	UE_LOG(LogQL, Display, TEXT("Quake map %s: r_realism - sun %s, godrays %s, %d lamps, %d reflection captures, reflections by %s"), *BspName,
		!bLumenSun ? TEXT("none (no sky)") : (bSkySun ? TEXT("from the sky shader") : TEXT("random")), bGodrays ? TEXT("on") : TEXT("off"),
		HDLights.Num(), ReflectionCaptures.Num(), bLumenHardware ? TEXT("Lumen (ray tracing)") : TEXT("screen space + captures"));
}

void AQLBspMap::SetRealismRendering(bool bOn, bool bLumenReflections)
{
	struct FSetting { const TCHAR* Name; const TCHAR* On; };
	TArray<FSetting> Settings = {
		{ TEXT("r.ReflectionCapture.Runtime"), TEXT("1") }, { TEXT("r.VolumetricFog"), TEXT("1") }, { TEXT("r.LightShaftQuality"), TEXT("1") },
		{ TEXT("r.SSR.Quality"), TEXT("4") },
	};
	if (!bLumenReflections)
	{
		// Lumen light stays, the reflections come from the screen and the captures
		Settings.Add({ TEXT("r.ReflectionMethod"), TEXT("2") });
	}
	static TMap<FString, FString> Saved;
	for (const FSetting& Setting : Settings)
	{
		IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Setting.Name);
		if (!Var)
		{
			continue;
		}
		if (bOn)
		{
			if (!Saved.Contains(Setting.Name))
			{
				Saved.Add(Setting.Name, Var->GetString());
			}
			Var->Set(Setting.On, ECVF_SetByCode);
		}
		else if (const FString* Old = Saved.Find(Setting.Name))
		{
			Var->Set(**Old, ECVF_SetByCode);
			Saved.Remove(Setting.Name);
		}
	}
}

void AQLBspMap::SetLumenRendering(bool bOn, bool bHardware)
{
	// Lumen light and reflections, classic shadow maps; hardware: the ray traced scene with hit lighting (the Quake
	// meshes have no surface cache cards), else the distance fields of the light proxies
	struct FSetting { const TCHAR* Name; const TCHAR* On; };
	TArray<FSetting> Settings = {
		{ TEXT("r.DynamicGlobalIlluminationMethod"), TEXT("1") }, { TEXT("r.ReflectionMethod"), TEXT("1") },
		{ TEXT("r.Lumen.ScreenProbeGather.DownsampleFactor"), TEXT("16") }, { TEXT("r.Shadow.Virtual.Enable"), TEXT("0") },
	};
	if (bHardware)
	{
		Settings.Append({ { TEXT("r.RayTracing.Enable"), TEXT("1") }, { TEXT("r.Lumen.HardwareRayTracing"), TEXT("1") },
			{ TEXT("r.Lumen.HardwareRayTracing.LightingMode"), TEXT("2") }, { TEXT("r.RayTracing.Geometry.ProceduralMeshes"), TEXT("1") } });
	}
	else if (bLumenLightProxies)
	{
		Settings.Append({ { TEXT("r.Lumen.TraceMeshSDFs"), TEXT("1") } });
	}
	static TMap<FString, FString> Saved;
	for (const FSetting& Setting : Settings)
	{
		IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Setting.Name);
		if (!Var)
		{
			continue;
		}
		if (bOn)
		{
			if (!Saved.Contains(Setting.Name))
			{
				Saved.Add(Setting.Name, Var->GetString());
			}
			Var->Set(Setting.On, ECVF_SetByCode);
		}
		else if (const FString* Old = Saved.Find(Setting.Name))
		{
			Var->Set(**Old, ECVF_SetByCode);
			Saved.Remove(Setting.Name);
		}
	}
}

namespace
{
	FAutoConsoleCommandWithWorld LumenSunCommand(TEXT("lumensun"), TEXT("r_lumenSun: the sun to a new random point of the sky."),
		FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
		{
			for (TActorIterator<AQLBspMap> It(World); It; ++It)
			{
				It->RollLumenSun();
			}
		}));
}

void AQLBspMap::SetUE5Rendering(bool bOn)
{
	// screen space reflections on the glossy surfaces, ambient occlusion, bloom on the bright parts
	struct FSetting { const TCHAR* Name; const TCHAR* On; };
	static const FSetting Settings[] = {
		{ TEXT("r.ReflectionMethod"), TEXT("2") }, { TEXT("r.SSR.Quality"), TEXT("3") }, { TEXT("r.SSR.MaxRoughness"), TEXT("0.8") },
		{ TEXT("r.AmbientOcclusionLevels"), TEXT("3") },
	};
	static TMap<FString, FString> Saved;
	for (const FSetting& Setting : Settings)
	{
		IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Setting.Name);
		if (!Var)
		{
			continue;
		}
		if (bOn)
		{
			if (!Saved.Contains(Setting.Name))
			{
				Saved.Add(Setting.Name, Var->GetString());
			}
			Var->Set(Setting.On, ECVF_SetByCode);
		}
		else if (const FString* Old = Saved.Find(Setting.Name))
		{
			Var->Set(**Old, ECVF_SetByCode);
			Saved.Remove(Setting.Name);
		}
	}
}

void AQLBspMap::BuildMovers(const FQ3BspFile& Bsp)
{
	using QLMover::EType;
	Movers = MakeShared<FQLMovers>();
	MoverOfModel.Reset();
	OneShots.Reset();
	auto Number = [](const FQ3BspEntity& Entity, const TCHAR* Key, double Default)
	{
		return Entity.Has(Key) ? FCString::Atod(*Entity.Get(Key)) : Default;
	};
	// "angle": a yaw, -1 up, -2 down (game axes: y mirrored)
	auto MoveDir = [](const FQ3BspEntity& Entity)
	{
		const double Angle = Entity.Angle();
		if (FMath::IsNearlyEqual(Angle, -1.0))
		{
			return FVector(0.0, 0.0, 1.0);
		}
		if (FMath::IsNearlyEqual(Angle, -2.0))
		{
			return FVector(0.0, 0.0, -1.0);
		}
		const double Rad = FMath::DegreesToRadians(Angle);
		return FVector(FMath::Cos(Rad), -FMath::Sin(Rad), 0.0);
	};
	auto Travel = [](const FVector& Dir, const FBox& Bounds, double Lip)
	{
		const FVector Size = Bounds.GetSize();
		return FMath::Max(FMath::Abs(Dir.X) * Size.X + FMath::Abs(Dir.Y) * Size.Y + FMath::Abs(Dir.Z) * Size.Z - Lip, 0.0);
	};

	TMap<FString, int32> Teams;
	int32 Shootable = 0, Skipped = 0;
	TMultiMap<FString, const FQ3BspEntity*> Named;
	for (const FQ3BspEntity& Entity : Bsp.Entities)
	{
		if (Entity.Has(TEXT("targetname")))
		{
			Named.Add(Entity.Get(TEXT("targetname")).ToLower(), &Entity);
		}
	}
	TMap<FString, const FQ3BspEntity*> Corners;
	for (const FQ3BspEntity& Entity : Bsp.Entities)
	{
		if (Entity.Get(TEXT("classname")).Equals(TEXT("path_corner"), ESearchCase::IgnoreCase) && Entity.Has(TEXT("targetname")))
		{
			Corners.Add(Entity.Get(TEXT("targetname")).ToLower(), &Entity);
		}
	}
	for (const FQ3BspEntity& Entity : Bsp.Entities)
	{
		const FString Class = Entity.Get(TEXT("classname")).ToLower();
		const int32 Model = Entity.ModelIndex();
		if (Class == TEXT("target_relay"))
		{
			if (Entity.Has(TEXT("targetname")) && Entity.Has(TEXT("target")) && InGameType(Entity, QLCvars::GameType()))
			{
				Movers->Relays.FindOrAdd(Entity.Get(TEXT("targetname")).ToLower()).Add(Entity.Get(TEXT("target")).ToLower());
				if (Entity.Int(TEXT("spawnflags"), 0) & 4)
				{
					Movers->RandomRelays.Add(Entity.Get(TEXT("targetname")).ToLower() + TEXT("\n") + Entity.Get(TEXT("target")).ToLower());
				}
			}
			continue;
		}
		if (Class == TEXT("trigger_always"))
		{
			if (Entity.Has(TEXT("target")) && InGameType(Entity, QLCvars::GameType()))
			{
				Movers->StartTargets.Add(Entity.Get(TEXT("target")).ToLower());
			}
			continue;
		}
		if (Class == TEXT("target_delay"))
		{
			if (Entity.Has(TEXT("targetname")) && Entity.Has(TEXT("target")) && InGameType(Entity, QLCvars::GameType()))
			{
				FQLMovers::FDelay& Delay = Movers->Delays.FindOrAdd(Entity.Get(TEXT("targetname")).ToLower());
				Delay.Targets.Add(Entity.Get(TEXT("target")).ToLower());
				Delay.Wait = Number(Entity, TEXT("wait"), 1.0);
				Delay.Random = Number(Entity, TEXT("random"), 0.0);
			}
			continue;
		}
		if (Class == TEXT("func_timer"))
		{
			if (Entity.Has(TEXT("target")) && InGameType(Entity, QLCvars::GameType()))
			{
				FQLMovers::FTimer& Timer = Movers->Timers.AddDefaulted_GetRef();
				Timer.TargetName = Entity.Get(TEXT("targetname")).ToLower();
				Timer.Target = Entity.Get(TEXT("target")).ToLower();
				Timer.Wait = FMath::Max(Number(Entity, TEXT("wait"), 1.0), 0.05);
				Timer.Random = FMath::Min(Number(Entity, TEXT("random"), 0.0), Timer.Wait - 0.05);
				Timer.bOn = (Entity.Int(TEXT("spawnflags"), 0) & 1) != 0;
			}
			continue;
		}
		if (Class == TEXT("target_speaker"))
		{
			// the one-shot ones (not looping: spawnflags 1 / 2) play when something fires them
			const int32 Flags = Entity.Int(TEXT("spawnflags"), 0);
			if (!(Flags & 3) && Entity.Has(TEXT("targetname")) && Entity.Has(TEXT("noise")) && InGameType(Entity, QLCvars::GameType()))
			{
				Movers->SpeakerTargets.FindOrAdd(Entity.Get(TEXT("targetname")).ToLower()).Add(OneShots.Num());
				OneShots.Add({ GetActorTransform().TransformPosition(Q(FromQ3(Entity.Origin()))), Entity.Get(TEXT("noise")), Flags });
			}
			continue;
		}
		// what acts on the player who fired it: target_give hands out the items it targets (with their "count"),
		// target_remove_powerups takes the powerups (Quake III's entity descriptions)
		if ((Class == TEXT("target_give") || Class == TEXT("target_remove_powerups")) && Entity.Has(TEXT("targetname")) && InGameType(Entity, QLCvars::GameType()))
		{
			FQLMovers::FPlayerAction& Action = Movers->PlayerActions.FindOrAdd(Entity.Get(TEXT("targetname")).ToLower());
			if (Class == TEXT("target_remove_powerups"))
			{
				Action.bRemovePowerups = true;
				continue;
			}
			TArray<const FQ3BspEntity*> Given;
			Named.MultiFind(Entity.Get(TEXT("target")).ToLower(), Given, true);
			for (const FQ3BspEntity* Item : Given)
			{
				const QMove::ItemId Id = ItemForClass(Item->Get(TEXT("classname")).ToLower());
				if (Id != QMove::ItemId::None && InGameType(*Item, QLCvars::GameType()))
				{
					Action.Give.Add({ static_cast<uint8>(Id), Item->Has(TEXT("count")) ? FCString::Atof(*Item->Get(TEXT("count"))) : -1.f });
				}
			}
			continue;
		}
		if (Model <= 0 || !Bsp.Models.IsValidIndex(Model) || OffModels.Contains(Model))
		{
			continue;
		}
		FVector Min, Max;
		ModelBox(Bsp.Models[Model], Min, Max);
		const FBox Bounds = FBox(Min, Max).ShiftBy(ModelOrigin.FindRef(Model));
		if (Class == TEXT("trigger_multiple") || Class == TEXT("trigger_once"))
		{
			if (Entity.Has(TEXT("target")))
			{
				FQLMovers::FTrigger& Trigger = Movers->Triggers.AddDefaulted_GetRef();
				Trigger.Box = Bounds;
				Trigger.Target = Entity.Get(TEXT("target")).ToLower();
				Trigger.Wait = Class == TEXT("trigger_once") ? -1.0 : Number(Entity, TEXT("wait"), 0.5);
			}
			continue;
		}
		FQLMovers::FMover Mover;
		Mover.Model = Model;
		Mover.Bounds = Bounds;
		Mover.TargetName = Entity.Get(TEXT("targetname")).ToLower();
		Mover.Target = Entity.Get(TEXT("target")).ToLower();
		const int32 Flags = Entity.Int(TEXT("spawnflags"), 0);
		if (Class == TEXT("func_door"))
		{
			Mover.Type = EType::Door;
			const FVector Dir = MoveDir(Entity);
			const double Distance = Travel(Dir, Bounds, Number(Entity, TEXT("lip"), 8.0));
			Mover.Pos2 = Dir * Distance;
			if (Flags & 1)
			{
				Swap(Mover.Pos1, Mover.Pos2); // starts open: "opening" closes it
			}
			Mover.Duration = FMath::Max(Distance / FMath::Max(Number(Entity, TEXT("speed"), 400.0), 1.0), 0.001);
			Mover.Wait = Number(Entity, TEXT("wait"), 2.0);
			Mover.bCrusher = (Flags & 4) != 0;
			if (Entity.Has(TEXT("team")))
			{
				Mover.Team = Teams.FindOrAdd(Entity.Get(TEXT("team")).ToLower(), Movers->Movers.Num());
			}
			if (Entity.Int(TEXT("health"), 0) > 0)
			{
				++Shootable;
				Mover.Health = Entity.Int(TEXT("health"), 0); // opens when shot (no trigger of its own)
			}
		}
		else if (Class == TEXT("func_plat"))
		{
			Mover.Type = EType::Plat;
			const double Height = Entity.Has(TEXT("height")) ? Number(Entity, TEXT("height"), 0.0) : Bounds.GetSize().Z - Number(Entity, TEXT("lip"), 8.0);
			Mover.Pos1 = FVector(0.0, 0.0, -FMath::Max(Height, 0.0)); // waits at the bottom; built at the top
			Mover.Duration = FMath::Max(Height / FMath::Max(Number(Entity, TEXT("speed"), 200.0), 1.0), 0.001);
			Mover.Wait = Number(Entity, TEXT("wait"), 1.0);
		}
		else if (Class == TEXT("func_button"))
		{
			Mover.Type = EType::Button;
			const FVector Dir = MoveDir(Entity);
			const double Distance = Travel(Dir, Bounds, Number(Entity, TEXT("lip"), 4.0));
			Mover.Pos2 = Dir * Distance;
			Mover.Duration = FMath::Max(Distance / FMath::Max(Number(Entity, TEXT("speed"), 40.0), 1.0), 0.001);
			Mover.Wait = Number(Entity, TEXT("wait"), 1.0);
		}
		else if (Class == TEXT("func_bobbing"))
		{
			Mover.Type = EType::Bobbing;
			const double Height = Number(Entity, TEXT("height"), 32.0);
			Mover.Axis = (Flags & 1) ? FVector(Height, 0.0, 0.0) : (Flags & 2) ? FVector(0.0, -Height, 0.0) : FVector(0.0, 0.0, Height);
			Mover.Period = FMath::Max(Number(Entity, TEXT("speed"), 4.0), 0.1);
			Mover.Phase = Number(Entity, TEXT("phase"), 0.0);
		}
		else if (Class == TEXT("func_rotating"))
		{
			Mover.Type = EType::Rotating;
			const double Speed = Number(Entity, TEXT("speed"), 100.0);
			// x axis: roll, y axis: pitch, else yaw (turned the other way round by the mirrored y)
			Mover.Axis = (Flags & 4) ? FVector(0.0, 0.0, Speed) : (Flags & 8) ? FVector(Speed, 0.0, 0.0) : FVector(0.0, -Speed, 0.0);
			Mover.Pivot = Entity.Has(TEXT("origin")) ? FromQ3(Entity.Origin()) : Bounds.GetCenter();
		}
		else if (Class == TEXT("func_pendulum"))
		{
			// swings around the origin brush; the time of a pendulum as long as the part hangs below it
			Mover.Type = EType::Pendulum;
			const double Length = FMath::Max(FMath::Abs(static_cast<double>(Bsp.Models[Model].Mins.Z)), 8.0);
			Mover.Period = UE_DOUBLE_TWO_PI / FMath::Sqrt(800.0 / (3.0 * Length));
			Mover.Axis = FVector(0.0, 0.0, Number(Entity, TEXT("speed"), 30.0));
			Mover.Phase = Number(Entity, TEXT("phase"), 0.0);
			Mover.BaseRotation = FRotator(0.0, -Entity.Angle(), 0.0);
			Mover.Pivot = Entity.Has(TEXT("origin")) ? FromQ3(Entity.Origin()) : Bounds.GetCenter();
		}
		else if (Class == TEXT("func_train"))
		{
			// path_corner to path_corner: wait at each, then on at its speed (or the train's)
			Mover.Type = EType::Train;
			const FVector Origin = Entity.Has(TEXT("origin")) ? FromQ3(Entity.Origin()) : FVector::ZeroVector;
			const double TrainSpeed = Number(Entity, TEXT("speed"), 100.0);
			TArray<const FQ3BspEntity*> Way;
			const FQ3BspEntity* const* First = Corners.Find(Mover.Target);
			for (const FQ3BspEntity* Corner = First ? *First : nullptr; Corner && !Way.Contains(Corner) && Way.Num() < 256;)
			{
				Way.Add(Corner);
				const FQ3BspEntity* const* Next = Corners.Find(Corner->Get(TEXT("target")).ToLower());
				Corner = Next ? *Next : nullptr;
				if (Corner == Way[0])
				{
					Mover.bLoop = true;
				}
			}
			for (int32 C = 0; C < Way.Num(); ++C)
			{
				FQLMovers::FMover::FStop& Stop = Mover.Stops.AddDefaulted_GetRef();
				Stop.Offset = FromQ3(Way[C]->Origin()) - Origin;
				Stop.Wait = FMath::Max(Number(*Way[C], TEXT("wait"), 0.0), 0.0);
				const FQ3BspEntity* Next = C + 1 < Way.Num() ? Way[C + 1] : (Mover.bLoop ? Way[0] : nullptr);
				if (Next)
				{
					const double Speed = FMath::Max(Number(*Way[C], TEXT("speed"), 0.0) > 0.0 ? Number(*Way[C], TEXT("speed"), 0.0) : TrainSpeed, 1.0);
					Stop.Move = FVector::Dist(FromQ3(Next->Origin()), FromQ3(Way[C]->Origin())) / Speed;
				}
				Mover.Period += Stop.Wait + Stop.Move;
			}
			if (Mover.Stops.Num() == 0)
			{
				++Skipped;
				continue; // no way to go
			}
		}
		else
		{
			continue;
		}
		MoverOfModel.Add(Model, Movers->Movers.Num());
		Movers->Movers.Add(MoveTemp(Mover));
	}

	// a door nobody opens by name opens when a player comes near: a box around it (its team) 120 u deep on its thin side
	TSet<int32> TeamsDone;
	for (int32 I = 0; I < Movers->Movers.Num(); ++I)
	{
		const FQLMovers::FMover& Door = Movers->Movers[I];
		if (Door.Type != EType::Door || (Door.Team >= 0 && TeamsDone.Contains(Door.Team)))
		{
			continue;
		}
		FBox Box = Door.Bounds;
		bool bNamed = !Door.TargetName.IsEmpty() || Door.Health > 0.0;
		if (Door.Team >= 0)
		{
			TeamsDone.Add(Door.Team);
			for (const FQLMovers::FMover& Other : Movers->Movers)
			{
				if (Other.Team == Door.Team)
				{
					Box += Other.Bounds;
					bNamed |= !Other.TargetName.IsEmpty() || Other.Health > 0.0;
				}
			}
		}
		if (bNamed)
		{
			continue;
		}
		const FVector Size = Box.GetSize();
		const int32 Thin = Size.X <= Size.Y && Size.X <= Size.Z ? 0 : (Size.Y <= Size.Z ? 1 : 2);
		Box.Min[Thin] -= 120.0;
		Box.Max[Thin] += 120.0;
		FQLMovers::FTrigger& Trigger = Movers->Triggers.AddDefaulted_GetRef();
		Trigger.Box = Box;
		Trigger.Door = I;
	}
	// a platform goes up when a player stands on it at the bottom
	for (int32 I = 0; I < Movers->Movers.Num(); ++I)
	{
		const FQLMovers::FMover& Plat = Movers->Movers[I];
		if (Plat.Type != EType::Plat || !Plat.TargetName.IsEmpty())
		{
			continue;
		}
		FBox Box = Plat.Bounds.ShiftBy(Plat.Pos1);
		for (int32 Axis = 0; Axis < 2; ++Axis)
		{
			if (Box.Max[Axis] - Box.Min[Axis] > 66.0)
			{
				Box.Min[Axis] += 33.0;
				Box.Max[Axis] -= 33.0;
			}
			else
			{
				const double Center = (Box.Min[Axis] + Box.Max[Axis]) * 0.5;
				Box.Min[Axis] = Center - 1.0;
				Box.Max[Axis] = Center + 1.0;
			}
		}
		Box.Max.Z += 8.0;
		FQLMovers::FTrigger& Trigger = Movers->Triggers.AddDefaulted_GetRef();
		Trigger.Box = Box;
		Trigger.Plat = I;
	}
	if (Movers->Movers.Num() > 0 || Shootable > 0 || Skipped > 0)
	{
		UE_LOG(LogQL, Display, TEXT("Quake map %s: %d moving parts, %d triggers (%d doors open when shot, %d trains without a way)"), *BspName,
			Movers->Movers.Num(), Movers->Triggers.Num(), Shootable, Skipped);
	}
	if (HasAuthority())
	{
		Movers->WriteStates(MoverStates);
	}
	else if (MoverStates.Num() > 0)
	{
		Movers->ReadStates(MoverStates);
	}
}

double AQLBspMap::MoverTime() const
{
	const UWorld* World = GetWorld();
	if (const AGameStateBase* GameState = World ? World->GetGameState() : nullptr)
	{
		return GameState->GetServerWorldTimeSeconds();
	}
	return World ? World->GetTimeSeconds() : 0.0;
}

void AQLBspMap::ServerHurtZones()
{
	const double Now = GetWorld()->GetTimeSeconds();
	for (FHurtZone& Zone : HurtZones)
	{
		if (Now < Zone.NextTime)
		{
			continue;
		}
		for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
		{
			const UQLMovementComponent* Move = It->GetQLMovement();
			UQLCombatComponent* Combat = It->GetCombat();
			if (!Move || !Combat || Combat->IsDead() || Move->GetMoveState().Type != QMove::PmType::Normal)
			{
				continue;
			}
			const QMove::PlayerMoveState& S = Move->GetMoveState();
			const QMove::Vec3 Lo = S.Origin + S.Mins();
			const QMove::Vec3 Hi = S.Origin + S.Maxs();
			if (!Zone.Box.Intersect(FBox(FVector(Lo.X, Lo.Y, Lo.Z), FVector(Hi.X, Hi.Y, Hi.Z))))
			{
				continue;
			}
			UE_LOG(LogQL, Verbose, TEXT("hurt zone: %.0f damage to %s"), Zone.Damage, *It->GetDisplayName());
			Combat->ServerDamage(nullptr, Zone.Damage, QMove::Vec3(), 0.f, false, EQLDeathCause::Void);
			Zone.NextTime = Now + Zone.Interval;
			break;
		}
	}
}

void AQLBspMap::ApplyPlayerActions()
{
	for (const TPair<int32, FString>& Fired : Movers->TakePlayerActions())
	{
		const FQLMovers::FPlayerAction* Action = Movers->PlayerActions.Find(Fired.Value);
		AQLPawn* Pawn = nullptr;
		for (TActorIterator<AQLPawn> It(GetWorld()); It && !Pawn; ++It)
		{
			Pawn = It->GetEntityId() == Fired.Key ? *It : nullptr;
		}
		if (!Action || !Pawn || !Pawn->GetCombat())
		{
			continue;
		}
		if (Action->bRemovePowerups)
		{
			Pawn->GetCombat()->ServerRemovePowerups();
		}
		Pawn->GetCombat()->ServerGiveItems(Action->Give);
	}
}

void AQLBspMap::MulticastSpeaker_Implementation(int32 Speaker, int32 Activator)
{
	if (GetNetMode() == NM_DedicatedServer || !OneShots.IsValidIndex(Speaker))
	{
		return;
	}
	const FOneShot& Shot = OneShots[Speaker];
	UE_LOG(LogQL, Verbose, TEXT("map speaker %d: %s (flags %d, activator %d)"), Speaker, *Shot.Sound, Shot.Flags, Activator);
	const AQLPawn* By = nullptr;
	for (TActorIterator<AQLPawn> It(GetWorld()); It && Activator >= 0 && !By; ++It)
	{
		By = It->GetEntityId() == Activator ? *It : nullptr;
	}
	// 8: on the activator, 4: everywhere, else at the speaker
	const FVector Where = (Shot.Flags & 8) && By ? By->GetActorLocation() : Shot.Location;
	const bool b2D = (Shot.Flags & 4) != 0;
	if (Shot.Sound.StartsWith(TEXT("*")))
	{
		// "*falling1.wav": the sound of the activator's model (Quake III's sexed sounds)
		const FString Name = FPaths::GetBaseFilename(Shot.Sound.Mid(1));
		QLFx::PlayerSound(GetWorld(), By ? By->GetSoundModel() : FString(TEXT("sarge")), *Name, Where, b2D);
		return;
	}
	QLSound::Play(GetWorld(), Shot.Sound.Replace(TEXT("\\"), TEXT("/")), Where, b2D);
}

void AQLBspMap::FireTarget(const FString& TargetName, AQLPawn* Activator)
{
	if (Movers.IsValid() && HasAuthority())
	{
		Movers->Fire(TargetName.ToLower(), MoverTime(), 0, Activator ? Activator->GetEntityId() : -1);
		ApplyPlayerActions();
	}
}

void AQLBspMap::OnPlayerSpawned(AQLPawn* Pawn, const FVector& SpawnLocation)
{
	if (!Movers.IsValid() || !Pawn || !HasAuthority())
	{
		return;
	}
	for (const TPair<FVector, FString>& Spot : SpotTargets)
	{
		if (FVector::DistSquared(Spot.Key, SpawnLocation) < 4.0)
		{
			Movers->Fire(Spot.Value, MoverTime(), 0, Pawn->GetEntityId());
			ApplyPlayerActions();
			if (!Movers->Movers.IsEmpty())
			{
				Movers->WriteStates(MoverStates); // a spawn point can also open doors
				ForceNetUpdate();
			}
			return;
		}
	}
}

void AQLBspMap::OnRep_MoverStates()
{
	if (Movers.IsValid())
	{
		Movers->ReadStates(MoverStates);
	}
}

void AQLBspMap::StartMapDownload()
{
	if (bDownloadStarted)
	{
		return;
	}
	const UNetDriver* Driver = GetWorld() ? GetWorld()->GetNetDriver() : nullptr;
	UNetConnection* Connection = Driver ? Driver->ServerConnection : nullptr;
	if (!Connection)
	{
		return;
	}
	bDownloadStarted = true;
	TWeakObjectPtr<AQLBspMap> Self(this);
	QLMapDownload::Request(Connection->LowLevelGetRemoteAddress(true), BspName, [Self](bool bOk, const FString&)
	{
		AQLBspMap* Map = Self.Get();
		if (!Map || !bOk)
		{
			return; // the reason stays on screen; the player keeps watching
		}
		Map->Build();
		if (Map->bLoaded)
		{
			QLDiag::Line(FString::Printf(TEXT("QLDL map %s loaded"), *Map->BspName));
			if (Map->bSpectatingForDownload)
			{
				if (APlayerController* PC = Map->GetWorld()->GetFirstPlayerController())
				{
					PC->ConsoleCommand(TEXT("join"), false);
				}
			}
		}
	});
}

void AQLBspMap::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	// while the map downloads the own player must not run around in a world it cannot see or touch: watch
	if (QLMapDownload::IsDownloading() && bDownloadStarted && !bSpectatingForDownload)
	{
		APlayerController* PC = GetWorld()->GetFirstPlayerController();
		const AQLPawn* Own = PC ? Cast<AQLPawn>(PC->GetPawn()) : nullptr;
		if (Own && Own->GetQLMovement())
		{
			bSpectatingForDownload = true;
			if (!Own->GetQLMovement()->IsSpectator())
			{
				PC->ConsoleCommand(TEXT("team s"), false);
			}
		}
	}
	UpdateFastSky(false);
	if (HasAuthority())
	{
		ServerHurtZones();
	}
	if (!Movers.IsValid() || Movers->IsEmpty())
	{
		return;
	}
	const double Time = MoverTime();
	if (HasAuthority())
	{
		TArray<FQLMovers::FPlayerBox> Players;
		for (TActorIterator<AQLPawn> It(GetWorld()); It; ++It)
		{
			const UQLMovementComponent* Move = It->GetQLMovement();
			if (!Move || Move->GetMoveState().Type != QMove::PmType::Normal)
			{
				continue;
			}
			const QMove::PlayerMoveState& S = Move->GetMoveState();
			const QMove::Vec3 Lo = S.Origin + S.Mins();
			const QMove::Vec3 Hi = S.Origin + S.Maxs();
			FQLMovers::FPlayerBox& Box = Players.AddDefaulted_GetRef();
			Box.Min = FVector(Lo.X, Lo.Y, Lo.Z);
			Box.Max = FVector(Hi.X, Hi.Y, Hi.Z);
			Box.GroundEntity = S.GroundEntity;
			Box.Player = It->GetEntityId();
			Move->GetMoverClock(Box.MoverTime, false);
		}
		if (Movers->ServerTick(Time, Players))
		{
			Movers->WriteStates(MoverStates);
			ForceNetUpdate();
		}
		ApplyPlayerActions();
		for (const TPair<int32, int32>& Fired : Movers->TakeFiredSpeakers())
		{
			MulticastSpeaker(Fired.Key, Fired.Value);
		}
	}
	// drawn where the own player's movement sees them (its command time, see UQLMovementComponent::GetMoverClock)
	double DrawTime = Time;
	if (const APlayerController* Controller = GetWorld()->GetFirstPlayerController())
	{
		if (const AQLPawn* Pawn = Cast<AQLPawn>(Controller->GetPawn()); Pawn && Pawn->GetQLMovement())
		{
			Pawn->GetQLMovement()->GetMoverClock(DrawTime);
		}
	}
	Movers->UpdatePositions(DrawTime);
	for (TPair<int32, TArray<UQLMeshComponent*>>& Pair : MoverMeshes)
	{
		const FQLMovers::FMover& Mover = Movers->Movers[Pair.Key];
		for (UQLMeshComponent* Mesh : Pair.Value)
		{
			if (Mover.IsTurning())
			{
				Mesh->SetRelativeRotation(Mover.Rotation);
			}
			else if (const FVector At = Q(Mover.Offset); !Mesh->GetRelativeLocation().Equals(At, 0.01))
			{
				Mesh->SetRelativeLocation(At);
			}
		}
	}
	for (const FQLMovers::FSoundEvent& Sound : Movers->TakeSounds())
	{
		QLSound::Play(GetWorld(), Sound.Sound, GetActorTransform().TransformPosition(Q(Sound.Location)), false);
	}
}

void AQLBspMap::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	// back in the opposite order of turning on (UE5, Lumen, realism): each puts back what it found
	if (bRealismRendering)
	{
		bRealismRendering = false;
		SetRealismRendering(false, bLumenHardware);
	}
	if (bLumenRendering)
	{
		bLumenRendering = false;
		SetLumenRendering(false, bLumenHardware);
	}
	if (bUE5Rendering)
	{
		bUE5Rendering = false;
		SetUE5Rendering(false);
	}
	Super::EndPlay(EndPlayReason);
}

void AQLBspMap::SpawnHDLights()
{
	for (UPointLightComponent* Old : HDLights)
	{
		if (Old)
		{
			Old->DestroyComponent();
		}
	}
	HDLights.Reset();
	if (GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	// the strongest 48 groups, a little in front of their surface; brightness by the glowing area
	TArray<FEmitter> List;
	Emitters.GenerateValueArray(List);
	List.Sort([](const FEmitter& A, const FEmitter& B) { return A.Area > B.Area; });
	List.SetNum(FMath::Min(List.Num(), 48));
	for (const FEmitter& E : List)
	{
		const FVector Center = E.Sum / E.Area;
		const FVector Normal = E.Normal.GetSafeNormal();
		UPointLightComponent* Light = NewObject<UPointLightComponent>(this, NAME_None, RF_Transient);
		Light->SetupAttachment(GetRootComponent());
		Light->SetMobility(EComponentMobility::Movable);
		Light->SetCastShadows(QLCvars::HDShadows() || bUE5Lights);
		Light->SetRelativeLocation(Q(Center + Normal * 24.0));
		Light->SetLightColor(E.Color / static_cast<float>(E.Area));
		Light->SetIntensity(static_cast<float>(FMath::Clamp(E.Area * 0.4, 800.0, 12000.0)));
		Light->SetAttenuationRadius(static_cast<float>(FMath::Clamp(FMath::Sqrt(E.Area) * 3.0, 256.0, 640.0) * QL::UnitScale));
		Light->RegisterComponent();
		HDLights.Add(Light);
	}
	UE_LOG(LogQL, Display, TEXT("Quake map %s: %d HD lights from %d glowing groups"), *BspName, HDLights.Num(), Emitters.Num());
}

void AQLBspMap::UpdateAmbientSounds()
{
	// s_ambient 0: the map is silent
	if (!QLCvars::AmbientSounds())
	{
		for (TObjectPtr<UAudioComponent>& Sound : SpeakerSounds)
		{
			if (Sound)
			{
				Sound->Stop();
				Sound = nullptr;
			}
		}
		return;
	}
	FVector Listener;
	FRotator Unused;
	if (!QLQuakeFx::CameraView(GetWorld(), Listener, Unused))
	{
		return;
	}
	// Quake's falloff ends at about 1330 u: start inside 1400 u, stop beyond 1600 u (no flicker at the edge).
	// Of each sound only the nearest two play (a room full of torches would take every voice from the
	// weapons); one that plays may stay while it is among the nearest three.
	const double StartDist = 1400.0 * QL::UnitScale;
	const double StopDist = 1600.0 * QL::UnitScale;
	TMap<FString, TArray<TPair<double, int32>>> Groups;
	for (int32 I = 0; I < Speakers.Num(); ++I)
	{
		if (SpeakerSounds[I] && !SpeakerSounds[I]->IsPlaying())
		{
			SpeakerSounds[I] = nullptr;
		}
		const double Dist = Speakers[I].bGlobal ? 0.0 : FVector::Dist(Listener, Speakers[I].Location);
		Groups.FindOrAdd(Speakers[I].Sound).Add(TPair<double, int32>(Dist, I));
	}
	for (TPair<FString, TArray<TPair<double, int32>>>& Group : Groups)
	{
		Group.Value.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key < B.Key; });
		for (int32 Rank = 0; Rank < Group.Value.Num(); ++Rank)
		{
			const double Dist = Group.Value[Rank].Key;
			const int32 Index = Group.Value[Rank].Value;
			TObjectPtr<UAudioComponent>& Sound = SpeakerSounds[Index];
			const bool bWanted = Sound ? (Rank < 3 && Dist < StopDist) : (Rank < 2 && Dist < StartDist);
			if (bWanted && !Sound)
			{
				Sound = QLSound::PlayLoop(GetRootComponent(), Speakers[Index].Sound, Speakers[Index].bGlobal, 1.f, &Speakers[Index].Location);
				if (Sound && Sound->Sound)
				{
					Sound->Sound->Priority = 0.3f; // below the game's sounds
				}
			}
			else if (!bWanted && Sound)
			{
				Sound->Stop();
				Sound = nullptr;
			}
		}
	}
	if (!bAmbientLogged)
	{
		bAmbientLogged = true;
		const int32 Playing = SpeakerSounds.FilterByPredicate([](const TObjectPtr<UAudioComponent>& S) { return S != nullptr; }).Num();
		UE_LOG(LogQL, Display, TEXT("Quake map %s: %d of %d ambient sounds playing near the start"), *BspName, Playing, Speakers.Num());
	}
}

void AQLBspMap::BuildSky(const FQ3BspFile& Bsp, float Brightness)
{
	FQLQuakeAssets& Assets = FQLQuakeAssets::Get();
	FQ3Shader Sky;
	bool bFound = false;
	for (const FQ3BspFace& Face : Bsp.Faces)
	{
		const FQ3BspTexture& Texture = Bsp.Textures[Face.Texture];
		if (Texture.Flags & Q3Bsp::Surf::Sky)
		{
			Sky = Assets.FindShader(Texture.Name);
			bFound = true;
			break;
		}
	}
	if (!bFound)
	{
		return;
	}
	// r_realism: the map's own sun (q3map_sun / q3map_sunExt of the sky shader: Quake's grid degrees, 0 = +x, and the
	// elevation). The light shines from there: pitch = -elevation, yaw = 180 - degrees (the game mirrors Quake's y).
	bSkySun = Sky.bSun && Sky.SunElevation > 0.f;
	if (bSkySun)
	{
		SkySunRotation = FRotator(-FMath::Clamp(Sky.SunElevation, 5.f, 89.f), 180.f - Sky.SunDegrees, 0.f);
		const float Max = FMath::Max3(Sky.SunColor.R, Sky.SunColor.G, Sky.SunColor.B);
		SkySunColor = Max > 0.f ? FLinearColor(FMath::Max(Sky.SunColor.R / Max, 0.25f), FMath::Max(Sky.SunColor.G / Max, 0.25f), FMath::Max(Sky.SunColor.B / Max, 0.25f))
			: FLinearColor(1.f, 0.96f, 0.9f);
		SkySunStrength = FMath::Clamp(Sky.SunIntensity / 120.f, 0.35f, 1.6f);
	}

	// a big box around the map; each side shows its far-box image (or the sky's own image on all sides)
	const FQ3BspModel& World = Bsp.Models[0];
	const FVector Center = FromQ3((World.Mins + World.Maxs) * 0.5f);
	SkyCenter = Center;
	const double S = 32768.0;
	struct FSide
	{
		const TCHAR* Suffix;
		FVector Out;   // direction of the side from the center (game axes, y right)
		FVector Right; // image +u as seen from inside
	};
	// Quake III far box: ft looks along +x, rt to the right, bk back, lf left (y left in Quake = -y here)
	const FSide Sides[] = {
		{ TEXT("_ft"), FVector(1, 0, 0), FVector(0, 1, 0) },
		{ TEXT("_rt"), FVector(0, 1, 0), FVector(-1, 0, 0) },
		{ TEXT("_bk"), FVector(-1, 0, 0), FVector(0, -1, 0) },
		{ TEXT("_lf"), FVector(0, -1, 0), FVector(1, 0, 0) },
		{ TEXT("_up"), FVector(0, 0, 1), FVector(0, 1, 0) },
		{ TEXT("_dn"), FVector(0, 0, -1), FVector(0, 1, 0) },
	};
	UQLMeshComponent* Box = NewMeshPart();
	Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	const TArray<FVector2D> NoUV;
	const TArray<FProcMeshTangent> NoTangents;
	for (int32 I = 0; I < 6; ++I)
	{
		const FSide& Side = Sides[I];
		const FVector Up = FMath::Abs(Side.Out.Z) > 0.5 ? FVector(-Side.Out.Z, 0, 0) : FVector(0, 0, 1);
		const FVector C = (Center + Side.Out * S) * QL::UnitScale;
		const FVector R = Side.Right * S * QL::UnitScale;
		const FVector U = Up * S * QL::UnitScale;
		const TArray<FVector> Positions = { C - R + U, C + R + U, C + R - U, C - R - U };
		// a far-box image covers its side once; a cloud layer repeats (Quake scrolls it over a dome, about 3 times across)
		const double Tile = Sky.SkyBox.IsEmpty() ? 3.0 : 1.0;
		const TArray<FVector2D> UVs = { FVector2D(0, 0), FVector2D(Tile, 0), FVector2D(Tile, Tile), FVector2D(0, Tile) };
		const TArray<FVector> Normals = { -Side.Out, -Side.Out, -Side.Out, -Side.Out };
		const TArray<FColor> Colors = { FColor::White, FColor::White, FColor::White, FColor::White };
		// facing the center
		TArray<int32> Indices = { 0, 1, 2, 0, 2, 3 };
		const FVector Geometric = FVector::CrossProduct(Positions[1] - Positions[0], Positions[2] - Positions[0]);
		if (FVector::DotProduct(Geometric, -Side.Out) > 0.0)
		{
			Indices = { 0, 2, 1, 0, 3, 2 };
		}
		Box->CreateMeshSection(I, Positions, Indices, Normals, UVs, NoUV, NoUV, NoUV, Colors, NoTangents, false);
		FQ3Shader Face = Sky;
		Face.Blend = EQ3Blend::Opaque;
		Face.bLightmapped = false;
		if (!Sky.SkyBox.IsEmpty())
		{
			Face.Image = Sky.SkyBox + Side.Suffix;
			Face.bClamp = true;
		}
		UMaterialInstanceDynamic* Material = Assets.MakeMaterial(this, Face, nullptr, Brightness);
		UTexture* Image = nullptr;
		Material->GetTextureParameterValue(TEXT("Base"), Image);
		SkyMaterials.Add(Material);
		SkyImages.Add(Image);
		Box->SetMaterial(I, Material);
	}
	Box->RegisterComponent();
	BuildCloudLayers(Sky, Center, S * 0.9, Brightness);
	UpdateFastSky(true);
}

void AQLBspMap::BuildCloudLayers(const FQ3Shader& Sky, const FVector& Center, double Radius, float Brightness)
{
	// The sky's stages are Quake's cloud layers (skyparms <farbox> <cloudheight>): drawn over the far box, each moved
	// by its tcMod scale / scroll, the first opaque, the next ones added. Here a sphere inside the box carries them.
	// Their texture coordinates: where the view ray meets a cloud sphere that is cloudheight above the eye straight up
	// and bends down to the horizon (radius 4096); the whole dome spans 0..1 before the layer's own tcMod scale.
	CloudDome = nullptr;
	// over a far box only the moving stages (clouds drifting over it); still overlays there (zen's horizon mask with an
	// inverted alpha and tcMod transform) stay out, the box alone shows as before
	TArray<FQ3Layer> CloudStages;
	for (const FQ3Layer& Layer : Sky.Layers)
	{
		const bool bMoving = !Layer.Scroll.IsNearlyZero() || !FMath::IsNearlyZero(Layer.Rotate) || Layer.AnimFrames.Num() > 1;
		if (Sky.SkyBox.IsEmpty() || bMoving)
		{
			CloudStages.Add(Layer);
		}
	}
	if (CloudStages.Num() == 0)
	{
		return;
	}
	const double H = Sky.CloudHeight > 0.f ? Sky.CloudHeight : 512.0;
	const double R = 4096.0;
	const double HorizonDistance = FMath::Sqrt(FMath::Max(2.0 * H * R - H * H, 1.0));
	auto CloudUV = [&](const FVector& Dir)
	{
		// Dir in Quake axes, unit length
		const double B = Dir.Z * (H - R);
		const double T = B + FMath::Sqrt(FMath::Max(B * B + 2.0 * H * R - H * H, 0.0));
		return FVector2D(0.5 + Dir.X * T / (2.0 * HorizonDistance), 0.5 + Dir.Y * T / (2.0 * HorizonDistance));
	};
	const int32 Rings = 24;
	const int32 Segments = 48;
	FQLQuakeAssets& Assets = FQLQuakeAssets::Get();
	CloudDome = NewMeshPart();
	CloudDome->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	CloudDome->SetCastShadow(false);
	const TArray<FVector2D> NoUV;
	const TArray<FProcMeshTangent> NoTangents;
	for (int32 L = 0; L < CloudStages.Num(); ++L)
	{
		// each later layer a little nearer, so the added ones never fight the opaque one for the depth
		const double LayerRadius = Radius * (1.0 - 0.01 * L);
		TArray<FVector> Positions;
		TArray<FVector> Normals;
		TArray<FVector2D> UVs;
		TArray<FColor> Colors;
		TArray<int32> Indices;
		for (int32 Ring = 0; Ring <= Rings; ++Ring)
		{
			const double Theta = UE_DOUBLE_PI * Ring / Rings; // 0 = straight up
			for (int32 Seg = 0; Seg <= Segments; ++Seg)
			{
				const double Phi = 2.0 * UE_DOUBLE_PI * Seg / Segments;
				const FVector Quake(FMath::Sin(Theta) * FMath::Cos(Phi), FMath::Sin(Theta) * FMath::Sin(Phi), FMath::Cos(Theta));
				const FVector Dir = FromQ3(Quake); // game axes (y mirrored)
				Positions.Add((Center + Dir * LayerRadius) * QL::UnitScale);
				Normals.Add(-Dir);
				UVs.Add(CloudUV(Quake));
				Colors.Add(FColor::White);
			}
		}
		for (int32 Ring = 0; Ring < Rings; ++Ring)
		{
			for (int32 Seg = 0; Seg < Segments; ++Seg)
			{
				const int32 A = Ring * (Segments + 1) + Seg;
				const int32 B = A + Segments + 1;
				// facing the center
				Indices.Append({ A, A + 1, B, A + 1, B + 1, B });
			}
		}
		// the winding faces the center whichever way FromQ3 mirrors (tested on a triangle at the equator, the poles are
		// degenerate)
		const int32 T0 = ((Rings / 2) * Segments) * 6;
		const FVector Geometric = FVector::CrossProduct(Positions[Indices[T0 + 1]] - Positions[Indices[T0]], Positions[Indices[T0 + 2]] - Positions[Indices[T0]]);
		const FVector Mid = (Positions[Indices[T0]] + Positions[Indices[T0 + 1]] + Positions[Indices[T0 + 2]]) / 3.0;
		// (seen from the center like the box's sides: the engine's front faces have their cross product pointing away)
		if (FVector::DotProduct(Geometric, Center * QL::UnitScale - Mid) > 0.0)
		{
			for (int32 I = 0; I + 2 < Indices.Num(); I += 3)
			{
				Swap(Indices[I + 1], Indices[I + 2]);
			}
		}
		CloudDome->CreateMeshSection(L, Positions, Indices, Normals, UVs, NoUV, NoUV, NoUV, Colors, NoTangents, false);
		FQ3Layer Layer = CloudStages[L];
		Layer.bLit = false;
		Layer.bClamp = false;
		CloudDome->SetMaterial(L, Assets.MakeLayerMaterial(this, Layer, nullptr, Brightness, 0.0));
	}
	CloudDome->RegisterComponent();
}

void AQLBspMap::UpdateFastSky(bool bForce)
{
	// r_fastSky: a plain color (r_fastSkyColor) instead of the sky's images, switched at once like Quake
	const bool bFast = QLCvars::FastSky();
	const FLinearColor Color = QLCvars::FastSkyColor();
	if (!bForce && bFast == bSkyFast && (!bFast || Color.Equals(SkyFastColor)))
	{
		return;
	}
	bSkyFast = bFast;
	SkyFastColor = Color;
	if (CloudDome)
	{
		CloudDome->SetVisibility(!bFast); // the plain color is the box's
	}
	for (int32 I = 0; I < SkyMaterials.Num(); ++I)
	{
		if (UMaterialInstanceDynamic* Material = SkyMaterials[I])
		{
			Material->SetTextureParameterValue(TEXT("Base"), bFast ? static_cast<UTexture*>(FQLQuakeAssets::Get().White()) : SkyImages[I].Get());
			Material->SetVectorParameterValue(TEXT("Tint"), bFast ? Color : FLinearColor::White);
		}
	}
}

// -------------------------------------------------------------------------------------------------
// Console: map, maplist, fs_path, fs_restart

namespace
{
	// the travel URL of a map name: a game level or a Quake map; false if there is none
	bool ResolveMapUrl(const FString& Name, FString& Url)
	{
		const FString Level = FString::Printf(TEXT("/Game/Maps/%s"), *Name);
		if (FPackageName::DoesPackageExist(Level))
		{
			Url = Level;
		}
		else if (FQLQuakeFS::Get().HasMap(Name))
		{
			Url = FString::Printf(TEXT("%s?bsp=%s"), AQLBspMap::LevelPath(), *Name.ToLower());
		}
		else
		{
			FQLFactories::Say(FString::Printf(TEXT("map: %s not found (maplist shows the maps)"), *Name));
			return false;
		}
		return true;
	}

	// startserver <map> [factory]: a listen server on that map (the main menu's "Server starten")
	void StartServer(const TArray<FString>& Args, UWorld* World)
	{
		FString Url;
		if (!World || Args.Num() == 0 || !ResolveMapUrl(Args[0], Url))
		{
			UE_LOG(LogQL, Display, TEXT("startserver <map> [factory id]: hosts a game you play on (friends connect to your address)"));
			return;
		}
		// everything after the map is the game mode: "startserver evolution ca vamp"
		if (Args.Num() > 1)
		{
			FString Why;
			const FQLFactory* Factory = FQLFactories::Get().Resolve(FString::Join(TArray<FString>(Args.GetData() + 1, Args.Num() - 1), TEXT(" ")), &Why);
			if (!Factory)
			{
				FQLFactories::Say(TEXT("startserver: ") + Why);
				return;
			}
			Url += FString::Printf(TEXT("?factory=%s"), *Factory->Id);
			FQLFactories::Say(FString::Printf(TEXT("startserver %s: %s"), *Args[0], *FQLFactories::Get().Describe(*Factory)));
		}
		GEngine->SetClientTravel(World, *(Url + TEXT("?listen")), TRAVEL_Absolute);
	}

	void ChangeMap(const TArray<FString>& Args, UWorld* World)
	{
		if (!World || Args.Num() == 0)
		{
			UE_LOG(LogQL, Display, TEXT("map <name> [factory id]: a Quake map (maps/<name>.bsp, see maplist), optionally with a factory (factorylist)"));
			return;
		}
		if (World->GetNetMode() == NM_Client)
		{
			UE_LOG(LogQL, Display, TEXT("map: only the server can change the map"));
			return;
		}
		FString Url;
		if (!ResolveMapUrl(Args[0], Url))
		{
			return;
		}
		// "map <map> <game mode>": everything after the map is the mode ("map evolution ca vamp", "map evolution pql");
		// the game mode applies the factory when the map starts
		if (Args.Num() > 1)
		{
			FString Why;
			const FQLFactory* Factory = FQLFactories::Get().Resolve(FString::Join(TArray<FString>(Args.GetData() + 1, Args.Num() - 1), TEXT(" ")), &Why);
			if (!Factory)
			{
				FQLFactories::Say(TEXT("map: ") + Why);
				return;
			}
			Url += FString::Printf(TEXT("?factory=%s"), *Factory->Id);
			FQLFactories::Say(FString::Printf(TEXT("map %s: %s"), *Args[0], *FQLFactories::Get().Describe(*Factory)));
		}
		else
		{
			const FQLFactory* Current = FQLFactories::Get().Find(FQLFactories::Get().GetCurrentId());
			FQLFactories::Say(FString::Printf(TEXT("map %s: %s (the current mode; another: map %s <mode>)"), *Args[0],
				Current ? *FQLFactories::Get().Describe(*Current) : TEXT("Free For All"), *Args[0]));
		}
		if (World->GetNetMode() == NM_Standalone)
		{
			GEngine->SetClientTravel(World, *Url, TRAVEL_Absolute);
		}
		else
		{
			World->ServerTravel(Url + (World->GetNetMode() == NM_ListenServer ? TEXT("?listen") : TEXT("")), true);
		}
	}

	void ListMaps(FOutputDevice& Out)
	{
		const TArray<FString> Files = FQLQuakeFS::Get().MapNames();
		FString Line;
		for (const FString& File : Files)
		{
			Line += File + TEXT("  ");
			if (Line.Len() > 110)
			{
				Out.Log(Line);
				Line.Reset();
			}
		}
		if (!Line.IsEmpty())
		{
			Out.Log(Line);
		}
		Out.Logf(TEXT("%d Quake maps (map <name>). Own maps: %s/maps"), Files.Num(), *FQLQuakeFS::ProjectBaseDir());
	}

	FAutoConsoleCommandWithWorldAndArgs MapCommand(TEXT("map"),
		TEXT("map <name>: loads a Quake III / Quake Live map (maps/<name>.bsp)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&ChangeMap));

	FAutoConsoleCommandWithWorldAndArgs StartServerCommand(TEXT("startserver"),
		TEXT("startserver <map> [factory id]: hosts a listen server on that map (you play on it, friends connect to you)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&StartServer));

	FAutoConsoleCommandWithOutputDevice MapListCommand(TEXT("maplist"), TEXT("Lists the Quake maps found in the Quake files."),
		FConsoleCommandWithOutputDeviceDelegate::CreateStatic(&ListMaps));

	// test: for every spawn point of the loaded map, how far the wall is straight ahead at eye height (a spawn that
	// faces a wall within 48 u is listed)
	FAutoConsoleCommandWithWorld TestSpawnViewCommand(TEXT("testspawnview"), TEXT("Test: lists the spawn points that face a wall."),
		FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
		{
			FQLShotTraceProvider Shot(World);
			for (TActorIterator<AQLBspMap> It(World); It; ++It)
			{
				int32 Facing = 0;
				const TArray<FTransform> Spots = It->GetSpawnTransforms();
				for (const FTransform& Spot : Spots)
				{
					const FVector Eye = Spot.GetLocation() + FVector(0.0, 0.0, 18.0 * QL::UnitScale);
					const QMove::Vec3 A = QL::ToQuake(Eye);
					const QMove::Vec3 B = QL::ToQuake(Eye + Spot.GetRotation().GetForwardVector() * (2000.0 * QL::UnitScale));
					QMove::TraceResult Hit;
					Shot.Trace(Hit, A, B, QMove::Vec3(), QMove::Vec3());
					const float Dist = 2000.f * Hit.Fraction;
					if (Dist < 48.f)
					{
						++Facing;
					}
					QLDiag::Line(FString::Printf(TEXT("QLSPAWN %s at (%.0f %.0f %.0f) yaw %.0f: wall ahead %.0f u%s"), *It->GetBspName(), A.X, A.Y, A.Z,
						Spot.Rotator().Yaw, Dist, Dist < 48.f ? TEXT("  <-- faces a wall") : TEXT("")));
				}
				QLDiag::Line(FString::Printf(TEXT("QLSPAWN %s: %d spawn points, %d face a wall"), *It->GetBspName(), Spots.Num(), Facing));
			}
		}));

	FAutoConsoleCommandWithOutputDevice PathCommand(TEXT("fs_path"), TEXT("Shows the searched Quake folders and pk3 files in priority order."),
		FConsoleCommandWithOutputDeviceDelegate::CreateLambda([](FOutputDevice& Out)
		{
			for (const FString& Path : FQLQuakeFS::Get().GetSearchPaths())
			{
				Out.Log(Path);
			}
		}));

	FAutoConsoleCommand RestartCommand(TEXT("fs_restart"), TEXT("Rescans the Quake folders (after adding maps or changing fs_basepath)."),
		FConsoleCommandDelegate::CreateLambda([]()
		{
			FQLQuakeFS::Get().Reset();
			FQLQuakeAssets::Get().Reset();
			QLSound::Reset();
			FQLMd3::ResetCache();
		}));

	// vid_restart: the textures again with the current r_picmip / r_textureMode (Quake Live reloads the renderer):
	// the map is loaded again, a client reconnects. Not in the first seconds (a vid_restart line in autoexec.cfg).
	FAutoConsoleCommandWithWorld VidRestartCommand(TEXT("vid_restart"), TEXT("Reloads the map's textures (r_picmip, r_textureMode) at once: the map loads again, a client reconnects."),
		FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
		{
			if (!World || World->GetTimeSeconds() < 3.0)
			{
				UE_LOG(LogQL, Display, TEXT("vid_restart: skipped right after a map load (the textures are fresh)"));
				return;
			}
			FQLQuakeAssets::Get().Reset();
			FQLMd3::ResetCache();
			if (World->GetNetMode() == NM_Client)
			{
				if (APlayerController* PC = World->GetFirstPlayerController())
				{
					PC->ConsoleCommand(TEXT("reconnect"));
				}
			}
			else
			{
				World->ServerTravel(TEXT("?restart"));
			}
		}));
}

namespace
{
	// test: "testfog" counts the items standing in a fog volume and those whose materials got the fog
	FAutoConsoleCommandWithWorldAndArgs TestFogCommand(TEXT("testfog"), TEXT("Test: items in Quake fog volumes and whether their materials are fogged."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			int32 Items = 0, InFog = 0, Fogged = 0;
			for (TActorIterator<AQLItem> It(World); It; ++It)
			{
				++Items;
				FLinearColor Color, Plane;
				float Distance = 0.f;
				if (!AQLBspMap::FogAt(World, It->GetActorLocation(), Color, Plane, Distance))
				{
					continue;
				}
				++InFog;
				TInlineComponentArray<UMeshComponent*> Meshes(*It);
				bool bSet = false;
				for (UMeshComponent* Mesh : Meshes)
				{
					for (int32 I = 0; I < Mesh->GetNumMaterials() && !bSet; ++I)
					{
						FLinearColor Value;
						const UMaterialInstanceDynamic* Material = Cast<UMaterialInstanceDynamic>(Mesh->GetMaterial(I));
						bSet = Material && Material->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("FogColor")), Value) && Value.A > 0.f;
					}
				}
				Fogged += bSet ? 1 : 0;
			}
			UE_LOG(LogQL, Display, TEXT("QLTEST fog: %d items, %d in a fog volume, %d with fogged materials"), Items, InFog, Fogged);
		}));
}

namespace
{
	// test: "firetarget <targetname>" fires a target of the map at the local player (map logic: speakers, gifts, doors)
	FAutoConsoleCommandWithWorldAndArgs FireTargetCommand(TEXT("firetarget"), TEXT("Test: firetarget <targetname> fires that target of the map at you (offline / host)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			APlayerController* Player = World ? World->GetFirstPlayerController() : nullptr;
			for (TActorIterator<AQLBspMap> It(World); It && Args.Num() > 0; ++It)
			{
				It->FireTarget(Args[0], Player ? Cast<AQLPawn>(Player->GetPawn()) : nullptr);
			}
		}));
}
