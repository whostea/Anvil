#include "AnvilMeshOps.h"
#include "AnvilMeshActor.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "DynamicMesh/DynamicMeshAABBTree3.h"
#include "DynamicMesh/MeshNormals.h"
#include "DynamicMesh/MeshTransforms.h"
#include "DynamicMeshEditor.h"
#include "FaceGroupUtil.h"
#include "MeshBoundaryLoops.h"
#include "Selections/MeshConnectedComponents.h"
#include "Operations/OffsetMeshRegion.h"
#include "Operations/ExtrudeBoundaryEdges.h"
#include "Operations/InsetMeshRegion.h"
#include "Operations/MeshBevel.h"
#include "Operations/GroupEdgeInserter.h"
#include "Operations/MeshPlaneCut.h"
#include "Operations/MinimalHoleFiller.h"
#include "Operations/MeshMirror.h"
#include "DynamicMesh/Operations/MergeCoincidentMeshEdges.h"
#include "Operations/LocalPlanarSimplify.h"
#include "VectorUtil.h"
#include "Algo/Reverse.h"
#include "DynamicMeshToMeshDescription.h"
#include "MeshDescriptionToDynamicMesh.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshDescription.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Components/StaticMeshComponent.h"
#include "Components/DynamicMeshComponent.h"
#include "PhysicsEngine/BodySetup.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "Misc/PackageName.h"
#include "ObjectTools.h"
#include "SceneView.h"
#include "Engine/World.h"

#include "CompGeom/PolygonTriangulation.h"
#include "Algo/Reverse.h"

using namespace UE::Geometry;

namespace AnvilMeshInternal
{
	static void AppendQuad(FDynamicMesh3& Mesh, int32 V0, int32 V1, int32 V2, int32 V3, int32 GroupID, int32 MaterialID = 0)
	{
		const int32 T0 = Mesh.AppendTriangle(V0, V1, V2, GroupID);
		const int32 T1 = Mesh.AppendTriangle(V0, V2, V3, GroupID);
		if (Mesh.HasAttributes() && Mesh.Attributes()->HasMaterialID())
		{
			FDynamicMeshMaterialAttribute* MatAttr = Mesh.Attributes()->GetMaterialID();
			if (T0 >= 0) MatAttr->SetValue(T0, MaterialID);
			if (T1 >= 0) MatAttr->SetValue(T1, MaterialID);
		}
	}

	static void AppendTri(FDynamicMesh3& Mesh, int32 V0, int32 V1, int32 V2, int32 GroupID, int32 MaterialID = 0)
	{
		const int32 T0 = Mesh.AppendTriangle(V0, V1, V2, GroupID);
		if (T0 >= 0 && Mesh.HasAttributes() && Mesh.Attributes()->HasMaterialID())
		{
			Mesh.Attributes()->GetMaterialID()->SetValue(T0, MaterialID);
		}
	}

	static double PointToSegmentDist2D(const FVector2D& P, const FVector2D& A, const FVector2D& B, double& OutT)
	{
		const FVector2D AB = B - A;
		const double LenSq = AB.SizeSquared();
		if (LenSq <= KINDA_SMALL_NUMBER)
		{
			OutT = 0.0;
			return FVector2D::Distance(P, A);
		}
		OutT = FMath::Clamp(FVector2D::DotProduct(P - A, AB) / LenSq, 0.0, 1.0);
		return FVector2D::Distance(P, A + AB * OutT);
	}

	// Find the opposite group edge inside a 4-sided polygroup boundary
	static int32 FindOppositeQuadEdge(const FGroupTopology& Topology, int32 GroupID, int32 IncomingEdgeID)
	{
		const FGroupTopology::FGroup* Group = Topology.FindGroupByID(GroupID);
		if (!Group || Group->Boundaries.Num() == 0)
		{
			return IndexConstants::InvalidID;
		}
		const TArray<int32>& BndEdges = Group->Boundaries[0].GroupEdges;
		if (BndEdges.Num() != 4)
		{
			return IndexConstants::InvalidID;
		}
		const int32 Idx = BndEdges.IndexOfByKey(IncomingEdgeID);
		if (Idx == INDEX_NONE)
		{
			return IndexConstants::InvalidID;
		}
		return BndEdges[(Idx + 2) % 4];
	}

	static FVector3d EvalGroupEdgePoint(const FDynamicMesh3& Mesh, const FGroupTopology& Topology, int32 GroupEdgeID, double T)
	{
		const TArray<int32>& Verts = Topology.GetGroupEdgeVertices(GroupEdgeID);
		if (Verts.Num() == 0)
		{
			return FVector3d::Zero();
		}
		if (Verts.Num() == 1)
		{
			return Mesh.GetVertex(Verts[0]);
		}
		TArray<double> CumLen;
		CumLen.SetNum(Verts.Num());
		CumLen[0] = 0.0;
		double TotalLen = 0.0;
		for (int32 i = 1; i < Verts.Num(); ++i)
		{
			TotalLen += Distance(Mesh.GetVertex(Verts[i - 1]), Mesh.GetVertex(Verts[i]));
			CumLen[i] = TotalLen;
		}
		if (TotalLen <= KINDA_SMALL_NUMBER)
		{
			return Mesh.GetVertex(Verts[0]);
		}
		const double Target = FMath::Clamp(T, 0.0, 1.0) * TotalLen;
		for (int32 i = 1; i < Verts.Num(); ++i)
		{
			if (Target <= CumLen[i] || i == Verts.Num() - 1)
			{
				const double SegLen = FMath::Max(KINDA_SMALL_NUMBER, CumLen[i] - CumLen[i - 1]);
				const double LocalT = FMath::Clamp((Target - CumLen[i - 1]) / SegLen, 0.0, 1.0);
				return Lerp(Mesh.GetVertex(Verts[i - 1]), Mesh.GetVertex(Verts[i]), LocalT);
			}
		}
		return Mesh.GetVertex(Verts.Last());
	}

	// Decide topologically whether the opposite edge of a quad polygroup runs in the same direction as the incoming edge
	// (i.e. whether Span[0] of one edge is joined to Span[0] of the other through a side edge of the quad).
	// Falls back to comparing edge directions when the quad is degenerate.
	static bool AreOppositeQuadEdgesAligned(const FDynamicMesh3& Mesh, const FGroupTopology& Topology, int32 GroupID, int32 CurEdgeID, int32 OppEdgeID)
	{
		const TArray<int32>& VCur = Topology.GetGroupEdgeVertices(CurEdgeID);
		const TArray<int32>& VOpp = Topology.GetGroupEdgeVertices(OppEdgeID);
		if (VCur.Num() < 2 || VOpp.Num() < 2)
		{
			return true;
		}

		const FGroupTopology::FGroup* Group = Topology.FindGroupByID(GroupID);
		if (Group && Group->Boundaries.Num() > 0)
		{
			for (int32 SideEdgeID : Group->Boundaries[0].GroupEdges)
			{
				if (SideEdgeID == CurEdgeID || SideEdgeID == OppEdgeID)
				{
					continue;
				}
				const TArray<int32>& VSide = Topology.GetGroupEdgeVertices(SideEdgeID);
				if (VSide.Num() < 2)
				{
					continue;
				}
				const int32 S0 = VSide[0];
				const int32 S1 = VSide.Last();
				const bool bTouchesCurStart = (S0 == VCur[0] || S1 == VCur[0]);
				const bool bTouchesCurEnd = (S0 == VCur.Last() || S1 == VCur.Last());
				const bool bTouchesOppStart = (S0 == VOpp[0] || S1 == VOpp[0]);
				const bool bTouchesOppEnd = (S0 == VOpp.Last() || S1 == VOpp.Last());
				if (bTouchesCurStart != bTouchesCurEnd && bTouchesOppStart != bTouchesOppEnd)
				{
					return bTouchesCurStart == bTouchesOppStart;
				}
			}
		}

		const FVector3d DirCur = Mesh.GetVertex(VCur.Last()) - Mesh.GetVertex(VCur[0]);
		const FVector3d DirOpp = Mesh.GetVertex(VOpp.Last()) - Mesh.GetVertex(VOpp[0]);
		return DirCur.Dot(DirOpp) >= 0.0;
	}

	// Give freshly created triangles the material of the nearest pre-existing neighbour triangle. Flood-fills through the
	// new triangles so strips / fans / caps that only touch old geometry along their rim are fully covered.
	static void InheritMaterialFromNeighbours(FDynamicMesh3& Mesh, const TArray<int32>& NewTris)
	{
		if (NewTris.Num() == 0 || !Mesh.HasAttributes() || !Mesh.Attributes()->HasMaterialID())
		{
			return;
		}
		FDynamicMeshMaterialAttribute* MatAttr = Mesh.Attributes()->GetMaterialID();

		TSet<int32> Pending;
		for (int32 Tid : NewTris)
		{
			if (Mesh.IsTriangle(Tid))
			{
				Pending.Add(Tid);
			}
		}

		TArray<TPair<int32, int32>> Resolved;
		while (Pending.Num() > 0)
		{
			Resolved.Reset();
			for (int32 Tid : Pending)
			{
				const FIndex3i Nbrs = Mesh.GetTriNeighbourTris(Tid);
				const int32 TidGroup = Mesh.GetTriangleGroup(Tid);
				int32 SourceTid = IndexConstants::InvalidID;
				for (int32 j = 0; j < 3; ++j)
				{
					const int32 Nbr = Nbrs[j];
					if (Nbr != IndexConstants::InvalidID && !Pending.Contains(Nbr))
					{
						// Prefer an already resolved triangle of the same face over a different neighbouring face
						if (SourceTid == IndexConstants::InvalidID || Mesh.GetTriangleGroup(Nbr) == TidGroup)
						{
							SourceTid = Nbr;
						}
					}
				}
				if (SourceTid != IndexConstants::InvalidID)
				{
					Resolved.Add(TPair<int32, int32>(Tid, MatAttr->GetValue(SourceTid)));
				}
			}
			if (Resolved.Num() == 0)
			{
				break; // isolated island of new triangles: nothing to inherit from
			}
			for (const TPair<int32, int32>& R : Resolved)
			{
				MatAttr->SetValue(R.Key, R.Value);
				Pending.Remove(R.Key);
			}
		}
	}

