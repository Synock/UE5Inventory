

#include "UI/Merchant/MerchantItemListWidget.h"

#include "Blueprint/SlateBlueprintLibrary.h"
#include "Interfaces/InventoryHUDInterface.h"
#include "Interfaces/InventoryPlayerInterface.h"
#include "InventoryUtilities.h"
#include "TimerManager.h"

namespace
{
	constexpr float MerchantHoverDelay = 0.25f;
	constexpr double MerchantHoverGrace = 0.15;
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::NativeConstruct()
{
	Super::NativeConstruct();

	BindListViewSelection();

	// The dialog can be hidden without destructing its trade tab.
	for (UUserWidget* Owner = this; Owner; Owner = Owner->GetTypedOuter<UUserWidget>())
	{
		Owner->OnNativeVisibilityChanged.AddWeakLambda(this, [this](ESlateVisibility NewVisibility)
		{
			if (NewVisibility == ESlateVisibility::Hidden || NewVisibility == ESlateVisibility::Collapsed)
				ResetHover();
		});
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::NativeDestruct()
{
	ResetHover();
	UnbindListViewSelection();
	for (UUserWidget* Owner = this; Owner; Owner = Owner->GetTypedOuter<UUserWidget>())
		Owner->OnNativeVisibilityChanged.RemoveAll(this);

	Super::NativeDestruct();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::BindListViewSelection()
{
	if (!ItemListView)
		return;

	UnbindListViewSelection();
	ItemListView->OnListViewScrolled().AddUObject(this, &UMerchantItemListWidget::HandleListScrolled);
	ItemListView->OnFinishedScrolling().AddUObject(this, &UMerchantItemListWidget::HandleFinishedScrolling);
	ItemListView->OnItemSelectionChanged().AddUObject(this, &UMerchantItemListWidget::HandleListItemSelectionChanged);
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::UnbindListViewSelection()
{
	if (!ItemListView)
		return;

	ItemListView->OnListViewScrolled().RemoveAll(this);
	ItemListView->OnFinishedScrolling().RemoveAll(this);
	ItemListView->OnItemSelectionChanged().RemoveAll(this);
}

//----------------------------------------------------------------------------------------------------------------------

int32 UMerchantItemListWidget::GetItemUnderCursor(const FVector2D& Position) const
{
	if (!ItemListView || !IsHovered() || !ItemListView->GetCachedGeometry().IsUnderLocation(Position))
		return 0;

	for (UUserWidget* Entry : ItemListView->GetDisplayedEntryWidgets())
	{
		const UMerchantItemWidget* Row = Cast<UMerchantItemWidget>(Entry);
		if (Row && Row->IsOverItemIcon(Position))
			return Row->GetItemID();
	}

	return 0;
}

//----------------------------------------------------------------------------------------------------------------------

FReply UMerchantItemListWidget::NativeOnMouseMove(const FGeometry& Geometry, const FPointerEvent& Event)
{
	PointerPosition = Event.GetScreenSpacePosition();
	if (!bScrolling && !bRefreshingStock && !Event.IsTouchEvent() && !Event.IsMouseButtonDown(EKeys::RightMouseButton))
		UpdateHover(GetItemUnderCursor(PointerPosition), PointerPosition);

	return Super::NativeOnMouseMove(Geometry, Event);
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::NativeOnMouseLeave(const FPointerEvent& Event)
{
	ResetHover();
	Super::NativeOnMouseLeave(Event);
}

//----------------------------------------------------------------------------------------------------------------------

FReply UMerchantItemListWidget::NativeOnPreviewMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event)
{
	if (Event.GetEffectingButton() == EKeys::RightMouseButton)
	{
		ResetHover();
		SuppressedItemID = GetItemUnderCursor(Event.GetScreenSpacePosition());
	}

	return Super::NativeOnPreviewMouseButtonDown(Geometry, Event);
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::UpdateHover(int32 ItemID, const FVector2D& Position)
{
	if (WaitForMovement.IsSet() && Position == WaitForMovement.GetValue())
		return;

	WaitForMovement.Reset();
	if (ItemID && ItemID == SuppressedItemID)
		return;

	SuppressedItemID = 0;
	if (ItemID == HoveredItemID)
		return;

	const double Now = FPlatformTime::Seconds();
	if (HoverPreview.IsValid())
		GraceUntil = Now + MerchantHoverGrace;

	DismissHoverPreview();
	if (!ItemID)
		return;

	HoveredItemID = ItemID;
	if (Now <= GraceUntil)
	{
		ShowHoverPreview();
		return;
	}

	GetWorld()->GetTimerManager().SetTimer(HoverTimer, this, &UMerchantItemListWidget::ShowHoverPreview, MerchantHoverDelay);
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::ShowHoverPreview()
{
	const int32 ItemID = GetItemUnderCursor(PointerPosition);
	if (bResumeAfterScroll)
	{
		bResumeAfterScroll = false;
		HoveredItemID = ItemID;
	}

	if (!ItemID || ItemID != HoveredItemID || bRefreshingStock || bScrolling)
	{
		DismissHoverPreview();
		return;
	}

	IInventoryPlayerInterface* Player = Cast<IInventoryPlayerInterface>(GetOwningPlayer());
	IInventoryHUDInterface* HUD = Player ? Player->GetInventoryHUDInterface() : nullptr;
	if (!HUD)
		return;

	FVector2D PixelPosition;
	FVector2D ViewportPosition;
	USlateBlueprintLibrary::AbsoluteToViewport(this, PointerPosition, PixelPosition, ViewportPosition);
	const UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(ItemID, GetWorld());
	HoverPreview = HUD->ShowItemDescriptionPreview(Item, this, PixelPosition);
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::DismissHoverPreview()
{
	if (UWorld* World = GetWorld())
		World->GetTimerManager().ClearTimer(HoverTimer);

	if (UUserWidget* Preview = HoverPreview.Get())
		Preview->RemoveFromParent();

	HoverPreview.Reset();
	HoveredItemID = 0;
	bResumeAfterScroll = false;
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::ResetHover()
{
	DismissHoverPreview();
	GraceUntil = 0.;
	bScrolling = false;
	bRefreshingStock = false;
	SuppressedItemID = 0;
	WaitForMovement.Reset();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::HandleListScrolled(float Offset, float DistanceRemaining)
{
	if (bRefreshingStock || !IsHovered())
		return;

	ResetHover();
	bScrolling = true;
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::HandleFinishedScrolling()
{
	// Slate also reports a finished scroll after rebuilding a stationary list.
	if (bRefreshingStock)
	{
		GetWorld()->GetTimerManager().ClearTimer(HoverTimer);
		HoverTimer = GetWorld()->GetTimerManager().SetTimerForNextTick(this, &UMerchantItemListWidget::CheckRefreshedStock);
		return;
	}

	if (!bScrolling)
		return;

	bScrolling = false;
	bResumeAfterScroll = true;
	GetWorld()->GetTimerManager().SetTimer(HoverTimer, this, &UMerchantItemListWidget::ShowHoverPreview, MerchantHoverDelay);
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::BeginStockRefresh()
{
	if (!HoveredItemID && !bScrolling && !bResumeAfterScroll)
		return;

	GetWorld()->GetTimerManager().ClearTimer(HoverTimer);
	GraceUntil = 0.;
	bRefreshingStock = true;
	bScrolling = false;
	bResumeAfterScroll = false;
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::RefreshStock(const TArray<FMerchantItemDataStruct>& Stock)
{
	if (!ItemListView)
		return;

	// Preserve the entry widgets, scroll position and icon inspection when only prices or counts change.
	bool bSameRows = ItemListView->GetNumItems() == Stock.Num();
	for (int32 Index = 0; bSameRows && Index < Stock.Num(); ++Index)
	{
		const auto* Existing = Cast<UMerchantItemData>(ItemListView->GetItemAt(Index));
		bSameRows = Existing && Existing->Data.Id == Stock[Index].Id;
	}

	if (!bSameRows)
	{
		BeginStockRefresh();
		ClearList();
		for (const FMerchantItemDataStruct& Item : Stock)
			AddDataToList(Item);
		return;
	}

	for (int32 Index = 0; Index < Stock.Num(); ++Index)
	{
		auto* Existing = CastChecked<UMerchantItemData>(ItemListView->GetItemAt(Index));
		Existing->Data = Stock[Index];
		if (auto* Entry = ItemListView->GetEntryWidgetFromItem<UMerchantItemWidget>(Existing))
			Entry->UpdateDisplay(Existing->Data);
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::CheckRefreshedStock()
{
	bRefreshingStock = false;
	const int32 ItemID = GetItemUnderCursor(PointerPosition);
	if (ItemID != HoveredItemID)
	{
		ResetHover();
		WaitForMovement = PointerPosition;
	}
	else if (ItemID && !HoverPreview.IsValid())
	{
		GetWorld()->GetTimerManager().SetTimer(HoverTimer, this, &UMerchantItemListWidget::ShowHoverPreview, MerchantHoverDelay);
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::HandleListItemSelectionChanged(UObject* SelectedItem)
{
	if (const UMerchantItemData* Data = Cast<UMerchantItemData>(SelectedItem))
	{
#if WITH_AUTOMATION_WORKER
		LastSelectionItemIDForTests = Data->Data.Id;
#endif
		SelectionChangedDelegate.Broadcast(Data->Data.Id);
	}
	else
	{
#if WITH_AUTOMATION_WORKER
		LastSelectionItemIDForTests = 0;
#endif
		SelectionChangedDelegate.Broadcast(0);
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::AddDataToList_Implementation(const FMerchantItemDataStruct& ItemData)
{
	if (!ItemListView)
		return;

	UMerchantItemData* DataObj = NewObject<UMerchantItemData>(this);
	DataObj->Data = ItemData;
	ItemListView->AddItem(DataObj);
	ItemListView->RequestRefresh();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::ClearList_Implementation()
{
#if WITH_AUTOMATION_WORKER
	LastProgrammaticSelectionItemIDForTests = 0;
#endif

	if (!bRefreshingStock)
		ResetHover();

	if (ItemListView)
		ItemListView->ClearListItems();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::ClearSelection_Implementation()
{
	if (ItemListView)
		ItemListView->ClearSelection();
}

//----------------------------------------------------------------------------------------------------------------------

bool UMerchantItemListWidget::SelectItemByID_Implementation(int32 ItemID)
{
	if (!ItemListView || ItemID <= 0)
		return false;

	for (UObject* Item : ItemListView->GetListItems())
	{
		if (const UMerchantItemData* Data = Cast<UMerchantItemData>(Item);
			Data && Data->Data.Id == ItemID)
		{
			if (ItemListView->GetSelectedItem() != Item)
				ItemListView->SetSelectedItem(Item);
#if WITH_AUTOMATION_WORKER
			LastProgrammaticSelectionItemIDForTests = ItemID;
			++ProgrammaticSelectionCountForTests;
#endif
			return true;
		}
	}

	return false;
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::UpdateDynamicElement_Implementation(int64 ItemID, int32 Quantity)
{
	if (!ItemListView)
		return;

	const TArray<UObject*>& AllItems = ItemListView->GetListItems();

	for (UObject* Obj : AllItems)
	{
		if (UMerchantItemData* Data = Cast<UMerchantItemData>(Obj))
		{
			if (static_cast<int64>(Data->Data.Id) == ItemID)
			{
				Data->Data.Quantity = Quantity;
				ItemListView->RequestRefresh();
				break;
			}
		}
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantItemListWidget::RemoveElementsFrom_Implementation(int32 DynamicStartID)
{
	if (!ItemListView)
		return;

	const TArray<UObject*> AllItems = ItemListView->GetListItems();

	// Remove items from the end to avoid index shifting
	for (int32 i = AllItems.Num() - 1; i >= DynamicStartID; --i)
	{
		ItemListView->RemoveItem(AllItems[i]);
	}
}
