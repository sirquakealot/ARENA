#include "QLPlayerModel.h"
#include "QLPortal.h"
#include "QLSimModels.h"

#include "Engine/World.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "QLMeshComponent.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLLightGrid.h"
#include "QLQuakeAssets.h"
#include "QLQuakeFS.h"
#include "QLQuakeFx.h"
#include "QMoveTypes.h"

namespace
{
	const TCHAR* const WeaponFolders[] = {
		TEXT(""), TEXT("gauntlet"), TEXT("machinegun"), TEXT("shotgun"), TEXT("grenadel"),
		TEXT("rocketl"), TEXT("lightning"), TEXT("railgun"), TEXT("plasma"),
	};

	float Brightness()
	{
		return FMath::Pow(2.f, QLCvars::Exposure());
	}

	// game space transform in Quake units -> component space (cm)
	FTransform ToCm(FTransform T)
	{
		T.SetTranslation(T.GetTranslation() * QL::UnitScale);
		return T;
	}
}

UQLPlayerModelComponent::UQLPlayerModelComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetUsingAbsoluteLocation(true);
	SetUsingAbsoluteRotation(true);
}

UQLMeshComponent* UQLPlayerModelComponent::NewPart(const TCHAR* Name, USceneComponent* Parent)
{
	UQLMeshComponent* Part = NewObject<UQLMeshComponent>(GetOwner(), Name, RF_Transient);
	Part->SetupAttachment(Parent);
	Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	// r_realism: players throw real shadows in the sun and the lamps' light (from the next model build)
	Part->SetCastShadow(QLCvars::Realism());
	Part->SetOwnerNoSee(bHiddenForOwner);
	Part->RegisterComponent();
	return Part;
}

bool UQLPlayerModelComponent::LoadAnimations(const FString& Folder)
{
	TArray<uint8> Data;
	if (!FQLQuakeFS::Get().ReadFile(Folder + TEXT("animation.cfg"), Data))
	{
		return false;
	}
	FString Text;
	FFileHelper::BufferToString(Text, Data.GetData(), Data.Num());
	TArray<FString> Lines;
	Text.ParseIntoArrayLines(Lines);
	// "first frame, num frames, looping frames, frames per second" per animation, in the fixed order of
	// EAnim; lines starting with a word (sex, footsteps, headoffset ...) are settings
	int32 Count = 0;
	for (const FString& Line : Lines)
	{
		FString Code = Line;
		int32 Comment = INDEX_NONE;
		if (Code.FindChar(TEXT('/'), Comment))
		{
			Code = Code.Left(Comment);
		}
		TArray<FString> Words;
		Code.ParseIntoArrayWS(Words);
		if (Words.Num() >= 2 && Words[0].Equals(TEXT("footsteps"), ESearchCase::IgnoreCase))
		{
			Footsteps = Words[1].ToLower();
		}
		if (Words.Num() < 4 || !Words[0].IsNumeric() || Count >= NumAnims)
		{
			continue;
		}
		FAnimDef& Def = Anims[Count++];
		Def.First = FCString::Atoi(*Words[0]);
		Def.Num = FMath::Max(FCString::Atoi(*Words[1]), 1);
		Def.Loop = FMath::Clamp(FCString::Atoi(*Words[2]), 0, Def.Num);
		Def.Fps = FMath::Max(FCString::Atof(*Words[3]), 1.f);
	}
	if (Count < LegsIdleCr + 1)
	{
		return false;
	}
	if (Count <= LegsTurn)
	{
		Anims[LegsTurn] = Anims[LegsIdle];
	}
	// the file counts the legs frames after the torso frames; lower.md3 has the death frames, then its own
	const int32 Skip = Anims[LegsWalkCr].First - Anims[TorsoGesture].First;
	for (int32 I = LegsWalkCr; I < NumAnims; ++I)
	{
		Anims[I].First -= Skip;
	}
	return true;
}

