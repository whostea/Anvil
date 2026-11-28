// Right-click context menu. Built from the same command list as the hotkeys, so every entry shows its
// live shortcut and greys out when it cannot run on the current selection.

#include "AnvilEditorMode.h"
#include "AnvilEditorCommands.h"
#include "AnvilSettings.h"

#include "Editor.h"
#include "EditorViewportClient.h"
#include "SEditorViewport.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Commands/UICommandList.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"

#define LOCTEXT_NAMESPACE "AnvilContextMenu"

void UAnvilEditorMode::SummonContextMenu(FEditorViewportClient* ViewportClient)
{
	if (!ViewportClient || !CommandList.IsValid() || !FSlateApplication::IsInitialized())
	{
		return;
	}
	const TSharedPtr<SEditorViewport> ViewportWidget = ViewportClient->GetEditorViewportWidget();
	if (!ViewportWidget.IsValid())
	{
		return;
	}

	FSlateApplication::Get().PushMenu(
		ViewportWidget.ToSharedRef(),
		FWidgetPath(),
		MakeContextMenuWidget(),
		FSlateApplication::Get().GetCursorPos(),
		FPopupTransitionEffect(FPopupTransitionEffect::ContextMenu));
}

TSharedRef<SWidget> UAnvilEditorMode::MakeContextMenuWidget()
{
	FMenuBuilder MenuBuilder(true, CommandList);
	BuildContextMenu(MenuBuilder);
	return MenuBuilder.MakeWidget();
}

