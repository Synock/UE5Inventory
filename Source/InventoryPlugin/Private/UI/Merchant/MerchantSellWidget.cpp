#include "UI/Merchant/MerchantSellWidget.h"
#include "UI/Merchant/CoinDisplayWidget.h"
#include "InventoryUtilities.h"
#include "Interfaces/InventoryPlayerInterface.h"
#include "Components/MerchantComponent.h"
#include "Components/EquipmentComponent.h"
#include "Components/InventoryComponent.h"
#include "Components/InventoryNetComponent.h"
#include "Interfaces/EquipmentInterface.h"
#include "Items/InventoryItemEquipable.h"
#include "Items/InventoryItemBase.h"
#include "UI/EquipmentSlotWidget.h"
#include "UI/ItemWidget.h"

//----------------------------------------------------------------------------------------------------------------------

bool UMerchantSellWidget::IsSaleSource(const UItemBaseWidget& Widget) const
{
	const UInventoryItemBase* SourceItem = Widget.GetReferencedItem();
	if (MerchantMode != EMerchantWindowMode::Buy || !SourceItem || SelectedItemId <= 0 ||
		SourceItem->ItemID != SelectedItemId)
		return false;

	if (const auto* Equipment = Cast<UEquipmentSlotWidget>(&Widget))
		return MerchantBuyOriginEquipmentSlot != EEquipmentSlot::Unknown &&
			Equipment->GetSlotID() == MerchantBuyOriginEquipmentSlot;

	const auto* Source = Cast<UItemWidget>(&Widget);
	return Source && MerchantBuyOriginSlot != EBagSlot::Unknown && Source->GetBagID() == MerchantBuyOriginSlot &&
		Source->GetTopLeftID() == MerchantBuyOriginTopLeft;
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::OnBuySellButtonClicked()
{
	// Route to correct handler based on merchant mode
	if (MerchantMode == EMerchantWindowMode::Sell)
	{
		// Merchant is selling to player (player buying from merchant)
		HandleBuyClick();
	}
	else if (MerchantMode == EMerchantWindowMode::Buy)
	{
		// Merchant is buying from player (player selling to merchant)
		HandleSellClick();
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::OnDoneButtonClicked()
{
	StopTrading();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::InitListFromStatic(UMerchantItemListWidget* InputListWidget)
{
	if (!InputListWidget)
		return;

	InputListWidget->ClearList();
	const TArray<FMerchantItemDataStruct> StaticData = GetStaticDataDisplayable();
	for (const FMerchantItemDataStruct& Data : StaticData)
	{
		InputListWidget->AddDataToList(Data);
	}
	DynamicStartID = StaticData.Num();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::InitListFromDynamic(UMerchantItemListWidget* InputListWidget)
{
	if (!InputListWidget)
		return;

	for (const FMerchantItemDataStruct& Data : GetDynamicDataDisplayable())
	{
		InputListWidget->AddDataToList(Data);
	}
}

//----------------------------------------------------------------------------------------------------------------------

bool UMerchantSellWidget::MerchantCanSell(int32 ItemID) const
{
	return MerchantActor && ItemID > 0 && MerchantActor->HasItem(ItemID);
}

//----------------------------------------------------------------------------------------------------------------------

bool UMerchantSellWidget::CanMerchantAcceptItem(const UInventoryItemBase* Item) const
{
	if (!MerchantActor || !Item)
		return false;

	FText Reason;
	return MerchantActor->CanAcceptItemType(Item, Reason);
}

//----------------------------------------------------------------------------------------------------------------------

FCoinValue UMerchantSellWidget::GetCorrectPrice(float FloatValue) const
{
	if (!MerchantActor)
		return {};

	FCoinValue BaseValue = UInventoryUtilities::CoinValueFromFloat(FloatValue);

	if (MerchantMode == EMerchantWindowMode::Sell)
	{
		BaseValue = MerchantActor->AdjustPriceSell(BaseValue);
	}
	else
	{
		BaseValue = MerchantActor->AdjustPriceBuy(BaseValue);
	}

	return BaseValue;
}

//----------------------------------------------------------------------------------------------------------------------

bool UMerchantSellWidget::HasSaleSource(IInventoryPlayerInterface* Player) const
{
	if (!Player || SelectedItemId <= 0)
		return false;

	if (MerchantBuyOriginEquipmentSlot != EEquipmentSlot::Unknown)
	{
		const IEquipmentInterface* Equipment = Player->GetEquipmentForInventory();
		if (!Equipment || MerchantBuyOriginEquipmentSlot >= EEquipmentSlot::Last)
			return false;

		const UInventoryItemEquipable* Item = Equipment->GetEquippedItem(MerchantBuyOriginEquipmentSlot);
		return Item && Item->ItemID == SelectedItemId;
	}

	return MerchantBuyOriginSlot > EBagSlot::Unknown && MerchantBuyOriginSlot < EBagSlot::LastValidBag &&
		MerchantBuyOriginTopLeft >= 0 && Player->GetInventoryComponentConst() &&
		Player->PlayerGetItem(MerchantBuyOriginTopLeft, MerchantBuyOriginSlot) == SelectedItemId;
}

//----------------------------------------------------------------------------------------------------------------------

bool UMerchantSellWidget::CanSubmitTransaction(bool bNotify)
{
	IInventoryPlayerInterface* Player = Cast<IInventoryPlayerInterface>(GetOwningPlayer());
	if (!Player || !Player->GetInventoryNetComponent() || !Player->GetInventoryComponentConst() ||
		!Player->GetCoinComponentConst() || !IsValid(MerchantActor.GetObject()) || !MerchantActor || SelectedItemId <= 0)
		return false;

	const bool bPurchase = MerchantMode == EMerchantWindowMode::Sell;
	const FCoinValue Price = GetSelectedItemPrice();
	FText Reason;
	if (bTransactionPending)
		Reason = NSLOCTEXT("Merchant", "Pending", "Trading…");
	else if (bPurchase && !MerchantCanSell(SelectedItemId))
		Reason = NSLOCTEXT("Merchant", "SoldOut", "This item is sold out.");
	else if (!bPurchase && !HasSaleSource(Player))
		Reason = NSLOCTEXT("Merchant", "Unavailable", "This item is no longer available.");
	else if (!bPurchase && !CanMerchantAcceptItem(UInventoryUtilities::GetItemFromID(SelectedItemId, GetWorld())))
		Reason = NSLOCTEXT("Merchant", "Refused", "The merchant will not buy this item.");
	else if (!Price.IsNonNegative() || Price.IsEmpty())
		Reason = NSLOCTEXT("Merchant", "NoValue", "This item has no trade value.");
	else if (bPurchase && !Player->PlayerCanPayAmount(Price))
	{
		Reason = NSLOCTEXT("Merchant", "Funds", "You cannot afford this item.");
		if (bNotify)
			OnNotEnoughPlayerMoney();
	}
	else if (bPurchase && !Player->PlayerCanPutItemSomewhere(SelectedItemId))
	{
		Reason = NSLOCTEXT("Merchant", "Space", "Your bags are full.");
		if (bNotify)
			OnNotEnoughPlayerSpace();
	}
	else if (!bPurchase && !MerchantActor->CanPayAmount(Price))
	{
		Reason = NSLOCTEXT("Merchant", "MerchantFunds", "The merchant cannot afford this item.");
		if (bNotify)
			OnNotEnoughMerchantMoney();
	}
	else if (!bPurchase && MerchantBuyOriginEquipmentSlot != EEquipmentSlot::Unknown &&
		!Player->GetInventoryNetComponent()->CanRemoveEquippedItem(MerchantBuyOriginEquipmentSlot, SelectedItemId))
	{
		Reason = NSLOCTEXT("Merchant", "Equipped", "Empty or release this item before selling it.");
	}

	if (TransactionFeedback)
		TransactionFeedback->SetText(Reason);

	return Reason.IsEmpty();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::HandleBuyClick()
{
	if (MerchantMode != EMerchantWindowMode::Sell || !CanSubmitTransaction(true))
		return;

	IInventoryPlayerInterface* Player = CastChecked<IInventoryPlayerInterface>(GetOwningPlayer());
	bTransactionPending = true;
	bSubmittedSale = false;
	Player->GetInventoryNetComponent()->OnMerchantRequestProcessed.AddUObject(this, &UMerchantSellWidget::OnTransactionProcessed);
	UpdateItemPreview();
	Player->PlayerBuyFromMerchant(SelectedItemId, GetSelectedItemPrice());
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::HandleSellClick()
{
	if (MerchantMode != EMerchantWindowMode::Buy || !CanSubmitTransaction(true))
		return;

	IInventoryPlayerInterface* Player = CastChecked<IInventoryPlayerInterface>(GetOwningPlayer());
	bTransactionPending = true;
	bSubmittedSale = true;
	Player->GetInventoryNetComponent()->OnMerchantRequestProcessed.AddUObject(this, &UMerchantSellWidget::OnTransactionProcessed);
	UpdateItemPreview();
	if (MerchantBuyOriginEquipmentSlot != EEquipmentSlot::Unknown)
		Player->PlayerSellEquippedItemToMerchant(MerchantBuyOriginEquipmentSlot, SelectedItemId);
	else
		Player->PlayerSellToMerchant(MerchantBuyOriginSlot, SelectedItemId, MerchantBuyOriginTopLeft, GetSelectedItemPrice());
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::OnTransactionProcessed(bool bCompleted)
{
	if (!bTransactionPending)
		return;

	if (IInventoryPlayerInterface* Player = Cast<IInventoryPlayerInterface>(GetOwningPlayer()))
	{
		if (UInventoryNetComponent* Net = Player->GetInventoryNetComponent())
			Net->OnMerchantRequestProcessed.RemoveAll(this);
	}
	bTransactionPending = false;
	if (bCompleted)
	{
		if (bSubmittedSale)
			ResetSellData();

		OnTransactionSubmitted.Broadcast();
	}

	RefreshTransaction();
	if (!bCompleted && TransactionFeedback && TransactionFeedback->GetText().IsEmpty())
		TransactionFeedback->SetText(NSLOCTEXT("Merchant", "Changed", "Trade declined. Check the item and price."));
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::SetTransactionLabels(UTextBlock* Caption, UTextBlock* Feedback)
{
	QuoteCaption = Caption;
	TransactionFeedback = Feedback;
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::RefreshTransaction()
{
	if (SelectedItemId <= 0)
		return;

	// Stock changes do not invalidate a player-owned item in a bag or equipment slot.
	const bool bAvailable = MerchantMode == EMerchantWindowMode::Sell
		? MerchantCanSell(SelectedItemId)
		: HasSaleSource(Cast<IInventoryPlayerInterface>(GetOwningPlayer()));
	if (!bAvailable)
	{
		ResetSellData();
		return;
	}

	UpdateItemPreview();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::UpdateItemPreview()
{
	if (!ItemIconPreview)
		return;

	if (SelectedItemId <= 0)
	{
		HideItemPreview();
		return;
	}

	const UInventoryItemBase* LocalBareItem = UInventoryUtilities::GetItemFromID(SelectedItemId, GetWorld());

	if (!LocalBareItem)
	{
		HideItemPreview();
		return;
	}

	// Update icon
	if (UTexture2D* Image = LocalBareItem->Icon)
	{
		ItemIconPreview->SetBrushFromTexture(Image);
		ItemIconPreview->SetVisibility(ESlateVisibility::Visible);
	}
	else
	{
		ItemIconPreview->SetVisibility(ESlateVisibility::Hidden);
	}

	// Update name
	if (ItemName)
	{
		const FText FullName = FText::FromString(LocalBareItem->Name);
		ItemName->SetText(FullName);
		ItemName->SetToolTipText(FullName);
		ItemName->SetVisibility(ESlateVisibility::Visible);
	}

	// Update price
	UpdatePricePreview();

	if (QuoteCaption)
	{
		QuoteCaption->SetText(MerchantMode == EMerchantWindowMode::Sell
			? NSLOCTEXT("Merchant", "Pay", "You pay") : NSLOCTEXT("Merchant", "Receive", "You receive"));
	}

	if (BuySellButton)
		BuySellButton->SetIsEnabled(CanSubmitTransaction(false));

	if (BuySellButtonText)
	{
		BuySellButtonText->SetText(MerchantMode != EMerchantWindowMode::Buy
			                           ? FText::FromString("Buy")
			                           : FText::FromString("Sell"));
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::HideItemPreview()
{
	if (QuoteCaption)
		QuoteCaption->SetText(FText::GetEmpty());
	if (TransactionFeedback)
		TransactionFeedback->SetText(FText::GetEmpty());

	if (ItemIconPreview)
	{
		ItemIconPreview->SetVisibility(ESlateVisibility::Hidden);
	}

	if (ItemName)
	{
		ItemName->SetVisibility(ESlateVisibility::Hidden);
	}

	// Hide text-based price if present
	if (ItemPriceText)
	{
		ItemPriceText->SetVisibility(ESlateVisibility::Hidden);
	}

	// Hide coin display widget if present
	if (ItemPrice)
	{
		ItemPrice->SetVisibility(ESlateVisibility::Hidden);
	}

	if (BuySellButton)
	{
		BuySellButton->SetIsEnabled(false);
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::UpdatePricePreview()
{
	const FCoinValue CurrentValue = GetSelectedItemPrice();

	// Prefer CoinDisplayWidget if available
	if (ItemPrice)
	{
		ItemPrice->SetCoinValue(CurrentValue);
		ItemPrice->SetVisibility(ESlateVisibility::Visible);
	}
	// Fall back to TextBlock display
	else if (ItemPriceText)
	{
		const FString PriceString = FString::FormatAsNumber(CurrentValue.PlatinumPieces) + "p " +
			FString::FormatAsNumber(CurrentValue.GoldPieces) + "g " +
			FString::FormatAsNumber(CurrentValue.SilverPieces) + "s " +
			FString::FormatAsNumber(CurrentValue.CopperPieces) + "c";

		ItemPriceText->SetText(FText::FromString(PriceString));
		ItemPriceText->SetVisibility(ESlateVisibility::Visible);
	}
}


//----------------------------------------------------------------------------------------------------------------------

TArray<FMerchantItemDataStruct> UMerchantSellWidget::GetStaticDataDisplayable()
{
	TArray<FMerchantItemDataStruct> Out;

	if (MerchantActor)
	{
		for (const auto& Item : MerchantActor->GetStaticItemsConst())
		{
			const UInventoryItemBase* LocalBareItem = UInventoryUtilities::GetItemFromID(Item, GetWorld());
			if (!LocalBareItem)
				continue;

			Out.Add({
				LocalBareItem->ItemID, LocalBareItem->Icon, LocalBareItem->Name,
				-1,
				MerchantActor->AdjustPriceSell({LocalBareItem->BaseValue})
			});
		}
	}

	return Out;
}

//----------------------------------------------------------------------------------------------------------------------

TArray<FMerchantItemDataStruct> UMerchantSellWidget::GetDynamicDataDisplayable()
{
	TArray<FMerchantItemDataStruct> Out;

	if (MerchantActor)
	{
		for (const auto& Item : MerchantActor->GetDynamicItemsConst())
		{
			if (const UInventoryItemBase* LocalBareItem = UInventoryUtilities::GetItemFromID(Item.ItemID, GetWorld());
				LocalBareItem)
			{
				Out.Add({
					LocalBareItem->ItemID, LocalBareItem->Icon,
					LocalBareItem->Name, Item.Quantity,
					MerchantActor->AdjustPriceSell({LocalBareItem->BaseValue})
				});
			}
		}
	}

	return Out;
}

//----------------------------------------------------------------------------------------------------------------------

FCoinValue UMerchantSellWidget::GetSelectedItemPrice() const
{
	if (!MerchantActor || SelectedItemId <= 0)
		return {};

	const UInventoryItemBase* LocalBareItem = UInventoryUtilities::GetItemFromID(SelectedItemId, GetWorld());
	if (!LocalBareItem)
		return {};

	const FCoinValue TransactionValue = GetCorrectPrice(LocalBareItem->BaseValue);

	return TransactionValue;
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::StopTrading()
{
	if (IInventoryPlayerInterface* Player = Cast<IInventoryPlayerInterface>(GetOwningPlayer()))
		Player->StopMerchantTrade();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::ResetMerchantSessionState()
{
	SelectedItemId = 0;
	DynamicStartID = 0;
	MerchantCanBuy = true;
	MerchantBuyOriginSlot = EBagSlot::Unknown;
	MerchantBuyOriginTopLeft = -1;
	MerchantBuyOriginEquipmentSlot = EEquipmentSlot::Unknown;
	LastQuotedMerchantItemId = INDEX_NONE;
	MerchantMode = EMerchantWindowMode::Sell;

	if (ItemList)
	{
		ItemList->ResetHover();
		ItemList->ClearSelection();
		ItemList->ClearList();
	}

	if (MerchantPurse)
		MerchantPurse->InitWidget(nullptr);

	if (MerchantNameText)
		MerchantNameText->SetText(FText::GetEmpty());

	HideItemPreview();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::InitMerchantData(AActor* InputMerchantActor)
{
	if (!InputMerchantActor || !InputMerchantActor->Implements<UMerchantInterface>())
		return;

	if (MerchantActor.GetObject() == InputMerchantActor)
	{
		Refresh();
		return;
	}

	// Replication can replace one merchant actor with another without delivering an
	// intermediate nullptr. Always release the old delegates before binding the new session.
	DeInitMerchantData();

	MerchantActor.SetObject(InputMerchantActor);
	MerchantActor.SetInterface(Cast<IMerchantInterface>(InputMerchantActor));

	if (MerchantPurse)
	{
		MerchantPurse->InitWidget(MerchantActor->GetCoinComponent());
	}

	MerchantActor->GetMerchantDispatcher().AddUniqueDynamic(this, &UMerchantSellWidget::Refresh);
	MerchantActor->GetCoinComponent()->PurseDispatcher.AddUniqueDynamic(this, &UMerchantSellWidget::RefreshTransaction);

	if (IInventoryPlayerInterface* Player = Cast<IInventoryPlayerInterface>(GetOwningPlayer()))
	{
		if (UCoinComponent* Coins = Player->GetCoinComponent())
			Coins->PurseDispatcher.AddUniqueDynamic(this, &UMerchantSellWidget::RefreshTransaction);
		if (UInventoryComponent* Inventory = Player->GetInventoryComponent())
			Inventory->FullInventoryDispatcher.AddUniqueDynamic(this, &UMerchantSellWidget::RefreshTransaction);
		if (IEquipmentInterface* Equipment = Player->GetEquipmentForInventory())
		{
			if (UEquipmentComponent* Slots = Equipment->GetEquipmentComponent())
				Slots->EquipmentDispatcher.AddUniqueDynamic(this, &UMerchantSellWidget::RefreshTransaction);
		}
	}

	// Bind to item list selection changes
	if (ItemList)
	{
		ItemList->SelectionChangedDelegate.AddUniqueDynamic(this, &UMerchantSellWidget::OnItemListSelectionChanged);
	}

	// Bind BuySellButton click event
	if (BuySellButton)
	{
		BuySellButton->OnClicked.AddUniqueDynamic(this, &UMerchantSellWidget::OnBuySellButtonClicked);
	}

	// Bind DoneButton click event (optional)
	if (DoneButton)
	{
		DoneButton->OnClicked.AddUniqueDynamic(this, &UMerchantSellWidget::OnDoneButtonClicked);
	}

	if (MerchantNameText)
	{
		MerchantNameText->SetText(FText::FromString(MerchantActor->GetMerchantName()));
	}

	Refresh();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::DeInitMerchantData()
{
	bTransactionPending = false;
	if (IInventoryPlayerInterface* Player = Cast<IInventoryPlayerInterface>(GetOwningPlayer()))
	{
		if (UCoinComponent* Coins = Player->GetCoinComponent())
			Coins->PurseDispatcher.RemoveDynamic(this, &UMerchantSellWidget::RefreshTransaction);
		if (UInventoryComponent* Inventory = Player->GetInventoryComponent())
			Inventory->FullInventoryDispatcher.RemoveDynamic(this, &UMerchantSellWidget::RefreshTransaction);
		if (UInventoryNetComponent* Net = Player->GetInventoryNetComponent())
			Net->OnMerchantRequestProcessed.RemoveAll(this);
		if (IEquipmentInterface* Equipment = Player->GetEquipmentForInventory())
		{
			if (UEquipmentComponent* Slots = Equipment->GetEquipmentComponent())
				Slots->EquipmentDispatcher.RemoveDynamic(this, &UMerchantSellWidget::RefreshTransaction);
		}
	}

	if (MerchantActor)
	{
		MerchantActor->GetMerchantDispatcher().RemoveDynamic(this, &UMerchantSellWidget::Refresh);
		if (UCoinComponent* CoinComponent = MerchantActor->GetCoinComponent())
			CoinComponent->PurseDispatcher.RemoveDynamic(this, &UMerchantSellWidget::RefreshTransaction);

		MerchantActor = nullptr;
	}

	ResetMerchantSessionState();

	// Unbind from item list selection changes
	if (ItemList)
	{
		ItemList->SelectionChangedDelegate.RemoveAll(this);
	}

	// Unbind button click events
	if (BuySellButton)
	{
		BuySellButton->OnClicked.RemoveAll(this);
	}

	if (DoneButton)
	{
		DoneButton->OnClicked.RemoveAll(this);
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::Refresh()
{
#if WITH_AUTOMATION_WORKER
	++RefreshCountForTests;
#endif

	if (!MerchantActor)
	{
		HideItemPreview();
		return;
	}

	if (MerchantPurse)
		MerchantPurse->Refresh();

	const int32 MerchantSelectionToRestore = MerchantMode == EMerchantWindowMode::Sell
		? SelectedItemId
		: 0;

	if (ItemList)
	{
		TGuardValue<bool> RefreshGuard(bRefreshingItemList, true);
		TArray<FMerchantItemDataStruct> Stock = GetStaticDataDisplayable();
		DynamicStartID = Stock.Num();
		Stock.Append(GetDynamicDataDisplayable());
		ItemList->RefreshStock(Stock);

		if (MerchantCanSell(MerchantSelectionToRestore))
		{
			ItemList->SelectItemByID(MerchantSelectionToRestore);
		}
	}

	RefreshTransaction();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::ResetSellData()
{
	LastQuotedMerchantItemId = INDEX_NONE;
	SelectedItemId = 0;
	MerchantBuyOriginSlot = EBagSlot::Unknown;
	MerchantBuyOriginTopLeft = -1;
	MerchantBuyOriginEquipmentSlot = EEquipmentSlot::Unknown;
	MerchantMode = EMerchantWindowMode::Sell;
	UpdateItemPreview();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::AssignSellData(int32 ItemID, int32 TopLeft, EBagSlot OriginBag)
{
	MerchantBuyOriginSlot = OriginBag;
	MerchantBuyOriginTopLeft = TopLeft;
	MerchantBuyOriginEquipmentSlot = EEquipmentSlot::Unknown;
	SelectedItemId = ItemID;
	MerchantMode = EMerchantWindowMode::Buy;
	PresentPlayerItemForSale();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::AssignEquippedSellData(int32 ItemID, EEquipmentSlot OriginEquipmentSlot)
{
	MerchantBuyOriginSlot = EBagSlot::Unknown;
	MerchantBuyOriginTopLeft = -1;
	MerchantBuyOriginEquipmentSlot = OriginEquipmentSlot;
	SelectedItemId = ItemID;
	MerchantMode = EMerchantWindowMode::Buy;
	PresentPlayerItemForSale();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::PresentPlayerItemForSale()
{
	// A reply to an earlier transaction must not clear a newly selected source.
	bSubmittedSale = false;
	UpdateItemPreview();

	if (ItemList)
	{
		TGuardValue<bool> SelectionGuard(bRefreshingItemList, true);
		ItemList->ClearSelection();
	}


	// Broadcast price quote for the item
	if (MerchantActor && SelectedItemId > 0)
	{
		// Check if merchant accepts this item type

		const UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(SelectedItemId, GetWorld());
		if (Item)
		{
			FText Reason;
			if (!MerchantActor->CanAcceptItemType(Item, Reason))
			{
				// Merchant doesn't accept this item type - notify and don't allow the sale
				OnMerchantRejectsItemType(MerchantActor->GetMerchantName(), Item->GetItemName());
				return;
			}

			const FCoinValue OfferPrice = GetSelectedItemPrice();
			if (OfferPrice.IsEmpty())
			{
				return;
			}

			OnMerchantOffersPriceQuote(MerchantActor->GetMerchantName(), Item->Name, OfferPrice);
		}
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::OnItemListSelectionChanged(int32 ItemID)
{
	if (bRefreshingItemList)
		return;

	const bool bRepeatedMerchantSelection = MerchantMode == EMerchantWindowMode::Sell &&
		SelectedItemId == ItemID && LastQuotedMerchantItemId == ItemID;

	bSubmittedSale = false;
	// Reset buy-specific data
	MerchantBuyOriginSlot = EBagSlot::Unknown;
	MerchantBuyOriginTopLeft = -1;
	MerchantBuyOriginEquipmentSlot = EEquipmentSlot::Unknown;

	// Update selected item
	SelectedItemId = ItemID;

	// Set mode to Sell (player buying from merchant)
	MerchantMode = EMerchantWindowMode::Sell;

	// Update the item preview
	UpdateItemPreview();

	// The authored list Blueprint still forwards the ListView selection alongside
	// the native handler. Both callbacks identify the same selected stock item;
	// retain the preview update but emit its chat quote only once.
	if (bRepeatedMerchantSelection)
		return;

	// Broadcast that merchant is offering this item for sale
	if (MerchantActor && ItemID > 0)
	{
		const UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(ItemID, GetWorld());
		if (Item)
		{
			const FCoinValue SalePrice = GetSelectedItemPrice();
			if (SalePrice.IsEmpty())
			{
				return;
			}

			LastQuotedMerchantItemId = ItemID;
			OnMerchantOffersItemForSale(MerchantActor->GetMerchantName(), Item->Name, SalePrice);
		}
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::OnNotEnoughPlayerMoney()
{
	OnNotEnoughPlayerMoneyDelegate.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::OnNotEnoughPlayerSpace()
{
	OnNotEnoughPlayerSpaceDelegate.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::OnNotEnoughMerchantMoney()
{
	OnNotEnoughMerchantMoneyDelegate.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::OnMerchantRejectsItemType(const FString& MerchantName, const FString& RefusedItemName)
{
	OnMerchantRejectsItemTypeDelegate.Broadcast(MerchantName, RefusedItemName);
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::OnMerchantOffersPriceQuote(const FString& MerchantName, const FString& ItemOfferName,
                                                     const FCoinValue& OfferPrice)
{
	OnMerchantOffersPriceQuoteDelegate.Broadcast(MerchantName, ItemOfferName, OfferPrice);
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::OnMerchantOffersItemForSale(const FString& MerchantName, const FString& ItemOfferName,
                                                       const FCoinValue& SalePrice)
{
#if WITH_AUTOMATION_WORKER
	++ItemOfferBroadcastCountForTests;
#endif
	OnMerchantOffersItemForSaleDelegate.Broadcast(MerchantName, ItemOfferName, SalePrice);
}

//----------------------------------------------------------------------------------------------------------------------
// IInventoryMerchantWindowInterface
//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::InitMerchantWindow_Implementation(AActor* NewMerchantActor)
{
	InitMerchantData(NewMerchantActor);
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::DeInitMerchantWindow_Implementation()
{
	DeInitMerchantData();
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::ShowMerchantWindow_Implementation()
{
	SetVisibility(ESlateVisibility::Visible);
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::HideMerchantWindow_Implementation()
{
	SetVisibility(ESlateVisibility::Hidden);
}

//----------------------------------------------------------------------------------------------------------------------

void UMerchantSellWidget::RefreshMerchantWindow_Implementation()
{
	Refresh();
}
