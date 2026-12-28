#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "PendingDeliveryWidget.generated.h"

class UButton;
class UInventoryNetComponent;
enum class EDeliveryClaimStatus : uint8;
class UTextBlock;
class UInventoryDeliveryComponent;
class UPendingDeliverySlotWidget;

/** Generic, collapsible presentation for the owner's protected delivery queue. */
UCLASS()
class INVENTORYPLUGIN_API UPendingDeliveryWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual void NativeConstruct() override;
	virtual void NativeDestruct() override;
	virtual TSharedRef<SWidget> RebuildWidget() override;

	UFUNCTION(BlueprintCallable, Category="Inventory|Delivery")
	void Refresh();

	void ConfigureBrowser(UTextBlock* NameLabel, UTextBlock* SourceLabel, UTextBlock* CountLabel,
		UButton* Previous, UButton* Next, UWidget* Ornament);
	virtual FReply NativeOnMouseWheel(const FGeometry& Geometry, const FPointerEvent& Event) override;

protected:
	UPROPERTY(BlueprintReadWrite, meta=(BindWidgetOptional))
	TObjectPtr<UTextBlock> ItemNameText;

	UPROPERTY(BlueprintReadWrite, meta=(BindWidgetOptional))
	TObjectPtr<UTextBlock> QueueCountText;

	UPROPERTY(BlueprintReadWrite, meta=(BindWidgetOptional))
	TObjectPtr<UButton> ClaimButton;

	UPROPERTY(BlueprintReadWrite, meta=(BindWidgetOptional))
	TObjectPtr<UButton> ClaimAllButton;

	UPROPERTY(BlueprintReadWrite, meta=(BindWidgetOptional))
	TObjectPtr<UPendingDeliverySlotWidget> PendingItemSlot;

	UFUNCTION()
	void ClaimFirst();

	UFUNCTION()
	void ClaimAll();

private:
	UFUNCTION()
	void PreviousDelivery();

	UFUNCTION()
	void NextDelivery();

	void ShowSelection();
	void OnClaimStatus(EDeliveryClaimStatus Status, FGuid DeliveryId);
	void ClearNotice();

	TArray<FGuid> OrderedIds;
	FGuid SelectedId;
	FGuid NoticeId;
	FText Notice;
	FTimerHandle NoticeTimer;

	UPROPERTY(Transient)
	TObjectPtr<UInventoryNetComponent> Net;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> SourceText;

	UPROPERTY(Transient)
	TObjectPtr<UButton> PreviousButton;

	UPROPERTY(Transient)
	TObjectPtr<UButton> NextButton;

	UPROPERTY(Transient)
	TObjectPtr<UWidget> SingleOrnament;

	FText GetNativeItemText() const;
	FText GetNativeCountText() const;
	FReply HandleNativeClaim();
	FReply HandleNativeClaimAll();

	UPROPERTY()
	TObjectPtr<UInventoryDeliveryComponent> DeliveryComponent;
};
