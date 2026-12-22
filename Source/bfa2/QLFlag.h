// Capture the Flag (pass 11): the red and the blue flag. At its base, carried by an enemy (on the back) or
// dropped where the carrier died; a dropped flag returns to its base after g_flagReturnTime seconds, when a
// teammate of the flag touches it, or at once when it falls into the void or lava. The server decides every
// touch (box against box like the items); the game mode scores and announces the events.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "QMoveTypes.h"
#include "QLMd3.h"
#include "QLFlag.generated.h"

class AQLPawn;
class UPointLightComponent;
class UQLMeshComponent;
enum class EQLTeam : uint8;

UENUM()
enum class EQLFlagState : uint8
{
	AtBase,
	Carried,
	Dropped,
};

UCLASS()
class BFA2_API AQLFlag : public AActor
{
	GENERATED_BODY()

public:
	AQLFlag();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	// Server, right after spawning: whose flag and its base (UE space: the touch box center, floor + 15 u; yaw).
	void Setup(EQLTeam InTeam, const FVector& InBaseLocation, float InBaseYaw);

	EQLTeam GetTeam() const;
	EQLFlagState GetState() const { return State; }
	AQLPawn* GetCarrier() const { return State == EQLFlagState::Carried ? Carrier.Get() : nullptr; }
	// server world time it was dropped (0 = not dropped): the HUD counts down the return
	double GetDroppedTime() const { return DroppedTime; }
	const FVector& GetBaseLocation() const { return BaseLocation; }

	// Server: the carrier died or left: the flag falls from there (Quake velocity). In the void it goes home.
	void ServerDrop(const FVector& Location, const FVector& QuakeVelocity);
	// Server: back to the base (a teammate touched it, the return time ran out, a capture, a new match).
	void ServerReturn();

	// The flag of a team on this map / the flag a player carries (none: null).
	static AQLFlag* Find(const UWorld* World, EQLTeam Team);
	static AQLFlag* CarriedBy(const AQLPawn* Pawn);

protected:
	UPROPERTY(Replicated)
	uint8 TeamValue = 0;

	UPROPERTY(Replicated)
	EQLFlagState State = EQLFlagState::AtBase;

	UPROPERTY(Replicated)
	TObjectPtr<AQLPawn> Carrier;

	UPROPERTY(Replicated)
	double DroppedTime = 0.0;

	UPROPERTY(Replicated)
	FVector BaseLocation = FVector::ZeroVector;

	UPROPERTY(Replicated)
	float BaseYaw = 0.f;

	UPROPERTY(VisibleAnywhere, Category = "QL")
	TObjectPtr<USceneComponent> Root;

	UPROPERTY(VisibleAnywhere, Category = "QL")
	TObjectPtr<UPointLightComponent> Light;

	// the Quake Live flag (models/flag3, waving), the placeholder pole and cloth without the Quake files
	UPROPERTY(Transient)
	TObjectPtr<UQLMeshComponent> QuakeMesh;

	UPROPERTY(Transient)
	TObjectPtr<class UStaticMeshComponent> PoleMesh;

	UPROPERTY(Transient)
	TObjectPtr<class UStaticMeshComponent> ClothMesh;

private:
	TSharedPtr<const FQLMd3> Model;
	TArray<FQLMd3Section> Sections;
	bool bVisualSetup = false;
	double AnimStart = 0.0;
	// server: a dropped flag falls until it rests
	QMove::Vec3 DropVelocity;
	bool bResting = false;
	double FallingSince = 0.0;

	void ServerTick(float DeltaSeconds);
	void ServerTouches();
	void SetupVisual();
	void UpdateVisual();
	double ServerTimeSeconds() const;
};
