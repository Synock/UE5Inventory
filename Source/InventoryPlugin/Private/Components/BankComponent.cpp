
#include "Components/BankComponent.h"

#include "BagStorage.h"
#include "Components/InventoryNetComponent.h"
#include "Interfaces/InventoryPlayerInterface.h"
#include "InventoryPlugin.h"
#include "InventoryUtilities.h"
#include "Items/InventoryItemBase.h"
#include "Net/UnrealNetwork.h"

UBankComponent::UBankComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

//----------------------------------------------------------------------------------------------------------------------

void UBankComponent::OnRep_BankPool()
{
	BankPoolDispatcher.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

int32 UBankComponent::GetItemAtIndex(int32 ID) const
{
	for (auto& Item : Items)
	{
		if (Item.TopLeftID == ID && !Item.bIsLocked)
			return Item.ItemID;
	}
	return -1;
}

//----------------------------------------------------------------------------------------------------------------------

bool UBankComponent::CanPlaceItemAt(const UInventoryItemBase* Item, int32 TopLeft, int32 MovingFrom) const
{
	if (!Item || !Item->Width || !Item->Height || TopLeft < 0 || TopLeft >= Width * Height)
		return false;

	GridBagSolver Solver(Width, Height);
	for (const FMinimalItemStorage& Entry : Items)
	{
		if (MovingFrom != INDEX_NONE && Entry.TopLeftID == MovingFrom && !Entry.bIsLocked)
			continue;

		const UInventoryItemBase* Stored = UInventoryUtilities::GetItemFromID(Entry.ItemID, GetWorld());
		if (!Stored || !Stored->Width || !Stored->Height || Entry.TopLeftID < 0 ||
			Entry.TopLeftID >= Width * Height || !Solver.IsRoomAvailable(Stored, Entry.TopLeftID))
			return false;

		Solver.RecordData(Stored, Entry.TopLeftID);
	}
	return Solver.IsRoomAvailable(Item, TopLeft);
}

//----------------------------------------------------------------------------------------------------------------------

void UBankComponent::MoveItem(int32 From, int32 To)
{
	if (GetOwnerRole() != ROLE_Authority)
		return;

	for (FMinimalItemStorage& Entry : Items)
	{
		if (Entry.TopLeftID != From || Entry.bIsLocked)
			continue;

		const UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(Entry.ItemID, GetWorld());
		if (!CanPlaceItemAt(Item, To, From))
			return;

		// Save one complete layout instead of separate remove and add requests.
		Entry.TopLeftID = To;
		BankReorganizeDispatcher.Broadcast();
		BankPoolDispatcher.Broadcast();
		return;
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UBankComponent::Reorganize_Implementation()
{
	IInventoryPlayerInterface* Player = Cast<IInventoryPlayerInterface>(GetOwner());
	const UInventoryNetComponent* Net = Player ? Player->GetInventoryNetComponent() : nullptr;
	if (!Net || !Net->CanUseBank() || Player->GetTransactionBoolean() || Items.IsEmpty() ||
		GetWorld()->GetTimeSeconds() < NextReorganization)
		return;

	struct FBankEntry
	{
		FMinimalItemStorage Storage;
		const UInventoryItemBase* Item;
	};

	TArray<FBankEntry> Entries;
	Entries.Reserve(Items.Num());
	for (const FMinimalItemStorage& Entry : Items)
	{
		if (Entry.bIsLocked)
			return;

		const UInventoryItemBase* Item = UInventoryUtilities::GetItemFromID(Entry.ItemID, GetWorld());
		if (!Item || !Item->Width || !Item->Height)
		{
			UE_LOG(LogInventoryPlugin, Warning, TEXT("Cannot reorganize bank with invalid item %d"), Entry.ItemID);
			return;
		}
		Entries.Add({Entry, Item});
	}

	Entries.StableSort([](const FBankEntry& A, const FBankEntry& B)
	{
		return A.Item->ItemSize > B.Item->ItemSize;
	});

	// First-fit can fail even when the original layout was valid.
	GridBagSolver Solver(Width, Height);
	TArray<FMinimalItemStorage> Replacement;
	Replacement.Reserve(Entries.Num());
	for (FBankEntry& Entry : Entries)
	{
		const int32 TopLeft = Solver.GetFirstValidTopLeft(Entry.Item);
		if (TopLeft == INDEX_NONE)
			return;

		Entry.Storage.TopLeftID = TopLeft;
		Solver.RecordData(Entry.Item, TopLeft);
		Replacement.Add(Entry.Storage);
	}

	Items = MoveTemp(Replacement);
	NextReorganization = GetWorld()->GetTimeSeconds() + ReorganizeDelay;
	BankReorganizeDispatcher.Broadcast();
	BankPoolDispatcher.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

bool UBankComponent::ReserveItemUse(const FGuid& Claim, int32 TopLeft, int32 ExpectedItemId)
{
	if (GetOwnerRole() != ROLE_Authority || !Claim.IsValid() || ItemUseReservations.Contains(Claim))
		return false;

	for (FMinimalItemStorage& Item : Items)
	{
		if (Item.TopLeftID != TopLeft || Item.ItemID != ExpectedItemId || Item.bIsLocked)
			continue;

		ItemUseReservations.Add(Claim, TopLeft);
		Item.bIsLocked = true;
		return true;
	}

	return false;
}

//----------------------------------------------------------------------------------------------------------------------

void UBankComponent::ReleaseItemUse(const FGuid& Claim)
{
	int32 TopLeft = INDEX_NONE;
	if (!ItemUseReservations.RemoveAndCopyValue(Claim, TopLeft))
		return;

	for (FMinimalItemStorage& Item : Items)
	{
		if (Item.TopLeftID == TopLeft)
		{
			Item.bIsLocked = false;
			return;
		}
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UBankComponent::RemoveItem(int32 TopLeftIndex)
{
	if (GetOwnerRole() != ROLE_Authority)
		return;

	for (int32 Index = 0; Index < Items.Num(); ++Index)
	{
		if (Items[Index].TopLeftID != TopLeftIndex || Items[Index].bIsLocked)
			continue;

		Items.RemoveAt(Index);
		BankItemRemoveDispatcher.Broadcast(TopLeftIndex);
		BankPoolDispatcher.Broadcast();
		return;
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UBankComponent::AddItem(int32 ItemID, int32 TopLeftIndex, float Durability)
{
	if (GetOwnerRole() != ROLE_Authority)
		return;

	FMinimalItemStorage NewItem;
	NewItem.ItemID = ItemID;
	NewItem.TopLeftID = TopLeftIndex;
	NewItem.Durability = Durability;

	Items.Add(NewItem);
	BankItemAddDispatcher.Broadcast(ItemID, TopLeftIndex, Durability);
	BankPoolDispatcher.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

void UBankComponent::BeginPlay()
{
	Super::BeginPlay();
}

//----------------------------------------------------------------------------------------------------------------------

void UBankComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UBankComponent, Items);
}
