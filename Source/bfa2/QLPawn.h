// The player (section 7.1, 27, 28): an APawn (not ACharacter) whose root is the Quake player box.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "QLMd3.h"
#include "QLPawn.generated.h"

class UBoxComponent;
class UCameraComponent;
class UQLPlayerModelComponent;
enum class EQLTeam : uint8;
namespace QMove { struct PlayerMoveState; }
class UQLCombatComponent;
class UQLMovementComponent;
class UStaticMeshComponent;

UCLASS()
class BFA2_API AQLPawn : public APawn
{
	GENERATED_BODY()

public:
	AQLPawn();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual FRotator GetViewRotation() const override;
	// The player sitting at this machine (bots on the server are not: their sounds and model are the others').
	virtual bool IsLocallyControlled() const override;
	virtual UPawnMovementComponent* GetMovementComponent() const override;

	UQLMovementComponent* GetQLMovement() const { return Movement; }
	UQLCombatComponent* GetCombat() const { return Combat; }

	// Entity number for the movement code (same on server and clients): player id + 1, or the dummy id.
	int32 GetEntityId() const;

	// Display name for obituaries and the HUD.
	FString GetDisplayName() const;

	// Target dummy (sv_cheats "spawndummy"): a player without a controller that stands still,
	// takes damage and knockback, and comes back at its home spot after dying.
	void MakeDummy(int32 InDummyId, const FVector& Home, float Yaw);

	// Team in the team modes: the player's, or the dummy's own (red / blue, none in FFA).
	EQLTeam GetTeam() const;
	// race: the box no longer blocks other players' movement (called every frame by the movement component)
	void UpdateRaceCollision();
	// Quake fog volumes: the player's model (and own gun) in a fog brush is fogged
	void UpdateFog();
	bool bRaceCollisionOff = false;
	bool bFogged = false;
	// the model whose voice the player has (pain, death, jump, fall) and its footsteps type (animation.cfg)
	FString GetSoundModel() const;
	FString GetFootsteps() const;
	void SetDummyTeam(EQLTeam Team);
	// Both on the same team (team modes only).
	bool IsTeammate(const AQLPawn* Other) const;
	bool IsDummy() const { return DummyId != 0; }
	const FVector& GetDummyHome() const { return DummyHome; }
	float GetDummyYaw() const { return DummyYaw; }

	// Called by the movement component every rendered frame with the predicted eye position.
	// The camera at the eyes, or behind the player with cg_thirdPerson (bAllowThirdPerson: not while watching
	// someone else).
	void UpdateFirstPersonView(const FVector& EyeLocation, const FRotator& ViewRotation, bool bAllowThirdPerson = false);
	bool IsThirdPerson() const { return bThirdPerson; }

	// Placeholder body: size of the (possibly crouched) player box, turned with the view yaw.
	void UpdateBody(float Yaw, bool bVisible);

	// Listen server: draws a remote client's body at its interpolated position (the box stays authoritative).
	void SetBodyCenter(const FVector& WorldCenter);

	// The Quake Live player model (cg_forceEnemyModel) in place of the box, animated from the state shown
	// this frame; call after UpdateBody / SetBodyCenter.
	void UpdatePlayerModel(const QMove::PlayerMoveState& S);
	// A shot of this player: the model's torso attacks.
	void OnWeaponFired();
	// A dead spectator looks through this player's eyes: its model is hidden on that machine.
	void SetHiddenForLocalView(bool bHide) { bHiddenForLocalView = bHide; }
	// the portal gun (the server admin gave it): the railgun shoots portals and looks like a gray prototype
	bool HasPortalGun() const;
	bool WantsPixelGun(uint8 Weapon) const;
	// The death event (every machine), cg_gibStyle 2: the dead body looks like the weapon that killed it
	void OnDeathLook(uint8 Cause, const FVector& DirUE);
	// The taunt (Quake III's gesture, "taunt" / "+button3"): server; every machine plays the torso's gesture
	// animation (also while running) and the model's taunt sound. At most once per gesture (2.3 s).
	void Taunt();
	// cg_showHitboxes: the Quake III box (green), the hit cylinder (blue) and the head (red) around the player,
	// at the box shown this frame (called by UpdatePlayerModel)
	void UpdateHitboxView(const QMove::PlayerMoveState& S);
	// Where the body is drawn this frame (box center, yaw: things on it like the CTF flag); false when this
	// machine does not show it (the own body in first person, the one a spectator watches through the eyes, gibbed).
	bool GetBodyView(FVector& OutCenter, float& OutYaw) const;
	// The muzzle of the model's weapon (others' flashes and beams start there); false without the model.
	bool GetModelMuzzle(FVector& Location, FVector& Forward) const;

