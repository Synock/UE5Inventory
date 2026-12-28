#include "UI/PendingDeliveryWidget.h"

#include "InventoryUtilities.h"
#include "TimerManager.h"
#include "Components/Button.h"
#include "Components/InventoryDeliveryComponent.h"
#include "Components/InventoryNetComponent.h"
#include "Components/PanelWidget.h"
#include "Components/TextBlock.h"
#include "Interfaces/InventoryPlayerInterface.h"
#include "Items/InventoryItemBase.h"
#include "UI/PendingDeliverySlotWidget.h"
#include "SlateOptMacros.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

TSharedRef<SWidget> UPendingDeliveryWidget::RebuildWidget()
{
	if (GetClass() != StaticClass())
		return Super::RebuildWidget();

	return SNew(SBorder)
		.Padding(8.0f)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
			[
				SNew(STextBlock).Text(FText::FromString(TEXT("Pending Deliveries")))
			]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(STextBlock).Text_Lambda([this]() { return GetNativeItemText(); })
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f)
			[
				SNew(STextBlock).Text_Lambda([this]() { return GetNativeCountText(); })
			]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 4.0f, 0.0f)
				[
					SNew(SButton).Text(FText::FromString(TEXT("Claim")))
					.OnClicked_UObject(this, &UPendingDeliveryWidget::HandleNativeClaim)
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SButton).Text(FText::FromString(TEXT("Claim All That Fit")))
					.OnClicked_UObject(this, &UPendingDeliveryWidget::HandleNativeClaimAll)
				]
			]
		];
}

void UPendingDeliveryWidget::ConfigureBrowser(UTextBlock* NameLabel, UTextBlock* SourceLabel, UTextBlock* CountLabel,
	UButton* Previous, UButton* Next, UWidget* Ornament)
{
	ItemNameText = NameLabel;
	SourceText = SourceLabel;
	QueueCountText = CountLabel;
	PreviousButton = Previous;
	NextButton = Next;
	SingleOrnament = Ornament;
	PreviousButton->OnClicked.AddUniqueDynamic(this, &UPendingDeliveryWidget::PreviousDelivery);
	NextButton->OnClicked.AddUniqueDynamic(this, &UPendingDeliveryWidget::NextDelivery);
}

//----------------------------------------------------------------------------------------------------------------------

void UPendingDeliveryWidget::NativeConstruct()
{
	Super::NativeConstruct();
	if (ClaimButton)
		ClaimButton->OnClicked.AddUniqueDynamic(this, &UPendingDeliveryWidget::ClaimFirst);
	if (ClaimAllButton)
		ClaimAllButton->OnClicked.AddUniqueDynamic(this, &UPendingDeliveryWidget::ClaimAll);

	Refresh();
}

//----------------------------------------------------------------------------------------------------------------------

void UPendingDeliveryWidget::NativeDestruct()
{
	if (DeliveryComponent)
		DeliveryComponent->DeliveriesChanged.RemoveDynamic(this, &UPendingDeliveryWidget::Refresh);
	if (Net)
		Net->DeliveryClaimChanged.RemoveAll(this);
	if (GetWorld())
		GetWorld()->GetTimerManager().ClearTimer(NoticeTimer);

	NoticeId.Invalidate();
	DeliveryComponent = nullptr;
	Net = nullptr;
	Super::NativeDestruct();
}

//----------------------------------------------------------------------------------------------------------------------

