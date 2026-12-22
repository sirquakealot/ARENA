// The portal gun (only the server admin gives it: "give portalgun <player id>", checked against the key file
// baseq3/admin.key on the admin's PC and on the server). Its holder's railgun (shown as the pixel railgun) shoots
// portals instead of slugs: the first shot the blue one, the second the orange one, then in turn. A player's two
// portals are a pair of teleporters that exist on every machine (the movement predicts them like a map's
// teleporter): who walks into one comes out of the other at 400 u/s, projectiles fly through (g_projectileTeleport).
// The portals go when the gun is taken away again ("give portalgun <id>" once more) or the player leaves.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "QLPortal.generated.h"

class AQLPawn;
class UQLTriggerComponent;
class UStaticMeshComponent;

UCLASS(NotPlaceable)
class BFA2_API AQLPortal : public AActor
{
	GENERATED_BODY()

public:
	AQLPortal();
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void Tick(float DeltaSeconds) override;

	// Server: the holder's portal shot hit the wall at HitUE (surface normal NormalUE).
	static void Shoot(AQLPawn* Shooter, const FVector& HitUE, const FVector& NormalUE);
	// Server: every portal of this player goes.
	static void RemoveAll(UWorld* World, int32 PlayerId);
	// The key in baseq3/admin.key on this machine (empty = none).
	static FString AdminKey();
	// The portal gun's look: the railgun's own textures gray with yellow stripes (a prototype) on this mesh
	static void MakePrototype(class UQLMeshComponent* Mesh);

private:
	UPROPERTY(ReplicatedUsing = OnRep_Place)
	FVector_NetQuantize Place;
	UPROPERTY(ReplicatedUsing = OnRep_Place)
	FVector_NetQuantizeNormal Normal;
	UPROPERTY(Replicated)
	int32 OwnerId = -1;
	UPROPERTY(ReplicatedUsing = OnRep_Place)
	uint8 Index = 0; // 0 blue, 1 orange
	// the oval's long axis (in the surface): up on walls, the shooter's view on floors and ceilings
	UPROPERTY(ReplicatedUsing = OnRep_Place)
	FVector_NetQuantizeNormal Up;

	UPROPERTY(Transient)
	TObjectPtr<UQLTriggerComponent> Trigger;
	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> Ring;

	UFUNCTION()
	void OnRep_Place();
	void ApplyPlace();
	// the trigger teleports to the other portal of the pair (none yet: it is out of reach)
	void UpdateTrigger();
	double NextOwnerCheck = 0.0;
};