	/**
	 * After a bevel:
	 *  - pieces of the bevel that lie flat in an existing face (the cut where a bevelled edge ends on another
	 *    face, e.g. a pillar standing on a floor) become part of that face again: same face, same material;
	 *  - nothing ends up bent (a bent face is a crease you can see but cannot select);
	 *  - the old faces keep their texture where it was;
	 *  - the new faces continue the texture of the face next to them, folded over the shared edge, so they
	 *    fill the place the bevel cut out of it instead of landing somewhere random in UV space.
	 */
	static void FinishBevel(FDynamicMesh3& Mesh, const TMap<int32, FAnvilUVFrame>& Frames, const TArray<int32>& NewTris, double UnitsPerUVTile)
	{
		FDynamicMeshMaterialAttribute* MatAttr = Mesh.Attributes()->GetMaterialID();

		// 1. Flat pieces go back into the old face they lie in (flood: a fan of pieces reaches the face through each other).
		TSet<int32> Pending;
		for (int32 Tid : NewTris)
		{
			if (Mesh.IsTriangle(Tid))
			{
				Pending.Add(Tid);
			}
		}
		bool bProgress = true;
		while (bProgress && Pending.Num() > 0)
		{
			bProgress = false;
			for (auto It = Pending.CreateIterator(); It; ++It)
			{
				const int32 Tid = *It;
				const FVector3d N = Mesh.GetTriNormal(Tid);
				const FIndex3i Nbrs = Mesh.GetTriNeighbourTris(Tid);
				for (int32 j = 0; j < 3; ++j)
				{
					const int32 Nbr = Nbrs[j];
					if (Nbr == IndexConstants::InvalidID || Pending.Contains(Nbr) || !Frames.Contains(Mesh.GetTriangleGroup(Nbr)))
					{
						continue;
					}
					if (Mesh.GetTriNormal(Nbr).Dot(N) > 0.99995)
					{
						Mesh.SetTriangleGroup(Tid, Mesh.GetTriangleGroup(Nbr));
						if (MatAttr)
						{
							MatAttr->SetValue(Tid, MatAttr->GetValue(Nbr));
						}
						It.RemoveCurrent();
						bProgress = true;
						break;
					}
				}
			}
		}

		// 2. The real new faces take the material of the faces they were cut from.
		InheritMaterialFromNeighbours(Mesh, Pending.Array());

		// 3. Nothing bent.
		TSet<int32> Touched;
		for (int32 Tid : NewTris)
		{
			if (Mesh.IsTriangle(Tid))
			{
				Touched.Add(Mesh.GetTriangleGroup(Tid));
				const FIndex3i Nbrs = Mesh.GetTriNeighbourTris(Tid);
				for (int32 j = 0; j < 3; ++j)
				{
					if (Nbrs[j] != IndexConstants::InvalidID)
					{
						Touched.Add(Mesh.GetTriangleGroup(Nbrs[j]));
					}
				}
			}
		}
		FAnvilMeshOps::SplitNonPlanarGroups(Mesh, Touched.Array());

		// 4. Old faces: texture stays put (this also covers the pieces merged back into them).
		TArray<int32> OldGroups;
		Frames.GetKeys(OldGroups);
		FAnvilMeshOps::ApplyUVFrames(Mesh, Frames, OldGroups, nullptr);

		// 5. New faces: continue the neighbours' texture over the shared edge.
		TSet<int32> FreshGroups;
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			if (!Frames.Contains(Mesh.GetTriangleGroup(Tid)))
			{
				FreshGroups.Add(Mesh.GetTriangleGroup(Tid));
			}
		}
		FAnvilMeshOps::WrapUVsFromNeighbours(Mesh, FreshGroups.Array(), Frames, UnitsPerUVTile, true);
	}

	// Split ONE polygroup along a plane. Only edges of that group's triangles are split. One of the resulting pieces keeps
	// GroupID, every other piece gets a freshly allocated group, and neighbouring faces keep their group IDs (they only gain
	// vertices on the shared border so the mesh stays manifold). Existing UVs / material IDs are preserved by the edge splits.
	// Returns false, leaving the mesh untouched, when the plane does not pass through the face.
	static bool SplitGroupByPlane(FDynamicMesh3& Mesh, int32 GroupID, const FVector3d& PlaneOrigin, const FVector3d& PlaneNormal, TArray<int32>* OutPieceGroups)
	{
		if (OutPieceGroups)
		{
			OutPieceGroups->Reset();
		}
		if (!Mesh.HasTriangleGroups())
		{
			return false;
		}

		constexpr double PlaneTol = 1e-4;
		auto SignedDist = [&](int32 Vid) -> double
		{
			return (Mesh.GetVertex(Vid) - PlaneOrigin).Dot(PlaneNormal);
		};

		// The face must have vertices strictly on both sides, otherwise there is nothing to split
		TSet<int32> GroupEdges;
		bool bAnyPositive = false;
		bool bAnyNegative = false;
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			if (Mesh.GetTriangleGroup(Tid) != GroupID)
			{
				continue;
			}
			const FIndex3i TriE = Mesh.GetTriEdges(Tid);
			GroupEdges.Add(TriE.A);
			GroupEdges.Add(TriE.B);
			GroupEdges.Add(TriE.C);
			const FIndex3i TriV = Mesh.GetTriangle(Tid);
			for (int32 j = 0; j < 3; ++j)
			{
				const double D = SignedDist(TriV[j]);
				bAnyPositive |= (D > PlaneTol);
				bAnyNegative |= (D < -PlaneTol);
			}
		}
		if (!bAnyPositive || !bAnyNegative)
		{
			return false;
		}

		{
			FMeshPlaneCut Cutter(&Mesh, PlaneOrigin, PlaneNormal);
			Cutter.EdgeFilterFunc = [&GroupEdges](int32 Eid) { return GroupEdges.Contains(Eid); };
			// Group assignment is done below so that only this face is re-grouped
			Cutter.SplitEdgesOnly(false, nullptr);
		}

		auto OppositeVertexDist = [&](int32 Tid, const FIndex2i& EdgeV) -> double
		{
			const FIndex3i TriV = Mesh.GetTriangle(Tid);
			for (int32 j = 0; j < 3; ++j)
			{
				if (TriV[j] != EdgeV.A && TriV[j] != EdgeV.B)
				{
					return SignedDist(TriV[j]);
				}
			}
			return 0.0;
		};

		// Edges inside the face that lie on the plane and separate its two sides
		auto CollectCutEdges = [&](TSet<int32>& OutEdges)
		{
			OutEdges.Reset();
			for (int32 Tid : Mesh.TriangleIndicesItr())
			{
				if (Mesh.GetTriangleGroup(Tid) != GroupID)
				{
					continue;
				}
				const FIndex3i TriE = Mesh.GetTriEdges(Tid);
				for (int32 j = 0; j < 3; ++j)
				{
					const int32 Eid = TriE[j];
					if (OutEdges.Contains(Eid))
					{
						continue;
					}
					const FIndex2i EdgeT = Mesh.GetEdgeT(Eid);
					if (EdgeT.B == IndexConstants::InvalidID ||
						Mesh.GetTriangleGroup(EdgeT.A) != GroupID ||
						Mesh.GetTriangleGroup(EdgeT.B) != GroupID)
					{
						continue;
					}
					const FIndex2i EdgeV = Mesh.GetEdgeV(Eid);
					if (FMath::Abs(SignedDist(EdgeV.A)) > PlaneTol || FMath::Abs(SignedDist(EdgeV.B)) > PlaneTol)
					{
						continue;
					}
					if (OppositeVertexDist(EdgeT.A, EdgeV) * OppositeVertexDist(EdgeT.B, EdgeV) <= 0.0)
					{
						OutEdges.Add(Eid);
					}
				}
			}
		};

		TSet<int32> CutEdges;
		CollectCutEdges(CutEdges);
		if (CutEdges.Num() == 0)
		{
			return false;
		}

		// Remove the redundant vertices the split leaves along the cut line (e.g. where it crossed a triangulation diagonal).
		// The simplifier refuses anything that would change the shape, UVs or groups, and at this point both sides still
		// share GroupID, which is exactly what lets it clean up the interior of the face.
		{
			FLocalPlanarSimplify::CollapseDegenerateEdges(Mesh, CutEdges);
			FLocalPlanarSimplify Simplifier;
			Simplifier.SimplifyAlongEdges(Mesh, CutEdges);
			CollectCutEdges(CutEdges);
		}

		// Flood-fill the face's triangles without crossing the cut line
		TMap<int32, int32> TriToPiece;
		TArray<int32> Stack;
		int32 NumPieces = 0;
		for (int32 SeedTid : Mesh.TriangleIndicesItr())
		{
			if (Mesh.GetTriangleGroup(SeedTid) != GroupID || TriToPiece.Contains(SeedTid))
			{
				continue;
			}
			const int32 Piece = NumPieces++;
			TriToPiece.Add(SeedTid, Piece);
			Stack.Reset();
			Stack.Add(SeedTid);
			while (Stack.Num() > 0)
			{
				const int32 Tid = Stack.Pop(EAllowShrinking::No);
				const FIndex3i TriE = Mesh.GetTriEdges(Tid);
				for (int32 j = 0; j < 3; ++j)
				{
					if (CutEdges.Contains(TriE[j]))
					{
						continue;
					}
					const FIndex2i EdgeT = Mesh.GetEdgeT(TriE[j]);
					const int32 Nbr = (EdgeT.A == Tid) ? EdgeT.B : EdgeT.A;
					if (Nbr == IndexConstants::InvalidID || Mesh.GetTriangleGroup(Nbr) != GroupID || TriToPiece.Contains(Nbr))
					{
						continue;
					}
					TriToPiece.Add(Nbr, Piece);
					Stack.Add(Nbr);
				}
			}
		}

		if (NumPieces < 2)
		{
			return false;
		}

		TArray<int32> PieceGroups;
		PieceGroups.SetNum(NumPieces);
		PieceGroups[0] = GroupID;
		for (int32 i = 1; i < NumPieces; ++i)
		{
			PieceGroups[i] = Mesh.AllocateTriangleGroup();
		}
		for (const TPair<int32, int32>& Pair : TriToPiece)
		{
			if (Pair.Value > 0)
			{
				Mesh.SetTriangleGroup(Pair.Key, PieceGroups[Pair.Value]);
			}
		}

		if (OutPieceGroups)
		{
			*OutPieceGroups = MoveTemp(PieceGroups);
		}
		return true;
	}

	// Cut one polygroup along the line through P0 / P1 (lying in the face). See SplitGroupByPlane for the group semantics.
	static bool CutGroupAlongSegment(FDynamicMesh3& Mesh, int32 GroupID, const FVector3d& P0, const FVector3d& P1, TArray<int32>* OutPieceGroups)
	{
		if (OutPieceGroups)
		{
			OutPieceGroups->Reset();
		}

		FVector3d SegDir = P1 - P0;
		if (SegDir.Length() < 0.1)
		{
			return false;
		}
		SegDir.Normalize();

		TArray<int32> GroupTris;
		FAnvilMeshOps::CollectTrianglesForGroups(Mesh, { GroupID }, GroupTris);
		if (GroupTris.Num() == 0)
		{
			return false;
		}

		const FVector3d FaceNormal = FAnvilMeshOps::ComputeGroupAverageNormal(Mesh, GroupTris);
		FVector3d CutNormal = FaceNormal.Cross(SegDir);
		if (!CutNormal.Normalize())
		{
			return false;
		}

		return SplitGroupByPlane(Mesh, GroupID, P0, CutNormal, OutPieceGroups);
	}

	// Ordered vertex loop (including mid-edge vertices) around the first boundary of a polygroup
	static bool GetGroupBoundaryVertexLoop(const FGroupTopology& Topology, const FGroupTopology::FGroup& Group, TArray<int32>& OutVerts)
	{
		OutVerts.Reset();
		if (Group.Boundaries.Num() == 0)
		{
			return false;
		}
		const TArray<int32>& BndEdges = Group.Boundaries[0].GroupEdges;
		if (BndEdges.Num() == 0)
		{
			return false;
		}

		if (BndEdges.Num() == 1)
		{
			// Corner-less closed loop
			if (!Topology.Edges.IsValidIndex(BndEdges[0]))
			{
				return false;
			}
			OutVerts = Topology.GetGroupEdgeVertices(BndEdges[0]);
			if (OutVerts.Num() > 1 && OutVerts[0] == OutVerts.Last())
			{
				OutVerts.Pop(EAllowShrinking::No);
			}
			return OutVerts.Num() >= 3;
		}

		int32 Cur = IndexConstants::InvalidID;
		for (int32 i = 0; i < BndEdges.Num(); ++i)
		{
			if (!Topology.Edges.IsValidIndex(BndEdges[i]))
			{
				return false;
			}
			const TArray<int32>& V = Topology.GetGroupEdgeVertices(BndEdges[i]);
			if (V.Num() < 2)
			{
				return false;
			}

			bool bForward = true;
			if (i == 0)
			{
				// Edge 0 must END on a vertex it shares with edge 1
				if (!Topology.Edges.IsValidIndex(BndEdges[1]))
				{
					return false;
				}
				const TArray<int32>& Next = Topology.GetGroupEdgeVertices(BndEdges[1]);
				if (Next.Num() < 2)
				{
					return false;
				}
				if (V.Last() == Next[0] || V.Last() == Next.Last())
				{
					bForward = true;
				}
				else if (V[0] == Next[0] || V[0] == Next.Last())
				{
					bForward = false;
				}
				else
				{
					return false;
				}
			}
			else if (V[0] == Cur)
			{
				bForward = true;
			}
			else if (V.Last() == Cur)
			{
				bForward = false;
			}
			else
			{
				return false;
			}

			if (bForward)
			{
				for (int32 k = 0; k < V.Num() - 1; ++k)
				{
					OutVerts.Add(V[k]);
				}
				Cur = V.Last();
			}
			else
			{
				for (int32 k = V.Num() - 1; k > 0; --k)
				{
					OutVerts.Add(V[k]);
				}
				Cur = V[0];
			}
		}
		return OutVerts.Num() >= 3;
	}
}

// =========================================================================
// Shared Helpers
// =========================================================================

void FAnvilMeshOps::CollectTrianglesForGroups(const FDynamicMesh3& Mesh, const TArray<int32>& GroupIDs, TArray<int32>& OutTriangles)
{
	OutTriangles.Reset();
	if (GroupIDs.Num() == 0)
	{
		return;
	}
	TSet<int32> GroupSet(GroupIDs);
	for (int32 Tid : Mesh.TriangleIndicesItr())
	{
		if (GroupSet.Contains(Mesh.GetTriangleGroup(Tid)))
		{
			OutTriangles.Add(Tid);
		}
	}
}

FVector3d FAnvilMeshOps::ComputeGroupAverageNormal(const FDynamicMesh3& Mesh, const TArray<int32>& GroupTris)
{
	FVector3d Sum = FVector3d::Zero();
	for (int32 Tid : GroupTris)
	{
		if (Mesh.IsTriangle(Tid))
		{
			Sum += Mesh.GetTriNormal(Tid) * Mesh.GetTriArea(Tid);
		}
	}
	if (!Sum.Normalize())
	{
		return FVector3d::UnitZ();
	}
	return Sum;
}

FVector3d FAnvilMeshOps::ComputeGroupCentroid(const FDynamicMesh3& Mesh, const TArray<int32>& GroupTris)
{
	FVector3d Sum = FVector3d::Zero();
	double TotalArea = 0.0;
	for (int32 Tid : GroupTris)
	{
		if (Mesh.IsTriangle(Tid))
		{
			const double Area = FMath::Max(KINDA_SMALL_NUMBER, Mesh.GetTriArea(Tid));
			Sum += Mesh.GetTriCentroid(Tid) * Area;
			TotalArea += Area;
		}
	}
	return (TotalArea > KINDA_SMALL_NUMBER) ? (Sum / TotalArea) : FVector3d::Zero();
}

// =========================================================================
// Primitive Builders
// =========================================================================

void FAnvilMeshOps::BuildBox(FDynamicMesh3& OutMesh, const FVector3d& InMin, const FVector3d& InMax, double UnitsPerUVTile)
{
	OutMesh.Clear();
	AAnvilMeshActor::EnsureMeshAttributes(OutMesh);

	const FVector3d Min(FMath::Min(InMin.X, InMax.X), FMath::Min(InMin.Y, InMax.Y), FMath::Min(InMin.Z, InMax.Z));
	const FVector3d Max(FMath::Max(InMin.X, InMax.X), FMath::Max(InMin.Y, InMax.Y), FMath::Max(InMin.Z, InMax.Z));

	// 8 corners (UE left-handed Z-up; outward winding is CW when viewed from outside -> wait: FDynamicMesh3 uses CCW in RH / CW in UE LH:
	// Verify: (V1-V0)x(V2-V0) in UE's CrossProduct is left-handed, and FDynamicMesh3::GetTriNormal uses (B-A)x(C-A) = RH cross = outward for CCW in RH = CW in UE LH.
	// Let's check: top face at Z=Max: V4(MinX,MinY,MaxZ), V5(MaxX,MinY,MaxZ), V6(MaxX,MaxY,MaxZ), V7(MinX,MaxY,MaxZ).
	// In GeometryCore (RH Cross): (V5-V4)=(+X), (V6-V4)=(+X,+Y) -> (+X) x (+Y) = +Z!
	// Wait: UE::Geometry::Cross uses right-handed cross, and UE renderer expects FrontFace = CW in LH = CCW in RH (same normal direction as Cross(V1-V0, V2-V0) in FDynamicMesh3?
	// Let's double check: in GeometryCore DynamicMesh3::GetTriNormal:
	//   Normal = VectorUtil::Normal(V0, V1, V2) = Normalized((V2 - V0).Cross(V1 - V0)) in UE!
	// YES! UE::Geometry::VectorUtil::Normal(A,B,C) computes (C-A)x(B-A) (left-handed outward) so CW triangles in UE have outward normal!
	// Let's verify: Top face (Z=Max): A=(MinX,MinY), B=(MinX,MaxY), C=(MaxX,MaxY):
	//   C-A = (+X, +Y, 0), B-A = (0, +Y, 0). (C-A)x(B-A) = (0, 0, +XY) = +Z!
	const int32 V0 = OutMesh.AppendVertex(FVector3d(Min.X, Min.Y, Min.Z));
	const int32 V1 = OutMesh.AppendVertex(FVector3d(Max.X, Min.Y, Min.Z));
	const int32 V2 = OutMesh.AppendVertex(FVector3d(Max.X, Max.Y, Min.Z));
	const int32 V3 = OutMesh.AppendVertex(FVector3d(Min.X, Max.Y, Min.Z));

	const int32 V4 = OutMesh.AppendVertex(FVector3d(Min.X, Min.Y, Max.Z));
	const int32 V5 = OutMesh.AppendVertex(FVector3d(Max.X, Min.Y, Max.Z));
	const int32 V6 = OutMesh.AppendVertex(FVector3d(Max.X, Max.Y, Max.Z));
	const int32 V7 = OutMesh.AppendVertex(FVector3d(Min.X, Max.Y, Max.Z));

	// Outward faces (UE LH winding so GetTriNormal points outward!)
	AnvilMeshInternal::AppendQuad(OutMesh, V4, V7, V6, V5, 1); // +Z Top
	AnvilMeshInternal::AppendQuad(OutMesh, V0, V1, V2, V3, 2); // -Z Bottom
	AnvilMeshInternal::AppendQuad(OutMesh, V1, V5, V6, V2, 3); // +X Front
	AnvilMeshInternal::AppendQuad(OutMesh, V3, V7, V4, V0, 4); // -X Back
	AnvilMeshInternal::AppendQuad(OutMesh, V2, V6, V7, V3, 5); // +Y Right
	AnvilMeshInternal::AppendQuad(OutMesh, V0, V4, V5, V1, 6); // -Y Left

	ApplyBoxPlanarUVs(OutMesh, nullptr, UnitsPerUVTile, FTransform::Identity, false);
}

void FAnvilMeshOps::BuildCylinder(FDynamicMesh3& OutMesh, double Radius, double Height, int32 Sides, double UnitsPerUVTile)
{
	OutMesh.Clear();
	AAnvilMeshActor::EnsureMeshAttributes(OutMesh);

	Sides = FMath::Clamp(Sides, 3, 64);
	Radius = FMath::Max(1.0, Radius);
	Height = FMath::Max(1.0, Height);

	TArray<int32> BotRing, TopRing;
	BotRing.Reserve(Sides);
	TopRing.Reserve(Sides);

	for (int32 i = 0; i < Sides; ++i)
	{
		const double Angle = (2.0 * UE_DOUBLE_PI * i) / Sides;
		const double X = FMath::Cos(Angle) * Radius;
		const double Y = FMath::Sin(Angle) * Radius;
		BotRing.Add(OutMesh.AppendVertex(FVector3d(X, Y, 0.0)));
		TopRing.Add(OutMesh.AppendVertex(FVector3d(X, Y, Height)));
	}

	const int32 BotCenter = OutMesh.AppendVertex(FVector3d(0.0, 0.0, 0.0));
	const int32 TopCenter = OutMesh.AppendVertex(FVector3d(0.0, 0.0, Height));

	int32 NextGroup = 1;
	const int32 TopGroup = NextGroup++;
	const int32 BotGroup = NextGroup++;

	for (int32 i = 0; i < Sides; ++i)
	{
		const int32 Next = (i + 1) % Sides;
		// Side quad (each side gets its own polygroup so Follow Quads / Square UV / Face extrude work cleanly!)
		AnvilMeshInternal::AppendQuad(OutMesh, BotRing[i], TopRing[i], TopRing[Next], BotRing[Next], NextGroup++);
		// Top cap (+Z)
		AnvilMeshInternal::AppendTri(OutMesh, TopCenter, TopRing[Next], TopRing[i], TopGroup);
		// Bottom cap (-Z)
		AnvilMeshInternal::AppendTri(OutMesh, BotCenter, BotRing[i], BotRing[Next], BotGroup);
	}

	ApplyBoxPlanarUVs(OutMesh, nullptr, UnitsPerUVTile, FTransform::Identity, false);
}

