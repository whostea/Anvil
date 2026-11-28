// Element selection: picking, hover, click / marquee selection, select-mode conversion, loop / ring / grow.

#include "AnvilEditorMode.h"
#include "AnvilMeshOps.h"
#include "AnvilSettings.h"
#include "AnvilViewportUtils.h"

#include "EditorViewportClient.h"
#include "Engine/World.h"

using namespace UE::Geometry;

namespace AnvilSelectionLocal
{
	constexpr double PickRadiusPixels = 14.0;
	constexpr double DoubleClickSeconds = 0.35;

	void GroupBoundaryEdges(const FGroupTopology& Topo, int32 GroupID, TArray<int32>& OutEdges)
	{
		OutEdges.Reset();
		if (const FGroupTopology::FGroup* Group = Topo.FindGroupByID(GroupID))
		{
			for (const FGroupTopology::FGroupBoundary& Boundary : Group->Boundaries)
			{
				OutEdges.Append(Boundary.GroupEdges);
			}
		}
	}

	void AddEdgeCorners(const FGroupTopology& Topo, int32 EdgeID, TSet<int32>& OutCorners)
	{
		if (Topo.Edges.IsValidIndex(EdgeID))
		{
			const FIndex2i Corners = Topo.Edges[EdgeID].EndpointCorners;
			if (Corners.A != IndexConstants::InvalidID) OutCorners.Add(Corners.A);
			if (Corners.B != IndexConstants::InvalidID) OutCorners.Add(Corners.B);
		}
	}

	bool EdgeHasBothCorners(const FGroupTopology& Topo, int32 EdgeID, const TSet<int32>& Corners)
	{
		if (!Topo.Edges.IsValidIndex(EdgeID))
		{
			return false;
		}
		const FIndex2i C = Topo.Edges[EdgeID].EndpointCorners;
		return C.A != IndexConstants::InvalidID && C.B != IndexConstants::InvalidID && Corners.Contains(C.A) && Corners.Contains(C.B);
	}
}

// =========================================================================
// Selection state
// =========================================================================

TSet<int32>* UAnvilEditorMode::GetCurrentSelectionSet()
{
	switch (FAnvilEditorState::Get().SelectMode)
	{
	case EAnvilSelectMode::Face:   return &SelectedGroups;
	case EAnvilSelectMode::Edge:   return &SelectedEdges;
	case EAnvilSelectMode::Vertex: return &SelectedCorners;
	default:                       return nullptr;
	}
}

int32 UAnvilEditorMode::GetElementSelectionCount() const
{
	switch (FAnvilEditorState::Get().SelectMode)
	{
	case EAnvilSelectMode::Face:   return SelectedGroups.Num();
	case EAnvilSelectMode::Edge:   return SelectedEdges.Num();
	case EAnvilSelectMode::Vertex: return SelectedCorners.Num();
	default:                       return 0;
	}
}

void UAnvilEditorMode::OnSelectionChanged()
{
	if (!SelectedGroups.Contains(LastSelectedGroup))
	{
		LastSelectedGroup = SelectedGroups.Num() > 0 ? *SelectedGroups.CreateConstIterator() : INDEX_NONE;
	}
	UpdateWidgetPivotAndBasis();
	NotifyUVWindowRefresh();
	RedrawViewports();
}

void UAnvilEditorMode::SetFaceSelection(const TArray<int32>& GroupIDs)
{
	SelectedGroups = TSet<int32>(GroupIDs);
	SelectedEdges.Reset();
	SelectedCorners.Reset();
	LastSelectedGroup = GroupIDs.Num() > 0 ? GroupIDs[0] : INDEX_NONE;
	OnSelectionChanged();
}

void UAnvilEditorMode::SetEdgeSelection(const TArray<int32>& GroupEdgeIDs)
{
	SelectedEdges = TSet<int32>(GroupEdgeIDs);
	SelectedGroups.Reset();
	SelectedCorners.Reset();
	LastSelectedGroup = INDEX_NONE;
	OnSelectionChanged();
}

