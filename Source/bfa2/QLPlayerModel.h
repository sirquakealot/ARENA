// The player as a Quake Live model from the player's Quake files (private testing, like the maps): lower,
// upper and head (.md3) with a .skin and the model's animation.cfg (read from the public format
// description). Legs and torso play their own animations like Quake III (run, back, walk, crouch, swim,
// jump, land, idle / stand, attack, raise, death); the upper body sits on the legs' tag_torso, the head on
// tag_head, the weapon on tag_weapon. Frames are blended every rendered frame. Cosmetic and local.

#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "QLLightGrid.h"
#include "QLMd3.h"
#include "QLPlayerModel.generated.h"

class UQLMeshComponent;

UCLASS(ClassGroup = (QL))
class BFA2_API UQLPlayerModelComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	UQLPlayerModelComponent();

	// "sarge" or "keel/bright" (model / skin, default skin "default"); false without the Quake files.
	bool SetModel(const FString& ModelAndSkin);
	bool IsReady() const { return bReady; }
	const FString& GetModelName() const { return LoadedName; }
	bool IsBuiltSmooth() const { return bBuiltSmooth; } // tried with r_lodBias -3
	// animation.cfg "footsteps": boot, flesh, mech, energy or normal
	const FString& GetFootsteps() const { return Footsteps; }

	// What the animation follows, every rendered frame (game axes, degrees, Quake units per second).
	struct FInput
	{
		float ViewYaw = 0.f;
		float ViewPitch = 0.f; // positive = up
		FVector Velocity = FVector::ZeroVector;
		bool bOnGround = true;
		bool bDucked = false;
		bool bDead = false;
		bool bSwimming = false;
		uint8 Weapon = 0;
		bool bFiring = false; // attack held: the machinegun / gauntlet barrel spins
		double TauntStart = -100.0; // world time of the last taunt: the torso plays its gesture once
	};
	// Places the model with its origin at OriginUE and animates it.
	void Animate(const FInput& In, const FVector& OriginUE);

	// A shot: the torso plays its attack.
	void OnFire();

	// World position and direction of the weapon's muzzle (tag_flash); false without a weapon model.
	bool GetMuzzle(FVector& Location, FVector& Forward) const;

	// Hidden for the owner (first person) like the placeholder body.
	void SetHiddenForOwner(bool bHidden);
	// cg_drawOwnLegs: the own legs seen in first person (only on this machine's own player)
	void SetOwnLegs(bool bShow);
	// Quake III powerup shells on the body (Quake Live shaders powerups/quad, battleSuit, regen, inflated along the
	// normals); invisibility draws only the shimmer of powerups/invisibility instead of the model
	void SetPowerups(uint32 Powerups);
	// Bright skins: the color of the rgbGen entity layers per body part (cg_enemyUpperColor ...); white = none
	void SetPartColors(const FLinearColor& LowerColor, const FLinearColor& UpperColor, const FLinearColor& HeadColor);
	void SetModelVisible(bool bShow);

	// A copy of the body as it is posed now (lower, upper, head; no weapon, no powerup shells) for
	// a dead body left behind: new mesh components under Parent, placed as if the model stood at ModelTransform, with
	// their own copies of the materials (later color changes of the player do not reach it). False before a model.
	// Call FlushPose first: a model outside the picture still has the pose it had when last seen.
	bool CopyBodyTo(USceneComponent* Parent, const FTransform& ModelTransform, TArray<UQLMeshComponent*>& OutParts) const;
	// The vertices of the last Animate, if they were skipped because the model was outside the picture.
	void FlushPose();
	// the portal gun: the railgun drawn as the gray prototype
	void SetPrototypeRail(bool bOn) { bPrototypeRail = bOn; }
	// Dead bodies by weapon (cg_gibStyle 2): the whole body tinted (charred, bloody; white = as it is) and the head gone
	void SetBodyTint(const FLinearColor& Tint);
	void SetHeadless(bool bInHeadless);
	// test: the model and the tint each part's colored sections really have (testcolors)
	FString DebugColors() const;