bool UQLPlayerModelComponent::SetModel(const FString& ModelAndSkin)
{
	FString Name = ModelAndSkin.ToLower();
	FString Skin = TEXT("default");
	if (Name.Contains(TEXT("/")))
	{
		Name.Split(TEXT("/"), &Name, &Skin);
	}
	const FString Folder = FString::Printf(TEXT("models/players/%s/"), *Name);
	const TSharedPtr<const FQLMd3> NewLower = FQLMd3::Load(Folder + TEXT("lower.md3"));
	const TSharedPtr<const FQLMd3> NewUpper = FQLMd3::Load(Folder + TEXT("upper.md3"));
	const TSharedPtr<const FQLMd3> NewHead = FQLMd3::Load(Folder + TEXT("head.md3"));
	LoadedName = ModelAndSkin; // tried once, also when it fails
	bBuiltSmooth = QLCvars::SmoothModels();
	if (!NewLower.IsValid() || !NewUpper.IsValid() || !NewHead.IsValid() || !LoadAnimations(Folder))
	{
		bReady = false;
		return false;
	}
	LowerModel = NewLower;
	UpperModel = NewUpper;
	HeadModel = NewHead;
	if (!Lower)
	{
		Lower = NewPart(TEXT("QLModelLower"), this);
		Upper = NewPart(TEXT("QLModelUpper"), Lower);
		Head = NewPart(TEXT("QLModelHead"), Upper);
		WeaponMesh = NewPart(TEXT("QLModelWeapon"), Upper);
		BarrelMesh = NewPart(TEXT("QLModelBarrel"), WeaponMesh);
	}
	auto LoadSkin = [&](const TCHAR* Part)
	{
		TMap<FString, FString> Found = QLMd3::LoadSkin(FString::Printf(TEXT("%s%s_%s.skin"), *Folder, Part, *Skin));
		return Found.Num() > 0 ? Found : QLMd3::LoadSkin(FString::Printf(TEXT("%s%s_default.skin"), *Folder, Part));
	};
	for (UQLMeshComponent* Part : { Lower.Get(), Upper.Get(), Head.Get() })
	{
		Part->ClearAllMeshSections();
	}
	LowerSections.Reset();
	UpperSections.Reset();
	HeadSections.Reset();
	QLMd3::AddAnimated(Lower, *LowerModel, LoadSkin(TEXT("lower")), GetOwner(), Brightness(), LowerSections);
	QLMd3::AddAnimated(Upper, *UpperModel, LoadSkin(TEXT("upper")), GetOwner(), Brightness(), UpperSections);
	QLMd3::AddAnimated(Head, *HeadModel, LoadSkin(TEXT("head")), GetOwner(), Brightness(), HeadSections);
	// the head is not animated (only lit each frame): its shader layers lifted apart once, or the colored layer of a
	// bright skin lay exactly on the white base and the GPU drew either one (enemy heads white, cg_enemyHeadColor lost)
	QLMd3::UpdateFrame(Head, *HeadModel, HeadSections, 0, 0, 0.f, nullptr);
	ShownWeapon = 255;
	for (FLinearColor& Shown : ShownColors)
	{
		Shown = FLinearColor(-1.f, 0.f, 0.f); // new materials: colors again
	}
	OwnSections[0] = LowerSections.Num();
	OwnSections[1] = UpperSections.Num();
	OwnSections[2] = HeadSections.Num();
	ShellPowerups = 0;
	BodyTintShown = FLinearColor(-1.f, 0.f, 0.f);
	bReady = true;
	if (WantedPowerups != 0)
	{
		RebuildShells();
	}
	Legs = FPlaying{ LegsIdle, 0.0 };
	Torso = FPlaying{ TorsoStand, 0.0 };
	bWasDead = false; // another model while dead: its death animation from the start
	BodyTintShown = FLinearColor(-1.f, 0.f, 0.f);
	bReady = true;
	UE_LOG(LogQL, Display, TEXT("Player model %s/%s: %d + %d + %d sections, %d legs and %d torso frames"), *Name, *Skin,
		LowerSections.Num(), UpperSections.Num(), HeadSections.Num(), LowerModel->NumFrames, UpperModel->NumFrames);
	return true;
}

