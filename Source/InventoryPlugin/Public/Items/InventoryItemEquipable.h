#pragma once

#include "CoreMinimal.h"
#include "InventoryItemBase.h"
#include "Items/Interfaces/InventoryItemEquipableInterface.h"
#include "Items/Interfaces/InventoryItemWeaponInterface.h"
#include "Items/Interfaces/InventoryItemDurableInterface.h"

#include "InventoryItemEquipable.generated.h"

class UAnimInstance;
enum class EEquipmentSlot : uint8;

/**
 * Base class for equipable items with durability support.
 * Implements both IInventoryItemEquipableInterface and IInventoryItemDurableInterface.
 */
UCLASS()
class INVENTORYPLUGIN_API UInventoryItemEquipable : public UInventoryItemBase, public IInventoryItemEquipableInterface, public IInventoryItemWeaponInterface, public IInventoryItemDurableInterface
{
public:
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory|Equipable")
	bool Equipable = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Meta = (Bitmask, BitmaskEnum = "/Script/InventoryPlugin.EEquipmentSlot"),
		Category = "Inventory|Equipable")
	int32 EquipableSlotBitMask = 0;

	/// If true, this item will take all the slots defined in the EquipableSlotBitMask bitmask.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory|Equipable")
	bool MultiSlotItem = false;

	bool CanEquipInSlot(EEquipmentSlot Slot) const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory|Shield")
	bool Shield = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory|Weapon")
	bool Weapon = false;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Inventory|Equipable|Visual")
	USkeletalMesh* EquipmentMesh = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Inventory|Equipable|Visual")
	TArray<FMaterialOverride> EquipmentMeshMaterialOverride;

	/**
	 * Optional animation blueprint for an independently evaluated equipment overlay.
	 * Leave unset for the normal merged/leader-pose path. This is intended for secondary-motion
	 * solvers such as KawaiiPhysics whose garment bones must evaluate after the character pose.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Inventory|Equipable|Visual")
	TSubclassOf<UAnimInstance> EquipmentAnimInstanceClass;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory|Weapon")
	bool Unsheathable = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory|Equipable|Durability")
	float TotalDurability = 100.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory|Equipable|Durability")
	float DurabilityModifier = 1.0f;

	// IInventoryItemEquipableInterface Implementation
	virtual bool IsEquipable() const override { return Equipable; }
	virtual int32 GetEquipableSlotBitMask() const override { return EquipableSlotBitMask; }
	virtual bool IsMultiSlotItem() const override { return MultiSlotItem; }
	virtual bool IsShield() const override { return Shield; }
	virtual bool IsWeapon() const override { return Weapon; }
	virtual USkeletalMesh* GetEquipmentMesh() const override { return EquipmentMesh; }
	virtual const TArray<FMaterialOverride>& GetEquipmentMeshMaterialOverride() const override { return EquipmentMeshMaterialOverride; }
	virtual bool IsUnsheathable() const override { return Unsheathable; }

	// IInventoryItemDurableInterface Implementation
	virtual float GetTotalDurability() const override { return TotalDurability; }
	virtual float GetDurabilityModifier() const override { return DurabilityModifier; }

};
