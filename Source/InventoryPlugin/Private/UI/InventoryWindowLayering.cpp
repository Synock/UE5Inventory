#include "UI/InventoryWindowLayering.h"

#include "Blueprint/UserWidget.h"
#include "Components/PanelWidget.h"
#include "Components/Widget.h"
#include "UI/InventoryWindowLayerHost.h"

void InventoryWindowLayering::AddToViewportAboveSource(UUserWidget* ChildWindow, const UWidget* SourceWidget,
                                                        int32 FallbackZOrder)
{
	if (!ChildWindow)
	{
		return;
	}

	const UObject* Candidate = SourceWidget;
	while (Candidate)
	{
		if (Candidate->GetClass()->ImplementsInterface(UInventoryWindowLayerHost::StaticClass()))
		{
			IInventoryWindowLayerHost::Execute_AttachChildWindow(const_cast<UObject*>(Candidate), ChildWindow);
			return;
		}

		// Tabs created separately from their window only reach it through their live panel.
		const UWidget* Widget = Cast<UWidget>(Candidate);
		const UPanelWidget* Parent = Widget ? Widget->GetParent() : nullptr;
		Candidate = Parent ? Parent : Candidate->GetOuter();
	}

	ChildWindow->AddToViewport(FallbackZOrder);
}
