// Viewport input: command bindings (hotkeys), mouse routing, tool ownership, right mouse button.
//
// Right mouse button rules (Hammer style):
//   RMB drag            -> always the camera, in every tool. The mode never consumes the RMB press.
//   RMB click           -> steps back / exits the active tool, otherwise opens the Anvil context menu.
//   Alt+RMB / Shift+RMB -> paint / pick a material on the face under the cursor.

#include "AnvilEditorMode.h"
#include "AnvilEditorCommands.h"
#include "AnvilEditorModule.h"
#include "AnvilMeshOps.h"
#include "AnvilSettings.h"
#include "AnvilViewportUtils.h"
#include "Tools/AnvilTools.h"

#include "Editor.h"
#include "EditorViewportClient.h"
#include "Engine/Selection.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Commands/InputBindingManager.h"
#include "Framework/Commands/UICommandList.h"
#include "Materials/MaterialInterface.h"

using namespace UE::Geometry;

// =========================================================================
// Command bindings
// =========================================================================

void UAnvilEditorMode::BindCommands_Anvil()
{
	CommandList = MakeShared<FUICommandList>();
	const FAnvilEditorCommands& C = FAnvilEditorCommands::Get();
	TWeakObjectPtr<UAnvilEditorMode> WeakThis(this);

	using FExec = TFunction<void(UAnvilEditorMode&)>;
	using FTest = TFunction<bool(const UAnvilEditorMode&)>;

	auto Map = [this, WeakThis](const TSharedPtr<FUICommandInfo>& Command, FExec Exec, FTest Can = nullptr, FTest Checked = nullptr)
	{
		FUIAction Action;
		const FName CommandName = Command->GetCommandName();
		Action.ExecuteAction = FExecuteAction::CreateLambda([WeakThis, Exec, CommandName]()
		{
			if (UAnvilEditorMode* Mode = WeakThis.Get())
			{
				// Hotkey, menu or button: every run counts towards the order of the viewport quick toolbar.
				FAnvilEditorState::Get().NoteCommandUsed(CommandName);
				Exec(*Mode);
				RedrawViewports();
			}
		});
		if (Can)
		{
			Action.CanExecuteAction = FCanExecuteAction::CreateLambda([WeakThis, Can]()
			{
				const UAnvilEditorMode* Mode = WeakThis.Get();
				return Mode && Can(*Mode);
			});
		}
		if (Checked)
		{
			Action.GetActionCheckState = FGetActionCheckState::CreateLambda([WeakThis, Checked]()
			{
				const UAnvilEditorMode* Mode = WeakThis.Get();
				return (Mode && Checked(*Mode)) ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
			});
		}
		CommandList->MapAction(Command, Action);
	};

	auto MapToggle = [&Map](const TSharedPtr<FUICommandInfo>& Command, bool FAnvilEditorState::* Member)
	{
		Map(Command,
			[Member](UAnvilEditorMode&) { FAnvilEditorState& S = FAnvilEditorState::Get(); S.*Member = !(S.*Member); },
			nullptr,
			[Member](const UAnvilEditorMode&) { return FAnvilEditorState::Get().*Member; });
	};

	auto MapSelectMode = [&Map](const TSharedPtr<FUICommandInfo>& Command, EAnvilSelectMode SelectMode)
	{
		Map(Command,
			[SelectMode](UAnvilEditorMode& M) { M.SetSelectMode(SelectMode); },
			nullptr,
			[SelectMode](const UAnvilEditorMode&) { return FAnvilEditorState::Get().SelectMode == SelectMode; });
	};

	auto MapTool = [&Map](const TSharedPtr<FUICommandInfo>& Command, EAnvilActiveTool Tool, FTest Can)
	{
		Map(Command,
			[Tool](UAnvilEditorMode& M) { M.SetActiveTool(Tool); },
			Can,
			[Tool](const UAnvilEditorMode&) { return FAnvilEditorState::Get().ActiveTool == Tool; });
	};

	// Predicates
	auto SelMode = []() { return FAnvilEditorState::Get().SelectMode; };
	const FTest HasBrush = [](const UAnvilEditorMode& M) { return M.GetActiveMeshActor() != nullptr; };
	const FTest InElementMode = [SelMode](const UAnvilEditorMode& M) { return M.GetActiveMeshActor() != nullptr && SelMode() != EAnvilSelectMode::Object; };
	const FTest HasFaces = [](const UAnvilEditorMode& M) { return M.GetActiveMeshActor() != nullptr && M.GetSelectedGroups().Num() > 0; };
	const FTest HasEdges = [](const UAnvilEditorMode& M) { return M.GetActiveMeshActor() != nullptr && M.GetSelectedEdges().Num() > 0; };
	const FTest HasFacesOrEdges = [](const UAnvilEditorMode& M) { return M.GetActiveMeshActor() != nullptr && (M.GetSelectedGroups().Num() > 0 || M.GetSelectedEdges().Num() > 0); };
	const FTest HasAnySelection = [](const UAnvilEditorMode& M) { return M.GetActiveMeshActor() != nullptr && M.HasElementSelection(); };

	// Selection modes
	MapSelectMode(C.ModeObject, EAnvilSelectMode::Object);
	MapSelectMode(C.ModeVertex, EAnvilSelectMode::Vertex);
	MapSelectMode(C.ModeEdge, EAnvilSelectMode::Edge);
	MapSelectMode(C.ModeFace, EAnvilSelectMode::Face);

	// Selection actions
	Map(C.SelectLoop, [](UAnvilEditorMode& M) { M.SelectLoopAction(); }, HasFacesOrEdges);
	Map(C.SelectRing, [](UAnvilEditorMode& M) { M.SelectRingAction(); }, HasEdges);
	Map(C.GrowSelection, [](UAnvilEditorMode& M) { M.GrowSelectionAction(); }, HasFaces);
	Map(C.ShrinkSelection, [](UAnvilEditorMode& M) { M.ShrinkSelectionAction(); }, HasFaces);
	Map(C.SelectAll, [](UAnvilEditorMode& M) { M.SelectAllAction(); }, InElementMode);
	Map(C.InvertSelection, [](UAnvilEditorMode& M) { M.InvertSelectionAction(); }, InElementMode);
	Map(C.ClearSelection, [](UAnvilEditorMode& M) { M.ClearElementSelection(); }, HasAnySelection);

	// Toggles
	MapToggle(C.ToggleHitBackfaces, &FAnvilEditorState::bHitBackfaces);
	MapToggle(C.ToggleTextureLockTranslation, &FAnvilEditorState::bTextureLockTranslation);
	MapToggle(C.ToggleTextureLockScale, &FAnvilEditorState::bTextureLockScale);
	MapToggle(C.ToggleTextureLockComponentEdits, &FAnvilEditorState::bTextureLockComponentEdits);
	MapToggle(C.ToggleAbsoluteGridSnap, &FAnvilEditorState::bAbsoluteWorldGridSnap);
	MapToggle(C.ToggleLocalGizmo, &FAnvilEditorState::bLocalGizmoSpace);
	MapToggle(C.ToggleShowDimensions, &FAnvilEditorState::bShowDimensions);
	MapToggle(C.ToggleWireframeOverlay, &FAnvilEditorState::bShowWireframeOverlay);
	Map(C.TogglePowerOfTwoGrid,
		[](UAnvilEditorMode&) { FAnvilEditorState& S = FAnvilEditorState::Get(); S.bPowerOfTwoGrid = !S.bPowerOfTwoGrid; S.SyncGridMode(); },
		nullptr,
		[](const UAnvilEditorMode&) { return FAnvilEditorState::Get().bPowerOfTwoGrid; });
	Map(C.ToggleShadedUnlit,
		[](UAnvilEditorMode&)
		{
			const bool bNext = !FAnvilEditorModule::Get().IsShadedUnlitEnabled();
			FAnvilEditorState::Get().bShadedUnlit = bNext;
			FAnvilEditorModule::Get().SetShadedUnlitEnabled(bNext);
		},
		nullptr,
		[](const UAnvilEditorMode&) { return FAnvilEditorModule::Get().IsShadedUnlitEnabled(); });

	// Grid
	Map(C.GridSmaller, [](UAnvilEditorMode&) { FAnvilEditorState::Get().StepGridSize(false); });
	Map(C.GridLarger, [](UAnvilEditorMode&) { FAnvilEditorState::Get().StepGridSize(true); });

	// Tools
	MapTool(C.ToolBlockCreate, EAnvilActiveTool::BlockCreate, nullptr);
	MapTool(C.ToolLoopCut, EAnvilActiveTool::LoopCut, HasBrush);
	MapTool(C.ToolKnifeCut, EAnvilActiveTool::KnifeCut, HasBrush);
	MapTool(C.ToolClipPlane, EAnvilActiveTool::ClipPlane, HasBrush);
	MapTool(C.ToolBevel, EAnvilActiveTool::Bevel, HasFacesOrEdges);
	MapTool(C.ToolInset, EAnvilActiveTool::Inset, HasFaces);

	// Mesh actions
	Map(C.ActionExtrude, [](UAnvilEditorMode& M) { M.ActionExtrude(); }, HasFacesOrEdges);
	Map(C.ActionConnect, [](UAnvilEditorMode& M) { M.ActionConnect(); },
		[](const UAnvilEditorMode& M) { return M.GetActiveMeshActor() != nullptr && (M.GetSelectedCorners().Num() >= 2 || M.GetSelectedEdges().Num() >= 2); });
	Map(C.ActionDissolve, [](UAnvilEditorMode& M) { M.ActionDissolve(); },
		[](const UAnvilEditorMode& M) { return M.GetActiveMeshActor() != nullptr && (M.GetSelectedEdges().Num() >= 1 || M.GetSelectedGroups().Num() >= 2); });
	Map(C.ActionDelete, [](UAnvilEditorMode& M) { M.ActionDeleteElements(); }, HasFacesOrEdges);
	Map(C.ActionFillHole, [](UAnvilEditorMode& M) { M.ActionFillHoles(); }, HasBrush);
	// When Fill cannot run, F falls through to the viewport's own "focus selection".
	Map(C.ActionFill, [](UAnvilEditorMode& M) { M.ActionFill(); },
		[](const UAnvilEditorMode& M) { return M.GetActiveMeshActor() != nullptr && (M.GetSelectedEdges().Num() >= 2 || M.GetSelectedCorners().Num() >= 2); });
	Map(C.ActionBridge, [](UAnvilEditorMode& M) { M.ActionBridge(); },
		[](const UAnvilEditorMode& M) { return M.GetActiveMeshActor() != nullptr && M.GetSelectedGroups().Num() == 2; });
	Map(C.ActionFlipNormals, [](UAnvilEditorMode& M) { M.ActionFlipNormals(); }, HasBrush);
	Map(C.ActionSubdivide, [](UAnvilEditorMode& M) { M.ActionSubdivide(); }, HasFaces);
	Map(C.ActionWeldVertices, [](UAnvilEditorMode& M) { M.ActionWeldVertices(); }, HasBrush);
	Map(C.ActionExtractFaces, [](UAnvilEditorMode& M) { M.ActionExtractFaces(); }, HasFaces);
	Map(C.ActionDetachFaces, [](UAnvilEditorMode& M) { M.ActionDetachFaces(); }, HasFaces);
	Map(C.ActionMergeActors, [](UAnvilEditorMode& M) { M.ActionMergeSelectedActors(); },
		[](const UAnvilEditorMode& M) { TArray<AAnvilMeshActor*> Actors; M.GetSelectedAnvilActors(Actors); return Actors.Num() >= 2; });
	Map(C.ActionSeparateIslands, [](UAnvilEditorMode& M) { M.ActionSeparateIslands(); }, HasBrush);
	Map(C.ActionMirrorX, [](UAnvilEditorMode& M) { M.ActionMirrorX(); }, HasBrush);

	// Materials & UV
	Map(C.ActionOpenFastTexture, [](UAnvilEditorMode&) { FAnvilEditorModule::Get().OpenFastTextureWindow(); });
	Map(C.ActionApplyMaterial, [](UAnvilEditorMode& M) { M.ActionApplyActiveMaterial(); }, HasBrush);
	Map(C.ActionPickMaterial, [](UAnvilEditorMode& M) { M.ActionPickMaterial(); }, HasFaces);
	Map(C.ActionUVPlanar, [](UAnvilEditorMode& M) { M.ActionApplyPlanarUV(); }, HasBrush);
	Map(C.ActionUVSquare, [](UAnvilEditorMode& M) { M.ActionUnwrapSquare(); }, HasFaces);
	Map(C.ActionUVFollowQuads, [](UAnvilEditorMode& M) { M.ActionUnwrapFollowQuads(); }, HasFaces);
	Map(C.ActionUVConforming, [](UAnvilEditorMode& M) { M.ActionUnwrapConforming(); }, HasFaces);

	// Quick primitives
	Map(C.SpawnBox, [](UAnvilEditorMode& M) { M.SpawnPrimitiveInFrontOfCamera(EAnvilPrimitiveType::Box); });
	Map(C.SpawnCylinder, [](UAnvilEditorMode& M) { M.SpawnPrimitiveInFrontOfCamera(EAnvilPrimitiveType::Cylinder); });
	Map(C.SpawnStairs, [](UAnvilEditorMode& M) { M.SpawnPrimitiveInFrontOfCamera(EAnvilPrimitiveType::Stairs); });
	Map(C.SpawnWedge, [](UAnvilEditorMode& M) { M.SpawnPrimitiveInFrontOfCamera(EAnvilPrimitiveType::Wedge); });
	Map(C.SpawnArch, [](UAnvilEditorMode& M) { M.SpawnPrimitiveInFrontOfCamera(EAnvilPrimitiveType::Arch); });
	Map(C.SpawnSphere, [](UAnvilEditorMode& M) { M.SpawnPrimitiveInFrontOfCamera(EAnvilPrimitiveType::Sphere); });

	// Static Mesh actor -> brush
	Map(C.ActionConvertStaticMesh, [](UAnvilEditorMode& M) { M.ActionConvertStaticMeshToAnvil(); });
}

