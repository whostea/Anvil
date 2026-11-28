#include "Tools/AnvilTools.h"
#include "AnvilEditorMode.h"
#include "AnvilMeshOps.h"
#include "AnvilSettings.h"

#include "EditorViewportClient.h"
#include "ScopedTransaction.h"

using namespace UE::Geometry;

namespace AnvilBevelLocal
{
	/** Below this the tool shows (and applies) nothing. */
	constexpr double MinAmount = 0.1;

	/** World units per pixel of mouse travel near the brush, so the amount follows the cursor at any zoom. */
	double GetUnitsPerPixel(FEditorViewportClient* ViewportClient, const AAnvilMeshActor* Target)
	{
		if (!ViewportClient || !ViewportClient->Viewport)
		{
			return 0.25;
		}
		if (!ViewportClient->IsPerspective())
		{
			return FMath::Max(0.02, static_cast<double>(ViewportClient->GetOrthoUnitsPerPixel(ViewportClient->Viewport)));
		}
		const FVector Focus = Target ? Target->GetComponentsBoundingBox(true).GetCenter() : FVector::ZeroVector;
		return FMath::Max(0.02, FVector::Distance(ViewportClient->GetViewLocation(), Focus) * 0.0009);
	}
}

bool FAnvilBevelInsetTool::Begin(FText& OutFailReason)
{
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	AAnvilMeshActor* ActiveActor = Mode.GetActiveMeshActor();

	bOnEdges = bIsBevel && State.SelectMode == EAnvilSelectMode::Edge;
	if (bOnEdges)
	{
		Elements = Mode.GetSelectedEdges().Array();
	}
	else if (State.SelectMode == EAnvilSelectMode::Face)
	{
		Elements = Mode.GetSelectedGroups().Array();
	}

	if (!ActiveActor || !ActiveActor->GetAnvilMesh() || Elements.Num() == 0)
	{
		OutFailReason = bIsBevel
			? NSLOCTEXT("Anvil", "BevelNeedsSel", "Bevel: select edges or faces first")
			: NSLOCTEXT("Anvil", "InsetNeedsSel", "Inset: select faces first");
		return false;
	}

	Actor = ActiveActor;
	PreSnapshot = ActiveActor->CaptureSnapshot();
	// Like Blender: the tool starts at zero and the amount grows as the mouse moves away from where it was.
	// (Starting from the last used width made B instantly carve a huge bevel.)
	BaseValue = 0.0;
	CurrentValue = 0.0;
	// The mouse anchor is taken on the first move: the tool may be started from a panel button, where the
	// last known viewport cursor position is stale and would make the amount jump.
	bHasAnchor = false;
	return true;
}

void FAnvilBevelInsetTool::Cancel()
{
	if (AAnvilMeshActor* Target = Actor.Get())
	{
		Target->ApplySnapshot(PreSnapshot, true);
	}
}

void FAnvilBevelInsetTool::ApplyPreview()
{
	AAnvilMeshActor* Target = Actor.Get();
	if (!Target)
	{
		return;
	}
	const FAnvilEditorState& State = FAnvilEditorState::Get();

	// Always rebuild from the untouched mesh; collision is rebuilt once on commit.
	Target->ApplySnapshot(PreSnapshot, false);
	if (CurrentValue < AnvilBevelLocal::MinAmount)
	{
		return;
	}
	Target->EditAnvilMesh([&](FDynamicMesh3& Mesh)
	{
		const FGroupTopology Topo(&Mesh, true);
		if (!bIsBevel)
		{
			TArray<int32> Inner;
			FAnvilMeshOps::InsetFaces(Mesh, Elements, CurrentValue, State.GetUnitsPerUVTile(), Inner);
		}
		else if (bOnEdges)
		{
			FAnvilMeshOps::BevelEdges(Mesh, Topo, Elements, CurrentValue, State.BevelSegments, State.BevelRoundness, State.GetUnitsPerUVTile());
		}
		else
		{
			FAnvilMeshOps::BevelFaces(Mesh, Topo, Elements, CurrentValue, State.BevelSegments, State.BevelRoundness, State.GetUnitsPerUVTile());
		}
	}, true, false);
}