void FAnvilMeshOps::BuildStairs(FDynamicMesh3& OutMesh, double Width, double Depth, double Height, int32 NumSteps, double UnitsPerUVTile)
{
	OutMesh.Clear();
	AAnvilMeshActor::EnsureMeshAttributes(OutMesh);

	NumSteps = FMath::Clamp(NumSteps, 1, 64);
	Width = FMath::Max(4.0, Width);
	Depth = FMath::Max(4.0, Depth);
	Height = FMath::Max(4.0, Height);

	const double HalfW = Width * 0.5;
	const double StepD = Depth / NumSteps;
	const double StepH = Height / NumSteps;

	// Build solid stair steps cleanly sharing boundary vertices (zero internal faces, completely manifold!)
	// Profile vertices on left (-HalfW) and right (+HalfW)
	TArray<int32> LeftProfile, RightProfile;

	// Bottom-front -> step risers & treads -> top-back -> bottom-back
	auto AddPair = [&](double X, double Z)
	{
		LeftProfile.Add(OutMesh.AppendVertex(FVector3d(X, -HalfW, Z)));
		RightProfile.Add(OutMesh.AppendVertex(FVector3d(X, HalfW, Z)));
	};

	AddPair(0.0, 0.0);
	for (int32 s = 0; s < NumSteps; ++s)
	{
		const double X0 = s * StepD;
		const double X1 = (s + 1) * StepD;
		const double ZTop = (s + 1) * StepH;
		AddPair(X0, ZTop);
		AddPair(X1, ZTop);
	}
	AddPair(Depth, 0.0);

	int32 NextGroup = 1;
	const int32 NumProfile = LeftProfile.Num();

	// Outer perimeter quads (risers, treads, back wall, bottom) - outward normals in UE LH winding
	for (int32 i = 0; i < NumProfile; ++i)
	{
		const int32 Next = (i + 1) % NumProfile;
		AnvilMeshInternal::AppendQuad(OutMesh, LeftProfile[Next], LeftProfile[i], RightProfile[i], RightProfile[Next], NextGroup++);
	}

	// Left & right stair side walls (triangulated into step vertical strips so completely clean & planar)
	const int32 LeftWallGroup = NextGroup++;
	const int32 RightWallGroup = NextGroup++;

	// Add bottom vertices along step columns for clean quad side strips
	TArray<int32> LeftBotCols, RightBotCols;
	LeftBotCols.Add(LeftProfile[0]);
	RightBotCols.Add(RightProfile[0]);
	for (int32 s = 1; s < NumSteps; ++s)
	{
		LeftBotCols.Add(OutMesh.AppendVertex(FVector3d(s * StepD, -HalfW, 0.0)));
		RightBotCols.Add(OutMesh.AppendVertex(FVector3d(s * StepD, HalfW, 0.0)));
	}
	LeftBotCols.Add(LeftProfile.Last());
	RightBotCols.Add(RightProfile.Last());

	// Rebuild bottom face using bottom column segments so there are zero T-junctions!
	// First remove the single bottom quad we added at i = NumProfile - 1
	{
		TArray<int32> BotTrisToRemove;
		const int32 BotGrp = NextGroup - 3; // last perimeter group
		for (int32 Tid : OutMesh.TriangleIndicesItr())
		{
			if (OutMesh.GetTriangleGroup(Tid) == BotGrp)
			{
				BotTrisToRemove.Add(Tid);
			}
		}
		for (int32 Tid : BotTrisToRemove)
		{
			OutMesh.RemoveTriangle(Tid, false);
		}
		for (int32 s = 0; s < NumSteps; ++s)
		{
			AnvilMeshInternal::AppendQuad(OutMesh, LeftBotCols[s], LeftBotCols[s + 1], RightBotCols[s + 1], RightBotCols[s], BotGrp);
		}
	}

	// Now fill each step column on Left (-Y) and Right (+Y) as a clean quad + inner vertical step seam
	for (int32 s = 0; s < NumSteps; ++s)
	{
		const int32 TopFrontIdx = 1 + s * 2;
		const int32 TopBackIdx = 2 + s * 2;
		if (s == 0)
		{
			// Left (-Y) face outward normal -Y
			AnvilMeshInternal::AppendQuad(OutMesh, LeftBotCols[s], LeftProfile[TopFrontIdx], LeftProfile[TopBackIdx], LeftBotCols[s + 1], LeftWallGroup);
			// Right (+Y) face outward normal +Y
			AnvilMeshInternal::AppendQuad(OutMesh, RightBotCols[s + 1], RightProfile[TopBackIdx], RightProfile[TopFrontIdx], RightBotCols[s], RightWallGroup);
		}
		else
		{
			// The front seam of this column carries the previous tread's back vertex (same X, lower Z). It has to be part of
			// this column's triangulation, otherwise the seam is a T-junction and the side walls are not stitched to the risers.
			const int32 PrevTopBackIdx = s * 2;
			// Left (-Y)
			AnvilMeshInternal::AppendTri(OutMesh, LeftBotCols[s], LeftProfile[PrevTopBackIdx], LeftProfile[TopBackIdx], LeftWallGroup);
			AnvilMeshInternal::AppendTri(OutMesh, LeftProfile[PrevTopBackIdx], LeftProfile[TopFrontIdx], LeftProfile[TopBackIdx], LeftWallGroup);
			AnvilMeshInternal::AppendTri(OutMesh, LeftBotCols[s], LeftProfile[TopBackIdx], LeftBotCols[s + 1], LeftWallGroup);
			// Right (+Y), mirrored winding
			AnvilMeshInternal::AppendTri(OutMesh, RightProfile[TopBackIdx], RightProfile[PrevTopBackIdx], RightBotCols[s], RightWallGroup);
			AnvilMeshInternal::AppendTri(OutMesh, RightProfile[TopBackIdx], RightProfile[TopFrontIdx], RightProfile[PrevTopBackIdx], RightWallGroup);
			AnvilMeshInternal::AppendTri(OutMesh, RightBotCols[s + 1], RightProfile[TopBackIdx], RightBotCols[s], RightWallGroup);
		}
	}

	ApplyBoxPlanarUVs(OutMesh, nullptr, UnitsPerUVTile, FTransform::Identity, false);
}

void FAnvilMeshOps::BuildWedge(FDynamicMesh3& OutMesh, double Width, double Depth, double Height, double UnitsPerUVTile)
{
	OutMesh.Clear();
	AAnvilMeshActor::EnsureMeshAttributes(OutMesh);

	const double HX = FMath::Max(2.0, Depth) * 0.5;
	const double HY = FMath::Max(2.0, Width) * 0.5;
	const double H = FMath::Max(2.0, Height);

	const int32 V0 = OutMesh.AppendVertex(FVector3d(-HX, -HY, 0.0));
	const int32 V1 = OutMesh.AppendVertex(FVector3d(HX, -HY, 0.0));
	const int32 V2 = OutMesh.AppendVertex(FVector3d(HX, HY, 0.0));
	const int32 V3 = OutMesh.AppendVertex(FVector3d(-HX, HY, 0.0));
	const int32 V4 = OutMesh.AppendVertex(FVector3d(HX, -HY, H));
	const int32 V5 = OutMesh.AppendVertex(FVector3d(HX, HY, H));

	AnvilMeshInternal::AppendQuad(OutMesh, V0, V1, V2, V3, 1); // Bottom
	AnvilMeshInternal::AppendQuad(OutMesh, V1, V4, V5, V2, 2); // Back (+X)
	AnvilMeshInternal::AppendQuad(OutMesh, V0, V3, V5, V4, 3); // Slope
	AnvilMeshInternal::AppendTri(OutMesh, V0, V4, V1, 4);      // Left (-Y)
	AnvilMeshInternal::AppendTri(OutMesh, V3, V2, V5, 5);      // Right (+Y)

	ApplyBoxPlanarUVs(OutMesh, nullptr, UnitsPerUVTile, FTransform::Identity, false);
}

void FAnvilMeshOps::BuildArch(FDynamicMesh3& OutMesh, double Width, double Depth, double Height, double Thickness, int32 Segments, double UnitsPerUVTile)
{
	OutMesh.Clear();
	AAnvilMeshActor::EnsureMeshAttributes(OutMesh);

	Segments = FMath::Clamp(Segments, 3, 48);
	const double OuterR = FMath::Max(16.0, Width * 0.5);
	const double InnerR = FMath::Clamp(OuterR - FMath::Max(4.0, Thickness), 4.0, OuterR - 4.0);
	const double HalfD = FMath::Max(4.0, Depth) * 0.5;
	const double ScaleZ = FMath::Max(0.2, Height / OuterR);

	TArray<int32> InFront, InBack, OutFront, OutBack;
	for (int32 i = 0; i <= Segments; ++i)
	{
		const double Angle = (UE_DOUBLE_PI * i) / Segments; // 0 .. PI
		const double C = FMath::Cos(Angle);
		const double S = FMath::Sin(Angle) * ScaleZ;

		InFront.Add(OutMesh.AppendVertex(FVector3d(HalfD, C * InnerR, S * InnerR)));
		InBack.Add(OutMesh.AppendVertex(FVector3d(-HalfD, C * InnerR, S * InnerR)));
		OutFront.Add(OutMesh.AppendVertex(FVector3d(HalfD, C * OuterR, S * OuterR)));
		OutBack.Add(OutMesh.AppendVertex(FVector3d(-HalfD, C * OuterR, S * OuterR)));
	}

	int32 NextGroup = 1;
	for (int32 i = 0; i < Segments; ++i)
	{
		// Outer curve quad
		AnvilMeshInternal::AppendQuad(OutMesh, OutFront[i], OutFront[i + 1], OutBack[i + 1], OutBack[i], NextGroup++);
		// Inner curve quad
		AnvilMeshInternal::AppendQuad(OutMesh, InBack[i], InBack[i + 1], InFront[i + 1], InFront[i], NextGroup++);
		// Front (+X) quad (outward +X normal)
		AnvilMeshInternal::AppendQuad(OutMesh, OutFront[i], InFront[i], InFront[i + 1], OutFront[i + 1], NextGroup++);
		// Back (-X) quad (outward -X normal)
		AnvilMeshInternal::AppendQuad(OutMesh, InBack[i], OutBack[i], OutBack[i + 1], InBack[i + 1], NextGroup++);
	}

	// End caps at angle 0 and angle PI
	AnvilMeshInternal::AppendQuad(OutMesh, InFront[0], OutFront[0], OutBack[0], InBack[0], NextGroup++);
	AnvilMeshInternal::AppendQuad(OutMesh, OutFront[Segments], InFront[Segments], InBack[Segments], OutBack[Segments], NextGroup++);

	ApplyBoxPlanarUVs(OutMesh, nullptr, UnitsPerUVTile, FTransform::Identity, false);
}

void FAnvilMeshOps::BuildSphere(FDynamicMesh3& OutMesh, double Radius, int32 Slices, int32 Stacks, double UnitsPerUVTile)
{
	OutMesh.Clear();
	AAnvilMeshActor::EnsureMeshAttributes(OutMesh);

	Slices = FMath::Clamp(Slices, 6, 48);
	Stacks = FMath::Clamp(Stacks, 4, 32);
	Radius = FMath::Max(4.0, Radius);

	const int32 TopV = OutMesh.AppendVertex(FVector3d(0.0, 0.0, Radius * 2.0));
	const int32 BotV = OutMesh.AppendVertex(FVector3d(0.0, 0.0, 0.0));

	TArray<TArray<int32>> Rings;
	Rings.SetNum(Stacks - 1);
	for (int32 st = 1; st < Stacks; ++st)
	{
		const double Phi = (UE_DOUBLE_PI * st) / Stacks;
		const double Z = Radius + FMath::Cos(Phi) * Radius;
		const double RingR = FMath::Sin(Phi) * Radius;
		Rings[st - 1].Reserve(Slices);
		for (int32 sl = 0; sl < Slices; ++sl)
		{
			const double Theta = (2.0 * UE_DOUBLE_PI * sl) / Slices;
			Rings[st - 1].Add(OutMesh.AppendVertex(FVector3d(FMath::Cos(Theta) * RingR, FMath::Sin(Theta) * RingR, Z)));
		}
	}

	int32 NextGroup = 1;
	for (int32 sl = 0; sl < Slices; ++sl)
	{
		const int32 Next = (sl + 1) % Slices;
		AnvilMeshInternal::AppendTri(OutMesh, TopV, Rings[0][Next], Rings[0][sl], NextGroup++);
	}
	for (int32 r = 0; r < Rings.Num() - 1; ++r)
	{
		for (int32 sl = 0; sl < Slices; ++sl)
		{
			const int32 Next = (sl + 1) % Slices;
			AnvilMeshInternal::AppendQuad(OutMesh, Rings[r][sl], Rings[r][Next], Rings[r + 1][Next], Rings[r + 1][sl], NextGroup++);
		}
	}
	const int32 LastRing = Rings.Num() - 1;
	for (int32 sl = 0; sl < Slices; ++sl)
	{
		const int32 Next = (sl + 1) % Slices;
		AnvilMeshInternal::AppendTri(OutMesh, BotV, Rings[LastRing][sl], Rings[LastRing][Next], NextGroup++);
	}

	ApplyBoxPlanarUVs(OutMesh, nullptr, UnitsPerUVTile, FTransform::Identity, false);
}

// =========================================================================
// Ray Picking & Selection Queries
// =========================================================================

bool FAnvilMeshOps::PickFace(
	const FDynamicMesh3& Mesh,
	const FGroupTopology& Topology,
	const FTransform& ActorTransform,
	const FRay& WorldRay,
	bool bHitBackfaces,
	int32& OutGroupID,
	double& OutHitDist,
	FVector& OutHitWorldPos,
	FVector& OutHitWorldNormal)
{
	const FVector LocalOrigin = ActorTransform.InverseTransformPosition(WorldRay.Origin);
	const FVector LocalDir = ActorTransform.InverseTransformVector(WorldRay.Direction).GetSafeNormal();
	const FRay3d LocalRay{ FVector3d(LocalOrigin), FVector3d(LocalDir) };

	double BestDist = TNumericLimits<double>::Max();
	int32 BestTid = IndexConstants::InvalidID;

	for (int32 Tid : Mesh.TriangleIndicesItr())
	{
		FVector3d A, B, C;
		Mesh.GetTriVertices(Tid, A, B, C);

		// Moller-Trumbore ray-triangle intersection
		const FVector3d E1 = B - A;
		const FVector3d E2 = C - A;
		const FVector3d H = LocalRay.Direction.Cross(E2);
		const double Det = E1.Dot(H);

		if (FMath::Abs(Det) < 1e-8)
		{
			continue;
		}
		if (!bHitBackfaces)
		{
			const FVector3d TriN = Mesh.GetTriNormal(Tid);
			if (TriN.Dot(LocalRay.Direction) > 0.0)
			{
				continue;
			}
		}

		const double InvDet = 1.0 / Det;
		const FVector3d S = LocalRay.Origin - A;
		const double U = InvDet * S.Dot(H);
		if (U < -1e-5 || U > 1.0 + 1e-5)
		{
			continue;
		}
		const FVector3d Q = S.Cross(E1);
		const double V = InvDet * LocalRay.Direction.Dot(Q);
		if (V < -1e-5 || U + V > 1.0 + 1e-5)
		{
			continue;
		}
		const double T = InvDet * E2.Dot(Q);
		if (T > 1e-4 && T < BestDist)
		{
			BestDist = T;
			BestTid = Tid;
		}
	}

	if (BestTid == IndexConstants::InvalidID)
	{
		return false;
	}

	const FVector3d LocalHit = LocalRay.PointAt(BestDist);
	OutGroupID = Mesh.GetTriangleGroup(BestTid);
	OutHitWorldPos = ActorTransform.TransformPosition(FVector(LocalHit));
	// Normals transform by the inverse-transpose, which matters for non-uniformly scaled actors
	OutHitWorldNormal = VectorUtil::TransformNormal(ActorTransform, FVector(Mesh.GetTriNormal(BestTid))).GetSafeNormal();
	OutHitDist = FVector::Distance(WorldRay.Origin, OutHitWorldPos);
	return true;
}

