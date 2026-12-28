#include "Components/FieldRepairComponent.h"

#include "InventoryUtilities.h"
#include "Components/EquipmentComponent.h"
#include "Components/InventoryComponent.h"
#include "Interfaces/EquipmentInterface.h"
#include "Interfaces/FieldRepairInterface.h"
#include "Interfaces/InventoryPlayerInterface.h"
#include "Items/InventoryItemEquipable.h"
#include "Items/Interfaces/InventoryItemFieldRepairInterface.h"
#include "Net/UnrealNetwork.h"
#include "TimerManager.h"

UFieldRepairComponent::UFieldRepairComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetIsReplicatedByDefault(true);
}

//----------------------------------------------------------------------------------------------------------------------

void UFieldRepairComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME_CONDITION(UFieldRepairComponent, ActiveFieldRepair, COND_OwnerOnly);
}

//----------------------------------------------------------------------------------------------------------------------

void UFieldRepairComponent::OnRep_ActiveFieldRepair()
{
	const FActiveFieldRepair& Repair = ActiveFieldRepair;
	if (Repair.bIsActive)
	{
		OnFieldRepairStarted.Broadcast(Repair.RepairKitItemID, Repair.RepairKitBagSlot, Repair.RepairKitTopLeft,
			Repair.TargetEquipmentSlot, Repair.TargetBagSlot);
		return;
	}

	bAwaitingResult = false;
	if (Repair.bCompletedSuccessfully)
	{
		OnFieldRepairCompleted.Broadcast(Repair.ResultActualRepairAmount, Repair.ResultNewTargetDurability,
			Repair.ResultNewKitDurability);
		return;
	}

	switch (Repair.FailureReason)
	{
	case EFieldRepairFailureReason::SkillCheckFailed:
		OnFieldRepairFailed.Broadcast(FText::FromString(TEXT("The repair attempt failed.")));
		break;
	case EFieldRepairFailureReason::Interrupted:
		OnFieldRepairCancelled.Broadcast(FText::FromString(TEXT("Repair interrupted.")));
		break;
	case EFieldRepairFailureReason::ManuallyCancelled:
		OnFieldRepairCancelled.Broadcast(FText::FromString(TEXT("Repair cancelled.")));
		break;
	case EFieldRepairFailureReason::ValidationFailed:
		OnFieldRepairFailed.Broadcast(FText::FromString(TEXT("Check the kit and item, then try again.")));
		break;
	default:
		break;
	}
}

//----------------------------------------------------------------------------------------------------------------------

bool UFieldRepairComponent::ValidateRepairKit(int32 RepairKitItemID, EBagSlot RepairKitBagSlot, int32 RepairKitTopLeft,
                                              UInventoryComponent* InventoryComp,
                                              const UInventoryItemBase*& OutRepairKitItem,
                                              const IInventoryItemFieldRepairInterface*& OutRepairInterface,
                                              float& OutRepairKitDurability) const
{
	if (!InventoryComp || RepairKitItemID <= 0 || RepairKitTopLeft < 0 || RepairKitTopLeft > 4095 ||
		RepairKitBagSlot <= EBagSlot::Unknown || RepairKitBagSlot >= EBagSlot::LastValidBag)
		return false;

	// Validate repair kit bag is valid
	if (!InventoryComp->IsBagValid(RepairKitBagSlot))
		return false;

	// Validate repair kit exists in inventory
	int32 FoundItemID = InventoryComp->GetItemAtIndex(RepairKitBagSlot, RepairKitTopLeft);
	if (FoundItemID != RepairKitItemID)
		return false;

	// Get repair kit item instance
	OutRepairKitItem = UInventoryUtilities::GetItemFromID(RepairKitItemID, GetWorld());
	if (!OutRepairKitItem)
		return false;

	// Cast to field repair interface
	OutRepairInterface = Cast<IInventoryItemFieldRepairInterface>(OutRepairKitItem);
	if (!OutRepairInterface)
		return false;

	// Get repair kit durability (charges)
	OutRepairKitDurability = 0.0f;
	const TArray<FMinimalItemStorage>& BagContents = InventoryComp->GetBagConst(RepairKitBagSlot);
	for (const FMinimalItemStorage& ItemStorage : BagContents)
	{
		if (ItemStorage.TopLeftID == RepairKitTopLeft && ItemStorage.ItemID == RepairKitItemID)
		{
			OutRepairKitDurability = ItemStorage.Durability;
			break;
		}
	}

	if (!FMath::IsFinite(OutRepairKitDurability) || OutRepairKitDurability <= 0.f ||
		OutRepairInterface->GetChargeConsumptionAmount() <= 0 || !FMath::IsFinite(OutRepairInterface->GetRepairDuration()))
		return false;

	return true;
}

