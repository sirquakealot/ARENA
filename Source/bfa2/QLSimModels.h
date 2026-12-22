// GRIDFALL's own models (taken over for cg_pixelWeapons), built by code from boxes (the simulation's cube look): the eight weapons, the pickups,
// and two player models - the "Runner" (the player and teammates) and the "Daemon" (enemies). No files needed.
// Model space: Quake units, X forward, Y right, Z up. The vertex alpha is the glow share (255 = neon accent,
// which also takes the tint: team or enemy color).

#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "QItems.h"
#include "QLSimModels.generated.h"

class UMaterialInstanceDynamic;
class UMaterialInterface;
class UQLMeshComponent;

namespace QLSimModels
{
	struct FSimBox
	{
		FVector Min;
		FVector Max;
		FColor Color;
	};

	struct FWeaponModel
	{
		TArray<FSimBox> Body;
		TArray<FSimBox> Spinner;       // turns around the X axis through SpinPivot (machinegun barrels, gauntlet blade)
		FVector SpinPivot = FVector::ZeroVector;
		FVector Muzzle = FVector::ZeroVector;
		FVector Center = FVector::ZeroVector; // middle of the model (pickups are centered on it)
	};

	// Weapon = QMove::Weapon value (1 gauntlet ... 8 plasma gun)
	BFA2_API const FWeaponModel& Weapon(uint8 Weapon);
	BFA2_API FLinearColor WeaponNeon(uint8 Weapon);
	// a pickup, centered on the item's origin
	BFA2_API void Item(QMove::ItemId Id, TArray<FSimBox>& Out, TArray<FSimBox>& OutRing);

	// Adds the boxes as one mesh section (Place: model space -> component space, still in Quake units).
	BFA2_API void AddBoxes(UQLMeshComponent* Mesh, int32 Section, const TArray<FSimBox>& Boxes, const FTransform& Place, UMaterialInterface* Material);
	// the lit body material with glow (Tint = color of the neon accents, Glow = their brightness)
	BFA2_API UMaterialInstanceDynamic* BodyMaterial(UObject* Outer, const FLinearColor& Tint, float Glow = 6.f);
	// the weapons' matte material (their own colors)
	BFA2_API UMaterialInstanceDynamic* WeaponMaterial(UObject* Outer);
	// plain glowing color (effects)
	BFA2_API UMaterialInstanceDynamic* GlowMaterial(UObject* Outer, const FLinearColor& Tint, float Brightness = 4.f);
	BFA2_API UQLMeshComponent* NewMesh(AActor* Owner, USceneComponent* Parent, bool bCastShadow);
}

// A player built from boxes, animated from the movement state: legs run with the ground speed, tuck in the air,
// bend when crouched; torso, head and gun arm follow the view pitch.
UCLASS()
class BFA2_API UQLSimPlayerModel : public USceneComponent
{
	GENERATED_BODY()

public:
	struct FInput
	{
		float ViewYaw = 0.f;
		float ViewPitch = 0.f;
		FVector Velocity = FVector::ZeroVector; // Quake units
		bool bOnGround = true;
		bool bDucked = false;
		uint8 Weapon = 0;
	};

	// bEnemy: the Daemon instead of the Runner. Tint: neon color.
	void Setup(bool bEnemy, const FLinearColor& Tint);
	bool IsSetup(bool bEnemy, const FLinearColor& Tint) const { return bBuilt && bEnemyBuilt == bEnemy && Tint.Equals(BuiltTint, 0.01f); }
	// Origin: the Quake player origin in UE space
	void Animate(const FInput& In, const FVector& Origin);
	void SetModelVisible(bool bInVisible);
	bool IsModelVisible() const { return bShown; }
	void SetOwnerHidden(bool bHidden);
	void OnFire() { FireSeconds = FPlatformTime::Seconds(); }
	bool GetMuzzle(FVector& Location, FVector& Forward) const;

private:
	UPROPERTY(Transient)
	TObjectPtr<UQLMeshComponent> Torso;
	UPROPERTY(Transient)
	TObjectPtr<UQLMeshComponent> Head;
	UPROPERTY(Transient)
	TObjectPtr<UQLMeshComponent> Legs[2];
	UPROPERTY(Transient)
	TObjectPtr<UQLMeshComponent> Arms[2];
	UPROPERTY(Transient)
	TObjectPtr<UQLMeshComponent> Gun;
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> Material;

	bool bBuilt = false;
	bool bEnemyBuilt = false;
	bool bShown = false;
	bool bOwnerHidden = false;
	FLinearColor BuiltTint = FLinearColor::Black;
	uint8 ShownWeapon = 255;
	double Phase = 0.0;
	double LastSeconds = 0.0;
	double FireSeconds = -1000.0;
	float Stride = 0.f;
	FVector MuzzleLocal = FVector::ZeroVector;
};