bool FAnvilMeshOps::PickEdge(
	const FDynamicMesh3& Mesh,
	const FGroupTopology& Topology,
	const FTransform& ActorTransform,
	const FSceneView* View,
	const FVector2D& MousePos,
	double MaxPixelDist,
	bool bHitBackfaces,
	int32& OutGroupEdgeID,
	double& OutEdgeT,
	FVector& OutWorldPoint)
{
	if (!View)
	{
		return false;
	}

	FVector RayOrigin, RayDir;
	View->DeprojectFVector2D(MousePos, RayOrigin, RayDir);
	RayDir = RayDir.GetSafeNormal();

	// Optional depth check via face raycast if not hitting backfaces. Depths are measured along the mouse ray (the same ray
	// the face pick uses) so the comparison also holds in orthographic viewports, where the view origin is meaningless.
	double SurfaceDepthLimit = TNumericLimits<double>::Max();
	if (!bHitBackfaces)
	{
		int32 HitG = IndexConstants::InvalidID;
		double HitDist = 0.0;
		FVector HitPos, HitN;
		if (PickFace(Mesh, Topology, ActorTransform, FRay(RayOrigin, RayDir), false, HitG, HitDist, HitPos, HitN))
		{
			SurfaceDepthLimit = HitDist + 15.0; // slight bias so silhouette edges remain easy to pick
		}
	}

	double BestScore = MaxPixelDist;
	int32 BestEdgeID = IndexConstants::InvalidID;
	double BestEdgeT = 0.5;
	FVector BestWorldPt = FVector::ZeroVector;

	// Smallest clip-space W (view depth in perspective, constant 1 in ortho) a point may have to be projected
	constexpr double MinClipW = 0.1;

	for (int32 EdgeID = 0; EdgeID < Topology.Edges.Num(); ++EdgeID)
	{
		const TArray<int32>& Verts = Topology.Edges[EdgeID].Span.Vertices;
		if (Verts.Num() < 2)
		{
			continue;
		}

		// Compute cumulative arc length for accurate T
		double TotalLen = 0.0;
		TArray<double> CumLen;
		CumLen.SetNum(Verts.Num());
		CumLen[0] = 0.0;
		for (int32 k = 1; k < Verts.Num(); ++k)
		{
			TotalLen += Distance(Mesh.GetVertex(Verts[k - 1]), Mesh.GetVertex(Verts[k]));
			CumLen[k] = TotalLen;
		}

		for (int32 k = 0; k < Verts.Num() - 1; ++k)
		{
			const FVector WA = ActorTransform.TransformPosition(FVector(Mesh.GetVertex(Verts[k])));
			const FVector WB = ActorTransform.TransformPosition(FVector(Mesh.GetVertex(Verts[k + 1])));

			// Clip the segment against the camera plane. FSceneView::WorldToPixel happily projects points BEHIND the camera
			// (mirrored), and level geometry routinely has edges that start in front of the camera and end behind it.
			const double WClipA = View->WorldToScreen(WA).W;
			const double WClipB = View->WorldToScreen(WB).W;
			if (WClipA < MinClipW && WClipB < MinClipW)
			{
				continue;
			}
			double VisT0 = 0.0;
			double VisT1 = 1.0;
			if (WClipA < MinClipW)
			{
				VisT0 = (MinClipW - WClipA) / (WClipB - WClipA);
			}
			else if (WClipB < MinClipW)
			{
				VisT1 = (MinClipW - WClipA) / (WClipB - WClipA);
			}
			const FVector VA = FMath::Lerp(WA, WB, VisT0);
			const FVector VB = FMath::Lerp(WA, WB, VisT1);

			FVector2D SA, SB;
			if (!View->WorldToPixel(VA, SA) || !View->WorldToPixel(VB, SB))
			{
				continue;
			}

			double ScreenT = 0.5;
			const double PixDist = AnvilMeshInternal::PointToSegmentDist2D(MousePos, SA, SB, ScreenT);
			if (PixDist < BestScore)
			{
				// Screen-space T is not linear in world space under perspective: take the point of the world segment
				// closest to the mouse ray instead, so the returned T / point sit exactly under the cursor.
				double SegT = ScreenT;
				{
					const FVector SegDir = VB - VA;
					const FVector W0 = RayOrigin - VA;
					const double B = FVector::DotProduct(RayDir, SegDir);
					const double C = FVector::DotProduct(SegDir, SegDir);
					const double D = FVector::DotProduct(RayDir, W0);
					const double E = FVector::DotProduct(SegDir, W0);
					const double Denom = C - B * B;
					if (Denom > UE_DOUBLE_KINDA_SMALL_NUMBER * FMath::Max(1.0, C))
					{
						SegT = FMath::Clamp((E - B * D) / Denom, 0.0, 1.0);
					}
				}
				const double LocalT = VisT0 + (VisT1 - VisT0) * SegT;
				const FVector WorldPt = FMath::Lerp(WA, WB, LocalT);
				const double RayDepth = FVector::DotProduct(WorldPt - RayOrigin, RayDir);
				if (RayDepth <= SurfaceDepthLimit)
				{
					BestScore = PixDist;
					BestEdgeID = EdgeID;
					BestWorldPt = WorldPt;
					const double SegStart = CumLen[k];
					const double SegEnd = CumLen[k + 1];
					BestEdgeT = (TotalLen > KINDA_SMALL_NUMBER) ? FMath::Lerp(SegStart, SegEnd, LocalT) / TotalLen : 0.5;
				}
			}
		}
	}

	if (BestEdgeID == IndexConstants::InvalidID)
	{
		return false;
	}

	OutGroupEdgeID = BestEdgeID;
	OutEdgeT = BestEdgeT;
	OutWorldPoint = BestWorldPt;
	return true;
}

bool FAnvilMeshOps::PickVertex(
	const FDynamicMesh3& Mesh,
	const FGroupTopology& Topology,
	const FTransform& ActorTransform,
	const FSceneView* View,
	const FVector2D& MousePos,
	double MaxPixelDist,
	bool bHitBackfaces,
	int32& OutCornerID,
	FVector& OutWorldPoint)
{
	if (!View)
	{
		return false;
	}

	FVector RayOrigin, RayDir;
	View->DeprojectFVector2D(MousePos, RayOrigin, RayDir);
	RayDir = RayDir.GetSafeNormal();

	// Depths are measured along the mouse ray so the occlusion test also works in orthographic viewports
	double SurfaceDepthLimit = TNumericLimits<double>::Max();
	if (!bHitBackfaces)
	{
		int32 HitG = IndexConstants::InvalidID;
		double HitDist = 0.0;
		FVector HitPos, HitN;
		if (PickFace(Mesh, Topology, ActorTransform, FRay(RayOrigin, RayDir), false, HitG, HitDist, HitPos, HitN))
		{
			SurfaceDepthLimit = HitDist + 20.0;
		}
	}

	double BestDist = MaxPixelDist;
	int32 BestCorner = IndexConstants::InvalidID;
	FVector BestWorldPt = FVector::ZeroVector;

	for (int32 CornerID = 0; CornerID < Topology.Corners.Num(); ++CornerID)
	{
		const int32 Vid = Topology.Corners[CornerID].VertexID;
		if (!Mesh.IsVertex(Vid))
		{
			continue;
		}
		const FVector WorldPt = ActorTransform.TransformPosition(FVector(Mesh.GetVertex(Vid)));
		// FSceneView::WorldToPixel also "projects" points behind the camera (mirrored), so reject those explicitly
		if (View->WorldToScreen(WorldPt).W < 0.1)
		{
			continue;
		}
		FVector2D ScreenPt;
		if (!View->WorldToPixel(WorldPt, ScreenPt))
		{
			continue;
		}
		const double PixDist = FVector2D::Distance(MousePos, ScreenPt);
		if (PixDist < BestDist)
		{
			if (FVector::DotProduct(WorldPt - RayOrigin, RayDir) <= SurfaceDepthLimit)
			{
				BestDist = PixDist;
				BestCorner = CornerID;
				BestWorldPt = WorldPt;
			}
		}
	}

	if (BestCorner == IndexConstants::InvalidID)
	{
		return false;
	}
	OutCornerID = BestCorner;
	OutWorldPoint = BestWorldPt;
	return true;
}

void FAnvilMeshOps::FindEdgeLoop(const FGroupTopology& Topology, int32 StartGroupEdgeID, TSet<int32>& OutEdgeLoop)
{
	OutEdgeLoop.Reset();
	if (!Topology.Edges.IsValidIndex(StartGroupEdgeID))
	{
		return;
	}

	OutEdgeLoop.Add(StartGroupEdgeID);

	auto WalkFromCorner = [&](int32 StartEdge, int32 CornerID)
	{
		int32 CurEdge = StartEdge;
		int32 CurCorner = CornerID;

		while (CurCorner != IndexConstants::InvalidID && Topology.Corners.IsValidIndex(CurCorner))
		{
			// Find all group edges incident to CurCorner
			TArray<int32> IncidentEdges;
			for (int32 Eid = 0; Eid < Topology.Edges.Num(); ++Eid)
			{
				const FIndex2i& Ends = Topology.Edges[Eid].EndpointCorners;
				if (Ends.A == CurCorner || Ends.B == CurCorner)
				{
					IncidentEdges.Add(Eid);
				}
			}

			// Classic quad-mesh loop continuation: valence 4 corner -> pick the edge that shares NO face group with CurEdge
			if (IncidentEdges.Num() != 4)
			{
				break;
			}

			const FIndex2i CurGroups = Topology.Edges[CurEdge].Groups;
			int32 NextEdge = IndexConstants::InvalidID;
			for (int32 Cand : IncidentEdges)
			{
				if (Cand == CurEdge) continue;
				const FIndex2i CandG = Topology.Edges[Cand].Groups;
				const bool bSharesGroup =
					(CandG.A != IndexConstants::InvalidID && (CandG.A == CurGroups.A || CandG.A == CurGroups.B)) ||
					(CandG.B != IndexConstants::InvalidID && (CandG.B == CurGroups.A || CandG.B == CurGroups.B));
				if (!bSharesGroup)
				{
					NextEdge = Cand;
					break;
				}
			}

			if (NextEdge == IndexConstants::InvalidID || OutEdgeLoop.Contains(NextEdge))
			{
				break;
			}

			OutEdgeLoop.Add(NextEdge);
			const FIndex2i& NextEnds = Topology.Edges[NextEdge].EndpointCorners;
			CurCorner = (NextEnds.A == CurCorner) ? NextEnds.B : NextEnds.A;
			CurEdge = NextEdge;
		}
	};

	const FIndex2i& StartEnds = Topology.Edges[StartGroupEdgeID].EndpointCorners;
	WalkFromCorner(StartGroupEdgeID, StartEnds.A);
	WalkFromCorner(StartGroupEdgeID, StartEnds.B);
}

void FAnvilMeshOps::FindEdgeRing(const FGroupTopology& Topology, int32 StartGroupEdgeID, TSet<int32>& OutEdgeRing)
{
	OutEdgeRing.Reset();
	if (!Topology.Edges.IsValidIndex(StartGroupEdgeID))
	{
		return;
	}

	OutEdgeRing.Add(StartGroupEdgeID);

	auto WalkSide = [&](int32 FirstGroupID)
	{
		int32 CurEdge = StartGroupEdgeID;
		int32 CurGroup = FirstGroupID;
		while (CurGroup != IndexConstants::InvalidID)
		{
			const int32 OppEdge = AnvilMeshInternal::FindOppositeQuadEdge(Topology, CurGroup, CurEdge);
			if (OppEdge == IndexConstants::InvalidID || OutEdgeRing.Contains(OppEdge))
			{
				break;
			}
			OutEdgeRing.Add(OppEdge);
			CurGroup = Topology.Edges[OppEdge].OtherGroupID(CurGroup);
			CurEdge = OppEdge;
		}
	};

	const FIndex2i Groups = Topology.Edges[StartGroupEdgeID].Groups;
	WalkSide(Groups.A);
	WalkSide(Groups.B);
}

void FAnvilMeshOps::FindFaceLoop(const FGroupTopology& Topology, int32 StartGroupID, int32 SecondGroupID, TSet<int32>& OutFaceLoop)
{
	OutFaceLoop.Add(StartGroupID);
	if (SecondGroupID == IndexConstants::InvalidID)
	{
		return;
	}
	OutFaceLoop.Add(SecondGroupID);

	// Find shared edge between StartGroupID and SecondGroupID
	int32 SharedEdge = IndexConstants::InvalidID;
	for (int32 Eid = 0; Eid < Topology.Edges.Num(); ++Eid)
	{
		const FIndex2i G = Topology.Edges[Eid].Groups;
		if ((G.A == StartGroupID && G.B == SecondGroupID) || (G.B == StartGroupID && G.A == SecondGroupID))
		{
			SharedEdge = Eid;
			break;
		}
	}
	if (SharedEdge == IndexConstants::InvalidID)
	{
		return;
	}

	auto Walk = [&](int32 CurGroup, int32 IncomingEdge)
	{
		while (CurGroup != IndexConstants::InvalidID)
		{
			const int32 OppEdge = AnvilMeshInternal::FindOppositeQuadEdge(Topology, CurGroup, IncomingEdge);
			if (OppEdge == IndexConstants::InvalidID) break;
			const int32 NextGroup = Topology.Edges[OppEdge].OtherGroupID(CurGroup);
			if (NextGroup == IndexConstants::InvalidID || OutFaceLoop.Contains(NextGroup)) break;
			OutFaceLoop.Add(NextGroup);
			CurGroup = NextGroup;
			IncomingEdge = OppEdge;
		}
	};

	Walk(SecondGroupID, SharedEdge);
	Walk(StartGroupID, SharedEdge);
}

void FAnvilMeshOps::SelectCoplanarFaces(
	const FDynamicMesh3& Mesh,
	const FGroupTopology& Topology,
	int32 SeedGroupID,
	double AngleThresholdDeg,
	bool bSameMaterialOnly,
	TSet<int32>& OutGroups)
{
	OutGroups.Reset();
	const FGroupTopology::FGroup* SeedG = Topology.FindGroupByID(SeedGroupID);
	if (!SeedG || SeedG->Triangles.Num() == 0)
	{
		return;
	}

	const FVector3d SeedNormal = ComputeGroupAverageNormal(Mesh, SeedG->Triangles);
	const double CosThresh = FMath::Cos(FMath::DegreesToRadians(AngleThresholdDeg));
	int32 SeedMat = 0;
	if (Mesh.HasAttributes() && Mesh.Attributes()->HasMaterialID())
	{
		SeedMat = Mesh.Attributes()->GetMaterialID()->GetValue(SeedG->Triangles[0]);
	}

	TQueue<int32> Queue;
	Queue.Enqueue(SeedGroupID);
	OutGroups.Add(SeedGroupID);

	while (!Queue.IsEmpty())
	{
		int32 CurG = IndexConstants::InvalidID;
		Queue.Dequeue(CurG);

		const TArray<int32>& Nbrs = Topology.GetGroupNbrGroups(CurG);
		for (int32 NbrG : Nbrs)
		{
			if (OutGroups.Contains(NbrG)) continue;
			const FGroupTopology::FGroup* NG = Topology.FindGroupByID(NbrG);
			if (!NG || NG->Triangles.Num() == 0) continue;

			const FVector3d NNormal = ComputeGroupAverageNormal(Mesh, NG->Triangles);
			if (SeedNormal.Dot(NNormal) < CosThresh) continue;

			if (bSameMaterialOnly && Mesh.HasAttributes() && Mesh.Attributes()->HasMaterialID())
			{
				if (Mesh.Attributes()->GetMaterialID()->GetValue(NG->Triangles[0]) != SeedMat)
				{
					continue;
				}
			}

			OutGroups.Add(NbrG);
			Queue.Enqueue(NbrG);
		}
	}
}

void FAnvilMeshOps::GrowFaceSelection(const FGroupTopology& Topology, TSet<int32>& InOutGroups)
{
	TSet<int32> ToAdd;
	for (int32 Gid : InOutGroups)
	{
		// Stale IDs (group no longer exists) would trip the ensure inside GetGroupNbrGroups
		const FGroupTopology::FGroup* Group = Topology.FindGroupByID(Gid);
		if (!Group)
		{
			continue;
		}
		for (int32 Nbr : Group->NeighbourGroupIDs)
		{
			ToAdd.Add(Nbr);
		}
	}
	InOutGroups.Append(ToAdd);
}

void FAnvilMeshOps::ShrinkFaceSelection(const FGroupTopology& Topology, TSet<int32>& InOutGroups)
{
	TSet<int32> Keep;
	for (int32 Gid : InOutGroups)
	{
		const FGroupTopology::FGroup* Group = Topology.FindGroupByID(Gid);
		if (!Group)
		{
			continue; // stale ID
		}
		const TArray<int32>& Nbrs = Group->NeighbourGroupIDs;
		bool bAllInside = (Nbrs.Num() > 0);
		for (int32 Nbr : Nbrs)
		{
			if (!InOutGroups.Contains(Nbr))
			{
				bAllInside = false;
				break;
			}
		}
		if (bAllInside)
		{
			Keep.Add(Gid);
		}
	}
	InOutGroups = MoveTemp(Keep);
}