void FAnvilBevelInsetTool::OnMouseMove(FEditorViewportClient* ViewportClient, int32 MouseX, int32 MouseY)
{
	if (!bHasAnchor)
	{
		bHasAnchor = true;
		AnchorMouseX = MouseX;
		return;
	}

	const double UnitsPerPixel = AnvilBevelLocal::GetUnitsPerPixel(ViewportClient, Actor.Get());
	double NewValue = FMath::Max(0.0, static_cast<double>(MouseX - AnchorMouseX) * UnitsPerPixel);
	// Ctrl snaps the amount to whole units for clean, repeatable numbers.
	if (ViewportClient && ViewportClient->IsCtrlPressed())
	{
		NewValue = FMath::RoundToDouble(NewValue);
	}
	if (!FMath::IsNearlyEqual(NewValue, CurrentValue, 1e-4))
	{
		CurrentValue = NewValue;
		ApplyPreview();
	}
}

bool FAnvilBevelInsetTool::OnInputKey(FEditorViewportClient* ViewportClient, FKey Key, EInputEvent Event)
{
	if (Key == EKeys::MouseScrollUp || Key == EKeys::MouseScrollDown)
	{
		if (bIsBevel && Event == IE_Pressed)
		{
			FAnvilEditorState& State = FAnvilEditorState::Get();
			State.BevelSegments = FMath::Clamp(State.BevelSegments + (Key == EKeys::MouseScrollUp ? 1 : -1), 0, 16);
			ApplyPreview();
		}
		// Swallow the wheel either way: zooming the camera mid-drag would shift the anchor.
		return true;
	}

	if (Key == EKeys::LeftMouseButton || Key == EKeys::Enter)
	{
		if (Event == IE_Pressed || Event == IE_DoubleClick)
		{
			Commit();
		}
		return true;
	}
	return false;
}

void FAnvilBevelInsetTool::Commit()
{
	FAnvilEditorState& State = FAnvilEditorState::Get();
	if (bIsBevel)
	{
		State.BevelWidth = static_cast<float>(CurrentValue);
	}
	else
	{
		State.InsetDistance = static_cast<float>(CurrentValue);
	}

	if (CurrentValue < AnvilBevelLocal::MinAmount)
	{
		// Nothing was dialled in: leave the mesh as it was and record nothing.
		if (AAnvilMeshActor* Target = Actor.Get())
		{
			Target->ApplySnapshot(PreSnapshot, true);
		}
		Mode.FinishActiveTool();
		return;
	}

	if (AAnvilMeshActor* Target = Actor.Get())
	{
		Target->CommitMeshEdit(true, true);
		const FScopedTransaction Tx(bIsBevel
			? NSLOCTEXT("Anvil", "TxBevel", "Anvil Bevel")
			: NSLOCTEXT("Anvil", "TxInset", "Anvil Inset"));
		Mode.RecordMeshChange(Target, MoveTemp(PreSnapshot));
	}

	// Must be the last statement: the mode retires this tool.
	Mode.FinishActiveTool();
}

FString FAnvilBevelInsetTool::GetStatusText() const
{
	if (bIsBevel)
	{
		return FString::Printf(TEXT("BEVEL  %.1f  x%d segments  |  Move the mouse right: width (Ctrl: whole units)  |  Scroll: segments  |  LMB / Enter: apply  |  RMB / Esc: cancel"),
			CurrentValue, FAnvilEditorState::Get().BevelSegments);
	}
	return FString::Printf(TEXT("INSET  %.1f  |  Move the mouse right: distance (Ctrl: whole units)  |  LMB / Enter: apply  |  RMB / Esc: cancel"), CurrentValue);
}
