// Transform gizmo integration: pivot, sub-element move / rotate / scale, Shift+drag extrude.

#include "AnvilEditorMode.h"
#include "AnvilMeshOps.h"
#include "AnvilSettings.h"

#include "Editor.h"
#include "EditorViewportClient.h"
#include "Settings/LevelEditorViewportSettings.h"
#include "ScopedTransaction.h"
#include "AnvilViewportUtils.h"
#include "Engine/World.h"

using namespace UE::Geometry;

// =========================================================================
// Widget
// =========================================================================

bool UAnvilEditorMode::UsesTransformWidget() const
{
	return ActiveTool == nullptr;
}

bool UAnvilEditorMode::UsesTransformWidget(UE::Widget::EWidgetMode CheckMode) const
{
	return UsesTransformWidget();
}

bool UAnvilEditorMode::ShouldDrawWidget() const
{
	if (ActiveTool)
	{
		return false;
	}
	if (FAnvilEditorState::Get().SelectMode == EAnvilSelectMode::Object)
	{
		return GEditor && GEditor->GetSelectedActorCount() > 0;
	}
	return bHasValidWidgetPivot && ActiveActor.IsValid();
}

FVector UAnvilEditorMode::GetWidgetLocation() const
{
	if (FAnvilEditorState::Get().SelectMode == EAnvilSelectMode::Object)
	{
		return Super::GetWidgetLocation();
	}
	return CachedWidgetLocation;
}

bool UAnvilEditorMode::AllowWidgetMove()
{
	return true;
}

bool UAnvilEditorMode::GetPivotForOrbit(FVector& OutPivot) const
{
	if (bHasValidWidgetPivot && FAnvilEditorState::Get().SelectMode != EAnvilSelectMode::Object)
	{
		OutPivot = CachedWidgetLocation;
		return true;
	}
	return false;
}

bool UAnvilEditorMode::ComputeBoundingBoxForViewportFocus(AActor* Actor, UPrimitiveComponent* PrimitiveComponent, FBox& InOutBox) const
{
	// "F" frames the selected elements instead of the whole brush.
	FBox Box(ForceInit);
	if (Actor != ActiveActor.Get() || FAnvilEditorState::Get().SelectMode == EAnvilSelectMode::Object || !GetSelectionWorldBounds(Box))
	{
		return false;
	}
	// A single vertex has a zero-size box; give the camera something to frame.
	InOutBox += Box.ExpandBy(FMath::Max(32.0, Box.GetExtent().GetMax() * 0.25));
	return true;
}

bool UAnvilEditorMode::GetSelectionWorldBounds(FBox& OutBox) const
{
	AAnvilMeshActor* Active = ActiveActor.Get();
	if (!Active || !Active->GetAnvilMesh())
	{
		return false;
	}
	const EAnvilSelectMode Mode = FAnvilEditorState::Get().SelectMode;
	if (Mode == EAnvilSelectMode::Object)
	{
		OutBox = Active->GetComponentsBoundingBox(true);
		return OutBox.IsValid != 0;
	}

	const FDynamicMesh3& Mesh = *Active->GetAnvilMesh();
	const FGroupTopology& Topo = Active->GetGroupTopology();
	const FTransform Xform = Active->GetActorTransform();

	FBox Box(ForceInit);
	auto AddVertex = [&](int32 Vid)
	{
		if (Mesh.IsVertex(Vid))
		{
			Box += Xform.TransformPosition(FVector(Mesh.GetVertex(Vid)));
		}
	};

	if (Mode == EAnvilSelectMode::Face)
	{
		for (int32 Gid : SelectedGroups)
		{
			if (const FGroupTopology::FGroup* Group = Topo.FindGroupByID(Gid))
			{
				for (int32 Tid : Group->Triangles)
				{
					const FIndex3i Tri = Mesh.GetTriangle(Tid);
					AddVertex(Tri.A);
					AddVertex(Tri.B);
					AddVertex(Tri.C);
				}
			}
		}
	}
	else if (Mode == EAnvilSelectMode::Edge)
	{
		for (int32 Eid : SelectedEdges)
		{
			if (Topo.Edges.IsValidIndex(Eid))
			{
				for (int32 Vid : Topo.Edges[Eid].Span.Vertices)
				{
					AddVertex(Vid);
				}
			}
		}
	}
	else
	{
		for (int32 Cid : SelectedCorners)
		{
			if (Topo.Corners.IsValidIndex(Cid))
			{
				AddVertex(Topo.Corners[Cid].VertexID);
			}
		}
	}

	OutBox = Box;
	return Box.IsValid != 0;
}