bool FAnvilMeshOps::ComputeLoopCutPreview(
	const FDynamicMesh3& Mesh,
	const FGroupTopology& Topology,
	int32 StartGroupEdgeID,
	double EdgeT,
	int32 NumCuts,
	TArray<TPair<FVector3d, FVector3d>>& OutLocalSegments)
{
	OutLocalSegments.Reset();
	if (!Topology.Edges.IsValidIndex(StartGroupEdgeID))
	{
		return false;
	}
	// Corner-less closed loops cannot be loop-cut (InsertLoopCut rejects them too), so do not preview one
	if (Topology.Edges[StartGroupEdgeID].EndpointCorners.A == IndexConstants::InvalidID)
	{
		return false;
	}

	NumCuts = FMath::Clamp(NumCuts, 1, 16);
	TArray<double> Fractions;
	if (NumCuts == 1)
	{
		Fractions.Add(FMath::Clamp(EdgeT, 0.02, 0.98));
	}
	else
	{
		for (int32 i = 1; i <= NumCuts; ++i)
		{
			Fractions.Add(static_cast<double>(i) / static_cast<double>(NumCuts + 1));
		}
	}

	// Helper to determine if opposite edge runs in the same direction or reversed across a quad.
	// Resolved through the quad's side edges (not by comparing directions) so tapered / twisted quads match the real cut.
	auto GetAlignedOppT = [&](int32 GroupID, int32 CurEdgeID, int32 OppEdgeID, double CurT) -> double
	{
		return AnvilMeshInternal::AreOppositeQuadEdgesAligned(Mesh, Topology, GroupID, CurEdgeID, OppEdgeID) ? CurT : (1.0 - CurT);
	};

	for (double BaseT : Fractions)
	{
		TSet<int32> VisitedGroups;

		auto WalkDir = [&](int32 FirstGroup)
		{
			int32 CurEdge = StartGroupEdgeID;
			int32 CurGroup = FirstGroup;
			double CurT = BaseT;

			while (CurGroup != IndexConstants::InvalidID && !VisitedGroups.Contains(CurGroup))
			{
				VisitedGroups.Add(CurGroup);
				const int32 OppEdge = AnvilMeshInternal::FindOppositeQuadEdge(Topology, CurGroup, CurEdge);
				if (OppEdge == IndexConstants::InvalidID)
				{
					break;
				}
				const double NextT = GetAlignedOppT(CurGroup, CurEdge, OppEdge, CurT);
				const FVector3d P0 = AnvilMeshInternal::EvalGroupEdgePoint(Mesh, Topology, CurEdge, CurT);
				const FVector3d P1 = AnvilMeshInternal::EvalGroupEdgePoint(Mesh, Topology, OppEdge, NextT);
				OutLocalSegments.Add(TPair<FVector3d, FVector3d>(P0, P1));

				CurGroup = Topology.Edges[OppEdge].OtherGroupID(CurGroup);
				CurEdge = OppEdge;
				CurT = NextT;
			}
		};

		const FIndex2i StartGroups = Topology.Edges[StartGroupEdgeID].Groups;
		WalkDir(StartGroups.A);
		WalkDir(StartGroups.B);
	}

	return OutLocalSegments.Num() > 0;
}

// =========================================================================
// Mesh Editing Operations
// =========================================================================

bool FAnvilMeshOps::ExtrudeFaces(
	FDynamicMesh3& Mesh,
	const TArray<int32>& GroupIDs,
	const FVector3d& LocalDelta,
	double UnitsPerUVTile,
	TArray<int32>& OutTopGroupIDs,
	TArray<int32>& OutSideGroupIDs)
{
	OutTopGroupIDs.Reset();
	OutSideGroupIDs.Reset();
	AAnvilMeshActor::EnsureMeshAttributes(Mesh);

	TArray<int32> SelectedTris;
	CollectTrianglesForGroups(Mesh, GroupIDs, SelectedTris);
	if (SelectedTris.Num() == 0)
	{
		return false;
	}

	FOffsetMeshRegion OffsetOp(&Mesh);
	OffsetOp.Triangles = SelectedTris;
	OffsetOp.ExtrusionVectorType = FOffsetMeshRegion::EVertexExtrusionVectorType::Zero;
	OffsetOp.bOffsetFullComponentsAsSolids = true;
	OffsetOp.bSingleGroupPerArea = false;
	OffsetOp.bUVIslandPerGroup = true;
	OffsetOp.bInferMaterialID = true;
	OffsetOp.CreaseAngleThresholdDeg = 30.0;
	OffsetOp.UVScaleFactor = static_cast<float>(1.0 / FMath::Max(1.0, UnitsPerUVTile));
	OffsetOp.OffsetPositionFunc = [LocalDelta](const FVector3d& Pos, const FVector3d&, int32)
	{
		return Pos + LocalDelta;
	};

	const FVector3d AvgN = ComputeGroupAverageNormal(Mesh, SelectedTris);
	OffsetOp.bIsPositiveOffset = (LocalDelta.Dot(AvgN) >= 0.0);

	if (!OffsetOp.Apply())
	{
		return false;
	}

	TSet<int32> TopSet, SideSet;
	TArray<int32> SideTris;
	for (const FOffsetMeshRegion::FOffsetInfo& Info : OffsetOp.OffsetRegions)
	{
		for (int32 G : Info.OffsetGroups) TopSet.Add(G);
		for (const TArray<int32>& StripTris : Info.StitchTriangles)
		{
			for (int32 Tid : StripTris)
			{
				if (Mesh.IsTriangle(Tid))
				{
					SideTris.Add(Tid);
					SideSet.Add(Mesh.GetTriangleGroup(Tid));
				}
			}
		}
	}

	OutTopGroupIDs = TopSet.Array();
	OutSideGroupIDs = SideSet.Array();

	// Apply clean Texel-Density box planar UVs to the newly generated side quads
	if (SideTris.Num() > 0)
	{
		ApplyBoxPlanarUVs(Mesh, &SideTris, UnitsPerUVTile, FTransform::Identity, false);
	}

	return true;
}

bool FAnvilMeshOps::ExtrudeEdges(
	FDynamicMesh3& Mesh,
	const FGroupTopology& Topology,
	const TArray<int32>& GroupEdgeIDs,
	const FVector3d& LocalDelta,
	double UnitsPerUVTile,
	TArray<int32>* OutFinTipVertices)
{
	AAnvilMeshActor::EnsureMeshAttributes(Mesh);

	TArray<int32> OpenMeshEids;
	TArray<int32> OpenEidGroups; // 1:1 with OpenMeshEids: polygroup for the quad extruded from that mesh edge
	TArray<int32> ClosedGroupEids;
	for (int32 GEId : GroupEdgeIDs)
	{
		if (!Topology.Edges.IsValidIndex(GEId)) continue;
		const TArray<int32>& SpanEids = Topology.GetGroupEdgeEdges(GEId);
		if (SpanEids.Num() == 0) continue;
		if (Topology.IsBoundaryEdge(GEId))
		{
			// One new face per extruded group edge (the op would otherwise put every new quad into a single group,
			// even when the edges are not connected or not coplanar)
			const int32 NewFaceGroup = Mesh.AllocateTriangleGroup();
			for (int32 Eid : SpanEids)
			{
				if (Mesh.IsEdge(Eid) && Mesh.IsBoundaryEdge(Eid))
				{
					OpenMeshEids.Add(Eid);
					OpenEidGroups.Add(NewFaceGroup);
				}
			}
		}
		else
		{
			ClosedGroupEids.Add(GEId);
		}
	}

	bool bDidAnything = false;
	if (OpenMeshEids.Num() > 0)
	{
		FExtrudeBoundaryEdges ExtrudeOp(&Mesh);
		ExtrudeOp.InputEids = OpenMeshEids;
		ExtrudeOp.GroupsToSetPerEid = OpenEidGroups;
		ExtrudeOp.bUsePerVertexExtrudeFrames = false;
		ExtrudeOp.OffsetPositionFunc = [LocalDelta](const FVector3d& Pos, const FExtrudeBoundaryEdges::FExtrudeFrame&, int32)
		{
			return Pos + LocalDelta;
		};
		if (ExtrudeOp.Apply(nullptr))
		{
			TArray<int32> NewTris;
			for (int32 Tid : ExtrudeOp.NewTids)
			{
				if (Mesh.IsTriangle(Tid))
				{
					NewTris.Add(Tid);
				}
			}
			if (NewTris.Num() > 0)
			{
				// The op leaves material ID 0 on the new quads: take it from the face each edge was extruded from
				AnvilMeshInternal::InheritMaterialFromNeighbours(Mesh, NewTris);
				ApplyBoxPlanarUVs(Mesh, &NewTris, UnitsPerUVTile, FTransform::Identity, false);
				bDidAnything = true;
			}
		}
	}

	// A closed edge already has a face on each side, so a third face on it would not be manifold. It grows a fin
	// instead: a zero-thickness two-sided sheet with vertices of its own, standing on the edge.
	if (ClosedGroupEids.Num() > 0 && !LocalDelta.IsNearlyZero())
	{
		FDynamicMeshMaterialAttribute* MatAttr = Mesh.Attributes()->GetMaterialID();
		const int32 FirstNewTid = Mesh.MaxTriangleID();
		for (int32 GEId : ClosedGroupEids)
		{
			const TArray<int32>& Span = Topology.GetGroupEdgeVertices(GEId);
			if (Span.Num() < 2)
			{
				continue;
			}

			int32 MaterialID = 0;
			if (const FGroupTopology::FGroup* Face = Topology.FindGroupByID(Topology.Edges[GEId].Groups.A))
			{
				if (Face->Triangles.Num() > 0 && MatAttr)
				{
					MaterialID = MatAttr->GetValue(Face->Triangles[0]);
				}
			}

			TArray<int32> Base, Tip;
			for (int32 Vid : Span)
			{
				const FVector3d P = Mesh.GetVertex(Vid);
				Base.Add(Mesh.AppendVertex(P));
				Tip.Add(Mesh.AppendVertex(P + LocalDelta));
			}
			const int32 FrontGroup = Mesh.AllocateTriangleGroup();
			const int32 BackGroup = Mesh.AllocateTriangleGroup();
			for (int32 i = 0; i + 1 < Base.Num(); ++i)
			{
				AnvilMeshInternal::AppendQuad(Mesh, Base[i], Base[i + 1], Tip[i + 1], Tip[i], FrontGroup, MaterialID);
				AnvilMeshInternal::AppendQuad(Mesh, Base[i + 1], Base[i], Tip[i], Tip[i + 1], BackGroup, MaterialID);
			}
			if (OutFinTipVertices)
			{
				OutFinTipVertices->Append(Tip);
			}
			bDidAnything = true;
		}

		TArray<int32> FinTris;
		for (int32 Tid = FirstNewTid; Tid < Mesh.MaxTriangleID(); ++Tid)
		{
			if (Mesh.IsTriangle(Tid))
			{
				FinTris.Add(Tid);
			}
		}
		if (FinTris.Num() > 0)
		{
			ApplyBoxPlanarUVs(Mesh, &FinTris, UnitsPerUVTile, FTransform::Identity, false);
		}
	}

	return bDidAnything;
}

bool FAnvilMeshOps::FillPolygon(FDynamicMesh3& Mesh, const TArray<int32>& OrderedVertices, double UnitsPerUVTile, int32& OutGroupID)
{
	AAnvilMeshActor::EnsureMeshAttributes(Mesh);

	TArray<int32> Loop;
	for (int32 Vid : OrderedVertices)
	{
		if (Mesh.IsVertex(Vid) && !Loop.Contains(Vid))
		{
			Loop.Add(Vid);
		}
	}
	const int32 N = Loop.Num();
	if (N < 3)
	{
		return false;
	}

	// Open edges on the ring decide which way the face looks: the new face must run along each of them in the
	// direction opposite to the face already there. A closed edge on the ring cannot take another face.
	bool bOrientationKnown = false;
	bool bReverse = false;
	bool bCanAttach = true;
	for (int32 i = 0; i < N; ++i)
	{
		const int32 A = Loop[i];
		const int32 B = Loop[(i + 1) % N];
		const int32 Eid = Mesh.FindEdge(A, B);
		if (Eid == IndexConstants::InvalidID)
		{
			continue;
		}
		if (!Mesh.IsBoundaryEdge(Eid))
		{
			bCanAttach = false;
			continue;
		}
		if (!bOrientationKnown)
		{
			const FIndex3i Tri = Mesh.GetTriangle(Mesh.GetEdgeT(Eid).A);
			for (int32 k = 0; k < 3; ++k)
			{
				if (Tri[k] == A && Tri[(k + 1) % 3] == B)
				{
					bReverse = true;
				}
			}
			bOrientationKnown = true;
		}
	}
	if (bReverse)
	{
		Algo::Reverse(Loop);
	}

	TArray<FVector3d> Positions;
	FVector3d Centroid = FVector3d::Zero();
	for (int32 Vid : Loop)
	{
		Positions.Add(Mesh.GetVertex(Vid));
		Centroid += Positions.Last();
	}
	Centroid /= static_cast<double>(N);

	// Newell normal of the ring in the order the triangles will use.
	FVector3d Normal = FVector3d::Zero();
	for (int32 i = 0; i < N; ++i)
	{
		Normal += (Positions[i] - Centroid).Cross(Positions[(i + 1) % N] - Centroid);
	}
	if (!Normal.Normalize())
	{
		return false;
	}
	if (!bOrientationKnown && Normal.Dot(Centroid - Mesh.GetBounds().Center()) < 0.0)
	{
		Algo::Reverse(Loop);
		Algo::Reverse(Positions);
		Normal = -Normal;
	}

	TArray<int32> FaceVertices = Loop;
	if (!bCanAttach)
	{
		for (int32 i = 0; i < N; ++i)
		{
			FaceVertices[i] = Mesh.AppendVertex(Positions[i]);
		}
	}

	TArray<FIndex3i> Triangles;
	PolygonTriangulation::TriangulateSimplePolygon<double>(Positions, Triangles, false);
	if (Triangles.Num() == 0)
	{
		return false;
	}

	OutGroupID = Mesh.AllocateTriangleGroup();
	TArray<int32> NewTris;
	for (FIndex3i Tri : Triangles)
	{
		const FVector3d TriNormal = (Positions[Tri.B] - Positions[Tri.A]).Cross(Positions[Tri.C] - Positions[Tri.A]);
		if (TriNormal.Dot(Normal) < 0.0)
		{
			Swap(Tri.B, Tri.C);
		}
		const int32 Tid = Mesh.AppendTriangle(FaceVertices[Tri.A], FaceVertices[Tri.B], FaceVertices[Tri.C], OutGroupID);
		if (Tid < 0)
		{
			return false;
		}
		NewTris.Add(Tid);
	}

	AnvilMeshInternal::InheritMaterialFromNeighbours(Mesh, NewTris);
	ApplyBoxPlanarUVs(Mesh, &NewTris, UnitsPerUVTile, FTransform::Identity, false);
	return true;
}

bool FAnvilMeshOps::InsetFaces(
	FDynamicMesh3& Mesh,
	const TArray<int32>& GroupIDs,
	double InsetDist,
	double UnitsPerUVTile,
	TArray<int32>& OutInnerGroupIDs)
{
	OutInnerGroupIDs.Reset();
	AAnvilMeshActor::EnsureMeshAttributes(Mesh);

	TArray<int32> SelectedTris;
	CollectTrianglesForGroups(Mesh, GroupIDs, SelectedTris);
	if (SelectedTris.Num() == 0 || FMath::Abs(InsetDist) < 0.05)
	{
		return false;
	}

	FInsetMeshRegion InsetOp(&Mesh);
	InsetOp.Triangles = SelectedTris;
	InsetOp.InsetDistance = InsetDist;
	InsetOp.bReproject = true;
	InsetOp.bSolveRegionInteriors = true;
	InsetOp.UVScaleFactor = static_cast<float>(1.0 / FMath::Max(1.0, UnitsPerUVTile));

	if (!InsetOp.Apply())
	{
		return false;
	}

	TSet<int32> InnerGroups;
	TArray<int32> AllStitchTris;
	for (const FInsetMeshRegion::FInsetInfo& Info : InsetOp.InsetRegions)
	{
		for (int32 Tid : Info.InitialTriangles)
		{
			if (Mesh.IsTriangle(Tid))
			{
				InnerGroups.Add(Mesh.GetTriangleGroup(Tid));
			}
		}
		for (const TArray<int32>& Strip : Info.StitchTriangles)
		{
			AllStitchTris.Append(Strip);
		}
	}
	OutInnerGroupIDs = InnerGroups.Array();

	if (AllStitchTris.Num() > 0)
	{
		ApplyBoxPlanarUVs(Mesh, &AllStitchTris, UnitsPerUVTile, FTransform::Identity, false);
	}
	return true;
}