private:
	bool bPixelBuilt = false; // the gun was built with cg_pixelWeapons
	bool bPrototypeRail = false; // the portal gun
	bool bProtoBuilt = false;
	bool bOwnLegs = false;
	bool bHeadless = false;
	FLinearColor BodyTint = FLinearColor::White;
	FLinearColor BodyTintShown = FLinearColor::White;
	double TauntShown = -100.0; // the taunt whose gesture was started
	void ApplyTints();

	enum EAnim : uint8
	{
		BothDeath1, BothDead1, BothDeath2, BothDead2, BothDeath3, BothDead3,
		TorsoGesture, TorsoAttack, TorsoAttack2, TorsoDrop, TorsoRaise, TorsoStand, TorsoStand2,
		LegsWalkCr, LegsWalk, LegsRun, LegsBack, LegsSwim, LegsJump, LegsLand, LegsJumpB, LegsLandB, LegsIdle, LegsIdleCr, LegsTurn,
		NumAnims
	};
	struct FAnimDef
	{
		int32 First = 0;
		int32 Num = 1;
		int32 Loop = 0;
		float Fps = 15.f;
	};
	struct FPlaying
	{
		uint8 Anim = 0;
		double Start = 0.0;
	};

	bool LoadAnimations(const FString& Folder);
	// the two frames to blend and the blend factor of an animation started at Start
	void FrameAt(const FPlaying& Playing, double Now, int32& A, int32& B, float& Lerp) const;
	void Play(FPlaying& Part, uint8 Anim, double Now, bool bRestart = false);
	bool Finished(const FPlaying& Part, double Now) const;
	void BuildWeapon(uint8 Weapon);
	UQLMeshComponent* NewPart(const TCHAR* Name, USceneComponent* Parent);

	UPROPERTY(Transient)
	TObjectPtr<UQLMeshComponent> Lower;

	UPROPERTY(Transient)
	TObjectPtr<UQLMeshComponent> Upper;

	UPROPERTY(Transient)
	TObjectPtr<UQLMeshComponent> Head;

	UPROPERTY(Transient)
	TObjectPtr<UQLMeshComponent> WeaponMesh;

	// the weapon's barrel on its tag_barrel (machinegun, gauntlet), spun while firing
	UPROPERTY(Transient)
	TObjectPtr<UQLMeshComponent> BarrelMesh;

	TSharedPtr<const FQLMd3> LowerModel, UpperModel, HeadModel, WeaponModel, BarrelModel;
	TArray<FQLMd3Section> LowerSections, UpperSections, HeadSections, WeaponSections, BarrelSections;
	FAnimDef Anims[NumAnims];
	FString LoadedName;
	bool bBuiltSmooth = false;
	FString Footsteps;
	bool bReady = false;
	bool bHiddenForOwner = false;
	FLinearColor ShownColors[3] = { FLinearColor(-1.f, 0.f, 0.f), FLinearColor(-1.f, 0.f, 0.f), FLinearColor(-1.f, 0.f, 0.f) };
	// powerup shells: the wanted powerups, the shells built for them, the model's own section counts
	uint32 WantedPowerups = 0;
	uint32 ShellPowerups = 0;
	int32 OwnSections[3] = { 0, 0, 0 };
	void RebuildShells();

	FPlaying Legs;
	FPlaying Torso;
	uint8 ShownWeapon = 255;
	bool bWasOnGround = true;
	bool bWasDead = false;
	float LegsYaw = 0.f;
	FVector2f Lean = FVector2f::ZeroVector; // cg_playerLean: pitch, roll (degrees)
	bool bHaveLegsYaw = false;
	double LastAnimate = 0.0;
	// Performance (user 23.11.: "more fps"): blending, lighting and uploading every vertex is what a model costs per
	// frame. Only a model the camera can see gets it (InView: a cone around the view with a margin); one certainly
	// outside the picture keeps its last pose, its parts are still placed every frame. The frames of the last Animate
	// are kept for FlushPose.
	bool InView(const FVector& Center) const;
	void UpdateVertices();
	bool bPoseStale = false;
	int32 PoseFrames[4] = { 0, 0, 0, 0 }; // legs A, B, torso A, B
	float PoseLerp[2] = { 0.f, 0.f };
	FQLModelLight PoseLight;
	FQuat BarrelRotation = FQuat::Identity;
	float BarrelSpin = 0.f;  // degrees
	float BarrelSpeed = 0.f; // degrees per second
};