void UAnvilEditorMode::ClearElementSelection()
{
	SelectedGroups.Reset();
	SelectedEdges.Reset();
	SelectedCorners.Reset();
	LastSelectedGroup = INDEX_NONE;
	ClearHover();
	OnSelectionChanged();
}

FAnvilSelectionKeys UAnvilEditorMode::CaptureSelectionKeys() const
{
	FAnvilSelectionKeys Keys;
	AAnvilMeshActor* Actor = ActiveActor.Get();
	const FDynamicMesh3* Mesh = Actor ? Actor->GetAnvilMesh() : nullptr;
	if (!Mesh)
	{
		return Keys;
	}
	const FGroupTopology& Topo = Actor->GetGroupTopology();
	for (int32 Eid : SelectedEdges)
	{
		if (Topo.Edges.IsValidIndex(Eid) && Topo.Edges[Eid].Span.Vertices.Num() >= 2)
		{
			const TArray<int32>& V = Topo.Edges[Eid].Span.Vertices;
			Keys.Edges.Emplace(Mesh->GetVertex(V[0]), Mesh->GetVertex(V.Last()));
		}
	}
	for (int32 Cid : SelectedCorners)
	{
		if (Topo.Corners.IsValidIndex(Cid))
		{
			Keys.Corners.Add(Mesh->GetVertex(Topo.GetCornerVertexID(Cid)));
		}
	}
	return Keys;
}

TArray<int32> UAnvilEditorMode::FindEdgesByEndpoints(const TArray<TPair<FVector3d, FVector3d>>& Endpoints) const
{
	TArray<int32> Out;
	AAnvilMeshActor* Actor = ActiveActor.Get();
	const FDynamicMesh3* Mesh = Actor ? Actor->GetAnvilMesh() : nullptr;
	if (!Mesh || Endpoints.Num() == 0)
	{
		return Out;
	}
	const double TolSq = 1e-4;
	const FGroupTopology& Topo = Actor->GetGroupTopology();
	for (int32 Eid = 0; Eid < Topo.Edges.Num(); ++Eid)
	{
		const TArray<int32>& V = Topo.Edges[Eid].Span.Vertices;
		if (V.Num() < 2)
		{
			continue;
		}
		const FVector3d A = Mesh->GetVertex(V[0]);
		const FVector3d B = Mesh->GetVertex(V.Last());
		for (const TPair<FVector3d, FVector3d>& E : Endpoints)
		{
			if ((DistanceSquared(A, E.Key) < TolSq && DistanceSquared(B, E.Value) < TolSq) ||
				(DistanceSquared(A, E.Value) < TolSq && DistanceSquared(B, E.Key) < TolSq))
			{
				Out.Add(Eid);
				break;
			}
		}
	}
	return Out;
}

void UAnvilEditorMode::RestoreSelectionFromKeys(const FAnvilSelectionKeys& Keys)
{
	AAnvilMeshActor* Actor = ActiveActor.Get();
	const FDynamicMesh3* Mesh = Actor ? Actor->GetAnvilMesh() : nullptr;
	if (!Mesh)
	{
		return;
	}
	SelectedEdges = TSet<int32>(FindEdgesByEndpoints(Keys.Edges));

	SelectedCorners.Reset();
	const FGroupTopology& Topo = Actor->GetGroupTopology();
	for (int32 Cid = 0; Cid < Topo.Corners.Num() && Keys.Corners.Num() > 0; ++Cid)
	{
		const FVector3d P = Mesh->GetVertex(Topo.GetCornerVertexID(Cid));
		for (const FVector3d& K : Keys.Corners)
		{
			if (DistanceSquared(P, K) < 1e-4)
			{
				SelectedCorners.Add(Cid);
				break;
			}
		}
	}
	ValidateSelection();
}