void UQLPlayerModelComponent::BuildWeapon(uint8 Weapon)
{
	WeaponMesh->ClearAllMeshSections();
	BarrelMesh->ClearAllMeshSections();
	WeaponSections.Reset();
	BarrelSections.Reset();
	BarrelModel.Reset();
	BarrelSpin = 0.f;
	BarrelSpeed = 0.f;
	WeaponModel.Reset();
	if (Weapon < 1 || Weapon > 8)
	{
		return;
	}
	// cg_pixelWeapons: GRIDFALL's gun built from cubes (its grip at tag_weapon, like a Quake weapon)
	if (bPixelBuilt && !bProtoBuilt)
	{
		const QLSimModels::FWeaponModel& Pixel = QLSimModels::Weapon(Weapon);
		UMaterialInstanceDynamic* Material = QLSimModels::WeaponMaterial(GetOwner());
		QLSimModels::AddBoxes(WeaponMesh, 0, Pixel.Body, FTransform::Identity, Material);
		QLSimModels::AddBoxes(WeaponMesh, 1, Pixel.Spinner, FTransform::Identity, Material);
		return;
	}
	const FString Folder = FString::Printf(TEXT("models/weapons2/%s/%s"), WeaponFolders[Weapon], WeaponFolders[Weapon]);
	WeaponModel = FQLMd3::Load(Folder + TEXT(".md3"));
	if (!WeaponModel.IsValid())
	{
		return;
	}
	QLMd3::AddToMesh(WeaponMesh, *WeaponModel, 0, FTransform::Identity, GetOwner(), Brightness(), FString(), 0.0, nullptr, &WeaponSections);
	if (bProtoBuilt)
	{
		AQLPortal::MakePrototype(WeaponMesh); // the portal gun: the railgun gray with yellow stripes
	}
	if (const FQLMd3Tag* BarrelTag = WeaponModel->FindTag(TEXT("tag_barrel")))
	{
		if (const TSharedPtr<const FQLMd3> Barrel = FQLMd3::Load(Folder + TEXT("_barrel.md3")))
		{
			const FTransform Place = ToCm(QLMd3::TagTransform(*BarrelTag));
			BarrelRotation = Place.GetRotation();
			BarrelMesh->SetRelativeTransform(Place);
			QLMd3::AddToMesh(BarrelMesh, *Barrel, 0, FTransform::Identity, GetOwner(), Brightness(), FString(), 0.0, nullptr, &BarrelSections);
			BarrelModel = Barrel;
		}
	}
}

void UQLPlayerModelComponent::FrameAt(const FPlaying& Playing, double Now, int32& A, int32& B, float& Lerp) const
{
	const FAnimDef& Def = Anims[Playing.Anim];
	const double T = FMath::Max(Now - Playing.Start, 0.0) * Def.Fps;
	const int32 F = FMath::FloorToInt32(T);
	Lerp = static_cast<float>(T - F);
	// past the end: looping animations repeat their last Loop frames, the others hold the last frame
	auto Wrap = [&Def](int32 I)
	{
		if (I < Def.Num)
		{
			return I;
		}
		if (Def.Loop > 0)
		{
			const int32 LoopStart = Def.Num - Def.Loop;
			return LoopStart + (I - LoopStart) % Def.Loop;
		}
		return Def.Num - 1;
	};
	A = Def.First + Wrap(F);
	B = Def.First + Wrap(F + 1);
	if (Def.Loop == 0 && F >= Def.Num - 1)
	{
		Lerp = 0.f;
	}
}

bool UQLPlayerModelComponent::Finished(const FPlaying& Part, double Now) const
{
	const FAnimDef& Def = Anims[Part.Anim];
	return Def.Loop == 0 && (Now - Part.Start) * Def.Fps >= Def.Num;
}

void UQLPlayerModelComponent::Play(FPlaying& Part, uint8 Anim, double Now, bool bRestart)
{
	if (Part.Anim != Anim || bRestart)
	{
		Part.Anim = Anim;
		Part.Start = Now;
	}
}

void UQLPlayerModelComponent::OnFire()
{
	if (bReady && GetWorld())
	{
		Play(Torso, ShownWeapon == 1 ? TorsoAttack2 : TorsoAttack, GetWorld()->GetTimeSeconds(), true);
	}
}

