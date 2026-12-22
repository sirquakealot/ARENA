#include "QLVolumes.h"

#include "Engine/World.h"
#include "QLCore.h"
#include "QLItems.h"
#include "QMoveTypes.h"

namespace
{
	void MakeQueryInvisible(UBoxComponent* Box, const FColor& Color)
	{
		Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Box->SetGenerateOverlapEvents(false);
		Box->SetCanEverAffectNavigation(false);
		Box->SetHiddenInGame(true);
		Box->ShapeColor = Color;
	}

	UQLWorldSubsystem* GetVolumeSubsystem(const UActorComponent* Component)
	{
		const UWorld* World = Component->GetWorld();
		return World ? World->GetSubsystem<UQLWorldSubsystem>() : nullptr;
	}
}

// -------------------------------------------------------------------------------------------------

UQLContentsComponent::UQLContentsComponent()
{
	MakeQueryInvisible(this, FColor(40, 120, 255));
}

uint32 UQLContentsComponent::GetContentsFlags() const
{
	switch (ContentsType)
	{
	case EQLContentsType::Water: return QMove::Contents::Water;
	case EQLContentsType::Lava: return QMove::Contents::Lava;
	case EQLContentsType::Slime: return QMove::Contents::Slime;
	case EQLContentsType::Void: return QMove::Contents::Void;
	default: return 0;
	}
}

bool UQLContentsComponent::ContainsPoint(const FVector& WorldPoint) const
{
	const FVector Local = GetComponentTransform().InverseTransformPosition(WorldPoint);
	const FVector Extent = GetUnscaledBoxExtent();
	return FMath::Abs(Local.X) <= Extent.X && FMath::Abs(Local.Y) <= Extent.Y && FMath::Abs(Local.Z) <= Extent.Z;
}

void UQLContentsComponent::OnRegister()
{
	Super::OnRegister();
	if (UQLWorldSubsystem* Subsystem = GetVolumeSubsystem(this))
	{
		Subsystem->RegisterContents(this);
	}
}

void UQLContentsComponent::OnUnregister()
{
	if (UQLWorldSubsystem* Subsystem = GetVolumeSubsystem(this))
	{
		Subsystem->UnregisterContents(this);
	}
	Super::OnUnregister();
}

// -------------------------------------------------------------------------------------------------

UQLTriggerComponent::UQLTriggerComponent()
{
	MakeQueryInvisible(this, FColor(255, 200, 0));
}

FBox UQLTriggerComponent::GetTouchBox() const
{
	return Bounds.GetBox();
}

void UQLTriggerComponent::OnRegister()
{
	Super::OnRegister();
	if (UQLWorldSubsystem* Subsystem = GetVolumeSubsystem(this))
	{
		Subsystem->RegisterTrigger(this);
	}
}

void UQLTriggerComponent::OnUnregister()
{
	if (UQLWorldSubsystem* Subsystem = GetVolumeSubsystem(this))
	{
		Subsystem->UnregisterTrigger(this);
	}
	Super::OnUnregister();
}

// -------------------------------------------------------------------------------------------------

UQLPlayerClipComponent::UQLPlayerClipComponent()
{
	SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	SetCollisionObjectType(ECC_WorldStatic);
	SetCollisionResponseToAllChannels(ECR_Ignore);
	SetCollisionResponseToChannel(QL::PlayerMoveChannel, ECR_Block);
	SetGenerateOverlapEvents(false);
	SetHiddenInGame(true);
	ShapeColor = FColor(255, 0, 255);
}

// -------------------------------------------------------------------------------------------------

void UQLWorldSubsystem::RegisterContents(UQLContentsComponent* Component)
{
	ContentsVolumes.AddUnique(Component);
}

void UQLWorldSubsystem::UnregisterContents(UQLContentsComponent* Component)
{
	ContentsVolumes.Remove(Component);
}

void UQLWorldSubsystem::RegisterTrigger(UQLTriggerComponent* Component)
{
	Triggers.AddUnique(Component);
}

void UQLWorldSubsystem::UnregisterTrigger(UQLTriggerComponent* Component)
{
	Triggers.Remove(Component);
}

void UQLWorldSubsystem::RegisterItem(AQLItem* Item)
{
	Items.AddUnique(Item);
}

void UQLWorldSubsystem::UnregisterItem(AQLItem* Item)
{
	Items.Remove(Item);
}

uint32 UQLWorldSubsystem::ContentsAt(const FVector& WorldPoint) const
{
	uint32 Result = 0;
	for (const TWeakObjectPtr<UQLContentsComponent>& Weak : ContentsVolumes)
	{
		const UQLContentsComponent* Volume = Weak.Get();
		if (Volume && Volume->ContainsPoint(WorldPoint))
		{
			Result |= Volume->GetContentsFlags();
		}
	}
	return Result;
}

void UQLWorldSubsystem::FindTouchedTriggers(const FBox& WorldBox, TArray<UQLTriggerComponent*>& OutTriggers) const
{
	OutTriggers.Reset();
	for (const TWeakObjectPtr<UQLTriggerComponent>& Weak : Triggers)
	{
		UQLTriggerComponent* Trigger = Weak.Get();
		if (Trigger && Trigger->GetTouchBox().Intersect(WorldBox))
		{
			OutTriggers.Add(Trigger);
		}
	}
}
