// Loop Cut and Knife tools.

#include "Tools/AnvilTools.h"
#include "AnvilEditorMode.h"
#include "AnvilMeshOps.h"
#include "AnvilSettings.h"
#include "AnvilViewportUtils.h"

#include "EditorViewportClient.h"
#include "SceneManagement.h"

using namespace UE::Geometry;

namespace AnvilCutLocal
{
	constexpr double EdgePickPixels = 22.0;
	constexpr double SnapPickPixels = 14.0;
}

// =========================================================================
// Loop Cut
// =========================================================================

bool FAnvilLoopCutTool::Begin(FText& OutFailReason)
{
	if (!Mode.GetActiveMeshActor())
	{
		OutFailReason = NSLOCTEXT("Anvil", "LoopCutNoBrush", "Loop Cut: select an Anvil brush first");
		return false;
	}
	return true;
}

void FAnvilLoopCutTool::OnMouseMove(FEditorViewportClient* ViewportClient, int32 MouseX, int32 MouseY)
{
	bHasPreview = false;
	PreviewSegments.Reset();
	HoveredEdge = INDEX_NONE;

	AAnvilMeshActor* Actor = Mode.GetActiveMeshActor();
	if (!Actor || !Actor->GetAnvilMesh() || !ViewportClient || !ViewportClient->Viewport)
	{
		return;
	}
	const FAnvilViewRay Ray(ViewportClient, MouseX, MouseY);
	if (!Ray.IsValid())
	{
		return;
	}

	const FAnvilEditorState& State = FAnvilEditorState::Get();
	const FDynamicMesh3& Mesh = *Actor->GetAnvilMesh();
	const FGroupTopology& Topo = Actor->GetGroupTopology();

	FVector HitWorld;
	if (!FAnvilMeshOps::PickEdge(Mesh, Topo, Actor->GetActorTransform(), Ray.View, Ray.Pixel, AnvilCutLocal::EdgePickPixels, State.bHitBackfaces, HoveredEdge, HoveredEdgeT, HitWorld))
	{
		HoveredEdge = INDEX_NONE;
		return;
	}

	// A single cut snaps to the grid along the edge (or to the midpoint); Ctrl slides freely.
	// Several cuts are always spread evenly, so the position along the edge does not matter.
	if (!ViewportClient->IsCtrlPressed() && State.LoopCutCount == 1)
	{
		const double EdgeLen = Topo.GetEdgeArcLength(HoveredEdge);
		const double GridStep = State.GetEffectiveGridSize();
		if (State.bAbsoluteWorldGridSnap && EdgeLen > GridStep * 1.5)
		{
			const double SnappedDist = FMath::Clamp(FMath::GridSnap(HoveredEdgeT * EdgeLen, GridStep), GridStep * 0.25, EdgeLen - GridStep * 0.25);
			HoveredEdgeT = SnappedDist / EdgeLen;
		}
		else if (FMath::Abs(HoveredEdgeT - 0.5) < 0.06)
		{
			HoveredEdgeT = 0.5;
		}
	}

	bHasPreview = FAnvilMeshOps::ComputeLoopCutPreview(Mesh, Topo, HoveredEdge, HoveredEdgeT, State.LoopCutCount, PreviewSegments);
}

bool FAnvilLoopCutTool::OnInputKey(FEditorViewportClient* ViewportClient, FKey Key, EInputEvent Event)
{
	if (Key == EKeys::MouseScrollUp || Key == EKeys::MouseScrollDown)
	{
		if (Event == IE_Pressed)
		{
			FAnvilEditorState& State = FAnvilEditorState::Get();
			State.LoopCutCount = FMath::Clamp(State.LoopCutCount + (Key == EKeys::MouseScrollUp ? 1 : -1), 1, 16);
			const FIntPoint Mouse = Mode.GetLastMousePos();
			OnMouseMove(ViewportClient, Mouse.X, Mouse.Y);
		}
		return true;
	}

	if (Key == EKeys::LeftMouseButton)
	{
		if (Event == IE_Pressed && bHasPreview)
		{
			Commit();
			// The mesh changed under the cursor: refresh the preview right away for the next cut.
			const FIntPoint Mouse = Mode.GetLastMousePos();
			OnMouseMove(ViewportClient, Mouse.X, Mouse.Y);
		}
		return true;
	}

	if (Event == IE_Pressed && Key == EKeys::Enter)
	{
		Mode.FinishActiveTool();
		return true;
	}
	return false;
}

