// Copyright 2023 Maximilien (Synock) Guislain

#include "Components/InventoryNetComponent.h"
#include "InventoryPlugin.h"

#include "InventoryUtilities.h"
#include "InventoryPlugin.h"
#include "Components/BankComponent.h"
#include "Components/CoinComponent.h"
#include "InventoryPlugin.h"
#include "Components/EquipmentComponent.h"
#include "InventoryPlugin.h"
#include "Components/InventoryComponent.h"
#include "Components/InventoryDeliveryComponent.h"
#include "InventoryPlugin.h"
#include "Components/LootPoolComponent.h"
#include "Components/LootAllOrdering.h"
#include "InventoryPlugin.h"
#include "Components/StagingAreaComponent.h"
#include "Components/StagingReturnRouting.h"
#include "InventoryPlugin.h"
#include "Components/TradeComponent.h"
#include "InventoryPlugin.h"
#include "Interfaces/EquipmentInterface.h"
#include "Interfaces/InventoryHUDInterface.h"
#include "InventoryPlugin.h"
#include "Interfaces/InventoryPlayerInterface.h"
#include "InventoryPlugin.h"
#include "Interfaces/LootableInterface.h"
#include "InventoryPlugin.h"
#include "Interfaces/MerchantInterface.h"
#include "InventoryPlugin.h"
#include "Interfaces/RepairInterface.h"
#include "InventoryPlugin.h"
#include "Items/InventoryItemBase.h"
#include "InventoryPlugin.h"
#include "Items/InventoryItemEquipable.h"
#include "InventoryPlugin.h"
#include "Items/Interfaces/InventoryItemBagInterface.h"
#include "InventoryPlugin.h"
#include "Net/UnrealNetwork.h"
#include "InventoryPlugin.h"

