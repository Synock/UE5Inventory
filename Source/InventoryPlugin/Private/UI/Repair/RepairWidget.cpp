#include "UI/Repair/RepairWidget.h"
#include "UI/Repair/RepairLineWidget.h"
#include "UI/Merchant/CoinDisplayWidget.h"
#include "InventoryUtilities.h"
#include "Interfaces/InventoryPlayerInterface.h"
#include "Components/BankComponent.h"
#include "Components/EquipmentComponent.h"
#include "Items/InventoryItemEquipable.h"
#include "Components/CoinComponent.h"
#include "Components/InventoryNetComponent.h"
#include "Components/ListView.h"
#include "Components/Button.h"

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::NativeConstruct()
{
	Super::NativeConstruct();

	// Bind button events
	if (RepairAllButton)
	{
		RepairAllButton->OnClicked.AddUniqueDynamic(this, &URepairWidget::OnRepairAllButtonClicked);
	}

	if (CloseButton)
	{
		CloseButton->OnClicked.AddUniqueDynamic(this, &URepairWidget::OnCloseButtonClicked);
	}
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::BuildRepairableItemList()
{
	RepairableItems.Reset();
	TotalRepairCost = FCoinValue();
	const UEquipmentComponent* Gear = BoundEquipment.Get();
	if (!Gear || !IsValid(RepairerActor.GetObject()))
		return;

	const auto& Equipment = Gear->GetAllEquipment();
	for (int32 Index = 1; Index < Equipment.Num() && Index < static_cast<int32>(EEquipmentSlot::Last); ++Index)
	{
		const UInventoryItemEquipable* Item = Equipment[Index];
		const EEquipmentSlot EquipmentSlot = static_cast<EEquipmentSlot>(Index);
		float Durability = 0.f;
		FText Reason;
		if (!Item || !RepairerActor->CanRepairItem(Item, Reason) || !Gear->GetEquipmentDurability(EquipmentSlot, Durability))
			continue;

		const float Maximum = Item->GetTotalDurability();
		if (!FMath::IsFinite(Durability) || !FMath::IsFinite(Maximum) || Maximum <= 0.f)
			continue;

		FRepairItemData& Entry = RepairableItems.AddDefaulted_GetRef();
		Entry.ItemID = Item->ItemID;
		Entry.Icon = Item->Icon;
		Entry.ItemName = Item->GetItemName();
		Entry.Slot = EquipmentSlot;
		Entry.CurrentDurability = Durability;
		Entry.MaxDurability = Maximum;
		Entry.bNeedsRepair = Durability < Maximum;
		if (Entry.bNeedsRepair)
		{
			Entry.RepairCost = RepairerActor->CalculateRepairCost(Item->ItemID, Durability, Maximum);
			TotalRepairCost += Entry.RepairCost;
		}
	}
	TotalRepairCost.ReduceCoinAmount();
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::PopulateRepairItemList()
{
	if (!RepairItemList)
		return;

	// Preserve the list objects, scroll offset and equipment order when only wear or price changed.
	TArray<URepairLineData*> Rows;
	bool bRebuild = RepairableItems.Num() != RepairItemList->GetNumItems();
	for (const FRepairItemData& Item : RepairableItems)
	{
		auto* Line = Cast<URepairLineData>(RepairItemList->GetItemAt(Rows.Num()));
		if (!Line || Line->Data.Slot != Item.Slot)
		{
			Line = NewObject<URepairLineData>(this);
			bRebuild = true;
		}

		Line->Data.ItemID = Item.ItemID;
		Line->Data.Icon = Item.Icon;
		Line->Data.ItemName = Item.ItemName;
		Line->Data.Slot = Item.Slot;
		Line->Data.RepairCost = Item.RepairCost;
		Line->Data.CurrentDurability = Item.CurrentDurability;
		Line->Data.MaxDurability = Item.MaxDurability;
		Rows.Add(Line);
	}

	if (bRebuild)
	{
		const float Offset = RepairItemList->GetScrollOffset();
		RepairItemList->SetListItems(Rows);
		RepairItemList->SetScrollOffset(Offset);
	}
}

//----------------------------------------------------------------------------------------------------------------------

int32 URepairWidget::GetDamagedCount() const
{
	int32 Count = 0;
	for (const FRepairItemData& Entry : RepairableItems)
	{
		if (Entry.bNeedsRepair)
			++Count;
	}
	return Count;
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::UpdateRepairAllCostDisplay()
{
	if (RepairAllCost)
		RepairAllCost->SetCoinValue(TotalRepairCost);

	const bool bBusy = IsRepairInProgress();
	if (RepairAllButton)
		RepairAllButton->SetIsEnabled(!bBusy && GetDamagedCount() > 0 && CanAffordRepairAll());
	if (CloseButton)
		CloseButton->SetIsEnabled(!IsRepairPending());

	if (RepairItemList)
	{
		for (UUserWidget* Widget : RepairItemList->GetDisplayedEntryWidgets())
		{
			auto* Row = Cast<URepairLineWidget>(Widget);
			if (auto* Entry = Row ? Row->GetListItem<URepairLineData>() : nullptr)
				Row->RefreshEntry(*Entry);
		}
	}
	OnOfferChanged.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::SubmitRepair(EEquipmentSlot EquipmentSlot, const FCoinValue& Price)
{
	UInventoryNetComponent* Net = BoundNet.Get();
	if (!Net || IsRepairInProgress() || !IsValid(RepairerActor.GetObject()) || Price.IsEmpty())
		return;

	if (!BoundPurse.IsValid() || !FCoinValue::CanPayWithChange(BoundPurse->GetPurseContent(), Price))
	{
		OnNotEnoughMoneyDelegate.Broadcast();
		return;
	}

	TArray<FRepairQuoteLine> Displayed;
	for (const FRepairItemData& Item : RepairableItems)
	{
		if (!Item.bNeedsRepair || (EquipmentSlot != EEquipmentSlot::Unknown && Item.Slot != EquipmentSlot))
			continue;

		FRepairQuoteLine& Line = Displayed.AddDefaulted_GetRef();
		Line.Slot = Item.Slot;
		Line.ItemID = Item.ItemID;
		Line.Copper = Item.RepairCost.ToCopperValue();
	}

	bSubmitted = true;
	bOfferRejected = false;
	Net->RequestRepair(Cast<AActor>(RepairerActor.GetObject()), EquipmentSlot, Price, Displayed);
	UpdateRepairAllCostDisplay();
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::OnRepairAllButtonClicked()
{
	if (GetDamagedCount() > 0)
		SubmitRepair(EEquipmentSlot::Unknown, TotalRepairCost);
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::OnCloseButtonClicked()
{
	if (IsRepairPending() || OnDone.ExecuteIfBound())
		return;

	if (IInventoryPlayerInterface* Player = Cast<IInventoryPlayerInterface>(GetOwningPlayer()))
		Player->StopRepairTrade();

	DeInitRepairData();
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::RepairItem(int32 ItemID, EEquipmentSlot EquipmentSlot)
{
	for (const FRepairItemData& Item : RepairableItems)
	{
		if (Item.Slot == EquipmentSlot && Item.ItemID == ItemID && Item.bNeedsRepair)
		{
			SubmitRepair(EquipmentSlot, Item.RepairCost);
			return;
		}
	}
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::InitRepairData(AActor* InputRepairerActor)
{
	auto* Player = Cast<IInventoryPlayerInterface>(GetOwningPlayer());
	auto* Service = Cast<IRepairInterface>(InputRepairerActor);
	if (!Player || !Service || !IsValid(InputRepairerActor))
	{
		DeInitRepairData();
		return;
	}

	if (InputRepairerActor != RepairerActor.GetObject())
		DeInitRepairData();
	else
		UnbindRepairEvents();

	RepairerActor.SetObject(InputRepairerActor);
	RepairerActor.SetInterface(Service);
	if (RepairerName)
		RepairerName->SetText(FText::FromString(Service->GetRepairerName()));

	AActor* Owner = Player->GetInventoryOwningActor();
	BoundEquipment = Owner ? Owner->GetComponentByClass<UEquipmentComponent>() : nullptr;
	BoundPurse = Player->GetCoinComponent();
	BoundNet = Player->GetInventoryNetComponent();
	// The controller shares its transaction lock across service tabs.
	if (auto* Bank = Player->GetBankComponent())
		Bank->OnTransferStateChanged.AddUObject(this, &URepairWidget::UpdateRepairAllCostDisplay);
	if (auto* Gear = BoundEquipment.Get())
	{
		Gear->EquipmentDispatcher.AddUniqueDynamic(this, &URepairWidget::OnEquipmentDurabilityReplicated);
		Gear->EquipmentDispatcher_Server.AddUniqueDynamic(this, &URepairWidget::OnEquipmentDurabilityReplicated);
	}
	if (auto* Coins = BoundPurse.Get())
	{
		Coins->PurseDispatcher.AddUniqueDynamic(this, &URepairWidget::OnPurseChanged);
		Coins->PurseDispatcher_Server.AddUniqueDynamic(this, &URepairWidget::OnPurseChanged);
	}
	if (auto* Net = BoundNet.Get())
		Net->OnRepairProcessed.AddUObject(this, &URepairWidget::OnRepairProcessed);
	Refresh();
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::UnbindRepairEvents()
{
	if (auto* Player = Cast<IInventoryPlayerInterface>(GetOwningPlayer()))
	{
		if (auto* Bank = Player->GetBankComponent())
			Bank->OnTransferStateChanged.RemoveAll(this);
	}
	if (auto* Gear = BoundEquipment.Get())
	{
		Gear->EquipmentDispatcher.RemoveAll(this);
		Gear->EquipmentDispatcher_Server.RemoveAll(this);
	}
	if (auto* Coins = BoundPurse.Get())
	{
		Coins->PurseDispatcher.RemoveAll(this);
		Coins->PurseDispatcher_Server.RemoveAll(this);
	}
	if (auto* Net = BoundNet.Get())
		Net->OnRepairProcessed.RemoveAll(this);

	BoundEquipment.Reset();
	BoundPurse.Reset();
	BoundNet.Reset();
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::NativeDestruct()
{
	UnbindRepairEvents();
	Super::NativeDestruct();
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::DeInitRepairData()
{
	UnbindRepairEvents();
	bSubmitted = false;
	bOfferRejected = false;
	RepairerActor = nullptr;
	RepairableItems.Reset();
	TotalRepairCost = FCoinValue();
	if (RepairItemList)
		RepairItemList->ClearListItems();
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::Refresh()
{
	BuildRepairableItemList();
	PopulateRepairItemList();
	UpdateRepairAllCostDisplay();
}

//----------------------------------------------------------------------------------------------------------------------

bool URepairWidget::CanAffordRepairAll() const
{
	return BoundPurse.IsValid() && FCoinValue::CanPayWithChange(BoundPurse->GetPurseContent(), TotalRepairCost);
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::OnRepairProcessed(bool bSuccess)
{
	const bool bOwnRequest = bSubmitted;
	bSubmitted = false;
	bOfferRejected = bOwnRequest && !bSuccess;
	Refresh();
	if (bOwnRequest && bSuccess)
		OnRepairSuccessfulDelegate.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::OnRepairTransactionComplete()
{
	Refresh();
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::OnEquipmentDurabilityReplicated()
{
	Refresh();
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::OnPurseChanged()
{
	UpdateRepairAllCostDisplay();
}

//----------------------------------------------------------------------------------------------------------------------

bool URepairWidget::IsRepairPending() const
{
	return BoundNet.IsValid() && BoundNet->IsRepairPending();
}

//----------------------------------------------------------------------------------------------------------------------

bool URepairWidget::IsRepairInProgress() const
{
	auto* Player = Cast<IInventoryPlayerInterface>(GetOwningPlayer());
	return IsRepairPending() || (Player && Player->GetTransactionBoolean());
}

//----------------------------------------------------------------------------------------------------------------------
// IInventoryRepairWindowInterface
//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::InitRepairWindow_Implementation(AActor* NewRepairerActor)
{
	InitRepairData(NewRepairerActor);
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::DeInitRepairWindow_Implementation()
{
	DeInitRepairData();
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::ShowRepairWindow_Implementation()
{
	SetVisibility(ESlateVisibility::Visible);
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::HideRepairWindow_Implementation()
{
	SetVisibility(ESlateVisibility::Hidden);
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::RefreshRepairWindow_Implementation()
{
	Refresh();
}

//----------------------------------------------------------------------------------------------------------------------

void URepairWidget::OnRepairWindowTransactionComplete_Implementation()
{
	OnRepairTransactionComplete();
}

//----------------------------------------------------------------------------------------------------------------------