void UQLPlayerModelComponent::Animate(const FInput& In, const FVector& OriginUE)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(QLAnimateModel);
	if (!bReady || !GetWorld())
	{
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	const float Dt = LastAnimate > 0.0 ? static_cast<float>(FMath::Clamp(Now - LastAnimate, 0.0, 0.1)) : 0.f;
	LastAnimate = Now;
	SetWorldLocation(OriginUE);

	const bool bPixel = QLCvars::PixelWeapons();
	const bool bProto = bPrototypeRail && In.Weapon == static_cast<uint8>(QMove::Weapon::Railgun);
	if (In.Weapon != ShownWeapon || bPixelBuilt != bPixel || bProtoBuilt != bProto)
	{
		const bool bSwitch = ShownWeapon != 255 && In.Weapon != ShownWeapon;
		bPixelBuilt = bPixel;
		bProtoBuilt = bProto;
		BuildWeapon(In.Weapon);
		ShownWeapon = In.Weapon;
		if (bSwitch && !In.bDead)
		{
			Play(Torso, TorsoRaise, Now, true);
		}
	}

	const float Speed = FVector2D(In.Velocity.X, In.Velocity.Y).Size();
	float RelYaw = 0.f; // direction of movement relative to the view
	bool bBack = false;
	if (Speed > 10.f)
	{
		RelYaw = FRotator::NormalizeAxis(FMath::RadiansToDegrees(FMath::Atan2(In.Velocity.Y, In.Velocity.X)) - In.ViewYaw);
		bBack = FMath::Abs(RelYaw) > 100.f;
	}

	if (In.bDead)
	{
		if (!bWasDead)
		{
			const uint8 Death = static_cast<uint8>(BothDeath1 + 2 * FMath::RandRange(0, 2));
			Play(Legs, Death, Now, true);
			Play(Torso, Death, Now, true);
		}
	}
	else
	{
		if (bWasDead)
		{
			Play(Legs, LegsIdle, Now, true);
			Play(Torso, TorsoStand, Now, true);
		}
		// the taunt: the torso plays its gesture once (the legs go on running, jumping ...)
		if (In.TauntStart > TauntShown)
		{
			TauntShown = In.TauntStart;
			Play(Torso, TorsoGesture, Now, true);
		}
		{
		// legs: jumping and landing from the ground state, otherwise by speed and direction; in the air
		// without a jump they keep what they were doing (Quake)
		const bool bJumped = !In.bOnGround && bWasOnGround && In.Velocity.Z > 100.f;
		const bool bLanded = In.bOnGround && !bWasOnGround;
		const bool bJumping = Legs.Anim == LegsJump || Legs.Anim == LegsJumpB;
		const bool bLanding = (Legs.Anim == LegsLand || Legs.Anim == LegsLandB) && !Finished(Legs, Now);
		if (In.bSwimming)
		{
			Play(Legs, LegsSwim, Now);
		}
		else if (bJumped)
		{
			// the backflip only with cg_backflips 1
			Play(Legs, (bBack && QLCvars::Backflips()) ? LegsJumpB : LegsJump, Now, true);
		}
		else if (bLanded && bJumping)
		{
			Play(Legs, Legs.Anim == LegsJumpB ? LegsLandB : LegsLand, Now, true);
		}
		else if (In.bOnGround && !bLanding)
		{
			uint8 Want = LegsRun;
			if (Speed < 10.f)
			{
				Want = In.bDucked ? LegsIdleCr : LegsIdle;
			}
			else if (In.bDucked)
			{
				Want = LegsWalkCr;
			}
			else if (bBack)
			{
				Want = LegsBack;
			}
			else if (Speed < 200.f)
			{
				Want = LegsWalk;
			}
			Play(Legs, Want, Now);
		}

		// torso: attack and raise play out, then it stands
		const bool bBusy = (Torso.Anim == TorsoAttack || Torso.Anim == TorsoAttack2 || Torso.Anim == TorsoRaise || Torso.Anim == TorsoDrop
			|| Torso.Anim == TorsoGesture) && !Finished(Torso, Now);
		if (!bBusy)
		{
			Play(Torso, ShownWeapon == 1 ? TorsoStand2 : TorsoStand, Now);
		}

		// the legs turn toward where the player runs (at most 45 degrees off the view), and follow smoothly
		float Offset = 0.f;
		if (Speed > 10.f && In.bOnGround)
		{
			Offset = FMath::Clamp(bBack ? FRotator::NormalizeAxis(RelYaw + 180.f) : RelYaw, -45.f, 45.f);
		}
		const float Target = In.ViewYaw + Offset;
		if (!bHaveLegsYaw)
		{
			LegsYaw = Target;
			bHaveLegsYaw = true;
		}
		LegsYaw = FRotator::NormalizeAxis(LegsYaw + FRotator::NormalizeAxis(Target - LegsYaw) * FMath::Min(1.f, Dt * 8.f));
		}
	}
	bWasDead = In.bDead;
	bWasOnGround = In.bOnGround;

	// cg_playerLean: the body leans into its movement, on the ground and in the air (Quake III's CG_PlayerAngles:
	// 0.05 degrees per u/s of the horizontal speed along the legs' forward / right axes, no limit)
	{
		const FRotator Facing(0.f, LegsYaw, 0.f);
		const FVector Vel(In.Velocity.X, In.Velocity.Y, 0.0);
		const float Side = static_cast<float>(FVector::DotProduct(Vel, Facing.RotateVector(FVector::RightVector)));
		const float Ahead = static_cast<float>(FVector::DotProduct(Vel, Facing.Vector()));
		const float Scale = In.bDead ? 0.f : QLCvars::PlayerLean() * 0.05f;
		const FVector2f Want(-Ahead * Scale, Side * Scale);
		Lean += (Want - Lean) * FMath::Min(1.f, Dt * 10.f);
	}
	SetWorldRotation(FRotator(Lean.X, LegsYaw, Lean.Y));
	int32 LA = 0, LB = 0, TA = 0, TB = 0;
	float LL = 0.f, TL = 0.f;
	FrameAt(Legs, Now, LA, LB, LL);
	FrameAt(Torso, Now, TA, TB, TL);
	// lit like Quake III models (rgbGen lightingDiffuse): the map's light grid at the player
	PoseLight = FQLLightGrid::Get().Sample(OriginUE);
	PoseFrames[0] = LA;
	PoseFrames[1] = LB;
	PoseFrames[2] = TA;
	PoseFrames[3] = TB;
	PoseLerp[0] = LL;
	PoseLerp[1] = TL;
	// the vertices only for a model the camera can see (below, after the parts are placed)
	bPoseStale = true;
	const bool bInView = InView(OriginUE);

	// the upper body on the legs' tag_torso, turned toward the view (pitch shared with the head)
	const float TorsoYaw = In.bDead ? 0.f : FRotator::NormalizeAxis(In.ViewYaw - LegsYaw);
	const float Pitch = In.bDead ? 0.f : FMath::Clamp(In.ViewPitch, -89.f, 89.f);
	FTransform Tag;
	if (QLMd3::LerpTag(*LowerModel, TEXT("tag_torso"), LA, LB, LL, Tag))
	{
		// Quake III leans only the legs (cg_playerLean): the torso's angles are absolute (from the view) and set
		// relative to the leaning legs, so the lean cancels out - the upper body and the head stay upright on the
		// legs' tag_torso (and so over the head hitbox)
		const FTransform TorsoRel = ToCm(FTransform(FRotator(Pitch * 0.5f, TorsoYaw, 0.f)) * Tag);
		FTransform World = TorsoRel * FTransform(FRotator(0.f, LegsYaw, 0.f), GetComponentLocation(), GetComponentScale());
		World.SetLocation((TorsoRel * GetComponentTransform()).GetLocation());
		Upper->SetWorldTransform(World);
	}
	if (QLMd3::LerpTag(*UpperModel, TEXT("tag_head"), TA, TB, TL, Tag))
	{
		Head->SetRelativeTransform(ToCm(FTransform(FRotator(Pitch * 0.5f, 0.f, 0.f)) * Tag));
	}
	if (QLMd3::LerpTag(*UpperModel, TEXT("tag_weapon"), TA, TB, TL, Tag))
	{
		WeaponMesh->SetRelativeTransform(ToCm(Tag));
	}
	if (bInView)
	{
		UpdateVertices();
	}
	// the barrel spins at 0.9 degrees per ms while firing and coasts to a stop within 1 s (Quake III)
	BarrelSpeed = (In.bFiring && !In.bDead) ? 900.f : FMath::Max(BarrelSpeed - 900.f * Dt, 0.f);
	if (BarrelSpeed > 0.f)
	{
		BarrelSpin = FMath::Fmod(BarrelSpin + BarrelSpeed * Dt, 360.f);
		BarrelMesh->SetRelativeRotation(BarrelRotation * FQuat(FVector::XAxisVector, FMath::DegreesToRadians(BarrelSpin)));
	}
}