//----------------------------------------------------------------------------------------------------------------------

bool UFieldRepairComponent::ValidateTargetItem(EEquipmentSlot TargetEquipmentSlot, EBagSlot TargetBagSlot,
                                               int32 TargetTopLeft, int32 TargetItemID,
                                               UInventoryComponent* InventoryComp,
                                               UEquipmentComponent* EquipmentComp,
                                               const UInventoryItemEquipable*& OutTargetItem,
                                               float& OutCurrentDurability) const
{
	if (!InventoryComp || !EquipmentComp || TargetItemID <= 0)
		return false;

	OutTargetItem = nullptr;
	OutCurrentDurability = 0.0f;

	if (TargetEquipmentSlot != EEquipmentSlot::Unknown)
	{
		// Repairing equipped item
		if (TargetEquipmentSlot >= EEquipmentSlot::Last || TargetBagSlot != EBagSlot::Unknown || TargetTopLeft != INDEX_NONE)
			return false;

		OutTargetItem = EquipmentComp->GetItemAtSlot(TargetEquipmentSlot);
		if (!OutTargetItem || OutTargetItem->ItemID != TargetItemID)
			return false;

		// Get equipment durability
		if (!EquipmentComp->GetEquipmentDurability(TargetEquipmentSlot, OutCurrentDurability))
			return false;
	}
	else if (TargetBagSlot > EBagSlot::Unknown && TargetBagSlot < EBagSlot::LastValidBag &&
		TargetTopLeft >= 0 && TargetTopLeft <= 4095)
	{
		// Repairing inventory item
		if (!InventoryComp->IsBagValid(TargetBagSlot))
			return false;

		// Validate target item exists in inventory
		int32 FoundTargetItemID = InventoryComp->GetItemAtIndex(TargetBagSlot, TargetTopLeft);
		if (FoundTargetItemID != TargetItemID)
			return false;

		// Get target item instance
		const UInventoryItemBase* TargetItemBase = UInventoryUtilities::GetItemFromID(TargetItemID, GetWorld());
		if (!TargetItemBase)
			return false;

		OutTargetItem = Cast<UInventoryItemEquipable>(TargetItemBase);
		if (!OutTargetItem)
			return false;

		// Get durability from inventory
		const TArray<FMinimalItemStorage>& TargetBagContents = InventoryComp->GetBagConst(TargetBagSlot);
		bool bFoundDurability = false;
		for (const FMinimalItemStorage& ItemStorage : TargetBagContents)
		{
			if (ItemStorage.TopLeftID == TargetTopLeft && ItemStorage.ItemID == TargetItemID)
			{
				OutCurrentDurability = ItemStorage.Durability;
				bFoundDurability = true;
				break;
			}
		}

		if (!bFoundDurability)
			return false;
	}
	else
	{
		return false;
	}

	return true;
}

//----------------------------------------------------------------------------------------------------------------------

