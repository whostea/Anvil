#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/SLeafWidget.h"
#include "Styling/SlateBrush.h"
#include "InputCoreTypes.h"
#include "UObject/WeakObjectPtr.h"
#include "AnvilMeshOps.h"
#include "AnvilMeshActor.h"
#include "AnvilSettings.h"

class UAnvilEditorMode;
class UTexture2D;

/**
 * Interactive 2D UV canvas inside SAnvilFastTextureWindow.
 *
 * UV space is shown the way Unreal samples textures: U to the right, V downwards, so the texture tile on the
 * canvas looks exactly like it does on the faces. Shows the face material's texture tiled (the 0..1 tile at full
 * strength), the tile / snap grid, the UVs of the edited faces (filled, with their outline bright), a blue box
 * for the "1:1 world" size at the current texel density, and an orange box with eight handles that moves and
 * scales the UVs. A readout in the corner gives position and size in tiles and in pixels.
 */
class SAnvilUVCanvas : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SAnvilUVCanvas) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	/** Re-read the UVs of the edited faces. The view frames them when the edited faces changed (or when asked). */
	void RefreshFromSelection(bool bForceFrame = false);
	/** Frame the edited UVs on the next tick (the widget size is only known then). */
	void RequestFrame() { bPendingFrame = true; }

	// SWidget overrides
	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(640.f, 420.f); }
	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;
	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect,
		FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;
	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;
	virtual FReply OnMouseButtonUp(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;
	virtual FReply OnMouseMove(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;
	virtual void OnMouseLeave(const FPointerEvent& MouseEvent) override;
	virtual FReply OnMouseWheel(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;
	virtual FReply OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;
	virtual FCursorReply OnCursorQuery(const FGeometry& MyGeometry, const FPointerEvent& CursorEvent) const override;
	virtual void OnMouseCaptureLost(const FCaptureLostEvent& CaptureLostEvent) override;
	virtual bool SupportsKeyboardFocus() const override { return true; }

private:
	enum class EDragAction : uint8
	{
		None,
		PanView,
		MoveUV,
		ScaleNW, ScaleNE, ScaleSW, ScaleSE,
		ScaleN, ScaleS, ScaleW, ScaleE
	};

	UAnvilEditorMode* GetAnvilMode() const;
	FVector2D UVToScreen(const FVector2f& UV, const FVector2D& ViewSize) const;
	FVector2f ScreenToUV(const FVector2D& ScreenPos, const FVector2D& ViewSize) const;
	EDragAction HitTestHandles(const FVector2D& LocalPos, const FVector2D& ViewSize) const;
	void FrameSelection(const FVector2D& ViewSize);
	float SnapUVDelta(float Val) const;
	/** Ends the active drag. For UV drags: bCommit records ONE undo transaction for the whole drag, otherwise the pre-drag UVs are restored. */
	void FinishDrag(bool bCommit);
	/** Split the cached triangles' edges into outline (used once) and inner (shared) edges for drawing. */
	void RebuildEdgeCache();

	// Viewport camera in UV space
	FVector2D ViewPanUV = FVector2D(0.5, 0.5);
	float PixelsPerUVUnit = 220.0f;
	bool bPendingFrame = true;

	// Cached UV geometry for fast painting
	TArray<FAnvilUVTriangle2D> CachedTris;
	TArray<TPair<FVector2f, FVector2f>> OutlineEdges;
	TArray<TPair<FVector2f, FVector2f>> InnerEdges;
	FBox2f CachedUVBounds = FBox2f(ForceInit);
	FVector2f CachedWorldRefSize = FVector2f(1.f, 1.f);
	bool bHasValidUVs = false;
	/** Actor + faces the canvas showed last time; a change re-frames the view. */
	TWeakObjectPtr<AAnvilMeshActor> ShownActor;
	TArray<int32> ShownGroups;

	// Preview texture brush
	TWeakObjectPtr<UTexture2D> PreviewTexture;
	mutable FSlateBrush TextureBrush;

	// Hover / drag state
	EDragAction HoverAction = EDragAction::None;
	FVector2D LastMouseLocal = FVector2D(-1.0, -1.0);
	EDragAction ActiveDrag = EDragAction::None;
	FVector2D DragStartMouse = FVector2D::ZeroVector;
	FVector2D DragStartPanUV = FVector2D::ZeroVector;
	FVector2f DragStartUV = FVector2f::ZeroVector;
	FBox2f DragStartBounds = FBox2f(ForceInit);
	FAnvilMeshSnapshot DragPreSnapshot;
	/** Mouse button that started the active drag (other buttons are ignored until it is released) */
	FKey DragButton;
	/** Actor + faces captured when a UV drag starts, so the drag never depends on the editor mode / selection staying alive */
	TWeakObjectPtr<AAnvilMeshActor> DragActor;
	TArray<int32> DragGroupIDs;
	bool bDragChangedUVs = false;
};

/**
 * Dockable Fast Texture 2D UV Editor Window (Ctrl+G).
 * Matches Scythe / Source 2 Fast Texture Tool workflow:
 * Unwrap modes (Use Existing, Conforming, Square, Follow Quads [Length/Even/Length Avg], Planar),
 * UV flip/rotate/world-scale/fit, pixel grid snap, and live 2D UV box manipulation.
 */
class ANVILEDITOR_API SAnvilFastTextureWindow : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAnvilFastTextureWindow) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	void RefreshSelection(bool bAutoFrame = false);

private:
	UAnvilEditorMode* GetAnvilMode() const;
	void ApplyUnwrapMode(EAnvilUnwrapMode Mode);
	void ApplyUVTransformAction(const FText& TxName, TFunctionRef<void(UE::Geometry::FDynamicMesh3&, const TArray<int32>&)> Op);

	TSharedPtr<SAnvilUVCanvas> UVCanvas;
	TArray<TSharedPtr<int32>> SnapGridOptions;
	FSlateBrush BarBrush;
	FSlateBrush GroupBrush;
};
