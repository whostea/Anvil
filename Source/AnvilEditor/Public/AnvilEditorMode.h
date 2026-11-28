#pragma once

#include "CoreMinimal.h"
#include "Tools/LegacyEdModeWidgetHelpers.h"
#include "Tools/LegacyEdModeInterfaces.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "GroupTopology.h"
#include "Operations/GroupTopologyDeformer.h"
#include "AnvilMeshActor.h"
#include "AnvilMeshOps.h"
#include "AnvilSettings.h"
#include "AnvilTool.h"
#include "AnvilEditorMode.generated.h"

class FAnvilEditorModeToolkit;
class FUICommandList;
class FMenuBuilder;

/**
 * Hammer / Source 2 style in-viewport level editor mode.
 *
 * The class is split over several files under Private/Mode by concern:
 *   AnvilEditorMode.cpp      lifecycle, active brush, undo, spawning, notifications
 *   AnvilMode_Selection.cpp  element selection, picking, hover, marquee, selection conversion
 *   AnvilMode_Transform.cpp  gizmo integration, sub-element drag, Shift+drag extrude
 *   AnvilMode_Input.cpp      keys, mouse, command bindings, tool ownership
 *   AnvilMode_ContextMenu.cpp right-click menu
 *   AnvilMode_Render.cpp     viewport overlay and HUD
 *   AnvilMode_Actions.cpp    mesh / UV / material / static-mesh actions
 * Interactive tools live in Private/Tools, one FAnvilTool subclass each.
 */
/**
 * Edge and vertex selections are indices into the brush topology, which is rebuilt (and renumbered) by every
 * operation. This remembers them by where they are, so a selection can be found again after an edit instead of
 * ending up on whatever element got the old number.
 */
struct FAnvilSelectionKeys
{
	TArray<TPair<FVector3d, FVector3d>> Edges;
	TArray<FVector3d> Corners;
};

UCLASS(Transient)
class ANVILEDITOR_API UAnvilEditorMode : public UBaseLegacyWidgetEdMode, public ILegacyEdModeSelectInterface
{
	GENERATED_BODY()

public:
	static const FEditorModeID EM_AnvilEditorModeId;

	UAnvilEditorMode();
	virtual ~UAnvilEditorMode() override;

	// UEdMode interface
	virtual void Enter() override;
	virtual void Exit() override;
	virtual void CreateToolkit() override;
	virtual bool UsesToolkits() const override { return true; }
	virtual void ActorSelectionChangeNotify() override;
	virtual void PostUndo() override;
	virtual bool ProcessEditDelete() override;
	virtual EEditAction::Type GetActionEditDelete() override;
	virtual bool GetPivotForOrbit(FVector& OutPivot) const override;
	virtual bool ComputeBoundingBoxForViewportFocus(AActor* Actor, UPrimitiveComponent* PrimitiveComponent, FBox& InOutBox) const override;

	// ILegacyEdModeWidgetInterface / UBaseLegacyWidgetEdMode overrides
	virtual bool UsesTransformWidget() const override;
	virtual bool UsesTransformWidget(UE::Widget::EWidgetMode CheckMode) const override;
	virtual bool ShouldDrawWidget() const override;
	virtual FVector GetWidgetLocation() const override;
	virtual bool AllowWidgetMove() override;
	virtual bool GetCustomDrawingCoordinateSystem(FMatrix& InMatrix, void* InData) override;
	virtual bool GetCustomInputCoordinateSystem(FMatrix& InMatrix, void* InData) override;
	virtual void Render(const FSceneView* View, FViewport* Viewport, FPrimitiveDrawInterface* PDI) override;
	virtual void DrawHUD(FEditorViewportClient* ViewportClient, FViewport* Viewport, const FSceneView* View, FCanvas* Canvas) override;

	// ILegacyEdModeViewportInterface overrides
	virtual bool MouseMove(FEditorViewportClient* ViewportClient, FViewport* Viewport, int32 x, int32 y) override;
	virtual bool MouseLeave(FEditorViewportClient* ViewportClient, FViewport* Viewport) override;
	virtual bool CapturedMouseMove(FEditorViewportClient* InViewportClient, FViewport* InViewport, int32 InMouseX, int32 InMouseY) override;
	virtual bool InputKey(FEditorViewportClient* ViewportClient, FViewport* Viewport, FKey Key, EInputEvent Event) override;
	virtual bool InputDelta(FEditorViewportClient* InViewportClient, FViewport* InViewport, FVector& InDrag, FRotator& InRot, FVector& InScale) override;
	virtual bool StartTracking(FEditorViewportClient* InViewportClient, FViewport* InViewport) override;
	virtual bool EndTracking(FEditorViewportClient* InViewportClient, FViewport* InViewport) override;
	virtual bool HandleClick(FEditorViewportClient* InViewportClient, HHitProxy* HitProxy, const FViewportClick& Click) override;
	virtual bool AllowsViewportDragTool() const override;

