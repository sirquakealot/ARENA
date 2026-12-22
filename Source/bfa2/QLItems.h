// Items on the map (sections 15-18): weapons, ammo, health, armor, powerups and holdable items.
// The server decides every pickup inside the player's command (UQLCombatComponent, same tick as the
// movement); the owning client predicts it with the same rules (sound, item hidden, weapon / ammo /
// powerup in its predicted state) and the server confirms or reverts.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "QItems.h"
#include "QLMd3.h"
#include "QLItems.generated.h"

class UPointLightComponent;
class UStaticMeshComponent;

UCLASS()
class BFA2_API AQLItem : public AActor
{
	GENERATED_BODY()

public:
	AQLItem();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	// Server, right after spawning: a map item, or a weapon dropped by a dying player (with its ammo).
	// Wait / Count: the map's respawn seconds and powerup seconds (< 0 = the game's)
	void Setup(QMove::ItemId InId, float InWait = -1.f, float InCount = -1.f);
	// Server: a map powerup's own seconds ("count"), < 0 = the game's
	float GetMapCount() const { return MapCount; }
	void SetupDropped(QMove::ItemId InId, int32 Ammo, const FVector& QuakeVelocity);

	QMove::ItemId GetItemId() const { return static_cast<QMove::ItemId>(ItemIdValue); }
	const QMove::ItemDef& GetDef() const { return QMove::GetItemDef(GetItemId()); }
	bool IsDropped() const { return bDropped; }
	int32 GetDroppedAmmo() const { return bDropped ? DroppedAmmo : -1; }

	// Center of the 30 u touch box (Quake units).
	QMove::Vec3 GetQuakeOrigin() const;

	// Can a player touch it on this machine? (server: available; client: available and not just
	// taken by the own prediction)
	bool IsTouchable() const;

	// Item timers (g_itemTimers): mega health, armors and powerups.
	bool IsTimed() const;

	// Does the factory spawn this kind of item (g_spawnWeapons, g_spawnArmor ...)? Map gifts (target_give) follow it.
	static bool CategoryEnabled(QMove::ItemCategory Category);
	// Server world time when it comes back (0 = never / it is there).
	double GetRespawnTime() const { return RespawnAt; }
	bool IsAvailable() const { return bAvailable; }

	// Server: taken; starts the respawn timer (dropped items disappear).
	// By: who took it (the mega health waits until that player's bonus health has run out)
	void ServerTaken(class AQLPawn* By = nullptr);

	// Server, match start: back to the map's starting state (powerups wait their first delay again,
	// dropped weapons disappear).
	void ServerResetForMatch();

	// Owning client: hide it right away; it shows again if the server doesn't confirm within 0.5 s.
	void PredictTaken();

	// Color of the item (HUD, visuals).
	FLinearColor GetColor() const;

protected:
	UPROPERTY(Replicated)
	uint8 ItemIdValue = 0;

	UPROPERTY(ReplicatedUsing = OnRep_Available)
	bool bAvailable = true;

	UPROPERTY(Replicated)
	double RespawnAt = 0.0;

	// the mega health's timer starts only when its taker is back at the maximum health or dead (Quake Live)
	TWeakObjectPtr<class AQLPawn> MegaHolder;
	bool bWaitForHolder = false;

	UPROPERTY(Replicated)
	bool bDropped = false;

	UPROPERTY(Replicated)
	int32 DroppedAmmo = -1;

	UPROPERTY(VisibleAnywhere, Category = "QL")
	TObjectPtr<USceneComponent> Root;

	UPROPERTY(VisibleAnywhere, Category = "QL")
	TObjectPtr<UStaticMeshComponent> Mesh;

	UPROPERTY(VisibleAnywhere, Category = "QL")
	TObjectPtr<UPointLightComponent> Light;

	// the Quake Live model of the item (from the player's Quake Live files); the placeholder shape without them
	UPROPERTY(Transient)
	TObjectPtr<class UQLMeshComponent> QuakeMesh;

	// the powerups' ring (quad_ring.md3 ...): turns the other way round than the powerup itself
	UPROPERTY(Transient)
	TObjectPtr<class UQLMeshComponent> RingMesh;
	int32 RingModel = -1;

	// cg_simpleItems: the item's Quake Live icon, flat and facing the viewer
	UPROPERTY(Transient)
	TObjectPtr<class UQLMeshComponent> IconMesh;

	UFUNCTION()
	void OnRep_Available();

private:
	float MapWait = -1.f;
	float MapCount = -1.f;
	double RespawnSeconds() const;
	double PredictedTakenSeconds = -1000.0;
	double DroppedAtSeconds = 0.0;
	QMove::Vec3 DropVelocity;
	bool bResting = false;
	bool bDisabled = false;
	bool bInitialDelay = false;
	bool bVisualSetup = false;
	float SpinYaw = 0.f;
	// the Quake models (several for health: cross and sphere) and their sections, lit by the light grid
	TArray<TSharedPtr<const FQLMd3>> QuakeModels;
	TArray<TArray<FQLMd3Section>> QuakeSections;
	double NextLightSeconds = 0.0;
	double GrowStartSeconds = -1000.0; // respawn: the model grows from nothing within a second (cg_itemFx 4)

	bool IsCategoryEnabled() const;
	bool bFogged = false; // in a Quake fog volume (AQLBspMap::UpdateActorFog)
	void ServerTick(float DeltaSeconds);
	void SetupVisual();
	bool bIconTried = false;
	bool SetupIcon();
	void UpdateVisual(float DeltaSeconds);
	double ServerTimeSeconds() const;
};
