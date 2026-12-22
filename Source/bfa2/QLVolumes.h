// Map volumes for the movement code (sections 7.9, 12, 22):
//  - UQLContentsComponent: water / lava / slime / void contents for PointContents
//  - UQLTriggerComponent: jump pads and teleporters, touched by the player box after every tick
//  - UQLPlayerClipComponent: invisible collision that only blocks player movement
// They don't use UE overlap events: the movement code tests them itself on the fixed tick, so the
// result is deterministic and can be predicted on the client.

#pragma once

#include "CoreMinimal.h"
#include "Components/BoxComponent.h"
#include "Subsystems/WorldSubsystem.h"
#include "QLVolumes.generated.h"

UENUM(BlueprintType)
enum class EQLContentsType : uint8
{
	Water,
	Lava,
	Slime,
	Void,
};

UCLASS(ClassGroup = (QL), meta = (BlueprintSpawnableComponent))
class BFA2_API UQLContentsComponent : public UBoxComponent
{
	GENERATED_BODY()

public:
	UQLContentsComponent();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "QL")
	EQLContentsType ContentsType = EQLContentsType::Water;

	uint32 GetContentsFlags() const;
	bool ContainsPoint(const FVector& WorldPoint) const;

protected:
	virtual void OnRegister() override;
	virtual void OnUnregister() override;
};

UENUM(BlueprintType)
enum class EQLTriggerType : uint8
{
	JumpPad,
	Teleporter,
};

UCLASS(ClassGroup = (QL), meta = (BlueprintSpawnableComponent))
class BFA2_API UQLTriggerComponent : public UBoxComponent
{
	GENERATED_BODY()

public:
	UQLTriggerComponent();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "QL")
	EQLTriggerType TriggerType = EQLTriggerType::JumpPad;

	// Jump pad: the top of the arc (world space). Teleporter: the destination (world space).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "QL")
	FVector Target = FVector::ZeroVector;

	// Teleporter: view direction at the destination.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "QL")
	FRotator DestinationRotation = FRotator::ZeroRotator;

	// A portal (QLPortal): out along ExitDir (UE direction, the other portal's normal) at the speed the player came
	// in with (at least 320); the view stays unless the exit is in a wall
	bool bPortal = false;
	FVector ExitDir = FVector::UpVector;
	// both portals' frames (UE directions): projectiles keep their angle to the portal (g_portalKeepAngle)
	FVector EntryNormal = FVector::UpVector;
	FVector EntryUp = FVector::ForwardVector;
	FVector ExitUp = FVector::ForwardVector;

	// World-space bounds used for the touch test (triggers are axis-aligned boxes).
	FBox GetTouchBox() const;

protected:
	virtual void OnRegister() override;
	virtual void OnUnregister() override;
};

UCLASS(ClassGroup = (QL), meta = (BlueprintSpawnableComponent))
class BFA2_API UQLPlayerClipComponent : public UBoxComponent
{
	GENERATED_BODY()

public:
	UQLPlayerClipComponent();
};

class AQLItem;

UCLASS()
class BFA2_API UQLWorldSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	void RegisterContents(UQLContentsComponent* Component);
	void UnregisterContents(UQLContentsComponent* Component);
	void RegisterTrigger(UQLTriggerComponent* Component);
	void UnregisterTrigger(UQLTriggerComponent* Component);
	void RegisterItem(AQLItem* Item);
	void UnregisterItem(AQLItem* Item);

	// All items on the map (pickups are tested by the movement code on the fixed tick, like triggers).
	const TArray<TWeakObjectPtr<AQLItem>>& GetItems() const { return Items; }
	// All jump pads and teleporters.
	const TArray<TWeakObjectPtr<UQLTriggerComponent>>& GetTriggers() const { return Triggers; }

	// Contents bits (QMove::Contents) of all contents volumes at a world point.
	uint32 ContentsAt(const FVector& WorldPoint) const;

	// Triggers whose box overlaps the given world-space box.
	void FindTouchedTriggers(const FBox& WorldBox, TArray<UQLTriggerComponent*>& OutTriggers) const;

	// Brush collision of a loaded Quake map (exact Quake traces); null on maps built from boxes.
	void SetBrushCollision(TSharedPtr<const class FQLBrushCollision> InCollision) { BrushCollision = InCollision; }
	const FQLBrushCollision* GetBrushCollision() const { return BrushCollision.Get(); }
	// Doors, platforms and other moving parts of a Quake map (null: none).
	void SetMovers(TSharedPtr<class FQLMovers> InMovers) { Movers = InMovers; }
	const FQLMovers* GetMovers() const { return Movers.Get(); }
	FQLMovers* GetMutableMovers() const { return Movers.Get(); }

private:
	TArray<TWeakObjectPtr<UQLContentsComponent>> ContentsVolumes;
	TArray<TWeakObjectPtr<UQLTriggerComponent>> Triggers;
	TArray<TWeakObjectPtr<AQLItem>> Items;
	TSharedPtr<const FQLBrushCollision> BrushCollision;
	TSharedPtr<FQLMovers> Movers;
};