// =========================================================================
// Tool ownership
// =========================================================================

void UAnvilEditorMode::SetActiveTool(EAnvilActiveTool NewTool)
{
	const bool bToggleOff = ActiveTool && ActiveTool->GetType() == NewTool;
	CancelActiveTool();
	if (NewTool == EAnvilActiveTool::Select || bToggleOff)
	{
		return;
	}

	TUniquePtr<FAnvilTool> Tool;
	switch (NewTool)
	{
	case EAnvilActiveTool::BlockCreate: Tool = MakeUnique<FAnvilBlockTool>(*this); break;
	case EAnvilActiveTool::LoopCut:     Tool = MakeUnique<FAnvilLoopCutTool>(*this); break;
	case EAnvilActiveTool::KnifeCut:    Tool = MakeUnique<FAnvilKnifeTool>(*this); break;
	case EAnvilActiveTool::ClipPlane:   Tool = MakeUnique<FAnvilClipTool>(*this); break;
	case EAnvilActiveTool::Bevel:       Tool = MakeUnique<FAnvilBevelInsetTool>(*this, true); break;
	case EAnvilActiveTool::Inset:       Tool = MakeUnique<FAnvilBevelInsetTool>(*this, false); break;
	default: return;
	}

	FText FailReason;
	if (!Tool->Begin(FailReason))
	{
		if (!FailReason.IsEmpty())
		{
			Notify(FailReason);
		}
		return;
	}

	ActiveTool = MoveTemp(Tool);
	FAnvilEditorState::Get().ActiveTool = NewTool;
	ClearHover();
	RedrawViewports();
}