bool UAnvilEditorMode::GetCustomDrawingCoordinateSystem(FMatrix& InMatrix, void* InData)
{
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	if (State.SelectMode != EAnvilSelectMode::Object && bHasValidWidgetPivot && State.bLocalGizmoSpace)
	{
		InMatrix = CachedWidgetBasis;
		return true;
	}
	return false;
}

bool UAnvilEditorMode::GetCustomInputCoordinateSystem(FMatrix& InMatrix, void* InData)
{
	return GetCustomDrawingCoordinateSystem(InMatrix, InData);
}

bool UAnvilEditorMode::AllowsViewportDragTool() const
{
	// Marquee selection only while no tool owns the left mouse button.
	return ActiveTool == nullptr;
}

void UAnvilEditorMode::UpdateWidgetPivotAndBasis()
{
	// While dragging, the pivot follows the drag and must not be recomputed from a mesh that is mid-edit.
	if (bIsDraggingSubElements)
	{
		return;
	}

	bHasValidWidgetPivot = false;
	CachedWidgetBasis = FMatrix::Identity;

	AAnvilMeshActor* Actor = ActiveActor.Get();
	if (!Actor || !Actor->GetAnvilMesh())
	{
		return;
	}

	const FDynamicMesh3& Mesh = *Actor->GetAnvilMesh();
	const FGroupTopology& Topo = Actor->GetGroupTopology();
	const FTransform ActorXform = Actor->GetActorTransform();
	const EAnvilSelectMode Mode = FAnvilEditorState::Get().SelectMode;

	FVector Sum = FVector::ZeroVector;
	int32 Count = 0;

	if (Mode == EAnvilSelectMode::Face && SelectedGroups.Num() > 0)
	{
		TArray<int32> Tris;
		FAnvilMeshOps::CollectTrianglesForGroups(Mesh, SelectedGroups.Array(), Tris);
		if (Tris.Num() > 0)
		{
			const FVector3d LocalC = FAnvilMeshOps::ComputeGroupCentroid(Mesh, Tris);
			const FVector3d AvgNormal = FAnvilMeshOps::ComputeGroupAverageNormal(Mesh, Tris);
			CachedWidgetLocation = ActorXform.TransformPosition(FVector(LocalC));
			bHasValidWidgetPivot = true;

			FVector3d U, V;
			FAnvilMeshOps::GetOrthonormalBasisForNormal(AvgNormal, U, V);
			const FVector WorldN = ActorXform.TransformVectorNoScale(FVector(AvgNormal)).GetSafeNormal();
			const FVector WorldU = ActorXform.TransformVectorNoScale(FVector(U)).GetSafeNormal();
			const FVector WorldV = FVector::CrossProduct(WorldN, WorldU).GetSafeNormal();
			if (!WorldN.IsNearlyZero() && !WorldU.IsNearlyZero() && !WorldV.IsNearlyZero())
			{
				CachedWidgetBasis = FMatrix(WorldU, WorldV, WorldN, FVector::ZeroVector);
			}
			return;
		}
	}
	else if (Mode == EAnvilSelectMode::Edge)
	{
		for (int32 Eid : SelectedEdges)
		{
			if (Topo.Edges.IsValidIndex(Eid))
			{
				Sum += ActorXform.TransformPosition(FVector(Topo.GetEdgeMidpoint(Eid)));
				++Count;
			}
		}
	}
	else if (Mode == EAnvilSelectMode::Vertex)
	{
		for (int32 Cid : SelectedCorners)
		{
			if (Topo.Corners.IsValidIndex(Cid))
			{
				const int32 Vid = Topo.Corners[Cid].VertexID;
				if (Mesh.IsVertex(Vid))
				{
					Sum += ActorXform.TransformPosition(FVector(Mesh.GetVertex(Vid)));
					++Count;
				}
			}
		}
	}

	if (Count > 0)
	{
		CachedWidgetLocation = Sum / static_cast<double>(Count);
		CachedWidgetBasis = ActorXform.ToMatrixNoScale();
		CachedWidgetBasis.SetOrigin(FVector::ZeroVector);
		bHasValidWidgetPivot = true;
	}
}

// =========================================================================
// Gizmo drag
// =========================================================================

