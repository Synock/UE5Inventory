#include "UI/Currency/CurrencyWidget.h"
#include "Blueprint/DragDropOperation.h"
#include "Interfaces/InventoryGameInstanceInterface.h"
#include "Interfaces/InventoryHUDInterface.h"
#include "Interfaces/InventoryPlayerInterface.h"
#include "UI/Currency/CurrencyFloatingItem.h"

//----------------------------------------------------------------------------------------------------------------------

void UCurrencyWidget::NativePreConstruct()
{
	Super::NativePreConstruct();

	// Update icon based on current currency type (shows in editor preview)
	UpdateCurrencyIcon();
}

//----------------------------------------------------------------------------------------------------------------------

void UCurrencyWidget::UpdateCurrencyIcon()
{
	if (!CurrencyIcon)
		return;

	// Try to get texture from GameInstance based on currency type
	UTexture2D* IconTexture = nullptr;

	if (UGameInstance* GameInstance = GetGameInstance())
	{
		if (IInventoryGameInstanceInterface* GameInstanceInterface = Cast<IInventoryGameInstanceInterface>(GameInstance))
		{
			// Get the appropriate texture based on currency type
			switch (CurrencyType)
			{
			case ECurrencyType::Copper:
				IconTexture = GameInstanceInterface->GetCopperCoinIconTexture();
				break;
			case ECurrencyType::Silver:
				IconTexture = GameInstanceInterface->GetSilverCoinIconTexture();
				break;
			case ECurrencyType::Gold:
				IconTexture = GameInstanceInterface->GetGoldCoinIconTexture();
				break;
			case ECurrencyType::Platinum:
				IconTexture = GameInstanceInterface->GetPlatinumCoinIconTexture();
				break;
			}
		}
	}

	// Apply the texture if found
	if (IconTexture)
	{
		CurrencyIcon->SetBrushFromTexture(IconTexture);
		CurrencyIcon->SetVisibility(ESlateVisibility::Visible);
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UCurrencyWidget::ShowBalance(const FSlateFontInfo& Font, FLinearColor Color)
{
	if (!CurrencyText)
		return;

	bShowBalance = true;
	BalanceColor = Color;
	CurrencyText->SetFont(Font);
	CurrencyText->SetColorAndOpacity(Color);
	Refresh();
}

//----------------------------------------------------------------------------------------------------------------------

bool UCurrencyWidget::NativeOnDrop(const FGeometry& Geometry, const FDragDropEvent& Event, UDragDropOperation* Operation)
{
	auto* Dragged = Operation ? Cast<UCurrencyFloatingItem>(Operation->Payload) : nullptr;
	auto* Player = Cast<IInventoryPlayerInterface>(GetOwningPlayer());
	auto* HUD = Player ? Player->GetInventoryHUDInterface() : nullptr;
	if (Dragged && HUD)
	{
		const ECurrencyType From = Dragged->GetCurrencyType();
		const ECurrencyType To = GetDropCurrency(From);
		if (HUD->OpenCoinTransfer(Dragged->GetCoinOrigin(), CoinComponent, From, To))
			return true;
	}

	return Super::NativeOnDrop(Geometry, Event, Operation);
}

//----------------------------------------------------------------------------------------------------------------------

void UCurrencyWidget::NativeOnMouseEnter(const FGeometry& Geometry, const FPointerEvent& Event)
{
	Super::NativeOnMouseEnter(Geometry, Event);
	if (bShowBalance && CurrencyText)
		CurrencyText->SetColorAndOpacity(FLinearColor::White);
}

//----------------------------------------------------------------------------------------------------------------------

void UCurrencyWidget::NativeOnMouseLeave(const FPointerEvent& Event)
{
	Super::NativeOnMouseLeave(Event);
	if (bShowBalance && CurrencyText)
		CurrencyText->SetColorAndOpacity(BalanceColor);
}

//----------------------------------------------------------------------------------------------------------------------

void UCurrencyWidget::Refresh()
{
	if (CurrencyText)
	{
		const FText ExactAmount = FText::AsNumber(CoinAmount);
		if (bShowBalance && CoinAmount >= 100000)
		{
			// Keep the full amount in the tooltip when it no longer fits beside the coin.
			int32 Unit = 1000;
			const TCHAR* Suffix = TEXT("K");
			if (CoinAmount >= 1000000000)
			{
				Unit = 1000000000;
				Suffix = TEXT("B");
			}
			else if (CoinAmount >= 1000000)
			{
				Unit = 1000000;
				Suffix = TEXT("M");
			}

			const int32 Tenths = CoinAmount % Unit / (Unit / 10);
			CurrencyText->SetText(FText::FromString(FString::Printf(TEXT("%d.%d%s"), CoinAmount / Unit, Tenths, Suffix)));
		}
		else
		{
			CurrencyText->SetText(ExactAmount);
		}
		if (bShowBalance)
		{
			const FText Name = StaticEnum<ECurrencyType>()->GetDisplayNameTextByValue(static_cast<int64>(CurrencyType));
			SetToolTipText(FText::Format(NSLOCTEXT("Inventory", "CoinBalance", "{0} {1}"), ExactAmount, Name));
		}
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UCurrencyWidget::UpdateCoinValue(int32 NewCoinAmount)
{
	CoinAmount = NewCoinAmount;
	Refresh();
}

//----------------------------------------------------------------------------------------------------------------------

void UCurrencyWidget::SetCurrencyType(ECurrencyType NewCurrencyType)
{
	CurrencyType = NewCurrencyType;
	UpdateCurrencyIcon();
}

//----------------------------------------------------------------------------------------------------------------------

void UCurrencyWidget::SetupCoinComponent(UCoinComponent* OriginCoinComponent, bool AllowForCurrencyChangeState)
{
	CoinComponent = OriginCoinComponent;
	AllowForCurrencyChange = AllowForCurrencyChangeState;
}

//----------------------------------------------------------------------------------------------------------------------

