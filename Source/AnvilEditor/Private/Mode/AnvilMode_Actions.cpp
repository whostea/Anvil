// Direct mesh / UV / material / static-mesh actions. Every action is one undo step and tells the user
// why it did nothing instead of failing silently.

#include "AnvilEditorMode.h"
#include "AnvilMeshOps.h"
#include "Algo/Reverse.h"
#include "AnvilSettings.h"

#include "Editor.h"
#include "Engine/Selection.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "ScopedTransaction.h"
#include "Components/DynamicMeshComponent.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "DynamicMesh/MeshTransforms.h"
#include "DynamicMeshEditor.h"

using namespace UE::Geometry;

#define LOCTEXT_NAMESPACE "AnvilActions"

// =========================================================================
// Helpers
// =========================================================================

AAnvilMeshActor* UAnvilEditorMode::RequireActiveActor() const
{
	AAnvilMeshActor* Actor = ActiveActor.Get();
	if (!Actor || !Actor->GetAnvilMesh())
	{
		Notify(LOCTEXT("NoBrush", "Select an Anvil brush first"));
		return nullptr;
	}
	return Actor;
}

bool UAnvilEditorMode::RequireFaces(int32 MinCount, const FText& ActionName) const
{
	if (!RequireActiveActor())
	{
		return false;
	}
	if (FAnvilEditorState::Get().SelectMode != EAnvilSelectMode::Face || SelectedGroups.Num() < MinCount)
	{
		Notify(FText::Format(LOCTEXT("NeedFaces", "{0}: select at least {1} {1}|plural(one=face,other=faces) in Face mode"), ActionName, FText::AsNumber(MinCount)));
		return false;
	}
	return true;
}

bool UAnvilEditorMode::RunMeshAction(const FText& Description, TFunctionRef<bool(FDynamicMesh3&)> Op, bool bRecomputeNormals, bool bRebuildCollision)
{
	AAnvilMeshActor* Actor = RequireActiveActor();
	if (!Actor)
	{
		return false;
	}

	// Element ids are renumbered by the edit: find the selected edges / vertices again by position afterwards.
	const FAnvilSelectionKeys Keys = CaptureSelectionKeys();

	const bool bDone = ExecuteWithUndo(Description, Actor, [&]()
	{
		bool bOk = false;
		Actor->EditAnvilMesh([&](FDynamicMesh3& Mesh)
		{
			bOk = Op(Mesh);
		}, bRecomputeNormals, bRebuildCollision);
		return bOk;
	});

	if (bDone)
	{
		RestoreSelectionFromKeys(Keys);
	}
	else
	{
		Notify(FText::Format(LOCTEXT("ActionFailed", "{0}: not possible on this selection"), Description));
	}
	return bDone;
}

// =========================================================================
// Mesh editing
// =========================================================================

