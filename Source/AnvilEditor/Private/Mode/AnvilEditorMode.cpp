// Lifecycle, active brush tracking, undo plumbing, brush spawning and notifications.

#include "AnvilEditorMode.h"
#include "AnvilEditorModeToolkit.h"
#include "AnvilEditorModule.h"
#include "AnvilMeshOps.h"
#include "AnvilSettings.h"
#include "AnvilStyle.h"

#include "Editor.h"
#include "EditorModeManager.h"
#include "LevelEditorViewport.h"
#include "Settings/LevelEditorViewportSettings.h"
#include "Engine/Selection.h"
#include "Engine/World.h"
#include "ScopedTransaction.h"
#include "Components/DynamicMeshComponent.h"
#include "Framework/Notifications/NotificationManager.h"
#include "Widgets/Notifications/SNotificationList.h"

using namespace UE::Geometry;

const FEditorModeID UAnvilEditorMode::EM_AnvilEditorModeId = TEXT("EM_AnvilLevelEditor");

UAnvilEditorMode::UAnvilEditorMode()
{
	Info = FEditorModeInfo(
		EM_AnvilEditorModeId,
		NSLOCTEXT("AnvilEditorMode", "DisplayName", "Anvil"),
		FSlateIcon(FAnvilStyle::GetStyleSetName(), "Anvil.Mode"),
		true,
		450);
}

UAnvilEditorMode::~UAnvilEditorMode() = default;

namespace AnvilModeLocal
{
	/** bHide = false puts every level viewport back to the user's own "Use Selection Outline" preference. */
	void SetSelectionOutlineHidden(bool bHide)
	{
		if (!GEditor)
		{
			return;
		}
		const bool bUserWantsOutline = GetDefault<ULevelEditorViewportSettings>()->bUseSelectionOutline;
		for (FLevelEditorViewportClient* Client : GEditor->GetLevelViewportClients())
		{
			if (Client)
			{
				Client->EngineShowFlags.SetSelectionOutline(bUserWantsOutline && !bHide);
				Client->Invalidate();
			}
		}
	}
}

void UAnvilEditorMode::RefreshSelectionOutline()
{
	// In Vertex / Edge / Face mode the brush already carries the mode's wireframe and highlights;
	// the engine's thick orange actor outline on top of that only hides the edges being edited.
	AnvilModeLocal::SetSelectionOutlineHidden(FAnvilEditorState::Get().SelectMode != EAnvilSelectMode::Object);
}

void UAnvilEditorMode::CreateToolkit()
{
	Toolkit = MakeShareable(new FAnvilEditorModeToolkit());
}

void UAnvilEditorMode::Enter()
{
	// The toolkit panel is built from the command list during Super::Enter, so bind first.
	BindCommands_Anvil();

	Super::Enter();

	FAnvilEditorState& State = FAnvilEditorState::Get();
	State.ActiveTool = EAnvilActiveTool::Select;
	State.SyncGridMode();

	// Create/load the greybox material now, outside of any transaction, so the first brush does not hitch.
	State.GetDefaultGreyboxMaterial();

	SyncActiveActorFromEditorSelection();
	UpdateWidgetPivotAndBasis();

	FAnvilEditorModule::Get().SetShadedUnlitEnabled(State.bShadedUnlit);
	RefreshSelectionOutline();
}

void UAnvilEditorMode::Exit()
{
	CancelActiveTool();
	if (bIsDraggingSubElements)
	{
		FinishSubElementDrag();
	}

	// Shaded Unlit belongs to Anvil mode only; the regular viewport must come back untouched.
	FAnvilEditorModule::Get().SetShadedUnlitEnabled(false);
	AnvilModeLocal::SetSelectionOutlineHidden(false);
	FAnvilEditorState::Get().SaveConfig();

	CommandList.Reset();
	Super::Exit();
}

void UAnvilEditorMode::ActorSelectionChangeNotify()
{
	Super::ActorSelectionChangeNotify();
	SyncActiveActorFromEditorSelection();
}

void UAnvilEditorMode::PostUndo()
{
	Super::PostUndo();

	// A tool preview or a half-finished drag refers to a mesh that undo has just replaced.
	if (ActiveTool)
	{
		ActiveTool.Reset();
		FAnvilEditorState::Get().ActiveTool = EAnvilActiveTool::Select;
	}
	if (bIsDraggingSubElements)
	{
		bIsDraggingSubElements = false;
		ResetDragDeformer();
	}

	if (AAnvilMeshActor* Actor = ActiveActor.Get())
	{
		Actor->MarkTopologyDirty();
	}
	ClearHover();
	ValidateSelection();
	UpdateWidgetPivotAndBasis();
	NotifyUVWindowRefresh();
}

