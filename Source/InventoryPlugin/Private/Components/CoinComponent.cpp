#include "Components/CoinComponent.h"
#include "InventoryPlugin.h"
#include "GameFramework/Actor.h"
#include <Net/UnrealNetwork.h>

UCoinComponent::UCoinComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

//----------------------------------------------------------------------------------------------------------------------

void UCoinComponent::BeginPlay()
{
	Super::BeginPlay();
}

//----------------------------------------------------------------------------------------------------------------------

void UCoinComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UCoinComponent, bReplicatePurseToNonOwners);
	DOREPLIFETIME_CONDITION(UCoinComponent, PurseContent, COND_OwnerOnly);
	DOREPLIFETIME(UCoinComponent, PublicPurseContent);
}

//----------------------------------------------------------------------------------------------------------------------

void UCoinComponent::SyncPublicPurseContent()
{
	if (bReplicatePurseToNonOwners)
	{
		PublicPurseContent = PurseContent;
	}

	if (AActor* Owner = GetOwner(); Owner && Owner->HasActorBegunPlay())
	{
		Owner->FlushNetDormancy();
		Owner->ForceNetUpdate();
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UCoinComponent::SetReplicatePurseToNonOwners(bool bNewReplicatePurseToNonOwners)
{
	bReplicatePurseToNonOwners = bNewReplicatePurseToNonOwners;

	if (GetOwnerRole() == ROLE_Authority)
	{
		SyncPublicPurseContent();
	}
}

//----------------------------------------------------------------------------------------------------------------------

void UCoinComponent::OnRep_PurseData()
{
	PurseDispatcher.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

void UCoinComponent::EditCoinContent(int32 InputCP, int32 InputSP, int32 InputGP, int32 InputPP)
{
	if (GetOwnerRole() != ROLE_Authority)
	{
		UE_LOG(LogInventoryPlugin, Warning, TEXT("Client attempted to edit purse directly - blocked"));
		return;
	}

	const int64 NewCP = static_cast<int64>(PurseContent.CopperPieces) + InputCP;
	const int64 NewSP = static_cast<int64>(PurseContent.SilverPieces) + InputSP;
	const int64 NewGP = static_cast<int64>(PurseContent.GoldPieces) + InputGP;
	const int64 NewPP = static_cast<int64>(PurseContent.PlatinumPieces) + InputPP;

	// Clamp to valid range [0, INT32_MAX] to prevent underflow/overflow exploits
	PurseContent.CopperPieces = FMath::Clamp(NewCP, 0LL, static_cast<int64>(INT32_MAX));
	PurseContent.SilverPieces = FMath::Clamp(NewSP, 0LL, static_cast<int64>(INT32_MAX));
	PurseContent.GoldPieces = FMath::Clamp(NewGP, 0LL, static_cast<int64>(INT32_MAX));
	PurseContent.PlatinumPieces = FMath::Clamp(NewPP, 0LL, static_cast<int64>(INT32_MAX));

	SyncPublicPurseContent();
	PurseDispatcher_Server.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

void UCoinComponent::PayAndAdjust(const FCoinValue& Cost)
{
	TryPayAndAdjust(Cost);
}

//----------------------------------------------------------------------------------------------------------------------

bool UCoinComponent::TryPayAndAdjust(const FCoinValue& Cost)
{
	if (GetOwnerRole() != ROLE_Authority)
		return false;

	if (!Cost.IsNonNegative())
	{
		UE_LOG(LogInventoryPlugin, Warning, TEXT("Rejected negative PayAndAdjust cost on %s"), *GetName());
		return false;
	}

	if (!FCoinValue::CanPayWithChange(PurseContent, Cost))
	{
		UE_LOG(LogInventoryPlugin, Warning, TEXT("Rejected unaffordable PayAndAdjust cost on %s"), *GetName());
		return false;
	}

	FCoinValue Available = PurseContent;
	FCoinValue Debit = Cost;
	const int64 Balance = Available.ToCopperValue() - Cost.ToCopperValue();
	if (FCoinValue::RetrieveValue(Available, Debit) && FCoinValue::CanPay(Available, Debit) &&
		Available.ToCopperValue() - Debit.ToCopperValue() == Balance)
	{
		PurseContent = FCoinValue(Available.CopperPieces - Debit.CopperPieces,
			Available.SilverPieces - Debit.SilverPieces, Available.GoldPieces - Debit.GoldPieces,
			Available.PlatinumPieces - Debit.PlatinumPieces);
	}
	else
	{
		// Several lower denominations together can pay a price that no single stack covers.
		if (Balance / 1000 > MAX_int32)
			return false;
		PurseContent = FCoinValue(Balance % 10, Balance / 10 % 10, Balance / 100 % 10, Balance / 1000);
	}

	SyncPublicPurseContent();
	PurseDispatcher_Server.Broadcast();
	return true;
}

//----------------------------------------------------------------------------------------------------------------------

void UCoinComponent::PayAndAdjustSimple(const FCoinValue& Cost)
{
	if (GetOwnerRole() != ROLE_Authority)
		return;

	if (!Cost.IsNonNegative())
	{
		UE_LOG(LogInventoryPlugin, Warning, TEXT("Rejected negative PayAndAdjustSimple cost on %s"), *GetName());
		return;
	}

	const int64 NewValue = FMath::Max(PurseContent.ToCopperValue() - Cost.ToCopperValue(), 0LL);
	PurseContent = FCoinValue(static_cast<float>(FMath::Min(NewValue, static_cast<int64>(INT32_MAX))));

	UE_LOG(LogInventoryPlugin, Verbose, TEXT("PayAndAdjustSimple: %s"), *GetName());
	SyncPublicPurseContent();
	PurseDispatcher_Server.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

bool UCoinComponent::TryTransferTo(UCoinComponent* Destination, const FCoinValue& Debit, const FCoinValue& Credit)
{
	if (!IsValid(Destination) || Destination == this || GetOwnerRole() != ROLE_Authority ||
		Destination->GetOwnerRole() != ROLE_Authority || Debit.IsEmpty() || !Debit.IsNonNegative() ||
		!Credit.IsNonNegative() || !Debit.HasSameValue(Credit) || !FCoinValue::CanPay(PurseContent, Debit))
		return false;

	FCoinValue& Target = Destination->PurseContent;
	if (Target.CopperPieces > MAX_int32 - Credit.CopperPieces ||
		Target.SilverPieces > MAX_int32 - Credit.SilverPieces ||
		Target.GoldPieces > MAX_int32 - Credit.GoldPieces ||
		Target.PlatinumPieces > MAX_int32 - Credit.PlatinumPieces)
		return false;

	// Both balances must be final before trade, staging or persistence observers run.
	PurseContent.CopperPieces -= Debit.CopperPieces;
	PurseContent.SilverPieces -= Debit.SilverPieces;
	PurseContent.GoldPieces -= Debit.GoldPieces;
	PurseContent.PlatinumPieces -= Debit.PlatinumPieces;
	Target.CopperPieces += Credit.CopperPieces;
	Target.SilverPieces += Credit.SilverPieces;
	Target.GoldPieces += Credit.GoldPieces;
	Target.PlatinumPieces += Credit.PlatinumPieces;

	SyncPublicPurseContent();
	Destination->SyncPublicPurseContent();
	PurseDispatcher_Server.Broadcast();
	Destination->PurseDispatcher_Server.Broadcast();
	return true;
}

//----------------------------------------------------------------------------------------------------------------------

void UCoinComponent::RemoveCoins(const FCoinValue& CoinValue)
{
	if (GetOwnerRole() != ROLE_Authority)
		return;

	if (!CoinValue.IsNonNegative())
	{
		UE_LOG(LogInventoryPlugin, Warning, TEXT("Rejected negative RemoveCoins value on %s"), *GetName());
		return;
	}

	EditCoinContent(-CoinValue.CopperPieces, -CoinValue.SilverPieces,
	                -CoinValue.GoldPieces, -CoinValue.PlatinumPieces);
}

//----------------------------------------------------------------------------------------------------------------------

void UCoinComponent::AddCoins(const FCoinValue& CoinValue)
{
	if (GetOwnerRole() != ROLE_Authority)
		return;

	if (!CoinValue.IsNonNegative())
	{
		UE_LOG(LogInventoryPlugin, Warning, TEXT("Rejected negative AddCoins value on %s"), *GetName());
		return;
	}

	EditCoinContent(CoinValue.CopperPieces, CoinValue.SilverPieces,
	                CoinValue.GoldPieces, CoinValue.PlatinumPieces);
}

//----------------------------------------------------------------------------------------------------------------------

void UCoinComponent::LootPurse(UCoinComponent* OtherPurse)
{

	if (GetOwnerRole() != ROLE_Authority)
	{
		UE_LOG(LogInventoryPlugin, Warning, TEXT("Client attempted to loot purse - blocked"));
		return;
	}

	// Validate other purse exists and is not self
	if (!OtherPurse || OtherPurse == this)
	{
		UE_LOG(LogInventoryPlugin, Warning, TEXT("Invalid purse loot attempt"));
		return;
	}

	AActor* OtherOwner = OtherPurse->GetOwner();
	if (!OtherOwner)
	{
		UE_LOG(LogInventoryPlugin, Warning, TEXT("Other purse has no owner"));
		return;
	}

	// TODO: Add lootability check via ILootableInterface when available
	// For now, we assume the GameMode has already validated loot rights

	AddCoins(OtherPurse->GetPurseContent());
	OtherPurse->ClearPurse();
}

//----------------------------------------------------------------------------------------------------------------------

const FCoinValue& UCoinComponent::GetPurseContent() const
{
	return bReplicatePurseToNonOwners ? PublicPurseContent : PurseContent;
}

#if WITH_AUTOMATION_WORKER
void UCoinComponent::SetPurseContentForTests(const FCoinValue& NewPurseContent)
{
	PurseContent = NewPurseContent;
	SyncPublicPurseContent();
}
#endif

//----------------------------------------------------------------------------------------------------------------------

void UCoinComponent::ClearPurse()
{
	PurseContent = {0, 0, 0, 0};
	SyncPublicPurseContent();
	PurseDispatcher_Server.Broadcast();
}

//----------------------------------------------------------------------------------------------------------------------

bool UCoinComponent::HasContent()
{
	return PurseContent.CopperPieces != 0 || PurseContent.SilverPieces != 0 || PurseContent.GoldPieces != 0 ||
		PurseContent.PlatinumPieces != 0;
}

//----------------------------------------------------------------------------------------------------------------------

float UCoinComponent::GetTotalWeight()
{
	//for reference: 
	// 50ct volume 3.6191 cm3
	// 10cts volume 2.5
	// 5cts volume 2.4
	// plat 21.45 g/cm3
	// gold 19.3
	// silver 10.49
	// Copper 8.94
	constexpr float cpw = 8.94f * 3.62f;
	constexpr float spw = 10.49f * 3.62f;
	constexpr float gpw = 19.3 * 2.5;
	constexpr float ppw = 21.45f * 2.4f;

	return (PurseContent.CopperPieces * cpw + PurseContent.SilverPieces * spw + PurseContent.GoldPieces * gpw +
		PurseContent.PlatinumPieces * ppw) / 1000.;
}