void UPendingDeliveryWidget::Refresh()
{
	if (IInventoryPlayerInterface* Player = Cast<IInventoryPlayerInterface>(GetOwningPlayer()))
	{
		if (!DeliveryComponent)
		{
			DeliveryComponent = Player->GetInventoryDeliveryComponent();
			if (DeliveryComponent)
				DeliveryComponent->DeliveriesChanged.AddUniqueDynamic(this, &UPendingDeliveryWidget::Refresh);
		}
		if (!Net)
		{
			Net = Player->GetInventoryNetComponent();
			if (Net)
				Net->DeliveryClaimChanged.AddUObject(this, &UPendingDeliveryWidget::OnClaimStatus);
		}
	}

	const int32 OldIndex = OrderedIds.IndexOfByKey(SelectedId);
	OrderedIds = DeliveryComponent ? DeliveryComponent->GetOrderedDeliveryIds() : TArray<FGuid>();
	if (OrderedIds.IsEmpty())
	{
		SelectedId.Invalidate();
		if (PendingItemSlot)
			PendingItemSlot->ClearDelivery();
		SetVisibility(ESlateVisibility::Collapsed);
		return;
	}

	if (OrderedIds.Contains(NoticeId))
		SelectedId = NoticeId;
	else if (!OrderedIds.Contains(SelectedId))
		SelectedId = OrderedIds[FMath::Clamp(OldIndex, 0, OrderedIds.Num() - 1)];

	ShowSelection();
	SetVisibility(ESlateVisibility::Visible);
}

//----------------------------------------------------------------------------------------------------------------------