void UAnvilEditorMode::ValidateSelection()
{
	AAnvilMeshActor* Actor = ActiveActor.Get();
	if (!Actor || !Actor->GetAnvilMesh())
	{
		SelectedGroups.Reset();
		SelectedEdges.Reset();
		SelectedCorners.Reset();
		LastSelectedGroup = INDEX_NONE;
		ClearHover();
		return;
	}

	const FGroupTopology& Topo = Actor->GetGroupTopology();

	for (auto It = SelectedGroups.CreateIterator(); It; ++It)
	{
		if (!Topo.FindGroupByID(*It))
		{
			It.RemoveCurrent();
		}
	}
	for (auto It = SelectedEdges.CreateIterator(); It; ++It)
	{
		if (!Topo.Edges.IsValidIndex(*It))
		{
			It.RemoveCurrent();
		}
	}
	for (auto It = SelectedCorners.CreateIterator(); It; ++It)
	{
		if (!Topo.Corners.IsValidIndex(*It))
		{
			It.RemoveCurrent();
		}
	}
	if (!SelectedGroups.Contains(LastSelectedGroup))
	{
		LastSelectedGroup = SelectedGroups.Num() > 0 ? *SelectedGroups.CreateConstIterator() : INDEX_NONE;
	}

	// Hover ids are indices into the same topology and go stale with it.
	if (HoveredGroup != INDEX_NONE && !Topo.FindGroupByID(HoveredGroup)) HoveredGroup = INDEX_NONE;
	if (!Topo.Edges.IsValidIndex(HoveredEdge)) HoveredEdge = INDEX_NONE;
	if (!Topo.Corners.IsValidIndex(HoveredCorner)) HoveredCorner = INDEX_NONE;
}

void UAnvilEditorMode::SetSelectMode(EAnvilSelectMode NewMode)
{
	using namespace AnvilSelectionLocal;

	FAnvilEditorState& State = FAnvilEditorState::Get();
	CancelActiveTool();

	const EAnvilSelectMode OldMode = State.SelectMode;
	if (OldMode == NewMode)
	{
		return;
	}

	// Carry the selection over to the new element type (Blender / Hammer behaviour).
	TSet<int32> NewGroups, NewEdges, NewCorners;
	AAnvilMeshActor* Actor = ActiveActor.Get();
	if (Actor && Actor->GetAnvilMesh() && NewMode != EAnvilSelectMode::Object && OldMode != EAnvilSelectMode::Object)
	{
		const FGroupTopology& Topo = Actor->GetGroupTopology();
		TArray<int32> Scratch;

		// Step 1: express the old selection as a corner set and an edge set.
		TSet<int32> Corners = SelectedCorners;
		TSet<int32> Edges = SelectedEdges;
		if (OldMode == EAnvilSelectMode::Face)
		{
			for (int32 Gid : SelectedGroups)
			{
				GroupBoundaryEdges(Topo, Gid, Scratch);
				Edges.Append(Scratch);
			}
		}
		if (OldMode != EAnvilSelectMode::Vertex)
		{
			for (int32 Eid : Edges)
			{
				AddEdgeCorners(Topo, Eid, Corners);
			}
		}
		else
		{
			for (int32 Eid = 0; Eid < Topo.Edges.Num(); ++Eid)
			{
				if (EdgeHasBothCorners(Topo, Eid, Corners))
				{
					Edges.Add(Eid);
				}
			}
		}

		// Step 2: build the new selection from them.
		if (NewMode == EAnvilSelectMode::Vertex)
		{
			NewCorners = MoveTemp(Corners);
		}
		else if (NewMode == EAnvilSelectMode::Edge)
		{
			NewEdges = MoveTemp(Edges);
		}
		else if (NewMode == EAnvilSelectMode::Face)
		{
			// Faces fully enclosed by the selected edges...
			for (const FGroupTopology::FGroup& Group : Topo.Groups)
			{
				GroupBoundaryEdges(Topo, Group.GroupID, Scratch);
				bool bAll = Scratch.Num() > 0;
				for (int32 Eid : Scratch)
				{
					if (!Edges.Contains(Eid))
					{
						bAll = false;
						break;
					}
				}
				if (bAll)
				{
					NewGroups.Add(Group.GroupID);
				}
			}
			// ...or, when the selection encloses nothing (a single edge), the faces touching it.
			if (NewGroups.Num() == 0)
			{
				for (int32 Eid : Edges)
				{
					if (Topo.Edges.IsValidIndex(Eid))
					{
						const FIndex2i G = Topo.Edges[Eid].Groups;
						if (G.A != IndexConstants::InvalidID) NewGroups.Add(G.A);
						if (G.B != IndexConstants::InvalidID) NewGroups.Add(G.B);
					}
				}
			}
		}
	}

	// Only the set of the current mode is ever populated, so actions cannot act on a stale selection of another mode.
	SelectedGroups = MoveTemp(NewGroups);
	SelectedEdges = MoveTemp(NewEdges);
	SelectedCorners = MoveTemp(NewCorners);

	State.SelectMode = NewMode;
	ClearHover();
	ValidateSelection();
	OnSelectionChanged();
	RefreshSelectionOutline();
}

