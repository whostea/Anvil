#include "Tools/AnvilTools.h"
#include "AnvilEditorMode.h"
#include "AnvilMeshOps.h"
#include "AnvilSettings.h"
#include "AnvilViewportUtils.h"

#include "EditorViewportClient.h"
#include "SceneManagement.h"
#include "ScopedTransaction.h"

using namespace UE::Geometry;

bool FAnvilClipTool::Begin(FText& OutFailReason)
{
	TArray<AAnvilMeshActor*> Targets;
	Mode.GetSelectedAnvilActors(Targets);
	if (Targets.Num() == 0)
	{
		OutFailReason = NSLOCTEXT("Anvil", "ClipNoBrush", "Clip: select the Anvil brushes to cut first");
		return false;
	}
	return true;
}

bool FAnvilClipTool::StepBack()
{
	// First right-click / Escape discards the drawn plane, the second one leaves the tool.
	if (bHasPlane || bDraggingLine)
	{
		bHasPlane = false;
		bDraggingLine = false;
		return true;
	}
	return false;
}

void FAnvilClipTool::OnMouseMove(FEditorViewportClient* ViewportClient, int32 MouseX, int32 MouseY)
{
	if (!bDraggingLine || !ViewportClient || !ViewportClient->Viewport)
	{
		return;
	}
	const FAnvilViewRay Ray(ViewportClient, MouseX, MouseY);

	// The second point is dragged on the plane through the first point that faces along PlaneDepthDir.
	FVector Hit;
	if (!AnvilViewport::IntersectRayPlane(Ray, PointA, PlaneDepthDir, Hit))
	{
		return;
	}
	PointB = FAnvilEditorState::Get().SnapPointToGrid(Hit);

	const FVector LineDir = (PointB - PointA).GetSafeNormal();
	const FVector Normal = FVector::CrossProduct(LineDir, PlaneDepthDir).GetSafeNormal();
	bHasPlane = !LineDir.IsNearlyZero() && !Normal.IsNearlyZero();
	if (bHasPlane)
	{
		PlaneOrigin = 0.5 * (PointA + PointB);
		PlaneNormal = Normal;
	}
}

bool FAnvilClipTool::OnInputKey(FEditorViewportClient* ViewportClient, FKey Key, EInputEvent Event)
{
	FAnvilEditorState& State = FAnvilEditorState::Get();

	if (Key == EKeys::LeftMouseButton)
	{
		if ((Event == IE_Pressed || Event == IE_DoubleClick) && ViewportClient && ViewportClient->Viewport)
		{
			const FIntPoint Mouse = Mode.GetLastMousePos();
			const FAnvilViewRay Ray(ViewportClient, Mouse.X, Mouse.Y);
			const AAnvilMeshActor* Active = Mode.GetActiveMeshActor();
			FVector HitNormal;
			if (AnvilViewport::RaycastSceneOrPlane(Mode.GetWorld(), Ray, Active ? Active->GetActorLocation().Z : 0.0, PointA, HitNormal))
			{
				// Looking down (or up) at the brush gives the classic vertical Hammer cut; from the side the
				// plane goes straight into the screen.
				const FVector ViewDir = Ray.View->GetViewDirection();
				PlaneDepthDir = FMath::Abs(ViewDir.Z) > 0.45 ? FVector::UpVector : ViewDir.GetSafeNormal();
				PointB = PointA;
				bDraggingLine = true;
				bHasPlane = false;
			}
		}
		else if (Event == IE_Released)
		{
			bDraggingLine = false;
		}
		return true;
	}

	if (Event != IE_Pressed)
	{
		return false;
	}

	// Tab (or the Clip hotkey pressed again with Shift+X) cycles which side survives.
	const bool bCycleKey = Key == EKeys::Tab || (Key == EKeys::X && ViewportClient && ViewportClient->IsShiftPressed());
	if (bCycleKey)
	{
		State.ClipKeepMode = static_cast<EAnvilClipKeepMode>((static_cast<int32>(State.ClipKeepMode) + 1) % 3);
		return true;
	}
	if (Key == EKeys::F && bHasPlane)
	{
		PlaneNormal = -PlaneNormal;
		return true;
	}
	if (Key == EKeys::Enter)
	{
		if (bHasPlane)
		{
			Commit(true);
		}
		return true;
	}
	if (Key == EKeys::SpaceBar)
	{
		if (bHasPlane)
		{
			Commit(false);
		}
		return true;
	}
	return false;
}