void FAnvilLoopCutTool::Commit()
{
	AAnvilMeshActor* Actor = Mode.GetActiveMeshActor();
	if (!Actor || HoveredEdge == INDEX_NONE)
	{
		return;
	}

	const int32 TargetEdge = HoveredEdge;
	const double TargetT = HoveredEdgeT;
	const int32 NumCuts = FAnvilEditorState::Get().LoopCutCount;

	bHasPreview = false;
	PreviewSegments.Reset();
	HoveredEdge = INDEX_NONE;

	const bool bDone = Mode.ExecuteWithUndo(NSLOCTEXT("Anvil", "TxLoopCut", "Anvil Loop Cut"), Actor, [&]()
	{
		bool bOk = false;
		Actor->EditAnvilMesh([&](FDynamicMesh3& Mesh)
		{
			FGroupTopology Topo(&Mesh, true);
			bOk = FAnvilMeshOps::InsertLoopCut(Mesh, Topo, TargetEdge, TargetT, NumCuts);
		}, true, true);
		return bOk;
	});
	if (!bDone)
	{
		UAnvilEditorMode::Notify(NSLOCTEXT("Anvil", "LoopCutFailed", "Loop Cut: this edge is not part of a quad ring"));
	}
	// Stay in the tool for the next cut.
}

void FAnvilLoopCutTool::Render(const FSceneView* View, FPrimitiveDrawInterface* PDI)
{
	AAnvilMeshActor* Actor = Mode.GetActiveMeshActor();
	if (!Actor || !bHasPreview)
	{
		return;
	}
	const FTransform Xform = Actor->GetActorTransform();
	const FLinearColor CutColor(0.0f, 1.0f, 0.92f, 1.0f);
	for (const TPair<FVector3d, FVector3d>& Seg : PreviewSegments)
	{
		const FVector WA = Xform.TransformPosition(FVector(Seg.Key));
		const FVector WB = Xform.TransformPosition(FVector(Seg.Value));
		PDI->DrawLine(WA, WB, CutColor, SDPG_Foreground, 3.0f, 0.0f, true);
		PDI->DrawPoint(WA, FLinearColor::Yellow, 6.0f, SDPG_Foreground);
		PDI->DrawPoint(WB, FLinearColor::Yellow, 6.0f, SDPG_Foreground);
	}
}

FString FAnvilLoopCutTool::GetStatusText() const
{
	return FString::Printf(TEXT("LOOP CUT x%d  |  Hover an edge + LMB: cut  |  Scroll: number of cuts  |  Ctrl: free slide  |  RMB / Esc: done"),
		FAnvilEditorState::Get().LoopCutCount);
}

// =========================================================================
// Knife
// =========================================================================

bool FAnvilKnifeTool::Begin(FText& OutFailReason)
{
	if (!Mode.GetActiveMeshActor())
	{
		OutFailReason = NSLOCTEXT("Anvil", "KnifeNoBrush", "Knife: select an Anvil brush first");
		return false;
	}
	return true;
}

bool FAnvilKnifeTool::StepBack()
{
	if (bHasStart)
	{
		bHasStart = false;
		return true;
	}
	return false;
}

void FAnvilKnifeTool::OnMouseMove(FEditorViewportClient* ViewportClient, int32 MouseX, int32 MouseY)
{
	bHasHover = false;
	AAnvilMeshActor* Actor = Mode.GetActiveMeshActor();
	if (!Actor || !Actor->GetAnvilMesh() || !ViewportClient || !ViewportClient->Viewport)
	{
		return;
	}
	const FAnvilViewRay Ray(ViewportClient, MouseX, MouseY);
	if (!Ray.IsValid())
	{
		return;
	}

	const FDynamicMesh3& Mesh = *Actor->GetAnvilMesh();
	const FGroupTopology& Topo = Actor->GetGroupTopology();
	const FTransform ActorXform = Actor->GetActorTransform();
	const FAnvilEditorState& State = FAnvilEditorState::Get();

	// Snap priority: vertex, then edge (midpoint when close to it), then anywhere on a face.
	int32 Cid = INDEX_NONE;
	if (FAnvilMeshOps::PickVertex(Mesh, Topo, ActorXform, Ray.View, Ray.Pixel, AnvilCutLocal::SnapPickPixels, State.bHitBackfaces, Cid, HoverWorld))
	{
		bHasHover = true;
		return;
	}

	int32 Eid = INDEX_NONE;
	double EdgeT = 0.5;
	if (FAnvilMeshOps::PickEdge(Mesh, Topo, ActorXform, Ray.View, Ray.Pixel, AnvilCutLocal::SnapPickPixels, State.bHitBackfaces, Eid, EdgeT, HoverWorld))
	{
		if (FMath::Abs(EdgeT - 0.5) < 0.08 && Topo.Edges.IsValidIndex(Eid))
		{
			HoverWorld = ActorXform.TransformPosition(FVector(Topo.GetEdgeMidpoint(Eid)));
		}
		bHasHover = true;
		return;
	}

	int32 Gid = INDEX_NONE;
	double HitDist = 0.0;
	FVector HitNormal;
	bHasHover = FAnvilMeshOps::PickFace(Mesh, Topo, ActorXform, Ray.ToRay(), State.bHitBackfaces, Gid, HitDist, HoverWorld, HitNormal);
}

