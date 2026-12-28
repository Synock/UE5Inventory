#include "Components/InventoryDeliveryComponent.h"

#include "InventoryPlugin.h"
#include "InventoryUtilities.h"
#include "Components/InventoryComponent.h"
#include "Components/EquipmentComponent.h"
#include "Interfaces/EquipmentInterface.h"
#include "Interfaces/InventoryPlayerInterface.h"
#include "Items/InventoryItemBase.h"
#include "Items/InventoryItemEquipable.h"
#include "Net/UnrealNetwork.h"

UInventoryDeliveryComponent::UInventoryDeliveryComponent()
{
	SetIsReplicatedByDefault(true);
	PrimaryComponentTick.bCanEverTick = false;
	PendingDeliveries.Owner = this;
}

void UInventoryDeliveryComponent::BeginPlay()
{
	Super::BeginPlay();
	PlayerInterface = Cast<IInventoryPlayerInterface>(GetOwner());
	PendingDeliveries.Owner = this;
}

void UInventoryDeliveryComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME_CONDITION(UInventoryDeliveryComponent, PendingDeliveries, COND_OwnerOnly);
}

void FPendingInventoryDeliveryArray::PostReplicatedReceive(
	const FFastArraySerializer::FPostReplicatedReceiveParameters&)
{
	if (Owner) Owner->BroadcastChanged();
}

void UInventoryDeliveryComponent::BroadcastChanged()
{
	DeliveriesChanged.Broadcast();
}

EInventoryDeliveryOutcome UInventoryDeliveryComponent::TryDeliverOrQueue(FInventoryDeliveryRequest Request)
{
	if (!GetOwner() || !GetOwner()->HasAuthority() || !PlayerInterface || Request.ItemID <= 0 ||
		!FMath::IsFinite(Request.Durability) || Request.Durability < 0.f || Request.Durability > 100.f ||
		Request.Reason > EInventoryDeliveryReason::EquipmentReturn)
		return EInventoryDeliveryOutcome::Rejected;

	// A retry must not place a second copy after space has opened up.
	if (Request.DeliveryId.IsValid())
	{
		if (const FPendingInventoryDelivery* Existing = FindDelivery(Request.DeliveryId))
		{
			if (Existing->ItemID != Request.ItemID || Existing->Reason != Request.Reason ||
				!FMath::IsNearlyEqual(Existing->Durability, Request.Durability))
				return EInventoryDeliveryOutcome::Rejected;

			return EInventoryDeliveryOutcome::Queued;
		}
	}

	const UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(Request.ItemID, GetWorld());
	if (!Item)
		return EInventoryDeliveryOutcome::Rejected;

	const UInventoryComponent* Inventory = PlayerInterface->GetInventoryComponentConst();
	if (!Inventory)
		return EInventoryDeliveryOutcome::Rejected;

	const auto PlaceInBag = [this, &Request](EBagSlot Bag, int32 TopLeft)
	{
		PlayerInterface->PlayerAddItemWithDurability(TopLeft, Bag, Request.ItemID, Request.Durability);
		return PlayerInterface->PlayerGetItem(TopLeft, Bag) == Request.ItemID;
	};

	if (Request.PreferredBag > EBagSlot::Unknown && Request.PreferredBag < EBagSlot::LastValidBag &&
		Request.PreferredTopLeft >= 0 && Inventory->CanPlaceItemAt(Request.PreferredBag, Item, Request.PreferredTopLeft) &&
		PlaceInBag(Request.PreferredBag, Request.PreferredTopLeft))
		return EInventoryDeliveryOutcome::Placed;

	if (Request.bAllowAutoEquip)
	{
		IEquipmentInterface* Equipment = PlayerInterface->GetEquipmentForInventory();
		EEquipmentSlot EquipmentSlot = EEquipmentSlot::Unknown;
		if (Equipment && Equipment->GetEquipmentComponent() &&
			PlayerInterface->PlayerTryAutoEquip(Request.ItemID, EquipmentSlot) && EquipmentSlot != EEquipmentSlot::Unknown)
		{
			Equipment->EquipItemWithDurability(EquipmentSlot, Request.ItemID, Request.Durability);
			if (Equipment->GetEquippedItem(EquipmentSlot) == Item)
				return EInventoryDeliveryOutcome::Placed;
		}
	}

	int32 TopLeft = INDEX_NONE;
	const EBagSlot Bag = Inventory->FindSuitableSlot(Item, TopLeft);
	if (Bag != EBagSlot::Unknown && TopLeft >= 0 && PlaceInBag(Bag, TopLeft))
		return EInventoryDeliveryOutcome::Placed;

	if (!Request.DeliveryId.IsValid())
		Request.DeliveryId = FGuid::NewGuid();

	FPendingInventoryDelivery Pending;
	Pending.DeliveryId = Request.DeliveryId;
	Pending.ItemID = Request.ItemID;
	Pending.Durability = Request.Durability;
	Pending.Reason = Request.Reason;
	const FDateTime Now = FDateTime::UtcNow();
	Pending.CreatedAtUnixMs = (Now.GetTicks() - FDateTime(1970, 1, 1).GetTicks()) / ETimespan::TicksPerMillisecond;
	PendingDeliveries.Items.Add(Pending);
	PendingDeliveries.MarkItemDirty(PendingDeliveries.Items.Last());

	if (PendingDeliveries.Items.Num() > OperationalWarningThreshold)
	{
		UE_LOG(LogInventoryPlugin, Warning, TEXT("Pending delivery queue for %s contains %d items"),
			*GetOwner()->GetName(), PendingDeliveries.Items.Num());
	}

	DeliveryQueuedServer.Broadcast(Pending);
	BroadcastChanged();
	return EInventoryDeliveryOutcome::Queued;
}

