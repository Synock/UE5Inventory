
#include "Items/InventoryItemEquipable.h"
#include "Definitions.h"

//----------------------------------------------------------------------------------------------------------------------

bool UInventoryItemEquipable::CanEquipInSlot(EEquipmentSlot Slot) const
{
	if (Slot == EEquipmentSlot::Unknown || Slot >= EEquipmentSlot::Last)
		return false;

	const auto Covers = [this](EEquipmentSlot Part)
	{
		return (EquipableSlotBitMask & (1u << static_cast<uint32>(Part))) != 0;
	};

	if (!Covers(Slot))
		return false;
	if (!MultiSlotItem)
		return true;

	// A garment with a built-in belt is stored once on the torso.
	if (Covers(EEquipmentSlot::Torso) && Covers(EEquipmentSlot::Waist))
		return Slot == EEquipmentSlot::Torso;
	if (Covers(EEquipmentSlot::Waist) && Covers(EEquipmentSlot::WaistBag1))
		return Slot == EEquipmentSlot::Waist;

	return Slot != EEquipmentSlot::WaistBag2 && Slot != EEquipmentSlot::BackPack2;
}