// =========================================================================
// Active brush
// =========================================================================

UAnvilEditorMode* UAnvilEditorMode::GetActiveMode()
{
	if (!GLevelEditorModeToolsIsValid())
	{
		return nullptr;
	}
	return Cast<UAnvilEditorMode>(GLevelEditorModeTools().GetActiveScriptableMode(EM_AnvilEditorModeId));
}

bool UAnvilEditorMode::IsBrushBeingEdited(const AAnvilMeshActor* Actor) const
{
	// A running tool or drag re-applies a preview every mouse move, possibly on several selected brushes (Clip).
	if (ActiveTool || bIsDraggingSubElements)
	{
		return true;
	}
	// In an element mode the active brush is about to be edited again; in Object mode it is only being moved around.
	return Actor == ActiveActor.Get() && FAnvilEditorState::Get().SelectMode != EAnvilSelectMode::Object;
}

void UAnvilEditorMode::SyncActiveActorFromEditorSelection()
{
	if (bSuppressSelectionSync)
	{
		return;
	}

	AAnvilMeshActor* Found = nullptr;
	bool bActiveStillSelected = false;
	if (GEditor && GEditor->GetSelectedActors())
	{
		for (FSelectionIterator It(*GEditor->GetSelectedActors()); It; ++It)
		{
			if (AAnvilMeshActor* AnvilActor = Cast<AAnvilMeshActor>(*It))
			{
				if (!Found)
				{
					Found = AnvilActor;
				}
				if (AnvilActor == ActiveActor.Get())
				{
					bActiveStillSelected = true;
				}
			}
		}
	}

	// Keep editing the same brush while it stays part of a multi-selection (shift-clicking more brushes
	// must not throw away the element selection).
	if (bActiveStillSelected)
	{
		Found = ActiveActor.Get();
	}

	if (ActiveActor.Get() != Found)
	{
		// Tools that edit the active brush hold state about it; Block and Clip do not care which brush is active.
		const EAnvilActiveTool ToolType = ActiveTool ? ActiveTool->GetType() : EAnvilActiveTool::Select;
		if (ActiveTool && ToolType != EAnvilActiveTool::BlockCreate && ToolType != EAnvilActiveTool::ClipPlane)
		{
			CancelActiveTool();
		}
		ActiveActor = Found;
		ClearElementSelection();
	}
	else
	{
		ValidateSelection();
		UpdateWidgetPivotAndBasis();
		NotifyUVWindowRefresh();
	}
}

void UAnvilEditorMode::SetActiveActor(AAnvilMeshActor* Actor, bool bSelectInEditor)
{
	ActiveActor = Actor;
	SelectedGroups.Reset();
	SelectedEdges.Reset();
	SelectedCorners.Reset();
	LastSelectedGroup = INDEX_NONE;

	if (bSelectInEditor && GEditor)
	{
		// SelectNone / SelectActor fire ActorSelectionChangeNotify; the brush is already active, so skip the re-sync
		// (it would briefly see an empty selection and cancel the tool that is spawning this brush).
		TGuardValue<bool> SyncGuard(bSuppressSelectionSync, true);
		GEditor->SelectNone(false, true, false);
		if (Actor)
		{
			GEditor->SelectActor(Actor, true, true, true);
		}
	}
	ClearElementSelection();
}

void UAnvilEditorMode::GetSelectedAnvilActors(TArray<AAnvilMeshActor*>& OutActors) const
{
	OutActors.Reset();
	if (GEditor && GEditor->GetSelectedActors())
	{
		for (FSelectionIterator It(*GEditor->GetSelectedActors()); It; ++It)
		{
			if (AAnvilMeshActor* AnvilActor = Cast<AAnvilMeshActor>(*It))
			{
				OutActors.Add(AnvilActor);
			}
		}
	}
	if (OutActors.Num() == 0 && ActiveActor.IsValid())
	{
		OutActors.Add(ActiveActor.Get());
	}
}

// =========================================================================
// Undo
// =========================================================================