float UInventoryDeliveryComponent::GetPendingDeliveryWeight() const
{
	float Weight = 0.0f;
	for (const FPendingInventoryDelivery& Delivery : PendingDeliveries.Items)
		if (const UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(Delivery.ItemID, GetWorld()))
			Weight += FMath::Max(0.0f, Item->GetWeight());
	return Weight;
}

bool UInventoryDeliveryComponent::HasPendingDeliveryReason(EInventoryDeliveryReason Reason) const
{
	return PendingDeliveries.Items.ContainsByPredicate([Reason](const FPendingInventoryDelivery& Delivery)
	{
		return Delivery.Reason == Reason;
	});
}

bool UInventoryDeliveryComponent::ReserveBagDestination(const FGuid& DeliveryId, EBagSlot& OutBag, int32& OutTopLeft)
{
	const FPendingInventoryDelivery* Delivery = FindDelivery(DeliveryId);
	if (!GetOwner() || !GetOwner()->HasAuthority() || !Delivery || !FindBagDestination(*Delivery, OutBag, OutTopLeft))
		return false;
	const UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(Delivery->ItemID, GetWorld());
	UInventoryComponent* Inventory = PlayerInterface->GetInventoryComponent();
	return Inventory && Inventory->ReserveItemFootprint(DeliveryId, OutBag, Item, OutTopLeft);
}