bool UAnvilEditorMode::StartTracking(FEditorViewportClient* InViewportClient, FViewport* InViewport)
{
	if (ActiveTool)
	{
		return false;
	}

	// Take over the gizmo only when one of its axes is grabbed in Vertex / Edge / Face mode.
	if (FAnvilEditorState::Get().SelectMode != EAnvilSelectMode::Object &&
		ActiveActor.IsValid() &&
		bHasValidWidgetPivot &&
		HasElementSelection() &&
		InViewportClient &&
		InViewportClient->GetCurrentWidgetAxis() != EAxisList::None &&
		!(InViewport && InViewport->KeyState(EKeys::RightMouseButton) && !InViewport->KeyState(EKeys::LeftMouseButton)))
	{
		BeginSubElementDrag(InViewportClient->IsShiftPressed());
		return bIsDraggingSubElements;
	}

	return Super::StartTracking(InViewportClient, InViewport);
}

void UAnvilEditorMode::ResetDragDeformer()
{
	ActiveDeformer.Reset();
	DragFinTipVerts.Reset();
	bDragFinOnly = false;
	bPendingShiftExtrude = false;
	bDidShiftExtrudeThisDrag = false;
}

void UAnvilEditorMode::BeginSubElementDrag(bool bShiftExtrude)
{
	AAnvilMeshActor* Actor = ActiveActor.Get();
	if (!Actor || !Actor->GetAnvilMesh())
	{
		return;
	}

	const EAnvilSelectMode Mode = FAnvilEditorState::Get().SelectMode;

	DragPreSnapshot = Actor->CaptureSnapshot();
	DragActorTransform = Actor->GetActorTransform();
	DragAccumulatedWorldDelta = FVector::ZeroVector;
	DragAccumulatedRot = FRotator::ZeroRotator;
	DragAccumulatedScale = FVector::OneVector;
	DragStartPivotLocal = DragActorTransform.InverseTransformPosition(CachedWidgetLocation);
	bDragSurfaceSnapped = false;

	// The scale handles act along the gizmo's own axes: the selection's frame with the local gizmo on,
	// otherwise the brush axes.
	DragScaleBasisLocal = FQuat::Identity;
	if (FAnvilEditorState::Get().bLocalGizmoSpace)
	{
		DragScaleBasisLocal = DragActorTransform.GetRotation().Inverse() * CachedWidgetBasis.ToQuat();
		DragScaleBasisLocal.Normalize();
	}

	bIsDraggingSubElements = true;
	bPendingShiftExtrude = bShiftExtrude && (Mode == EAnvilSelectMode::Face || Mode == EAnvilSelectMode::Edge);
	bDidShiftExtrudeThisDrag = false;

	// The deformer works on a private copy of the mesh so every mouse delta re-solves from the same base.
	DragBaseMeshCopy.Copy(*Actor->GetAnvilMesh(), true, true, true, true);
	DragTopologyCopy = FAnvilGroupTopology(&DragBaseMeshCopy);
	FAnvilMeshOps::CaptureUVFrames(DragBaseMeshCopy, nullptr, DragUVFrames);
	ActiveDeformer = MakeUnique<FGroupTopologyDeformer>();
	ActiveDeformer->Initialize(&DragBaseMeshCopy, &DragTopologyCopy);

	if (Mode == EAnvilSelectMode::Face)
	{
		ActiveDeformer->SetActiveHandleFaces(SelectedGroups.Array());
	}
	else if (Mode == EAnvilSelectMode::Edge)
	{
		ActiveDeformer->SetActiveHandleEdges(SelectedEdges.Array());
	}
	else if (Mode == EAnvilSelectMode::Vertex)
	{
		ActiveDeformer->SetActiveHandleCorners(SelectedCorners.Array());
	}
}