bool UFieldRepairComponent::CheckIncomingRepairValidity(int32 RepairKitItemID, EBagSlot RepairKitBagSlot,
                                                        int32 RepairKitTopLeft, EEquipmentSlot TargetEquipmentSlot,
                                                        EBagSlot TargetBagSlot, int32 TargetTopLeft,
                                                        int32 TargetItemID)
{
	IInventoryPlayerInterface* IIPI = Cast<IInventoryPlayerInterface>(GetOwner());
	const auto* Repairer = Cast<IFieldRepairInterface>(GetOwner());
	if (!IIPI || !IIPI->GetEquipmentForInventory() || !Repairer || Repairer->IsForbiddenActionActiveWhileRepairing())
		return false;

	UInventoryComponent* InventoryComp = IIPI->GetInventoryComponent();
	UEquipmentComponent* EquipmentComp = IIPI->GetEquipmentForInventory()->GetEquipmentComponent();

	if (!InventoryComp || !EquipmentComp)
		return false;

	// Validate repair kit using shared helper
	const UInventoryItemBase* RepairKitItem = nullptr;
	const IInventoryItemFieldRepairInterface* RepairInterface = nullptr;
	float RepairKitDurability = 0.0f;

	if (!ValidateRepairKit(RepairKitItemID, RepairKitBagSlot, RepairKitTopLeft, InventoryComp,
	                       RepairKitItem, RepairInterface, RepairKitDurability))
		return false;

	// Validate target item using shared helper
	const UInventoryItemEquipable* TargetItem = nullptr;
	float CurrentDurability = 0.0f;

	if (!ValidateTargetItem(TargetEquipmentSlot, TargetBagSlot, TargetTopLeft, TargetItemID,
	                        InventoryComp, EquipmentComp, TargetItem, CurrentDurability))
		return false;

	// Additional validation: Check if repair kit can repair this specific item type
	FText ValidationReason;
	if (!Repairer->MeetsFieldRepairSkill(RepairInterface) ||
		!RepairInterface->CanRepairItem(TargetItem, CurrentDurability, TargetItem->GetTotalDurability(),
	                                    RepairKitDurability, ValidationReason))
	{
		return false;
	}

	return true;
}

//----------------------------------------------------------------------------------------------------------------------

bool UFieldRepairComponent::BeginFieldRepair(int32 RepairKitItemID, EBagSlot RepairKitBagSlot, int32 RepairKitTopLeft,
                                             EEquipmentSlot TargetEquipmentSlot, EBagSlot TargetBagSlot,
                                             int32 TargetTopLeft, int32 TargetItemID)
{
	if (GetOwnerRole() != ROLE_Authority || IsRepairActive() || !GetWorld())
		return false;

	const uint32 Attempt = ActiveFieldRepair.Attempt + 1;
	ActiveFieldRepair = FActiveFieldRepair();
	ActiveFieldRepair.Attempt = Attempt;
	if (!CheckIncomingRepairValidity(RepairKitItemID, RepairKitBagSlot, RepairKitTopLeft,
		TargetEquipmentSlot, TargetBagSlot, TargetTopLeft, TargetItemID))
	{
		FinishRepair(EFieldRepairFailureReason::ValidationFailed);
		return false;
	}

	auto* Player = CastChecked<IInventoryPlayerInterface>(GetOwner());
	UInventoryComponent* Inventory = Player->GetInventoryComponent();
	UEquipmentComponent* Equipment = Player->GetEquipmentForInventory()->GetEquipmentComponent();
	ReservedInventory = Inventory;
	ReservedEquipment = Equipment;
	KitClaim = FGuid::NewGuid();
	TargetClaim = FGuid::NewGuid();
	if (!Inventory->ReserveItemUse(KitClaim, RepairKitBagSlot, RepairKitTopLeft, RepairKitItemID))
	{
		FinishRepair(EFieldRepairFailureReason::ValidationFailed);
		return false;
	}

	const bool bReserved = TargetEquipmentSlot != EEquipmentSlot::Unknown ?
		Equipment->ReserveItemUse(TargetClaim, TargetEquipmentSlot) :
		Inventory->ReserveItemUse(TargetClaim, TargetBagSlot, TargetTopLeft, TargetItemID);
	if (!bReserved)
	{
		FinishRepair(EFieldRepairFailureReason::ValidationFailed);
		return false;
	}

	const UInventoryItemBase* RepairKitItem = UInventoryUtilities::GetItemFromID(RepairKitItemID, GetWorld());
	const IInventoryItemFieldRepairInterface* RepairInterface = Cast<IInventoryItemFieldRepairInterface>(RepairKitItem);

	// All validations passed - store active repair state
	ActiveFieldRepair.RepairKitItemID = RepairKitItemID;
	ActiveFieldRepair.RepairKitBagSlot = RepairKitBagSlot;
	ActiveFieldRepair.RepairKitTopLeft = RepairKitTopLeft;
	ActiveFieldRepair.TargetEquipmentSlot = TargetEquipmentSlot;
	ActiveFieldRepair.TargetBagSlot = TargetBagSlot;
	ActiveFieldRepair.TargetTopLeft = TargetTopLeft;
	ActiveFieldRepair.TargetItemID = TargetItemID;
	ActiveFieldRepair.StartTime = GetWorld()->GetTimeSeconds();
	ActiveFieldRepair.RepairDuration = RepairInterface->GetRepairDuration();
	ActiveFieldRepair.bIsActive = true;

	FTimerManager& Timers = GetWorld()->GetTimerManager();
	if (ActiveFieldRepair.RepairDuration > 0.f)
	{
		Timers.SetTimer(CompletionTimer, this, &UFieldRepairComponent::ServerAutoCompleteFieldRepair,
			ActiveFieldRepair.RepairDuration, false);
		Timers.SetTimer(InterruptTimer, this, &UFieldRepairComponent::ServerCheckFieldRepairInterrupts,
			FMath::Max(.1f, InterruptCheckInterval), true);
	}

	OnRep_ActiveFieldRepair();
	if (ActiveFieldRepair.RepairDuration <= 0.f)
		ServerAutoCompleteFieldRepair();

	return true;
}