// =========================================================================
// Picking & hover
// =========================================================================

int32 UAnvilEditorMode::PickElementUnderCursor(FEditorViewportClient* ViewportClient, int32 MouseX, int32 MouseY) const
{
	AAnvilMeshActor* Actor = ActiveActor.Get();
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	if (!Actor || !Actor->GetAnvilMesh() || !ViewportClient || !ViewportClient->Viewport || State.SelectMode == EAnvilSelectMode::Object)
	{
		return INDEX_NONE;
	}

	const FAnvilViewRay Ray(ViewportClient, MouseX, MouseY);
	if (!Ray.IsValid())
	{
		return INDEX_NONE;
	}

	const FDynamicMesh3& Mesh = *Actor->GetAnvilMesh();
	const FGroupTopology& Topo = Actor->GetGroupTopology();
	const FTransform ActorXform = Actor->GetActorTransform();

	int32 HitID = INDEX_NONE;
	FVector HitPos;
	if (State.SelectMode == EAnvilSelectMode::Face)
	{
		double HitDist = 0.0;
		FVector HitNormal;
		FAnvilMeshOps::PickFace(Mesh, Topo, ActorXform, Ray.ToRay(), State.bHitBackfaces, HitID, HitDist, HitPos, HitNormal);
	}
	else if (State.SelectMode == EAnvilSelectMode::Edge)
	{
		double EdgeT = 0.5;
		FAnvilMeshOps::PickEdge(Mesh, Topo, ActorXform, Ray.View, Ray.Pixel, AnvilSelectionLocal::PickRadiusPixels, State.bHitBackfaces, HitID, EdgeT, HitPos);
	}
	else if (State.SelectMode == EAnvilSelectMode::Vertex)
	{
		FAnvilMeshOps::PickVertex(Mesh, Topo, ActorXform, Ray.View, Ray.Pixel, AnvilSelectionLocal::PickRadiusPixels, State.bHitBackfaces, HitID, HitPos);
	}
	return HitID;
}

bool UAnvilEditorMode::ClearHover()
{
	const bool bChanged = HoveredGroup != INDEX_NONE || HoveredEdge != INDEX_NONE || HoveredCorner != INDEX_NONE;
	HoveredGroup = INDEX_NONE;
	HoveredEdge = INDEX_NONE;
	HoveredCorner = INDEX_NONE;
	return bChanged;
}