void UAnvilEditorMode::ActionExtrude()
{
	AAnvilMeshActor* Actor = RequireActiveActor();
	if (!Actor)
	{
		return;
	}

	const FAnvilEditorState& State = FAnvilEditorState::Get();
	// One grid step, but never a sliver when the grid is very fine.
	const double Distance = FMath::Max(State.GetEffectiveGridSize(), 8.0);
	const FVector ActorScale = Actor->GetActorScale3D().GetAbs();
	const double LocalDistance = Distance / FMath::Max(ActorScale.GetMax(), 0.001);

	if (State.SelectMode == EAnvilSelectMode::Face && SelectedGroups.Num() > 0)
	{
		TArray<int32> NewTop, NewSide;
		const TArray<int32> Groups = SelectedGroups.Array();
		if (RunMeshAction(LOCTEXT("Extrude", "Extrude Faces"), [&](FDynamicMesh3& Mesh)
		{
			TArray<int32> Tris;
			FAnvilMeshOps::CollectTrianglesForGroups(Mesh, Groups, Tris);
			const FVector3d AvgN = FAnvilMeshOps::ComputeGroupAverageNormal(Mesh, Tris);
			return FAnvilMeshOps::ExtrudeFaces(Mesh, Groups, AvgN * LocalDistance, State.GetUnitsPerUVTile(), NewTop, NewSide);
		}) && NewTop.Num() > 0)
		{
			SetFaceSelection(NewTop);
		}
	}
	else if (State.SelectMode == EAnvilSelectMode::Edge && SelectedEdges.Num() > 0)
	{
		const TArray<int32> Edges = SelectedEdges.Array();
		const FAnvilSelectionKeys Before = CaptureSelectionKeys();
		FVector3d Applied = FVector3d::Zero();
		const bool bDone = RunMeshAction(LOCTEXT("ExtrudeEdges", "Extrude Edges"), [&](FDynamicMesh3& Mesh)
		{
			const FAnvilGroupTopology Topo(&Mesh);

			// Open edges continue their face: push them outwards in the plane of the face they border.
			FVector3d Dir = FVector3d::Zero();
			for (int32 Eid : Edges)
			{
				if (!Topo.Edges.IsValidIndex(Eid))
				{
					continue;
				}
				const FIndex2i G = Topo.Edges[Eid].Groups;
				const bool bOpen = (G.A == IndexConstants::InvalidID) != (G.B == IndexConstants::InvalidID);
				const FGroupTopology::FGroup* Face = bOpen ? Topo.FindGroupByID(G.A != IndexConstants::InvalidID ? G.A : G.B) : nullptr;
				const TArray<int32>& Verts = Topo.Edges[Eid].Span.Vertices;
				if (!bOpen && G.A != IndexConstants::InvalidID && G.B != IndexConstants::InvalidID)
				{
					// A closed edge grows a fin straight out of the corner: between its two faces.
					const FGroupTopology::FGroup* FaceA = Topo.FindGroupByID(G.A);
					const FGroupTopology::FGroup* FaceB = Topo.FindGroupByID(G.B);
					if (FaceA && FaceB)
					{
						FVector3d Out = FAnvilMeshOps::ComputeGroupAverageNormal(Mesh, FaceA->Triangles) + FAnvilMeshOps::ComputeGroupAverageNormal(Mesh, FaceB->Triangles);
						if (Out.Normalize())
						{
							Dir += Out;
						}
					}
					continue;
				}
				if (!Face || Verts.Num() < 2)
				{
					continue;
				}
				const FVector3d A = Mesh.GetVertex(Verts[0]);
				const FVector3d B = Mesh.GetVertex(Verts.Last());
				const FVector3d FaceNormal = FAnvilMeshOps::ComputeGroupAverageNormal(Mesh, Face->Triangles);
				FVector3d Out = (B - A).Cross(FaceNormal);
				if (Out.Dot(0.5 * (A + B) - FAnvilMeshOps::ComputeGroupCentroid(Mesh, Face->Triangles)) < 0.0)
				{
					Out = -Out;
				}
				if (Out.Normalize())
				{
					Dir += Out;
				}
			}
			if (!Dir.Normalize())
			{
				Dir = FVector3d::UnitZ();
			}
			Applied = Dir * LocalDistance;
			return FAnvilMeshOps::ExtrudeEdges(Mesh, Topo, Edges, Applied, State.GetUnitsPerUVTile());
		});
		if (bDone)
		{
			// Keep extruding from where it ended, like Blender: the new outer edges become the selection.
			TArray<TPair<FVector3d, FVector3d>> Outer;
			for (const TPair<FVector3d, FVector3d>& E : Before.Edges)
			{
				Outer.Emplace(E.Key + Applied, E.Value + Applied);
			}
			const TArray<int32> NewEdges = FindEdgesByEndpoints(Outer);
			if (NewEdges.Num() > 0)
			{
				SetEdgeSelection(NewEdges);
			}
		}
	}
	else
	{
		Notify(LOCTEXT("ExtrudeNeedsSel", "Extrude: select faces or open edges"));
	}
}

void UAnvilEditorMode::ActionInset(double Distance)
{
	if (!RequireFaces(1, LOCTEXT("Inset", "Inset Faces")))
	{
		return;
	}
	TArray<int32> Inner;
	const TArray<int32> Groups = SelectedGroups.Array();
	if (RunMeshAction(LOCTEXT("Inset", "Inset Faces"), [&](FDynamicMesh3& Mesh)
	{
		return FAnvilMeshOps::InsetFaces(Mesh, Groups, Distance, FAnvilEditorState::Get().GetUnitsPerUVTile(), Inner);
	}) && Inner.Num() > 0)
	{
		SetFaceSelection(Inner);
	}
}

void UAnvilEditorMode::ActionBevel(double Width, int32 Segments, double Roundness)
{
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	const TArray<int32> Edges = SelectedEdges.Array();
	const TArray<int32> Groups = SelectedGroups.Array();
	if (Edges.Num() == 0 && Groups.Num() == 0)
	{
		Notify(LOCTEXT("BevelNeedsSel", "Bevel: select edges or faces"));
		return;
	}
	RunMeshAction(LOCTEXT("Bevel", "Bevel"), [&](FDynamicMesh3& Mesh)
	{
		const FAnvilGroupTopology Topo(&Mesh);
		return Edges.Num() > 0
			? FAnvilMeshOps::BevelEdges(Mesh, Topo, Edges, Width, Segments, Roundness, State.GetUnitsPerUVTile())
			: FAnvilMeshOps::BevelFaces(Mesh, Topo, Groups, Width, Segments, Roundness, State.GetUnitsPerUVTile());
	});
}