//----------------------------------------------------------------------------------------------------------------------

void UFieldRepairComponent::ReleaseReservations()
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(CompletionTimer);
		World->GetTimerManager().ClearTimer(InterruptTimer);
	}

	if (UInventoryComponent* Inventory = ReservedInventory.Get())
	{
		Inventory->ReleaseItemUse(KitClaim);
		Inventory->ReleaseItemUse(TargetClaim);
	}
	if (UEquipmentComponent* Equipment = ReservedEquipment.Get())
		Equipment->ReleaseItemUse(TargetClaim);

	ReservedInventory.Reset();
	ReservedEquipment.Reset();
	KitClaim.Invalidate();
	TargetClaim.Invalidate();
}

//----------------------------------------------------------------------------------------------------------------------

void UFieldRepairComponent::FinishRepair(EFieldRepairFailureReason Reason)
{
	ActiveFieldRepair.bIsActive = false;
	ActiveFieldRepair.bCompletedSuccessfully = Reason == EFieldRepairFailureReason::None;
	ActiveFieldRepair.FailureReason = Reason;
	ReleaseReservations();
	OnRep_ActiveFieldRepair();
}

//----------------------------------------------------------------------------------------------------------------------

void UFieldRepairComponent::CancelFieldRepair()
{
	if (GetOwnerRole() == ROLE_Authority && IsRepairActive())
		FinishRepair(EFieldRepairFailureReason::ManuallyCancelled);
}

//----------------------------------------------------------------------------------------------------------------------

void UFieldRepairComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	ReleaseReservations();
	Super::EndPlay(EndPlayReason);
}

//----------------------------------------------------------------------------------------------------------------------

void UFieldRepairComponent::ServerCheckFieldRepairInterrupts()
{
	if (GetOwnerRole() != ROLE_Authority || !IsRepairActive())
		return;

	const auto* Player = Cast<IFieldRepairInterface>(GetOwner());
	if (!Player || Player->IsForbiddenActionActiveWhileRepairing())
		FinishRepair(EFieldRepairFailureReason::Interrupted);
}

//----------------------------------------------------------------------------------------------------------------------

void UFieldRepairComponent::ServerAutoCompleteFieldRepair()
{
	ServerCheckFieldRepairInterrupts();
	if (GetOwnerRole() == ROLE_Authority && IsRepairActive())
		ServerInternalCompleteFieldRepair();
}

//----------------------------------------------------------------------------------------------------------------------

