
#include "UI/BankWidget.h"
#include "Components/TextBlock.h"
#include "InventoryPlugin.h"

#include "Components/BankComponent.h"
#include "InventoryPlugin.h"
#include "Components/Button.h"
#include "InventoryPlugin.h"
#include "Interfaces/InventoryPlayerInterface.h"
#include "InventoryPlugin.h"
#include "UI/InventoryGridWidget.h"
#include "InventoryPlugin.h"
#include "UI/Currency/DynamicPurseWidget.h"
#include "InventoryPlugin.h"

//----------------------------------------------------------------------------------------------------------------------

void UBankWidget::NativeConstruct()
{
	Super::NativeConstruct();

	// Get the player controller interface
	IInventoryPlayerInterface* PlayerInterface = Cast<IInventoryPlayerInterface>(GetOwningPlayer());
	if (!PlayerInterface)
	{
		UE_LOG(LogInventoryPlugin, Error, TEXT("BankWidget::NativeConstruct - Failed to get InventoryPlayerInterface"));
		return;
	}

	// Initialize InventoryGrid with BankPool
	if (InventoryGrid)
	{
		// Use the owning player pawn as the actor owner for the bank grid
		AActor* OwnerActor = GetOwningPlayerPawn();
		if (!OwnerActor)
		{
			UE_LOG(LogInventoryPlugin, Warning, TEXT("BankWidget::NativeConstruct - No owning player pawn, using controller"));
			OwnerActor = GetOwningPlayer();
		}

		// Initialize with BankPool slot
		InventoryGrid->InitData(OwnerActor, EBagSlot::BankPool);
		UE_LOG(LogInventoryPlugin, Verbose, TEXT("BankWidget::NativeConstruct - Initialized InventoryGrid with BankPool"));
	}
	else
	{
		UE_LOG(LogInventoryPlugin, Error, TEXT("BankWidget::NativeConstruct - InventoryGrid is null (check BindWidget)"));
	}

	// Initialize DynamicPurse with bank coin component
	if (DynamicPurse)
	{
		UCoinComponent* BankCoin = PlayerInterface->GetBankCoin();
		if (BankCoin)
		{
			DynamicPurse->InitWidget(BankCoin);
			UE_LOG(LogInventoryPlugin, Verbose, TEXT("BankWidget::NativeConstruct - Initialized DynamicPurse with BankCoin"));
		}
		else
		{
			UE_LOG(LogInventoryPlugin, Warning, TEXT("BankWidget::NativeConstruct - GetBankCoin returned null"));
		}
	}
	else
	{
		UE_LOG(LogInventoryPlugin, Error, TEXT("BankWidget::NativeConstruct - DynamicPurse is null (check BindWidget)"));
	}

	// Bind button click events (optional buttons)
	if (ReorganiseButton)
	{
		ReorganiseButton->OnClicked.AddUniqueDynamic(this, &UBankWidget::OnReorganiseButtonClicked);
		if (UTextBlock* Label = Cast<UTextBlock>(ReorganiseButton->GetContent()))
			ReorganiseCaption = Label->GetText();

		if (UBankComponent* Bank = PlayerInterface->GetBankComponent())
			Bank->OnTransferStateChanged.AddUObject(this, &UBankWidget::UpdateReorganiseButton);
		UpdateReorganiseButton();
	}

	if (DoneButton)
	{
		DoneButton->OnClicked.AddDynamic(this, &UBankWidget::OnDoneButtonClicked);
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UBankWidget::NativeDestruct()
{
	IInventoryPlayerInterface* Player = Cast<IInventoryPlayerInterface>(GetOwningPlayer());
	if (UBankComponent* Bank = Player ? Player->GetBankComponent() : nullptr)
		Bank->OnTransferStateChanged.RemoveAll(this);

	if (DynamicPurse)
		DynamicPurse->InitWidget(nullptr);
	if (ReorganiseButton)
	{
		if (UTextBlock* Label = Cast<UTextBlock>(ReorganiseButton->GetContent()))
			Label->SetText(ReorganiseCaption);
	}

	// Clear any active timer
	if (ReorganiseTimerHandle.IsValid())
	{
		GetWorld()->GetTimerManager().ClearTimer(ReorganiseTimerHandle);
	}

	// Clean up inventory grid
	if (InventoryGrid)
	{
		InventoryGrid->DeInitData();
	}

	// Unbind button click events
	if (ReorganiseButton)
	{
		ReorganiseButton->OnClicked.RemoveAll(this);
	}

	if (DoneButton)
	{
		DoneButton->OnClicked.RemoveAll(this);
	}

	Super::NativeDestruct();
}

//----------------------------------------------------------------------------------------------------------------------

void UBankWidget::OnDoneButtonClicked()
{
	OnDoneClicked.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

void UBankWidget::ReorganizeContent()
{
	IInventoryPlayerInterface* Player = Cast<IInventoryPlayerInterface>(GetOwningPlayer());
	UBankComponent* Bank = Player ? Player->GetBankComponent() : nullptr;
	if (!Bank || Player->GetTransactionBoolean() || GetWorld()->GetTimeSeconds() < ReorganiseReadyAt)
		return;

	ReorganiseReadyAt = GetWorld()->GetTimeSeconds() + FMath::Max(ReorganiseDelay, UBankComponent::ReorganizeDelay);
	Bank->Reorganize();
	UpdateReorganiseButton();
}

//----------------------------------------------------------------------------------------------------------------------

void UBankWidget::OnReorganiseButtonClicked()
{
	ReorganizeContent();
}

//----------------------------------------------------------------------------------------------------------------------

void UBankWidget::UpdateReorganiseButton()
{
	if (!ReorganiseButton || !GetWorld())
		return;

	IInventoryPlayerInterface* Player = Cast<IInventoryPlayerInterface>(GetOwningPlayer());
	const double Remaining = ReorganiseReadyAt - GetWorld()->GetTimeSeconds();
	ReorganiseButton->SetIsEnabled(Player && !Player->GetTransactionBoolean() && Remaining <= 0.0);

	if (UTextBlock* Label = Cast<UTextBlock>(ReorganiseButton->GetContent()))
	{
		const FText Caption = Remaining > 0.0
			? FText::Format(NSLOCTEXT("Inventory", "ReorganizeCountdown", "{0} ({1})"), ReorganiseCaption,
				FMath::CeilToInt(Remaining))
			: ReorganiseCaption;
		Label->SetText(Caption);
	}

	if (Remaining > 0.0)
	{
		GetWorld()->GetTimerManager().SetTimer(ReorganiseTimerHandle, this, &UBankWidget::UpdateReorganiseButton,
			FMath::Min(1.f, static_cast<float>(Remaining)), false);
	}
}