	// ILegacyEdModeSelectInterface
	virtual bool BoxSelect(FBox& InBox, bool InSelect = true) override;
	virtual bool FrustumSelect(const FConvexVolume& InFrustum, FEditorViewportClient* InViewportClient, bool InSelect = true) override;

	// =========================================================================
	// Active brush & element selection
	// =========================================================================
	/** The Anvil mode if it is the active level editor mode, otherwise null. */
	static UAnvilEditorMode* GetActiveMode();
	/** True while the user is working on Actor's geometry; its static mesh rebuild waits until this turns false. */
	bool IsBrushBeingEdited(const AAnvilMeshActor* Actor) const;
	AAnvilMeshActor* GetActiveMeshActor() const { return ActiveActor.Get(); }
	/** Make Actor the edited brush (optionally mirroring that into the editor's actor selection) and drop the element selection. */
	void SetActiveActor(AAnvilMeshActor* Actor, bool bSelectInEditor);
	void SyncActiveActorFromEditorSelection();
	/** Selected Anvil actors, falling back to the active brush when the editor selection holds none. */
	void GetSelectedAnvilActors(TArray<AAnvilMeshActor*>& OutActors) const;

	void SetSelectMode(EAnvilSelectMode NewMode);
	const TSet<int32>& GetSelectedGroups() const { return SelectedGroups; }
	const TSet<int32>& GetSelectedEdges() const { return SelectedEdges; }
	const TSet<int32>& GetSelectedCorners() const { return SelectedCorners; }
	int32 GetLastSelectedGroup() const { return LastSelectedGroup; }
	/** Number of selected elements in the current select mode. */
	int32 GetElementSelectionCount() const;
	bool HasElementSelection() const { return GetElementSelectionCount() > 0; }
	void SetFaceSelection(const TArray<int32>& GroupIDs);
	void SetEdgeSelection(const TArray<int32>& GroupEdgeIDs);
	void ClearElementSelection();
	/** Drop ids that no longer exist in the active brush topology. */
	void ValidateSelection();
	FAnvilSelectionKeys CaptureSelectionKeys() const;
	/** Re-select the edges / vertices of Keys in the current topology; the ones that no longer exist are dropped. */
	void RestoreSelectionFromKeys(const FAnvilSelectionKeys& Keys);
	/** Group edges of the active brush whose ends sit at the given points (either way round). */
	TArray<int32> FindEdgesByEndpoints(const TArray<TPair<FVector3d, FVector3d>>& Endpoints) const;
	/** World box around the selected elements of the active brush (around the whole brush in Object mode). */
	bool GetSelectionWorldBounds(FBox& OutBox) const;

	void SelectLoopAction();
	void SelectRingAction();
	void GrowSelectionAction();
	void ShrinkSelectionAction();
	void SelectAllAction();
	void InvertSelectionAction();

	// =========================================================================
	// Tools
	// =========================================================================
	/** Start a tool (starting the already active tool toggles it off). Select ends any tool. */
	void SetActiveTool(EAnvilActiveTool NewTool);
	/** Drop the active tool, reverting its preview. */
	void CancelActiveTool();
	/** Called by a tool that has committed and wants to hand control back to selection. */
	void FinishActiveTool();
	FAnvilTool* GetActiveTool() const { return ActiveTool.Get(); }
	FIntPoint GetLastMousePos() const { return LastMousePos; }

	// =========================================================================
	// Creating brushes
	// =========================================================================
	static void BuildPrimitiveMesh(EAnvilPrimitiveType Type, const FVector& Size, UE::Geometry::FDynamicMesh3& OutMesh, FString& OutLabel);
	/** Default footprint used by the quick-spawn commands. */
	static FVector GetDefaultPrimitiveSize(EAnvilPrimitiveType Type);
	/** Spawn a primitive whose bottom centre sits at WorldBaseCenter, select it and make it the active brush. */
	AAnvilMeshActor* SpawnPrimitiveAt(EAnvilPrimitiveType Type, const FVector& WorldBaseCenter, const FVector& Size);
	AAnvilMeshActor* SpawnPrimitiveInFrontOfCamera(EAnvilPrimitiveType Type);
	/** Spawn an Anvil actor holding Mesh. Must be called inside a transaction. Materials are copied from CopyMaterialsFrom, else the active/default material. */
	AAnvilMeshActor* SpawnMeshActor(UE::Geometry::FDynamicMesh3&& Mesh, const FTransform& Transform, const FString& Label, const AAnvilMeshActor* CopyMaterialsFrom);

