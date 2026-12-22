// A Quake III / Quake Live map (.bsp) loaded at runtime from the Quake files (QLQuakeFS): the level
// /Game/Maps/Q3Map holds one of these actors, the map name comes with the URL (?bsp=campgrounds) and is
// replicated to the clients, which load the same file themselves.
//  - drawing: faces with their original images and lightmaps (unlit, like Quake), Bezier patches, sky box
//  - collision: every solid brush as a convex hull (exact Quake brush shapes), player clip separately,
//    patches as thin hulls; slick / nodamage / metal steps as surface tags
//  - entities: spawn points, items (dropped to the floor like Quake), jump pads, teleporters,
//    water / lava / slime, trigger_hurt death zones, looping target_speaker sounds (fire, wind, hum)
//  - movers: doors, platforms, buttons, bobbing and turning parts (QLMovers), run by the server

#pragma once

#include "CoreMinimal.h"
#include "QLMapBase.h"
#include "QMoveTypes.h"
#include "QLBspMap.generated.h"

class FQ3BspFile;
class FQLMovers;
struct FQ3Shader;
class UPostProcessComponent;
class UQLMeshComponent;

// The state of a door, platform or button (server -> clients); positions follow from it and the server time.
USTRUCT()
struct FQLMoverStateRep
{
	GENERATED_BODY()

	UPROPERTY()
	uint8 Phase = 0;     // QLMover::EPhase

	UPROPERTY()
	float StartFrac = 0.f;

	UPROPERTY()
	double StartTime = 0.0;
};

UCLASS()
class BFA2_API AQLBspMap : public AQLMapBase
{
	GENERATED_BODY()

public:
	AQLBspMap();

	virtual void PostInitializeComponents() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual TArray<FTransform> GetSpawnTransforms() const override;
	virtual void GetItemPlacements(TArray<FQLItemPlacement>& Out) const override;
	virtual TArray<FTransform> GetTeamSpawnTransforms(EQLTeam Team, bool bMatchStart) const override;
	virtual bool GetFlagBase(EQLTeam Team, FVector& OutLocation, float& OutYaw) const override;
	virtual void OnPlayerSpawned(class AQLPawn* Pawn, const FVector& SpawnLocation) override;

	const FString& GetBspName() const { return BspName; }
	// Before the actor finishes spawning (tests); maps in a level get the name from the URL.
	void SetBspName(const FString& Name) { BspName = Name; }
	bool IsLoaded() const { return bLoaded; }
	// the map's target_location names: the nearest one to a point (game Quake units), "" if the map has none
	FString LocationName(const QMove::Vec3& Point) const;
	bool HasLocations() const { return Locations.Num() > 0; }
	// race: the race_point checkpoints in order (start ... finish), game Quake units; empty if the map has none
	const TArray<FVector>& GetRacePoints() const { return RacePoints; }
	// race with defrag timers (most workshop race maps): the trigger volumes that start, check or stop the clock,
	// game Quake units; Kind 0 start, 1 checkpoint, 2 finish
	struct FRaceVolume
	{
		FBox Box;
		uint8 Kind = 0;
		int32 Checkpoint = -1; // the checkpoint it counts for (several triggers can share one)
	};
	const TArray<FRaceVolume>& GetRaceVolumes() const { return RaceVolumes; }
	int32 GetRaceCheckpoints() const { return RaceCheckpoints; }
	// the stages the HUD counts: the race_points, or start + checkpoints + finish of the defrag timers (0 = no race)
	int32 GetRaceStageCount() const;
	// the doors, platforms and other moving parts (null before the map is built)
	FQLMovers* GetMovers() const { return Movers.Get(); }

	// Quake III world coordinates (y left) -> game Quake units (UE axes, y right)
	static FVector FromQ3(const FVector& P) { return FVector(P.X, -P.Y, P.Z); }
	static FVector FromQ3(const FVector3f& P) { return FVector(P.X, -P.Y, P.Z); }

	// Quake fog volumes (fogparms) on models: a player or item standing in one gets the fog like Quake III fogs every
	// entity in a fog brush. The fog at a point (UE world space): false if there is none.
	static bool FogAt(const UWorld* World, const FVector& WorldPoint, FLinearColor& OutColor, FLinearColor& OutPlane, float& OutDistance);
	// Sets the fog of the point on all of the actor's mesh materials (each frame while in fog, once more when it leaves).
	static void UpdateActorFog(AActor* Actor, const FVector& WorldPoint, bool& bInOutFogged);

	// Server, tests (firetarget): fires a targetname of the map like a trigger touched by that player.
	void FireTarget(const FString& TargetName, class AQLPawn* Activator);