bool UAnvilEditorMode::StartShiftExtrude(const FVector& WorldDragDir)
{
	AAnvilMeshActor* Actor = ActiveActor.Get();
	if (!Actor)
	{
		return false;
	}
	const FAnvilEditorState& State = FAnvilEditorState::Get();

	if (State.SelectMode == EAnvilSelectMode::Face && SelectedGroups.Num() > 0)
	{
		// Zero-length extrude: the new cap sits on the old face and the drag below pulls it out.
		TArray<int32> NewTopGroups, NewSideGroups;
		bool bOk = false;
		Actor->EditAnvilMesh([&](FDynamicMesh3& Mesh)
		{
			bOk = FAnvilMeshOps::ExtrudeFaces(Mesh, SelectedGroups.Array(), FVector3d::Zero(), State.GetUnitsPerUVTile(), NewTopGroups, NewSideGroups);
		}, true, false);
		if (!bOk || NewTopGroups.Num() == 0)
		{
			Actor->ApplySnapshot(DragPreSnapshot, false);
			return false;
		}

		SelectedGroups = TSet<int32>(NewTopGroups);
		LastSelectedGroup = NewTopGroups[0];

		DragBaseMeshCopy.Copy(*Actor->GetAnvilMesh(), true, true, true, true);
		DragTopologyCopy = FAnvilGroupTopology(&DragBaseMeshCopy);
		FAnvilMeshOps::CaptureUVFrames(DragBaseMeshCopy, nullptr, DragUVFrames);
		ActiveDeformer = MakeUnique<FGroupTopologyDeformer>();
		ActiveDeformer->Initialize(&DragBaseMeshCopy, &DragTopologyCopy);
		ActiveDeformer->SetActiveHandleFaces(SelectedGroups.Array());
		return true;
	}

	if (State.SelectMode == EAnvilSelectMode::Edge && SelectedEdges.Num() > 0)
	{
		// Remember where the selected edges are, extrude them by a 1-unit probe along the drag, then find the
		// freshly created outer edges by position. They become the new drag handle, so the strip follows the
		// mouse (it used to stay 1 unit wide and stop responding).
		FVector3d Probe(DragActorTransform.InverseTransformVector(WorldDragDir.GetSafeNormal()));
		if (!Probe.Normalize())
		{
			return false;
		}

		TArray<TPair<FVector3d, FVector3d>> OldEndpoints;
		for (int32 Eid : SelectedEdges)
		{
			if (DragTopologyCopy.Edges.IsValidIndex(Eid))
			{
				const TArray<int32>& Verts = DragTopologyCopy.Edges[Eid].Span.Vertices;
				if (Verts.Num() >= 2)
				{
					OldEndpoints.Emplace(DragBaseMeshCopy.GetVertex(Verts[0]), DragBaseMeshCopy.GetVertex(Verts.Last()));
				}
			}
		}

		bool bOk = false;
		TArray<int32> FinTips;
		Actor->EditAnvilMesh([&](FDynamicMesh3& Mesh)
		{
			const FAnvilGroupTopology Topo(&Mesh);
			bOk = FAnvilMeshOps::ExtrudeEdges(Mesh, Topo, SelectedEdges.Array(), Probe, State.GetUnitsPerUVTile(), &FinTips);
		}, true, false);
		if (!bOk)
		{
			Actor->ApplySnapshot(DragPreSnapshot, false);
			return false;
		}

		DragBaseMeshCopy.Copy(*Actor->GetAnvilMesh(), true, true, true, true);
		DragTopologyCopy = FAnvilGroupTopology(&DragBaseMeshCopy);
		FAnvilMeshOps::CaptureUVFrames(DragBaseMeshCopy, nullptr, DragUVFrames);

		const double Tol = 1e-3;
		TSet<int32> NewEdges;
		TSet<int32> ProbeVerts;
		for (int32 Eid = 0; Eid < DragTopologyCopy.Edges.Num(); ++Eid)
		{
			const TArray<int32>& Verts = DragTopologyCopy.Edges[Eid].Span.Vertices;
			if (Verts.Num() < 2)
			{
				continue;
			}
			const FVector3d A = DragBaseMeshCopy.GetVertex(Verts[0]);
			const FVector3d B = DragBaseMeshCopy.GetVertex(Verts.Last());
			for (const TPair<FVector3d, FVector3d>& Old : OldEndpoints)
			{
				const FVector3d P = Old.Key + Probe;
				const FVector3d Q = Old.Value + Probe;
				if ((DistanceSquared(A, P) < Tol && DistanceSquared(B, Q) < Tol) || (DistanceSquared(A, Q) < Tol && DistanceSquared(B, P) < Tol))
				{
					NewEdges.Add(Eid);
					ProbeVerts.Append(Verts);
					break;
				}
			}
		}

		if (NewEdges.Num() == 0 && FinTips.Num() == 0)
		{
			Actor->ApplySnapshot(DragPreSnapshot, false);
			DragBaseMeshCopy.Copy(*Actor->GetAnvilMesh(), true, true, true, true);
			DragTopologyCopy = FAnvilGroupTopology(&DragBaseMeshCopy);
			return false;
		}

		// Collapse the probe so the drag distance is exact; ids and connectivity are untouched.
		for (int32 Vid : ProbeVerts)
		{
			DragBaseMeshCopy.SetVertex(Vid, DragBaseMeshCopy.GetVertex(Vid) - Probe);
		}
		// Fins of closed edges: their tips follow the drag directly.
		for (int32 Vid : FinTips)
		{
			if (DragBaseMeshCopy.IsVertex(Vid))
			{
				DragBaseMeshCopy.SetVertex(Vid, DragBaseMeshCopy.GetVertex(Vid) - Probe);
			}
		}
		DragFinTipVerts = MoveTemp(FinTips);
		bDragFinOnly = NewEdges.Num() == 0;

		SelectedEdges = MoveTemp(NewEdges);
		ActiveDeformer = MakeUnique<FGroupTopologyDeformer>();
		ActiveDeformer->Initialize(&DragBaseMeshCopy, &DragTopologyCopy);
		if (!bDragFinOnly)
		{
			ActiveDeformer->SetActiveHandleEdges(SelectedEdges.Array());
		}
		return true;
	}

	return false;
}

