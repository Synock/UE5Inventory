#include "Components/TradeComponent.h"
#include "Components/TradeReturnRouting.h"

#include "InventoryPlugin.h"
#include "InventoryUtilities.h"
#include "Interfaces/InventoryPlayerInterface.h"
#include "Interfaces/InventoryInterface.h"
#include "Interfaces/InventoryHUDInterface.h"
#include "Interfaces/TradeInterface.h"
#include "Components/CoinComponent.h"
#include "Components/InventoryComponent.h"
#include "Components/InventoryDeliveryComponent.h"
#include "Components/SphereComponent.h"
#include "GameFramework/Character.h"
#include "Net/UnrealNetwork.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"

UTradeComponent::UTradeComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetIsReplicatedByDefault(true);

	// Create coin component for our offer (allows direct UI manipulation)
	OurCoinOffer = CreateDefaultSubobject<UCoinComponent>(TEXT("OurCoinOffer"));
	if (OurCoinOffer)
	{
		OurCoinOffer->SetIsReplicated(true);
	}

	// Create sphere component for distance detection (not created as subobject, created dynamically)
	TradeRangeSphere = nullptr;
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeComponent::BeginPlay()
{
	Super::BeginPlay();

	// Bind to our coin offer changes so we can update partner when coins change
	if (OurCoinOffer)
	{
		OurCoinOffer->PurseDispatcher_Server.AddUniqueDynamic(this, &UTradeComponent::OnOurCoinOfferChanged);
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	// If player disconnects while trading, safely cancel the trade and return items
	if (GetOwner()->HasAuthority() && bIsTrading)
	{
		UE_LOG(LogInventoryPlugin, Warning, TEXT("TradeComponent: Player disconnected during trade, cancelling and returning items"));
		CancelTrade();
	}

	Super::EndPlay(EndPlayReason);
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	// Only replicate to owner - trade state is private to each participant
	DOREPLIFETIME_CONDITION(UTradeComponent, OfferRevision, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(UTradeComponent, ReviewError, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(UTradeComponent, TradePartner, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(UTradeComponent, OurOffer, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(UTradeComponent, TheirOffer, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(UTradeComponent, bIsTrading, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(UTradeComponent, OurCoinOffer, COND_OwnerOnly);
}

//----------------------------------------------------------------------------------------------------------------------
// Replication Callbacks
//----------------------------------------------------------------------------------------------------------------------

void UTradeComponent::OnRep_TradePartner()
{
	OnTradeStateChanged.Broadcast();
	// UI is driven by OnRep_IsTrading — no UI calls here to avoid replication race conditions.
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeComponent::OnRep_OurOffer()
{
	OnOurItemsChanged.Broadcast();
	OnOurCoinChanged.Broadcast();
	OnAcceptanceChanged.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeComponent::OnRep_TheirOffer()
{
	OnTheirItemsChanged.Broadcast();
	OnTheirCoinChanged.Broadcast();
	OnAcceptanceChanged.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeComponent::OnRep_IsTrading()
{
	OnTradeStateChanged.Broadcast();

	APlayerController* PC = Cast<APlayerController>(GetOwner());
	if (!PC)
		return;

	IInventoryPlayerInterface* PlayerInterface = Cast<IInventoryPlayerInterface>(PC);
	if (!PlayerInterface)
		return;

	IInventoryHUDInterface* HUDInterface = PlayerInterface->GetInventoryHUDInterface();
	if (!HUDInterface)
		return;

	UObject* HUDObject = PlayerInterface->GetInventoryHUDObject();
	if (bIsTrading)
		HUDInterface->Execute_OpenTradeWindow(HUDObject);
	else
		HUDInterface->Execute_CloseTradeWindow(HUDObject);
}

//----------------------------------------------------------------------------------------------------------------------

namespace
{
	bool SameCoins(const FCoinValue& A, const FCoinValue& B)
	{
		return A.CopperPieces == B.CopperPieces && A.SilverPieces == B.SilverPieces &&
			A.GoldPieces == B.GoldPieces && A.PlatinumPieces == B.PlatinumPieces;
	}

//----------------------------------------------------------------------------------------------------------------------

	bool CanCredit(const UCoinComponent* Purse, const FCoinValue& Amount)
	{
		if (!Purse || !Amount.IsNonNegative())
			return false;

		const FCoinValue& Balance = Purse->GetCoinValue();
		return Balance.CopperPieces <= MAX_int32 - Amount.CopperPieces &&
			Balance.SilverPieces <= MAX_int32 - Amount.SilverPieces &&
			Balance.GoldPieces <= MAX_int32 - Amount.GoldPieces &&
			Balance.PlatinumPieces <= MAX_int32 - Amount.PlatinumPieces;
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeComponent::OnOurCoinOfferChanged()
{
	if (!bIsTrading || !GetOwner()->HasAuthority() || !OurCoinOffer)
		return;

	const FCoinValue Current = OurCoinOffer->GetCoinValue();
	const FCoinValue Previous = OurOffer.CoinOffer;
	if (SameCoins(Current, Previous))
		return;

	OurOffer.CoinOffer = Current;
	OfferChanged();
	const bool bAdded = Current.ToCopperValue() > Previous.ToCopperValue();
	const FCoinValue& Larger = bAdded ? Current : Previous;
	const FCoinValue& Smaller = bAdded ? Previous : Current;
	const FCoinValue Difference(Larger.CopperPieces - Smaller.CopperPieces, Larger.SilverPieces - Smaller.SilverPieces,
		Larger.GoldPieces - Smaller.GoldPieces, Larger.PlatinumPieces - Smaller.PlatinumPieces);
	if (Difference.IsNonNegative())
		BroadcastTradeNotification(GetOwnerPlayerName(), nullptr, Difference, bAdded, false, true);
}

//----------------------------------------------------------------------------------------------------------------------
// Server-Only Trade Management
//----------------------------------------------------------------------------------------------------------------------

//----------------------------------------------------------------------------------------------------------------------

bool UTradeComponent::StartTrade(ACharacter* OtherTrader)
{
	auto* CurrentPC = Cast<APlayerController>(GetOwner());
	auto* Trader = Cast<ITradeInterface>(CurrentPC);
	APawn* SelfActor = CurrentPC ? CurrentPC->GetPawn() : nullptr;
	if (!CurrentPC || !CurrentPC->HasAuthority() || bIsTrading || !Trader || !Trader->CanTrade() ||
		!IsValid(SelfActor) || !IsValid(OtherTrader) || SelfActor == OtherTrader ||
		FVector::DistSquared(SelfActor->GetActorLocation(), OtherTrader->GetActorLocation()) > FMath::Square(MaxTradeDistance))
		return false;

	auto* OtherTraderController = Cast<APlayerController>(OtherTrader->GetController());
	if (!OtherTraderController || OtherTraderController == CurrentPC || OtherTraderController->GetPawn() != OtherTrader)
		return false;

	// Check if other trader can trade
	ITradeInterface* OtherTradeInterface = Cast<ITradeInterface>(OtherTraderController);
	if (!OtherTradeInterface || !OtherTradeInterface->CanTrade())
		return false;

	UTradeComponent* OtherTradeComponent = OtherTradeInterface->GetTradeComponent();
	if (!OtherTradeComponent)
		return false;

	// Check if they're already trading with someone else
	if (OtherTradeComponent->IsTrading())
		return false;

	// Clean up any leftover state (only return items if we somehow have items in offer without being in a trade)
	if (OurOffer.Items.Num() > 0 || (OurCoinOffer && OurCoinOffer->HasContent()))
	{
		ResetTradeState(true);
	}

	if (OtherTradeComponent->OurOffer.Items.Num() > 0 || (OtherTradeComponent->OurCoinOffer && OtherTradeComponent->OurCoinOffer->HasContent()))
	{
		OtherTradeComponent->ResetTradeState(true);
	}

	if (!OurOffer.IsEmpty() || !OtherTradeComponent->OurOffer.IsEmpty() || !OurCoinOffer ||
		!OtherTradeComponent->OurCoinOffer || OurCoinOffer->HasContent() || OtherTradeComponent->OurCoinOffer->HasContent())
		return false;

	TradePartner = OtherTrader;
	PartnerTrade = OtherTradeComponent;
	bIsTrading = true;
	OtherTradeComponent->TradePartner = SelfActor;
	OtherTradeComponent->PartnerTrade = this;
	OtherTradeComponent->bIsTrading = true;
	OfferChanged();

	// Create and setup interaction sphere for distance detection (server only)
	if (ACharacter* OwnerCharacter = Cast<ACharacter>(SelfActor))
	{
		// Create sphere component dynamically
		TradeRangeSphere = NewObject<USphereComponent>(OwnerCharacter, USphereComponent::StaticClass(), TEXT("TradeRangeSphere"));
		if (TradeRangeSphere)
		{
			TradeRangeSphere->RegisterComponent();
			TradeRangeSphere->AttachToComponent(OwnerCharacter->GetMesh(), FAttachmentTransformRules::SnapToTargetNotIncludingScale);
			TradeRangeSphere->SetSphereRadius(MaxTradeDistance);

			// Set collision settings - only detect pawns
			TradeRangeSphere->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			TradeRangeSphere->SetCollisionObjectType(ECollisionChannel::ECC_WorldDynamic);
			TradeRangeSphere->SetCollisionResponseToAllChannels(ECollisionResponse::ECR_Ignore);
			TradeRangeSphere->SetCollisionResponseToChannel(ECollisionChannel::ECC_Pawn, ECollisionResponse::ECR_Overlap);

			// Bind to end overlap event
			TradeRangeSphere->OnComponentEndOverlap.AddDynamic(this, &UTradeComponent::OnTradePartnerExitSphere);

			// Enable overlap events
			TradeRangeSphere->SetGenerateOverlapEvents(true);
		}
	}

	// Also create sphere for partner
	if (ACharacter* PartnerCharacter = Cast<ACharacter>(OtherTrader))
	{
		OtherTradeComponent->TradeRangeSphere = NewObject<USphereComponent>(PartnerCharacter, USphereComponent::StaticClass(), TEXT("TradeRangeSphere"));
		if (OtherTradeComponent->TradeRangeSphere)
		{
			OtherTradeComponent->TradeRangeSphere->RegisterComponent();
			OtherTradeComponent->TradeRangeSphere->AttachToComponent(PartnerCharacter->GetMesh(), FAttachmentTransformRules::SnapToTargetNotIncludingScale);
			OtherTradeComponent->TradeRangeSphere->SetSphereRadius(MaxTradeDistance);

			OtherTradeComponent->TradeRangeSphere->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			OtherTradeComponent->TradeRangeSphere->SetCollisionObjectType(ECollisionChannel::ECC_WorldDynamic);
			OtherTradeComponent->TradeRangeSphere->SetCollisionResponseToAllChannels(ECollisionResponse::ECR_Ignore);
			OtherTradeComponent->TradeRangeSphere->SetCollisionResponseToChannel(ECollisionChannel::ECC_Pawn, ECollisionResponse::ECR_Overlap);

			OtherTradeComponent->TradeRangeSphere->OnComponentEndOverlap.AddDynamic(OtherTradeComponent, &UTradeComponent::OnTradePartnerExitSphere);
			OtherTradeComponent->TradeRangeSphere->SetGenerateOverlapEvents(true);
		}
	}

	return true;
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeComponent::CancelTrade()
{
	if (!GetOwner()->HasAuthority())
		return;

	if (UTradeComponent* PartnerComponent = GetPartnerTradeComponent())
	{
		PartnerComponent->ResetTradeState();
	}

	// Return our items
	ResetTradeState();
}

//----------------------------------------------------------------------------------------------------------------------

bool UTradeComponent::AddItemToOffer(int32 ItemID, EBagSlot BagSlot, int32 TopLeft)
{
	if (!GetOwner()->HasAuthority())
		return false;

	if (!bIsTrading)
		return false;

	// Max 8 items (like staging area)
	if (OurOffer.Items.Num() >= 8)
		return false;

	if (BagSlot <= EBagSlot::Unknown || BagSlot >= EBagSlot::LastValidBag || TopLeft < 0)
		return false;

	IInventoryPlayerInterface* InventoryInterface = GetInventoryInterface();
	if (!InventoryInterface || !InventoryInterface->GetInventoryComponent() || !GetPartnerTradeComponent())
		return false;

	const int32 ActualItemID = InventoryInterface->PlayerGetItem(TopLeft, BagSlot);
	if (ActualItemID != ItemID)
		return false;

	UInventoryComponent* Inventory = InventoryInterface->GetInventoryComponent();
	const UInventoryItemBase* ItemDefinition = UInventoryUtilities::GetItemFromID(ItemID, GetOwner()->GetWorld());
	if (!Inventory || !ItemDefinition)
		return false;

	// Check if already in offer
	for (const FTradeItemSlot& ExistingSlot : OurOffer.Items)
	{
		if (ExistingSlot.SourceBagSlot == BagSlot && ExistingSlot.SourceTopLeft == TopLeft)
			return false; // Already offered
	}

	const float EffectiveWeight = Inventory->GetEffectiveItemWeight(BagSlot, ItemDefinition);
	const float ItemDurability = InventoryInterface->PlayerRemoveItem(TopLeft, BagSlot);
	if (Inventory->GetItemAtIndex(BagSlot, TopLeft) == ItemID)
		return false;

	const FGuid ReservationId = FGuid::NewGuid();
	if (!Inventory->ReserveItemFootprint(ReservationId, BagSlot, ItemDefinition, TopLeft))
	{
		InventoryInterface->PlayerAddItemWithDurability(TopLeft, BagSlot, ItemID, ItemDurability);
		return false;
	}

	OurOffer.Items.Add(FTradeItemSlot(ItemID, BagSlot, TopLeft, ItemDurability, ReservationId, EffectiveWeight));
	OfferChanged();

	// Broadcast notification to both players
	UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(ItemID, GetOwner()->GetWorld());
	FString PlayerName = GetOwnerPlayerName();
	BroadcastTradeNotification(PlayerName, Item, FCoinValue(), true, true, true);

	return true;
}

//----------------------------------------------------------------------------------------------------------------------

bool UTradeComponent::RemoveItemFromOffer(int32 SlotIndex)
{
	if (!GetOwner()->HasAuthority())
		return false;

	if (!bIsTrading)
		return false;

	if (SlotIndex < 0 || SlotIndex >= OurOffer.Items.Num())
		return false;

	// Get the item info before removing it
	const FTradeItemSlot& ItemSlot = OurOffer.Items[SlotIndex];
	int32 RemovedItemID = ItemSlot.ItemID;

	if (!ReturnEscrowedItem(ItemSlot))
		return false;

	OurOffer.Items.RemoveAt(SlotIndex);
	OfferChanged();

	// Broadcast notification to both players
	UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(RemovedItemID, GetOwner()->GetWorld());
	FString PlayerName = GetOwnerPlayerName();
	BroadcastTradeNotification(PlayerName, Item, FCoinValue(), false, true, true);

	return true;
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeComponent::OfferChanged()
{
	UTradeComponent* Partner = GetPartnerTradeComponent();
	if (!Partner)
		return;

	OfferRevision = FGuid::NewGuid();
	Partner->OfferRevision = OfferRevision;
	ReviewError.Reset();
	Partner->ReviewError.Reset();
	OurOffer.bAccepted = false;
	Partner->OurOffer.bAccepted = false;
	TheirOffer = Partner->OurOffer;
	Partner->TheirOffer = OurOffer;
	OnEscrowChanged.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeComponent::RejectExchange(const FString& Reason)
{
	OfferChanged();
	ReviewError = Reason;
	if (UTradeComponent* Partner = GetPartnerTradeComponent())
		Partner->ReviewError = Reason;
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeComponent::SetAcceptance(bool bAccept, FGuid Revision)
{
	if (!GetOwner()->HasAuthority() || !bIsTrading || !Revision.IsValid() || Revision != OfferRevision)
		return;

	UTradeComponent* Partner = GetPartnerTradeComponent();
	if (!Partner || Partner->OfferRevision != Revision)
	{
		CancelTrade();
		return;
	}

	if (bAccept && OurOffer.IsEmpty() && TheirOffer.IsEmpty())
		return;

	ReviewError.Reset();
	Partner->ReviewError.Reset();
	OurOffer.bAccepted = bAccept;
	Partner->TheirOffer.bAccepted = bAccept;
	if (BothAccepted())
		ExecuteTrade();
}

//----------------------------------------------------------------------------------------------------------------------

bool UTradeComponent::ExecuteTrade()
{
	if (!GetOwner()->HasAuthority() || !bIsTrading || !BothAccepted())
		return false;

	UTradeComponent* PartnerComponent = GetPartnerTradeComponent();
	const auto* Controller = Cast<APlayerController>(GetOwner());
	const auto* OtherController = PartnerComponent ? Cast<APlayerController>(PartnerComponent->GetOwner()) : nullptr;
	if (!Controller || !OtherController || !PartnerComponent->BothAccepted() || PartnerComponent->OfferRevision != OfferRevision ||
		!IsValid(TradePartner) || !IsValid(PartnerComponent->TradePartner) ||
		OtherController->GetPawn() != TradePartner || Controller->GetPawn() != PartnerComponent->TradePartner)
	{
		CancelTrade();
		return false;
	}

	if (!ValidateTradeDistance())
	{
		CancelForDistance();
		return false;
	}

	IInventoryPlayerInterface* OurInventory = GetInventoryInterface();
	IInventoryPlayerInterface* TheirInventory = PartnerComponent->GetInventoryInterface();
	if (!OurInventory || !TheirInventory || !OurInventory->GetInventoryComponent() ||
		!TheirInventory->GetInventoryComponent() || !ValidateOurItems() || !PartnerComponent->ValidateOurItems())
	{
		RejectExchange(TEXT("Cannot deliver these items. Review both offers."));
		return false;
	}

	UCoinComponent* OurCoin = OurInventory->GetCoinComponent();
	UCoinComponent* TheirCoin = TheirInventory->GetCoinComponent();
	if (!ValidateOurCoin() || !PartnerComponent->ValidateOurCoin() ||
		!CanCredit(OurCoin, TheirOffer.CoinOffer) || !CanCredit(TheirCoin, OurOffer.CoinOffer))
	{
		RejectExchange(TEXT("Cannot transfer these coins. Check both purses."));
		return false;
	}

	// Outgoing items already occupy their source capacity through reservations. During a successful exchange those
	// cells become available, so release both sides only for the synchronous plan/commit window.
	ReleaseOfferReservations();
	PartnerComponent->ReleaseOfferReservations();

	// Build array of items we're receiving from them
	TArray<UInventoryItemBase*> TheirItems;
	for (const FTradeItemSlot& ItemSlot : TheirOffer.Items)
	{
		UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(ItemSlot.ItemID, GetOwner()->GetWorld());
		if (Item)
			TheirItems.Add(Item);
	}

	// Build array of items they're receiving from us
	TArray<UInventoryItemBase*> OurItems;
	for (const FTradeItemSlot& ItemSlot : OurOffer.Items)
	{
		UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(ItemSlot.ItemID, GetOwner()->GetWorld());
		if (Item)
			OurItems.Add(Item);
	}

	TArray<FInventoryDeliveryDestination> OurIncomingPlacements;
	TArray<FInventoryDeliveryDestination> TheirIncomingPlacements;
	const auto RejectForCapacity = [this, PartnerComponent]()
	{
		const bool bRestored = RestoreOfferReservations();
		const bool bPartnerRestored = PartnerComponent->RestoreOfferReservations();
		if (!bRestored || !bPartnerRestored)
		{
			CancelTrade();
			return;
		}
		RejectExchange(TEXT("Not enough inventory space to complete this trade."));
	};

	if (OurItems.Num() != OurOffer.Items.Num() || TheirItems.Num() != TheirOffer.Items.Num() ||
		!OurInventory->GetInventoryComponent()->FindPlacementsForItems(TheirItems, OurIncomingPlacements) ||
		!TheirInventory->GetInventoryComponent()->FindPlacementsForItems(OurItems, TheirIncomingPlacements) ||
		OurIncomingPlacements.Num() != TheirItems.Num() || TheirIncomingPlacements.Num() != OurItems.Num())
	{
		RejectForCapacity();
		return false;
	}

	//------------------------------------------------------------------------------------------------------------------
	// Execute the trade atomically
	//------------------------------------------------------------------------------------------------------------------

	// 1. Give our items to partner (items are already removed from our inventory)
	bool bPlacementCommitted = true;
	for (int32 Index = 0; Index < OurOffer.Items.Num(); ++Index)
	{
		const FTradeItemSlot& ItemSlot = OurOffer.Items[Index];
		const FInventoryDeliveryDestination& Destination = TheirIncomingPlacements[Index];
		TheirInventory->PlayerAddItemWithDurability(Destination.TopLeft, Destination.Bag,
			ItemSlot.ItemID, ItemSlot.Durability);
		if (TheirInventory->PlayerGetItem(Destination.TopLeft, Destination.Bag) != ItemSlot.ItemID)
		{
			bPlacementCommitted = false;
			break;
		}
	}

	// 2. Give their items to us (items are already removed from their inventory)
	for (int32 Index = 0; bPlacementCommitted && Index < TheirOffer.Items.Num(); ++Index)
	{
		const FTradeItemSlot& ItemSlot = TheirOffer.Items[Index];
		const FInventoryDeliveryDestination& Destination = OurIncomingPlacements[Index];
		OurInventory->PlayerAddItemWithDurability(Destination.TopLeft, Destination.Bag,
			ItemSlot.ItemID, ItemSlot.Durability);
		if (OurInventory->PlayerGetItem(Destination.TopLeft, Destination.Bag) != ItemSlot.ItemID)
		{
			bPlacementCommitted = false;
			break;
		}
	}

	if (!bPlacementCommitted)
	{
		// Remove only entries that match this transaction's precomputed empty destinations, then restore the two
		// escrow reservation sets. Coins have not moved yet, so rollback is complete and idempotent.
		for (int32 Index = 0; Index < OurOffer.Items.Num(); ++Index)
		{
			const FInventoryDeliveryDestination& Destination = TheirIncomingPlacements[Index];
			if (TheirInventory->PlayerGetItem(Destination.TopLeft, Destination.Bag) == OurOffer.Items[Index].ItemID)
				TheirInventory->PlayerRemoveItem(Destination.TopLeft, Destination.Bag);
		}
		for (int32 Index = 0; Index < TheirOffer.Items.Num(); ++Index)
		{
			const FInventoryDeliveryDestination& Destination = OurIncomingPlacements[Index];
			if (OurInventory->PlayerGetItem(Destination.TopLeft, Destination.Bag) == TheirOffer.Items[Index].ItemID)
				OurInventory->PlayerRemoveItem(Destination.TopLeft, Destination.Bag);
		}
		RejectForCapacity();
		return false;
	}

	if (!OurOffer.CoinOffer.IsEmpty())
		TheirCoin->AddCoins(OurOffer.CoinOffer);
	if (!TheirOffer.CoinOffer.IsEmpty())
		OurCoin->AddCoins(TheirOffer.CoinOffer);

	OnTradeCompleted.Broadcast();
	PartnerComponent->OnTradeCompleted.Broadcast();
	ResetTradeState(false);
	PartnerComponent->ResetTradeState(false);

	return true;
}

//----------------------------------------------------------------------------------------------------------------------
// Validation
//----------------------------------------------------------------------------------------------------------------------

bool UTradeComponent::ValidateOurItems() const
{
	IInventoryPlayerInterface* Player = GetInventoryInterface();
	const UInventoryComponent* Inventory = Player ? Player->GetInventoryComponentConst() : nullptr;
	if (!Inventory || OurOffer.Items.Num() > 8)
		return false;

	for (const FTradeItemSlot& ItemSlot : OurOffer.Items)
	{
		if (!ItemSlot.IsValid() || !Inventory->HasItemFootprintReservation(ItemSlot.ReservationId) || !FMath::IsFinite(ItemSlot.Durability) ||
			!UInventoryUtilities::GetItemFromID(ItemSlot.ItemID, GetWorld()))
			return false;
	}

	return true;
}

//----------------------------------------------------------------------------------------------------------------------

bool UTradeComponent::ValidateOurCoin() const
{
	return OurCoinOffer && OurOffer.CoinOffer.IsNonNegative() &&
		SameCoins(OurCoinOffer->GetCoinValue(), OurOffer.CoinOffer);
}

//----------------------------------------------------------------------------------------------------------------------

bool UTradeComponent::ValidatePartnerHasSpace() const
{
	if (!TradePartner)
		return false;

	IInventoryPlayerInterface* TheirInventory = Cast<IInventoryPlayerInterface>(TradePartner);
	if (!TheirInventory)
		return false;

	// Build array of items we're giving them
	TArray<UInventoryItemBase*> ItemsToGive;
	for (const FTradeItemSlot& Slot : OurOffer.Items)
	{
		// Get item data using InventoryUtilities
		UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(Slot.ItemID, GetOwner()->GetWorld());
		if (Item)
		{
			ItemsToGive.Add(Item);
		}
	}

	// Check if they can receive all our items
	UInventoryComponent* TheirInventoryComp = TheirInventory->GetInventoryComponent();
	if (!TheirInventoryComp)
		return false;

	return TheirInventoryComp->CanReceiveAllItems(ItemsToGive);
}

//----------------------------------------------------------------------------------------------------------------------

bool UTradeComponent::ValidateTradeDistance() const
{
	if (!TradePartner || !GetOwner())
		return false;

	// Get the owner's location (the player controller's pawn/character)
	AActor* OwnerActor = GetOwner();
	APawn* OwnerPawn = Cast<APawn>(OwnerActor);
	if (!OwnerPawn)
	{
		// Owner might be a controller, try to get its pawn
		if (AController* OwnerController = Cast<AController>(OwnerActor))
		{
			OwnerPawn = OwnerController->GetPawn();
		}
	}

	if (!OwnerPawn)
		return false;

	// Get trade partner's location (should be a Character/Pawn)
	FVector OwnerLocation = OwnerPawn->GetActorLocation();
	FVector PartnerLocation = TradePartner->GetActorLocation();

	// Calculate distance between traders
	float Distance = FVector::Dist(OwnerLocation, PartnerLocation);

	// Check if within acceptable range
	return Distance <= MaxTradeDistance;
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeComponent::OnTradePartnerExitSphere(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor,
	UPrimitiveComponent* OtherComp, int32 OtherBodyIndex)
{
	// Only run on server
	if (!GetOwner()->HasAuthority())
		return;

	// Verify we're still trading
	if (!bIsTrading || !TradePartner)
		return;

	// Check if the actor that exited is our trade partner
	if (OtherActor != TradePartner)
		return;

	if (!ValidateTradeDistance())
		CancelForDistance();
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeComponent::CancelForDistance()
{
	const FString Reason = TEXT("Trade cancelled. You are too far apart.");
	OnTradeCancelled.Broadcast(Cast<APlayerController>(GetOwner()), Reason);
	if (UTradeComponent* Partner = GetPartnerTradeComponent())
		Partner->OnTradeCancelled.Broadcast(Cast<APlayerController>(Partner->GetOwner()), Reason);
	CancelTrade();
}

//----------------------------------------------------------------------------------------------------------------------
// Helpers
//----------------------------------------------------------------------------------------------------------------------

IInventoryPlayerInterface* UTradeComponent::GetInventoryInterface() const
{
	return Cast<IInventoryPlayerInterface>(GetOwner());
}

//----------------------------------------------------------------------------------------------------------------------

UTradeComponent* UTradeComponent::GetPartnerTradeComponent() const
{
	// Keep the other controller reachable during unpossession, but never cancel a later session.
	UTradeComponent* Partner = PartnerTrade.Get();
	if (!Partner || !Partner->bIsTrading || Partner->PartnerTrade.Get() != this)
		return nullptr;

	return Partner;
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeComponent::ResetTradeState(bool bReturnItems)
{
	// Destroy and cleanup the trade range sphere if it exists
	if (TradeRangeSphere)
	{
		TradeRangeSphere->OnComponentEndOverlap.RemoveAll(this);
		TradeRangeSphere->DestroyComponent();
		TradeRangeSphere = nullptr;
	}

	// Return every escrowed item or retain unresolved entries. Never discard the only copy.
	if (bReturnItems)
	{
		TArray<FTradeItemSlot> UnresolvedItems;
		for (const FTradeItemSlot& ItemSlot : OurOffer.Items)
		{
			if (!ReturnEscrowedItem(ItemSlot))
				UnresolvedItems.Add(ItemSlot);
		}
		OurOffer.Items = MoveTemp(UnresolvedItems);
	}

	TradePartner = nullptr;
	PartnerTrade.Reset();
	OurOffer.bAccepted = false;
	OfferRevision.Invalidate();
	ReviewError.Reset();
	if (!bReturnItems || OurOffer.Items.IsEmpty())
		OurOffer.Reset();
	TheirOffer.Reset();
	bIsTrading = false;
	if (OurCoinOffer && OurCoinOffer->HasContent())
	{
		if (bReturnItems)
		{
			IInventoryPlayerInterface* Inventory = GetInventoryInterface();
			UCoinComponent* Purse = Inventory ? Inventory->GetCoinComponent() : nullptr;
			if (!CanCredit(Purse, OurCoinOffer->GetCoinValue()))
			{
				UE_LOG(LogInventoryPlugin, Error, TEXT("Trade refund retained in escrow. Cannot credit %s."), *GetNameSafe(GetOwner()));
				return;
			}
			Purse->AddCoins(OurCoinOffer->GetCoinValue());
		}
		OurCoinOffer->ClearPurse();
	}
	OnEscrowChanged.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

bool UTradeComponent::ReturnEscrowedItem(const FTradeItemSlot& ItemSlot)
{
	IInventoryPlayerInterface* InventoryInterface = GetInventoryInterface();
	if (!InventoryInterface)
		return false;

	UInventoryComponent* Inventory = InventoryInterface->GetInventoryComponent();
	const UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(ItemSlot.ItemID, GetWorld());
	if (!Inventory || !Item)
		return false;

	Inventory->ReleaseItemFootprint(ItemSlot.ReservationId);
	if (Inventory->CanPlaceItemAt(ItemSlot.SourceBagSlot, Item, ItemSlot.SourceTopLeft))
	{
		InventoryInterface->PlayerAddItemWithDurability(ItemSlot.SourceTopLeft, ItemSlot.SourceBagSlot,
			ItemSlot.ItemID, ItemSlot.Durability);
		if (InventoryInterface->PlayerGetItem(ItemSlot.SourceTopLeft, ItemSlot.SourceBagSlot) == ItemSlot.ItemID)
			return true;
	}
	UInventoryDeliveryComponent* DeliveryComponent = InventoryInterface->GetInventoryDeliveryComponent();
	if (!DeliveryComponent)
	{
		Inventory->ReserveItemFootprint(ItemSlot.ReservationId, ItemSlot.SourceBagSlot, Item,
			ItemSlot.SourceTopLeft);
		return false;
	}

	const bool bQueued = InventoryPlugin::TradeReturn::Route(ItemSlot,
		[DeliveryComponent](FInventoryDeliveryRequest Request)
		{
			return DeliveryComponent->TryDeliverOrQueue(MoveTemp(Request));
		});
	if (!bQueued)
		Inventory->ReserveItemFootprint(ItemSlot.ReservationId, ItemSlot.SourceBagSlot, Item,
			ItemSlot.SourceTopLeft);
	return bQueued;
}

void UTradeComponent::ReleaseOfferReservations()
{
	if (IInventoryPlayerInterface* InventoryInterface = GetInventoryInterface())
		if (UInventoryComponent* Inventory = InventoryInterface->GetInventoryComponent())
			for (const FTradeItemSlot& Slot : OurOffer.Items)
				Inventory->ReleaseItemFootprint(Slot.ReservationId);
}

bool UTradeComponent::RestoreOfferReservations()
{
	IInventoryPlayerInterface* InventoryInterface = GetInventoryInterface();
	UInventoryComponent* Inventory = InventoryInterface ? InventoryInterface->GetInventoryComponent() : nullptr;
	if (!Inventory)
		return false;
	bool bAllRestored = true;
	for (const FTradeItemSlot& Slot : OurOffer.Items)
	{
		const UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(Slot.ItemID, GetWorld());
		bAllRestored &= Item && Inventory->ReserveItemFootprint(Slot.ReservationId, Slot.SourceBagSlot, Item,
			Slot.SourceTopLeft);
	}
	return bAllRestored;
}

float UTradeComponent::GetEscrowWeight() const
{
	float Weight = 0.0f;
	for (const FTradeItemSlot& Slot : OurOffer.Items)
		Weight += FMath::Max(0.0f, Slot.EffectiveWeight);
	if (OurCoinOffer)
		Weight += OurCoinOffer->GetTotalWeight();
	return Weight;
}

//----------------------------------------------------------------------------------------------------------------------

void UTradeComponent::BroadcastTradeNotification(const FString& PlayerName, UInventoryItemBase* Item, const FCoinValue& CoinValue, bool bIsAdd, bool bIsItem, bool bIsOurAction)
{
	// Broadcast to our delegates
	if (bIsItem)
	{
		if (bIsAdd)
		{
			OnTradeItemAdded.Broadcast(PlayerName, Item, bIsOurAction);
		}
		else
		{
			OnTradeItemRemoved.Broadcast(PlayerName, Item, bIsOurAction);
		}
	}
	else
	{
		if (bIsAdd)
		{
			OnTradeCoinAdded.Broadcast(PlayerName, CoinValue, bIsOurAction);
		}
		else
		{
			OnTradeCoinRemoved.Broadcast(PlayerName, CoinValue, bIsOurAction);
		}
	}

	// Also broadcast to partner's delegates
	if (UTradeComponent* PartnerComponent = GetPartnerTradeComponent())
	{
		if (bIsItem)
		{
			if (bIsAdd)
			{
				PartnerComponent->OnTradeItemAdded.Broadcast(PlayerName, Item, false); // false = partner's action from their perspective
			}
			else
			{
				PartnerComponent->OnTradeItemRemoved.Broadcast(PlayerName, Item, false);
			}
		}
		else
		{
			if (bIsAdd)
			{
				PartnerComponent->OnTradeCoinAdded.Broadcast(PlayerName, CoinValue, false);
			}
			else
			{
				PartnerComponent->OnTradeCoinRemoved.Broadcast(PlayerName, CoinValue, false);
			}
		}
	}
}

//----------------------------------------------------------------------------------------------------------------------

FString UTradeComponent::GetOwnerPlayerName() const
{
	if (APlayerController* PC = Cast<APlayerController>(GetOwner()))
	{

		// Try IInventoryInterface first (has GetInventoryOwnerName method)
		if (IInventoryInterface* InventoryInterface = Cast<IInventoryInterface>(PC))
		{
			return InventoryInterface->GetInventoryOwnerName();
		}

		if (IInventoryInterface* InventoryInterface = Cast<IInventoryInterface>(PC->GetPawn()))
		{
			return InventoryInterface->GetInventoryOwnerName();
		}

		// Fallback to player state name
		if (APlayerState* PS = PC->GetPlayerState<APlayerState>())
		{
			return PS->GetPlayerName();
		}
	}

	return TEXT("Unknown");
}