void UAnvilEditorMode::ActionConnect()
{
	if (SelectedCorners.Num() < 2 && SelectedEdges.Num() < 2)
	{
		Notify(LOCTEXT("ConnectNeedsSel", "Connect: select two or more vertices or edges"));
		return;
	}
	RunMeshAction(LOCTEXT("Connect", "Connect"), [&](FDynamicMesh3& Mesh)
	{
		const FAnvilGroupTopology Topo(&Mesh);
		return FAnvilMeshOps::ConnectElements(Mesh, Topo, SelectedCorners, SelectedEdges);
	});
}

void UAnvilEditorMode::ActionDissolve()
{
	const EAnvilSelectMode Mode = FAnvilEditorState::Get().SelectMode;

	if (Mode == EAnvilSelectMode::Edge && SelectedEdges.Num() > 0)
	{
		const TArray<int32> Edges = SelectedEdges.Array();
		if (RunMeshAction(LOCTEXT("DissolveEdges", "Dissolve Edges"), [&](FDynamicMesh3& Mesh)
		{
			const FAnvilGroupTopology Topo(&Mesh);
			return FAnvilMeshOps::DissolveEdges(Mesh, Topo, Edges);
		}))
		{
			ClearElementSelection();
		}
	}
	else if (Mode == EAnvilSelectMode::Face && SelectedGroups.Num() >= 2)
	{
		const TArray<int32> Groups = SelectedGroups.Array();
		if (RunMeshAction(LOCTEXT("MergeFaces", "Merge Faces"), [&](FDynamicMesh3& Mesh)
		{
			return FAnvilMeshOps::MergeFaces(Mesh, Groups);
		}))
		{
			// The merged face keeps one of the original ids; ValidateSelection already dropped the dead ones.
			if (SelectedGroups.Num() == 0)
			{
				SetFaceSelection({ Groups[0] });
				ValidateSelection();
			}
			UpdateWidgetPivotAndBasis();
		}
	}
	else
	{
		Notify(LOCTEXT("DissolveNeedsSel", "Dissolve / Merge: select edges, or two or more faces"));
	}
}

void UAnvilEditorMode::ActionDeleteElements()
{
	const EAnvilSelectMode Mode = FAnvilEditorState::Get().SelectMode;
	if (Mode == EAnvilSelectMode::Face && SelectedGroups.Num() > 0)
	{
		const TArray<int32> Groups = SelectedGroups.Array();
		if (RunMeshAction(LOCTEXT("DeleteFaces", "Delete Faces"), [&](FDynamicMesh3& Mesh)
		{
			return FAnvilMeshOps::DeleteFaces(Mesh, Groups);
		}))
		{
			ClearElementSelection();
		}
	}
	else if (Mode == EAnvilSelectMode::Edge && SelectedEdges.Num() > 0)
	{
		ActionDissolve();
	}
}

void UAnvilEditorMode::ActionFillHoles()
{
	RunMeshAction(LOCTEXT("FillHoles", "Fill Holes"), [](FDynamicMesh3& Mesh)
	{
		return FAnvilMeshOps::FillOpenHoles(Mesh, FAnvilEditorState::Get().GetUnitsPerUVTile());
	});
}

namespace AnvilFillLocal
{
	/** Join chains that share an end vertex; true when A took B in. */
	bool TryJoin(TArray<int32>& A, TArray<int32> B)
	{
		if (A.Num() < 2 || B.Num() < 2 || A[0] == A.Last())
		{
			return false;
		}
		if (A.Last() == B.Last() || A[0] == B[0])
		{
			Algo::Reverse(B);
		}
		if (A.Last() == B[0])
		{
			A.Append(B.GetData() + 1, B.Num() - 1);
			return true;
		}
		if (B.Last() == A[0])
		{
			B.Append(A.GetData() + 1, A.Num() - 1);
			A = MoveTemp(B);
			return true;
		}
		return false;
	}

	/**
	 * Selected edges (as vertex chains) -> one ring of vertices: touching edges are joined, the remaining pieces
	 * are linked end to end by distance, and the ring closes from the last vertex back to the first.
	 */
	void ChainsToRing(const FDynamicMesh3& Mesh, TArray<TArray<int32>> Chains, TArray<int32>& OutRing)
	{
		for (bool bJoined = true; bJoined;)
		{
			bJoined = false;
			for (int32 i = 0; i < Chains.Num() && !bJoined; ++i)
			{
				for (int32 j = i + 1; j < Chains.Num() && !bJoined; ++j)
				{
					if (TryJoin(Chains[i], Chains[j]))
					{
						Chains.RemoveAt(j);
						bJoined = true;
					}
				}
			}
		}
		if (Chains.Num() == 0)
		{
			return;
		}

		OutRing = Chains[0];
		Chains.RemoveAt(0);
		while (Chains.Num() > 0)
		{
			const FVector3d End = Mesh.GetVertex(OutRing.Last());
			int32 Best = 0;
			bool bBestReversed = false;
			double BestDist = TNumericLimits<double>::Max();
			for (int32 i = 0; i < Chains.Num(); ++i)
			{
				const double ToFirst = DistanceSquared(End, Mesh.GetVertex(Chains[i][0]));
				const double ToLast = DistanceSquared(End, Mesh.GetVertex(Chains[i].Last()));
				if (ToFirst < BestDist) { BestDist = ToFirst; Best = i; bBestReversed = false; }
				if (ToLast < BestDist) { BestDist = ToLast; Best = i; bBestReversed = true; }
			}
			TArray<int32> Next = Chains[Best];
			Chains.RemoveAt(Best);
			if (bBestReversed)
			{
				Algo::Reverse(Next);
			}
			OutRing.Append(Next);
		}

		// A closed ring repeats its first vertex at the end.
		if (OutRing.Num() > 1 && OutRing[0] == OutRing.Last())
		{
			OutRing.Pop();
		}
	}