	// Placeholder first-person weapon (cg_drawGun): shape and color per weapon, lowered while switching.
	void UpdateViewModel(uint8 Weapon, uint8 WeaponState, double WeaponTime, bool bVisible);
	// The Quake Live hand + gun (+ barrel, + muzzle flash) of a weapon; false without the Quake files.
	bool BuildQuakeViewModel(uint8 Weapon);

	// Muzzle flash of the Quake view model: 20 ms per shot (the lightning gun's while it fires), random roll.
	void ShowMuzzleFlash(uint8 Weapon);
	// The own lightning beam: from the gun along the view, DistanceU long; follows the view every frame.
	void ShowLightningBeam(float DistanceU);
	// World position of the view model's muzzle (tag_flash); false without a visible Quake view model.
	bool GetMuzzleLocation(FVector& Out) const;
	// Every rendered frame after the view model: flash visibility and the own lightning beam.
	void UpdateWeaponEffects();

	// Powerup glow (quad blue, battle suit gold, regeneration red, haste orange, flight purple) and
	// invisibility (the body is hidden from the others). Call before UpdateBody.
	void UpdatePowerupVisuals(uint32 Powerups);

	// The loop of the weapon in hand: while firing (gauntlet motor, lightning hum) or idle (gauntlet, railgun
	// hum); 2D for the own player, in the room for the others.
	void UpdateWeaponHum(uint8 Weapon, bool bAlive, bool bFiring);

	// Places the player at a spawn point (actor location = box center).
	void SpawnAt(const FVector& BoxCenter, float Yaw);

protected:
	UPROPERTY(VisibleAnywhere, Category = "QL")
	TObjectPtr<UBoxComponent> PlayerBox;

	UPROPERTY(VisibleAnywhere, Category = "QL")
	TObjectPtr<UQLMovementComponent> Movement;

	UPROPERTY(VisibleAnywhere, Category = "QL")
	TObjectPtr<UQLCombatComponent> Combat;

	UPROPERTY(VisibleAnywhere, Category = "QL")
	TObjectPtr<UCameraComponent> Camera;

	// Placeholder body with exactly the player box size (until the user's model arrives).
	UPROPERTY(VisibleAnywhere, Category = "QL")
	TObjectPtr<UStaticMeshComponent> Body;

	UPROPERTY(VisibleAnywhere, Category = "QL")
	TObjectPtr<UStaticMeshComponent> ViewModel;

	UPROPERTY(VisibleAnywhere, Category = "QL")
	TObjectPtr<UQLPlayerModelComponent> PlayerModel;

	// the Quake Live weapon model in first person (from the player's Quake Live files)
	UPROPERTY(Transient)
	TObjectPtr<class UQLMeshComponent> QuakeViewModel;

	// its barrel (machinegun, gauntlet: spins while firing)
	UPROPERTY(Transient)
	TObjectPtr<class UQLMeshComponent> QuakeBarrel;

	// cg_drawGun 3: invisible copies of gun and barrel that only write the custom depth, so the see-through weapon
	// shows only its surface nearest to the eye (no back sides or inner parts shining through)
	UPROPERTY(Transient)
	TObjectPtr<class UQLMeshComponent> QuakeGunDepth;
	UPROPERTY(Transient)
	TObjectPtr<class UQLMeshComponent> QuakeBarrelDepth;

	// its muzzle flash (at the gun's tag_flash) and the flash light
	UPROPERTY(Transient)
	TObjectPtr<class UQLMeshComponent> QuakeFlash;

	UPROPERTY(Transient)
	TObjectPtr<class UPointLightComponent> FlashLight;

	UPROPERTY(VisibleAnywhere, Category = "QL")
	TObjectPtr<class UPointLightComponent> PowerupGlow;

	UPROPERTY(Replicated)
	int32 DummyId = 0;