void UQLPlayerModelComponent::UpdateVertices()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(QLModelVertices);
	bPoseStale = false;
	QLMd3::UpdateFrame(Lower, *LowerModel, LowerSections, PoseFrames[0], PoseFrames[1], PoseLerp[0], &PoseLight);
	QLMd3::UpdateFrame(Upper, *UpperModel, UpperSections, PoseFrames[2], PoseFrames[3], PoseLerp[1], &PoseLight);
	QLMd3::ApplyLight(Head, *HeadModel, HeadSections, PoseLight);
	if (WeaponModel.IsValid())
	{
		QLMd3::ApplyLight(WeaponMesh, *WeaponModel, WeaponSections, PoseLight);
	}
	if (BarrelModel.IsValid())
	{
		QLMd3::ApplyLight(BarrelMesh, *BarrelModel, BarrelSections, PoseLight);
	}
}

void UQLPlayerModelComponent::FlushPose()
{
	if (bReady && bPoseStale)
	{
		UpdateVertices();
	}
}

bool UQLPlayerModelComponent::InView(const FVector& Center) const
{
	// the model with its weapon within 64 u of its origin (feet -24, head ~+40, gun reaching forward)
	return QLQuakeFx::MaybeInView(GetWorld(), Center + FVector(0.0, 0.0, 8.0 * QL::UnitScale), 64.0 * QL::UnitScale);
}