	/** Loose vertices -> ring, ordered by angle around their centre in the plane the surface around them faces. */
	void VerticesToRing(const FDynamicMesh3& Mesh, const TArray<int32>& Vids, TArray<int32>& OutRing)
	{
		FVector3d Centre = FVector3d::Zero();
		FVector3d Normal = FVector3d::Zero();
		for (int32 Vid : Vids)
		{
			Centre += Mesh.GetVertex(Vid);
			Mesh.EnumerateVertexTriangles(Vid, [&](int32 Tid) { Normal += Mesh.GetTriNormal(Tid); });
		}
		Centre /= static_cast<double>(FMath::Max(1, Vids.Num()));
		if (!Normal.Normalize())
		{
			Normal = FVector3d::UnitZ();
		}
		FVector3d U, V;
		FAnvilMeshOps::GetOrthonormalBasisForNormal(Normal, U, V);

		TArray<TPair<double, int32>> ByAngle;
		for (int32 Vid : Vids)
		{
			const FVector3d D = Mesh.GetVertex(Vid) - Centre;
			ByAngle.Emplace(FMath::Atan2(D.Dot(V), D.Dot(U)), Vid);
		}
		ByAngle.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key < B.Key; });
		for (const TPair<double, int32>& Entry : ByAngle)
		{
			OutRing.Add(Entry.Value);
		}
	}
}

void UAnvilEditorMode::ActionFill()
{
	AAnvilMeshActor* Actor = RequireActiveActor();
	if (!Actor || !Actor->GetAnvilMesh())
	{
		return;
	}
	const EAnvilSelectMode SelMode = FAnvilEditorState::Get().SelectMode;
	if (SelMode == EAnvilSelectMode::Vertex && SelectedCorners.Num() == 2)
	{
		// Two vertices make an edge, which is what Connect does.
		ActionConnect();
		return;
	}

	const FDynamicMesh3& Mesh = *Actor->GetAnvilMesh();
	const FGroupTopology& Topo = Actor->GetGroupTopology();
	TArray<int32> Ring;
	if (SelMode == EAnvilSelectMode::Edge && SelectedEdges.Num() >= 2)
	{
		TArray<TArray<int32>> Chains;
		for (int32 Eid : SelectedEdges)
		{
			if (Topo.Edges.IsValidIndex(Eid) && Topo.GetGroupEdgeVertices(Eid).Num() >= 2)
			{
				Chains.Add(Topo.GetGroupEdgeVertices(Eid));
			}
		}
		AnvilFillLocal::ChainsToRing(Mesh, MoveTemp(Chains), Ring);
	}
	else if (SelMode == EAnvilSelectMode::Vertex && SelectedCorners.Num() >= 3)
	{
		TArray<int32> Vids;
		for (int32 Cid : SelectedCorners)
		{
			if (Topo.Corners.IsValidIndex(Cid))
			{
				Vids.Add(Topo.Corners[Cid].VertexID);
			}
		}
		AnvilFillLocal::VerticesToRing(Mesh, Vids, Ring);
	}

	if (Ring.Num() < 3)
	{
		Notify(LOCTEXT("FillNeedsSel", "Fill: select two or more edges, or three or more vertices"));
		return;
	}

	int32 NewGroup = INDEX_NONE;
	if (RunMeshAction(LOCTEXT("Fill", "Fill"), [&](FDynamicMesh3& EditMesh)
	{
		return FAnvilMeshOps::FillPolygon(EditMesh, Ring, FAnvilEditorState::Get().GetUnitsPerUVTile(), NewGroup);
	}))
	{
		ValidateSelection();
	}
}

void UAnvilEditorMode::ActionBridge()
{
	if (!RequireFaces(2, LOCTEXT("Bridge", "Bridge Faces")))
	{
		return;
	}
	if (SelectedGroups.Num() != 2)
	{
		Notify(LOCTEXT("BridgeTwo", "Bridge Faces: select exactly two faces"));
		return;
	}
	const TArray<int32> Pair = SelectedGroups.Array();
	if (RunMeshAction(LOCTEXT("Bridge", "Bridge Faces"), [&](FDynamicMesh3& Mesh)
	{
		const FAnvilGroupTopology Topo(&Mesh);
		return FAnvilMeshOps::BridgeTwoFaces(Mesh, Topo, Pair[0], Pair[1], FAnvilEditorState::Get().GetUnitsPerUVTile());
	}))
	{
		ClearElementSelection();
	}
}