bool UAnvilEditorMode::InputDelta(FEditorViewportClient* InViewportClient, FViewport* InViewport, FVector& InDrag, FRotator& InRot, FVector& InScale)
{
	// Only the left button moves things with the gizmo. A right-button drag that started on a handle must not
	// rotate or move the selection (the engine maps it to a rotation).
	if (InViewport && InViewport->KeyState(EKeys::RightMouseButton) && !InViewport->KeyState(EKeys::LeftMouseButton) &&
		InViewportClient && InViewportClient->GetCurrentWidgetAxis() != EAxisList::None)
	{
		return true;
	}

	if (!bIsDraggingSubElements || !ActiveActor.IsValid())
	{
		return Super::InputDelta(InViewportClient, InViewport, InDrag, InRot, InScale);
	}

	if (InDrag.IsNearlyZero() && InRot.IsNearlyZero() && InScale.IsNearlyZero())
	{
		return true;
	}

	// Shift+drag extrude fires on the first real translation so a plain Shift+click does nothing.
	if (bPendingShiftExtrude && !InDrag.IsNearlyZero())
	{
		bPendingShiftExtrude = false;
		if (StartShiftExtrude(InDrag))
		{
			bDidShiftExtrudeThisDrag = true;
		}
		else
		{
			// Could not extrude (e.g. interior edges): fall back to a plain move of the original selection.
			DragBaseMeshCopy.Copy(*ActiveActor->GetAnvilMesh(), true, true, true, true);
			DragTopologyCopy = FAnvilGroupTopology(&DragBaseMeshCopy);
			ActiveDeformer = MakeUnique<FGroupTopologyDeformer>();
			ActiveDeformer->Initialize(&DragBaseMeshCopy, &DragTopologyCopy);
			if (FAnvilEditorState::Get().SelectMode == EAnvilSelectMode::Face)
			{
				ActiveDeformer->SetActiveHandleFaces(SelectedGroups.Array());
			}
			else
			{
				ActiveDeformer->SetActiveHandleEdges(SelectedEdges.Array());
			}
		}
	}

	// Ctrl while moving: land the selection on the surface under the cursor instead of following the grid.
	bDragSurfaceSnapped = false;
	if (InViewportClient && InViewport && InViewportClient->IsCtrlPressed() &&
		InViewportClient->GetWidgetMode() == UE::Widget::WM_Translate &&
		TrySurfaceSnap(InViewportClient, InViewport))
	{
		UpdateSubElementDrag(FVector::ZeroVector, FRotator::ZeroRotator, FVector::ZeroVector);
		return true;
	}

	UpdateSubElementDrag(InDrag, InRot, InScale);
	return true;
}