bool UAnvilEditorMode::ExecuteWithUndo(const FText& Description, AAnvilMeshActor* TargetActor, TFunctionRef<bool()> ActionFunc)
{
	if (!TargetActor)
	{
		return false;
	}
	FAnvilMeshSnapshot PreSnap = TargetActor->CaptureSnapshot();

	if (!ActionFunc())
	{
		// A failed operation may already have modified the mesh half way; never leave that behind without an undo step.
		TargetActor->ApplySnapshot(PreSnap);
		ValidateSelection();
		UpdateWidgetPivotAndBasis();
		return false;
	}

	{
		const FScopedTransaction Tx(Description);
		RecordMeshChange(TargetActor, MoveTemp(PreSnap));
	}
	ValidateSelection();
	UpdateWidgetPivotAndBasis();
	NotifyUVWindowRefresh();
	RedrawViewports();
	return true;
}

void UAnvilEditorMode::RecordMeshChange(AAnvilMeshActor* Actor, FAnvilMeshSnapshot&& PreSnapshot)
{
	if (!Actor)
	{
		return;
	}
	Actor->Modify();
	if (GUndo)
	{
		GUndo->StoreUndo(Actor, MakeUnique<FAnvilMeshSnapshotChange>(MoveTemp(PreSnapshot), Actor->CaptureSnapshot()));
	}
}

void UAnvilEditorMode::NotifyUVWindowRefresh()
{
	FAnvilEditorModule::Get().NotifyFastTextureSelectionChanged();
}

void UAnvilEditorMode::Notify(const FText& Message, bool bIsError)
{
	FNotificationInfo NotifyInfo(Message);
	NotifyInfo.ExpireDuration = bIsError ? 4.0f : 2.5f;
	NotifyInfo.bUseLargeFont = false;
	NotifyInfo.bFireAndForget = true;
	if (TSharedPtr<SNotificationItem> Item = FSlateNotificationManager::Get().AddNotification(NotifyInfo))
	{
		Item->SetCompletionState(bIsError ? SNotificationItem::CS_Fail : SNotificationItem::CS_None);
	}
}

void UAnvilEditorMode::RedrawViewports()
{
	if (GEditor)
	{
		GEditor->RedrawLevelEditingViewports(false);
	}
}

// =========================================================================
// Creating brushes
// =========================================================================

FVector UAnvilEditorMode::GetDefaultPrimitiveSize(EAnvilPrimitiveType Type)
{
	switch (Type)
	{
	case EAnvilPrimitiveType::Box:      return FVector(256.0, 256.0, 128.0);
	case EAnvilPrimitiveType::Cylinder: return FVector(192.0, 192.0, 192.0);
	case EAnvilPrimitiveType::Stairs:   return FVector(256.0, 192.0, 128.0);
	case EAnvilPrimitiveType::Wedge:    return FVector(256.0, 192.0, 128.0);
	case EAnvilPrimitiveType::Arch:     return FVector(64.0, 256.0, 192.0);
	case EAnvilPrimitiveType::Sphere:   return FVector(192.0, 192.0, 192.0);
	}
	return FVector(256.0, 256.0, 128.0);
}

void UAnvilEditorMode::BuildPrimitiveMesh(EAnvilPrimitiveType Type, const FVector& InSize, FDynamicMesh3& OutMesh, FString& OutLabel)
{
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	const double Tile = State.GetUnitsPerUVTile();
	const FVector Size(FMath::Max(1.0, InSize.X), FMath::Max(1.0, InSize.Y), FMath::Max(1.0, InSize.Z));

	switch (Type)
	{
	case EAnvilPrimitiveType::Box:
		FAnvilMeshOps::BuildBox(OutMesh, FVector3d(-Size.X * 0.5, -Size.Y * 0.5, 0.0), FVector3d(Size.X * 0.5, Size.Y * 0.5, Size.Z), Tile);
		OutLabel = TEXT("Block");
		break;
	case EAnvilPrimitiveType::Cylinder:
		FAnvilMeshOps::BuildCylinder(OutMesh, FMath::Max(Size.X, Size.Y) * 0.5, Size.Z, State.CylinderSides, Tile);
		OutLabel = TEXT("Cylinder");
		break;
	case EAnvilPrimitiveType::Stairs:
		FAnvilMeshOps::BuildStairs(OutMesh, Size.Y, Size.X, Size.Z, State.StairSteps, Tile);
		OutLabel = TEXT("Stairs");
		break;
	case EAnvilPrimitiveType::Wedge:
		FAnvilMeshOps::BuildWedge(OutMesh, Size.Y, Size.X, Size.Z, Tile);
		OutLabel = TEXT("Wedge");
		break;
	case EAnvilPrimitiveType::Arch:
		FAnvilMeshOps::BuildArch(OutMesh, Size.Y, Size.X, Size.Z, FMath::Min(Size.Y * 0.2, 32.0), State.ArchSegments, Tile);
		OutLabel = TEXT("Arch");
		break;
	case EAnvilPrimitiveType::Sphere:
		FAnvilMeshOps::BuildSphere(OutMesh, FMath::Max(Size.X, Size.Y) * 0.5, State.CylinderSides, FMath::Max(6, State.CylinderSides / 2), Tile);
		OutLabel = TEXT("Sphere");
		break;
	}
}