bool FAnvilMeshOps::BevelEdges(
	FDynamicMesh3& Mesh,
	const FGroupTopology& Topology,
	const TArray<int32>& GroupEdgeIDs,
	double Width,
	int32 Segments,
	double Roundness,
	double UnitsPerUVTile)
{
	AAnvilMeshActor::EnsureMeshAttributes(Mesh);
	if (GroupEdgeIDs.Num() == 0 || Width <= 0.05)
	{
		return false;
	}

	// Drop stale / duplicate IDs (the engine indexes Topology.Edges unchecked) and open-boundary edges (cannot be bevelled)
	TArray<int32> ValidEdgeIDs;
	for (int32 GEId : GroupEdgeIDs)
	{
		if (Topology.Edges.IsValidIndex(GEId) && Topology.Edges[GEId].Span.Edges.Num() > 0 && !Topology.IsBoundaryEdge(GEId))
		{
			ValidEdgeIDs.AddUnique(GEId);
		}
	}
	if (ValidEdgeIDs.Num() == 0)
	{
		return false;
	}

	FMeshBevel Bevel;
	Bevel.InsetDistance = Width;
	Bevel.NumSubdivisions = FMath::Clamp(Segments, 0, 16);
	Bevel.RoundWeight = Roundness;
	Bevel.MaterialIDMode = FMeshBevel::EMaterialIDMode::InferMaterialID;
	Bevel.InitializeFromGroupTopologyEdges(Mesh, Topology, ValidEdgeIDs);

	// The faces next to the bevel shrink: remember how they are textured so the texture stays put on them.
	TMap<int32, FAnvilUVFrame> Frames;
	FAnvilMeshOps::CaptureUVFrames(Mesh, nullptr, Frames);

	// A failed bevel can leave the mesh half un-stitched, and callers do not roll back on false
	FDynamicMesh3 Backup(Mesh);
	if (!Bevel.Apply(Mesh, nullptr))
	{
		Mesh = MoveTemp(Backup);
		return false;
	}

	AnvilMeshInternal::FinishBevel(Mesh, Frames, Bevel.NewTriangles, UnitsPerUVTile);
	return true;
}

bool FAnvilMeshOps::BevelFaces(
	FDynamicMesh3& Mesh,
	const FGroupTopology& Topology,
	const TArray<int32>& GroupIDs,
	double Width,
	int32 Segments,
	double Roundness,
	double UnitsPerUVTile)
{
	AAnvilMeshActor::EnsureMeshAttributes(Mesh);
	if (GroupIDs.Num() == 0 || Width <= 0.05)
	{
		return false;
	}

	FMeshBevel Bevel;
	Bevel.InsetDistance = Width;
	Bevel.NumSubdivisions = FMath::Clamp(Segments, 0, 16);
	Bevel.RoundWeight = Roundness;
	Bevel.MaterialIDMode = FMeshBevel::EMaterialIDMode::InferMaterialID;
	TArray<int32> ValidGroupIDs;
	for (int32 Gid : GroupIDs)
	{
		if (Topology.FindGroupByID(Gid) != nullptr)
		{
			ValidGroupIDs.AddUnique(Gid);
		}
	}
	if (ValidGroupIDs.Num() == 0 || !Bevel.InitializeFromGroupTopologyFaces(Mesh, Topology, ValidGroupIDs))
	{
		return false;
	}

	// The faces next to the bevel shrink: remember how they are textured so the texture stays put on them.
	TMap<int32, FAnvilUVFrame> Frames;
	FAnvilMeshOps::CaptureUVFrames(Mesh, nullptr, Frames);

	// A failed bevel can leave the mesh half un-stitched, and callers do not roll back on false
	FDynamicMesh3 Backup(Mesh);
	if (!Bevel.Apply(Mesh, nullptr))
	{
		Mesh = MoveTemp(Backup);
		return false;
	}

	AnvilMeshInternal::FinishBevel(Mesh, Frames, Bevel.NewTriangles, UnitsPerUVTile);
	return true;
}

bool FAnvilMeshOps::InsertLoopCut(
	FDynamicMesh3& Mesh,
	FGroupTopology& Topology,
	int32 GroupEdgeID,
	double EdgeT,
	int32 NumCuts)
{
	if (!Topology.Edges.IsValidIndex(GroupEdgeID))
	{
		return false;
	}

	NumCuts = FMath::Clamp(NumCuts, 1, 16);
	TArray<double> Proportions;
	if (NumCuts == 1)
	{
		Proportions.Add(FMath::Clamp(EdgeT, 0.02, 0.98));
	}
	else
	{
		for (int32 i = 1; i <= NumCuts; ++i)
		{
			Proportions.Add(static_cast<double>(i) / static_cast<double>(NumCuts + 1));
		}
	}

	// EndpointCorners.A is the corner at Span.Vertices[0], i.e. the end PickEdge / ComputeLoopCutPreview measure T from
	const int32 StartCornerID = Topology.Edges[GroupEdgeID].EndpointCorners.A;
	if (StartCornerID == IndexConstants::InvalidID)
	{
		return false; // corner-less closed loop: there is no ring of quads to cut across
	}

	FGroupEdgeInserter Inserter;
	FGroupEdgeInserter::FEdgeLoopInsertionParams Params;
	Params.Mesh = &Mesh;
	Params.Topology = &Topology;
	Params.GroupEdgeID = GroupEdgeID;
	Params.SortedInputLengths = &Proportions;
	Params.bInputsAreProportions = true;
	Params.StartCornerID = StartCornerID;
	Params.bSimplifyAlongPath = true;
	// PlaneCut preserves all existing UVs across the loop cut!
	Params.Mode = FGroupEdgeInserter::EInsertionMode::PlaneCut;

	return Inserter.InsertEdgeLoops(Params);
}

bool FAnvilMeshOps::CutFaceBetweenPoints(
	FDynamicMesh3& Mesh,
	const FGroupTopology& Topology,
	int32 GroupID,
	const FVector3d& LocalP0,
	const FVector3d& LocalP1)
{
	// Works directly off the mesh's current group IDs (the passed topology is only a hint and may already be stale when
	// several cuts are chained). Returns true only if the face really was split; one half keeps GroupID, the other half
	// gets a new group, and neighbouring faces keep their IDs.
	return AnvilMeshInternal::CutGroupAlongSegment(Mesh, GroupID, LocalP0, LocalP1, nullptr);
}

bool FAnvilMeshOps::ClipMeshByPlane(
	FDynamicMesh3& MeshInOut,
	FDynamicMesh3* OutBackHalfMesh,
	const FVector3d& LocalPlaneOrigin,
	const FVector3d& LocalPlaneNormal,
	EAnvilClipKeepMode KeepMode,
	bool bCapHoles,
	double UnitsPerUVTile)
{
	AAnvilMeshActor::EnsureMeshAttributes(MeshInOut);

	FVector3d Normal = LocalPlaneNormal;
	if (!Normal.Normalize())
	{
		return false;
	}

	// Which sides of the plane does the mesh actually occupy? Clipping a mesh that lies entirely on one side would either
	// do nothing or delete everything (leaving an empty actor behind), so those cases are rejected without touching it.
	bool bAnyFront = false;
	bool bAnyBack = false;
	{
		constexpr double SideTol = 1e-4;
		for (int32 Vid : MeshInOut.VertexIndicesItr())
		{
			const double Dist = (MeshInOut.GetVertex(Vid) - LocalPlaneOrigin).Dot(Normal);
			bAnyFront |= (Dist > SideTol);
			bAnyBack |= (Dist < -SideTol);
			if (bAnyFront && bAnyBack)
			{
				break;
			}
		}
	}
	if (!bAnyFront || !bAnyBack)
	{
		if (OutBackHalfMesh)
		{
			OutBackHalfMesh->Clear();
		}
		return false;
	}

	auto RunSingleSideCut = [&](FDynamicMesh3& TargetMesh, const FVector3d& CutNormal) -> bool
	{
		// FMeshPlaneCut deletes the POSITIVE side ((p - o) . n > 0)
		FMeshPlaneCut Cutter(&TargetMesh, LocalPlaneOrigin, CutNormal);
		Cutter.bSimplifyAlongNewEdges = true;
		Cutter.bCollapseDegenerateEdgesOnCut = true;
		Cutter.UVScaleFactor = static_cast<float>(1.0 / FMath::Max(1.0, UnitsPerUVTile));

		// The return value only says whether closed cut loops could be extracted. The geometry is clipped either way, and
		// open (non-watertight) meshes legitimately produce open spans, so this must not be treated as a failed clip.
		Cutter.Cut();

		if (TargetMesh.TriangleCount() == 0)
		{
			return false;
		}

		bool bHasCutLoops = false;
		for (const FMeshPlaneCut::FOpenBoundary& Boundary : Cutter.OpenBoundaries)
		{
			bHasCutLoops |= (Boundary.CutLoops.Num() > 0);
		}

		if (bCapHoles && bHasCutLoops)
		{
			// -1 => every filled loop gets its own new polygroup (one shared group would make disconnected caps a single face)
			Cutter.MinimalHoleFill(-1);

			TArray<int32> CapTris;
			for (const TArray<int32>& FillSet : Cutter.HoleFillTriangles)
			{
				for (int32 Tid : FillSet)
				{
					if (TargetMesh.IsTriangle(Tid))
					{
						CapTris.Add(Tid);
					}
				}
			}
			if (CapTris.Num() > 0)
			{
				// Hole fill leaves material ID 0: take the material of the faces surrounding the cut instead
				AnvilMeshInternal::InheritMaterialFromNeighbours(TargetMesh, CapTris);
				ApplyBoxPlanarUVs(TargetMesh, &CapTris, UnitsPerUVTile, FTransform::Identity, false);
			}
		}

		return true;
	};

	if (KeepMode == EAnvilClipKeepMode::Front)
	{
		// Keep front (+Normal) => delete back (-Normal)
		return RunSingleSideCut(MeshInOut, -Normal);
	}
	else if (KeepMode == EAnvilClipKeepMode::Back)
	{
		// Keep back (-Normal) => delete front (+Normal)
		return RunSingleSideCut(MeshInOut, Normal);
	}
	else // Both
	{
		if (OutBackHalfMesh)
		{
			OutBackHalfMesh->Copy(MeshInOut, true, true, true, true);
			const bool bFrontOk = RunSingleSideCut(MeshInOut, -Normal);
			const bool bBackOk = RunSingleSideCut(*OutBackHalfMesh, Normal);
			if (!bBackOk)
			{
				OutBackHalfMesh->Clear();
			}
			else if (!bFrontOk)
			{
				// Never leave the source mesh empty: hand the surviving half back to it
				MeshInOut = MoveTemp(*OutBackHalfMesh);
				OutBackHalfMesh->Clear();
			}
			// True only when there really are two pieces
			return bFrontOk && bBackOk;
		}
		else
		{
			// Slice in place into clean new polygroups on both sides without splitting actors
			FMeshPlaneCut Cutter(&MeshInOut, LocalPlaneOrigin, Normal);
			Cutter.bSimplifyAlongNewEdges = true;
			Cutter.bCollapseDegenerateEdgesOnCut = true;
			return Cutter.SplitEdgesOnly(true, nullptr);
		}
	}
}

bool FAnvilMeshOps::ConnectElements(
	FDynamicMesh3& Mesh,
	const FGroupTopology& Topology,
	const TSet<int32>& CornerIDs,
	const TSet<int32>& GroupEdgeIDs)
{
	// Case 1: 2+ vertices selected -> find shared face group and cut between them
	if (CornerIDs.Num() >= 2)
	{
		// Resolve everything to mesh vertex IDs up-front: every successful cut changes the face groups, so the caller's
		// topology (corner -> neighbour group lists) is stale after the first one. Shared faces are looked up on the mesh.
		TArray<int32> Verts;
		for (int32 Cid : CornerIDs)
		{
			if (Topology.Corners.IsValidIndex(Cid))
			{
				Verts.AddUnique(Topology.Corners[Cid].VertexID);
			}
		}

		auto GetVertexGroups = [&Mesh](int32 Vid, TArray<int32>& OutGroups)
		{
			OutGroups.Reset();
			Mesh.EnumerateVertexTriangles(Vid, [&](int32 Tid)
			{
				OutGroups.AddUnique(Mesh.GetTriangleGroup(Tid));
			});
		};

		bool bAnyCut = false;
		TArray<int32> GroupsA, GroupsB;
		for (int32 i = 0; i < Verts.Num(); ++i)
		{
			for (int32 j = i + 1; j < Verts.Num(); ++j)
			{
				if (!Mesh.IsVertex(Verts[i]) || !Mesh.IsVertex(Verts[j]))
				{
					continue;
				}
				const FVector3d PA = Mesh.GetVertex(Verts[i]);
				const FVector3d PB = Mesh.GetVertex(Verts[j]);
				GetVertexGroups(Verts[i], GroupsA);
				GetVertexGroups(Verts[j], GroupsB);
				for (int32 GA : GroupsA)
				{
					// Vertices that are already joined along a face border leave that face entirely on one side of the
					// cut line, which CutGroupAlongSegment detects and reports as "no cut" without modifying anything.
					if (GroupsB.Contains(GA) && AnvilMeshInternal::CutGroupAlongSegment(Mesh, GA, PA, PB, nullptr))
					{
						bAnyCut = true;
						break;
					}
				}
			}
		}
		return bAnyCut;
	}

	// Case 2: 2+ edges selected -> find shared faces between pairs of selected edges and cut between their midpoints!
	if (GroupEdgeIDs.Num() >= 2)
	{
		// Map GroupID -> list of selected edge midpoints belonging to that group.
		// Midpoints are positions and cuts never change the group ID of faces other than the one being cut,
		// so this stays valid while the cuts below are applied.
		TMap<int32, TArray<FVector3d>> GroupMidpoints;
		for (int32 Eid : GroupEdgeIDs)
		{
			if (!Topology.Edges.IsValidIndex(Eid)) continue;
			const FVector3d Mid = Topology.GetEdgeMidpoint(Eid);
			const FIndex2i G = Topology.Edges[Eid].Groups;
			if (G.A != IndexConstants::InvalidID) GroupMidpoints.FindOrAdd(G.A).Add(Mid);
			if (G.B != IndexConstants::InvalidID) GroupMidpoints.FindOrAdd(G.B).Add(Mid);
		}

		bool bAnyCut = false;
		for (const TPair<int32, TArray<FVector3d>>& Pair : GroupMidpoints)
		{
			if (Pair.Value.Num() >= 2)
			{
				if (AnvilMeshInternal::CutGroupAlongSegment(Mesh, Pair.Key, Pair.Value[0], Pair.Value[1], nullptr))
				{
					bAnyCut = true;
				}
			}
		}
		return bAnyCut;
	}

	return false;
}

bool FAnvilMeshOps::DissolveEdges(FDynamicMesh3& Mesh, const FGroupTopology& Topology, const TArray<int32>& GroupEdgeIDs)
{
	if (GroupEdgeIDs.Num() == 0)
	{
		return false;
	}

	bool bModified = false;
	// Union-find merge polygroups across each dissolved edge
	TMap<int32, int32> GroupRemap;
	auto FindRoot = [&](int32 G) -> int32
	{
		while (const int32* Next = GroupRemap.Find(G))
		{
			if (*Next == G) break;
			G = *Next;
		}
		return G;
	};

	for (int32 Eid : GroupEdgeIDs)
	{
		if (!Topology.Edges.IsValidIndex(Eid)) continue;
		const FIndex2i G = Topology.Edges[Eid].Groups;
		if (G.A != IndexConstants::InvalidID && G.B != IndexConstants::InvalidID)
		{
			const int32 RA = FindRoot(G.A);
			const int32 RB = FindRoot(G.B);
			if (RA != RB)
			{
				GroupRemap.Add(RB, RA);
				bModified = true;
			}
		}
	}

	if (!bModified)
	{
		return false;
	}

	TSet<int32> Merged;
	for (int32 Tid : Mesh.TriangleIndicesItr())
	{
		const int32 OldG = Mesh.GetTriangleGroup(Tid);
		const int32 NewG = FindRoot(OldG);
		if (NewG != OldG)
		{
			Mesh.SetTriangleGroup(Tid, NewG);
			Merged.Add(NewG);
		}
	}

	RemoveRedundantVertices(Mesh, &Merged);
	return true;
}