bool UAnvilEditorMode::TrySurfaceSnap(FEditorViewportClient* ViewportClient, FViewport* Viewport)
{
	AAnvilMeshActor* Actor = ActiveActor.Get();
	if (!Actor || !ActiveDeformer)
	{
		return false;
	}
	const FAnvilViewRay Ray(ViewportClient, Viewport->GetMouseX(), Viewport->GetMouseY());
	if (!Ray.IsValid())
	{
		return false;
	}

	double BestDist = TNumericLimits<double>::Max();
	FVector HitPoint = FVector::ZeroVector;
	FVector HitNormal = FVector::UpVector;

	// 1. The brush being edited, as it was when the drag began and without anything the drag moves:
	//    otherwise the selection would snap onto itself.
	{
		const TSet<int>& Moving = ActiveDeformer->GetModifiedVertices();
		const FVector LocalOrigin = DragActorTransform.InverseTransformPosition(Ray.Origin);
		const FVector LocalDir = DragActorTransform.InverseTransformVector(Ray.Direction);
		for (int32 Tid : DragBaseMeshCopy.TriangleIndicesItr())
		{
			const FIndex3i Tri = DragBaseMeshCopy.GetTriangle(Tid);
			if (Moving.Contains(Tri.A) || Moving.Contains(Tri.B) || Moving.Contains(Tri.C) ||
				DragFinTipVerts.Contains(Tri.A) || DragFinTipVerts.Contains(Tri.B) || DragFinTipVerts.Contains(Tri.C))
			{
				continue;
			}
			const FVector A(DragBaseMeshCopy.GetVertex(Tri.A));
			const FVector E1 = FVector(DragBaseMeshCopy.GetVertex(Tri.B)) - A;
			const FVector E2 = FVector(DragBaseMeshCopy.GetVertex(Tri.C)) - A;
			const FVector P = FVector::CrossProduct(LocalDir, E2);
			const double Det = FVector::DotProduct(E1, P);
			if (FMath::Abs(Det) < 1e-12)
			{
				continue;
			}
			const double InvDet = 1.0 / Det;
			const FVector T = LocalOrigin - A;
			const double U = FVector::DotProduct(T, P) * InvDet;
			if (U < 0.0 || U > 1.0)
			{
				continue;
			}
			const FVector Q = FVector::CrossProduct(T, E1);
			const double V = FVector::DotProduct(LocalDir, Q) * InvDet;
			if (V < 0.0 || U + V > 1.0)
			{
				continue;
			}
			const double LocalT = FVector::DotProduct(E2, Q) * InvDet;
			if (LocalT <= 0.0)
			{
				continue;
			}
			const FVector WorldHit = DragActorTransform.TransformPosition(LocalOrigin + LocalDir * LocalT);
			const double Dist = FVector::Distance(Ray.Origin, WorldHit);
			if (Dist < BestDist)
			{
				BestDist = Dist;
				HitPoint = WorldHit;
				HitNormal = DragActorTransform.TransformVectorNoScale(FVector::CrossProduct(E1, E2)).GetSafeNormal();
			}
		}
	}

	// 2. Everything else in the level.
	if (UWorld* World = Actor->GetWorld())
	{
		FCollisionQueryParams Params(SCENE_QUERY_STAT(AnvilSurfaceSnap), true);
		Params.AddIgnoredActor(Actor);
		FHitResult Hit;
		if (World->LineTraceSingleByChannel(Hit, Ray.Origin, Ray.Origin + Ray.Direction * 100000.0, ECC_Visibility, Params) && Hit.Distance < BestDist)
		{
			BestDist = Hit.Distance;
			HitPoint = Hit.ImpactPoint;
			HitNormal = Hit.ImpactNormal;
		}
	}

	if (BestDist == TNumericLimits<double>::Max() || HitNormal.IsNearlyZero())
	{
		return false;
	}

	const FVector Pivot = DragActorTransform.TransformPosition(DragStartPivotLocal);
	const FVector ToHit = HitPoint - Pivot;
	const FMatrix Basis = ViewportClient->GetWidgetCoordSystem();
	const FVector AxisDirs[3] = { Basis.GetUnitAxis(EAxis::X), Basis.GetUnitAxis(EAxis::Y), Basis.GetUnitAxis(EAxis::Z) };
	const EAxisList::Type Axis = ViewportClient->GetCurrentWidgetAxis();
	const bool bUsed[3] = { (Axis & EAxisList::X) != 0, (Axis & EAxisList::Y) != 0, (Axis & EAxisList::Z) != 0 };
	const int32 NumAxes = int32(bUsed[0]) + int32(bUsed[1]) + int32(bUsed[2]);

	FVector Delta = ToHit;
	if (NumAxes == 1)
	{
		// Slide along the handle until the pivot lies in the plane of the surface. A handle that runs along
		// the surface never reaches that plane, so line up with the hit point instead.
		const FVector Dir = bUsed[0] ? AxisDirs[0] : (bUsed[1] ? AxisDirs[1] : AxisDirs[2]);
		const double Facing = FVector::DotProduct(Dir, HitNormal);
		const double Along = FMath::Abs(Facing) > 0.2
			? FVector::DotProduct(ToHit, HitNormal) / Facing
			: FVector::DotProduct(ToHit, Dir);
		Delta = Dir * Along;
	}
	else if (NumAxes == 2)
	{
		// Plane handle: go to the hit point but stay in the handle's plane.
		const FVector Locked = !bUsed[0] ? AxisDirs[0] : (!bUsed[1] ? AxisDirs[1] : AxisDirs[2]);
		Delta = ToHit - Locked * FVector::DotProduct(ToHit, Locked);
	}

	DragAccumulatedWorldDelta = Delta;
	DragSnapPoint = HitPoint;
	DragSnapNormal = HitNormal;
	bDragSurfaceSnapped = true;
	return true;
}