void UAnvilEditorMode::ActionFlipNormals()
{
	RunMeshAction(LOCTEXT("FlipNormals", "Flip Normals"), [](FDynamicMesh3& Mesh)
	{
		FAnvilMeshOps::FlipNormals(Mesh);
		return true;
	});
}

void UAnvilEditorMode::ActionSubdivide()
{
	if (!RequireFaces(1, LOCTEXT("Subdivide", "Subdivide Faces")))
	{
		return;
	}
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	if (State.SubdivideCutsX <= 0 && State.SubdivideCutsY <= 0)
	{
		Notify(LOCTEXT("SubdivideZero", "Subdivide Faces: set Cuts X or Cuts Y above 0 in the Anvil panel"));
		return;
	}
	const TArray<int32> Groups = SelectedGroups.Array();
	if (RunMeshAction(LOCTEXT("Subdivide", "Subdivide Faces"), [&](FDynamicMesh3& Mesh)
	{
		const FAnvilGroupTopology Topo(&Mesh);
		return FAnvilMeshOps::SubdivideFaces(Mesh, Topo, Groups, State.SubdivideCutsX, State.SubdivideCutsY, State.GetUnitsPerUVTile());
	}))
	{
		// The original ids now cover only one cell each; a partial selection would be misleading.
		ClearElementSelection();
	}
}

void UAnvilEditorMode::ActionWeldVertices()
{
	AAnvilMeshActor* Actor = RequireActiveActor();
	if (!Actor || !Actor->GetAnvilMesh())
	{
		return;
	}
	const FDynamicMesh3& Mesh = *Actor->GetAnvilMesh();
	const FGroupTopology& Topo = Actor->GetGroupTopology();
	const EAnvilSelectMode SelMode = FAnvilEditorState::Get().SelectMode;

	// Selected vertices: collapse them into their centre (Blender "Merge at Center").
	// Selected faces / edges: merge by distance among their vertices. Nothing selected: the whole brush.
	TSet<int32> Vids;
	const bool bAtCenter = SelMode == EAnvilSelectMode::Vertex && SelectedCorners.Num() >= 2;
	if (SelMode == EAnvilSelectMode::Vertex)
	{
		for (int32 Cid : SelectedCorners)
		{
			if (Topo.Corners.IsValidIndex(Cid))
			{
				Vids.Add(Topo.Corners[Cid].VertexID);
			}
		}
	}
	else if (SelMode == EAnvilSelectMode::Edge)
	{
		for (int32 Eid : SelectedEdges)
		{
			if (Topo.Edges.IsValidIndex(Eid))
			{
				Vids.Append(Topo.GetGroupEdgeVertices(Eid));
			}
		}
	}
	else if (SelMode == EAnvilSelectMode::Face)
	{
		TArray<int32> Tris;
		FAnvilMeshOps::CollectTrianglesForGroups(Mesh, SelectedGroups.Array(), Tris);
		for (int32 Tid : Tris)
		{
			const FIndex3i T = Mesh.GetTriangle(Tid);
			Vids.Add(T.A); Vids.Add(T.B); Vids.Add(T.C);
		}
	}
	if (Vids.Num() == 1)
	{
		Vids.Reset();
	}

	int32 Removed = 0;
	const bool bDone = RunMeshAction(LOCTEXT("MergeVerts", "Merge Vertices"), [&](FDynamicMesh3& EditMesh)
	{
		if (bAtCenter)
		{
			FVector3d Centre = FVector3d::Zero();
			for (int32 Vid : Vids)
			{
				Centre += EditMesh.GetVertex(Vid);
			}
			Centre /= static_cast<double>(Vids.Num());
			for (int32 Vid : Vids)
			{
				EditMesh.SetVertex(Vid, Centre);
			}
		}
		Removed = FAnvilMeshOps::MergeVerticesByDistance(EditMesh, 0.1, Vids.Num() > 0 ? &Vids : nullptr);
		return Removed > 0 || bAtCenter;
	});
	if (bDone)
	{
		ClearElementSelection();
		Notify(FText::Format(LOCTEXT("MergedVerts", "Merged: {0} vertices removed"), FText::AsNumber(Removed)));
	}
}

void UAnvilEditorMode::ActionMirrorX()
{
	RunMeshAction(LOCTEXT("Mirror", "Mirror Mesh"), [](FDynamicMesh3& Mesh)
	{
		const FAxisAlignedBox3d Bounds = Mesh.GetBounds();
		const FVector3d Origin(Bounds.Min.X, Bounds.Center().Y, Bounds.Center().Z);
		FAnvilMeshOps::MirrorMesh(Mesh, Origin, FVector3d::UnitX());
		return true;
	});
	ClearElementSelection();
}