bool UAnvilEditorMode::UpdateHover(FEditorViewportClient* ViewportClient, int32 MouseX, int32 MouseY)
{
	const int32 OldGroup = HoveredGroup, OldEdge = HoveredEdge, OldCorner = HoveredCorner;
	HoveredGroup = INDEX_NONE;
	HoveredEdge = INDEX_NONE;
	HoveredCorner = INDEX_NONE;

	const int32 Hit = PickElementUnderCursor(ViewportClient, MouseX, MouseY);
	switch (FAnvilEditorState::Get().SelectMode)
	{
	case EAnvilSelectMode::Face:   HoveredGroup = Hit; break;
	case EAnvilSelectMode::Edge:   HoveredEdge = Hit; break;
	case EAnvilSelectMode::Vertex: HoveredCorner = Hit; break;
	default: break;
	}
	return OldGroup != HoveredGroup || OldEdge != HoveredEdge || OldCorner != HoveredCorner;
}

// =========================================================================
// Click selection
// =========================================================================

bool UAnvilEditorMode::HandleSelectionClick(FEditorViewportClient* InViewportClient, const FViewportClick& Click)
{
	using namespace AnvilSelectionLocal;

	const FAnvilEditorState& State = FAnvilEditorState::Get();
	if (!InViewportClient || !InViewportClient->Viewport)
	{
		return false;
	}

	const FIntPoint ClickPos = Click.GetClickPos();
	const FRay WorldRay(Click.GetOrigin(), Click.GetDirection().GetSafeNormal());
	const bool bAdd = Click.IsShiftDown();
	const bool bSub = Click.IsControlDown();
	const bool bAlt = Click.IsAltDown();

	// Prefer an element of the brush being edited; only when the click misses it, look for another brush
	// under the cursor and switch to it without a trip through Object mode.
	int32 HitID = PickElementUnderCursor(InViewportClient, ClickPos.X, ClickPos.Y);
	const FAnvilFaceHit WorldHit = AnvilViewport::PickFaceInWorld(GetWorld(), WorldRay, State.bHitBackfaces);

	const bool bOtherBrushInFront = State.SelectMode == EAnvilSelectMode::Face && WorldHit.IsValid() && WorldHit.Actor != ActiveActor.Get();
	if ((HitID == INDEX_NONE || bOtherBrushInFront) && WorldHit.IsValid() && WorldHit.Actor != ActiveActor.Get())
	{
		if (bAdd || bSub)
		{
			// Element selections do not span brushes; ignore instead of silently dropping the current one.
			return true;
		}
		SetActiveActor(WorldHit.Actor, true);
		HitID = PickElementUnderCursor(InViewportClient, ClickPos.X, ClickPos.Y);
	}

	AAnvilMeshActor* Actor = ActiveActor.Get();
	TSet<int32>* Set = GetCurrentSelectionSet();
	if (!Actor || !Actor->GetAnvilMesh() || !Set)
	{
		return true;
	}

	if (HitID == INDEX_NONE)
	{
		if (!bAdd && !bSub)
		{
			ClearElementSelection();
		}
		return true;
	}

	const FDynamicMesh3& Mesh = *Actor->GetAnvilMesh();
	const FGroupTopology& Topo = Actor->GetGroupTopology();

	const double Now = FPlatformTime::Seconds();
	const bool bDoubleClick = (HitID == LastClickedElement) && ((Now - LastClickTime) < DoubleClickSeconds);
	LastClickTime = Now;
	LastClickedElement = HitID;

	auto ApplySingle = [&]()
	{
		if (bSub)
		{
			Set->Remove(HitID);
		}
		else if (bAdd)
		{
			if (Set->Contains(HitID)) Set->Remove(HitID);
			else Set->Add(HitID);
		}
		else
		{
			Set->Reset();
			Set->Add(HitID);
		}
	};

	if (State.SelectMode == EAnvilSelectMode::Face)
	{
		if (bDoubleClick)
		{
			TSet<int32> Extra;
			if (!bAlt && LastSelectedGroup != INDEX_NONE && LastSelectedGroup != HitID)
			{
				// Double-click next to the previously selected face: run the face loop through both.
				FAnvilMeshOps::FindFaceLoop(Topo, LastSelectedGroup, HitID, Extra);
			}
			if (Extra.Num() == 0)
			{
				// Otherwise flood over connected coplanar faces (Alt uses a wider angle).
				FAnvilMeshOps::SelectCoplanarFaces(Mesh, Topo, HitID, bAlt ? 15.0 : 10.0, false, Extra);
			}
			if (!bAdd)
			{
				SelectedGroups.Reset();
			}
			SelectedGroups.Append(Extra);
			SelectedGroups.Add(HitID);
		}
		else
		{
			ApplySingle();
		}
		if (SelectedGroups.Contains(HitID))
		{
			LastSelectedGroup = HitID;
		}
	}
	else if (State.SelectMode == EAnvilSelectMode::Edge)
	{
		if (bDoubleClick)
		{
			TSet<int32> Loop;
			FAnvilMeshOps::FindEdgeLoop(Topo, HitID, Loop);
			if (!bAdd)
			{
				SelectedEdges.Reset();
			}
			SelectedEdges.Append(Loop);
			SelectedEdges.Add(HitID);
		}
		else
		{
			ApplySingle();
		}
	}
	else
	{
		ApplySingle();
	}

	OnSelectionChanged();
	return true;
}