AAnvilMeshActor* UAnvilEditorMode::SpawnMeshActor(FDynamicMesh3&& Mesh, const FTransform& Transform, const FString& Label, const AAnvilMeshActor* CopyMaterialsFrom)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return nullptr;
	}

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Params.ObjectFlags |= RF_Transactional;
	AAnvilMeshActor* NewActor = World->SpawnActor<AAnvilMeshActor>(AAnvilMeshActor::StaticClass(), Transform, Params);
	if (!NewActor)
	{
		return nullptr;
	}

	NewActor->SetActorLabel(Label);

	UDynamicMeshComponent* DstComp = NewActor->GetDynamicMeshComponent();
	const UDynamicMeshComponent* SrcComp = CopyMaterialsFrom ? CopyMaterialsFrom->GetDynamicMeshComponent() : nullptr;
	if (DstComp && SrcComp)
	{
		// Same slot order as the source so material IDs stored on the triangles keep pointing at the same materials.
		for (int32 i = 0; i < SrcComp->GetNumMaterials(); ++i)
		{
			DstComp->SetMaterial(i, SrcComp->GetMaterial(i));
		}
		NewActor->bSharpNormalsOnGroupBoundaries = CopyMaterialsFrom->bSharpNormalsOnGroupBoundaries;
		NewActor->NormalSmoothingAngle = CopyMaterialsFrom->NormalSmoothingAngle;
	}
	NewActor->EnsureDefaultMaterial(FAnvilEditorState::Get().GetActiveOrDefaultMaterial());
	NewActor->SetAnvilMesh(MoveTemp(Mesh), true);
	return NewActor;
}

AAnvilMeshActor* UAnvilEditorMode::SpawnPrimitiveAt(EAnvilPrimitiveType Type, const FVector& WorldBaseCenter, const FVector& Size)
{
	FDynamicMesh3 Mesh;
	FString Label;
	BuildPrimitiveMesh(Type, Size, Mesh, Label);
	if (Mesh.TriangleCount() == 0)
	{
		Notify(NSLOCTEXT("Anvil", "PrimFailed", "Could not build that primitive"), true);
		return nullptr;
	}

	const FScopedTransaction Tx(NSLOCTEXT("Anvil", "TxCreatePrimitive", "Anvil Create Primitive"));
	AAnvilMeshActor* NewActor = SpawnMeshActor(MoveTemp(Mesh), FTransform(WorldBaseCenter), Label, nullptr);
	if (NewActor)
	{
		SetActiveActor(NewActor, true);
		RedrawViewports();
	}
	return NewActor;
}

AAnvilMeshActor* UAnvilEditorMode::SpawnPrimitiveInFrontOfCamera(EAnvilPrimitiveType Type)
{
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	const FVector Size = GetDefaultPrimitiveSize(Type);

	FVector SpawnLoc = FVector::ZeroVector;
	if (GCurrentLevelEditingViewportClient)
	{
		const FVector CamLoc = GCurrentLevelEditingViewportClient->GetViewLocation();
		const FVector CamDir = GCurrentLevelEditingViewportClient->GetViewRotation().Vector();

		// Sit on whatever the camera is looking at; otherwise float a few metres ahead.
		FVector Target = CamLoc + CamDir * 500.0;
		if (UWorld* World = GetWorld())
		{
			FHitResult Hit;
			const FCollisionQueryParams Params(SCENE_QUERY_STAT(AnvilSpawn), true);
			if (World->LineTraceSingleByChannel(Hit, CamLoc, CamLoc + CamDir * 5000.0, ECC_Visibility, Params))
			{
				Target = Hit.ImpactPoint;
			}
			else
			{
				Target.Z -= Size.Z * 0.5;
			}
		}
		SpawnLoc = State.SnapPointToGrid(Target);
	}
	return SpawnPrimitiveAt(Type, SpawnLoc, Size);
}