void UAnvilEditorMode::CancelActiveTool()
{
	if (ActiveTool)
	{
		// Retire instead of deleting: this can be reached while a method of the tool is still on the stack.
		RetiredTool = MoveTemp(ActiveTool);
		RetiredTool->Cancel();
		ValidateSelection();
		UpdateWidgetPivotAndBasis();
		RedrawViewports();
	}
	FAnvilEditorState::Get().ActiveTool = EAnvilActiveTool::Select;
}

void UAnvilEditorMode::FinishActiveTool()
{
	if (ActiveTool)
	{
		RetiredTool = MoveTemp(ActiveTool);
	}
	FAnvilEditorState::Get().ActiveTool = EAnvilActiveTool::Select;
	ValidateSelection();
	UpdateWidgetPivotAndBasis();
	NotifyUVWindowRefresh();
	RedrawViewports();
}

// =========================================================================
// Mouse
// =========================================================================

bool UAnvilEditorMode::MouseMove(FEditorViewportClient* ViewportClient, FViewport* Viewport, int32 x, int32 y)
{
	LastMousePos = FIntPoint(x, y);

	if (ActiveTool)
	{
		ActiveTool->OnMouseMove(ViewportClient, x, y);
		if (ViewportClient)
		{
			ViewportClient->Invalidate(false, false);
		}
		return true;
	}

	if (UpdateHover(ViewportClient, x, y) && ViewportClient)
	{
		// Editor viewports are not realtime by default; without this the highlight lags behind the cursor.
		ViewportClient->Invalidate(false, false);
	}
	return false;
}