bool UInventoryDeliveryComponent::ReserveDestination(const FGuid& DeliveryId,
	FInventoryDeliveryDestination& InOutDestination)
{
	const FPendingInventoryDelivery* Delivery = FindDelivery(DeliveryId);
	if (!GetOwner() || !GetOwner()->HasAuthority() || !Delivery || !PlayerInterface)
		return false;

	const UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(Delivery->ItemID, GetWorld());
	if (!Item)
		return false;

	if (InOutDestination.Kind == EInventoryDeliveryDestinationKind::Automatic)
	{
		EEquipmentSlot EquipmentSlot = EEquipmentSlot::Unknown;
		IEquipmentInterface* EquipmentInterface = PlayerInterface->GetEquipmentForInventory();
		UEquipmentComponent* Equipment = EquipmentInterface ? EquipmentInterface->GetEquipmentComponent() : nullptr;
		if (Equipment && PlayerInterface->PlayerTryAutoEquip(Delivery->ItemID, EquipmentSlot) &&
			EquipmentSlot != EEquipmentSlot::Unknown)
		{
			const UInventoryItemEquipable* Equipable = Cast<UInventoryItemEquipable>(Item);
			if (Equipable && Equipment->ReservePendingDelivery(DeliveryId, Equipable, EquipmentSlot))
			{
				InOutDestination = FInventoryDeliveryDestination::MakeEquipment(EquipmentSlot);
				return true;
			}
		}

		if (!FindBagDestination(*Delivery, InOutDestination.Bag, InOutDestination.TopLeft))
			return false;

		InOutDestination.Kind = EInventoryDeliveryDestinationKind::Bag;
	}

	if (InOutDestination.Kind == EInventoryDeliveryDestinationKind::Bag &&
		InOutDestination.Bag > EBagSlot::Unknown && InOutDestination.Bag < EBagSlot::LastValidBag)
	{
		UInventoryComponent* Inventory = PlayerInterface->GetInventoryComponent();
		return Inventory && Inventory->ReserveItemFootprint(DeliveryId, InOutDestination.Bag, Item,
			InOutDestination.TopLeft);
	}

	if (InOutDestination.Kind == EInventoryDeliveryDestinationKind::Equipment)
	{
		const UInventoryItemEquipable* Equipable = Cast<UInventoryItemEquipable>(Item);
		IEquipmentInterface* EquipmentInterface = PlayerInterface->GetEquipmentForInventory();
		UEquipmentComponent* Equipment = EquipmentInterface ? EquipmentInterface->GetEquipmentComponent() : nullptr;
		return Equipment && Equipable && Equipment->ReservePendingDelivery(DeliveryId, Equipable,
			InOutDestination.EquipmentSlot);
	}
	return false;
}

void UInventoryDeliveryComponent::ReleaseBagDestination(const FGuid& DeliveryId)
{
	if (PlayerInterface && PlayerInterface->GetInventoryComponent())
		PlayerInterface->GetInventoryComponent()->ReleaseItemFootprint(DeliveryId);
}

void UInventoryDeliveryComponent::ReleaseDestination(const FGuid& DeliveryId)
{
	ReleaseBagDestination(DeliveryId);
	if (PlayerInterface)
	{
		if (IEquipmentInterface* EquipmentInterface = PlayerInterface->GetEquipmentForInventory())
			if (UEquipmentComponent* Equipment = EquipmentInterface->GetEquipmentComponent())
				Equipment->ReleasePendingDeliveryReservation(DeliveryId);
	}
}

bool UInventoryDeliveryComponent::FindBagDestination(const FPendingInventoryDelivery& Delivery,
	EBagSlot& OutBag, int32& OutTopLeft) const
{
	OutBag = EBagSlot::Unknown;
	OutTopLeft = -1;
	if (!PlayerInterface || !Delivery.IsValid())
		return false;

	const UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(Delivery.ItemID, GetWorld());
	if (!Item)
		return false;

	const UInventoryComponent* Inventory = PlayerInterface->GetInventoryComponentConst();
	if (!Inventory)
		return false;

	OutBag = Inventory->FindSuitableSlot(Item, OutTopLeft);
	return OutBag != EBagSlot::Unknown && OutTopLeft >= 0;
}

bool UInventoryDeliveryComponent::CommitClaim(const FGuid& DeliveryId, EBagSlot Bag, int32 TopLeft,
	bool bBroadcastPersistence)
{
	return CommitClaim(DeliveryId, FInventoryDeliveryDestination::MakeBag(Bag, TopLeft), bBroadcastPersistence);
}