	// The level that hosts Quake maps.
	static const TCHAR* LevelPath() { return TEXT("/Game/Maps/Q3Map"); }

protected:
	virtual void Build() override;

	UPROPERTY(ReplicatedUsing = OnRep_BspName, EditAnywhere, Category = "QL")
	FString BspName;

	UFUNCTION()
	void OnRep_BspName();

	UPROPERTY(ReplicatedUsing = OnRep_MoverStates)
	TArray<FQLMoverStateRep> MoverStates;

	UFUNCTION()
	void OnRep_MoverStates();

	// a one-shot target_speaker fired on the server (index into OneShots, the activator's entity id or -1)
	UFUNCTION(NetMulticast, Unreliable)
	void MulticastSpeaker(int32 Speaker, int32 Activator);

private:
	void BuildSurfaces(const FQ3BspFile& Bsp, float Brightness, int32 LightmapShift);
	void BuildCollision(const FQ3BspFile& Bsp, const TSet<int32>& SolidModels);
	void BuildEntities(const FQ3BspFile& Bsp);
	void BuildSky(const FQ3BspFile& Bsp, float Brightness);
	// the movers of the map's entities (before the surfaces and the collision, which leave their models out)
	void BuildMovers(const FQ3BspFile& Bsp);
	// server time in seconds (the same on every machine)
	double MoverTime() const;
	TSharedPtr<FQLMovers> Movers;
	TMap<int32, int32> MoverOfModel; // brush model -> mover index
	// brush models built around an origin brush are stored relative to it: where they really are (game Quake units)
	TMap<int32, FVector> ModelOrigin;
	TMap<int32, TArray<UQLMeshComponent*>> MoverMeshes; // kept alive by the map's parts
	UQLMeshComponent* NewMeshPart();
	class UProceduralMeshComponent* NewPhysicsPart();
	// starts the looping map sounds near the listener and stops the far ones (4 times a second)
	void UpdateAmbientSounds();

	UPROPERTY(Transient)
	TObjectPtr<UPostProcessComponent> PostProcess;

	// the sky box's materials with their own images, for r_fastSky / r_fastSkyColor switched while playing
	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> SkyMaterials;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UTexture>> SkyImages;
	bool bSkyFast = false;
	FLinearColor SkyFastColor = FLinearColor::Black;
	void UpdateFastSky(bool bForce);
	// the sky shader's moving cloud layers on a sphere inside the sky box (none for a far box alone)
	UPROPERTY(Transient)
	TObjectPtr<UQLMeshComponent> CloudDome;
	void BuildCloudLayers(const FQ3Shader& Sky, const FVector& Center, double Radius, float Brightness);

	// the fog brushes (planes in game Quake units, relative to the map) with what their materials get
	struct FFogVolume
	{
		TArray<FPlane> Planes;
		FLinearColor Color = FLinearColor::Transparent;
		FLinearColor Plane = FLinearColor::Transparent;
		float Distance = 1.f;
	};
	TArray<FFogVolume> FogVolumes;
	static TWeakObjectPtr<AQLBspMap> FogMap; // the map the last fog volumes came from

	TArray<FVector4> Spawns; // game Quake units, yaw
	// CTF: the team spawns [red, blue][respawn, match start] and the flag bases (touch box center, yaw)
	TArray<FVector4> TeamSpawns[2][2];
	FVector4 FlagBases[2];
	bool bFlagBase[2] = { false, false };
	FTransform SpotTransform(const FVector4& Spot) const;
	TArray<FQLItemPlacement> Items;
	TArray<TPair<FVector, FString>> Locations; // target_location: where (game Quake units), the name without colors
	TArray<TPair<FVector, FString>> SpotTargets; // spawn points with a target: where (UE space, box center), what they fire
	// the server applies what triggers, buttons and spawn points fired at a player (target_give ...)
	void ApplyPlayerActions();
	TArray<FVector> RacePoints;
	TArray<FRaceVolume> RaceVolumes;
	int32 RaceCheckpoints = 0;
	bool bLoaded = false;
	// client: the map is being downloaded from the server (QLMapDownload); the own player watches meanwhile
	bool bDownloadStarted = false;
	bool bSpectatingForDownload = false;
	void StartMapDownload();
	bool bHDLighting = false; // r_hdTextures surfaces: the sky light captures the map for their reflections
	// r_hdTextures: the map's glowing surfaces (lamps, light panels, lava) as real lights for the HD surfaces' gloss
	UPROPERTY(Transient)
	TArray<TObjectPtr<class UPointLightComponent>> HDLights;
	struct FEmitter
	{
		FVector Sum = FVector::ZeroVector; // area-weighted position (UE space)
		FVector Normal = FVector::ZeroVector;
		FLinearColor Color = FLinearColor::Black;
		double Area = 0.0;                 // square Quake units
	};
	TMap<FIntVector, FEmitter> Emitters;
	void SpawnHDLights();
	// brush models of entities for other game types (not drawn, not solid)
	TSet<int32> OffModels;

public:
	// r_ue5Graphics: which surfaces get the lit material made from their texture, and the rendering it turns on
	static bool UE5Surface(const struct FQ3Shader& Shader);
	static void SetUE5Rendering(bool bOn);
	bool bUE5Rendering = false;
	bool bUE5Lights = false; // r_ue5Graphics: lamps and lava as lights with shadows
	// r_lumenSun: this map has a sky and is lit by a sun from it (Lumen)
	bool bLumenSun = false;
	bool bLumenRendering = false;
	bool bLumenHardware = false; // ray traced (else the light proxies)
	UPROPERTY(Transient)
	TArray<TObjectPtr<class UStaticMeshComponent>> LightProxies;
	void SpawnLightProxies(const class FQ3BspFile& Bsp);