bool FAnvilMeshOps::MergeFaces(FDynamicMesh3& Mesh, const TArray<int32>& GroupIDs)
{
	if (GroupIDs.Num() < 2)
	{
		return false;
	}

	const int32 TargetGroup = GroupIDs[0];
	TSet<int32> GroupSet(GroupIDs);
	bool bChanged = false;
	for (int32 Tid : Mesh.TriangleIndicesItr())
	{
		if (GroupSet.Contains(Mesh.GetTriangleGroup(Tid)) && Mesh.GetTriangleGroup(Tid) != TargetGroup)
		{
			Mesh.SetTriangleGroup(Tid, TargetGroup);
			bChanged = true;
		}
	}
	if (bChanged)
	{
		const TSet<int32> Target = { TargetGroup };
		RemoveRedundantVertices(Mesh, &Target);
	}
	return bChanged;
}

int32 FAnvilMeshOps::RemoveRedundantVertices(FDynamicMesh3& Mesh, const TSet<int32>* OnlyGroups)
{
	// A vertex is needed only where it is a corner of some face. Left behind by dissolving / merging, it is either
	// inside one flat face, or on a straight edge between two faces (or on a straight open border): it adds
	// triangle edges that look like edges but cannot be selected. Such a vertex is collapsed into its neighbour
	// along that line / in that face, as long as no triangle around it turns over or vanishes.
	const double CosBend = FMath::Cos(FMath::DegreesToRadians(FAnvilGroupTopology::BendDegrees));
	int32 Removed = 0;

	auto WouldFlip = [&Mesh](int32 Remove, int32 Keep) -> bool
	{
		const FVector3d KeepPos = Mesh.GetVertex(Keep);
		bool bBad = false;
		Mesh.EnumerateVertexTriangles(Remove, [&](int32 Tid)
		{
			const FIndex3i T = Mesh.GetTriangle(Tid);
			if (T.Contains(Keep))
			{
				return;   // this one disappears with the collapse
			}
			FVector3d P[3] = { Mesh.GetVertex(T.A), Mesh.GetVertex(T.B), Mesh.GetVertex(T.C) };
			// Same cross product before and after (GetTriNormal winds the other way round).
			const FVector3d OldN = (P[1] - P[0]).Cross(P[2] - P[0]);
			for (int32 j = 0; j < 3; ++j)
			{
				if (T[j] == Remove)
				{
					P[j] = KeepPos;
				}
			}
			FVector3d NewN = (P[1] - P[0]).Cross(P[2] - P[0]);
			const double Len = NewN.Length();
			if (Len < 1e-6 || NewN.Dot(OldN) < 0.999 * Len * OldN.Length())
			{
				bBad = true;
			}
		});
		return bBad;
	};

	bool bProgress = true;
	for (int32 Pass = 0; Pass < 64 && bProgress; ++Pass)
	{
		bProgress = false;
		for (int32 Vid : Mesh.VertexIndicesItr())
		{
			// Faces around the vertex, and the edges at it that separate two faces or border the mesh.
			TSet<int32> Groups;
			Mesh.EnumerateVertexTriangles(Vid, [&](int32 Tid)
			{
				Groups.Add(Mesh.GetTriangleGroup(Tid));
			});
			if (Groups.Num() == 0 || Groups.Num() > 2)
			{
				continue;
			}
			if (OnlyGroups)
			{
				// A vertex on the rim of an edited face counts too: only one of its faces needs to be one we edited.
				bool bAnyInside = false;
				for (int32 G : Groups)
				{
					bAnyInside |= OnlyGroups->Contains(G);
				}
				if (!bAnyInside)
				{
					continue;
				}
			}

			TArray<int32> Candidates;
			TArray<int32> Splitting;
			for (int32 Eid : Mesh.VtxEdgesItr(Vid))
			{
				const FIndex2i T = Mesh.GetEdgeT(Eid);
				if (T.B == IndexConstants::InvalidID || Mesh.GetTriangleGroup(T.A) != Mesh.GetTriangleGroup(T.B))
				{
					Splitting.Add(Eid);
				}
			}

			if (Splitting.Num() == 0)
			{
				// Inside one face: only if the face is flat here.
				bool bFlat = true;
				FVector3d N0 = FVector3d::Zero();
				Mesh.EnumerateVertexTriangles(Vid, [&](int32 Tid)
				{
					const FVector3d N = Mesh.GetTriNormal(Tid);
					if (N0.IsZero())
					{
						N0 = N;
					}
					bFlat &= N.Dot(N0) > 0.9999;
				});
				if (!bFlat)
				{
					continue;
				}
				for (int32 Nbr : Mesh.VtxVerticesItr(Vid))
				{
					Candidates.Add(Nbr);
				}
			}
			else if (Splitting.Num() == 2)
			{
				// On one edge of the face(s): only if that edge runs straight through the vertex.
				const FIndex2i EA = Mesh.GetEdgeV(Splitting[0]);
				const FIndex2i EB = Mesh.GetEdgeV(Splitting[1]);
				const int32 A = EA.A == Vid ? EA.B : EA.A;
				const int32 B = EB.A == Vid ? EB.B : EB.A;
				FVector3d DA = Mesh.GetVertex(Vid) - Mesh.GetVertex(A);
				FVector3d DB = Mesh.GetVertex(B) - Mesh.GetVertex(Vid);
				if (!DA.Normalize() || !DB.Normalize() || DA.Dot(DB) < CosBend)
				{
					continue;
				}
				// Each face on either side must be flat around the vertex too.
				bool bFlat = true;
				TMap<int32, FVector3d> GroupNormal;
				Mesh.EnumerateVertexTriangles(Vid, [&](int32 Tid)
				{
					const FVector3d N = Mesh.GetTriNormal(Tid);
					if (const FVector3d* N0 = GroupNormal.Find(Mesh.GetTriangleGroup(Tid)))
					{
						bFlat &= N.Dot(*N0) > 0.9999;
					}
					else
					{
						GroupNormal.Add(Mesh.GetTriangleGroup(Tid), N);
					}
				});
				if (!bFlat)
				{
					continue;
				}
				Candidates = { A, B };
			}
			else
			{
				continue;
			}

			for (int32 Keep : Candidates)
			{
				const int32 Eid = Mesh.FindEdge(Keep, Vid);
				if (Eid == IndexConstants::InvalidID || WouldFlip(Vid, Keep))
				{
					continue;
				}
				FDynamicMesh3::FEdgeCollapseInfo Info;
				if (Mesh.CollapseEdge(Keep, Vid, 0.0, Info) == EMeshResult::Ok)
				{
					++Removed;
					bProgress = true;
					break;
				}
			}
		}
	}
	return Removed;
}

bool FAnvilMeshOps::DeleteFaces(FDynamicMesh3& Mesh, const TArray<int32>& GroupIDs)
{
	TArray<int32> Tris;
	CollectTrianglesForGroups(Mesh, GroupIDs, Tris);
	if (Tris.Num() == 0)
	{
		return false;
	}

	for (int32 Tid : Tris)
	{
		if (Mesh.IsTriangle(Tid))
		{
			Mesh.RemoveTriangle(Tid, true, false);
		}
	}
	return true;
}

bool FAnvilMeshOps::FillOpenHoles(FDynamicMesh3& Mesh, double UnitsPerUVTile)
{
	AAnvilMeshActor::EnsureMeshAttributes(Mesh);

	FMeshBoundaryLoops BoundaryLoops(&Mesh, true);
	if (BoundaryLoops.Loops.Num() == 0)
	{
		return false;
	}

	bool bFilledAny = false;
	TArray<int32> NewTris;
	for (const FEdgeLoop& Loop : BoundaryLoops.Loops)
	{
		const int32 NewGroup = Mesh.AllocateTriangleGroup();
		FMinimalHoleFiller Filler(&Mesh, Loop);
		if (Filler.Fill(NewGroup))
		{
			bFilledAny = true;
			for (int32 Tid : Filler.NewTriangles)
			{
				if (Mesh.IsTriangle(Tid))
				{
					NewTris.Add(Tid);
				}
			}
		}
	}

	if (NewTris.Num() > 0)
	{
		// The filler leaves material ID 0 on the new triangles: use the material of the faces around each hole
		AnvilMeshInternal::InheritMaterialFromNeighbours(Mesh, NewTris);
		ApplyBoxPlanarUVs(Mesh, &NewTris, UnitsPerUVTile, FTransform::Identity, false);
	}
	return bFilledAny;
}

bool FAnvilMeshOps::BridgeTwoFaces(
	FDynamicMesh3& Mesh,
	const FGroupTopology& Topology,
	int32 GroupA,
	int32 GroupB,
	double UnitsPerUVTile)
{
	if (GroupA == GroupB)
	{
		return false;
	}
	AAnvilMeshActor::EnsureMeshAttributes(Mesh);

	const FGroupTopology::FGroup* GA = Topology.FindGroupByID(GroupA);
	const FGroupTopology::FGroup* GB = Topology.FindGroupByID(GroupB);
	if (!GA || !GB || GA->Triangles.Num() == 0 || GB->Triangles.Num() == 0)
	{
		return false;
	}

	// Capture the full boundary vertex loops (including mid-edge vertices, which the tunnel must also stitch to)
	// before deleting the two end faces
	TArray<int32> LoopA, LoopB;
	if (!AnvilMeshInternal::GetGroupBoundaryVertexLoop(Topology, *GA, LoopA) ||
		!AnvilMeshInternal::GetGroupBoundaryVertexLoop(Topology, *GB, LoopB) ||
		LoopA.Num() != LoopB.Num())
	{
		return false;
	}

	// Faces that touch each other cannot be bridged (the tunnel quads would be degenerate)
	{
		const TSet<int32> SetA(LoopA);
		for (int32 Vid : LoopB)
		{
			if (SetA.Contains(Vid))
			{
				return false;
			}
		}
	}

	// Order each loop along its own face's triangle winding. FDynamicMesh3::AppendTriangle does not reject triangles with
	// inconsistent orientation, so the winding of the tunnel has to be derived, not discovered by trial and error.
	auto OrientLoopAlongFaceWinding = [&Mesh](TArray<int32>& Loop, int32 GroupID) -> bool
	{
		const int32 Eid = Mesh.FindEdge(Loop[0], Loop[1]);
		if (Eid == IndexConstants::InvalidID)
		{
			return false;
		}
		const FIndex2i EdgeT = Mesh.GetEdgeT(Eid);
		int32 Tid = IndexConstants::InvalidID;
		if (EdgeT.A != IndexConstants::InvalidID && Mesh.GetTriangleGroup(EdgeT.A) == GroupID)
		{
			Tid = EdgeT.A;
		}
		else if (EdgeT.B != IndexConstants::InvalidID && Mesh.GetTriangleGroup(EdgeT.B) == GroupID)
		{
			Tid = EdgeT.B;
		}
		if (Tid == IndexConstants::InvalidID)
		{
			return false;
		}
		const FIndex3i Tri = Mesh.GetTriangle(Tid);
		bool bLoopFollowsWinding = false;
		for (int32 j = 0; j < 3; ++j)
		{
			if (Tri[j] == Loop[0] && Tri[(j + 1) % 3] == Loop[1])
			{
				bLoopFollowsWinding = true;
			}
		}
		if (!bLoopFollowsWinding)
		{
			Algo::Reverse(Loop);
		}
		return true;
	};

	if (!OrientLoopAlongFaceWinding(LoopA, GroupA) || !OrientLoopAlongFaceWinding(LoopB, GroupB))
	{
		return false;
	}

	const int32 N = LoopA.Num();

	// With both loops following their face winding, a consistently oriented tunnel must walk loop B BACKWARDS while it
	// walks loop A forwards. That leaves only the cyclic shift to choose: take the one with the least twist / total length.
	double BestDist = TNumericLimits<double>::Max();
	int32 BestShift = 0;
	for (int32 Shift = 0; Shift < N; ++Shift)
	{
		double Sum = 0.0;
		for (int32 i = 0; i < N; ++i)
		{
			const int32 Bi = (Shift - i + N * 2) % N;
			Sum += Distance(Mesh.GetVertex(LoopA[i]), Mesh.GetVertex(LoopB[Bi]));
		}
		if (Sum < BestDist)
		{
			BestDist = Sum;
			BestShift = Shift;
		}
	}

	TArray<int32> AlignedB;
	AlignedB.SetNum(N);
	for (int32 i = 0; i < N; ++i)
	{
		AlignedB[i] = LoopB[(BestShift - i + N * 2) % N];
	}

	// New tunnel faces take the material of face A
	int32 TunnelMaterialID = 0;
	FDynamicMeshMaterialAttribute* MatAttr = Mesh.Attributes()->GetMaterialID();
	if (MatAttr && Mesh.IsTriangle(GA->Triangles[0]))
	{
		TunnelMaterialID = MatAttr->GetValue(GA->Triangles[0]);
	}

	// Callers do not roll back when an operation reports failure, so keep a copy to restore if stitching fails half-way
	FDynamicMesh3 Backup(Mesh);

	// Delete the two source faces (keep vertices!)
	for (int32 Tid : GA->Triangles) if (Mesh.IsTriangle(Tid)) Mesh.RemoveTriangle(Tid, false, false);
	for (int32 Tid : GB->Triangles) if (Mesh.IsTriangle(Tid)) Mesh.RemoveTriangle(Tid, false, false);

	// Append connecting tunnel quads. (A[i] -> A[Next]) follows face A's winding, i.e. it is opposite to the surviving
	// neighbour across that edge, and (B[Next] -> B[i]) follows face B's winding for the same reason.
	TArray<int32> NewTris;
	bool bStitchFailed = false;
	for (int32 i = 0; i < N && !bStitchFailed; ++i)
	{
		const int32 Next = (i + 1) % N;
		const int32 G = Mesh.AllocateTriangleGroup();
		const int32 T0 = Mesh.AppendTriangle(LoopA[i], LoopA[Next], AlignedB[Next], G);
		const int32 T1 = Mesh.AppendTriangle(LoopA[i], AlignedB[Next], AlignedB[i], G);
		if (T0 < 0 || T1 < 0)
		{
			bStitchFailed = true;
			break;
		}
		if (MatAttr)
		{
			MatAttr->SetValue(T0, TunnelMaterialID);
			MatAttr->SetValue(T1, TunnelMaterialID);
		}
		NewTris.Add(T0);
		NewTris.Add(T1);
	}

	if (bStitchFailed || NewTris.Num() == 0)
	{
		// e.g. the two faces are already joined by side faces, so the tunnel would be non-manifold
		Mesh = MoveTemp(Backup);
		return false;
	}

	ApplyBoxPlanarUVs(Mesh, &NewTris, UnitsPerUVTile, FTransform::Identity, false);
	return true;
}