bool UQLPlayerModelComponent::GetMuzzle(FVector& Location, FVector& Forward) const
{
	if (!bReady || !WeaponModel.IsValid() || !WeaponMesh)
	{
		return false;
	}
	const FQLMd3Tag* Flash = WeaponModel->FindTag(TEXT("tag_flash"));
	if (!Flash)
	{
		return false;
	}
	const FTransform World = ToCm(QLMd3::TagTransform(*Flash)) * WeaponMesh->GetComponentTransform();
	Location = World.GetLocation();
	Forward = World.GetRotation().GetForwardVector();
	return true;
}

void UQLPlayerModelComponent::SetPowerups(uint32 Powerups)
{
	WantedPowerups = Powerups & (QMove::Powerup::Quad | QMove::Powerup::BattleSuit | QMove::Powerup::Regeneration | QMove::Powerup::Invisibility);
	if (bReady && WantedPowerups != ShellPowerups)
	{
		RebuildShells();
	}
}

void UQLPlayerModelComponent::RebuildShells()
{
	ShellPowerups = WantedPowerups;
	UQLMeshComponent* Parts[3] = { Lower, Upper, Head };
	TArray<FQLMd3Section>* PartSections[3] = { &LowerSections, &UpperSections, &HeadSections };
	const TSharedPtr<const FQLMd3> Models[3] = { LowerModel, UpperModel, HeadModel };
	// the old shells away, the model visible again
	for (int32 P = 0; P < 3; ++P)
	{
		TArray<FQLMd3Section>& Sections = *PartSections[P];
		for (int32 I = OwnSections[P]; I < Sections.Num(); ++I)
		{
			Parts[P]->ClearMeshSection(Sections[I].Section);
		}
		Sections.SetNum(OwnSections[P]);
		for (const FQLMd3Section& Ref : Sections)
		{
			Parts[P]->SetMeshSectionVisible(Ref.Section, true);
		}
	}
	const bool bInvisible = (ShellPowerups & QMove::Powerup::Invisibility) != 0;
	for (UQLMeshComponent* Part : { WeaponMesh.Get(), BarrelMesh.Get() })
	{
		if (Part)
		{
			Part->SetVisibility(!bInvisible);
		}
	}
	struct FShell { uint32 Bit; const TCHAR* Shader; float Lift; };
	static const FShell Shells[] = {
		{ QMove::Powerup::Invisibility, TEXT("powerups/invisibility"), 0.4f },
		{ QMove::Powerup::BattleSuit, TEXT("powerups/battleSuit"), 1.f },
		{ QMove::Powerup::Quad, TEXT("powerups/quad"), 3.f },
		{ QMove::Powerup::Regeneration, TEXT("powerups/regen"), 3.f },
	};
	for (const FShell& Shell : Shells)
	{
		if (!(ShellPowerups & Shell.Bit) || (bInvisible && Shell.Bit != QMove::Powerup::Invisibility)
			|| !FQLQuakeAssets::Get().FindShader(Shell.Shader).bFromScript)
		{
			continue;
		}
		for (int32 P = 0; P < 3; ++P)
		{
			if (!Parts[P] || !Models[P].IsValid())
			{
				continue;
			}
			// every surface of the part drawn once more with the shell's shader
			TMap<FString, FString> Skin;
			for (const FQLMd3Surface& Surface : Models[P]->Surfaces)
			{
				Skin.Add(Surface.Name.ToLower(), Shell.Shader);
			}
			TArray<FQLMd3Section> Added;
			QLMd3::AddAnimated(Parts[P], *Models[P], Skin, GetOwner(), Brightness(), Added);
			for (FQLMd3Section& Ref : Added)
			{
				Ref.Lift += Shell.Lift;
				Ref.bLit = false;
				Parts[P]->SetMeshSectionVisible(Ref.Section, true);
			}
			if (P == 2)
			{
				QLMd3::UpdateFrame(Parts[P], *Models[P], Added, 0, 0, 0.f, nullptr); // the head is not animated: lift it once
			}
			PartSections[P]->Append(Added);
		}
	}
	// invisible: only the shimmer
	if (bInvisible)
	{
		for (int32 P = 0; P < 3; ++P)
		{
			for (int32 I = 0; I < OwnSections[P]; ++I)
			{
				Parts[P]->SetMeshSectionVisible((*PartSections[P])[I].Section, false);
			}
		}
	}
	SetHiddenForOwner(bHiddenForOwner); // new sections keep the owner rule
}