bool FAnvilKnifeTool::OnInputKey(FEditorViewportClient* ViewportClient, FKey Key, EInputEvent Event)
{
	if (Key == EKeys::LeftMouseButton)
	{
		if (Event == IE_Pressed)
		{
			const FIntPoint Mouse = Mode.GetLastMousePos();
			OnMouseMove(ViewportClient, Mouse.X, Mouse.Y);
			Click();
		}
		return true;
	}
	if (Event == IE_Pressed && Key == EKeys::Enter)
	{
		Mode.FinishActiveTool();
		return true;
	}
	return false;
}

void FAnvilKnifeTool::Click()
{
	AAnvilMeshActor* Actor = Mode.GetActiveMeshActor();
	if (!Actor || !Actor->GetAnvilMesh() || !bHasHover)
	{
		return;
	}

	if (!bHasStart)
	{
		bHasStart = true;
		StartWorld = HoverWorld;
		return;
	}

	const FTransform ActorXform = Actor->GetActorTransform();
	const FVector3d LocalP0(ActorXform.InverseTransformPosition(StartWorld));
	const FVector3d LocalP1(ActorXform.InverseTransformPosition(HoverWorld));
	if (DistanceSquared(LocalP0, LocalP1) < 1e-6)
	{
		return;
	}

	// The face being cut is the one whose surface contains the middle of the segment. Compare against the
	// closest point on each triangle (not the triangle centroid, which picks the wrong face on large polygons).
	const FVector3d MidLocal = 0.5 * (LocalP0 + LocalP1);
	const FDynamicMesh3& SourceMesh = *Actor->GetAnvilMesh();
	int32 TargetGroup = INDEX_NONE;
	double BestDistSq = TNumericLimits<double>::Max();
	for (int32 Tid : SourceMesh.TriangleIndicesItr())
	{
		FVector3d A, B, C;
		SourceMesh.GetTriVertices(Tid, A, B, C);
		const FVector Closest = FMath::ClosestPointOnTriangleToPoint(FVector(MidLocal), FVector(A), FVector(B), FVector(C));
		const double DistSq = FVector::DistSquared(Closest, FVector(MidLocal));
		if (DistSq < BestDistSq)
		{
			BestDistSq = DistSq;
			TargetGroup = SourceMesh.GetTriangleGroup(Tid);
		}
	}

	bHasStart = false;
	if (TargetGroup == INDEX_NONE)
	{
		return;
	}

	const bool bDone = Mode.ExecuteWithUndo(NSLOCTEXT("Anvil", "TxKnifeCut", "Anvil Knife Cut"), Actor, [&]()
	{
		bool bOk = false;
		Actor->EditAnvilMesh([&](FDynamicMesh3& Mesh)
		{
			const FGroupTopology Topo(&Mesh, true);
			bOk = FAnvilMeshOps::CutFaceBetweenPoints(Mesh, Topo, TargetGroup, LocalP0, LocalP1);
		}, true, true);
		return bOk;
	});
	if (!bDone)
	{
		UAnvilEditorMode::Notify(NSLOCTEXT("Anvil", "KnifeFailed", "Knife: could not cut the face between these two points"));
	}
}

void FAnvilKnifeTool::Render(const FSceneView* View, FPrimitiveDrawInterface* PDI)
{
	const FLinearColor HoverColor(1.0f, 0.9f, 0.1f);
	if (bHasHover)
	{
		PDI->DrawPoint(HoverWorld, HoverColor, 9.0f, SDPG_Foreground);
	}
	if (bHasStart)
	{
		PDI->DrawPoint(StartWorld, FLinearColor(1.0f, 0.5f, 0.0f), 10.0f, SDPG_Foreground);
		if (bHasHover)
		{
			PDI->DrawLine(StartWorld, HoverWorld, HoverColor, SDPG_Foreground, 3.0f, 0.0f, true);
		}
	}
}

FString FAnvilKnifeTool::GetStatusText() const
{
	return bHasStart
		? TEXT("KNIFE  |  Click the end point on the same face  |  RMB / Esc: drop the start point")
		: TEXT("KNIFE  |  Click the start point (snaps to vertices, edges, midpoints)  |  RMB / Esc: done");
}
