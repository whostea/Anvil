#pragma once

#include "CoreMinimal.h"
#include "AnvilTool.h"
#include "AnvilMeshActor.h"

/**
 * Block tool: drag a footprint on the surface under the cursor, release, move the mouse for height, click.
 * Stays active after each block so several can be drawn in a row (right-click / Escape leaves).
 */
class FAnvilBlockTool : public FAnvilTool
{
public:
	using FAnvilTool::FAnvilTool;

	virtual EAnvilActiveTool GetType() const override { return EAnvilActiveTool::BlockCreate; }
	virtual bool StepBack() override;
	virtual void OnMouseMove(FEditorViewportClient* ViewportClient, int32 MouseX, int32 MouseY) override;
	virtual bool OnInputKey(FEditorViewportClient* ViewportClient, FKey Key, EInputEvent Event) override;
	virtual void Render(const FSceneView* View, FPrimitiveDrawInterface* PDI) override;
	virtual void DrawHUD(FCanvas* Canvas, const FSceneView* View) override;
	virtual FString GetStatusText() const override;

private:
	enum class EStage : uint8 { Idle, Footprint, Height };

	FBox GetPreviewBox() const;
	void Commit();

	EStage Stage = EStage::Idle;
	bool bHasHoverPoint = false;
	FVector HoverPoint = FVector::ZeroVector;
	FVector BaseStart = FVector::ZeroVector;
	FVector BaseEnd = FVector::ZeroVector;
	double BasePlaneZ = 0.0;
	/** Remembered between blocks, so a row of walls keeps the same height. */
	double Height = 128.0;
};

/** Loop cut: hover an edge to preview the ring cut, click to commit. Scroll changes the number of cuts. */
class FAnvilLoopCutTool : public FAnvilTool
{
public:
	using FAnvilTool::FAnvilTool;

	virtual EAnvilActiveTool GetType() const override { return EAnvilActiveTool::LoopCut; }
	virtual bool Begin(FText& OutFailReason) override;
	virtual void OnMouseMove(FEditorViewportClient* ViewportClient, int32 MouseX, int32 MouseY) override;
	virtual bool OnInputKey(FEditorViewportClient* ViewportClient, FKey Key, EInputEvent Event) override;
	virtual void Render(const FSceneView* View, FPrimitiveDrawInterface* PDI) override;
	virtual FString GetStatusText() const override;

private:
	void Commit();

	int32 HoveredEdge = INDEX_NONE;
	double HoveredEdgeT = 0.5;
	bool bHasPreview = false;
	TArray<TPair<FVector3d, FVector3d>> PreviewSegments; // local space of the active brush
};

/** Knife: click two points (snapping to vertices, edges, edge midpoints) on one face to cut it. */
class FAnvilKnifeTool : public FAnvilTool
{
public:
	using FAnvilTool::FAnvilTool;

	virtual EAnvilActiveTool GetType() const override { return EAnvilActiveTool::KnifeCut; }
	virtual bool Begin(FText& OutFailReason) override;
	virtual bool StepBack() override;
	virtual void OnMouseMove(FEditorViewportClient* ViewportClient, int32 MouseX, int32 MouseY) override;
	virtual bool OnInputKey(FEditorViewportClient* ViewportClient, FKey Key, EInputEvent Event) override;
	virtual void Render(const FSceneView* View, FPrimitiveDrawInterface* PDI) override;
	virtual FString GetStatusText() const override;

private:
	void Click();

	bool bHasStart = false;
	bool bHasHover = false;
	FVector StartWorld = FVector::ZeroVector;
	FVector HoverWorld = FVector::ZeroVector;
};

/** Hammer clip tool: drag a line, the plane through it slices every selected brush. */
class FAnvilClipTool : public FAnvilTool
{
public:
	using FAnvilTool::FAnvilTool;

	virtual EAnvilActiveTool GetType() const override { return EAnvilActiveTool::ClipPlane; }
	virtual bool Begin(FText& OutFailReason) override;
	virtual bool StepBack() override;
	virtual void OnMouseMove(FEditorViewportClient* ViewportClient, int32 MouseX, int32 MouseY) override;
	virtual bool OnInputKey(FEditorViewportClient* ViewportClient, FKey Key, EInputEvent Event) override;
	virtual void Render(const FSceneView* View, FPrimitiveDrawInterface* PDI) override;
	virtual FString GetStatusText() const override;

private:
	void Commit(bool bExitToolAfter);

	bool bDraggingLine = false;
	bool bHasPlane = false;
	FVector PointA = FVector::ZeroVector;
	FVector PointB = FVector::ZeroVector;
	FVector PlaneOrigin = FVector::ZeroVector;
	FVector PlaneNormal = FVector::RightVector;
	/** Direction the cut plane contains besides the drawn line (world up for top-down cuts, else the view direction). */
	FVector PlaneDepthDir = FVector::UpVector;
};

/** Interactive bevel (edges or faces) and inset (faces): horizontal mouse travel sets the amount. */
class FAnvilBevelInsetTool : public FAnvilTool
{
public:
	FAnvilBevelInsetTool(UAnvilEditorMode& InMode, bool bInIsBevel) : FAnvilTool(InMode), bIsBevel(bInIsBevel) {}

	virtual EAnvilActiveTool GetType() const override { return bIsBevel ? EAnvilActiveTool::Bevel : EAnvilActiveTool::Inset; }
	virtual bool Begin(FText& OutFailReason) override;
	virtual void Cancel() override;
	virtual void OnMouseMove(FEditorViewportClient* ViewportClient, int32 MouseX, int32 MouseY) override;
	virtual bool OnInputKey(FEditorViewportClient* ViewportClient, FKey Key, EInputEvent Event) override;
	virtual void DrawHUD(FCanvas* Canvas, const FSceneView* View) override;
	virtual FString GetStatusText() const override;

private:
	void ApplyPreview();
	void Commit();

	const bool bIsBevel;
	bool bOnEdges = false;
	bool bHasAnchor = false;
	int32 AnchorMouseX = 0;
	int32 AnchorMouseY = 0;
	int32 LastMouseX = 0;
	int32 LastMouseY = 0;
	/** World units per pixel of the last move, so the guide can mark whole steps. */
	double LastUnitsPerPixel = 0.25;
	double BaseValue = 0.0;
	double CurrentValue = 0.0;
	TArray<int32> Elements;          // edge ids or group ids captured when the tool started
	TWeakObjectPtr<AAnvilMeshActor> Actor;
	FAnvilMeshSnapshot PreSnapshot;
};