void UAnvilEditorMode::BuildContextMenu(FMenuBuilder& MenuBuilder)
{
	const FAnvilEditorCommands& C = FAnvilEditorCommands::Get();
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	TWeakObjectPtr<UAnvilEditorMode> WeakThis(this);

	// --- What is selected: the actions that make sense for it come first ---
	if (State.SelectMode == EAnvilSelectMode::Face)
	{
		MenuBuilder.BeginSection("AnvilFace", FText::Format(LOCTEXT("FaceSection", "Faces ({0} selected)"), FText::AsNumber(SelectedGroups.Num())));
		MenuBuilder.AddMenuEntry(C.ActionExtrude);
		MenuBuilder.AddMenuEntry(C.ToolInset);
		MenuBuilder.AddMenuEntry(C.ToolBevel);
		MenuBuilder.AddMenuEntry(C.ActionSubdivide);
		MenuBuilder.AddMenuEntry(C.ActionBridge);
		MenuBuilder.AddMenuEntry(C.ActionDissolve, NAME_None, LOCTEXT("MergeFaces", "Merge Faces"));
		MenuBuilder.AddMenuEntry(C.ActionDetachFaces);
		MenuBuilder.AddMenuEntry(C.ActionExtractFaces);
		MenuBuilder.AddMenuEntry(C.ActionDelete, NAME_None, LOCTEXT("DeleteFaces", "Delete Faces"));
		MenuBuilder.AddMenuEntry(C.ActionWeldVertices);
		MenuBuilder.EndSection();
	}
	else if (State.SelectMode == EAnvilSelectMode::Edge)
	{
		MenuBuilder.BeginSection("AnvilEdge", FText::Format(LOCTEXT("EdgeSection", "Edges ({0} selected)"), FText::AsNumber(SelectedEdges.Num())));
		MenuBuilder.AddMenuEntry(C.ActionExtrude);
		MenuBuilder.AddMenuEntry(C.ActionFill);
		MenuBuilder.AddMenuEntry(C.ToolBevel);
		MenuBuilder.AddMenuEntry(C.ActionConnect);
		MenuBuilder.AddMenuEntry(C.ActionDissolve, NAME_None, LOCTEXT("DissolveEdges", "Dissolve Edges"));
		MenuBuilder.AddMenuEntry(C.ActionWeldVertices);
		MenuBuilder.EndSection();
	}
	else if (State.SelectMode == EAnvilSelectMode::Vertex)
	{
		MenuBuilder.BeginSection("AnvilVertex", FText::Format(LOCTEXT("VertexSection", "Vertices ({0} selected)"), FText::AsNumber(SelectedCorners.Num())));
		MenuBuilder.AddMenuEntry(C.ActionFill);
		MenuBuilder.AddMenuEntry(C.ActionConnect);
		MenuBuilder.AddMenuEntry(C.ActionWeldVertices);
		MenuBuilder.EndSection();
	}

	// --- Cutting tools ---
	MenuBuilder.BeginSection("AnvilTools", LOCTEXT("ToolsSection", "Tools"));
	MenuBuilder.AddMenuEntry(C.ToolLoopCut);
	MenuBuilder.AddMenuEntry(C.ToolKnifeCut);
	MenuBuilder.AddMenuEntry(C.ToolClipPlane);
	MenuBuilder.AddMenuEntry(C.ToolBlockCreate);
	MenuBuilder.EndSection();

	// --- Selection ---
	MenuBuilder.BeginSection("AnvilSelection", LOCTEXT("SelectionSection", "Select"));
	MenuBuilder.AddSubMenu(
		LOCTEXT("SelectModeSub", "Select Mode"),
		LOCTEXT("SelectModeSubTip", "Switch between brushes, vertices, edges and faces"),
		FNewMenuDelegate::CreateLambda([](FMenuBuilder& Sub)
		{
			const FAnvilEditorCommands& Cmds = FAnvilEditorCommands::Get();
			Sub.AddMenuEntry(Cmds.ModeVertex);
			Sub.AddMenuEntry(Cmds.ModeEdge);
			Sub.AddMenuEntry(Cmds.ModeFace);
			Sub.AddMenuEntry(Cmds.ModeObject);
		}));
	MenuBuilder.AddMenuEntry(C.SelectAll);
	MenuBuilder.AddMenuEntry(C.InvertSelection);
	if (State.SelectMode != EAnvilSelectMode::Vertex)
	{
		MenuBuilder.AddMenuEntry(C.SelectLoop);
	}
	if (State.SelectMode == EAnvilSelectMode::Edge)
	{
		MenuBuilder.AddMenuEntry(C.SelectRing);
	}
	if (State.SelectMode == EAnvilSelectMode::Face)
	{
		MenuBuilder.AddMenuEntry(C.GrowSelection);
		MenuBuilder.AddMenuEntry(C.ShrinkSelection);
	}
	MenuBuilder.AddMenuEntry(C.ClearSelection);
	MenuBuilder.EndSection();

	// --- Texturing ---
	MenuBuilder.BeginSection("AnvilTexture", LOCTEXT("TextureSection", "Material & UV"));
	MenuBuilder.AddMenuEntry(C.ActionApplyMaterial);
	if (State.SelectMode == EAnvilSelectMode::Face)
	{
		MenuBuilder.AddMenuEntry(C.ActionPickMaterial);
	}
	MenuBuilder.AddMenuEntry(C.ActionOpenFastTexture);
	MenuBuilder.AddSubMenu(
		LOCTEXT("UnwrapSub", "Unwrap"),
		LOCTEXT("UnwrapSubTip", "Re-generate UVs for the selected faces"),
		FNewMenuDelegate::CreateLambda([](FMenuBuilder& Sub)
		{
			const FAnvilEditorCommands& Cmds = FAnvilEditorCommands::Get();
			Sub.AddMenuEntry(Cmds.ActionUVPlanar);
			Sub.AddMenuEntry(Cmds.ActionUVSquare);
			Sub.AddMenuEntry(Cmds.ActionUVFollowQuads);
			Sub.AddMenuEntry(Cmds.ActionUVConforming);
			Sub.AddSeparator();
			Sub.AddMenuEntry(Cmds.ToggleTextureLockTranslation);
			Sub.AddMenuEntry(Cmds.ToggleTextureLockScale);
			Sub.AddMenuEntry(Cmds.ToggleTextureLockComponentEdits);
		}));
	MenuBuilder.EndSection();

	// --- Brush level ---
	MenuBuilder.BeginSection("AnvilBrush", LOCTEXT("BrushSection", "Brush"));
	MenuBuilder.AddSubMenu(
		LOCTEXT("CreateHereSub", "Create Here"),
		LOCTEXT("CreateHereSubTip", "Spawn a primitive at the clicked point"),
		FNewMenuDelegate::CreateLambda([WeakThis](FMenuBuilder& Sub)
		{
			struct FEntry { EAnvilPrimitiveType Type; FText Label; };
			const FEntry Entries[] = {
				{ EAnvilPrimitiveType::Box,      LOCTEXT("HereBox", "Box") },
				{ EAnvilPrimitiveType::Cylinder, LOCTEXT("HereCylinder", "Cylinder") },
				{ EAnvilPrimitiveType::Stairs,   LOCTEXT("HereStairs", "Stairs") },
				{ EAnvilPrimitiveType::Wedge,    LOCTEXT("HereWedge", "Wedge") },
				{ EAnvilPrimitiveType::Arch,     LOCTEXT("HereArch", "Arch") },
				{ EAnvilPrimitiveType::Sphere,   LOCTEXT("HereSphere", "Sphere") },
			};
			for (const FEntry& Entry : Entries)
			{
				const EAnvilPrimitiveType Type = Entry.Type;
				Sub.AddMenuEntry(
					Entry.Label,
					LOCTEXT("CreateHereTip", "Spawn this primitive with its base at the clicked point"),
					FSlateIcon(),
					FUIAction(FExecuteAction::CreateLambda([WeakThis, Type]()
					{
						if (UAnvilEditorMode* Mode = WeakThis.Get())
						{
							Mode->SpawnPrimitiveAt(Type, Mode->ContextMenuWorldPoint, GetDefaultPrimitiveSize(Type));
						}
					})));
			}
		}));
	MenuBuilder.AddSubMenu(
		LOCTEXT("MeshSub", "Mesh"),
		LOCTEXT("MeshSubTip", "Operations on the whole brush"),
		FNewMenuDelegate::CreateLambda([](FMenuBuilder& Sub)
		{
			const FAnvilEditorCommands& Cmds = FAnvilEditorCommands::Get();
			Sub.AddMenuEntry(Cmds.ActionFillHole);
			Sub.AddMenuEntry(Cmds.ActionWeldVertices);
			Sub.AddMenuEntry(Cmds.ActionFlipNormals);
			Sub.AddMenuEntry(Cmds.ActionMirrorX);
			Sub.AddSeparator();
			Sub.AddMenuEntry(Cmds.ActionMergeActors);
			Sub.AddMenuEntry(Cmds.ActionSeparateIslands);
			Sub.AddSeparator();
			Sub.AddMenuEntry(Cmds.ActionConvertStaticMesh);
		}));
	MenuBuilder.EndSection();

	// --- Grid & view ---
	MenuBuilder.BeginSection("AnvilView", LOCTEXT("ViewSection", "Grid & View"));
	MenuBuilder.AddSubMenu(
		FText::Format(LOCTEXT("GridSub", "Grid: {0}"), FText::AsNumber(State.GetEffectiveGridSize())),
		LOCTEXT("GridSubTip", "Pick the snapping grid size"),
		FNewMenuDelegate::CreateLambda([](FMenuBuilder& Sub)
		{
			const FAnvilEditorCommands& Cmds = FAnvilEditorCommands::Get();
			Sub.AddMenuEntry(Cmds.GridSmaller);
			Sub.AddMenuEntry(Cmds.GridLarger);
			Sub.AddSeparator();

			static const double Pow2Sizes[] = { 1, 2, 4, 8, 16, 32, 64, 128, 256, 512 };
			static const double DecSizes[] = { 1, 5, 10, 50, 100, 500, 1000 };
			const bool bPow2 = FAnvilEditorState::Get().bPowerOfTwoGrid;
			const TConstArrayView<double> Sizes = bPow2 ? TConstArrayView<double>(Pow2Sizes) : TConstArrayView<double>(DecSizes);
			for (const double Size : Sizes)
			{
				Sub.AddMenuEntry(
					FText::AsNumber(Size),
					LOCTEXT("GridSizeTip", "Set the grid to this size"),
					FSlateIcon(),
					FUIAction(
						FExecuteAction::CreateLambda([Size]()
						{
							FAnvilEditorState::Get().SetGridSizeValue(Size);
						}),
						FCanExecuteAction(),
						FIsActionChecked::CreateLambda([Size]()
						{
							return FMath::IsNearlyEqual(FAnvilEditorState::Get().GetEffectiveGridSize(), Size, 0.01);
						})),
					NAME_None,
					EUserInterfaceActionType::RadioButton);
			}
			Sub.AddSeparator();
			Sub.AddMenuEntry(Cmds.TogglePowerOfTwoGrid);
			Sub.AddMenuEntry(Cmds.ToggleAbsoluteGridSnap);
		}));
	MenuBuilder.AddSubMenu(
		LOCTEXT("ViewSub", "View"),
		LOCTEXT("ViewSubTip", "Viewport overlays and picking options"),
		FNewMenuDelegate::CreateLambda([](FMenuBuilder& Sub)
		{
			const FAnvilEditorCommands& Cmds = FAnvilEditorCommands::Get();
			Sub.AddMenuEntry(Cmds.ToggleShadedUnlit);
			Sub.AddMenuEntry(Cmds.ToggleShowDimensions);
			Sub.AddMenuEntry(Cmds.ToggleWireframeOverlay);
			Sub.AddMenuEntry(Cmds.ToggleHitBackfaces);
			Sub.AddMenuEntry(Cmds.ToggleLocalGizmo);
		}));
	MenuBuilder.EndSection();
}

#undef LOCTEXT_NAMESPACE