// =========================================================================
// Marquee selection
// =========================================================================

bool UAnvilEditorMode::BoxSelect(FBox& InBox, bool InSelect)
{
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	if (State.SelectMode == EAnvilSelectMode::Object || !ActiveActor.IsValid() || !ActiveActor->GetAnvilMesh())
	{
		return false;
	}

	const FDynamicMesh3& Mesh = *ActiveActor->GetAnvilMesh();
	const FGroupTopology& Topo = ActiveActor->GetGroupTopology();
	const FTransform ActorXform = ActiveActor->GetActorTransform();

	auto Apply = [InSelect](TSet<int32>& Set, int32 ID)
	{
		if (InSelect) Set.Add(ID);
		else Set.Remove(ID);
	};

	if (State.SelectMode == EAnvilSelectMode::Vertex)
	{
		for (int32 Cid = 0; Cid < Topo.Corners.Num(); ++Cid)
		{
			const int32 Vid = Topo.Corners[Cid].VertexID;
			if (Mesh.IsVertex(Vid) && InBox.IsInside(ActorXform.TransformPosition(FVector(Mesh.GetVertex(Vid)))))
			{
				Apply(SelectedCorners, Cid);
			}
		}
	}
	else if (State.SelectMode == EAnvilSelectMode::Edge)
	{
		for (int32 Eid = 0; Eid < Topo.Edges.Num(); ++Eid)
		{
			if (InBox.IsInside(ActorXform.TransformPosition(FVector(Topo.GetEdgeMidpoint(Eid)))))
			{
				Apply(SelectedEdges, Eid);
			}
		}
	}
	else
	{
		for (const FGroupTopology::FGroup& G : Topo.Groups)
		{
			if (InBox.IsInside(ActorXform.TransformPosition(FVector(FAnvilMeshOps::ComputeGroupCentroid(Mesh, G.Triangles)))))
			{
				Apply(SelectedGroups, G.GroupID);
			}
		}
	}
	OnSelectionChanged();
	return true;
}