	// =========================================================================
	// Mesh actions (each one is a single undo step)
	// =========================================================================
	void ActionExtrude();
	void ActionInset(double Distance);
	void ActionBevel(double Width, int32 Segments, double Roundness);
	void ActionConnect();
	void ActionDissolve();
	void ActionDeleteElements();
	void ActionFillHoles();
	/** Blender F: a face from the selected edges / vertices (two vertices: an edge, see Connect). */
	void ActionFill();
	void ActionBridge();
	void ActionFlipNormals();
	void ActionSubdivide();
	void ActionWeldVertices();
	void ActionMirrorX();
	void ActionExtractFaces();
	void ActionDetachFaces();
	void ActionMergeSelectedActors();
	void ActionSeparateIslands();

	// Material & UV actions
	void ActionApplyActiveMaterial();
	void ActionPickMaterial();
	/**
	 * Paint Material onto Actor as one undo step. With the mode active and HitGroupID part of the face selection the
	 * whole selection is painted, otherwise just that face; INDEX_NONE paints the selection or the whole brush.
	 * Static so it also serves a material dropped on a brush while the mode is not active.
	 */
	static void PaintMaterial(AAnvilMeshActor* Actor, int32 HitGroupID, UMaterialInterface* Material);
	void ActionApplyPlanarUV();
	void ActionUnwrapSquare();
	void ActionUnwrapFollowQuads();
	void ActionUnwrapConforming();

	// Static Mesh actor -> brush (brushes themselves are static meshes already, see AAnvilMeshActor)
	void ActionConvertStaticMeshToAnvil();

	// =========================================================================
	// Undo, UI plumbing
	// =========================================================================
	/**
	 * Run ActionFunc on TargetActor as one undoable step. If ActionFunc returns false the mesh is put back
	 * exactly as it was and nothing is recorded. Also used by the Fast Texture window.
	 */
	bool ExecuteWithUndo(const FText& Description, AAnvilMeshActor* TargetActor, TFunctionRef<bool()> ActionFunc);
	/** Record "PreSnapshot -> current mesh" for Actor into the transaction that is currently open. */
	void RecordMeshChange(AAnvilMeshActor* Actor, FAnvilMeshSnapshot&& PreSnapshot);
	void NotifyUVWindowRefresh();
	/** Recompute the gizmo pivot from the current selection. */
	void UpdateWidgetPivotAndBasis();

	TSharedPtr<FUICommandList> GetCommandList() const { return CommandList; }
	/** The right-click menu as a widget (also used by the smoke test to make sure it builds). */
	TSharedRef<SWidget> MakeContextMenuWidget();
	/** Toast in the corner of the editor: the reason an action did nothing, or the result of a long one. */
	static void Notify(const FText& Message, bool bIsError = false);
	static void RedrawViewports();

private:
	// --- AnvilMode_Input.cpp ---
	void BindCommands_Anvil();
	bool HandleMaterialRightButton(FEditorViewportClient* ViewportClient, bool bPick);
	bool HandleRightClick(FEditorViewportClient* InViewportClient, HHitProxy* HitProxy, const FViewportClick& Click);

	// --- AnvilMode_ContextMenu.cpp ---
	void SummonContextMenu(FEditorViewportClient* ViewportClient);
	void BuildContextMenu(FMenuBuilder& MenuBuilder);

	// --- AnvilMode_Selection.cpp ---
	bool HandleSelectionClick(FEditorViewportClient* InViewportClient, const FViewportClick& Click);
	/** Refresh hover ids for the cursor position. Returns true if anything changed. */
	bool UpdateHover(FEditorViewportClient* ViewportClient, int32 MouseX, int32 MouseY);
	bool ClearHover();
	/** Element of the current select mode under the cursor on the active brush, INDEX_NONE if none. */
	int32 PickElementUnderCursor(FEditorViewportClient* ViewportClient, int32 MouseX, int32 MouseY) const;
	TSet<int32>* GetCurrentSelectionSet();
	void OnSelectionChanged();