static FText DeliverySource(EInventoryDeliveryReason Reason)
{
	switch (Reason)
	{
	case EInventoryDeliveryReason::TradeReturn:
		return FText::FromString(TEXT("Returned from trade"));
	case EInventoryDeliveryReason::StagingReturn:
		return FText::FromString(TEXT("Returned from Give"));
	case EInventoryDeliveryReason::EquipmentReturn:
		return FText::FromString(TEXT("Returned equipment"));
	case EInventoryDeliveryReason::Reward:
		return FText::FromString(TEXT("Reward"));
	case EInventoryDeliveryReason::ScriptedGrant:
		return FText::FromString(TEXT("Granted item"));
	default:
		return FText::FromString(TEXT("Pending delivery"));
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UPendingDeliveryWidget::ShowSelection()
{
	const FPendingInventoryDelivery* Delivery = DeliveryComponent ? DeliveryComponent->FindDelivery(SelectedId) : nullptr;
	if (!Delivery)
		return;

	const int32 Index = OrderedIds.IndexOfByKey(SelectedId);
	const int32 Count = OrderedIds.Num();
	const bool bBusy = Net && Net->IsDeliveryClaimPending();
	const auto Multiple = Count > 1 ? ESlateVisibility::Visible : ESlateVisibility::Collapsed;
	if (PreviousButton && NextButton)
	{
		if (UPanelWidget* PreviousBox = PreviousButton->GetParent())
			PreviousBox->SetVisibility(Multiple);
		PreviousButton->SetIsEnabled(!bBusy && Index > 0);
		if (UPanelWidget* NextBox = NextButton->GetParent())
			NextBox->SetVisibility(Multiple);
		NextButton->SetIsEnabled(!bBusy && Index + 1 < Count);
	}
	if (SingleOrnament)
		SingleOrnament->SetVisibility(Count > 1 ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
	if (QueueCountText)
	{
		QueueCountText->SetVisibility(Multiple);
		QueueCountText->SetText(FText::Format(FText::FromString(TEXT("{0} of {1}")), Index + 1, Count));
	}
	if (ItemNameText)
	{
		const FText Name = GetNativeItemText();
		ItemNameText->SetText(Name);
		ItemNameText->SetToolTipText(Name);
	}
	if (SourceText)
	{
		const bool bNotice = NoticeId == SelectedId && !bBusy;
		FText Description = DeliverySource(Delivery->Reason);
		if (bBusy)
			Description = FText::FromString(TEXT("Claiming…"));
		else if (bNotice)
			Description = Notice;

		SourceText->SetText(Description);
		SourceText->SetColorAndOpacity(FSlateColor(FLinearColor::FromSRGBColor(
			bNotice ? FColor(255, 192, 83) : FColor(225, 172, 115))));
	}
	if (PendingItemSlot)
	{
		if (PendingItemSlot->GetDeliveryId() != SelectedId)
			PendingItemSlot->InitializeDelivery(*Delivery, GetOwningPlayer());
		PendingItemSlot->SetIsEnabled(!bBusy);
	}
	if (ClaimButton)
		ClaimButton->SetIsEnabled(!bBusy);
	if (ClaimAllButton)
	{
		ClaimAllButton->SetVisibility(Multiple);
		ClaimAllButton->SetIsEnabled(!bBusy);
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UPendingDeliveryWidget::OnClaimStatus(EDeliveryClaimStatus Status, FGuid DeliveryId)
{
	NoticeId.Invalidate();
	switch (Status)
	{
	case EDeliveryClaimStatus::NoRoom:
		Notice = FText::FromString(TEXT("Not enough bag space."));
		break;
	case EDeliveryClaimStatus::InvalidDestination:
		Notice = FText::FromString(TEXT("Cannot place it there."));
		break;
	case EDeliveryClaimStatus::Retry:
		Notice = FText::FromString(TEXT("Please try again."));
		break;
	case EDeliveryClaimStatus::Resync:
		Notice = FText::FromString(TEXT("Relog to recover item."));
		break;
	case EDeliveryClaimStatus::ReturnRequired:
		Notice = FText::FromString(TEXT("Claim this return first."));
		break;
	default:
		ShowSelection();
		return;
	}

	NoticeId = DeliveryId.IsValid() ? DeliveryId : SelectedId;
	if (GetWorld())
		GetWorld()->GetTimerManager().SetTimer(NoticeTimer, this, &UPendingDeliveryWidget::ClearNotice, 3.f, false);
	Refresh();
}

//----------------------------------------------------------------------------------------------------------------------

void UPendingDeliveryWidget::ClearNotice()
{
	NoticeId.Invalidate();
	ShowSelection();
}

//----------------------------------------------------------------------------------------------------------------------

void UPendingDeliveryWidget::PreviousDelivery()
{
	const int32 Index = OrderedIds.IndexOfByKey(SelectedId);
	if (Index > 0 && (!Net || !Net->IsDeliveryClaimPending()))
	{
		SelectedId = OrderedIds[Index - 1];
		ClearNotice();
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UPendingDeliveryWidget::NextDelivery()
{
	const int32 Index = OrderedIds.IndexOfByKey(SelectedId);
	if (OrderedIds.IsValidIndex(Index + 1) && (!Net || !Net->IsDeliveryClaimPending()))
	{
		SelectedId = OrderedIds[Index + 1];
		ClearNotice();
	}
}

//----------------------------------------------------------------------------------------------------------------------

FReply UPendingDeliveryWidget::NativeOnMouseWheel(const FGeometry& Geometry, const FPointerEvent& Event)
{
	if (!PreviousButton || OrderedIds.Num() < 2 || Event.GetWheelDelta() == 0.f)
		return Super::NativeOnMouseWheel(Geometry, Event);

	if (Event.GetWheelDelta() > 0.f)
		PreviousDelivery();
	else
		NextDelivery();

	return FReply::Handled();
}

//----------------------------------------------------------------------------------------------------------------------

void UPendingDeliveryWidget::ClaimFirst()
{
	if (Net)
		Net->RequestPendingDelivery(SelectedId);
}

//----------------------------------------------------------------------------------------------------------------------

void UPendingDeliveryWidget::ClaimAll()
{
	if (Net)
		Net->RequestAllPendingDeliveries();
}

//----------------------------------------------------------------------------------------------------------------------

FText UPendingDeliveryWidget::GetNativeItemText() const
{
	const FPendingInventoryDelivery* Delivery = DeliveryComponent ? DeliveryComponent->FindDelivery(SelectedId) : nullptr;
	if (!Delivery)
		return FText::GetEmpty();

	const UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(Delivery->ItemID, GetWorld());
	return Item ? FText::FromString(Item->Name) : FText::FromString(TEXT("Unknown item"));
}

//----------------------------------------------------------------------------------------------------------------------

FText UPendingDeliveryWidget::GetNativeCountText() const
{
	return FText::Format(FText::FromString(TEXT("{0} waiting")),
		FText::AsNumber(DeliveryComponent ? DeliveryComponent->GetPendingDeliveryCount() : 0));
}

FReply UPendingDeliveryWidget::HandleNativeClaim()
{
	ClaimFirst();
	return FReply::Handled();
}

FReply UPendingDeliveryWidget::HandleNativeClaimAll()
{
	ClaimAll();
	return FReply::Handled();
}
