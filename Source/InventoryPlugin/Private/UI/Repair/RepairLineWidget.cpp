#include "UI/Repair/RepairLineWidget.h"
#include "UI/Merchant/CoinDisplayWidget.h"
#include "UI/Repair/RepairWidget.h"
#include "InventoryUtilities.h"
#include "Interfaces/InventoryPlayerInterface.h"
#include "Kismet/KismetInputLibrary.h"
#include "Components/Image.h"
#include "Components/TextBlock.h"
#include "Components/Button.h"

//----------------------------------------------------------------------------------------------------------------------

void URepairLineWidget::NativeConstruct()
{
	Super::NativeConstruct();

	// Bind repair button click event
	if (RepairButton)
	{
		RepairButton->OnClicked.AddUniqueDynamic(this, &URepairLineWidget::OnRepairButtonClicked);
	}
}

//----------------------------------------------------------------------------------------------------------------------

void URepairLineWidget::SetParentRepairWidget(URepairWidget* InParentWidget)
{
	ParentRepairWidget = InParentWidget;
}

//----------------------------------------------------------------------------------------------------------------------

void URepairLineWidget::NativeOnListItemObjectSet(UObject* ListItemObject)
{
	IUserObjectListEntry::NativeOnListItemObjectSet(ListItemObject);

	if (const auto* Entry = Cast<URepairLineData>(ListItemObject))
		RefreshEntry(*Entry);
}

//----------------------------------------------------------------------------------------------------------------------

void URepairLineWidget::RefreshEntry(const URepairLineData& Entry)
{
	ParentRepairWidget = Entry.GetTypedOuter<URepairWidget>();
	ItemID = Entry.Data.ItemID;
	ItemSlot = Entry.Data.Slot;
	CurrentDurability = Entry.Data.CurrentDurability;
	MaxDurability = Entry.Data.MaxDurability;
	UpdateDisplay(Entry.Data);
	if (ParentRepairWidget)
		ParentRepairWidget->OnRowUpdated.Broadcast(*this, Entry.Data);
}

//----------------------------------------------------------------------------------------------------------------------

void URepairLineWidget::UpdateDisplay(const FRepairLineDataStruct& ItemData)
{
	// Update item icon
	if (ItemIcon && ItemData.Icon)
	{
		ItemIcon->SetBrushFromTexture(ItemData.Icon);
		ItemIcon->SetVisibility(ESlateVisibility::Visible);
	}
	else if (ItemIcon)
	{
		ItemIcon->SetVisibility(ESlateVisibility::Collapsed);
	}

	// Update item name
	if (ItemName)
	{
		ItemName->SetText(FText::FromString(ItemData.ItemName));
	}

	// Update equipment slot
	if (EquipmentSlot)
	{
		FString SlotDisplayName = GetEquipmentSlotDisplayName(ItemData.Slot);
		EquipmentSlot->SetText(FText::FromString(SlotDisplayName));
	}

	// Update repair cost using CoinDisplayWidget
	if (RepairCost)
	{
		RepairCost->SetCoinValue(ItemData.RepairCost);
	}

	// Update repair button state based on durability
	if (RepairButton)
	{
		const auto* Player = Cast<IInventoryPlayerInterface>(GetOwningPlayer());
		const bool bBusy = ParentRepairWidget && ParentRepairWidget->IsRepairInProgress();
		const bool bNeedsRepair = ItemData.CurrentDurability < ItemData.MaxDurability;
		const bool bCanPay = Player && Player->GetCoinComponentConst() && !ItemData.RepairCost.IsEmpty() &&
			Player->PlayerCanPayAmount(ItemData.RepairCost);
		RepairButton->SetIsEnabled(bNeedsRepair && bCanPay && !bBusy);
	}
}

//----------------------------------------------------------------------------------------------------------------------

void URepairLineWidget::OnRepairButtonClicked()
{
	// Use the stored parent repair widget reference
	if (ParentRepairWidget && RepairButton && RepairButton->GetIsEnabled())
		ParentRepairWidget->RepairItem(ItemID, ItemSlot);
}

//----------------------------------------------------------------------------------------------------------------------

FString URepairLineWidget::GetEquipmentSlotDisplayName(EEquipmentSlot EquipmentSlotToRetrieve) const
{
	// Convert enum to human-readable string
	switch (EquipmentSlotToRetrieve)
	{
		case EEquipmentSlot::Primary:
			return TEXT("Primary");
		case EEquipmentSlot::Secondary:
			return TEXT("Secondary");
		case EEquipmentSlot::Range:
			return TEXT("Range");
		case EEquipmentSlot::Ammo:
			return TEXT("Ammo");
		case EEquipmentSlot::Head:
			return TEXT("Head");
		case EEquipmentSlot::Face:
			return TEXT("Face");
		case EEquipmentSlot::EarL:
			return TEXT("Left Ear");
		case EEquipmentSlot::EarR:
			return TEXT("Right Ear");
		case EEquipmentSlot::Neck:
			return TEXT("Neck");
		case EEquipmentSlot::Shoulders:
			return TEXT("Shoulders");
		case EEquipmentSlot::Back:
			return TEXT("Back");
		case EEquipmentSlot::Torso:
			return TEXT("Torso");
		case EEquipmentSlot::WristL:
			return TEXT("Left Wrist");
		case EEquipmentSlot::WristR:
			return TEXT("Right Wrist");
		case EEquipmentSlot::Hands:
			return TEXT("Hands");
		case EEquipmentSlot::FingerL:
			return TEXT("Left Finger");
		case EEquipmentSlot::FingerR:
			return TEXT("Right Finger");
		case EEquipmentSlot::Waist:
			return TEXT("Waist");
		case EEquipmentSlot::Legs:
			return TEXT("Legs");
		case EEquipmentSlot::Feet:
			return TEXT("Feet");
		case EEquipmentSlot::Arms:
			return TEXT("Arms");
		case EEquipmentSlot::Unknown:
		default:
			return TEXT("Unknown");
	}
}

//----------------------------------------------------------------------------------------------------------------------

FReply URepairLineWidget::NativeOnMouseButtonUp(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent)
{
	if (UKismetInputLibrary::PointerEvent_GetEffectingButton(InMouseEvent) == FKey("RightMouseButton"))
	{
		if (IInventoryPlayerInterface* PC = Cast<IInventoryPlayerInterface>(GetOwningPlayer()))
		{
			auto* HUD = PC->GetInventoryHUDInterface();
			const auto* Item = UInventoryUtilities::GetItemFromID(ItemID, GetWorld());
			if (HUD && Item)
			{
				const FVector2D Position = InMouseEvent.GetScreenSpacePosition();
				HUD->DisplayItemDescriptionWithDurabilityFromSource(Item, Position.X, Position.Y,
					CurrentDurability, MaxDurability, this);
				return FReply::Handled();
			}
		}
	}

	return Super::NativeOnMouseButtonUp(InGeometry, InMouseEvent);
}

//----------------------------------------------------------------------------------------------------------------------

