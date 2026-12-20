#pragma once

#include "CoreMinimal.h"

namespace InventoryHUDPositioning
{
	FVector2D GetPreviewPosition(const FVector2D& Cursor, const FVector2D& Size, int32 ViewportX, int32 ViewportY);
	FVector2D ClampWindowPositionToViewport(const FVector2D& DesiredPosition, const FVector2D& DesiredSize,
	                                         int32 ViewportX, int32 ViewportY);
}
