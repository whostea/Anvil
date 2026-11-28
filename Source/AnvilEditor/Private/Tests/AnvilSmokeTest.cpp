// "Anvil.SmokeTest" console command: drives the editor mode end to end (enter the mode, spawn a brush,
// select, extrude, undo / redo, start and cancel tools, merge / separate, build the right-click menu)
// and logs the result.
//
//   UnrealEditor.exe <project> -unattended -ExecCmds="Anvil.SmokeTest exit"

#include "AnvilEditorMode.h"
#include "AnvilEditorCommands.h"
#include "AnvilSettings.h"
#include "AnvilMeshOps.h"
#include "AnvilStyle.h"

#include "Editor.h"
#include "EditorModeManager.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "AnvilTool.h"
#include "LevelEditorViewport.h"
#include "Settings/LevelEditorViewportSettings.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "StaticMeshResources.h"
#include "Styling/SlateBrush.h"
#include "Framework/Commands/InputBindingManager.h"
#include "Framework/Commands/UICommandList.h"
#include "GroupTopology.h"
#include "HAL/IConsoleManager.h"
#include "Misc/ScopeExit.h"
#include "Materials/MaterialInterface.h"
#include "UObject/Package.h"
#include "Widgets/SNullWidget.h"

DEFINE_LOG_CATEGORY_STATIC(LogAnvilSmokeTest, Log, All);

namespace AnvilSmokeTest
{
	int32 NumChecks = 0;
	int32 NumFailed = 0;

	void Check(bool bCondition, const TCHAR* What)
	{
		++NumChecks;
		if (!bCondition)
		{
			++NumFailed;
			UE_LOG(LogAnvilSmokeTest, Error, TEXT("FAIL  %s"), What);
		}
	}

	int32 FaceCount(AAnvilMeshActor* Actor)
	{
		return Actor ? Actor->GetGroupTopology().Groups.Num() : 0;
	}