bool UAnvilEditorMode::FrustumSelect(const FConvexVolume& InFrustum, FEditorViewportClient* InViewportClient, bool InSelect)
{
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	if (State.SelectMode == EAnvilSelectMode::Object || !ActiveActor.IsValid() || !ActiveActor->GetAnvilMesh())
	{
		return false;
	}

	const FDynamicMesh3& Mesh = *ActiveActor->GetAnvilMesh();
	const FGroupTopology& Topo = ActiveActor->GetGroupTopology();
	const FTransform ActorXform = ActiveActor->GetActorTransform();
	const bool bKeepExisting = InViewportClient && InViewportClient->IsShiftPressed();

	TSet<int32>* Set = GetCurrentSelectionSet();
	if (!Set)
	{
		return false;
	}
	if (InSelect && !bKeepExisting)
	{
		Set->Reset();
	}
	auto Apply = [InSelect, Set](int32 ID)
	{
		if (InSelect) Set->Add(ID);
		else Set->Remove(ID);
	};

	if (State.SelectMode == EAnvilSelectMode::Vertex)
	{
		for (int32 Cid = 0; Cid < Topo.Corners.Num(); ++Cid)
		{
			const int32 Vid = Topo.Corners[Cid].VertexID;
			if (Mesh.IsVertex(Vid) && InFrustum.IntersectPoint(ActorXform.TransformPosition(FVector(Mesh.GetVertex(Vid)))))
			{
				Apply(Cid);
			}
		}
	}
	else if (State.SelectMode == EAnvilSelectMode::Edge)
	{
		for (int32 Eid = 0; Eid < Topo.Edges.Num(); ++Eid)
		{
			if (InFrustum.IntersectPoint(ActorXform.TransformPosition(FVector(Topo.GetEdgeMidpoint(Eid)))))
			{
				Apply(Eid);
			}
		}
	}
	else
	{
		for (const FGroupTopology::FGroup& G : Topo.Groups)
		{
			if (InFrustum.IntersectPoint(ActorXform.TransformPosition(FVector(FAnvilMeshOps::ComputeGroupCentroid(Mesh, G.Triangles)))))
			{
				Apply(G.GroupID);
			}
		}
	}
	OnSelectionChanged();
	return true;
}

// =========================================================================
// Selection commands
// =========================================================================

void UAnvilEditorMode::SelectLoopAction()
{
	AAnvilMeshActor* Actor = ActiveActor.Get();
	if (!Actor || !Actor->GetAnvilMesh())
	{
		return;
	}
	const FGroupTopology& Topo = Actor->GetGroupTopology();
	const EAnvilSelectMode Mode = FAnvilEditorState::Get().SelectMode;

	if (Mode == EAnvilSelectMode::Edge && SelectedEdges.Num() > 0)
	{
		TSet<int32> AllLoops = SelectedEdges;
		for (int32 Eid : SelectedEdges)
		{
			TSet<int32> Loop;
			FAnvilMeshOps::FindEdgeLoop(Topo, Eid, Loop);
			AllLoops.Append(Loop);
		}
		SelectedEdges = MoveTemp(AllLoops);
		OnSelectionChanged();
	}
	else if (Mode == EAnvilSelectMode::Face && SelectedGroups.Num() >= 2)
	{
		// The loop direction comes from the last picked face and any other selected face.
		int32 First = INDEX_NONE;
		for (int32 Gid : SelectedGroups)
		{
			if (Gid != LastSelectedGroup)
			{
				First = Gid;
				break;
			}
		}
		const int32 Second = SelectedGroups.Contains(LastSelectedGroup) ? LastSelectedGroup : INDEX_NONE;
		if (First != INDEX_NONE && Second != INDEX_NONE)
		{
			TSet<int32> Loop;
			FAnvilMeshOps::FindFaceLoop(Topo, First, Second, Loop);
			SelectedGroups.Append(Loop);
			OnSelectionChanged();
		}
	}
	else
	{
		Notify(NSLOCTEXT("Anvil", "LoopNeedsSel", "Select Loop: select an edge, or two adjacent faces"));
	}
}