UInventoryNetComponent::UInventoryNetComponent()
{
	SetIsReplicatedByDefault(true);
	PrimaryComponentTick.bCanEverTick = false;
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::BeginPlay()
{
	Super::BeginPlay();

	if (AActor* Owner = GetOwner())
	{
		PlayerInterface = Cast<IInventoryPlayerInterface>(Owner);
		if (!PlayerInterface)
		{
			UE_LOG(LogInventoryPlugin, Error, TEXT("UInventoryNetComponent: Owner %s does not implement IInventoryPlayerInterface"),
			       *Owner->GetName());
		}
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (GetOwner() && GetOwner()->HasAuthority())
	{
		HandleCancelStagingArea();
		HandleStopLooting();
	}

	Super::EndPlay(EndPlayReason);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME_CONDITION(UInventoryNetComponent, LootedActor, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(UInventoryNetComponent, MerchantActor, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(UInventoryNetComponent, RepairerActor, COND_OwnerOnly);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::OnRep_LootedActor()
{
}

void UInventoryNetComponent::OnRep_MerchantActor()
{
}

void UInventoryNetComponent::OnRep_RepairerActor()
{
}

void UInventoryNetComponent::Client_BankRequestRejected_Implementation()
{
	if (!PlayerInterface)
		return;

	PlayerInterface->ResetTransaction();
	if (UBankComponent* Bank = PlayerInterface->GetBankComponent())
		Bank->BankPoolDispatcher.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Client_LootRequestRejected_Implementation()
{
	if (!PlayerInterface)
	{
		PlayerInterface = Cast<IInventoryPlayerInterface>(GetOwner());
	}

	if (PlayerInterface)
	{
		PlayerInterface->ResetTransaction();
	}

	if (LootedActor)
	{
		if (ILootableInterface* Lootable = Cast<ILootableInterface>(LootedActor))
		{
			Lootable->GetLootPoolDelegate().Broadcast();
		}
	}
}

void UInventoryNetComponent::Client_EquipmentRequestRejected_Implementation(EEquipmentSlot Slot)
{
	if (!PlayerInterface)
		PlayerInterface = Cast<IInventoryPlayerInterface>(GetOwner());
	if (PlayerInterface)
	{
		PlayerInterface->ResetTransaction();
		PlayerInterface->NotifyEquipmentRemovalBlocked(Slot);
		if (UObject* HUD = PlayerInterface->GetInventoryHUDObject())
			if (IInventoryHUDInterface* Interface = PlayerInterface->GetInventoryHUDInterface())
				Interface->Execute_ForceRefreshInventory(HUD);
	}
}

//----------------------------------------------------------------------------------------------------------------------
// Helpers
//----------------------------------------------------------------------------------------------------------------------

IEquipmentInterface* UInventoryNetComponent::GetEquipmentInterface() const
{
	if (!PlayerInterface)
		return nullptr;
	return Cast<IEquipmentInterface>(PlayerInterface->GetInventoryOwningActor());
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::CanRemoveEquippedItem(EEquipmentSlot Slot, int32 ExpectedItemId) const
{
	if (!PlayerInterface || Slot <= EEquipmentSlot::Unknown || Slot >= EEquipmentSlot::Last)
		return false;

	IEquipmentInterface* Equipment = GetEquipmentInterface();
	return CanRemoveEquippedItemFromComponents(Equipment ? Equipment->GetEquipmentComponent() : nullptr,
		PlayerInterface->GetInventoryComponent(), Slot, ExpectedItemId);
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::CanRemoveEquippedItemFromComponents(const UEquipmentComponent* EquipmentComponent,
	const UInventoryComponent* InventoryComponent, EEquipmentSlot Slot, int32 ExpectedItemId)
{
	if (Slot <= EEquipmentSlot::Unknown || Slot >= EEquipmentSlot::Last)
		return false;

	const UInventoryItemEquipable* Item = EquipmentComponent ? EquipmentComponent->GetItemAtSlot(Slot) : nullptr;
	if (!EquipmentComponent || !InventoryComponent || !Item || Item->ItemID <= 0 ||
		(ExpectedItemId != INDEX_NONE && Item->ItemID != ExpectedItemId))
	{
		return false;
	}

	if (EquipmentComponent->IsEquipmentSlotReserved(Slot))
		return false;
	if (Item == EquipmentComponent->GetItemCoveringSlot(EEquipmentSlot::Waist) &&
		(EquipmentComponent->GetItemAtSlot(EEquipmentSlot::WaistBag1) ||
		 EquipmentComponent->GetItemAtSlot(EEquipmentSlot::WaistBag2)))
		return false;

	if (Item->MultiSlotItem)
	{
		for (int32 Index = static_cast<int32>(EEquipmentSlot::Unknown) + 1;
			Index < static_cast<int32>(EEquipmentSlot::Last); ++Index)
		{
			const uint32 SlotBit = 1u << static_cast<uint32>(Index);
			if ((static_cast<uint32>(Item->EquipableSlotBitMask) & SlotBit) != 0 &&
				EquipmentComponent->IsEquipmentSlotReserved(static_cast<EEquipmentSlot>(Index)))
			{
				return false;
			}
		}
	}

	if (Cast<IInventoryItemBagInterface>(Item))
	{
		if (!InventoryComponent->IsLinkedEquipmentStorageEmptyAndUnreserved(Slot))
			return false;
	}

	return true;
}

//----------------------------------------------------------------------------------------------------------------------

UTradeComponent* UInventoryNetComponent::GetTradeComponent() const
{
	if (AActor* Owner = GetOwner())
	{
		return Owner->FindComponentByClass<UTradeComponent>();
	}
	return nullptr;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::OwnsActiveLootSession(const ILootableInterface* Lootable) const
{
	return Lootable
		&& LootedActor
		&& LootedActor->GetOwner() == GetOwner()
		&& Lootable->GetIsBeingLooted();
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::RejectLootRequest()
{
#if WITH_AUTOMATION_WORKER
	++RejectedLootRequestCountForTests;
#endif

	if (LootedActor)
	{
		LootedActor->FlushNetDormancy();
		LootedActor->ForceNetUpdate();
	}

	Client_LootRequestRejected();
}

//======================================================================================================================
// RPC _Implementation / _Validate dispatch
//======================================================================================================================

// --- Inventory ---

void UInventoryNetComponent::Server_PlayerMoveItem_Implementation(int32 InTopLeft, EBagSlot InSlot, int32 InItemId,
                                                                   int32 OutTopLeft, EBagSlot OutSlot)
{
	if ((InSlot == EBagSlot::BankPool || OutSlot == EBagSlot::BankPool) &&
		!ValidatePlayerMoveItem(InTopLeft, InSlot, InItemId, OutTopLeft, OutSlot))
	{
		Client_BankRequestRejected();
		return;
	}

	HandlePlayerMoveItem(InTopLeft, InSlot, InItemId, OutTopLeft, OutSlot);
}

bool UInventoryNetComponent::Server_PlayerMoveItem_Validate(int32 InTopLeft, EBagSlot InSlot, int32 InItemId,
                                                             int32 OutTopLeft, EBagSlot OutSlot)
{
	// Storage can change during a drag. Refuse stale bank requests without disconnecting the player.
	if (InSlot == EBagSlot::BankPool || OutSlot == EBagSlot::BankPool)
		return InTopLeft >= 0 && OutTopLeft >= 0 && InItemId > 0;

	return ValidatePlayerMoveItem(InTopLeft, InSlot, InItemId, OutTopLeft, OutSlot);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Server_PlayerUnequipItem_Implementation(int32 InTopLeft, EBagSlot InSlot, int32 InItemId,
                                                                      EEquipmentSlot OutSlot)
{
	if (!ValidatePlayerUnequipItem(InTopLeft, InSlot, InItemId, OutSlot))
	{
		Client_EquipmentRequestRejected(OutSlot);
		return;
	}
	HandlePlayerUnequipItem(InTopLeft, InSlot, InItemId, OutSlot);
}

bool UInventoryNetComponent::Server_PlayerUnequipItem_Validate(int32 InTopLeft, EBagSlot InSlot, int32 InItemId,
                                                                EEquipmentSlot OutSlot)
{
	return InTopLeft >= 0 && InItemId > 0 &&
		((InSlot > EBagSlot::Unknown && InSlot < EBagSlot::LastValidBag) || InSlot == EBagSlot::BankPool) &&
		OutSlot > EEquipmentSlot::Unknown && OutSlot < EEquipmentSlot::Last;
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Server_PlayerEquipItemFromInventory_Implementation(int32 InItemId, EEquipmentSlot InSlot,
                                                                                 int32 OutTopLeft, EBagSlot OutSlot)
{
	HandlePlayerEquipItemFromInventory(InItemId, InSlot, OutTopLeft, OutSlot);
}

bool UInventoryNetComponent::Server_PlayerEquipItemFromInventory_Validate(int32 InItemId, EEquipmentSlot InSlot,
                                                                           int32 OutTopLeft, EBagSlot OutSlot)
{
	// Eligibility can change between drag and arrival (for example, the belt was removed).
	// The handler checks current state and rejects softly without disconnecting the player.
	const bool bValidSource = (OutSlot > EBagSlot::Unknown && OutSlot < EBagSlot::LastValidBag) ||
		OutSlot == EBagSlot::StagingArea || OutSlot == EBagSlot::BankPool;
	return InItemId > 0 && InSlot > EEquipmentSlot::Unknown && InSlot < EEquipmentSlot::Last &&
		OutTopLeft >= 0 && bValidSource;
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Server_PlayerSwapEquipment_Implementation(int32 DroppedItemId,
                                                                        EEquipmentSlot DroppedInSlot,
                                                                        int32 SwappedItemId,
                                                                        EEquipmentSlot DraggedOutSlot)
{
	HandlePlayerSwapEquipment(DroppedItemId, DroppedInSlot, SwappedItemId, DraggedOutSlot);
}

bool UInventoryNetComponent::Server_PlayerSwapEquipment_Validate(int32 DroppedItemId, EEquipmentSlot DroppedInSlot,
                                                                  int32 SwappedItemId, EEquipmentSlot DraggedOutSlot)
{
	return DroppedItemId > 0 && SwappedItemId >= 0 &&
		DroppedInSlot > EEquipmentSlot::Unknown && DroppedInSlot < EEquipmentSlot::Last &&
		DraggedOutSlot > EEquipmentSlot::Unknown && DraggedOutSlot < EEquipmentSlot::Last &&
		DroppedInSlot != DraggedOutSlot;
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Server_PlayerAutoEquipItem_Implementation(int32 InTopLeft, EBagSlot InSlot,
                                                                        int32 InItemId)
{
	HandlePlayerAutoEquipItem(InTopLeft, InSlot, InItemId);
}

bool UInventoryNetComponent::Server_PlayerAutoEquipItem_Validate(int32 InTopLeft, EBagSlot InSlot, int32 InItemId)
{
	return ValidatePlayerAutoEquipItem(InTopLeft, InSlot, InItemId);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Server_TransferCoinTo_Implementation(UCoinComponent* GivingComponent,
                                                                   UCoinComponent* ReceivingComponent,
                                                                   const FCoinValue& RemovedCoinValue,
                                                                   const FCoinValue& AddedCoinValue)
{
	if (ValidateTransferCoinTo(GivingComponent, ReceivingComponent, RemovedCoinValue, AddedCoinValue))
		HandleTransferCoinTo(GivingComponent, ReceivingComponent, RemovedCoinValue, AddedCoinValue);

	if (PlayerInterface && (GivingComponent == PlayerInterface->GetStagingAreaCoin() ||
		ReceivingComponent == PlayerInterface->GetStagingAreaCoin()))
		AcknowledgeStagingUpdate();
}

bool UInventoryNetComponent::Server_TransferCoinTo_Validate(UCoinComponent* GivingComponent,
                                                             UCoinComponent* ReceivingComponent,
                                                             const FCoinValue& RemovedCoinValue,
                                                             const FCoinValue& AddedCoinValue)
{
	// Ownership and balances are checked again at execution, including on a listen server.
	return RemovedCoinValue.IsNonNegative() && AddedCoinValue.IsNonNegative() &&
		RemovedCoinValue.HasSameValue(AddedCoinValue);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Server_DropItemFromInventory_Implementation(int32 TopLeft, EBagSlot Slot,
                                                                          FVector DropLocation)
{
	HandleDropItemFromInventory(TopLeft, Slot, DropLocation);
}

bool UInventoryNetComponent::Server_DropItemFromInventory_Validate(int32 TopLeft, EBagSlot Slot, FVector DropLocation)
{
	return ValidateDropItemFromInventory(TopLeft, Slot, DropLocation);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Server_DropItemFromEquipment_Implementation(EEquipmentSlot Slot, FVector DropLocation)
{
	if (ValidateDropItemFromEquipment(Slot, DropLocation))
		HandleDropItemFromEquipment(Slot, DropLocation);
}

bool UInventoryNetComponent::Server_DropItemFromEquipment_Validate(EEquipmentSlot Slot, FVector DropLocation)
{
	return Slot > EEquipmentSlot::Unknown && Slot < EEquipmentSlot::Last && !DropLocation.ContainsNaN();
}

// --- Loot ---

void UInventoryNetComponent::Server_LootActor_Implementation(AActor* InputLootedActor)
{
	HandleLootActor(InputLootedActor);
}

bool UInventoryNetComponent::Server_LootActor_Validate(AActor* InputLootedActor)
{
	return ValidateLootActor(InputLootedActor);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Server_StopLooting_Implementation()
{
	HandleStopLooting();
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Server_PlayerLootItem_Implementation(int32 InTopLeft, EBagSlot InSlot, int32 InItemId,
                                                                    int32 OutTopLeft)
{
	HandlePlayerLootItem(InTopLeft, InSlot, InItemId, OutTopLeft);
}

bool UInventoryNetComponent::Server_PlayerLootItem_Validate(int32 InTopLeft, EBagSlot InSlot, int32 InItemId,
                                                              int32 OutTopLeft)
{
	return ValidatePlayerLootItem(InTopLeft, InSlot, InItemId, OutTopLeft);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Server_PlayerEquipItemFromLoot_Implementation(int32 InItemId, EEquipmentSlot InSlot,
                                                                            int32 OutTopLeft)
{
	HandlePlayerEquipItemFromLoot(InItemId, InSlot, OutTopLeft);
}

bool UInventoryNetComponent::Server_PlayerEquipItemFromLoot_Validate(int32 InItemId, EEquipmentSlot InSlot,
                                                                      int32 OutTopLeft)
{
	return ValidatePlayerEquipItemFromLoot(InItemId, InSlot, OutTopLeft);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Server_PlayerAutoLootAll_Implementation()
{
	HandlePlayerAutoLootAll();
}

// --- Merchant ---

void UInventoryNetComponent::Server_MerchantTrade_Implementation(AActor* InputMerchantActor)
{
	HandleMerchantTrade(InputMerchantActor);
}

void UInventoryNetComponent::Server_StopMerchantTrade_Implementation()
{
	HandleStopMerchantTrade();
}

void UInventoryNetComponent::Server_PlayerBuyFromMerchant_Implementation(int32 ItemId, const FCoinValue& Price)
{
	const bool bCompleted = HandlePlayerBuyFromMerchant(ItemId, Price);
	Client_MerchantRequestProcessed(bCompleted);
}

bool UInventoryNetComponent::Server_PlayerBuyFromMerchant_Validate(int32 ItemId, const FCoinValue& Price)
{
	return ValidatePlayerBuyFromMerchant(ItemId, Price);
}

void UInventoryNetComponent::Server_PlayerSellToMerchant_Implementation(EBagSlot OutSlot, int32 ItemId, int32 TopLeft,
                                                                         const FCoinValue& Price)
{
	const bool bCompleted = HandlePlayerSellToMerchant(OutSlot, ItemId, TopLeft, Price);
	Client_MerchantRequestProcessed(bCompleted);
}

bool UInventoryNetComponent::Server_PlayerSellToMerchant_Validate(EBagSlot OutSlot, int32 ItemId, int32 TopLeft,
                                                                    const FCoinValue& Price)
{
	return ValidatePlayerSellToMerchant(OutSlot, ItemId, TopLeft, Price);
}

void UInventoryNetComponent::Server_PlayerSellEquippedItemToMerchant_Implementation(EEquipmentSlot Slot,
	int32 ExpectedItemId)
{
	const bool bCompleted = HandlePlayerSellEquippedItemToMerchant(Slot, ExpectedItemId);
	Client_MerchantRequestProcessed(bCompleted);
}

bool UInventoryNetComponent::Server_PlayerSellEquippedItemToMerchant_Validate(EEquipmentSlot Slot,
	int32 ExpectedItemId)
{
	return ValidatePlayerSellEquippedItemToMerchant(Slot, ExpectedItemId);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Client_MerchantRequestProcessed_Implementation(bool bCompleted)
{
	OnMerchantRequestProcessed.Broadcast(bCompleted);
}

//----------------------------------------------------------------------------------------------------------------------

// --- Repair ---

void UInventoryNetComponent::Server_RepairTrade_Implementation(AActor* InputRepairerActor)
{
	HandleRepairTrade(InputRepairerActor);
}

void UInventoryNetComponent::Server_StopRepairTrade_Implementation()
{
	HandleStopRepairTrade();
}

void UInventoryNetComponent::RequestRepair(AActor* Repairer, EEquipmentSlot Slot, const FCoinValue& Price,
	const TArray<FRepairQuoteLine>& Displayed)
{
	if (bRepairPending)
		return;

	TArray<FRepairQuoteLine> Lines;
	FCoinValue Total;
	if (!PlayerInterface || PlayerInterface->GetTransactionBoolean() || !IsValid(Repairer) ||
		!CollectRepairQuote(Repairer, Slot, Lines, Total) || !Total.HasSameValue(Price) ||
		(!Displayed.IsEmpty() && Displayed != Lines))
	{
		OnRepairProcessed.Broadcast(false);
		return;
	}

	bRepairPending = true;
	PlayerInterface->SetTransactionBoolean(true);
	Server_RepairEquipment(Repairer, Slot, Total, Lines);
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::Server_RepairEquipment_Validate(AActor* Repairer, EEquipmentSlot Slot,
	const FCoinValue& Price, const TArray<FRepairQuoteLine>& Lines)
{
	if (Lines.Num() >= static_cast<int32>(EEquipmentSlot::Last))
		return false;

	return Slot == EEquipmentSlot::Unknown ? ValidatePlayerRepairAllEquipment(Price) :
		ValidatePlayerRepairEquipment(Slot, Price);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Server_RepairEquipment_Implementation(AActor* Repairer, EEquipmentSlot Slot,
	const FCoinValue& Price, const TArray<FRepairQuoteLine>& Lines)
{
	Client_RepairProcessed(ApplyRepair(Repairer, Slot, Price, Lines));
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Client_RepairProcessed_Implementation(bool bSuccess)
{
	if (!bRepairPending)
		return;

	bRepairPending = false;
	if (PlayerInterface)
		PlayerInterface->ResetTransaction();
	OnRepairProcessed.Broadcast(bSuccess);
}

// --- Staging ---

void UInventoryNetComponent::BeginStagingUpdate()
{
	++PendingStagingUpdates;
	OnStagingChanged.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::AcknowledgeStagingUpdate()
{
	TArray<FGuid> Reservations;
	UStagingAreaComponent* Items = PlayerInterface ? PlayerInterface->GetStagingAreaItems() : nullptr;
	if (Items)
	{
		for (const FInventoryEscrowItem& Entry : Items->GetStagingAreaItems())
			Reservations.Add(Entry.ReservationId);
	}

	UCoinComponent* Coins = PlayerInterface ? PlayerInterface->GetStagingAreaCoin() : nullptr;
	Client_StagingUpdated(Reservations, Coins ? Coins->GetPurseContent() : FCoinValue());
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Client_StagingUpdated_Implementation(const TArray<FGuid>& Reservations, FCoinValue Coins)
{
	PendingStagingUpdates = FMath::Max(0, PendingStagingUpdates - 1);
	ExpectedReservations = Reservations;
	ExpectedCoins = Coins;
	OnStagingChanged.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::IsStagingPending() const
{
	if (PendingStagingUpdates > 0 || !PlayerInterface)
		return true;

	// The reliable response can arrive before either replicated component.
	const UStagingAreaComponent* Items = PlayerInterface->GetStagingAreaItems();
	const UCoinComponent* Coins = PlayerInterface->GetStagingAreaCoin();
	if (!Items || !Coins || ExpectedReservations.Num() != Items->GetStagingAreaItems().Num())
		return true;

	for (int32 Index = 0; Index < ExpectedReservations.Num(); ++Index)
	{
		if (ExpectedReservations[Index] != Items->GetStagingAreaItems()[Index].ReservationId)
			return true;
	}

	const FCoinValue& Visible = Coins->GetPurseContent();
	return Visible.CopperPieces != ExpectedCoins.CopperPieces || Visible.SilverPieces != ExpectedCoins.SilverPieces ||
		Visible.GoldPieces != ExpectedCoins.GoldPieces || Visible.PlatinumPieces != ExpectedCoins.PlatinumPieces;
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Server_CancelStagingArea_Implementation()
{
	HandleCancelStagingArea();
	AcknowledgeStagingUpdate();
}

void UInventoryNetComponent::Server_ReturnStagingItem_Implementation(FGuid ReservationId)
{
	HandleReturnStagingItem(ReservationId);
	AcknowledgeStagingUpdate();
}

bool UInventoryNetComponent::RequestPendingDelivery(FGuid DeliveryId, FInventoryDeliveryDestination Destination)
{
	if (bDeliveryClaimPending || !ValidateClaimPendingDelivery(DeliveryId) ||
		!PlayerInterface->GetInventoryDeliveryComponent()->FindDelivery(DeliveryId))
		return false;

	const bool bAutomatic = Destination.Kind == EInventoryDeliveryDestinationKind::Automatic;
	if (!bAutomatic && !ValidateClaimPendingDeliveryAt(DeliveryId, Destination))
		return false;

	bDeliveryClaimPending = true;
	DeliveryClaimChanged.Broadcast(EDeliveryClaimStatus::Claiming, DeliveryId);
	if (bAutomatic)
		Server_ClaimPendingDelivery(DeliveryId);
	else
		Server_ClaimPendingDeliveryAt(DeliveryId, Destination);

	return true;
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::RequestAllPendingDeliveries()
{
	if (bDeliveryClaimPending || !PlayerInterface || !PlayerInterface->GetInventoryDeliveryComponent() ||
		PlayerInterface->GetInventoryDeliveryComponent()->GetPendingDeliveryCount() == 0)
		return;

	bDeliveryClaimPending = true;
	DeliveryClaimChanged.Broadcast(EDeliveryClaimStatus::Claiming, FGuid());
	Server_ClaimAllPendingDeliveries();
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Client_DeliveryClaimStatus_Implementation(EDeliveryClaimStatus Status, FGuid DeliveryId)
{
	if (Status != EDeliveryClaimStatus::ReturnRequired)
		bDeliveryClaimPending = false;

	DeliveryClaimChanged.Broadcast(Status, DeliveryId);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::Server_ClaimPendingDelivery_Implementation(FGuid DeliveryId)
{
	HandleClaimPendingDelivery(DeliveryId);
}

bool UInventoryNetComponent::Server_ClaimPendingDelivery_Validate(FGuid DeliveryId)
{
	return ValidateClaimPendingDelivery(DeliveryId);
}

void UInventoryNetComponent::Server_ClaimAllPendingDeliveries_Implementation()
{
	HandleClaimAllPendingDeliveries();
}

void UInventoryNetComponent::Server_ClaimPendingDeliveryAt_Implementation(FGuid DeliveryId,
	FInventoryDeliveryDestination Destination)
{
	HandleClaimPendingDeliveryAt(DeliveryId, Destination);
}

bool UInventoryNetComponent::Server_ClaimPendingDeliveryAt_Validate(FGuid DeliveryId,
	FInventoryDeliveryDestination Destination)
{
	return ValidateClaimPendingDeliveryAt(DeliveryId, Destination);
}

void UInventoryNetComponent::Server_TransferStagingToActor_Implementation(AActor* TargetActor)
{
	HandleTransferStagingToActor(TargetActor);
}

bool UInventoryNetComponent::Server_TransferStagingToActor_Validate(AActor* TargetActor)
{
	return ValidateTransferStagingToActor(TargetActor);
}

void UInventoryNetComponent::Server_MoveEquipmentToStagingArea_Implementation(int32 InItemId, EEquipmentSlot OutSlot)
{
	if (ValidateMoveEquipmentToStagingArea(InItemId, OutSlot))
		HandleMoveEquipmentToStagingArea(InItemId, OutSlot);
	AcknowledgeStagingUpdate();
}

bool UInventoryNetComponent::Server_MoveEquipmentToStagingArea_Validate(int32 InItemId, EEquipmentSlot OutSlot)
{
	return InItemId > 0 && OutSlot > EEquipmentSlot::Unknown && OutSlot < EEquipmentSlot::Last;
}

void UInventoryNetComponent::Server_MoveInventoryItemToStagingArea_Implementation(int32 InItemId, int32 OutTopLeft,
                                                                                    EBagSlot OutSlot)
{
	if (OutSlot == EBagSlot::BankPool)
	{
		Client_BankRequestRejected();
	}
	else if (ValidateMoveInventoryItemToStagingArea(InItemId, OutTopLeft, OutSlot))
	{
		HandleMoveInventoryItemToStagingArea(InItemId, OutTopLeft, OutSlot);
	}
	AcknowledgeStagingUpdate();
}

bool UInventoryNetComponent::Server_MoveInventoryItemToStagingArea_Validate(int32 InItemId, int32 OutTopLeft,
                                                                              EBagSlot OutSlot)
{
	return InItemId > 0 && OutTopLeft >= 0 && OutTopLeft <= 4095 &&
		((OutSlot > EBagSlot::Unknown && OutSlot < EBagSlot::LastValidBag) || OutSlot == EBagSlot::BankPool);
}

// --- Keys ---

void UInventoryNetComponent::Server_PlayerAddKeyFromInventory_Implementation(int32 InTopLeft, EBagSlot InSlot,
                                                                              int32 InItemId)
{
	if (InSlot == EBagSlot::BankPool && (!CanUseBank() || !ValidatePlayerAddKeyFromInventory(InTopLeft, InSlot, InItemId)))
	{
		Client_BankRequestRejected();
		return;
	}
	HandlePlayerAddKeyFromInventory(InTopLeft, InSlot, InItemId);
}

bool UInventoryNetComponent::Server_PlayerAddKeyFromInventory_Validate(int32 InTopLeft, EBagSlot InSlot,
                                                                        int32 InItemId)
{
	return ValidatePlayerAddKeyFromInventory(InTopLeft, InSlot, InItemId);
}

void UInventoryNetComponent::Server_PlayerRemoveKeyToInventory_Implementation(int32 KeyId)
{
	HandlePlayerRemoveKeyToInventory(KeyId);
}

bool UInventoryNetComponent::Server_PlayerRemoveKeyToInventory_Validate(int32 KeyId)
{
	return ValidatePlayerRemoveKeyToInventory(KeyId);
}

// --- Trade ---

void UInventoryNetComponent::Server_PlayerRequestTrade_Implementation(ACharacter* OtherPlayerCharacter)
{
	HandlePlayerRequestTrade(OtherPlayerCharacter);
}

bool UInventoryNetComponent::Server_PlayerRequestTrade_Validate(ACharacter* OtherPlayerCharacter)
{
	return ValidatePlayerRequestTrade(OtherPlayerCharacter);
}

void UInventoryNetComponent::Server_PlayerRequestTradeWithItem_Implementation(ACharacter* OtherPlayerCharacter,
                                                                               int32 ItemID, EBagSlot BagSlot,
                                                                               int32 TopLeft)
{
	if (BagSlot != EBagSlot::BankPool)
		HandlePlayerRequestTradeWithItem(OtherPlayerCharacter, ItemID, BagSlot, TopLeft);
}

bool UInventoryNetComponent::Server_PlayerRequestTradeWithItem_Validate(ACharacter* OtherPlayerCharacter, int32 ItemID,
                                                                         EBagSlot BagSlot, int32 TopLeft)
{
	return ValidatePlayerRequestTradeWithItem(OtherPlayerCharacter, ItemID, BagSlot, TopLeft);
}

void UInventoryNetComponent::Server_PlayerAcceptTradeRequest_Implementation(ACharacter* RequestingPlayerCharacter)
{
	HandlePlayerAcceptTradeRequest(RequestingPlayerCharacter);
}

bool UInventoryNetComponent::Server_PlayerAcceptTradeRequest_Validate(ACharacter* RequestingPlayerCharacter)
{
	return ValidatePlayerAcceptTradeRequest(RequestingPlayerCharacter);
}

void UInventoryNetComponent::Server_PlayerDeclineTradeRequest_Implementation(ACharacter* RequestingPlayerCharacter)
{
	HandlePlayerDeclineTradeRequest(RequestingPlayerCharacter);
}

void UInventoryNetComponent::Server_PlayerAddItemToTrade_Implementation(int32 ItemID, EBagSlot BagSlot, int32 TopLeft)
{
	if (BagSlot != EBagSlot::BankPool)
		HandlePlayerAddItemToTrade(ItemID, BagSlot, TopLeft);
}

bool UInventoryNetComponent::Server_PlayerAddItemToTrade_Validate(int32 ItemID, EBagSlot BagSlot, int32 TopLeft)
{
	return ValidatePlayerAddItemToTrade(ItemID, BagSlot, TopLeft);
}

void UInventoryNetComponent::Server_PlayerRemoveItemFromTrade_Implementation(int32 SlotIndex, FGuid ReservationId)
{
	const UTradeComponent* Trade = GetTradeComponent();
	if (!Trade || !Trade->IsTrading() || !Trade->GetOurOffer().Items.IsValidIndex(SlotIndex))
		return;

	// Removing an earlier entry can move another item into the same slot before this request arrives.
	if (Trade->GetOurOffer().Items[SlotIndex].ReservationId == ReservationId)
		HandlePlayerRemoveItemFromTrade(SlotIndex);
}

void UInventoryNetComponent::Server_PlayerSetTradeCoin_Implementation(const FCoinValue& CoinAmount)
{
	HandlePlayerSetTradeCoin(CoinAmount);
}

bool UInventoryNetComponent::Server_PlayerSetTradeCoin_Validate(const FCoinValue& CoinAmount)
{
	return ValidatePlayerSetTradeCoin(CoinAmount);
}

void UInventoryNetComponent::Server_PlayerToggleTradeAcceptance_Implementation(bool bAccept, FGuid Revision)
{
	HandlePlayerToggleTradeAcceptance(bAccept, Revision);
}

void UInventoryNetComponent::Server_PlayerCancelTrade_Implementation()
{
	HandlePlayerCancelTrade();
}

//======================================================================================================================
// Default Handle* implementations
//======================================================================================================================

void UInventoryNetComponent::HandlePlayerMoveItem(int32 InTopLeft, EBagSlot InSlot, int32 InItemId, int32 OutTopLeft,
                                                   EBagSlot OutSlot)
{
	if (!PlayerInterface)
		return;

	if (InSlot == EBagSlot::BankPool && OutSlot == EBagSlot::BankPool)
	{
		PlayerInterface->GetBankComponent()->MoveItem(OutTopLeft, InTopLeft);
		PlayerInterface->ResetTransaction();
		return;
	}

	const float ItemDurability = PlayerInterface->PlayerRemoveItem(OutTopLeft, OutSlot);
	PlayerInterface->PlayerAddItemWithDurability(InTopLeft, InSlot, InItemId, ItemDurability);
	PlayerInterface->ResetTransaction();
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandlePlayerUnequipItem(int32 InTopLeft, EBagSlot InSlot, int32 InItemId,
                                                      EEquipmentSlot OutSlot)
{
	if (!PlayerInterface)
		return;

	IEquipmentInterface* Equipment = GetEquipmentInterface();
	if (!Equipment)
		return;

	float ItemDurability = 100.0f;
	Equipment->GetEquipmentComponent()->GetEquipmentDurability(OutSlot, ItemDurability);
	Equipment->UnequipItem(OutSlot);
	if (Equipment->GetEquippedItem(OutSlot))
	{
		Client_EquipmentRequestRejected(OutSlot);
		return;
	}
	PlayerInterface->PlayerAddItemWithDurability(InTopLeft, InSlot, InItemId, ItemDurability);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandlePlayerEquipItemFromInventory(int32 InItemId, EEquipmentSlot InSlot, int32 OutTopLeft,
                                                                 EBagSlot OutSlot)
{
	if (!PlayerInterface || !ValidatePlayerEquipItemFromInventory(InItemId, InSlot, OutTopLeft, OutSlot))
		return;

	IEquipmentInterface* Equipment = GetEquipmentInterface();
	if (!Equipment)
		return;

	const float ItemDurability = PlayerInterface->PlayerRemoveItem(OutTopLeft, OutSlot);
	Equipment->EquipItemWithDurability(InSlot, InItemId, ItemDurability);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandlePlayerSwapEquipment(int32 DroppedItemId, EEquipmentSlot DroppedInSlot,
                                                        int32 SwappedItemId, EEquipmentSlot DraggedOutSlot)
{
	if (!ValidatePlayerSwapEquipment(DroppedItemId, DroppedInSlot, SwappedItemId, DraggedOutSlot))
		return;
	IEquipmentInterface* Equipment = GetEquipmentInterface();
	if (!Equipment)
		return;

	const UInventoryItemEquipable* ItemToMove = Equipment->GetEquippedItem(DroppedInSlot);
	const UInventoryItemEquipable* DroppedItem = Equipment->GetEquippedItem(DraggedOutSlot);

	Equipment->GetEquipmentComponent()->RemoveItem(DroppedInSlot);
	if (ItemToMove)
		Equipment->HandleUnEquipmentEffect(DroppedInSlot, ItemToMove);
	Equipment->GetEquipmentComponent()->EquipItem(DroppedItem, DroppedInSlot);
	Equipment->HandleEquipmentEffect(DroppedInSlot, DroppedItem);

	Equipment->GetEquipmentComponent()->RemoveItem(DraggedOutSlot);
	Equipment->HandleUnEquipmentEffect(DraggedOutSlot, DroppedItem);
	if (ItemToMove)
	{
		Equipment->GetEquipmentComponent()->EquipItem(ItemToMove, DraggedOutSlot);
		Equipment->HandleEquipmentEffect(DraggedOutSlot, ItemToMove);
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandlePlayerAutoEquipItem(int32 InTopLeft, EBagSlot InSlot, int32 InItemId)
{
	if (!PlayerInterface)
		return;

	EEquipmentSlot SlotToEquip;
	if (!PlayerInterface->PlayerTryAutoEquip(InItemId, SlotToEquip))
		return;

	// Re-use the equip-from-inventory path
	HandlePlayerEquipItemFromInventory(InItemId, SlotToEquip, InTopLeft, InSlot);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandleTransferCoinTo(UCoinComponent* GivingComponent, UCoinComponent* ReceivingComponent,
                                                   const FCoinValue& RemovedCoinValue, const FCoinValue& AddedCoinValue)
{
	if (GivingComponent)
		GivingComponent->PayAndAdjust(RemovedCoinValue);

	if (ReceivingComponent)
		ReceivingComponent->AddCoins(AddedCoinValue);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandleDropItemFromInventory(int32 TopLeft, EBagSlot Slot, FVector DropLocation)
{
	// No sensible generic default - game subclass must override to spawn a world actor.
	UE_LOG(LogInventoryPlugin, Warning,
	       TEXT(
		       "UInventoryNetComponent::HandleDropItemFromInventory: No override provided. Item removed but not spawned in world."
	       ));
	if (PlayerInterface)
		PlayerInterface->PlayerRemoveItem(TopLeft, Slot);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandleDropItemFromEquipment(EEquipmentSlot Slot, FVector DropLocation)
{
	// No sensible generic default - game subclass must override to spawn a world actor.
	UE_LOG(LogInventoryPlugin, Warning,
	       TEXT(
		       "UInventoryNetComponent::HandleDropItemFromEquipment: No override provided. Item unequipped but not spawned in world."
	       ));
	if (IEquipmentInterface* Equipment = GetEquipmentInterface())
		Equipment->UnequipItem(Slot);
}

//----------------------------------------------------------------------------------------------------------------------
// Loot
//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandleLootActor(AActor* InputLootedActor)
{
	if (LootedActor || !InputLootedActor || !GetOwner())
		return;

	ILootableInterface* LootInterface = Cast<ILootableInterface>(InputLootedActor);
	if (!LootInterface || LootInterface->GetIsBeingLooted())
		return;

	AActor* Looter = PlayerInterface ? PlayerInterface->GetInventoryOwningActor() : GetOwner();
	if (!Looter)
		return;

	PreviousLootOwner = InputLootedActor->GetOwner();
	LootInterface->StartLooting(Looter);

	// Custom lootables may reject the looter. Do not publish a session unless the target accepted it.
	if (!LootInterface->GetIsBeingLooted())
	{
		if (InputLootedActor->GetOwner() != PreviousLootOwner)
			InputLootedActor->SetOwner(PreviousLootOwner);
		PreviousLootOwner = nullptr;
		return;
	}

	InputLootedActor->FlushNetDormancy();
	InputLootedActor->SetOwner(GetOwner());
	InputLootedActor->ForceNetUpdate();
	LootedActor = InputLootedActor;
	GetOwner()->ForceNetUpdate();
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandleStopLooting()
{
	AActor* SessionActor = LootedActor.Get();
	LootedActor = nullptr;

	if (!SessionActor)
	{
		PreviousLootOwner = nullptr;
		return;
	}

	// If ownership changed unexpectedly, never unlock or retarget another player's session.
	if (SessionActor->GetOwner() != GetOwner())
	{
		PreviousLootOwner = nullptr;
		GetOwner()->ForceNetUpdate();
		return;
	}

	AActor* Looter = PlayerInterface ? PlayerInterface->GetInventoryOwningActor() : GetOwner();
	if (ILootableInterface* Lootable = Cast<ILootableInterface>(SessionActor))
	{
		Lootable->StopLooting(Looter);
	}

	if (IsValid(SessionActor))
	{
		SessionActor->FlushNetDormancy();
		SessionActor->SetOwner(PreviousLootOwner);
		SessionActor->ForceNetUpdate();
	}

	PreviousLootOwner = nullptr;
	if (GetOwner())
		GetOwner()->ForceNetUpdate();
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandlePlayerLootItem(int32 InTopLeft, EBagSlot InSlot, int32 InItemId, int32 OutTopLeft)
{
	if (!PlayerInterface || !LootedActor)
	{
		RejectLootRequest();
		return;
	}

	ILootableInterface* Loot = Cast<ILootableInterface>(LootedActor);
	if (!OwnsActiveLootSession(Loot) || Loot->GetItemData(OutTopLeft) != InItemId)
	{
		RejectLootRequest();
		return;
	}

	// Preserve durability from loot pool
	float Durability = 100.0f;
	if (ULootPoolComponent* LootPool = Loot->GetLootPoolComponent())
	{
		for (const FMinimalItemStorage& ItemStorage : LootPool->GetBagConst())
		{
			if (ItemStorage.TopLeftID == OutTopLeft && ItemStorage.ItemID == InItemId)
			{
				Durability = ItemStorage.Durability;
				break;
			}
		}
	}

	Loot->RemoveItem(OutTopLeft);
	PlayerInterface->PlayerAddItemWithDurability(InTopLeft, InSlot, InItemId, Durability);
	if (LootedActor)
	{
		LootedActor->FlushNetDormancy();
		LootedActor->ForceNetUpdate();
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandlePlayerEquipItemFromLoot(int32 InItemId, EEquipmentSlot InSlot, int32 OutTopLeft)
{
	if (!LootedActor)
	{
		RejectLootRequest();
		return;
	}

	ILootableInterface* Loot = Cast<ILootableInterface>(LootedActor);
	IEquipmentInterface* Equipment = GetEquipmentInterface();
	if (!OwnsActiveLootSession(Loot) || !Equipment || Loot->GetItemData(OutTopLeft) != InItemId)
	{
		RejectLootRequest();
		return;
	}
	const UInventoryItemEquipable* Item = Cast<UInventoryItemEquipable>(
		UInventoryUtilities::GetItemFromID(InItemId, GetWorld()));
	if (!Item || !Equipment->GetEquipmentComponent()->CanEquipItemAt(Item, InSlot))
	{
		RejectLootRequest();
		return;
	}

	// Preserve durability from loot pool
	float Durability = 100.0f;
	if (ULootPoolComponent* LootPool = Loot->GetLootPoolComponent())
	{
		for (const FMinimalItemStorage& ItemStorage : LootPool->GetBagConst())
		{
			if (ItemStorage.TopLeftID == OutTopLeft && ItemStorage.ItemID == InItemId)
			{
				Durability = ItemStorage.Durability;
				break;
			}
		}
	}

	Loot->RemoveItem(OutTopLeft);
	Equipment->EquipItemWithDurability(InSlot, InItemId, Durability);
	if (LootedActor)
	{
		LootedActor->FlushNetDormancy();
		LootedActor->ForceNetUpdate();
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandlePlayerAutoLootAll()
{
	if (!PlayerInterface || !LootedActor)
		return;

	ILootableInterface* Loot = Cast<ILootableInterface>(LootedActor);
	if (!Loot || !Loot->GetLootPoolComponent())
		return;

	const TArray<FMinimalItemStorage> ItemsCopy = LootAllOrdering::Build(
		Loot->GetLootPoolComponent()->GetBagConst(), [this](int32 ItemId)
		{
			return UInventoryUtilities::GetItemFromID(ItemId, GetWorld());
		});
	for (const FMinimalItemStorage& ItemStorage : ItemsCopy)
	{
		EEquipmentSlot TriedSlot = EEquipmentSlot::Unknown;
		EBagSlot TriedBag = EBagSlot::Unknown;
		int32 InTopLeft = -1;

		if (PlayerInterface->PlayerTryAutoLootFunction(ItemStorage.ItemID, TriedSlot, InTopLeft, TriedBag))
		{
			if (TriedSlot != EEquipmentSlot::Unknown)
			{
				HandlePlayerEquipItemFromLoot(ItemStorage.ItemID, TriedSlot, ItemStorage.TopLeftID);
			}
			else if (TriedBag != EBagSlot::Unknown)
			{
				HandlePlayerLootItem(InTopLeft, TriedBag, ItemStorage.ItemID, ItemStorage.TopLeftID);
			}
		}
	}
}

//----------------------------------------------------------------------------------------------------------------------
// Merchant
//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandleMerchantTrade(AActor* InputMerchantActor)
{
	if (InputMerchantActor && InputMerchantActor->Implements<UMerchantInterface>())
	{
		MerchantActor = InputMerchantActor;
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandleStopMerchantTrade()
{
	MerchantActor = nullptr;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::HandlePlayerBuyFromMerchant(int32 ItemId, const FCoinValue& Price)
{
	IMerchantInterface* Merchant = Cast<IMerchantInterface>(MerchantActor);
	if (!PlayerInterface || !PlayerInterface->GetInventoryComponent() || !Merchant || !Merchant->HasItem(ItemId) ||
		!UInventoryUtilities::GetItemFromID(ItemId, GetWorld()))
		return false;

	UCoinComponent* Coins = PlayerInterface->GetCoinComponent();
	const FCoinValue ServerPrice = Merchant->GetItemPriceSell(ItemId);
	if (!Coins || !Price.IsNonNegative() || !ServerPrice.IsNonNegative() || ServerPrice.IsEmpty() ||
		!PlayerInterface->PlayerCanPayAmount(ServerPrice))
		return false;

	EEquipmentSlot Slot = EEquipmentSlot::Unknown;
	EBagSlot Bag = EBagSlot::Unknown;
	int32 TopLeft = INDEX_NONE;
	if (!PlayerInterface->PlayerTryAutoLootFunction(ItemId, Slot, TopLeft, Bag))
		return false;

	// Both placement operations can fail without a return value. Verify delivery before charging.
	if (Slot != EEquipmentSlot::Unknown)
	{
		IEquipmentInterface* Equipment = GetEquipmentInterface();
		if (!Equipment || Equipment->GetEquippedItem(Slot))
			return false;

		Equipment->EquipItem(Slot, ItemId);
		const UInventoryItemEquipable* Equipped = Equipment->GetEquippedItem(Slot);
		if (!Equipped || Equipped->ItemID != ItemId)
			return false;
	}
	else
	{
		if (Bag <= EBagSlot::Unknown || Bag >= EBagSlot::LastValidBag || TopLeft < 0 ||
			PlayerInterface->GetInventoryComponent()->GetItemAtIndex(Bag, TopLeft) > 0)
			return false;

		PlayerInterface->PlayerAddItem(TopLeft, Bag, ItemId);
		if (PlayerInterface->GetInventoryComponent()->GetItemAtIndex(Bag, TopLeft) != ItemId)
			return false;
	}

	Coins->PayAndAdjust(ServerPrice);
	Merchant->RemoveItemAmountIfNeeded(ItemId);
	Merchant->ReceiveCoin(ServerPrice);
	return true;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::HandlePlayerSellToMerchant(EBagSlot OutSlot, int32 ItemId, int32 TopLeft,
	const FCoinValue& Price)
{
	if (!PlayerInterface || OutSlot <= EBagSlot::Unknown || OutSlot >= EBagSlot::LastValidBag ||
		ItemId <= 0 || TopLeft < 0 || !PlayerInterface->GetInventoryComponent() ||
		PlayerInterface->PlayerGetItem(TopLeft, OutSlot) != ItemId)
		return false;

	IMerchantInterface* Merchant = Cast<IMerchantInterface>(MerchantActor);
	UCoinComponent* Coins = PlayerInterface->GetCoinComponent();
	const UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(ItemId, GetWorld());
	FText Reason;
	if (!Merchant || !Coins || !Item || !Merchant->CanAcceptItemType(Item, Reason))
		return false;

	const FCoinValue ServerPrice = Merchant->GetItemPriceBuy(ItemId);
	if (!Price.IsNonNegative() || !ServerPrice.IsNonNegative() || ServerPrice.IsEmpty() ||
		!Merchant->CanPayAmount(ServerPrice))
		return false;

	PlayerInterface->PlayerRemoveItem(TopLeft, OutSlot);
	if (PlayerInterface->GetInventoryComponent()->GetItemAtIndex(OutSlot, TopLeft) == ItemId)
		return false;

	Merchant->PayCoin(ServerPrice);
	Merchant->AddDynamicItem(ItemId);
	Coins->AddCoins(ServerPrice);
	return true;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::HandlePlayerSellEquippedItemToMerchant(EEquipmentSlot Slot, int32 ExpectedItemId)
{
	if (!PlayerInterface || !MerchantActor || !CanRemoveEquippedItem(Slot, ExpectedItemId))
		return false;

	IEquipmentInterface* Equipment = GetEquipmentInterface();
	IMerchantInterface* Merchant = Cast<IMerchantInterface>(MerchantActor);
	UCoinComponent* PlayerCoins = PlayerInterface->GetCoinComponent();
	const UInventoryItemEquipable* Item = Equipment ? Equipment->GetEquippedItem(Slot) : nullptr;
	FText RefusalReason;
	if (!Equipment || !Merchant || !PlayerCoins || !Item || !Merchant->CanAcceptItemType(Item, RefusalReason))
		return false;

	const FCoinValue ServerPrice = Merchant->GetItemPriceBuy(ExpectedItemId);
	if (!ServerPrice.IsNonNegative() || ServerPrice.IsEmpty() || !Merchant->CanPayAmount(ServerPrice))
		return false;

	Equipment->UnequipItem(Slot);
	if (Equipment->GetEquippedItem(Slot) != nullptr)
		return false;

	Merchant->PayCoin(ServerPrice);
	Merchant->AddDynamicItem(ExpectedItemId);
	PlayerCoins->AddCoins(ServerPrice);
	return true;
}

//----------------------------------------------------------------------------------------------------------------------
// Repair
//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandleRepairTrade(AActor* InputRepairerActor)
{
	if (InputRepairerActor)
		RepairerActor = InputRepairerActor;
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandleStopRepairTrade()
{
	RepairerActor = nullptr;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::CanUseRepairService(AActor* Repairer) const
{
	return IsValid(Repairer) && Repairer->Implements<URepairInterface>();
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::CollectRepairQuote(AActor* Repairer, EEquipmentSlot Slot,
	TArray<FRepairQuoteLine>& Lines, FCoinValue& Total) const
{
	Lines.Reset();
	Total = FCoinValue();
	IEquipmentInterface* Equipment = GetEquipmentInterface();
	const UEquipmentComponent* Gear = Equipment ? Equipment->GetEquipmentComponent() : nullptr;
	const auto* Service = Cast<IRepairInterface>(Repairer);
	if (!Gear || !Service || Slot >= EEquipmentSlot::Last)
		return false;

	const auto& Items = Gear->GetAllEquipment();
	int64 Copper = 0;
	for (int32 Index = 1; Index < Items.Num() && Index < static_cast<int32>(EEquipmentSlot::Last); ++Index)
	{
		const EEquipmentSlot Position = static_cast<EEquipmentSlot>(Index);
		const UInventoryItemEquipable* Item = Items[Index];
		if (!Item || (Slot != EEquipmentSlot::Unknown && Position != Slot))
			continue;

		FText Reason;
		float Wear = 0.f;
		if (!Service->CanRepairItem(Item, Reason) || !Gear->GetEquipmentDurability(Position, Wear))
			continue;

		const float Maximum = Item->GetTotalDurability();
		if (!FMath::IsFinite(Wear) || !FMath::IsFinite(Maximum) || Maximum <= 0.f || Wear >= Maximum)
			continue;

		const FCoinValue Cost = Service->CalculateRepairCost(Item->ItemID, Wear, Maximum);
		if (!Cost.IsNonNegative() || Cost.IsEmpty() || Gear->IsEquipmentSlotReserved(Position))
			return false;

		FRepairQuoteLine& Line = Lines.AddDefaulted_GetRef();
		Line.Slot = Position;
		Line.ItemID = Item->ItemID;
		Line.Copper = Cost.ToCopperValue();
		Copper += Line.Copper;
	}

	if (Lines.IsEmpty() || Copper / 1000 > MAX_int32)
		return false;

	Total = FCoinValue(Copper % 10, Copper / 10 % 10, Copper / 100 % 10, Copper / 1000);
	return true;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ApplyRepair(AActor* Repairer, EEquipmentSlot Slot, const FCoinValue& Price,
	const TArray<FRepairQuoteLine>& Lines)
{
	if (!PlayerInterface || !GetOwner()->HasAuthority() || Repairer != RepairerActor ||
		!CanUseRepairService(Repairer) || !Price.IsNonNegative())
		return false;

	// Equal totals alone cannot identify swapped gear or a different set of damaged items.
	TArray<FRepairQuoteLine> Current;
	FCoinValue Total;
	if (!CollectRepairQuote(Repairer, Slot, Current, Total) || Current != Lines || !Total.HasSameValue(Price))
		return false;

	UCoinComponent* Coins = PlayerInterface->GetCoinComponent();
	if (!Coins || !FCoinValue::CanPayWithChange(Coins->GetPurseContent(), Total) || !Coins->TryPayAndAdjust(Total))
		return false;

	UEquipmentComponent* Gear = GetEquipmentInterface()->GetEquipmentComponent();
	for (const FRepairQuoteLine& Line : Current)
	{
		const UInventoryItemEquipable* Item = Gear->GetItemAtSlot(Line.Slot);
		Gear->SetEquipmentDurability(Line.Slot, Item->GetTotalDurability());
	}

	if (auto* Merchant = Cast<IMerchantInterface>(Repairer))
		Merchant->ReceiveCoin(Total);

	OnEquipmentRepaired(Current, Total);
	Gear->EquipmentDispatcher_Server.Broadcast();
	return true;
}

//----------------------------------------------------------------------------------------------------------------------
// Staging
//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandleCancelStagingArea()
{
	if (!PlayerInterface)
		return;

	UCoinComponent* StagingCoin = PlayerInterface->GetStagingAreaCoin();
	UStagingAreaComponent* StagingItems = PlayerInterface->GetStagingAreaItems();
	UCoinComponent* PlayerCoin = PlayerInterface->GetCoinComponent();

	if (StagingCoin && StagingCoin->HasContent() && PlayerCoin)
	{
		const FCoinValue& Held = StagingCoin->GetPurseContent();
		const FCoinValue& Carried = PlayerCoin->GetPurseContent();
		// Leave any overflow in escrow instead of discarding it in AddCoins.
		const FCoinValue Refund(FMath::Min(Held.CopperPieces, MAX_int32 - Carried.CopperPieces),
			FMath::Min(Held.SilverPieces, MAX_int32 - Carried.SilverPieces),
			FMath::Min(Held.GoldPieces, MAX_int32 - Carried.GoldPieces),
			FMath::Min(Held.PlatinumPieces, MAX_int32 - Carried.PlatinumPieces));
		StagingCoin->RemoveCoins(Refund);
		PlayerCoin->AddCoins(Refund);
	}
	else if (StagingCoin && StagingCoin->HasContent())
	{
		UE_LOG(LogInventoryPlugin, Verbose,
		       TEXT("HandleCancelStagingArea skipped staging coin refund because player coin component is unavailable on %s"),
		       *GetNameSafe(GetOwner()));
	}

	if (StagingItems && !StagingItems->GetStagingAreaItems().IsEmpty())
	{
		TArray<FInventoryEscrowItem> UnresolvedItems;
		for (const FInventoryEscrowItem& ItemStorage : StagingItems->GetStagingAreaItems())
		{
			if (!TryReturnStagedItem(ItemStorage))
				UnresolvedItems.Add(ItemStorage);
		}
		StagingItems->SetStagingAreaItems(UnresolvedItems);
	}
}

void UInventoryNetComponent::HandleReturnStagingItem(FGuid ReservationId)
{
	if (!PlayerInterface || !ReservationId.IsValid())
		return;

	UStagingAreaComponent* StagingItems = PlayerInterface->GetStagingAreaItems();
	if (!StagingItems)
		return;

	const TArray<FInventoryEscrowItem>& Items = StagingItems->GetStagingAreaItems();
	const int32 ItemIndex = Items.IndexOfByPredicate(
		[ReservationId](const FInventoryEscrowItem& Item) { return Item.ReservationId == ReservationId; });
	if (!Items.IsValidIndex(ItemIndex))
		return;

	const FInventoryEscrowItem ItemToReturn = Items[ItemIndex];
	if (TryReturnStagedItem(ItemToReturn))
		StagingItems->RemoveItemFromStagingArea(ReservationId);
}

bool UInventoryNetComponent::TryReturnStagedItem(const FInventoryEscrowItem& ItemStorage)
{
	UWorld* World = GetWorld();
	// Late component teardown can outlive its world. Keep the escrow unresolved.
	if (!PlayerInterface || !IsValid(World))
		return false;

	const UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(ItemStorage.ItemID, World);
	const auto ReestablishReservation = [this, &ItemStorage, Item]()
	{
		if (!Item)
			return;
		if (ItemStorage.Source.Kind == EInventoryDeliveryDestinationKind::Bag)
		{
			if (UInventoryComponent* Inventory = PlayerInterface->GetInventoryComponent())
				Inventory->ReserveItemFootprint(ItemStorage.ReservationId, ItemStorage.Source.Bag, Item,
					ItemStorage.Source.TopLeft);
		}
		else if (const UInventoryItemEquipable* Equipable = Cast<UInventoryItemEquipable>(Item);
			Equipable && ItemStorage.Source.Kind == EInventoryDeliveryDestinationKind::Equipment)
		{
			if (IEquipmentInterface* Equipment = GetEquipmentInterface())
				if (UEquipmentComponent* Component = Equipment->GetEquipmentComponent())
					Component->ReservePendingDelivery(ItemStorage.ReservationId, Equipable,
						ItemStorage.Source.EquipmentSlot);
		}
	};

	bool bRestored = false;
	if (Item && ItemStorage.Source.Kind == EInventoryDeliveryDestinationKind::Bag)
	{
		if (UInventoryComponent* Inventory = PlayerInterface->GetInventoryComponent())
		{
			Inventory->ReleaseItemFootprint(ItemStorage.ReservationId);
			if (Inventory->CanPlaceItemAt(ItemStorage.Source.Bag, Item, ItemStorage.Source.TopLeft))
			{
				PlayerInterface->PlayerAddItemWithDurability(ItemStorage.Source.TopLeft,
					ItemStorage.Source.Bag, ItemStorage.ItemID, ItemStorage.Durability);
				bRestored = PlayerInterface->PlayerGetItem(ItemStorage.Source.TopLeft,
					ItemStorage.Source.Bag) == ItemStorage.ItemID;
			}
		}
	}
	else if (const UInventoryItemEquipable* Equipable = Cast<UInventoryItemEquipable>(Item);
		Equipable && ItemStorage.Source.Kind == EInventoryDeliveryDestinationKind::Equipment)
	{
		if (IEquipmentInterface* Equipment = GetEquipmentInterface())
		{
			UEquipmentComponent* EquipmentComponent = Equipment->GetEquipmentComponent();
			if (EquipmentComponent)
				EquipmentComponent->ReleasePendingDeliveryReservation(ItemStorage.ReservationId);
			if (EquipmentComponent && EquipmentComponent->CanEquipItemAt(Equipable,
				ItemStorage.Source.EquipmentSlot))
			{
				Equipment->EquipItemWithDurability(ItemStorage.Source.EquipmentSlot,
					ItemStorage.ItemID, ItemStorage.Durability);
				bRestored = Equipment->GetEquippedItem(ItemStorage.Source.EquipmentSlot) == Equipable;
			}
		}
	}

	if (bRestored)
		return true;

	UInventoryDeliveryComponent* DeliveryComponent = PlayerInterface->GetInventoryDeliveryComponent();
	if (DeliveryComponent && InventoryPlugin::StagingReturn::Route(ItemStorage,
		[DeliveryComponent](const FInventoryDeliveryRequest& Request)
		{
			return DeliveryComponent->TryDeliverOrQueue(Request);
		}))
	{
		return true;
	}

	ReestablishReservation();
	return false;
}

void UInventoryNetComponent::HandleClaimPendingDelivery(FGuid DeliveryId)
{
	HandleClaimPendingDeliveryAt(DeliveryId, FInventoryDeliveryDestination());
}

void UInventoryNetComponent::HandleClaimPendingDeliveryAt(FGuid DeliveryId,
	FInventoryDeliveryDestination Destination)
{
	UInventoryDeliveryComponent* Deliveries = PlayerInterface ? PlayerInterface->GetInventoryDeliveryComponent() : nullptr;
	const bool bAutomatic = Destination.Kind == EInventoryDeliveryDestinationKind::Automatic;
	EDeliveryClaimStatus Status = EDeliveryClaimStatus::Retry;
	if (Deliveries && Deliveries->FindDelivery(DeliveryId))
	{
		if (!Deliveries->ReserveDestination(DeliveryId, Destination))
			Status = bAutomatic ? EDeliveryClaimStatus::NoRoom : EDeliveryClaimStatus::InvalidDestination;
		else if (Deliveries->CommitClaim(DeliveryId, Destination))
			Status = EDeliveryClaimStatus::Complete;
	}
	Client_DeliveryClaimStatus(Status, DeliveryId);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandleClaimAllPendingDeliveries()
{
	UInventoryDeliveryComponent* Deliveries = PlayerInterface ? PlayerInterface->GetInventoryDeliveryComponent() : nullptr;
	if (!Deliveries)
	{
		Client_DeliveryClaimStatus(EDeliveryClaimStatus::Retry, FGuid());
		return;
	}

	FGuid FirstSkipped;
	for (const FGuid& DeliveryId : Deliveries->GetOrderedDeliveryIds())
	{
		FInventoryDeliveryDestination Destination;
		if (!Deliveries->ReserveDestination(DeliveryId, Destination))
		{
			if (!FirstSkipped.IsValid())
				FirstSkipped = DeliveryId;
			continue;
		}

		if (!Deliveries->CommitClaim(DeliveryId, Destination))
		{
			Client_DeliveryClaimStatus(EDeliveryClaimStatus::Retry, DeliveryId);
			return;
		}
	}
	Client_DeliveryClaimStatus(FirstSkipped.IsValid() ? EDeliveryClaimStatus::NoRoom : EDeliveryClaimStatus::Complete,
		FirstSkipped);
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandleTransferStagingToActor(AActor* TargetActor)
{
	// No sensible generic default for transferring staged items to an arbitrary actor.
	// Game subclasses may override this to apply their own transaction semantics.
	UE_LOG(LogInventoryPlugin, Warning,
	       TEXT(
		       "UInventoryNetComponent::HandleTransferStagingToActor: No override provided. Staging area not transferred."
	       ));
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandleMoveEquipmentToStagingArea(int32 InItemId, EEquipmentSlot OutSlot)
{
	if (!PlayerInterface || !CanRemoveEquippedItem(OutSlot, InItemId))
		return;

	IEquipmentInterface* Equipment = GetEquipmentInterface();
	UStagingAreaComponent* StagingItems = PlayerInterface->GetStagingAreaItems();
	if (!Equipment || !StagingItems)
		return;

	if (!StagingItems->HasCapacity())
		return;
	const UInventoryItemEquipable* Item = Equipment->GetEquippedItem(OutSlot);
	UEquipmentComponent* EquipComp = Equipment->GetEquipmentComponent();
	if (!Item || !EquipComp)
		return;

	FInventoryEscrowItem Escrow;
	Escrow.ItemID = InItemId;
	Escrow.Source = FInventoryDeliveryDestination::MakeEquipment(OutSlot);
	Escrow.ReservationId = FGuid::NewGuid();
	Escrow.EffectiveWeight = FMath::Max(0.0f, Item->GetWeight());
	EquipComp->GetEquipmentDurability(OutSlot, Escrow.Durability);

	Equipment->UnequipItem(OutSlot);
	if (Equipment->GetEquippedItem(OutSlot))
		return;
	if (!EquipComp->ReservePendingDelivery(Escrow.ReservationId, Item, OutSlot) ||
		!StagingItems->AddItemToStagingArea(Escrow))
	{
		EquipComp->ReleasePendingDeliveryReservation(Escrow.ReservationId);
		Equipment->EquipItemWithDurability(OutSlot, InItemId, Escrow.Durability);
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandleMoveInventoryItemToStagingArea(int32 InItemId, int32 OutTopLeft, EBagSlot OutSlot)
{
	if (!PlayerInterface)
		return;

	UStagingAreaComponent* StagingItems = PlayerInterface->GetStagingAreaItems();
	UInventoryComponent* InventoryComp = PlayerInterface->GetInventoryComponent();
	if (!StagingItems || !InventoryComp || !StagingItems->HasCapacity())
		return;

	if (OutSlot == EBagSlot::BankPool)
		return;

	const FMinimalItemStorage* Source = InventoryComp->GetBagConst(OutSlot).FindByPredicate(
		[OutTopLeft, InItemId](const FMinimalItemStorage& Entry)
		{
			return Entry.TopLeftID == OutTopLeft && Entry.ItemID == InItemId;
		});
	if (!Source)
		return;

	const float ItemDurability = Source->Durability;
	const UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(InItemId, GetWorld());
	if (!Item)
		return;

	FInventoryEscrowItem Escrow;
	Escrow.ItemID = InItemId;
	Escrow.Durability = ItemDurability;
	Escrow.Source = FInventoryDeliveryDestination::MakeBag(OutSlot, OutTopLeft);
	Escrow.ReservationId = FGuid::NewGuid();
	Escrow.EffectiveWeight = InventoryComp->GetEffectiveItemWeight(OutSlot, Item);

	PlayerInterface->PlayerRemoveItem(OutTopLeft, OutSlot);
	if (PlayerInterface->PlayerGetItem(OutTopLeft, OutSlot) == InItemId)
		return;

	if (!InventoryComp->ReserveItemFootprint(Escrow.ReservationId, OutSlot, Item, OutTopLeft) ||
		!StagingItems->AddItemToStagingArea(Escrow))
	{
		InventoryComp->ReleaseItemFootprint(Escrow.ReservationId);
		PlayerInterface->PlayerAddItemWithDurability(OutTopLeft, OutSlot, InItemId, ItemDurability);
	}
}

//----------------------------------------------------------------------------------------------------------------------
// Keys
//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandlePlayerAddKeyFromInventory(int32 InTopLeft, EBagSlot InSlot, int32 InItemId)
{
	if (PlayerInterface)
		PlayerInterface->Internal_PlayerAddKeyFromInventory(InTopLeft, InSlot, InItemId);
}

void UInventoryNetComponent::HandlePlayerRemoveKeyToInventory(int32 KeyId)
{
	if (PlayerInterface)
		PlayerInterface->Internal_PlayerRemoveKeyToInventory(KeyId);
}

//----------------------------------------------------------------------------------------------------------------------
// Trade
//----------------------------------------------------------------------------------------------------------------------

void UInventoryNetComponent::HandlePlayerRequestTrade(ACharacter* OtherPlayerCharacter)
{
	UTradeComponent* Trade = GetTradeComponent();
	if (Trade)
		Trade->StartTrade(OtherPlayerCharacter);
}

void UInventoryNetComponent::HandlePlayerRequestTradeWithItem(ACharacter* OtherPlayerCharacter, int32 ItemID,
                                                               EBagSlot BagSlot, int32 TopLeft)
{
	UTradeComponent* Trade = GetTradeComponent();
	if (Trade)
	{
		if (Trade->StartTrade(OtherPlayerCharacter))
			Trade->AddItemToOffer(ItemID, BagSlot, TopLeft);
	}
}

void UInventoryNetComponent::HandlePlayerAcceptTradeRequest(ACharacter* RequestingPlayerCharacter)
{
	// No-op by default - deprecated pattern. Override if needed.
}

void UInventoryNetComponent::HandlePlayerDeclineTradeRequest(ACharacter* RequestingPlayerCharacter)
{
	// No-op by default. Override to add chat notifications.
}

void UInventoryNetComponent::HandlePlayerAddItemToTrade(int32 ItemID, EBagSlot BagSlot, int32 TopLeft)
{
	if (UTradeComponent* Trade = GetTradeComponent(); Trade && Trade->IsTrading())
		Trade->AddItemToOffer(ItemID, BagSlot, TopLeft);
}

void UInventoryNetComponent::HandlePlayerRemoveItemFromTrade(int32 SlotIndex)
{
	if (UTradeComponent* Trade = GetTradeComponent(); Trade && Trade->IsTrading())
		Trade->RemoveItemFromOffer(SlotIndex);
}

void UInventoryNetComponent::HandlePlayerSetTradeCoin(const FCoinValue& CoinAmount)
{
	// Default: no-op. Override to set coin on trade component.
}

void UInventoryNetComponent::HandlePlayerToggleTradeAcceptance(bool bAccept, FGuid Revision)
{
	UTradeComponent* Trade = GetTradeComponent();
	if (Trade && Trade->IsTrading())
		Trade->SetAcceptance(bAccept, Revision);
}

void UInventoryNetComponent::HandlePlayerCancelTrade()
{
	UTradeComponent* Trade = GetTradeComponent();
	if (Trade && Trade->IsTrading())
		Trade->CancelTrade();
}

//======================================================================================================================
// Default Validate* implementations - built-in anti-cheat
//======================================================================================================================

bool UInventoryNetComponent::ValidatePlayerMoveItem(int32 InTopLeft, EBagSlot InSlot, int32 InItemId, int32 OutTopLeft,
                                                     EBagSlot OutSlot)
{
	if (!PlayerInterface)
		return false;

	if (InSlot == EBagSlot::BankPool || OutSlot == EBagSlot::BankPool)
	{
		const UBankComponent* Bank = PlayerInterface->GetBankComponent();
		const UInventoryComponent* Inventory = PlayerInterface->GetInventoryComponentConst();
		if (!Bank || !Inventory || !CanUseBank() || InItemId <= 0 || InTopLeft < 0 || OutTopLeft < 0)
			return false;

		if (OutSlot != EBagSlot::BankPool && (OutSlot <= EBagSlot::Unknown || OutSlot >= EBagSlot::LastValidBag))
			return false;
		if (PlayerInterface->PlayerGetItem(OutTopLeft, OutSlot) != InItemId)
			return false;

		const UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(InItemId, GetWorld());
		if (InSlot == EBagSlot::BankPool)
		{
			const int32 MovingFrom = OutSlot == EBagSlot::BankPool ? OutTopLeft : INDEX_NONE;
			return MovingFrom != InTopLeft && Bank->CanPlaceItemAt(Item, InTopLeft, MovingFrom);
		}

		return InSlot > EBagSlot::Unknown && InSlot < EBagSlot::LastValidBag &&
			Inventory->CanPlaceItemAt(InSlot, Item, InTopLeft);
	}

	const int32 SourceItemId = PlayerInterface->PlayerGetItem(OutTopLeft, OutSlot);
	if (SourceItemId != InItemId)
		return false;

	if ((InSlot == EBagSlot::Unknown || InSlot >= EBagSlot::LastValidBag) && InSlot != EBagSlot::BankPool)
		return false;

	if (InItemId <= 0)
		return false;

	const UInventoryItemBase* ItemBase = UInventoryUtilities::GetItemFromID(InItemId, GetWorld());
	return ItemBase != nullptr;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidatePlayerUnequipItem(int32 InTopLeft, EBagSlot InSlot, int32 InItemId,
                                                        EEquipmentSlot OutSlot)
{
	IEquipmentInterface* Equipment = GetEquipmentInterface();
	if (!Equipment || !PlayerInterface || !CanRemoveEquippedItem(OutSlot, InItemId))
		return false;

	const UInventoryItemEquipable* ConsideredItem = Equipment->GetEquippedItem(OutSlot);
	if (InSlot == EBagSlot::BankPool)
	{
		const UBankComponent* Bank = PlayerInterface->GetBankComponent();
		return Bank && CanUseBank() && Bank->CanPlaceItemAt(ConsideredItem, InTopLeft);
	}

	if (!PlayerInterface->GetInventoryComponent()->CanPlaceItemAt(InSlot, ConsideredItem, InTopLeft))
		return false;

	return true;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidatePlayerEquipItemFromInventory(int32 InItemId, EEquipmentSlot InSlot,
                                                                    int32 OutTopLeft, EBagSlot OutSlot)
{
	if (!PlayerInterface)
		return false;

	if (InItemId <= 0)
		return false;

	if (OutSlot == EBagSlot::BankPool && !CanUseBank())
		return false;
	if (PlayerInterface->PlayerGetItem(OutTopLeft, OutSlot) != InItemId)
		return false;

	IEquipmentInterface* Equipment = GetEquipmentInterface();
	if (!Equipment)
		return false;

	const UInventoryItemEquipable* LocalItem = Cast<UInventoryItemEquipable>(
		UInventoryUtilities::GetItemFromID(InItemId, GetWorld()));
	return LocalItem && LocalItem->ItemID > 0 &&
		Equipment->GetEquipmentComponent()->CanEquipItemAt(LocalItem, InSlot);
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidatePlayerSwapEquipment(int32 DroppedItemId, EEquipmentSlot DroppedInSlot,
                                                          int32 SwappedItemId, EEquipmentSlot DraggedOutSlot)
{
	IEquipmentInterface* Equipment = GetEquipmentInterface();
	if (!Equipment)
		return false;

	if (DroppedInSlot == EEquipmentSlot::Unknown || DraggedOutSlot == EEquipmentSlot::Unknown)
		return false;
	if (Equipment->GetEquipmentComponent()->IsEquipmentSlotReserved(DroppedInSlot) ||
		Equipment->GetEquipmentComponent()->IsEquipmentSlotReserved(DraggedOutSlot))
		return false;

	const UInventoryItemEquipable* DraggedItem = Equipment->GetEquippedItem(DraggedOutSlot);
	if (DraggedItem && DraggedItem->ItemID != DroppedItemId)
		return false;

	const UInventoryItemEquipable* DroppedInItem = Equipment->GetEquippedItem(DroppedInSlot);
	if (DroppedInItem && DroppedInItem->ItemID != SwappedItemId)
		return false;
	const UEquipmentComponent* EquipmentComponent = Equipment->GetEquipmentComponent();
	const UInventoryComponent* InventoryComponent = PlayerInterface ? PlayerInterface->GetInventoryComponent() : nullptr;
	if (!InventoryComponent ||
		(DraggedItem && !CanRemoveEquippedItemFromComponents(EquipmentComponent, InventoryComponent,
			DraggedOutSlot, DroppedItemId)) ||
		(DroppedInItem && !CanRemoveEquippedItemFromComponents(EquipmentComponent, InventoryComponent,
			DroppedInSlot, SwappedItemId)))
		return false;

	if (DraggedItem && DraggedItem->MultiSlotItem)
		return DroppedInItem && DroppedInItem->MultiSlotItem;

	return true;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidatePlayerAutoEquipItem(int32 InTopLeft, EBagSlot InSlot, int32 InItemId)
{
	if (!PlayerInterface)
		return false;

	return PlayerInterface->PlayerGetItem(InTopLeft, InSlot) == InItemId;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidateTransferCoinTo(UCoinComponent* GivingComponent,
                                                     UCoinComponent* ReceivingComponent,
                                                     const FCoinValue& RemovedCoinValue,
                                                     const FCoinValue& AddedCoinValue)
{
	if (!PlayerInterface)
		return false;

	if (!GivingComponent || !ReceivingComponent)
		return false;

	if (!RemovedCoinValue.IsNonNegative() || !AddedCoinValue.IsNonNegative())
		return false;

	if (!RemovedCoinValue.HasSameValue(AddedCoinValue))
		return false;

	const AActor* OwningActor = PlayerInterface->GetInventoryOwningActor();
	const auto IsPlayerOwnedCoin = [this, OwningActor](const UCoinComponent* CoinComponent)
	{
		const AActor* CoinOwner = CoinComponent ? CoinComponent->GetOwner() : nullptr;
		return CoinOwner && (CoinOwner == GetOwner() || CoinOwner == OwningActor);
	};

	if (!IsPlayerOwnedCoin(GivingComponent) || !IsPlayerOwnedCoin(ReceivingComponent))
		return false;

	if (GivingComponent == ReceivingComponent || RemovedCoinValue.IsEmpty())
		return false;

	if (const UTradeComponent* Trade = PlayerInterface->GetLocalTradeComponent())
	{
		const UCoinComponent* Offer = Trade->GetOurCoinComponent();
		if (GivingComponent == Offer || ReceivingComponent == Offer)
		{
			const UCoinComponent* Other = GivingComponent == Offer ? ReceivingComponent : GivingComponent;
			if (!Trade->IsTrading() || Other != PlayerInterface->GetCoinComponent())
				return false;
		}
	}

	const UCoinComponent* Bank = PlayerInterface->GetBankCoin();
	if (GivingComponent == Bank || ReceivingComponent == Bank)
	{
		const UCoinComponent* Other = GivingComponent == Bank ? ReceivingComponent : GivingComponent;
		if (!CanUseBank() || Other != PlayerInterface->GetCoinComponent())
			return false;
	}

	const UCoinComponent* Staging = PlayerInterface->GetStagingAreaCoin();
	if (GivingComponent == Staging || ReceivingComponent == Staging)
	{
		const UCoinComponent* Other = GivingComponent == Staging ? ReceivingComponent : GivingComponent;
		if (Other != PlayerInterface->GetCoinComponent())
			return false;
	}

	// Dragging coins debits the selected denominations. The debit cannot make change.
	const FCoinValue& Source = GivingComponent->GetPurseContent();
	const FCoinValue& Destination = ReceivingComponent->GetPurseContent();
	return FCoinValue::CanPay(Source, RemovedCoinValue) &&
		Destination.CopperPieces <= MAX_int32 - AddedCoinValue.CopperPieces &&
		Destination.SilverPieces <= MAX_int32 - AddedCoinValue.SilverPieces &&
		Destination.GoldPieces <= MAX_int32 - AddedCoinValue.GoldPieces &&
		Destination.PlatinumPieces <= MAX_int32 - AddedCoinValue.PlatinumPieces;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidateDropItemFromInventory(int32 TopLeft, EBagSlot Slot, FVector DropLocation)
{
	if (!PlayerInterface)
		return false;

	return PlayerInterface->PlayerGetItem(TopLeft, Slot) > 0;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidateDropItemFromEquipment(EEquipmentSlot Slot, FVector DropLocation)
{
	return CanRemoveEquippedItem(Slot);
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidateLootActor(AActor* InputLootedActor)
{
	return IsValid(InputLootedActor) && Cast<ILootableInterface>(InputLootedActor) != nullptr;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidatePlayerLootItem(int32 InTopLeft, EBagSlot InSlot, int32 InItemId, int32 OutTopLeft)
{
	return InTopLeft >= 0
		&& OutTopLeft >= 0
		&& InItemId > 0
		&& InSlot > EBagSlot::Unknown
		&& InSlot < EBagSlot::LastValidBag;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidatePlayerEquipItemFromLoot(int32 InItemId, EEquipmentSlot InSlot, int32 OutTopLeft)
{
	return InItemId > 0
		&& OutTopLeft >= 0
		&& InSlot > EEquipmentSlot::Unknown
		&& InSlot < EEquipmentSlot::Last;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidatePlayerBuyFromMerchant(int32 ItemId, const FCoinValue& Price)
{
	return ItemId >= 0 && Price.IsNonNegative();
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidatePlayerSellToMerchant(EBagSlot OutSlot, int32 ItemId, int32 TopLeft,
                                                            const FCoinValue& Price)
{
	return ItemId >= 0 && TopLeft >= 0 && Price.IsNonNegative();
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidatePlayerSellEquippedItemToMerchant(EEquipmentSlot Slot, int32 ExpectedItemId)
{
	return Slot > EEquipmentSlot::Unknown && Slot < EEquipmentSlot::Last && ExpectedItemId > 0;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidatePlayerRepairEquipment(EEquipmentSlot Slot, const FCoinValue& Price)
{
	return Slot > EEquipmentSlot::Unknown && Slot < EEquipmentSlot::Last && Price.IsNonNegative();
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidatePlayerRepairAllEquipment(const FCoinValue& TotalPrice)
{
	return TotalPrice.IsNonNegative();
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidateTransferStagingToActor(AActor* TargetActor)
{
	return TargetActor != nullptr;
}

bool UInventoryNetComponent::ValidateClaimPendingDelivery(FGuid DeliveryId)
{
	return PlayerInterface && DeliveryId.IsValid() && PlayerInterface->GetInventoryDeliveryComponent();
}

bool UInventoryNetComponent::ValidateClaimPendingDeliveryAt(FGuid DeliveryId,
	const FInventoryDeliveryDestination& Destination)
{
	if (!ValidateClaimPendingDelivery(DeliveryId))
		return false;
	if (Destination.Kind == EInventoryDeliveryDestinationKind::Bag)
		return Destination.Bag > EBagSlot::Unknown && Destination.Bag < EBagSlot::LastValidBag &&
			Destination.TopLeft >= 0 && Destination.TopLeft <= 4095;
	if (Destination.Kind == EInventoryDeliveryDestinationKind::Equipment)
		return Destination.EquipmentSlot > EEquipmentSlot::Unknown &&
			Destination.EquipmentSlot < EEquipmentSlot::Last;
	return false;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidateMoveEquipmentToStagingArea(int32 InItemId, EEquipmentSlot OutSlot)
{
	IEquipmentInterface* Equipment = GetEquipmentInterface();
	if (!Equipment)
		return false;

	const UInventoryItemEquipable* Item = Equipment->GetEquippedItem(OutSlot);
	return Item && Item->ItemID == InItemId &&
		!Equipment->GetEquipmentComponent()->IsEquipmentSlotReserved(OutSlot);
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidateMoveInventoryItemToStagingArea(int32 InItemId, int32 OutTopLeft, EBagSlot OutSlot)
{
	if (!PlayerInterface)
		return false;

	return PlayerInterface->PlayerGetItem(OutTopLeft, OutSlot) == InItemId;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidatePlayerAddKeyFromInventory(int32 InTopLeft, EBagSlot InSlot, int32 InItemId)
{
	if (!PlayerInterface)
		return false;

	return PlayerInterface->PlayerGetItem(InTopLeft, InSlot) == InItemId;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidatePlayerRemoveKeyToInventory(int32 KeyId)
{
	return PlayerInterface != nullptr;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidatePlayerRequestTrade(ACharacter* OtherPlayerCharacter)
{
	return OtherPlayerCharacter != nullptr;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidatePlayerRequestTradeWithItem(ACharacter* OtherPlayerCharacter, int32 ItemID,
                                                                  EBagSlot BagSlot, int32 TopLeft)
{
	if (!OtherPlayerCharacter || !PlayerInterface)
		return false;

	return PlayerInterface->PlayerGetItem(TopLeft, BagSlot) == ItemID;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidatePlayerAcceptTradeRequest(ACharacter* RequestingPlayerCharacter)
{
	return true;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidatePlayerAddItemToTrade(int32 ItemID, EBagSlot BagSlot, int32 TopLeft)
{
	if (BagSlot == EBagSlot::Unknown || !PlayerInterface)
		return false;

	return PlayerInterface->PlayerGetItem(TopLeft, BagSlot) == ItemID;
}

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryNetComponent::ValidatePlayerSetTradeCoin(const FCoinValue& CoinAmount)
{
	if (!PlayerInterface)
		return false;

	return PlayerInterface->PlayerCanPayAmount(CoinAmount);
}