	// --- AnvilMode_Transform.cpp ---
	void BeginSubElementDrag(bool bShiftExtrude);
	void UpdateSubElementDrag(const FVector& WorldDelta, const FRotator& WorldRot, const FVector& LocalScale);
	void FinishSubElementDrag();
	void ResetDragDeformer();
	bool StartShiftExtrude(const FVector& WorldDragDir);
	/**
	 * Ctrl + move: find the surface under the cursor (the rest of this brush or anything else in the level) and
	 * set the drag so the selection lands on it. Returns false when the cursor is over nothing.
	 */
	bool TrySurfaceSnap(FEditorViewportClient* ViewportClient, FViewport* Viewport);
	/** Hide the engine's actor outline while editing elements (the mode draws its own), show it in Object mode. */
	void RefreshSelectionOutline();

	// --- AnvilMode_Actions.cpp ---
	/** Run a mesh edit on the active brush as one undo step. Op returns false to abort. */
	bool RunMeshAction(const FText& Description, TFunctionRef<bool(UE::Geometry::FDynamicMesh3&)> Op, bool bRecomputeNormals = true, bool bRebuildCollision = true);
	AAnvilMeshActor* RequireActiveActor() const;
	bool RequireFaces(int32 MinCount, const FText& ActionName) const;

	// Active edited actor & sub-element selection. Only the set matching the current select mode is non-empty.
	TWeakObjectPtr<AAnvilMeshActor> ActiveActor;
	TSet<int32> SelectedGroups;
	TSet<int32> SelectedEdges;
	TSet<int32> SelectedCorners;
	int32 LastSelectedGroup = INDEX_NONE;

	// Hover state
	int32 HoveredGroup = INDEX_NONE;
	int32 HoveredEdge = INDEX_NONE;
	int32 HoveredCorner = INDEX_NONE;

	// Double-click detection
	double LastClickTime = 0.0;
	int32 LastClickedElement = INDEX_NONE;

	// Gizmo pivot & coordinate frame
	FVector CachedWidgetLocation = FVector::ZeroVector;
	FMatrix CachedWidgetBasis = FMatrix::Identity;
	bool bHasValidWidgetPivot = false;

	// Active transform drag state (Move/Rotate/Scale and Shift+drag extrude)
	bool bIsDraggingSubElements = false;
	bool bPendingShiftExtrude = false;
	bool bDidShiftExtrudeThisDrag = false;
	FAnvilMeshSnapshot DragPreSnapshot;
	UE::Geometry::FGroupTopology DragTopologyCopy;
	UE::Geometry::FDynamicMesh3 DragBaseMeshCopy;
	TUniquePtr<UE::Geometry::FGroupTopologyDeformer> ActiveDeformer;
	FVector DragAccumulatedWorldDelta = FVector::ZeroVector;
	FRotator DragAccumulatedRot = FRotator::ZeroRotator;
	FVector DragAccumulatedScale = FVector::OneVector;
	FVector DragStartPivotLocal = FVector::ZeroVector;
	FTransform DragActorTransform = FTransform::Identity;
	/** Frame the scale handles act in, in brush space (identity = the brush axes). */
	FQuat DragScaleBasisLocal = FQuat::Identity;
	/** Ctrl surface snap is steering the current drag; DragSnapPoint / DragSnapNormal is what it landed on. */
	bool bDragSurfaceSnapped = false;
	FVector DragSnapPoint = FVector::ZeroVector;
	FVector DragSnapNormal = FVector::UpVector;
	/** Outer vertices of fins grown by Shift+dragging closed edges; the drag moves them directly. */
	TArray<int32> DragFinTipVerts;
	/** How every face of DragBaseMeshCopy is textured, so faces the drag bends keep their texture in place. */
	TMap<int32, FAnvilUVFrame> DragUVFrames;
	/** The drag moves nothing but fin tips (the deformer has no handles). */
	bool bDragFinOnly = false;

	// Tool, commands, cursor
	TUniquePtr<FAnvilTool> ActiveTool;
	/** The previously active tool, kept alive until the next one retires (a tool may finish itself from inside its own method). */
	TUniquePtr<FAnvilTool> RetiredTool;
	/** Set while the mode itself changes the editor's actor selection, so the change notification does not re-enter. */
	bool bSuppressSelectionSync = false;
	TSharedPtr<FUICommandList> CommandList;
	FIntPoint LastMousePos = FIntPoint::ZeroValue;
	/** World point under the cursor when the right-click menu opened ("create here" entries use it). */
	FVector ContextMenuWorldPoint = FVector::ZeroVector;
};