void UAnvilEditorMode::SelectRingAction()
{
	AAnvilMeshActor* Actor = ActiveActor.Get();
	if (!Actor || !Actor->GetAnvilMesh())
	{
		return;
	}
	if (FAnvilEditorState::Get().SelectMode != EAnvilSelectMode::Edge || SelectedEdges.Num() == 0)
	{
		Notify(NSLOCTEXT("Anvil", "RingNeedsSel", "Select Ring: select an edge first"));
		return;
	}

	const FGroupTopology& Topo = Actor->GetGroupTopology();
	TSet<int32> AllRings = SelectedEdges;
	for (int32 Eid : SelectedEdges)
	{
		TSet<int32> Ring;
		FAnvilMeshOps::FindEdgeRing(Topo, Eid, Ring);
		AllRings.Append(Ring);
	}
	SelectedEdges = MoveTemp(AllRings);
	OnSelectionChanged();
}

void UAnvilEditorMode::GrowSelectionAction()
{
	AAnvilMeshActor* Actor = ActiveActor.Get();
	if (Actor && Actor->GetAnvilMesh() && FAnvilEditorState::Get().SelectMode == EAnvilSelectMode::Face && SelectedGroups.Num() > 0)
	{
		FAnvilMeshOps::GrowFaceSelection(Actor->GetGroupTopology(), SelectedGroups);
		OnSelectionChanged();
	}
}

void UAnvilEditorMode::ShrinkSelectionAction()
{
	AAnvilMeshActor* Actor = ActiveActor.Get();
	if (Actor && Actor->GetAnvilMesh() && FAnvilEditorState::Get().SelectMode == EAnvilSelectMode::Face && SelectedGroups.Num() > 0)
	{
		FAnvilMeshOps::ShrinkFaceSelection(Actor->GetGroupTopology(), SelectedGroups);
		OnSelectionChanged();
	}
}

void UAnvilEditorMode::SelectAllAction()
{
	AAnvilMeshActor* Actor = ActiveActor.Get();
	if (!Actor || !Actor->GetAnvilMesh())
	{
		return;
	}
	const FGroupTopology& Topo = Actor->GetGroupTopology();
	switch (FAnvilEditorState::Get().SelectMode)
	{
	case EAnvilSelectMode::Face:
		for (const FGroupTopology::FGroup& G : Topo.Groups) SelectedGroups.Add(G.GroupID);
		break;
	case EAnvilSelectMode::Edge:
		for (int32 Eid = 0; Eid < Topo.Edges.Num(); ++Eid) SelectedEdges.Add(Eid);
		break;
	case EAnvilSelectMode::Vertex:
		for (int32 Cid = 0; Cid < Topo.Corners.Num(); ++Cid) SelectedCorners.Add(Cid);
		break;
	default:
		return;
	}
	OnSelectionChanged();
}

void UAnvilEditorMode::InvertSelectionAction()
{
	AAnvilMeshActor* Actor = ActiveActor.Get();
	if (!Actor || !Actor->GetAnvilMesh())
	{
		return;
	}
	const FGroupTopology& Topo = Actor->GetGroupTopology();
	TSet<int32> Inverted;
	switch (FAnvilEditorState::Get().SelectMode)
	{
	case EAnvilSelectMode::Face:
		for (const FGroupTopology::FGroup& G : Topo.Groups)
		{
			if (!SelectedGroups.Contains(G.GroupID)) Inverted.Add(G.GroupID);
		}
		SelectedGroups = MoveTemp(Inverted);
		break;
	case EAnvilSelectMode::Edge:
		for (int32 Eid = 0; Eid < Topo.Edges.Num(); ++Eid)
		{
			if (!SelectedEdges.Contains(Eid)) Inverted.Add(Eid);
		}
		SelectedEdges = MoveTemp(Inverted);
		break;
	case EAnvilSelectMode::Vertex:
		for (int32 Cid = 0; Cid < Topo.Corners.Num(); ++Cid)
		{
			if (!SelectedCorners.Contains(Cid)) Inverted.Add(Cid);
		}
		SelectedCorners = MoveTemp(Inverted);
		break;
	default:
		return;
	}
	OnSelectionChanged();
}