	UPROPERTY(Replicated)
	uint8 DummyTeam = 0;

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

private:
	float AppliedExposure = -1000.f;
	uint8 ShownViewModelWeapon = 255;
	float AppliedBloom = -1.f;
	float AppliedSaturation = -1.f;
	float AppliedContrast = -1.f;
	// every input of the camera's post process (rebuilt when one changes)
	TArray<float> AppliedLook;
	static TArray<float> CurrentLook();
	int32 ShownGunMode = -1;     // cg_drawGun the view model was built for (3 = translucent materials)
	float ShownGunAlpha = -1.f;
	bool bQuakeViewModel = false;
	bool bQuakeFlash = false;
	bool bQuakeBarrel = false;
	FQuat BarrelRotation = FQuat::Identity;
	float BarrelSpin = 0.f;   // degrees
	float BarrelSpeed = 0.f;  // degrees per second
	double LastBarrelSeconds = 0.0;
	// running bob (cg_bob for the gun, cg_bobup / pitch / roll for the view): a cycle every 640 ms on the ground
	// (Quake III's run cycle), its strength follows the ground speed
	// cg_trueLightning below 1: the own beam's direction swings after the aim
	FVector LightningDir = FVector::ZeroVector;
	double LightningDirSeconds = 0.0;
	FVector SwayedLightningDir();
	bool bShownHDWeapons = false;
	// cg_pixelWeapons: GRIDFALL's gun in first person
	UPROPERTY(Transient)
	TObjectPtr<class UQLMeshComponent> SimGun;
	UPROPERTY(Transient)
	TObjectPtr<class UQLMeshComponent> SimSpinner;
	uint8 SimGunWeapon = 255;
	bool bSimGunPlaced = false;
	bool bShownPixel = false;
	bool bShownSmooth = false;   // r_lodBias -3 the view model was built with
	void UpdateSimGun(uint8 Weapon, uint8 WeaponState, bool bPlaced, bool bVisible);
	double BobPhase = 0.0;
	double LastBobSeconds = 0.0;
	float BobAmount = 0.f;
	FVector GunBobOffset = FVector::ZeroVector; // Quake units, gun space
	FRotator GunBobRotation = FRotator::ZeroRotator;
	TSharedPtr<const struct FQLMd3> QuakeHand; // the view model's hand (only its tag_weapon, animated)
	TSharedPtr<const FQLMd3> QuakeGun;  // the gun and its barrel, lit by the light grid
	TSharedPtr<const FQLMd3> QuakeBarrelModel;
	TArray<FQLMd3Section> QuakeGunSections;
	TArray<FQLMd3Section> QuakeBarrelSections;
	double ViewFireSeconds = -1000.0;           // platform time of the last shot (the hand's kick)
	bool bHiddenForLocalView = false;

	// the dead body as last shown: left behind as a corpse when the player is alive again (Quake III's body queue)
	bool bWasDeadModel = false;
	bool bDeadBodyShown = false;
	bool bDeadOnGround = true;
	int32 DeadHealth = 0;
	FTransform DeadModelTransform;
	FVector DeadOrigin = FVector::ZeroVector;   // Quake units
	FVector DeadVelocity = FVector::ZeroVector;
	// the dead body's look by weapon (cg_gibStyle 2), applied at the first dead frame
	bool bLookPending = false;
	uint8 LookCause = 0;
	void ApplyDeathLook();
	UPROPERTY(ReplicatedUsing = OnRep_Taunt)
	uint8 TauntSeq = 0;
	UFUNCTION()
	void OnRep_Taunt();
	double TauntStartedAt = -100.0; // this machine's world time of the last taunt (the model starts its gesture)
	double NextTauntAllowed = 0.0;  // server
	bool bShownProto = false;


	// cg_shadows: the blob under the player; cg_smokeRadius_haste / flight / dust puffs
	TWeakObjectPtr<class AQLQuakeEffect> ShadowFx;
	double NextPuffSeconds = 0.0;
	float FallSpeed = 0.f;
	bool bWasOnGround = true;
	void UpdateShadowAndPuffs(const QMove::PlayerMoveState& S);

	// cg_showHitboxes: box, cylinder, head
	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> HitboxViews[3];
	// third person: the camera is behind the player; ViewEye / ViewRot stay the eyes (where the shots go)
	bool bThirdPerson = false;
	FVector ViewEye = FVector::ZeroVector;
	FRotator ViewRot = FRotator::ZeroRotator;
	void ThirdPersonCamera(const FVector& Eye, const FRotator& View, FVector& OutLocation, FRotator& OutRotation) const;
	bool bFlashPending = false;
	FQuat FlashRotation = FQuat::Identity;
	double FlashUntil = 0.0;
	TWeakObjectPtr<class AQLQuakeEffect> LightningBeam;
	UPROPERTY(Transient)
	TObjectPtr<class UAudioComponent> WeaponHum;
	FString HumSound;
	double LightningUntil = 0.0;
	int32 LightningBeamStyle = 0; // the cg_lightningStyle the beam was made with
	float LightningDistance = 0.f;
	uint32 ShownPowerups = 0xFFFFFFFFu;
	bool bInvisible = false;
	FVector DummyHome = FVector::ZeroVector;
	float DummyYaw = 0.f;

	void ApplyCameraPostProcess();
	// r_realism (own): the bodycam lens (post process material), the depth of field's focus (follows what is under the
	// crosshair) and the body camera's movement; the gun the view model was built with
	UPROPERTY(Transient)
	TObjectPtr<class UMaterialInstanceDynamic> LensMaterial;
	float FocusDistance = 0.f;   // cm, smoothed
	double LastFocusSeconds = 0.0;
	float LandJolt = 0.f;        // Quake units the camera dips after a landing, springs back
	float LastFallSpeed = 0.f;
	bool bShownRealism = false;
	void UpdateRealismCamera(FVector& InOutEye, FRotator& InOutView, const QMove::PlayerMoveState& V);
};
