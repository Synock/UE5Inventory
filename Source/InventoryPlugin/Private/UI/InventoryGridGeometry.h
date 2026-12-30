#pragma once

#include "Layout/Geometry.h"

class UItemWidget;

namespace InventoryGridGeometry
{
	inline bool IsForegroundDivider(const UItemWidget* First, const UItemWidget* Second)
	{
		// Adjacent copies can have the same item ID, but each placement has its own widget.
		return !First || First != Second;
	}

	inline bool HasIntersection(const UItemWidget* TopLeft, const UItemWidget* TopRight,
		const UItemWidget* BottomLeft, const UItemWidget* BottomRight)
	{
		return IsForegroundDivider(TopLeft, TopRight) && IsForegroundDivider(BottomLeft, BottomRight) &&
			IsForegroundDivider(TopLeft, BottomLeft) && IsForegroundDivider(TopRight, BottomRight);
	}

	inline float DividerWidth(float Scale)
	{
		// Slate snaps box edges to pixels. Keep their separation a whole number of screen pixels.
		return FMath::Max(1, FMath::RoundToInt(Scale)) / Scale;
	}

	inline const FGeometry* ResolveGridGeometry(const FGeometry* CanvasGeometry, const FGeometry* BorderGeometry)
	{
		return CanvasGeometry ? CanvasGeometry : BorderGeometry;
	}

	inline FVector2D AbsoluteToGridLocal(const FGeometry& WidgetGeometry, const FGeometry* GridGeometry,
		const FVector2D& AbsolutePosition)
	{
		return GridGeometry
			? GridGeometry->AbsoluteToLocal(AbsolutePosition)
			: WidgetGeometry.AbsoluteToLocal(AbsolutePosition);
	}

	/** Both geometries must come from the same paint-space layout pass. */
	inline FVector2D GridOriginInWidgetLocal(const FGeometry& WidgetPaintGeometry,
		const FGeometry* GridPaintGeometry)
	{
		return GridPaintGeometry
			? WidgetPaintGeometry.AbsoluteToLocal(GridPaintGeometry->LocalToAbsolute(FVector2D::ZeroVector))
			: FVector2D::ZeroVector;
	}
}
