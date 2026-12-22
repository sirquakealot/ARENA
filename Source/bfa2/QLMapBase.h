// Base for maps built by code (sections 7.9, 23): simple boxes as collision (like BSP brushes), labels,
// contents volumes (water, lava, void), triggers (jump pads, teleporters), lights, spawn points and
// item placements. The geometry is generated in the editor on construction and in the game at load.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "QItems.h"
#include "QLVolumes.h"
#include "QLMapBase.generated.h"

class UDirectionalLightComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UPointLightComponent;
class USkyAtmosphereComponent;
class USkyLightComponent;
class UStaticMesh;
class UStaticMeshComponent;
enum class EQLTeam : uint8;

// An item on the map: Quake units relative to the map actor (touch box center = floor + 15).
struct FQLItemPlacement
{
	QMove::ItemId Item = QMove::ItemId::None;
	FVector Position = FVector::ZeroVector;
	float Wait = -1.f;  // the map's "wait": seconds until it respawns (< 0 = the game's)
	float Count = -1.f; // the map's "count": a powerup's seconds (< 0 = the game's)
};

UCLASS(Abstract)
class BFA2_API AQLMapBase : public AActor
{
	GENERATED_BODY()

public:
	AQLMapBase();

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void PostInitializeComponents() override;
	virtual void BeginPlay() override;

	// Spawn points (UE space, box centers, yaw); the first one is the initial spawn.
	virtual TArray<FTransform> GetSpawnTransforms() const { return {}; }

	// Items the server places at the start (item modes).
	virtual void GetItemPlacements(TArray<FQLItemPlacement>& Out) const {}

	// Capture the Flag (pass 11): the team's spawn points (UE space, box centers, yaw) for respawns or for the
	// match start (Quake III team_CTF_redspawn / team_CTF_redplayer), and its flag's base (UE space: the touch
	// box center, floor + 15 u; yaw). Empty / false on maps without them.
	virtual TArray<FTransform> GetTeamSpawnTransforms(EQLTeam Team, bool bMatchStart) const { return {}; }
	virtual bool GetFlagBase(EQLTeam Team, FVector& OutLocation, float& OutYaw) const { return false; }

	// Server: a player spawned at this spot (UE space, box center); the map fires what its spawn point targets.
	virtual void OnPlayerSpawned(class AQLPawn* Pawn, const FVector& SpawnLocation) {}

	// Quake units -> UE space relative to the actor.
	static FVector Q(const FVector& QuakeUnits);

protected:
	UPROPERTY(VisibleAnywhere, Category = "QL")
	TObjectPtr<USceneComponent> Root;

	UPROPERTY(VisibleAnywhere, Category = "QL")
	TObjectPtr<UDirectionalLightComponent> Sun;

	UPROPERTY(VisibleAnywhere, Category = "QL")
	TObjectPtr<USkyLightComponent> SkyLight;

	UPROPERTY(VisibleAnywhere, Category = "QL")
	TObjectPtr<USkyAtmosphereComponent> Atmosphere;

	UPROPERTY()
	TObjectPtr<UStaticMesh> CubeMesh;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> BaseMaterial;

	// Generates the map. Called once in the editor (construction) and once in the game.
	virtual void Build() {}

	// All positions and sizes in Quake units relative to the actor.
	UStaticMeshComponent* AddBox(const FVector& Min, const FVector& Max, const FColor& Color, bool bCollision = true);
	UStaticMeshComponent* AddRotatedBox(const FVector& Center, const FVector& Size, const FRotator& Rotation, const FColor& Color, bool bCollision = true);
	// Ramp rising along +X from (X0, z 0); optional platform at the top.
	void AddRamp(float X0, float Length, float YCenter, float Width, float AngleDeg, float PlatformDepth, const FColor& Color, const FColor& PlatformColor);
	void AddLabel(const FVector& Position, const FString& Text, const FColor& Color, float Size = 14.f, float Yaw = 180.f);
	// Floor slab (64 u thick, top at z 0) with rectangular holes.
	void AddFloorWithHoles(const FBox2D& Outer, const TArray<FBox2D>& Holes, const FColor& Color);
	void AddContents(const FVector& Min, const FVector& Max, EQLContentsType Type);
	void AddTrigger(const FVector& Min, const FVector& Max, EQLTriggerType Type, const FVector& Target, float DestinationYaw);
	UPointLightComponent* AddLight(const FVector& Position, const FColor& Color, float RadiusU, float Intensity);
	UMaterialInstanceDynamic* MaterialFor(const FColor& Color);
	// A generated part created by a subclass: attached to the root and removed again with the rest.
	void AdoptPart(USceneComponent* Part);

private:
	UPROPERTY(Transient)
	TArray<TObjectPtr<USceneComponent>> Generated;

	UPROPERTY(Transient)
	TMap<uint32, TObjectPtr<UMaterialInstanceDynamic>> Materials;

	template <class T>
	T* NewPart();
	void ClearGenerated();
};