void UAnvilEditorMode::UpdateSubElementDrag(const FVector& WorldDelta, const FRotator& WorldRot, const FVector& LocalScale)
{
	AAnvilMeshActor* Actor = ActiveActor.Get();
	if (!Actor || !ActiveDeformer)
	{
		return;
	}

	DragAccumulatedWorldDelta += WorldDelta;
	DragAccumulatedRot += WorldRot;
	// Scale stops at zero: dragging a handle all the way in flattens the selection along that axis instead of
	// turning it inside out.
	DragAccumulatedScale = (DragAccumulatedScale + LocalScale).ComponentMax(FVector::ZeroVector);

	const FAnvilEditorState& State = FAnvilEditorState::Get();
	const FVector LocalDelta = DragActorTransform.InverseTransformVector(DragAccumulatedWorldDelta);
	const FQuat LocalQuat = DragActorTransform.InverseTransformRotation(DragAccumulatedRot.Quaternion());
	const FVector Scale = DragAccumulatedScale;

	const bool bPureTranslation = DragAccumulatedRot.IsNearlyZero() && DragAccumulatedScale.Equals(FVector::OneVector, 1e-4);
	const bool bAbsSnap = State.bAbsoluteWorldGridSnap && bPureTranslation && !bDragSurfaceSnapped &&
		GetDefault<ULevelEditorViewportSettings>()->GridEnabled && !DragAccumulatedWorldDelta.IsNearlyZero();
	const double GridStep = State.GetEffectiveGridSize();

	Actor->EditAnvilMesh([&](FDynamicMesh3& Mesh)
	{
		Mesh.Copy(DragBaseMeshCopy, true, true, true, true);

		auto MoveVertex = [&](int32 Vid) -> FVector3d
		{
			const FVector BasePos(DragBaseMeshCopy.GetVertex(Vid));
			FVector Rel = BasePos - DragStartPivotLocal;
			Rel = DragScaleBasisLocal.RotateVector(DragScaleBasisLocal.UnrotateVector(Rel) * Scale);
			Rel = LocalQuat.RotateVector(Rel);
			FVector NewLocal = DragStartPivotLocal + Rel + LocalDelta;

			if (bAbsSnap && GridStep > KINDA_SMALL_NUMBER)
			{
				// Snap only the world axes that actually moved, so off-grid vertices keep their other coordinates.
				FVector NewWorld = DragActorTransform.TransformPosition(NewLocal);
				if (!FMath::IsNearlyZero(DragAccumulatedWorldDelta.X)) NewWorld.X = FMath::GridSnap(NewWorld.X, GridStep);
				if (!FMath::IsNearlyZero(DragAccumulatedWorldDelta.Y)) NewWorld.Y = FMath::GridSnap(NewWorld.Y, GridStep);
				if (!FMath::IsNearlyZero(DragAccumulatedWorldDelta.Z)) NewWorld.Z = FMath::GridSnap(NewWorld.Z, GridStep);
				NewLocal = DragActorTransform.InverseTransformPosition(NewWorld);
			}

			return FVector3d(NewLocal);
		};

		if (!bDragFinOnly)
		{
			ActiveDeformer->UpdateSolution(&Mesh, [&](FDynamicMesh3*, int32 Vid) { return MoveVertex(Vid); });
		}
		if (DragFinTipVerts.Num() > 0)
		{
			TSet<int32> FinTris;
			for (int32 Vid : DragFinTipVerts)
			{
				if (Mesh.IsVertex(Vid))
				{
					Mesh.SetVertex(Vid, MoveVertex(Vid));
					Mesh.EnumerateVertexTriangles(Vid, [&](int32 Tid) { FinTris.Add(Tid); });
				}
			}
			TArray<int32> FinTriArray = FinTris.Array();
			FAnvilMeshOps::ApplyBoxPlanarUVs(Mesh, &FinTriArray, State.GetUnitsPerUVTile(), DragActorTransform, false);
		}

		// Texture lock. A face the drag moves as a whole carries its texture along when the matching lock is on;
		// with the lock off the texture stays where it was in the brush and the face slides over it. A face the
		// drag bends (some of its corners move, some stay) keeps its texture in place - like Hammer - instead of
		// stretching it, as long as "Texture Lock: Component Edits" is on. Brand-new faces (the side strip of a
		// Shift+drag extrude) get a fresh projection once they have a real size.
		const bool bDidMove = !DragAccumulatedWorldDelta.IsNearlyZero();
		const bool bDidTurn = !DragAccumulatedRot.IsNearlyZero();
		const bool bDidScale = !DragAccumulatedScale.Equals(FVector::OneVector, 1e-4);
		const bool bRigidKeeps = (!bDidMove || State.bTextureLockTranslation) && (!bDidTurn || State.bTextureLockTranslation) &&
			(!bDidScale || State.bTextureLockScale);

		TSet<int32> Moved;
		for (int32 Vid : ActiveDeformer->GetModifiedVertices())
		{
			Moved.Add(Vid);
		}
		Moved.Append(DragFinTipVerts);

		TMap<int32, bool> GroupAllMoved;
		for (int32 Vid : Moved)
		{
			if (!Mesh.IsVertex(Vid))
			{
				continue;
			}
			Mesh.EnumerateVertexTriangles(Vid, [&](int32 Tid)
			{
				const int32 Gid = Mesh.GetTriangleGroup(Tid);
				if (GroupAllMoved.Contains(Gid))
				{
					return;
				}
				bool bAll = true;
				for (int32 T : DragTopologyCopy.GetGroupFaces(Gid))
				{
					const FIndex3i Tri = Mesh.GetTriangle(T);
					if (!Moved.Contains(Tri.A) || !Moved.Contains(Tri.B) || !Moved.Contains(Tri.C))
					{
						bAll = false;
						break;
					}
				}
				GroupAllMoved.Add(Gid, bAll);
			});
		}

		TArray<int32> Rigid, Bent, Fresh;
		for (const TPair<int32, bool>& G : GroupAllMoved)
		{
			const FAnvilUVFrame* Frame = DragUVFrames.Find(G.Key);
			const bool bHasFrame = Frame && Frame->bValid;
			if (G.Value)
			{
				if (!bRigidKeeps)
				{
					(bHasFrame ? Rigid : Fresh).Add(G.Key);
				}
			}
			else if (bDidShiftExtrudeThisDrag && !bHasFrame)
			{
				Fresh.Add(G.Key);
			}
			else if (State.bTextureLockComponentEdits && bHasFrame)
			{
				Bent.Add(G.Key);
			}
		}

		if (Rigid.Num() > 0)
		{
			FAnvilMeshOps::ApplyUVFrames(Mesh, DragUVFrames, Rigid, nullptr);
		}
		if (Bent.Num() > 0)
		{
			TSet<int32> Fixed;
			for (int32 Vid : Mesh.VertexIndicesItr())
			{
				if (!Moved.Contains(Vid))
				{
					Fixed.Add(Vid);
				}
			}
			FAnvilMeshOps::ApplyUVFrames(Mesh, DragUVFrames, Bent, &Fixed);
		}
		if (Fresh.Num() > 0)
		{
			TArray<int32> FreshTris;
			FAnvilMeshOps::CollectTrianglesForGroups(Mesh, Fresh, FreshTris);
			FAnvilMeshOps::ApplyBoxPlanarUVs(Mesh, &FreshTris, State.GetUnitsPerUVTile(), DragActorTransform, !State.bTextureLockTranslation);
		}
	}, true, false);

	CachedWidgetLocation = DragActorTransform.TransformPosition(DragStartPivotLocal) + DragAccumulatedWorldDelta;
}