bool FAnvilMeshOps::SubdivideFaces(
	FDynamicMesh3& Mesh,
	const FGroupTopology& Topology,
	const TArray<int32>& GroupIDs,
	int32 CutsX,
	int32 CutsY,
	double UnitsPerUVTile)
{
	CutsX = FMath::Clamp(CutsX, 0, 16);
	CutsY = FMath::Clamp(CutsY, 0, 16);
	if ((CutsX == 0 && CutsY == 0) || GroupIDs.Num() == 0)
	{
		return false;
	}

	// Gather the 4 corner positions of every selected quad BEFORE cutting anything: cutting one face adds vertices to
	// the borders it shares with its neighbours, which would make an adjacent selected face stop looking like a quad.
	struct FQuadJob
	{
		int32 GroupID = IndexConstants::InvalidID;
		FVector3d P0, P1, P2, P3;
	};
	TArray<FQuadJob> Jobs;
	TSet<int32> SeenGroups;
	for (int32 Gid : GroupIDs)
	{
		bool bAlreadySeen = false;
		SeenGroups.Add(Gid, &bAlreadySeen);
		if (bAlreadySeen)
		{
			continue;
		}

		const FGroupTopology::FGroup* Group = Topology.FindGroupByID(Gid);
		if (!Group || Group->Boundaries.Num() == 0 || Group->Boundaries[0].GroupEdges.Num() != 4)
		{
			continue;
		}

		// Extract 4 corners in cyclic order
		const TArray<int32>& BndEdges = Group->Boundaries[0].GroupEdges;
		TArray<TPair<int32, int32>> Pairs;
		for (int32 Eid : BndEdges)
		{
			if (!Topology.Edges.IsValidIndex(Eid)) break;
			const TArray<int32>& V = Topology.GetGroupEdgeVertices(Eid);
			if (V.Num() < 2) break;
			Pairs.Add(TPair<int32, int32>(V[0], V.Last()));
		}
		if (Pairs.Num() != 4) continue;

		int32 C0 = Pairs[0].Key, C1 = Pairs[0].Value;
		if (C0 == Pairs[1].Key || C0 == Pairs[1].Value) Swap(C0, C1);
		if (Pairs[1].Key != C1 && Pairs[1].Value != C1) continue;
		const int32 C2 = (Pairs[1].Key == C1) ? Pairs[1].Value : Pairs[1].Key;
		if (Pairs[2].Key != C2 && Pairs[2].Value != C2) continue;
		const int32 C3 = (Pairs[2].Key == C2) ? Pairs[2].Value : Pairs[2].Key;
		if (!Mesh.IsVertex(C0) || !Mesh.IsVertex(C1) || !Mesh.IsVertex(C2) || !Mesh.IsVertex(C3)) continue;

		FQuadJob& Job = Jobs.AddDefaulted_GetRef();
		Job.GroupID = Gid;
		Job.P0 = Mesh.GetVertex(C0);
		Job.P1 = Mesh.GetVertex(C1);
		Job.P2 = Mesh.GetVertex(C2);
		Job.P3 = Mesh.GetVertex(C3);
	}

	bool bAnyDone = false;
	for (const FQuadJob& Job : Jobs)
	{
		// Slice X cuts along (P0->P1) to (P3->P2), then Y cuts along (P0->P3) to (P1->P2) across all pieces of this face.
		// The pieces are tracked by the group IDs each cut reports (never by position), so no other face is ever touched.
		TArray<int32> Pieces;
		Pieces.Add(Job.GroupID);

		auto SliceAcrossPieces = [&](const FVector3d& A, const FVector3d& B)
		{
			TArray<int32> NextPieces;
			TArray<int32> CutResult;
			for (int32 PieceGroup : Pieces)
			{
				if (AnvilMeshInternal::CutGroupAlongSegment(Mesh, PieceGroup, A, B, &CutResult))
				{
					bAnyDone = true;
					NextPieces.Append(CutResult);
				}
				else
				{
					NextPieces.Add(PieceGroup);
				}
			}
			Pieces = MoveTemp(NextPieces);
		};

		for (int32 ix = 1; ix <= CutsX; ++ix)
		{
			const double T = static_cast<double>(ix) / static_cast<double>(CutsX + 1);
			SliceAcrossPieces(Lerp(Job.P0, Job.P1, T), Lerp(Job.P3, Job.P2, T));
		}
		for (int32 iy = 1; iy <= CutsY; ++iy)
		{
			const double T = static_cast<double>(iy) / static_cast<double>(CutsY + 1);
			SliceAcrossPieces(Lerp(Job.P0, Job.P3, T), Lerp(Job.P1, Job.P2, T));
		}
	}

	return bAnyDone;
}

bool FAnvilMeshOps::FlipNormals(FDynamicMesh3& Mesh)
{
	Mesh.ReverseOrientation(true);
	return true;
}

bool FAnvilMeshOps::WeldVertices(FDynamicMesh3& Mesh, double Tolerance)
{
	FMergeCoincidentMeshEdges Merger(&Mesh);
	Merger.MergeVertexTolerance = FMath::Max(1e-4, Tolerance);
	Merger.MergeSearchTolerance = Merger.MergeVertexTolerance * 2.0;
	Merger.OnlyUniquePairs = false;
	return Merger.Apply();
}

int32 FAnvilMeshOps::MergeVerticesByDistance(FDynamicMesh3& Mesh, double Tolerance, const TSet<int32>* OnlyVertices)
{
	const double TolSq = FMath::Square(FMath::Max(1e-4, Tolerance));
	const int32 VerticesBefore = Mesh.VertexCount();

	// Collapse short edges until none is left (each pass may make new short edges reachable).
	for (int32 Pass = 0; Pass < 64; ++Pass)
	{
		TArray<FIndex2i> Short;
		for (int32 Eid : Mesh.EdgeIndicesItr())
		{
			const FIndex2i EV = Mesh.GetEdgeV(Eid);
			if (OnlyVertices && (!OnlyVertices->Contains(EV.A) || !OnlyVertices->Contains(EV.B)))
			{
				continue;
			}
			if (DistanceSquared(Mesh.GetVertex(EV.A), Mesh.GetVertex(EV.B)) <= TolSq)
			{
				Short.Add(EV);
			}
		}
		bool bCollapsed = false;
		for (const FIndex2i& EV : Short)
		{
			if (!Mesh.IsVertex(EV.A) || !Mesh.IsVertex(EV.B) || Mesh.FindEdge(EV.A, EV.B) == IndexConstants::InvalidID)
			{
				continue;
			}
			FDynamicMesh3::FEdgeCollapseInfo Info;
			if (Mesh.CollapseEdge(EV.A, EV.B, 0.5, Info) == EMeshResult::Ok)
			{
				bCollapsed = true;
			}
		}
		if (!bCollapsed)
		{
			break;
		}
	}

	// Vertices that coincide but share no edge (two open seams on top of each other) are stitched.
	if (!OnlyVertices)
	{
		FMergeCoincidentMeshEdges Merger(&Mesh);
		Merger.MergeVertexTolerance = FMath::Max(1e-4, Tolerance);
		Merger.MergeSearchTolerance = Merger.MergeVertexTolerance * 2.0;
		Merger.OnlyUniquePairs = false;
		Merger.Apply();
	}

	// Vertices left without triangles.
	TArray<int32> Orphans;
	for (int32 Vid : Mesh.VertexIndicesItr())
	{
		if (Mesh.GetVtxEdgeCount(Vid) == 0)
		{
			Orphans.Add(Vid);
		}
	}
	for (int32 Vid : Orphans)
	{
		Mesh.RemoveVertex(Vid);
	}
	return VerticesBefore - Mesh.VertexCount();
}

bool FAnvilMeshOps::MirrorMesh(FDynamicMesh3& Mesh, const FVector3d& LocalOrigin, const FVector3d& LocalNormal)
{
	FVector3d Normal = LocalNormal;
	if (!Normal.Normalize() || Mesh.TriangleCount() == 0)
	{
		return false;
	}

	// Faces lying IN the mirror plane (e.g. the side of a box when mirroring across that side) would end up sandwiched
	// inside the mirrored solid as a double wall, and they also stop FMeshMirror from welding their vertices (it only welds
	// along open edges in the plane). Remove them first so the two halves weld into one clean shell.
	constexpr double PlaneTol = 0.01;
	{
		auto IsOnPlane = [&](int32 Vid)
		{
			return FMath::Abs((Mesh.GetVertex(Vid) - LocalOrigin).Dot(Normal)) < PlaneTol;
		};
		TArray<int32> OnPlaneTris;
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			const FIndex3i Tri = Mesh.GetTriangle(Tid);
			if (IsOnPlane(Tri.A) && IsOnPlane(Tri.B) && IsOnPlane(Tri.C))
			{
				OnPlaneTris.Add(Tid);
			}
		}
		// (a mesh that lies entirely in the plane is left alone)
		if (OnPlaneTris.Num() > 0 && OnPlaneTris.Num() < Mesh.TriangleCount())
		{
			for (int32 Tid : OnPlaneTris)
			{
				Mesh.RemoveTriangle(Tid, false, false);
			}
		}
	}

	// MirrorAndAppend reverses the winding of the mirrored copy and gives it new polygroups
	FMeshMirror Mirror(&Mesh, LocalOrigin, Normal);
	Mirror.bWeldAlongPlane = true;
	Mirror.PlaneTolerance = PlaneTol;
	Mirror.MirrorAndAppend();
	return true;
}

bool FAnvilMeshOps::ExtractFaces(FDynamicMesh3& SourceMesh, const TArray<int32>& GroupIDs, FDynamicMesh3& OutExtractedMesh, bool bRemoveFromSource)
{
	TArray<int32> Tris;
	CollectTrianglesForGroups(SourceMesh, GroupIDs, Tris);
	if (Tris.Num() == 0)
	{
		return false;
	}

	OutExtractedMesh.Clear();
	AAnvilMeshActor::EnsureMeshAttributes(OutExtractedMesh);
	OutExtractedMesh.EnableMatchingAttributes(SourceMesh, false);

	FDynamicMeshEditor Editor(&OutExtractedMesh);
	FMeshIndexMappings Mappings;
	FDynamicMeshEditResult EditResult;
	Editor.AppendTriangles(&SourceMesh, Tris, Mappings, EditResult);

	if (bRemoveFromSource)
	{
		for (int32 Tid : Tris)
		{
			if (SourceMesh.IsTriangle(Tid))
			{
				SourceMesh.RemoveTriangle(Tid, true, false);
			}
		}
	}
	return OutExtractedMesh.TriangleCount() > 0;
}

bool FAnvilMeshOps::DetachFaces(FDynamicMesh3& Mesh, const TArray<int32>& GroupIDs)
{
	TArray<int32> Tris;
	CollectTrianglesForGroups(Mesh, GroupIDs, Tris);
	if (Tris.Num() == 0)
	{
		return false;
	}
	FDynamicMeshEditor Editor(&Mesh);
	Editor.DisconnectTriangles(Tris, false);
	return true;
}

bool FAnvilMeshOps::SeparateConnectedIslands(const FDynamicMesh3& SourceMesh, TArray<FDynamicMesh3>& OutIslands)
{
	OutIslands.Reset();
	FMeshConnectedComponents Components(&SourceMesh);
	Components.FindConnectedTriangles();
	if (Components.Num() <= 1)
	{
		return false;
	}

	for (const FMeshConnectedComponents::FComponent& Comp : Components)
	{
		FDynamicMesh3 Island;
		AAnvilMeshActor::EnsureMeshAttributes(Island);
		Island.EnableMatchingAttributes(SourceMesh, false);
		FDynamicMeshEditor Editor(&Island);
		FMeshIndexMappings Mappings;
		FDynamicMeshEditResult EditResult;
		Editor.AppendTriangles(&SourceMesh, Comp.Indices, Mappings, EditResult);
		if (Island.TriangleCount() > 0)
		{
			OutIslands.Add(MoveTemp(Island));
		}
	}
	return OutIslands.Num() > 1;
}

void FAnvilMeshOps::RebuildCoplanarPolygroups(FDynamicMesh3& Mesh, double AngleToleranceDeg)
{
	AAnvilMeshActor::EnsureMeshAttributes(Mesh);
	const double CosTol = FMath::Cos(FMath::DegreesToRadians(AngleToleranceDeg));
	const FDynamicMeshMaterialAttribute* MatAttr = Mesh.Attributes()->GetMaterialID();

	FMeshConnectedComponents Components(&Mesh);
	Components.FindConnectedTriangles([&](int32 T0, int32 T1)
	{
		if (MatAttr && MatAttr->GetValue(T0) != MatAttr->GetValue(T1))
		{
			return false;
		}
		const FVector3d N0 = Mesh.GetTriNormal(T0);
		const FVector3d N1 = Mesh.GetTriNormal(T1);
		return N0.Dot(N1) >= CosTol;
	});

	int32 NextGroup = 1;
	for (const FMeshConnectedComponents::FComponent& Comp : Components)
	{
		for (int32 Tid : Comp.Indices)
		{
			Mesh.SetTriangleGroup(Tid, NextGroup);
		}
		++NextGroup;
	}
}

// =========================================================================
// Materials & Static Mesh Pipeline (100% Nanite-free for custom UE 5.7.4 compat)
// =========================================================================

void FAnvilMeshOps::AssignMaterialToGroups(AAnvilMeshActor* Actor, const TArray<int32>& GroupIDs, UMaterialInterface* Material)
{
	if (!Actor || !Material || GroupIDs.Num() == 0)
	{
		return;
	}

	const int32 MatID = Actor->EnsureMaterialSlot(Material);
	Actor->EditAnvilMesh([&](FDynamicMesh3& Mesh)
	{
		FDynamicMeshMaterialAttribute* MatAttr = Mesh.Attributes()->GetMaterialID();
		if (!MatAttr) return;

		TSet<int32> GroupSet(GroupIDs);
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			if (GroupSet.Contains(Mesh.GetTriangleGroup(Tid)))
			{
				MatAttr->SetValue(Tid, MatID);
			}
		}
	}, false, false);
}

UMaterialInterface* FAnvilMeshOps::GetPrimaryMaterialForGroups(const AAnvilMeshActor* Actor, const TArray<int32>& GroupIDs)
{
	if (!Actor) return nullptr;
	const FDynamicMesh3* Mesh = Actor->GetAnvilMesh();
	if (!Mesh || !Mesh->HasAttributes() || !Mesh->Attributes()->HasMaterialID())
	{
		return Actor->GetMaterialForSlot(0);
	}

	const FDynamicMeshMaterialAttribute* MatAttr = Mesh->Attributes()->GetMaterialID();
	if (GroupIDs.Num() > 0)
	{
		TSet<int32> GroupSet(GroupIDs);
		for (int32 Tid : Mesh->TriangleIndicesItr())
		{
			if (GroupSet.Contains(Mesh->GetTriangleGroup(Tid)))
			{
				return Actor->GetMaterialForSlot(MatAttr->GetValue(Tid));
			}
		}
	}
	return Actor->GetMaterialForSlot(0);
}

AAnvilMeshActor* FAnvilMeshOps::ConvertStaticMeshActorToAnvil(AStaticMeshActor* SourceActor, UWorld* World)
{
	if (!SourceActor || !World) return nullptr;
	UStaticMeshComponent* SMC = SourceActor->GetStaticMeshComponent();
	if (!SMC || !SMC->GetStaticMesh()) return nullptr;

	UStaticMesh* SM = SMC->GetStaticMesh();
	const FMeshDescription* MeshDesc = SM->GetMeshDescription(0);
	if (!MeshDesc || MeshDesc->Triangles().Num() == 0)
	{
		return nullptr;
	}

	FDynamicMesh3 DynMesh;

	FMeshDescriptionToDynamicMesh Converter;
	Converter.bUseCompactedPolygonGroupIDValues = true;
	Converter.Convert(MeshDesc, DynMesh, false);
	AAnvilMeshActor::EnsureMeshAttributes(DynMesh);

	// The converter stores the COMPACTED POLYGON GROUP INDEX as material ID, which is not the material slot index:
	// polygon groups reference their slot by imported slot name. Remap so material ID == slot index of the component.
	{
		FStaticMeshConstAttributes Attributes(*MeshDesc);
		TPolygonGroupAttributesConstRef<FName> SlotNames = Attributes.GetPolygonGroupMaterialSlotNames();
		const int32 NumSlots = FMath::Max(1, SMC->GetNumMaterials());

		TArray<int32> CompactIndexToSlot;
		for (FPolygonGroupID PgID : MeshDesc->PolygonGroups().GetElementIDs())
		{
			const int32 CompactIndex = CompactIndexToSlot.Num();
			int32 SlotIndex = SlotNames.IsValid() ? SM->GetMaterialIndexFromImportedMaterialSlotName(SlotNames[PgID]) : INDEX_NONE;
			if (SlotIndex == INDEX_NONE)
			{
				SlotIndex = CompactIndex;
			}
			SlotIndex = FMath::Clamp(SlotIndex, 0, NumSlots - 1);
			CompactIndexToSlot.Add(SlotIndex);
		}

		FDynamicMeshMaterialAttribute* MatAttr = DynMesh.Attributes()->GetMaterialID();
		if (MatAttr)
		{
			for (int32 Tid : DynMesh.TriangleIndicesItr())
			{
				const int32 OldID = MatAttr->GetValue(Tid);
				const int32 NewID = CompactIndexToSlot.IsValidIndex(OldID) ? CompactIndexToSlot[OldID] : FMath::Clamp(OldID, 0, NumSlots - 1);
				if (NewID != OldID)
				{
					MatAttr->SetValue(Tid, NewID);
				}
			}
		}
	}

	RebuildCoplanarPolygroups(DynMesh, 5.0);

	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AAnvilMeshActor* NewActor = World->SpawnActor<AAnvilMeshActor>(AAnvilMeshActor::StaticClass(), SourceActor->GetActorTransform(), SpawnParams);
	if (!NewActor)
	{
		return nullptr;
	}

	NewActor->SetActorLabel(SourceActor->GetActorLabel() + TEXT("_Anvil"));

	if (UDynamicMeshComponent* DMC = NewActor->GetDynamicMeshComponent())
	{
		const int32 NumMats = SMC->GetNumMaterials();
		for (int32 i = 0; i < NumMats; ++i)
		{
			DMC->SetMaterial(i, SMC->GetMaterial(i));
		}
	}

	NewActor->SetAnvilMesh(MoveTemp(DynMesh), true);
	return NewActor;
}
