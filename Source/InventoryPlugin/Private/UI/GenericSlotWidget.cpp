
#include "UI/GenericSlotWidget.h"

#include "InventoryPlugin.h"
#include "Interfaces/InventoryPlayerInterface.h"
#include "UI/ItemWidget.h"
#include "Blueprint/DragDropOperation.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "UI/FieldRepairSlotWidget.h"
#include "UI/StagingAreaSlotWidget.h"
#include "UI/TradeSlotWidget.h"

//----------------------------------------------------------------------------------------------------------------------

void UGenericSlotWidget::NativeConstruct()
{
	Super::NativeConstruct();
	bDragOverSlot = false;
	if (SlotStyle && BackgroundImage)
	{
		FSlateBrush Plate = SlotStyle->Plate;
		Plate.SetImageSize(BackgroundImage->GetBrush().GetImageSize());
		BackgroundImage->SetBrush(Plate);
		BackgroundImage->SetColorAndOpacity(FLinearColor::White);
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UGenericSlotWidget::NativeOnDragEnter(const FGeometry& Geometry, const FDragDropEvent& Event,
	UDragDropOperation* Operation)
{
	Super::NativeOnDragEnter(Geometry, Event, Operation);
	bDragOverSlot = true;
	if (TSharedPtr<SWidget> Widget = GetCachedWidget())
		Widget->Invalidate(EInvalidateWidgetReason::Paint);
}

//----------------------------------------------------------------------------------------------------------------------

void UGenericSlotWidget::NativeOnDragLeave(const FDragDropEvent& Event, UDragDropOperation* Operation)
{
	Super::NativeOnDragLeave(Event, Operation);
	bDragOverSlot = false;
	if (TSharedPtr<SWidget> Widget = GetCachedWidget())
		Widget->Invalidate(EInvalidateWidgetReason::Paint);
}

//----------------------------------------------------------------------------------------------------------------------

const FLinearColor* UGenericSlotWidget::GetSlotHighlight() const
{
	if (!EnabledSlot || IsLocked() || !GetIsEnabled())
		return nullptr;

	if (SlotStyle && bDragOverSlot)
	{
		if (UDragDropOperation* Operation = UWidgetBlueprintLibrary::GetDragDroppingContent())
			return CanPreviewDrop(Operation) ? &SlotStyle->Valid : &SlotStyle->Invalid;
	}
	return Super::GetSlotHighlight();
}

//----------------------------------------------------------------------------------------------------------------------

bool UGenericSlotWidget::CanPreviewDrop(UDragDropOperation* Operation) const
{
	const UItemWidget* Incoming = Operation ? Cast<UItemWidget>(Operation->Payload) : nullptr;
	if (!Incoming || !Incoming->GetReferencedItem() || Incoming->IsLocked())
		return false;

	if (const auto* Trade = Cast<UTradeSlotWidget>(this))
		return Trade->IsOurSlot() && Incoming->IsBelongingToSelf() && Incoming->GetBagID() != EBagSlot::Unknown;

	if (const auto* Repair = Cast<UFieldRepairSlotWidget>(this))
		return Repair->CanAcceptRepairItem(Incoming->GetReferencedItem());

	return IsA<UStagingAreaSlotWidget>() && Incoming->IsBelongingToSelf();
}

//----------------------------------------------------------------------------------------------------------------------

void UGenericSlotWidget::UpdateItemImageVisibility()
{
	if (ItemImage)
		ItemImage->SetVisibility(Item ? ESlateVisibility::Visible : ESlateVisibility::Hidden);
}

//----------------------------------------------------------------------------------------------------------------------

void UGenericSlotWidget::UpdateSlotState()
{
	EnabledSlot = true;//Item.ItemID != 0;
}

//----------------------------------------------------------------------------------------------------------------------

bool UGenericSlotWidget::HandleItemDrop(UItemWidget* InputItem)
{
	return true;
}

//----------------------------------------------------------------------------------------------------------------------

IInventoryPlayerInterface* UGenericSlotWidget::GetInventoryPlayerInterface() const
{
	return Cast<IInventoryPlayerInterface>(GetOwningPlayer());
}

//----------------------------------------------------------------------------------------------------------------------

void UGenericSlotWidget::InnerRefresh()
{
	if(EnabledSlot)
	{
		UpdateItemImageVisibility();
		UpdateItemImage();
		UpdateSlotState();
	}

}

//----------------------------------------------------------------------------------------------------------------------

void UGenericSlotWidget::ResetTransaction()
{
	if (IInventoryPlayerInterface* PC = GetInventoryPlayerInterface())
		PC->ResetTransaction();
}

//----------------------------------------------------------------------------------------------------------------------

void UGenericSlotWidget::HideItem()
{
	Item = nullptr;
	UGenericSlotWidget::InnerRefresh();
}

//----------------------------------------------------------------------------------------------------------------------

bool UGenericSlotWidget::CanDropItem(const UInventoryItemBase* InputItem) const
{
	if (Item || !EnabledSlot)
	{
		UE_LOG(LogInventoryPlugin, Verbose, TEXT("CanDropItem: slot '%s' unavailable (HasItem=%s, Enabled=%s)"),
		       *GetName(),
		       Item ? TEXT("true") : TEXT("false"),
		       EnabledSlot ? TEXT("true") : TEXT("false"));
		return false;
	}

	return true;
}