void UFieldRepairComponent::ServerInternalCompleteFieldRepair()
{
	auto* Player = Cast<IInventoryPlayerInterface>(GetOwner());
	auto* Repairer = Cast<IFieldRepairInterface>(GetOwner());
	UInventoryComponent* Inventory = ReservedInventory.Get();
	UEquipmentComponent* Equipment = ReservedEquipment.Get();
	const FActiveFieldRepair& Job = ActiveFieldRepair;
	const UInventoryItemBase* KitItem = nullptr;
	const IInventoryItemFieldRepairInterface* Kit = nullptr;
	const UInventoryItemEquipable* Target = nullptr;
	float KitWear = 0.f;
	float Wear = 0.f;
	FText Reason;
	if (!Player || !Repairer || !Inventory || !Equipment || Player->GetInventoryComponent() != Inventory ||
		!Player->GetEquipmentForInventory() || Player->GetEquipmentForInventory()->GetEquipmentComponent() != Equipment ||
		!ValidateRepairKit(Job.RepairKitItemID, Job.RepairKitBagSlot, Job.RepairKitTopLeft, Inventory, KitItem, Kit, KitWear) ||
		!ValidateTargetItem(Job.TargetEquipmentSlot, Job.TargetBagSlot, Job.TargetTopLeft, Job.TargetItemID,
			Inventory, Equipment, Target, Wear) || !Repairer->MeetsFieldRepairSkill(Kit) ||
		!Kit->CanRepairItem(Target, Wear, Target->GetTotalDurability(), KitWear, Reason))
	{
		FinishRepair(EFieldRepairFailureReason::ValidationFailed);
		return;
	}

	if (!Repairer->RollRepairSuccess(Kit))
	{
		FinishRepair(EFieldRepairFailureReason::SkillCheckFailed);
		return;
	}

	const float Maximum = Target->GetTotalDurability();
	const float Amount = Kit->CalculateRepairAmount(Wear, Maximum) * Repairer->GetFieldRepairSkillModifier(Kit);
	const float Limit = Maximum * FMath::Clamp(Kit->GetMaxDurabilityThreshold(), 0.f, 1.f);
	const float NewWear = FMath::Min(Wear + Amount, Limit);
	const float NewKitWear = FMath::Max(0.f, KitWear - Kit->GetChargeConsumptionAmount());
	const bool bEquipped = Job.TargetEquipmentSlot != EEquipmentSlot::Unknown;
	if (!FMath::IsFinite(Amount) || !FMath::IsFinite(NewWear) || NewWear <= Wear || (!bEquipped && NewWear > 100.f))
	{
		FinishRepair(EFieldRepairFailureReason::ValidationFailed);
		return;
	}

	if (bEquipped)
		Equipment->SetEquipmentDurability(Job.TargetEquipmentSlot, NewWear);
	else if (!Inventory->UpdateItemDurability(Job.TargetBagSlot, Job.TargetTopLeft, Job.TargetItemID, NewWear))
	{
		FinishRepair(EFieldRepairFailureReason::ValidationFailed);
		return;
	}

	bool bKitUpdated = true;
	if (NewKitWear <= 0.f)
	{
		// The ordinary removal path saves the consumed kit and requires the reservation to be released.
		Inventory->ReleaseItemUse(KitClaim);
		Inventory->RemoveItem(Job.RepairKitBagSlot, Job.RepairKitTopLeft);
		bKitUpdated = Inventory->GetItemAtIndex(Job.RepairKitBagSlot, Job.RepairKitTopLeft) != Job.RepairKitItemID;
	}
	else
	{
		bKitUpdated = Inventory->UpdateItemDurability(Job.RepairKitBagSlot, Job.RepairKitTopLeft,
			Job.RepairKitItemID, NewKitWear);
	}
	if (!bKitUpdated)
	{
		if (bEquipped)
			Equipment->SetEquipmentDurability(Job.TargetEquipmentSlot, Wear);
		else
			Inventory->UpdateItemDurability(Job.TargetBagSlot, Job.TargetTopLeft, Job.TargetItemID, Wear);

		FinishRepair(EFieldRepairFailureReason::ValidationFailed);
		return;
	}

	if (bEquipped)
		Repairer->SaveFieldRepairEquipment(Job.TargetEquipmentSlot);

	ActiveFieldRepair.ResultActualRepairAmount = NewWear - Wear;
	ActiveFieldRepair.ResultNewTargetDurability = NewWear;
	ActiveFieldRepair.ResultNewKitDurability = NewKitWear;
	FinishRepair(EFieldRepairFailureReason::None);
}