void UAnvilEditorMode::ActionDetachFaces()
{
	if (!RequireFaces(1, LOCTEXT("Detach", "Detach Faces")))
	{
		return;
	}
	const TArray<int32> Groups = SelectedGroups.Array();
	RunMeshAction(LOCTEXT("Detach", "Detach Faces"), [&](FDynamicMesh3& Mesh)
	{
		return FAnvilMeshOps::DetachFaces(Mesh, Groups);
	});
}

// =========================================================================
// Actions that create or destroy actors
// =========================================================================

void UAnvilEditorMode::ActionExtractFaces()
{
	if (!RequireFaces(1, LOCTEXT("Extract", "Extract Faces")))
	{
		return;
	}
	AAnvilMeshActor* Actor = ActiveActor.Get();

	FAnvilMeshSnapshot PreSnap = Actor->CaptureSnapshot();
	FDynamicMesh3 Extracted;
	const TArray<int32> Groups = SelectedGroups.Array();
	bool bOk = false;
	Actor->EditAnvilMesh([&](FDynamicMesh3& Mesh)
	{
		bOk = FAnvilMeshOps::ExtractFaces(Mesh, Groups, Extracted, true);
	}, true, true);

	if (!bOk || Extracted.TriangleCount() == 0)
	{
		Actor->ApplySnapshot(PreSnap);
		Notify(LOCTEXT("ExtractFailed", "Extract Faces: nothing could be extracted"));
		return;
	}

	const FScopedTransaction Tx(LOCTEXT("TxExtract", "Anvil Extract Faces"));
	RecordMeshChange(Actor, MoveTemp(PreSnap));
	AAnvilMeshActor* NewActor = SpawnMeshActor(MoveTemp(Extracted), Actor->GetActorTransform(), Actor->GetActorLabel() + TEXT("_Extracted"), Actor);

	// Continue on the extracted piece: that is what the user just pulled out to work on.
	if (NewActor)
	{
		SetActiveActor(NewActor, true);
	}
	else
	{
		ClearElementSelection();
	}
}

void UAnvilEditorMode::ActionMergeSelectedActors()
{
	TArray<AAnvilMeshActor*> Actors;
	GetSelectedAnvilActors(Actors);
	Actors.RemoveAll([](const AAnvilMeshActor* A) { return !A || !A->GetAnvilMesh(); });
	if (Actors.Num() < 2)
	{
		Notify(LOCTEXT("MergeNeedsTwo", "Merge Brushes: select two or more Anvil brushes in Object mode"));
		return;
	}

	// Merge into the brush being edited when it is part of the selection, otherwise into the first one.
	AAnvilMeshActor* Primary = Actors.Contains(ActiveActor.Get()) ? ActiveActor.Get() : Actors[0];
	Actors.Remove(Primary);

	const FScopedTransaction Tx(LOCTEXT("TxMergeActors", "Anvil Merge Brushes"));
	FAnvilMeshSnapshot PreSnap = Primary->CaptureSnapshot();
	const FTransform PrimaryInv = Primary->GetActorTransform().Inverse();

	Primary->EditAnvilMesh([&](FDynamicMesh3& BaseMesh)
	{
		FDynamicMeshEditor Editor(&BaseMesh);
		for (AAnvilMeshActor* Other : Actors)
		{
			FDynamicMesh3 Copy;
			Copy.Copy(*Other->GetAnvilMesh(), true, true, true, true);
			AAnvilMeshActor::EnsureMeshAttributes(Copy);

			// Bring the other brush into the primary brush's local space (flips winding if mirrored).
			const FTransform RelXform = Other->GetActorTransform() * PrimaryInv;
			MeshTransforms::ApplyTransform(Copy, FTransformSRT3d(RelXform), true);

			// Material ids index the other actor's slots; remap them onto the primary's slot list.
			if (const UDynamicMeshComponent* OtherComp = Other->GetDynamicMeshComponent())
			{
				FDynamicMeshMaterialAttribute* MatAttr = Copy.Attributes()->GetMaterialID();
				TMap<int32, int32> SlotRemap;
				for (int32 Tid : Copy.TriangleIndicesItr())
				{
					const int32 OldID = MatAttr->GetValue(Tid);
					int32* NewID = SlotRemap.Find(OldID);
					if (!NewID)
					{
						UMaterialInterface* Mat = (OldID >= 0 && OldID < OtherComp->GetNumMaterials()) ? OtherComp->GetMaterial(OldID) : nullptr;
						NewID = &SlotRemap.Add(OldID, Primary->EnsureMaterialSlot(Mat));
					}
					MatAttr->SetValue(Tid, *NewID);
				}
			}

			// AppendMesh allocates fresh polygroup ids for the appended triangles, so faces never collide.
			FMeshIndexMappings Mappings;
			Editor.AppendMesh(&Copy, Mappings);
		}
	}, true, true);

	RecordMeshChange(Primary, MoveTemp(PreSnap));

	if (UWorld* World = GetWorld())
	{
		for (AAnvilMeshActor* Other : Actors)
		{
			World->EditorDestroyActor(Other, true);
		}
	}

	SetActiveActor(Primary, true);
}

