#include "UI/TradeWidget.h"
#include "UI/TradeSlotWidget.h"
#include "UI/PurseWidget.h"
#include "UI/Currency/DynamicPurseWidget.h"
#include "Components/TradeComponent.h"
#include "Interfaces/InventoryPlayerInterface.h"
#include "Interfaces/TradeInterface.h"
#include "InventoryUtilities.h"
#include "GameFramework/PlayerController.h"
#include "Interfaces/InventoryInterface.h"


void UTradeWidget::NativeConstruct()
{
	Super::NativeConstruct();

	// Unbind any existing callbacks before binding to prevent duplicates
	// This can happen if the widget is reused without being destroyed
	if (AcceptButton)
	{
		AcceptButton->OnClicked.RemoveAll(this);
		AcceptButton->OnClicked.AddDynamic(this, &UTradeWidget::OnAcceptButtonClicked);
	}

	if (CancelButton)
	{
		CancelButton->OnClicked.RemoveAll(this);
		CancelButton->OnClicked.AddDynamic(this, &UTradeWidget::OnCancelButtonClicked);
	}

	for (int32 Index = 0; Index < 8; ++Index)
	{
		if (auto* Local = GetOurSlot(Index))
			Local->InitializeSlot(Index, true);
		if (auto* Partner = GetTheirSlot(Index))
			Partner->InitializeSlot(Index, false);
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeWidget::NativeDestruct()
{
	CloseTrade();
	Super::NativeDestruct();
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeWidget::InitializeTrade(UTradeComponent* InTradeComponent)
{
	if (!InTradeComponent)
		return;

	// Clear any existing trade state first to prevent stale icons
	CloseTrade();

	TradeComponent = InTradeComponent;
	TradeComponent->OnTradeStateChanged.AddDynamic(this, &UTradeWidget::OnTradeStateChanged);
	TradeComponent->OnOurItemsChanged.AddDynamic(this, &UTradeWidget::OnOurItemsChanged);
	TradeComponent->OnTheirItemsChanged.AddDynamic(this, &UTradeWidget::OnTheirItemsChanged);
	TradeComponent->OnOurCoinChanged.AddDynamic(this, &UTradeWidget::OnOurCoinChanged);
	TradeComponent->OnTheirCoinChanged.AddDynamic(this, &UTradeWidget::OnTheirCoinChanged);
	TradeComponent->OnAcceptanceChanged.AddDynamic(this, &UTradeWidget::OnAcceptanceChanged);

	// Initialize our coin display widget with the coin component (allows automatic updates and UI manipulation)
	if (OurCoinOffer && TradeComponent->GetOurCoinComponent())
	{
		OurCoinOffer->InitWidget(TradeComponent->GetOurCoinComponent());
	}

	// Initial refresh
	RefreshOurOffer();
	RefreshTheirOffer();
	RefreshAcceptanceState();
	RefreshStatusText();
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeWidget::CloseTrade()
{
	if (TradeComponent)
	{
		TradeComponent->OnTradeStateChanged.RemoveAll(this);
		TradeComponent->OnOurItemsChanged.RemoveAll(this);
		TradeComponent->OnTheirItemsChanged.RemoveAll(this);
		TradeComponent->OnOurCoinChanged.RemoveAll(this);
		TradeComponent->OnTheirCoinChanged.RemoveAll(this);
		TradeComponent->OnAcceptanceChanged.RemoveAll(this);
		TradeComponent = nullptr;
	}

	// Clear all item slots to prevent stale icons from showing on next trade
	for (int32 i = 0; i < 8; ++i)
	{
		UTradeSlotWidget* OurSlot = GetOurSlot(i);
		if (OurSlot)
		{
			OurSlot->ClearSlot();
		}

		UTradeSlotWidget* TheirSlot = GetTheirSlot(i);
		if (TheirSlot)
		{
			TheirSlot->ClearSlot();
		}
	}

	// Clear coin displays
	if (OurCoinOffer)
	{
		// This widget is client-side; detach and clear its display without attempting
		// to mutate the server-authoritative trade-offer purse.
		OurCoinOffer->InitWidget(nullptr);
	}

	if (TheirCoinOffer)
	{
		TheirCoinOffer->SetCoinValue(FCoinValue());
	}

	// Reset acceptance indicators
	if (OurAcceptedText)
	{
		OurAcceptedText->SetVisibility(ESlateVisibility::Hidden);
	}
	if (OurAcceptedIcon)
	{
		OurAcceptedIcon->SetVisibility(ESlateVisibility::Hidden);
	}
	if (TheirAcceptedText)
	{
		TheirAcceptedText->SetVisibility(ESlateVisibility::Hidden);
	}
	if (TheirAcceptedIcon)
	{
		TheirAcceptedIcon->SetVisibility(ESlateVisibility::Hidden);
	}

	// Reset status text
	if (StatusText)
	{
		StatusText->SetText(FText::GetEmpty());
	}

	if (OurNameText)
		OurNameText->SetText(FText::GetEmpty());
	if (TheirNameText)
		TheirNameText->SetText(FText::GetEmpty());
}

//----------------------------------------------------------------------------------------------------------------------
// Button Callbacks
//----------------------------------------------------------------------------------------------------------------------

void UTradeWidget::OnAcceptButtonClicked()
{
	if (!TradeComponent)
		return;

	APlayerController* PC = GetOwningPlayer();
	if (!PC)
		return;

	// Use inventoryinterface which has the RPC methods
	IInventoryPlayerInterface* Inventory = Cast<IInventoryPlayerInterface>(PC);
	if (!Inventory)
		return;

	// Toggle acceptance using the wrapper function
	bool bCurrentAcceptance = TradeComponent->HaveWeAccepted();
	Inventory->PlayerToggleTradeAcceptance(!bCurrentAcceptance);
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeWidget::OnCancelButtonClicked()
{
	if (!TradeComponent)
		return;

	APlayerController* PC = GetOwningPlayer();
	if (!PC)
		return;

	// Use inventory interface to cancel trade
	IInventoryPlayerInterface* Inventory = Cast<IInventoryPlayerInterface>(PC);
	if (!Inventory)
		return;

	Inventory->PlayerCancelTrade();
}

//----------------------------------------------------------------------------------------------------------------------
// Delegate Handlers
//----------------------------------------------------------------------------------------------------------------------

void UTradeWidget::OnTradeStateChanged()
{
	if (!TradeComponent || !TradeComponent->IsTrading())
	{
		CloseTrade();
		return;
	}

	RefreshTheirOffer();
	RefreshAcceptanceState();
	RefreshStatusText();
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeWidget::OnOurItemsChanged()
{
	RefreshOurOffer();
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeWidget::OnTheirItemsChanged()
{
	RefreshTheirOffer();
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeWidget::OnOurCoinChanged()
{
	RefreshOurOffer();
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeWidget::OnTheirCoinChanged()
{
	RefreshTheirOffer();
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeWidget::OnAcceptanceChanged()
{
	RefreshAcceptanceState();
	RefreshStatusText();
}

//----------------------------------------------------------------------------------------------------------------------
// Refresh Functions
//----------------------------------------------------------------------------------------------------------------------

void UTradeWidget::RefreshOurOffer()
{
	if (!TradeComponent)
		return;

	const FTradeOffer& OurOffer = TradeComponent->GetOurOffer();

	// Update item slots
	for (int32 i = 0; i < 8; ++i)
	{
		UTradeSlotWidget* TradeSlot = GetOurSlot(i);
		if (!TradeSlot)
			continue;

		if (i < OurOffer.Items.Num())
		{
			// Get the actual item data from the ID
			const UInventoryItemBase* ItemData = UInventoryUtilities::GetItemFromID(
				OurOffer.Items[i].ItemID, GetWorld());

			// Pass source information for drag-drop support
			TradeSlot->SetTradeItem(
				ItemData,
				GetOwningPlayer(),
				OurOffer.Items[i].SourceBagSlot,
				OurOffer.Items[i].SourceTopLeft,
				OurOffer.Items[i].Durability
			);
		}
		else
		{
			TradeSlot->ClearSlot();
		}
	}

	// Coin display automatically updates via OurCoinOffer component binding
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeWidget::RefreshTheirOffer()
{
	if (!TradeComponent)
		return;

	const FTradeOffer& TheirOffer = TradeComponent->GetTheirOffer();

	// Update item slots
	for (int32 i = 0; i < 8; ++i)
	{
		UTradeSlotWidget* TradeSlot = GetTheirSlot(i);
		if (!TradeSlot)
			continue;

		if (i < TheirOffer.Items.Num())
		{
			// Get the actual item data from the ID
			const UInventoryItemBase* ItemData = UInventoryUtilities::GetItemFromID(
				TheirOffer.Items[i].ItemID, GetWorld());

			AActor* PartnerOwner = TradeComponent->GetTradePartner();
			TradeSlot->SetTradeItem(ItemData, PartnerOwner, EBagSlot::Unknown, INDEX_NONE, TheirOffer.Items[i].Durability);
		}
		else
		{
			TradeSlot->ClearSlot();
		}
	}

	// Update coin display
	if (TheirCoinOffer)
	{
		TheirCoinOffer->SetCoinValue(TradeComponent->GetTheirCoinOffer());
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeWidget::RefreshAcceptanceState()
{
	if (!TradeComponent)
		return;

	bool bWeAccepted = TradeComponent->HaveWeAccepted();
	bool bTheyAccepted = TradeComponent->HaveTheyAccepted();

	// Update our acceptance indicator
	if (OurAcceptedText)
	{
		OurAcceptedText->SetVisibility(bWeAccepted ? ESlateVisibility::Visible : ESlateVisibility::Hidden);
	}
	if (OurAcceptedIcon)
	{
		OurAcceptedIcon->SetVisibility(bWeAccepted ? ESlateVisibility::Visible : ESlateVisibility::Hidden);
	}

	// Update their acceptance indicator
	if (TheirAcceptedText)
	{
		TheirAcceptedText->SetVisibility(bTheyAccepted ? ESlateVisibility::Visible : ESlateVisibility::Hidden);
	}
	if (TheirAcceptedIcon)
	{
		TheirAcceptedIcon->SetVisibility(bTheyAccepted ? ESlateVisibility::Visible : ESlateVisibility::Hidden);
	}

	// Update accept button text
	if (AcceptButtonText)
	{
		FString ButtonText = bWeAccepted ? TEXT("Withdraw acceptance") : TEXT("Accept");
		AcceptButtonText->SetText(FText::FromString(ButtonText));
	}

	// Disable accept button if both accepted (trade will execute)
	if (AcceptButton)
	{
		const bool bHasOffer = !TradeComponent->GetOurOffer().IsEmpty() || !TradeComponent->GetTheirOffer().IsEmpty();
		AcceptButton->SetIsEnabled(TradeComponent->GetTradePartner() && TradeComponent->GetOfferRevision().IsValid() &&
			bHasOffer && !TradeComponent->BothAccepted());
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeWidget::RefreshStatusText()
{
	if (!TradeComponent)
		return;

	const auto* Trader = Cast<ITradeInterface>(GetOwningPlayer());
	const auto* Partner = Cast<IInventoryInterface>(TradeComponent->GetTradePartner());
	if (OurNameText)
		OurNameText->SetText(FText::FromString(Trader ? Trader->GetTraderName() : TEXT("You")));
	if (TheirNameText)
		TheirNameText->SetText(FText::FromString(Partner ? Partner->GetInventoryOwnerName() : TEXT("Trader")));

	const FString Name = TheirNameText ? TheirNameText->GetText().ToString() : TEXT("The other player");

	FString Message = TradeComponent->GetReviewError();
	if (Message.IsEmpty())
	{
		if (TradeComponent->BothAccepted())
			Message = TEXT("Completing trade…");
		else if (TradeComponent->HaveWeAccepted())
			Message = FString::Printf(TEXT("Waiting for %s to accept."), *Name);
		else if (TradeComponent->HaveTheyAccepted())
			Message = Name + TEXT(" has accepted. Check both offers.");
		else
			Message = TEXT("Review both offers before accepting.");
	}
	const FText Status = FText::FromString(Message);
	if (StatusText)
		StatusText->SetText(Status);
	OnTradeReview.ExecuteIfBound(TradeComponent, Status);
}

//----------------------------------------------------------------------------------------------------------------------

// Helper Functions
//----------------------------------------------------------------------------------------------------------------------

UTradeSlotWidget* UTradeWidget::GetOurSlot(int32 Index)
{
	switch (Index)
	{
	case 0: return OurSlot0;
	case 1: return OurSlot1;
	case 2: return OurSlot2;
	case 3: return OurSlot3;
	case 4: return OurSlot4;
	case 5: return OurSlot5;
	case 6: return OurSlot6;
	case 7: return OurSlot7;
	default: return nullptr;
	}
}

//----------------------------------------------------------------------------------------------------------------------

UTradeSlotWidget* UTradeWidget::GetTheirSlot(int32 Index)
{
	switch (Index)
	{
	case 0: return TheirSlot0;
	case 1: return TheirSlot1;
	case 2: return TheirSlot2;
	case 3: return TheirSlot3;
	case 4: return TheirSlot4;
	case 5: return TheirSlot5;
	case 6: return TheirSlot6;
	case 7: return TheirSlot7;
	default: return nullptr;
	}
}

//----------------------------------------------------------------------------------------------------------------------

IInventoryPlayerInterface* UTradeWidget::GetInventoryInterface() const
{
	APlayerController* PC = GetOwningPlayer();
	return Cast<IInventoryPlayerInterface>(PC);
}