bool UAnvilEditorMode::EndTracking(FEditorViewportClient* InViewportClient, FViewport* InViewport)
{
	if (bIsDraggingSubElements)
	{
		FinishSubElementDrag();
		return true;
	}
	return Super::EndTracking(InViewportClient, InViewport);
}

void UAnvilEditorMode::FinishSubElementDrag()
{
	bIsDraggingSubElements = false;
	bDragSurfaceSnapped = false;

	if (AAnvilMeshActor* Actor = ActiveActor.Get())
	{
		const bool bChanged = !DragAccumulatedWorldDelta.IsNearlyZero() ||
			!DragAccumulatedRot.IsNearlyZero() ||
			!DragAccumulatedScale.Equals(FVector::OneVector, 1e-4) ||
			bDidShiftExtrudeThisDrag;

		if (bChanged)
		{
			// Collision is rebuilt once on release, not on every mouse delta.
			Actor->CommitMeshEdit(true, true);

			const FScopedTransaction Tx(bDidShiftExtrudeThisDrag
				? NSLOCTEXT("Anvil", "TxShiftExtrude", "Anvil Shift+Drag Extrude")
				: NSLOCTEXT("Anvil", "TxTransformElements", "Anvil Transform Elements"));
			RecordMeshChange(Actor, MoveTemp(DragPreSnapshot));
		}
	}

	ResetDragDeformer();
	ValidateSelection();
	UpdateWidgetPivotAndBasis();
	NotifyUVWindowRefresh();
}