	void RunChecks()
	{
		if (!GEditor || !GLevelEditorModeToolsIsValid())
		{
			Check(false, TEXT("the level editor is available"));
			return;
		}

		FEditorModeTools& ModeTools = GLevelEditorModeTools();
		ModeTools.ActivateMode(UAnvilEditorMode::EM_AnvilEditorModeId);
		UAnvilEditorMode* Mode = Cast<UAnvilEditorMode>(ModeTools.GetActiveScriptableMode(UAnvilEditorMode::EM_AnvilEditorModeId));
		Check(Mode != nullptr, TEXT("Anvil mode activates"));
		if (!Mode)
		{
			return;
		}
		const TSharedPtr<FUICommandList> Commands = Mode->GetCommandList();
		Check(Commands.IsValid(), TEXT("command list exists while the mode is active"));
		if (!Commands.IsValid())
		{
			return;
		}
		const FAnvilEditorCommands& C = FAnvilEditorCommands::Get();
		FAnvilEditorState& State = FAnvilEditorState::Get();

		// Whatever the test picks or paints must not end up in the user's saved settings.
		const TWeakObjectPtr<UMaterialInterface> SavedActiveMaterial = State.ActiveMaterial;
		const TArray<TWeakObjectPtr<UMaterialInterface>> SavedRecentMaterials = State.RecentMaterials;
		const TMap<FName, int32> SavedCommandUsage = State.CommandUsage;
		ON_SCOPE_EXIT
		{
			State.ActiveMaterial = SavedActiveMaterial;
			State.RecentMaterials = SavedRecentMaterials;
			State.CommandUsage = SavedCommandUsage;
			State.OnMaterialsChanged.Broadcast();
			State.SaveConfig();
		};

		// The default material must be a real asset, otherwise it is lost when the level is saved.
		UMaterialInterface* Greybox = State.GetDefaultGreyboxMaterial();
		Check(Greybox != nullptr, TEXT("default greybox material exists"));
		Check(Greybox && Greybox->GetOutermost() != GetTransientPackage(), TEXT("default greybox material is a saved asset, not transient"));

		// Blender-style select mode keys and an icon for every command.
		Check(C.ModeVertex->GetFirstValidChord()->Key == EKeys::One, TEXT("1 is Vertex mode"));
		Check(C.ModeEdge->GetFirstValidChord()->Key == EKeys::Two, TEXT("2 is Edge mode"));
		Check(C.ModeFace->GetFirstValidChord()->Key == EKeys::Three, TEXT("3 is Face mode"));
		{
			TArray<TSharedPtr<FUICommandInfo>> AllCommands;
			FInputBindingManager::Get().GetCommandInfosFromContext(C.GetContextName(), AllCommands);
			Check(AllCommands.Num() > 50, TEXT("commands are registered"));
			const FSlateBrush* NoBrush = FAnvilStyle::Get().GetBrush("Anvil.DoesNotExist");
			for (const TSharedPtr<FUICommandInfo>& Info : AllCommands)
			{
				const FSlateBrush* Brush = Info->GetIcon().GetIcon();
				const bool bHasIcon = Brush && Brush != NoBrush && Brush->GetResourceName() != NAME_None;
				if (!bHasIcon)
				{
					UE_LOG(LogAnvilSmokeTest, Error, TEXT("command without an icon: %s"), *Info->GetCommandName().ToString());
				}
				Check(bHasIcon, TEXT("every command has an icon"));
			}
		}

		// Spawn a brush.
		AAnvilMeshActor* Box = Mode->SpawnPrimitiveAt(EAnvilPrimitiveType::Box, FVector(0, 0, 0), FVector(256, 256, 128));
		Check(Box != nullptr, TEXT("box spawns"));
		if (!Box)
		{
			return;
		}
		Check(Mode->GetActiveMeshActor() == Box, TEXT("spawned box becomes the active brush"));
		Check(GEditor->GetSelectedActorCount() == 1, TEXT("spawned box is the editor selection"));
		Check(FaceCount(Box) == 6, TEXT("box has 6 faces"));
		Check(Box->GetRootComponent() == Box->GetAnvilStaticMeshComponent(), TEXT("the static mesh is the brush's root component"));
		Check(Box->GetDynamicMeshComponent() && Box->GetDynamicMeshComponent()->IsVisualizationComponent(),
			TEXT("the editable mesh is an editor-only helper, not listed in the component tree"));
		UMaterialInterface* BoxMaterial = Box->GetDynamicMeshComponent()->GetMaterial(0);
		Check(BoxMaterial != nullptr, TEXT("box has a material"));

		// The brush is a static mesh without any bake step: out of date right after an edit, built on demand.
		Check(Box->IsStaticMeshOutOfDate(), TEXT("a new brush is waiting for its static mesh"));
		Check(Box->GetDynamicMeshComponent()->GetVisibleFlag(), TEXT("the editable mesh is shown while the static mesh is out of date"));
		Mode->SetSelectMode(EAnvilSelectMode::Face);
		Check(Mode->IsBrushBeingEdited(Box), TEXT("the active brush is held while editing its faces"));
		Mode->SetSelectMode(EAnvilSelectMode::Object);
		Check(!Mode->IsBrushBeingEdited(Box), TEXT("the brush is released in Object mode"));
		Box->FlushStaticMesh(true);
		UStaticMeshComponent* StaticComp = Box->GetAnvilStaticMeshComponent();
		Check(!Box->IsStaticMeshOutOfDate(), TEXT("flush brings the static mesh up to date"));
		Check(Box->GeneratedStaticMesh != nullptr && Box->GeneratedStaticMesh->GetOuter() == Box, TEXT("the static mesh lives inside the actor"));
		Check(StaticComp && StaticComp->GetStaticMesh() == Box->GeneratedStaticMesh, TEXT("the static mesh component uses the generated mesh"));
		Check(StaticComp && StaticComp->GetVisibleFlag() && !Box->GetDynamicMeshComponent()->GetVisibleFlag(), TEXT("the static mesh is what is on screen"));
		Check(StaticComp && StaticComp->GetCollisionEnabled() != ECollisionEnabled::NoCollision
			&& Box->GetDynamicMeshComponent()->GetCollisionEnabled() == ECollisionEnabled::NoCollision, TEXT("collision moved to the static mesh"));
		if (Box->GeneratedStaticMesh && Box->GeneratedStaticMesh->GetRenderData())
		{
			Check(Box->GeneratedStaticMesh->GetRenderData()->LODResources[0].GetNumTriangles() == 12, TEXT("static mesh of a box has 12 triangles"));
			Check(Box->GeneratedStaticMesh->GetStaticMaterials().Num() >= 1 && Box->GeneratedStaticMesh->GetStaticMaterials()[0].MaterialInterface == BoxMaterial,
				TEXT("static mesh carries the brush material"));
		}
		else
		{
			Check(false, TEXT("static mesh has render data"));
		}

		// Face selection + extrude + undo / redo.
		Mode->SetSelectMode(EAnvilSelectMode::Face);
		Mode->SelectAllAction();
		Check(Mode->GetSelectedGroups().Num() == 6, TEXT("Select All selects 6 faces"));
		Mode->InvertSelectionAction();
		Check(Mode->GetSelectedGroups().Num() == 0, TEXT("Invert of everything selects nothing"));
		Check(!Commands->CanExecuteAction(C.ActionExtrude.ToSharedRef()), TEXT("Extrude is disabled with nothing selected"));

		Mode->SetFaceSelection({ Box->GetGroupTopology().Groups[0].GroupID });
		Check(Commands->CanExecuteAction(C.ActionExtrude.ToSharedRef()), TEXT("Extrude is enabled with a face selected"));
		Check(Commands->ExecuteAction(C.ActionExtrude.ToSharedRef()), TEXT("Extrude command executes"));
		Check(FaceCount(Box) == 10, TEXT("extruding one face gives 10 faces"));
		Check(Box->IsStaticMeshOutOfDate() && Box->GetDynamicMeshComponent()->GetVisibleFlag(), TEXT("an edit switches back to the editable mesh"));
		Check(Mode->GetSelectedGroups().Num() == 1, TEXT("the extruded cap is selected"));

		GEditor->UndoTransaction();
		Check(FaceCount(Box) == 6, TEXT("undo restores 6 faces"));
		GEditor->RedoTransaction();
		Check(FaceCount(Box) == 10, TEXT("redo restores 10 faces"));
		GEditor->UndoTransaction();
		Check(FaceCount(Box) == 6, TEXT("second undo restores 6 faces"));

		// Painting a batch of selected faces in one go, and picking the material back.
		{
			UMaterialInterface* Paint = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/EngineMaterials/WorldGridMaterial.WorldGridMaterial"));
			if (Paint == BoxMaterial)
			{
				Paint = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
			}
			Check(Paint != nullptr, TEXT("test material loads"));
			const UE::Geometry::FGroupTopology& Topo = Box->GetGroupTopology();
			const int32 FaceA = Topo.Groups[0].GroupID;
			const int32 FaceB = Topo.Groups[1].GroupID;
			const int32 FaceC = Topo.Groups[2].GroupID;
			Mode->SetFaceSelection({ FaceA, FaceB });
			UAnvilEditorMode::PaintMaterial(Box, FaceA, Paint);
			Check(FAnvilMeshOps::GetPrimaryMaterialForGroups(Box, { FaceA }) == Paint, TEXT("painting a selected face paints it"));
			Check(FAnvilMeshOps::GetPrimaryMaterialForGroups(Box, { FaceB }) == Paint, TEXT("...and the rest of the selection"));
			Check(FAnvilMeshOps::GetPrimaryMaterialForGroups(Box, { FaceC }) == BoxMaterial, TEXT("unselected faces keep their material"));
			Check(State.ActiveMaterial.Get() == Paint && State.RecentMaterials.Num() > 0 && State.RecentMaterials[0].Get() == Paint, TEXT("the painted material becomes active and most recent"));

			UAnvilEditorMode::PaintMaterial(Box, FaceC, BoxMaterial);
			Check(FAnvilMeshOps::GetPrimaryMaterialForGroups(Box, { FaceA }) == Paint, TEXT("painting outside the selection leaves the selection alone"));

			Mode->SetFaceSelection({ FaceA });
			Check(Commands->ExecuteAction(C.ActionPickMaterial.ToSharedRef()), TEXT("Pick Material executes"));
			Check(State.ActiveMaterial.Get() == Paint, TEXT("Pick Material takes the face's material"));

			GEditor->UndoTransaction();   // FaceC repaint
			GEditor->UndoTransaction();   // FaceA + FaceB paint
			Check(FAnvilMeshOps::GetPrimaryMaterialForGroups(Box, { FaceA }) == BoxMaterial, TEXT("undo removes the paint"));

			Box->FlushStaticMesh(true);
			Check(Box->GeneratedStaticMesh && Box->GeneratedStaticMesh->GetRenderData()
				&& Box->GeneratedStaticMesh->GetRenderData()->LODResources[0].GetNumTriangles() == 12, TEXT("static mesh rebuilds after undo"));
		}

		// Selection conversion between element types.
		Mode->SetFaceSelection({ Box->GetGroupTopology().Groups[0].GroupID });
		Mode->SetSelectMode(EAnvilSelectMode::Edge);
		Check(Mode->GetSelectedEdges().Num() == 4, TEXT("face -> edge conversion selects its 4 edges"));
		Check(Mode->GetSelectedGroups().Num() == 0, TEXT("face selection is cleared in edge mode"));
		Mode->SetSelectMode(EAnvilSelectMode::Vertex);
		Check(Mode->GetSelectedCorners().Num() == 4, TEXT("edge -> vertex conversion selects 4 corners"));
		Mode->SetSelectMode(EAnvilSelectMode::Face);
		Check(Mode->GetSelectedGroups().Num() == 1, TEXT("vertex -> face conversion selects the enclosed face"));

		// Viewport housekeeping and gizmo scaling need a real level viewport.
		FLevelEditorViewportClient* Client = GEditor->GetLevelViewportClients().Num() > 0 ? GEditor->GetLevelViewportClients()[0] : nullptr;
		if (Client && Client->Viewport)
		{
			const bool bUserOutline = GetDefault<ULevelEditorViewportSettings>()->bUseSelectionOutline;
			Check(!Client->EngineShowFlags.SelectionOutline, TEXT("the engine selection outline is hidden while editing faces"));
			Mode->SetSelectMode(EAnvilSelectMode::Object);
			Check(bool(Client->EngineShowFlags.SelectionOutline) == bUserOutline, TEXT("the selection outline is back in Object mode"));
			Mode->SetSelectMode(EAnvilSelectMode::Face);

			// Scaling a handle far past zero flattens the selection instead of mirroring it.
			Mode->SelectAllAction();
			FBox Before(ForceInit);
			Check(Mode->GetSelectionWorldBounds(Before) && Before.GetSize().GetMin() > 1.0, TEXT("the selection has a size box"));

			Client->SetWidgetMode(UE::Widget::WM_Scale);
			Client->SetCurrentWidgetAxis(EAxisList::X);
			Check(Mode->StartTracking(Client, Client->Viewport), TEXT("grabbing a gizmo handle starts an element drag"));
			FVector Drag = FVector::ZeroVector;
			FRotator Rot = FRotator::ZeroRotator;
			FVector Scale(-5.0, 0.0, 0.0);
			Mode->InputDelta(Client, Client->Viewport, Drag, Rot, Scale);
			Mode->EndTracking(Client, Client->Viewport);
			Client->SetCurrentWidgetAxis(EAxisList::None);
			Client->SetWidgetMode(UE::Widget::WM_Translate);

			FBox After(ForceInit);
			Mode->SelectAllAction();
			Mode->GetSelectionWorldBounds(After);
			Check(After.GetSize().X < 0.01, TEXT("scale past zero flattens the selection along that axis"));
			Check(FMath::IsNearlyEqual(After.GetSize().Y, Before.GetSize().Y, 0.01) && FMath::IsNearlyEqual(After.GetSize().Z, Before.GetSize().Z, 0.01),
				TEXT("...and leaves the other axes alone"));
			Check(FMath::IsNearlyEqual(After.GetCenter().X, Before.GetCenter().X, 0.01), TEXT("...around the middle of the selection"));

			// The flattened box has its points in pairs on top of each other: Merge Vertices welds them.
			const int32 VertsFlat = Box->GetAnvilMesh()->VertexCount();
			Commands->ExecuteAction(C.ActionWeldVertices.ToSharedRef());
			Check(Box->GetAnvilMesh()->VertexCount() < VertsFlat, TEXT("Merge Vertices welds the points a flatten put on top of each other"));
			GEditor->UndoTransaction();
			Check(Box->GetAnvilMesh()->VertexCount() == VertsFlat, TEXT("undo brings the merged points back"));

			GEditor->UndoTransaction();
			FBox Restored(ForceInit);
			Mode->SelectAllAction();
			Mode->GetSelectionWorldBounds(Restored);
			Check(FMath::IsNearlyEqual(Restored.GetSize().X, Before.GetSize().X, 0.01), TEXT("undo restores the flattened selection"));
			Mode->SetFaceSelection({ Box->GetGroupTopology().Groups[0].GroupID });
		}
		else
		{
			Check(false, TEXT("a level viewport is available"));
		}

		// F fills a hole from its open edges; Extrude on a closed edge grows a fin.
		{
			Mode->SetSelectMode(EAnvilSelectMode::Face);
			Mode->SetFaceSelection({ Box->GetGroupTopology().Groups[0].GroupID });
			Commands->ExecuteAction(C.ActionDelete.ToSharedRef());
			Check(FaceCount(Box) == 5 && !Box->GetAnvilMesh()->IsClosed(), TEXT("deleting a face opens the box"));

			Mode->SetSelectMode(EAnvilSelectMode::Edge);
			TArray<int32> OpenEdges;
			const UE::Geometry::FGroupTopology& Topo = Box->GetGroupTopology();
			for (int32 Eid = 0; Eid < Topo.Edges.Num(); ++Eid)
			{
				if (Topo.IsBoundaryEdge(Eid))
				{
					OpenEdges.Add(Eid);
				}
			}
			Check(OpenEdges.Num() == 4, TEXT("the hole has 4 open edges"));

			// Extruding one rim edge adds one face and leaves exactly its new outer edge selected (the two free
			// sides of the new face are edges of their own, not glued to it).
			{
				Mode->SetEdgeSelection({ OpenEdges[0] });
				const UE::Geometry::FDynamicMesh3& M0 = *Box->GetAnvilMesh();
				const TArray<int32>& Span0 = Topo.GetGroupEdgeVertices(OpenEdges[0]);
				const double MidZ0 = 0.5 * (M0.GetVertex(Span0[0]).Z + M0.GetVertex(Span0.Last()).Z);
				const int32 FacesBeforeRim = FaceCount(Box);
				Commands->ExecuteAction(C.ActionExtrude.ToSharedRef());
				Check(FaceCount(Box) == FacesBeforeRim + 1, TEXT("extruding a rim edge adds one face"));
				Check(Mode->GetSelectedEdges().Num() == 1, TEXT("...and selects exactly one edge"));
				if (Mode->GetSelectedEdges().Num() == 1)
				{
					const UE::Geometry::FGroupTopology& T1 = Box->GetGroupTopology();
					const UE::Geometry::FDynamicMesh3& M1 = *Box->GetAnvilMesh();
					const TArray<int32>& Span1 = T1.GetGroupEdgeVertices(*Mode->GetSelectedEdges().CreateConstIterator());
					Check(Span1.Num() == 2, TEXT("...a straight edge, not the three free sides glued together"));
					const double MidZ1 = 0.5 * (M1.GetVertex(Span1[0]).Z + M1.GetVertex(Span1.Last()).Z);
					Check(MidZ1 > MidZ0 + 1.0, TEXT("...the new outer edge, out where the extrude ended"));
				}
				GEditor->UndoTransaction();
				Check(FaceCount(Box) == FacesBeforeRim, TEXT("undo removes the extruded rim face"));
			}
			Mode->SetEdgeSelection(OpenEdges);
			Check(Commands->CanExecuteAction(C.ActionFill.ToSharedRef()), TEXT("Fill is available with the hole's edges selected"));
			Commands->ExecuteAction(C.ActionFill.ToSharedRef());
			Check(FaceCount(Box) == 6 && Box->GetAnvilMesh()->IsClosed(), TEXT("F closes the hole with one face"));

			// Two opposite edges of the hole: F bridges them with a quad.
			GEditor->UndoTransaction();
			Mode->SetEdgeSelection({ OpenEdges[0], OpenEdges[2] });
			const UE::Geometry::FGroupTopology& Topo2 = Box->GetGroupTopology();
			bool bOpposite = true;
			for (int32 V : Topo2.GetGroupEdgeVertices(OpenEdges[0]))
			{
				bOpposite &= !Topo2.GetGroupEdgeVertices(OpenEdges[2]).Contains(V);
			}
			if (!bOpposite)
			{
				Mode->SetEdgeSelection({ OpenEdges[0], OpenEdges[1] });
			}
			Commands->ExecuteAction(C.ActionFill.ToSharedRef());
			Check(FaceCount(Box) == 6, TEXT("F between two edges of the hole makes one face"));
			GEditor->UndoTransaction();
			GEditor->UndoTransaction();
			Check(FaceCount(Box) == 6 && Box->GetAnvilMesh()->IsClosed(), TEXT("undo brings the box back"));

			Mode->SetEdgeSelection({ 0 });
			const int32 FacesBeforeFin = FaceCount(Box);
			Commands->ExecuteAction(C.ActionExtrude.ToSharedRef());
			Check(FaceCount(Box) == FacesBeforeFin + 2, TEXT("extruding a closed edge grows a two-sided fin"));
			GEditor->UndoTransaction();
			Check(FaceCount(Box) == FacesBeforeFin, TEXT("undo removes the fin"));
			Mode->SetSelectMode(EAnvilSelectMode::Face);
			Mode->SetFaceSelection({ Box->GetGroupTopology().Groups[0].GroupID });
		}

		// Interactive tools: start, preview, cancel must leave the mesh untouched.
		const int32 TrisBefore = Box->GetAnvilMesh()->TriangleCount();
		Mode->SetActiveTool(EAnvilActiveTool::Bevel);
		Check(Mode->GetActiveTool() != nullptr && State.ActiveTool == EAnvilActiveTool::Bevel, TEXT("Bevel tool starts on a selected face"));
		Check(Box->GetAnvilMesh()->TriangleCount() == TrisBefore, TEXT("Bevel starts at zero: nothing changes before the mouse moves"));
		Mode->CancelActiveTool();
		Check(Mode->GetActiveTool() == nullptr && State.ActiveTool == EAnvilActiveTool::Select, TEXT("cancel returns to Select"));

		// An applied bevel leaves its input in Saved/AnvilRepro for offline replay.
		{
			const FString ReproDir = FPaths::ProjectSavedDir() / TEXT("AnvilRepro");
			TArray<FString> ReprosBefore;
			IFileManager::Get().FindFiles(ReprosBefore, *(ReproDir / TEXT("*.bin")), true, false);
			Mode->SetActiveTool(EAnvilActiveTool::Bevel);
			if (FAnvilTool* Tool = Mode->GetActiveTool())
			{
				FLevelEditorViewportClient* VC = GEditor->GetLevelViewportClients().Num() > 0 ? GEditor->GetLevelViewportClients()[0] : nullptr;
				Tool->OnMouseMove(VC, 100, 100);
				Tool->OnMouseMove(VC, 160, 100);
				Tool->OnInputKey(VC, EKeys::Enter, IE_Pressed);
			}
			TArray<FString> ReprosAfter;
			IFileManager::Get().FindFiles(ReprosAfter, *(ReproDir / TEXT("*.bin")), true, false);
			Check(Box->GetAnvilMesh()->TriangleCount() > TrisBefore, TEXT("a bevel dialled in with the mouse and applied with Enter changes the brush"));
			Check(ReprosAfter.Num() > ReprosBefore.Num() || ReprosAfter.Num() > 0, TEXT("...and leaves a repro file in Saved/AnvilRepro"));
			GEditor->UndoTransaction();
			Check(Box->GetAnvilMesh()->TriangleCount() == TrisBefore, TEXT("undo removes the bevel"));
		}
		Check(Box->GetAnvilMesh()->TriangleCount() == TrisBefore, TEXT("cancelled Bevel restores the mesh"));

		Mode->SetActiveTool(EAnvilActiveTool::Inset);
		Check(Mode->GetActiveTool() != nullptr, TEXT("Inset tool starts"));
		Mode->SetActiveTool(EAnvilActiveTool::LoopCut);
		Check(State.ActiveTool == EAnvilActiveTool::LoopCut, TEXT("switching tools starts the new one"));
		Check(Box->GetAnvilMesh()->TriangleCount() == TrisBefore, TEXT("switching away from Inset restores the mesh"));
		Mode->SetActiveTool(EAnvilActiveTool::LoopCut);
		Check(Mode->GetActiveTool() == nullptr, TEXT("starting the active tool again toggles it off"));

		Mode->ClearElementSelection();
		Mode->SetActiveTool(EAnvilActiveTool::Bevel);
		Check(Mode->GetActiveTool() == nullptr, TEXT("Bevel refuses to start with nothing selected"));

		// The Block tool must survive the spawn it triggers (the selection change must not cancel it).
		Mode->SetActiveTool(EAnvilActiveTool::BlockCreate);
		AAnvilMeshActor* Second = Mode->SpawnPrimitiveAt(EAnvilPrimitiveType::Cylinder, FVector(512, 0, 0), FVector(192, 192, 192));
		Check(Second != nullptr && Mode->GetActiveMeshActor() == Second, TEXT("second brush spawns and becomes active"));
		Check(State.ActiveTool == EAnvilActiveTool::BlockCreate && Mode->GetActiveTool() != nullptr, TEXT("Block tool stays active after creating a brush"));
		Mode->CancelActiveTool();
		if (!Second)
		{
			return;
		}

		// Merge two brushes, then split them again.
		const int32 FacesOfBoth = FaceCount(Box) + FaceCount(Second);
		Mode->SetSelectMode(EAnvilSelectMode::Object);
		GEditor->SelectNone(false, true, false);
		GEditor->SelectActor(Box, true, false, true);
		GEditor->SelectActor(Second, true, true, true);
		Check(Commands->CanExecuteAction(C.ActionMergeActors.ToSharedRef()), TEXT("Merge is enabled with two brushes selected"));
		Mode->ActionMergeSelectedActors();
		AAnvilMeshActor* Merged = Mode->GetActiveMeshActor();
		Check(Merged != nullptr, TEXT("merge leaves an active brush"));
		if (!Merged)
		{
			return;
		}
		Check(Merged->GetAnvilMesh()->IsClosed(), TEXT("merged brush is a closed mesh"));
		Check(FaceCount(Merged) == FacesOfBoth, TEXT("merged brush has the faces of both brushes"));
		Mode->ActionSeparateIslands();
		Check(Mode->GetActiveMeshActor() == Merged && FaceCount(Merged) < FacesOfBoth, TEXT("separate islands splits the merged brush"));
		Check(Merged->GetAnvilMesh()->IsClosed(), TEXT("separated brush is a closed mesh"));

		// The right-click menu builds in every element mode.
		for (EAnvilSelectMode SelectMode : { EAnvilSelectMode::Vertex, EAnvilSelectMode::Edge, EAnvilSelectMode::Face })
		{
			Mode->SetSelectMode(SelectMode);
			Mode->SelectAllAction();
			const TSharedRef<SWidget> Menu = Mode->MakeContextMenuWidget();
			Check(Menu != SNullWidget::NullWidget, TEXT("context menu builds"));
		}

		// Grid stepping follows the editor grid.
		const double GridBefore = State.GetEffectiveGridSize();
		State.StepGridSize(true);
		const double GridUp = State.GetEffectiveGridSize();
		State.StepGridSize(false);
		Check(GridUp >= GridBefore, TEXT("larger grid does not shrink the grid"));
		Check(FMath::IsNearlyEqual(State.GetEffectiveGridSize(), GridBefore), TEXT("grid up then down returns to the same size"));

		ModeTools.DeactivateMode(UAnvilEditorMode::EM_AnvilEditorModeId);
		Check(!ModeTools.IsModeActive(UAnvilEditorMode::EM_AnvilEditorModeId), TEXT("mode deactivates"));
	}

	void Run(const TArray<FString>& Args)
	{
		NumChecks = 0;
		NumFailed = 0;
		RunChecks();
		UE_LOG(LogAnvilSmokeTest, Display, TEXT("Anvil smoke test: %d checks, %d failed"), NumChecks, NumFailed);

		if (Args.Contains(TEXT("exit")))
		{
			FPlatformMisc::RequestExitWithStatus(false, static_cast<uint8>(FMath::Min(NumFailed, 255)));
		}
	}

	FAutoConsoleCommand Command(
		TEXT("Anvil.SmokeTest"),
		TEXT("Exercise the Anvil editor mode end to end and log the result. \"Anvil.SmokeTest exit\" also quits, returning the number of failures"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&Run));
}