bool UAnvilEditorMode::MouseLeave(FEditorViewportClient* ViewportClient, FViewport* Viewport)
{
	if (ClearHover() && ViewportClient)
	{
		ViewportClient->Invalidate(false, false);
	}
	return false;
}

bool UAnvilEditorMode::CapturedMouseMove(FEditorViewportClient* InViewportClient, FViewport* InViewport, int32 InMouseX, int32 InMouseY)
{
	LastMousePos = FIntPoint(InMouseX, InMouseY);

	// Tools follow the cursor while LMB is held (dragging a footprint or a clip line), never while the
	// camera is being flown with RMB / MMB.
	const bool bNavigating = InViewport && (InViewport->KeyState(EKeys::RightMouseButton) || InViewport->KeyState(EKeys::MiddleMouseButton));
	if (ActiveTool && !bNavigating)
	{
		ActiveTool->OnMouseMove(InViewportClient, InMouseX, InMouseY);
		if (InViewportClient)
		{
			InViewportClient->Invalidate(false, false);
		}
		return true;
	}
	return Super::CapturedMouseMove(InViewportClient, InViewport, InMouseX, InMouseY);
}

// =========================================================================
// Keys
// =========================================================================

bool UAnvilEditorMode::InputKey(FEditorViewportClient* ViewportClient, FViewport* Viewport, FKey Key, EInputEvent Event)
{
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	const bool bCtrl = ViewportClient && ViewportClient->IsCtrlPressed();
	const bool bShift = ViewportClient && ViewportClient->IsShiftPressed();
	const bool bAlt = ViewportClient && ViewportClient->IsAltPressed();

	// The right and middle buttons belong to camera navigation. The only exception is the Hammer-style
	// material paint (Alt) / pick (Shift), and only when the cursor is actually on a brush face.
	if (Key == EKeys::RightMouseButton)
	{
		// RMB over a gizmo handle is camera navigation, not a drag of the handle (the engine would turn it
		// into a rotation of the selection).
		if (Event == IE_Pressed && ViewportClient && ViewportClient->GetCurrentWidgetAxis() != EAxisList::None)
		{
			ViewportClient->SetCurrentWidgetAxis(EAxisList::None);
		}
		if (Event == IE_Pressed && !ActiveTool && State.SelectMode != EAnvilSelectMode::Object && (bAlt != bShift) && !bCtrl)
		{
			if (HandleMaterialRightButton(ViewportClient, bShift))
			{
				return true;
			}
		}
		return false;
	}
	if (Key == EKeys::MiddleMouseButton)
	{
		return false;
	}

	// While flying the camera (RMB/MMB held) WASD/QE and friends must reach the viewport.
	const bool bNavigating = Viewport && (Viewport->KeyState(EKeys::RightMouseButton) || Viewport->KeyState(EKeys::MiddleMouseButton));
	if (bNavigating)
	{
		return false;
	}

	if (ActiveTool)
	{
		if (Key == EKeys::Escape)
		{
			if (Event == IE_Pressed && !ActiveTool->StepBack())
			{
				CancelActiveTool();
			}
			return true;
		}
		if (ActiveTool->OnInputKey(ViewportClient, Key, Event))
		{
			if (ViewportClient)
			{
				ViewportClient->Invalidate(false, false);
			}
			return true;
		}
		// A tool owns the left button: never let a stray click start a marquee or move the gizmo.
		if (Key == EKeys::LeftMouseButton)
		{
			return true;
		}
	}

	if (Event != IE_Pressed || Key.IsMouseButton() || Key.IsModifierKey() || !CommandList.IsValid())
	{
		return false;
	}

	// Hotkeys come from the command chords, so rebinding them in Editor Preferences just works.
	const FInputChord Chord(Key, bShift, bCtrl, bAlt, false);
	const FAnvilEditorCommands& Commands = FAnvilEditorCommands::Get();
	const TSharedPtr<FUICommandInfo> Command = FInputBindingManager::Get().FindCommandInContext(Commands.GetContextName(), Chord, false);
	if (!Command.IsValid())
	{
		return false;
	}

	if (CommandList->TryExecuteAction(Command.ToSharedRef()))
	{
		if (ViewportClient)
		{
			ViewportClient->Invalidate(false, false);
		}
		return true;
	}

	// The command exists but cannot run right now. In Object mode the key goes back to the editor (Ctrl+A,
	// Ctrl+D, G... keep their usual meaning there). While editing elements we swallow it and say why,
	// otherwise e.g. "G" with no edge selected would silently toggle Game View.
	if (State.SelectMode == EAnvilSelectMode::Object || Command == Commands.ClearSelection)
	{
		return false;
	}
	Notify(FText::Format(NSLOCTEXT("Anvil", "CommandUnavailable", "{0}: nothing suitable is selected"), Command->GetLabel()));
	return true;
}