bool UInventoryDeliveryComponent::CommitClaim(const FGuid& DeliveryId,
	const FInventoryDeliveryDestination& Destination, bool bBroadcastPersistence)
{
	if (!GetOwner() || !GetOwner()->HasAuthority() || !PlayerInterface)
		return false;

	// Commit runs on the game thread. Release even on a failed or redirected retry.
	ReleaseDestination(DeliveryId);

	const int32 Index = PendingDeliveries.Items.IndexOfByPredicate(
		[&DeliveryId](const FPendingInventoryDelivery& Entry) { return Entry.DeliveryId == DeliveryId; });
	if (Index == INDEX_NONE)
		return false;

	const FPendingInventoryDelivery Delivery = PendingDeliveries.Items[Index];
	const UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(Delivery.ItemID, GetWorld());
	if (!Item)
		return false;

	bool bCommitted = false;
	if (Destination.Kind == EInventoryDeliveryDestinationKind::Bag &&
		Destination.Bag > EBagSlot::Unknown && Destination.Bag < EBagSlot::LastValidBag && Destination.TopLeft >= 0)
	{
		UInventoryComponent* Inventory = PlayerInterface->GetInventoryComponent();
		if (!Inventory)
			return false;
		if (Inventory->CanPlaceItemAt(Destination.Bag, Item, Destination.TopLeft))
		{
			PlayerInterface->PlayerAddItemWithDurability(Destination.TopLeft, Destination.Bag,
				Delivery.ItemID, Delivery.Durability);
			bCommitted = PlayerInterface->PlayerGetItem(Destination.TopLeft, Destination.Bag) == Delivery.ItemID;
		}
	}
	else if (Destination.Kind == EInventoryDeliveryDestinationKind::Equipment)
	{
		const UInventoryItemEquipable* Equipable = Cast<UInventoryItemEquipable>(Item);
		IEquipmentInterface* EquipmentInterface = PlayerInterface->GetEquipmentForInventory();
		UEquipmentComponent* Equipment = EquipmentInterface ? EquipmentInterface->GetEquipmentComponent() : nullptr;
		if (!Equipment || !Equipable)
			return false;
		if (Equipment->CanEquipItemAt(Equipable, Destination.EquipmentSlot))
		{
			Equipment->EquipItemWithDurability(Equipable, Destination.EquipmentSlot, Delivery.Durability);
			bCommitted = EquipmentInterface->GetEquippedItem(Destination.EquipmentSlot) == Equipable;
		}
	}

	if (!bCommitted)
		return false;
	PendingDeliveries.Items.RemoveAt(Index);
	PendingDeliveries.MarkArrayDirty();
	if (bBroadcastPersistence)
		DeliveryClaimedServer.Broadcast(Delivery.DeliveryId);
	BroadcastChanged();
	return true;
}

void UInventoryDeliveryComponent::AddLoadedDelivery(const FPendingInventoryDelivery& Delivery)
{
	if (!GetOwner() || !GetOwner()->HasAuthority() || !Delivery.IsValid() || FindDelivery(Delivery.DeliveryId))
		return;
	PendingDeliveries.Items.Add(Delivery);
	PendingDeliveries.MarkItemDirty(PendingDeliveries.Items.Last());
}

static bool DeliveryPrecedes(const FPendingInventoryDelivery& A, const FPendingInventoryDelivery& B)
{
	if (A.CreatedAtUnixMs != B.CreatedAtUnixMs)
		return A.CreatedAtUnixMs < B.CreatedAtUnixMs;

	return A.DeliveryId < B.DeliveryId;
}

//----------------------------------------------------------------------------------------------------------------------

TArray<FGuid> UInventoryDeliveryComponent::GetOrderedDeliveryIds() const
{
	// Fast arrays can swap entries on removal. Never sort the replicated storage on the client.
	TArray<const FPendingInventoryDelivery*> Ordered;
	Ordered.Reserve(PendingDeliveries.Items.Num());
	for (const FPendingInventoryDelivery& Delivery : PendingDeliveries.Items)
		Ordered.Add(&Delivery);

	Ordered.Sort(DeliveryPrecedes);
	TArray<FGuid> Ids;
	Ids.Reserve(Ordered.Num());
	for (const FPendingInventoryDelivery* Delivery : Ordered)
		Ids.Add(Delivery->DeliveryId);

	return Ids;
}

//----------------------------------------------------------------------------------------------------------------------

void UInventoryDeliveryComponent::SortLoadedDeliveries()
{
	PendingDeliveries.Items.Sort(DeliveryPrecedes);
	PendingDeliveries.MarkArrayDirty();
	BroadcastChanged();
}

const FPendingInventoryDelivery* UInventoryDeliveryComponent::FindDelivery(const FGuid& DeliveryId) const
{
	return PendingDeliveries.Items.FindByPredicate(
		[&DeliveryId](const FPendingInventoryDelivery& Entry) { return Entry.DeliveryId == DeliveryId; });
}