	// r_realism (own, user 25.11.): every map made to look real automatically, nothing per map (see SetupRealism)
	bool bRealism = false;
	bool bRealismRendering = false;
	// the sky shader's own sun (q3map_sun / q3map_sunExt): r_realism puts the Lumen sun there
	bool bSkySun = false;
	FRotator SkySunRotation = FRotator::ZeroRotator;
	FLinearColor SkySunColor = FLinearColor::White;
	float SkySunStrength = 1.f;
	FVector SkyCenter = FVector::ZeroVector; // the sky box's center (game Quake units)
	UPROPERTY(Transient)
	TObjectPtr<class UExponentialHeightFogComponent> RealismFog;
	// r_realism: the sun itself in the sky (a glowing disc inside the sky box where q3map_sun puts it)
	UPROPERTY(Transient)
	TObjectPtr<class UStaticMeshComponent> SunDisc;
	UPROPERTY(Transient)
	TArray<TObjectPtr<class USphereReflectionCaptureComponent>> ReflectionCaptures;
	// godrays, light in the air, reflection captures (after the surfaces, lights and sky are built)
	void SetupRealism();
	// the engine settings r_realism needs while the map runs (undone in EndPlay)
	static void SetRealismRendering(bool bOn, bool bLumenReflections);
	// r_realism: the shaders that get the lit material (more than r_ue5Graphics: extra stages stay on top, grates,
	// tcMod scale); bOutShiny = Quake gave it a fake reflection stage (real reflections take its place)
	static bool RealismSurface(const FQ3Shader& Shader, bool& bOutShiny);
	// the maps' painted light beams and sun rays (additive cones under lamps, "godray" sprites): hidden when r_realism
	// draws real ones
	static bool IsPaintedBeam(const FQ3Shader& Shader);
public:
	// r_lumenSun: the sun to a new random point of the sky (the lumensun command)
	void RollLumenSun();
	// r_realism: the sun where the map's sky shader puts it (q3map_sun), else a random point like r_lumenSun
	void PlaceRealismSun();
	static void SetLumenRendering(bool bOn, bool bHardware);
private:
public:
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
protected:

	struct FSpeaker
	{
		FVector Location;    // UE space
		FString Sound;
		bool bGlobal = false; // heard everywhere (spawnflags 4)
	};
	TArray<FSpeaker> Speakers;
	// target_speakers that play when fired (built the same on every machine, so the index is the same everywhere)
	struct FOneShot
	{
		FVector Location;  // UE space
		FString Sound;     // "*falling1.wav": the activator's model's sound
		int32 Flags = 0;   // 4 = heard everywhere, 8 = played on the activator
	};
	TArray<FOneShot> OneShots;
	// trigger_hurt below 100 damage (100 and more is a death zone): "dmg" every game frame of 100 ms, spawnflags 16
	// (SLOW) once a second, to the first player in it (Quake III keeps one timestamp per trigger); game Quake units
	struct FHurtZone
	{
		FBox Box = FBox(ForceInit);
		float Damage = 5.f;
		double Interval = 0.1;
		double NextTime = 0.0;
	};
	TArray<FHurtZone> HurtZones;
	void ServerHurtZones();
	UPROPERTY(Transient)
	TArray<TObjectPtr<class UAudioComponent>> SpeakerSounds;
	FTimerHandle AmbientTimer;
	bool bAmbientLogged = false;
};