void UAnvilEditorMode::ActionSeparateIslands()
{
	AAnvilMeshActor* Actor = RequireActiveActor();
	if (!Actor)
	{
		return;
	}

	TArray<FDynamicMesh3> Islands;
	if (!FAnvilMeshOps::SeparateConnectedIslands(*Actor->GetAnvilMesh(), Islands) || Islands.Num() < 2)
	{
		Notify(LOCTEXT("SeparateOne", "Separate Islands: the brush is a single connected piece"));
		return;
	}

	const FScopedTransaction Tx(LOCTEXT("TxSeparate", "Anvil Separate Islands"));
	FAnvilMeshSnapshot PreSnap = Actor->CaptureSnapshot();

	// Spawn the extra islands first (they copy the material slots), then shrink the original to island 0.
	const FString BaseLabel = Actor->GetActorLabel();
	for (int32 i = 1; i < Islands.Num(); ++i)
	{
		SpawnMeshActor(MoveTemp(Islands[i]), Actor->GetActorTransform(), FString::Printf(TEXT("%s_%d"), *BaseLabel, i), Actor);
	}
	Actor->SetAnvilMesh(MoveTemp(Islands[0]), true);
	RecordMeshChange(Actor, MoveTemp(PreSnap));

	ClearElementSelection();
	Notify(FText::Format(LOCTEXT("SeparateDone", "Separated into {0} brushes"), FText::AsNumber(Islands.Num())));
}

// =========================================================================
// Materials & UVs
// =========================================================================

void UAnvilEditorMode::PaintMaterial(AAnvilMeshActor* Actor, int32 HitGroupID, UMaterialInterface* Material)
{
	if (!Actor || !Actor->GetAnvilMesh() || !Material)
	{
		return;
	}

	UAnvilEditorMode* Mode = GetActiveMode();
	const bool bActiveBrush = Mode && Mode->ActiveActor.Get() == Actor;
	const bool bHasFaceSelection = bActiveBrush && FAnvilEditorState::Get().SelectMode == EAnvilSelectMode::Face && Mode->SelectedGroups.Num() > 0;

	TArray<int32> TargetGroups;
	if (bHasFaceSelection && (HitGroupID == INDEX_NONE || Mode->SelectedGroups.Contains(HitGroupID)))
	{
		// The whole batch of selected faces in one go.
		TargetGroups = Mode->SelectedGroups.Array();
	}
	else if (HitGroupID != INDEX_NONE)
	{
		TargetGroups.Add(HitGroupID);
	}
	else
	{
		for (const FGroupTopology::FGroup& Group : Actor->GetGroupTopology().Groups)
		{
			TargetGroups.Add(Group.GroupID);
		}
	}
	if (TargetGroups.Num() == 0)
	{
		return;
	}

	FAnvilMeshSnapshot PreSnapshot = Actor->CaptureSnapshot();
	FAnvilMeshOps::AssignMaterialToGroups(Actor, TargetGroups, Material);
	{
		const FScopedTransaction Tx(LOCTEXT("TxApplyMaterial", "Anvil Apply Material"));
		Actor->Modify();
		if (GUndo)
		{
			GUndo->StoreUndo(Actor, MakeUnique<FAnvilMeshSnapshotChange>(MoveTemp(PreSnapshot), Actor->CaptureSnapshot()));
		}
	}

	FAnvilEditorState::Get().SetActiveMaterial(Material);
	if (Mode)
	{
		Mode->NotifyUVWindowRefresh();
	}
	RedrawViewports();
}

void UAnvilEditorMode::ActionApplyActiveMaterial()
{
	AAnvilMeshActor* Actor = RequireActiveActor();
	if (!Actor)
	{
		return;
	}
	// A material freshly clicked in the Content Browser wins over the remembered active one.
	FAnvilEditorState& State = FAnvilEditorState::Get();
	State.SyncActiveMaterialFromContentBrowser();
	PaintMaterial(Actor, INDEX_NONE, State.GetActiveOrDefaultMaterial());
}

void UAnvilEditorMode::ActionPickMaterial()
{
	AAnvilMeshActor* Actor = RequireActiveActor();
	if (!Actor)
	{
		return;
	}
	TArray<int32> Groups;
	if (SelectedGroups.Contains(LastSelectedGroup))
	{
		Groups.Add(LastSelectedGroup);
	}
	else
	{
		Groups = SelectedGroups.Array();
	}
	if (UMaterialInterface* Picked = FAnvilMeshOps::GetPrimaryMaterialForGroups(Actor, Groups))
	{
		FAnvilEditorState& State = FAnvilEditorState::Get();
		State.SyncActiveMaterialFromContentBrowser();   // so a stale Content Browser selection does not override the pick
		State.SetActiveMaterial(Picked);
		Notify(FText::Format(LOCTEXT("PickedMaterial", "Picked material: {0}"), FText::FromString(Picked->GetName())));
	}
}