bool UAnvilEditorMode::HandleMaterialRightButton(FEditorViewportClient* ViewportClient, bool bPick)
{
	if (!ViewportClient || !ViewportClient->Viewport)
	{
		return false;
	}
	const FAnvilViewRay Ray(ViewportClient, LastMousePos.X, LastMousePos.Y);
	if (!Ray.IsValid())
	{
		return false;
	}

	FAnvilEditorState& State = FAnvilEditorState::Get();
	const FAnvilFaceHit Hit = AnvilViewport::PickFaceInWorld(GetWorld(), Ray.ToRay(), State.bHitBackfaces);
	if (!Hit.IsValid())
	{
		return false;
	}

	if (bPick)
	{
		if (UMaterialInterface* Picked = FAnvilMeshOps::GetPrimaryMaterialForGroups(Hit.Actor, { Hit.GroupID }))
		{
			State.SyncActiveMaterialFromContentBrowser();   // so a stale Content Browser selection does not override the pick
			State.SetActiveMaterial(Picked);
			Notify(FText::Format(NSLOCTEXT("Anvil", "PickedMaterial", "Picked material: {0}"), FText::FromString(Picked->GetName())));
		}
		return true;
	}

	// Paint: the whole face selection when the cursor is on it, otherwise just the face under the cursor
	// (on any brush, so materials can be painted across the level without reselecting).
	State.SyncActiveMaterialFromContentBrowser();
	PaintMaterial(Hit.Actor, Hit.GroupID, State.GetActiveOrDefaultMaterial());
	return true;
}