void UQLPlayerModelComponent::SetPartColors(const FLinearColor& LowerColor, const FLinearColor& UpperColor, const FLinearColor& HeadColor)
{
	if (!bReady || (ShownColors[0] == LowerColor && ShownColors[1] == UpperColor && ShownColors[2] == HeadColor))
	{
		return;
	}
	ShownColors[0] = LowerColor;
	ShownColors[1] = UpperColor;
	ShownColors[2] = HeadColor;
	ApplyTints();
}

void UQLPlayerModelComponent::SetBodyTint(const FLinearColor& Tint)
{
	if (BodyTint == Tint)
	{
		return;
	}
	BodyTint = Tint;
	ApplyTints();
}

void UQLPlayerModelComponent::ApplyTints()
{
	if (!bReady)
	{
		return;
	}
	// bright skins: the entity layers in the part's color; everything times the body tint (dead bodies by weapon)
	const bool bTinted = BodyTint != FLinearColor::White;
	auto Apply = [this, bTinted](UQLMeshComponent* Part, const TArray<FQLMd3Section>& Sections, int32 Own, const FLinearColor& PartColor)
	{
		for (int32 I = 0; I < Sections.Num() && I < Own; ++I)
		{
			const FQLMd3Section& Ref = Sections[I];
			if (!Part || (!Ref.bEntityColor && !bTinted && BodyTintShown == FLinearColor::White))
			{
				continue;
			}
			if (UMaterialInstanceDynamic* Material = Cast<UMaterialInstanceDynamic>(Part->GetMaterial(Ref.Section)))
			{
				FLinearColor Use = FLinearColor::White;
				if (Ref.bEntityColor)
				{
					const FLinearColor& Entity = Ref.bHeadTexture ? ShownColors[2] : PartColor;
					Use = Entity.R < 0.f ? FLinearColor::White : Entity;
				}
				Material->SetVectorParameterValue(TEXT("Tint"), FLinearColor(Use.R * BodyTint.R, Use.G * BodyTint.G, Use.B * BodyTint.B, 1.f));
			}
		}
	};
	Apply(Lower, LowerSections, OwnSections[0], ShownColors[0]);
	Apply(Upper, UpperSections, OwnSections[1], ShownColors[1]);
	Apply(Head, HeadSections, OwnSections[2], ShownColors[2]);
	BodyTintShown = BodyTint;
}

void UQLPlayerModelComponent::SetHeadless(bool bInHeadless)
{
	bHeadless = bInHeadless;
	if (Head)
	{
		Head->SetVisibility(IsVisible() && !bHeadless);
	}
}

FString UQLPlayerModelComponent::DebugColors() const
{
	FString Out = LoadedName + FString::Printf(TEXT(" wanted head %s body tint %s"), *ShownColors[2].ToString(), *BodyTint.ToString());
	const TCHAR* Names[3] = { TEXT("lower"), TEXT("upper"), TEXT("head") };
	UQLMeshComponent* Meshes[3] = { Lower.Get(), Upper.Get(), Head.Get() };
	const TArray<FQLMd3Section>* Lists[3] = { &LowerSections, &UpperSections, &HeadSections };
	for (int32 P = 0; P < 3; ++P)
	{
		for (const FQLMd3Section& Ref : *Lists[P])
		{
			const UMaterialInstanceDynamic* Material = Meshes[P] ? Cast<UMaterialInstanceDynamic>(Meshes[P]->GetMaterial(Ref.Section)) : nullptr;
			FLinearColor Tint = FLinearColor::Transparent;
			if (Material)
			{
				Material->GetVectorParameterValue(TEXT("Tint"), Tint);
			}
			Out += FString::Printf(TEXT(" | %s s%d ent%d headtex%d tint %.2f %.2f %.2f"), Names[P], Ref.Section, Ref.bEntityColor ? 1 : 0, Ref.bHeadTexture ? 1 : 0,
				Tint.R, Tint.G, Tint.B);
		}
	}
	return Out;
}