void FAnvilClipTool::Commit(bool bExitToolAfter)
{
	if (!bHasPlane)
	{
		return;
	}

	TArray<AAnvilMeshActor*> Targets;
	Mode.GetSelectedAnvilActors(Targets);
	if (Targets.Num() == 0)
	{
		return;
	}

	const FAnvilEditorState& State = FAnvilEditorState::Get();
	const FVector WorldOrigin = PlaneOrigin;
	const FVector WorldNormal = PlaneNormal;
	bHasPlane = false;
	bDraggingLine = false;

	int32 NumCut = 0;
	{
		const FScopedTransaction Tx(NSLOCTEXT("Anvil", "TxClipMesh", "Anvil Clip"));
		for (AAnvilMeshActor* Actor : Targets)
		{
			if (!Actor || !Actor->GetAnvilMesh())
			{
				continue;
			}

			// Skip brushes the plane does not actually cross, so they are not replaced by an identical copy.
			const FBox Bounds = Actor->GetComponentsBoundingBox(true);
			if (Bounds.IsValid)
			{
				const FVector Extent = Bounds.GetExtent();
				const double Radius = FMath::Abs(Extent.X * WorldNormal.X) + FMath::Abs(Extent.Y * WorldNormal.Y) + FMath::Abs(Extent.Z * WorldNormal.Z);
				if (FMath::Abs(FVector::DotProduct(Bounds.GetCenter() - WorldOrigin, WorldNormal)) >= Radius)
				{
					continue;
				}
			}

			FAnvilMeshSnapshot PreSnap = Actor->CaptureSnapshot();
			const FTransform Xform = Actor->GetActorTransform();
			const FVector3d LocalOrigin(Xform.InverseTransformPosition(WorldOrigin));
			// A plane normal transforms with the transpose of the local-to-world matrix: unrotate, then
			// multiply (not divide) by the scale. The old NoScale version tilted the cut on stretched brushes.
			const FVector3d LocalNormal(FVector(Xform.GetRotation().UnrotateVector(WorldNormal) * Xform.GetScale3D()).GetSafeNormal());

			FDynamicMesh3 BackHalf;
			bool bHasBackHalf = false;
			Actor->EditAnvilMesh([&](FDynamicMesh3& Mesh)
			{
				if (State.ClipKeepMode == EAnvilClipKeepMode::Both)
				{
					bHasBackHalf = FAnvilMeshOps::ClipMeshByPlane(Mesh, &BackHalf, LocalOrigin, LocalNormal, EAnvilClipKeepMode::Both, State.bClipCapNewSurfaces, State.GetUnitsPerUVTile());
				}
				else
				{
					FAnvilMeshOps::ClipMeshByPlane(Mesh, nullptr, LocalOrigin, LocalNormal, State.ClipKeepMode, State.bClipCapNewSurfaces, State.GetUnitsPerUVTile());
				}
			}, true, true);

			Mode.RecordMeshChange(Actor, MoveTemp(PreSnap));
			++NumCut;

			if (bHasBackHalf && BackHalf.TriangleCount() > 0)
			{
				Mode.SpawnMeshActor(MoveTemp(BackHalf), Xform, Actor->GetActorLabel() + TEXT("_Clip"), Actor);
			}
		}
	}

	if (NumCut == 0)
	{
		UAnvilEditorMode::Notify(NSLOCTEXT("Anvil", "ClipMissed", "Clip: the plane does not cross any selected brush"));
	}

	Mode.ClearElementSelection();
	if (bExitToolAfter)
	{
		Mode.FinishActiveTool();
	}
}

void FAnvilClipTool::Render(const FSceneView* View, FPrimitiveDrawInterface* PDI)
{
	if (!bDraggingLine && !bHasPlane)
	{
		return;
	}
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	const FLinearColor LineColor(1.0f, 0.65f, 0.0f);
	const FLinearColor PlaneColor(1.0f, 0.45f, 0.1f);

	PDI->DrawPoint(PointA, LineColor, 10.0f, SDPG_Foreground);
	PDI->DrawPoint(PointB, LineColor, 10.0f, SDPG_Foreground);
	PDI->DrawLine(PointA, PointB, LineColor, SDPG_Foreground, 3.0f, 0.0f, true);

	if (!bHasPlane)
	{
		return;
	}

	const FVector LineDir = (PointB - PointA).GetSafeNormal();
	const FVector UpDir = FVector::CrossProduct(PlaneNormal, LineDir).GetSafeNormal();
	const double HalfSpan = FMath::Max(150.0, FVector::Distance(PointA, PointB) * 0.75);
	const FVector C0 = PlaneOrigin - LineDir * HalfSpan - UpDir * HalfSpan;
	const FVector C1 = PlaneOrigin + LineDir * HalfSpan - UpDir * HalfSpan;
	const FVector C2 = PlaneOrigin + LineDir * HalfSpan + UpDir * HalfSpan;
	const FVector C3 = PlaneOrigin - LineDir * HalfSpan + UpDir * HalfSpan;
	PDI->DrawLine(C0, C1, PlaneColor, SDPG_Foreground, 2.0f, 0.0f, true);
	PDI->DrawLine(C1, C2, PlaneColor, SDPG_Foreground, 2.0f, 0.0f, true);
	PDI->DrawLine(C2, C3, PlaneColor, SDPG_Foreground, 2.0f, 0.0f, true);
	PDI->DrawLine(C3, C0, PlaneColor, SDPG_Foreground, 2.0f, 0.0f, true);

	// Arrows point at the side(s) that will be kept.
	if (State.ClipKeepMode == EAnvilClipKeepMode::Front || State.ClipKeepMode == EAnvilClipKeepMode::Both)
	{
		PDI->DrawLine(PlaneOrigin, PlaneOrigin + PlaneNormal * 64.0, FLinearColor(0.2f, 1.0f, 0.35f), SDPG_Foreground, 3.0f, 0.0f, true);
	}
	if (State.ClipKeepMode == EAnvilClipKeepMode::Back || State.ClipKeepMode == EAnvilClipKeepMode::Both)
	{
		PDI->DrawLine(PlaneOrigin, PlaneOrigin - PlaneNormal * 64.0, FLinearColor(0.2f, 0.75f, 1.0f), SDPG_Foreground, 3.0f, 0.0f, true);
	}
}

FString FAnvilClipTool::GetStatusText() const
{
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	const TCHAR* ModeStr = (State.ClipKeepMode == EAnvilClipKeepMode::Front) ? TEXT("keep front")
		: ((State.ClipKeepMode == EAnvilClipKeepMode::Back) ? TEXT("keep back") : TEXT("keep both"));
	if (!bHasPlane)
	{
		return FString::Printf(TEXT("CLIP [%s]  |  Drag LMB: cut line  |  Tab: which side to keep  |  RMB / Esc: done"), ModeStr);
	}
	return FString::Printf(TEXT("CLIP [%s]  |  Enter: cut  |  Space: cut and stay  |  Tab: side  |  F: flip  |  RMB / Esc: discard"), ModeStr);
}