// =========================================================================
// Clicks
// =========================================================================

bool UAnvilEditorMode::HandleClick(FEditorViewportClient* InViewportClient, HHitProxy* HitProxy, const FViewportClick& Click)
{
	if (Click.GetKey() == EKeys::RightMouseButton)
	{
		return HandleRightClick(InViewportClient, HitProxy, Click);
	}

	if (ActiveTool)
	{
		// Tools receive the button through InputKey; the click itself must not change the selection.
		return true;
	}

	if (Click.GetKey() != EKeys::LeftMouseButton || FAnvilEditorState::Get().SelectMode == EAnvilSelectMode::Object)
	{
		return Super::HandleClick(InViewportClient, HitProxy, Click);
	}

	return HandleSelectionClick(InViewportClient, Click);
}

bool UAnvilEditorMode::HandleRightClick(FEditorViewportClient* InViewportClient, HHitProxy* HitProxy, const FViewportClick& Click)
{
	const FAnvilEditorState& State = FAnvilEditorState::Get();

	// A click (press + release without moving) backs out of the tool, exactly like Escape.
	if (ActiveTool)
	{
		if (!ActiveTool->StepBack())
		{
			CancelActiveTool();
		}
		return true;
	}

	// Object mode keeps the regular actor context menu (Anvil adds its own section to it).
	if (State.SelectMode == EAnvilSelectMode::Object)
	{
		return Super::HandleClick(InViewportClient, HitProxy, Click);
	}

	// Alt/Shift+RMB already painted or picked a material on the press.
	if (Click.IsAltDown() || Click.IsShiftDown())
	{
		return true;
	}

	if (!InViewportClient || !InViewportClient->Viewport)
	{
		return false;
	}

	const FIntPoint ClickPos = Click.GetClickPos();
	const FRay WorldRay(Click.GetOrigin(), Click.GetDirection().GetSafeNormal());
	const FAnvilFaceHit WorldHit = AnvilViewport::PickFaceInWorld(GetWorld(), WorldRay, State.bHitBackfaces);

	// Right-clicking another brush makes it the active one, like left-clicking it would.
	int32 HitID = PickElementUnderCursor(InViewportClient, ClickPos.X, ClickPos.Y);
	if (WorldHit.IsValid() && WorldHit.Actor != ActiveActor.Get() && (HitID == INDEX_NONE || State.SelectMode == EAnvilSelectMode::Face))
	{
		SetActiveActor(WorldHit.Actor, true);
		HitID = PickElementUnderCursor(InViewportClient, ClickPos.X, ClickPos.Y);
	}

	// Right-clicking an unselected element selects it, so the menu always acts on what is under the cursor.
	// Right-clicking inside the selection (or on empty space) keeps the selection as is.
	if (TSet<int32>* Set = GetCurrentSelectionSet())
	{
		if (HitID != INDEX_NONE && !Set->Contains(HitID))
		{
			Set->Reset();
			Set->Add(HitID);
			if (State.SelectMode == EAnvilSelectMode::Face)
			{
				LastSelectedGroup = HitID;
			}
			OnSelectionChanged();
		}
	}

	// Remember where the user clicked for "create here".
	ContextMenuWorldPoint = FVector::ZeroVector;
	if (WorldHit.IsValid())
	{
		ContextMenuWorldPoint = State.SnapPointToGrid(WorldHit.WorldPos);
	}
	else
	{
		const FAnvilViewRay Ray(InViewportClient, ClickPos.X, ClickPos.Y);
		FVector Normal;
		if (!AnvilViewport::RaycastSceneOrPlane(GetWorld(), Ray, 0.0, ContextMenuWorldPoint, Normal))
		{
			ContextMenuWorldPoint = State.SnapPointToGrid(InViewportClient->GetViewLocation() + InViewportClient->GetViewRotation().Vector() * 500.0);
		}
	}

	SummonContextMenu(InViewportClient);
	return true;
}

// =========================================================================
// Delete key
// =========================================================================

EEditAction::Type UAnvilEditorMode::GetActionEditDelete()
{
	// In element modes Delete never falls through to "delete the selected actor".
	if (FAnvilEditorState::Get().SelectMode != EAnvilSelectMode::Object && ActiveActor.IsValid())
	{
		return EEditAction::Process;
	}
	return EEditAction::Skip;
}

bool UAnvilEditorMode::ProcessEditDelete()
{
	if (GetActionEditDelete() != EEditAction::Process)
	{
		return false;
	}
	if (ActiveTool)
	{
		return true;
	}
	if (SelectedGroups.Num() > 0 || SelectedEdges.Num() > 0)
	{
		ActionDeleteElements();
	}
	else if (SelectedCorners.Num() > 0)
	{
		Notify(NSLOCTEXT("Anvil", "DeleteVertsHint", "Vertices cannot be deleted directly: dissolve their edges or delete their faces"));
	}
	return true;
}