void UAnvilEditorMode::ActionApplyPlanarUV()
{
	AAnvilMeshActor* Actor = RequireActiveActor();
	if (!Actor)
	{
		return;
	}
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	const TArray<int32> Groups = SelectedGroups.Array();
	const FTransform Xform = Actor->GetActorTransform();
	RunMeshAction(LOCTEXT("PlanarUV", "Planar UV"), [&](FDynamicMesh3& Mesh)
	{
		if (Groups.Num() > 0)
		{
			FAnvilMeshOps::ApplyGroupPlanarUVs(Mesh, Groups, State.GetUnitsPerUVTile(), Xform, !State.bTextureLockTranslation);
		}
		else
		{
			FAnvilMeshOps::ApplyBoxPlanarUVs(Mesh, nullptr, State.GetUnitsPerUVTile(), Xform, !State.bTextureLockTranslation);
		}
		return true;
	}, false, false);
}

void UAnvilEditorMode::ActionUnwrapSquare()
{
	if (!RequireFaces(1, LOCTEXT("SquareUV", "Square UV")))
	{
		return;
	}
	const TArray<int32> Groups = SelectedGroups.Array();
	RunMeshAction(LOCTEXT("SquareUV", "Square UV"), [&](FDynamicMesh3& Mesh)
	{
		const FAnvilGroupTopology Topo(&Mesh);
		return FAnvilMeshOps::UnwrapSquare(Mesh, Topo, Groups, FAnvilEditorState::Get().GetUnitsPerUVTile());
	}, false, false);
}

void UAnvilEditorMode::ActionUnwrapFollowQuads()
{
	if (!RequireFaces(1, LOCTEXT("FollowQuadsUV", "Follow Quads UV")))
	{
		return;
	}
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	const TArray<int32> Groups = SelectedGroups.Array();
	const int32 Seed = SelectedGroups.Contains(LastSelectedGroup) ? LastSelectedGroup : Groups[0];
	RunMeshAction(LOCTEXT("FollowQuadsUV", "Follow Quads UV"), [&](FDynamicMesh3& Mesh)
	{
		const FAnvilGroupTopology Topo(&Mesh);
		return FAnvilMeshOps::UnwrapFollowQuads(Mesh, Topo, Groups, Seed, State.FollowQuadsSpacing, State.GetUnitsPerUVTile());
	}, false, false);
}

void UAnvilEditorMode::ActionUnwrapConforming()
{
	if (!RequireFaces(1, LOCTEXT("ConformingUV", "Conforming UV")))
	{
		return;
	}
	const TArray<int32> Groups = SelectedGroups.Array();
	RunMeshAction(LOCTEXT("ConformingUV", "Conforming UV"), [&](FDynamicMesh3& Mesh)
	{
		return FAnvilMeshOps::UnwrapConforming(Mesh, Groups, FAnvilEditorState::Get().GetUnitsPerUVTile());
	}, false, false);
}

// =========================================================================
// Static Mesh actor -> brush
// =========================================================================

void UAnvilEditorMode::ActionConvertStaticMeshToAnvil()
{
	UWorld* World = GetWorld();
	if (!GEditor || !GEditor->GetSelectedActors() || !World)
	{
		return;
	}

	TArray<AStaticMeshActor*> SourceActors;
	for (FSelectionIterator It(*GEditor->GetSelectedActors()); It; ++It)
	{
		AStaticMeshActor* SMA = Cast<AStaticMeshActor>(*It);
		if (SMA && !SMA->IsA<AAnvilMeshActor>())
		{
			SourceActors.Add(SMA);
		}
	}
	if (SourceActors.Num() == 0)
	{
		Notify(LOCTEXT("ConvertNeedsSM", "Static Mesh to Anvil: select Static Mesh actors in Object mode"));
		return;
	}

	const FScopedTransaction Tx(LOCTEXT("TxConvertSM", "Anvil Convert Static Mesh"));
	AAnvilMeshActor* LastCreated = nullptr;
	for (AStaticMeshActor* SMA : SourceActors)
	{
		if (AAnvilMeshActor* Created = FAnvilMeshOps::ConvertStaticMeshActorToAnvil(SMA, World))
		{
			LastCreated = Created;
			World->EditorDestroyActor(SMA, true);
		}
	}

	if (LastCreated)
	{
		SetActiveActor(LastCreated, true);
	}
	else
	{
		Notify(LOCTEXT("ConvertFailed", "Static Mesh to Anvil: conversion failed"), true);
	}
}

#undef LOCTEXT_NAMESPACE