void UQLPlayerModelComponent::SetHiddenForOwner(bool bHidden)
{
	bHiddenForOwner = bHidden;
	for (UQLMeshComponent* Part : { Lower.Get(), Upper.Get(), Head.Get(), WeaponMesh.Get(), BarrelMesh.Get() })
	{
		if (Part)
		{
			Part->SetOwnerNoSee(bHidden && !(Part == Lower.Get() && bOwnLegs));
		}
	}
}

void UQLPlayerModelComponent::SetOwnLegs(bool bShow)
{
	// cg_drawOwnLegs: in first person the own legs are seen when looking down (torso, head and gun stay hidden);
	// a little behind the eye, so the view does not look into the hips
	if (bShow == bOwnLegs || !Lower)
	{
		return;
	}
	bOwnLegs = bShow;
	Lower->SetOwnerNoSee(bHiddenForOwner && !bShow);
	Lower->SetRelativeLocation(bShow ? FVector(-12.0 * QL::UnitScale, 0.0, 0.0) : FVector::ZeroVector);
}

void UQLPlayerModelComponent::SetModelVisible(bool bShow)
{
	if (IsVisible() != bShow)
	{
		SetVisibility(bShow, true);
		if (Head && bHeadless)
		{
			Head->SetVisibility(false);
		}
	}
}

bool UQLPlayerModelComponent::CopyBodyTo(USceneComponent* Parent, const FTransform& ModelTransform, TArray<UQLMeshComponent*>& OutParts) const
{
	if (!bReady || !Parent || !Parent->GetOwner())
	{
		return false;
	}
	const FTransform Now = GetComponentTransform();
	TArray<TPair<UQLMeshComponent*, int32>> Sources;
	Sources.Add(TPair<UQLMeshComponent*, int32>(Lower.Get(), OwnSections[0]));
	Sources.Add(TPair<UQLMeshComponent*, int32>(Upper.Get(), OwnSections[1]));
	if (!bHeadless)
	{
		Sources.Add(TPair<UQLMeshComponent*, int32>(Head.Get(), OwnSections[2]));
	}
	for (const TPair<UQLMeshComponent*, int32>& Source : Sources)
	{
		UQLMeshComponent* From = Source.Key;
		if (!From)
		{
			continue;
		}
		const int32 Count = Source.Value >= 0 ? FMath::Min(Source.Value, From->GetNumSections()) : From->GetNumSections();
		if (Count <= 0)
		{
			continue;
		}
		UQLMeshComponent* Part = NewObject<UQLMeshComponent>(Parent->GetOwner(), NAME_None, RF_Transient);
		Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Part->SetCastShadow(false);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			FProcMeshSection* Section = From->GetProcMeshSection(Index);
			if (!Section)
			{
				continue;
			}
			Part->SetProcMeshSection(Index, *Section);
			UMaterialInterface* Material = From->GetMaterial(Index);
			if (UMaterialInstanceDynamic* Dynamic = Cast<UMaterialInstanceDynamic>(Material); Dynamic && Dynamic->Parent)
			{
				// every value one by one (CopyParameterOverrides left the bright skins' Tint white)
				UMaterialInstanceDynamic* Own = UMaterialInstanceDynamic::Create(Dynamic->Parent, Part);
				for (const FScalarParameterValue& Value : Dynamic->ScalarParameterValues)
				{
					Own->SetScalarParameterValueByInfo(Value.ParameterInfo, Value.ParameterValue);
				}
				for (const FVectorParameterValue& Value : Dynamic->VectorParameterValues)
				{
					Own->SetVectorParameterValueByInfo(Value.ParameterInfo, Value.ParameterValue);
				}
				for (const FTextureParameterValue& Value : Dynamic->TextureParameterValues)
				{
					Own->SetTextureParameterValueByInfo(Value.ParameterInfo, Value.ParameterValue);
				}
				Material = Own;
			}
			Part->SetMaterial(Index, Material);
		}
		Part->SetupAttachment(Parent);
		Part->RegisterComponent();
		Part->SetWorldTransform(From->GetComponentTransform().GetRelativeTransform(Now) * ModelTransform);
		OutParts.Add(Part);
	}
	return OutParts.Num() > 0;
}
