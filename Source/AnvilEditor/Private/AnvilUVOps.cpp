#include "AnvilMeshOps.h"
#include "AnvilMeshActor.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "Parameterization/DynamicMeshUVEditor.h"
#include "Selections/MeshConnectedComponents.h"
#include "VectorUtil.h"
#include "SceneView.h"

using namespace UE::Geometry;

namespace AnvilUVInternal
{
	// Extract the ordered boundary vertex loop of a single polygroup (using its outer FGroupBoundary).
	static bool ExtractGroupBoundaryVertexLoop(
		const FDynamicMesh3& Mesh,
		const FGroupTopology& Topology,
		int32 GroupID,
		TArray<int32>& OutVerts,
		TArray<int32>& OutGroupEdges)
	{
		OutVerts.Reset();
		OutGroupEdges.Reset();

		const FGroupTopology::FGroup* Group = Topology.FindGroupByID(GroupID);
		if (!Group || Group->Boundaries.Num() == 0)
		{
			return false;
		}

		const FGroupTopology::FGroupBoundary& Bnd = Group->Boundaries[0];
		if (Bnd.GroupEdges.Num() == 0)
		{
			return false;
		}

		OutGroupEdges = Bnd.GroupEdges;

		// Stitch corner endpoints of sequential group edges into an ordered vertex cycle
		const int32 NumEdges = Bnd.GroupEdges.Num();
		for (int32 i = 0; i < NumEdges; ++i)
		{
			const int32 EdgeID = Bnd.GroupEdges[i];
			const TArray<int32>& SpanVerts = Topology.GetGroupEdgeVertices(EdgeID);
			if (SpanVerts.Num() < 2)
			{
				continue;
			}

			int32 VStart = SpanVerts[0];
			int32 VEnd = SpanVerts.Last();

			if (OutVerts.Num() == 0)
			{
				// Orient edge 0 so its end matches one endpoint of edge 1
				if (NumEdges > 1)
				{
					const TArray<int32>& NextSpan = Topology.GetGroupEdgeVertices(Bnd.GroupEdges[1]);
					if (NextSpan.Num() >= 2 && (VStart == NextSpan[0] || VStart == NextSpan.Last()))
					{
						// Reverse span 0
						for (int32 k = SpanVerts.Num() - 1; k > 0; --k)
						{
							OutVerts.Add(SpanVerts[k]);
						}
						continue;
					}
				}
				for (int32 k = 0; k < SpanVerts.Num() - 1; ++k)
				{
					OutVerts.Add(SpanVerts[k]);
				}
			}
			else
			{
				// Compare against last added vertex's next expected corner (which is the previous edge's end)
				// Wait: OutVerts has all verts except the last of prev edge; check which end touches prev edge
				const int32 PrevEdgeID = Bnd.GroupEdges[i - 1];
				const TArray<int32>& PrevSpan = Topology.GetGroupEdgeVertices(PrevEdgeID);
				int32 PrevEnd = PrevSpan.Last();
				if (OutVerts.Num() > 0 && OutVerts.Last() == PrevSpan.Last())
				{
					PrevEnd = PrevSpan[0];
				}
				// More robust: check which endpoint of SpanVerts is shared with PrevSpan
				const bool bStartShared = (VStart == PrevSpan[0] || VStart == PrevSpan.Last());
				if (bStartShared)
				{
					for (int32 k = 0; k < SpanVerts.Num() - 1; ++k)
					{
						OutVerts.Add(SpanVerts[k]);
					}
				}
				else
				{
					for (int32 k = SpanVerts.Num() - 1; k > 0; --k)
					{
						OutVerts.Add(SpanVerts[k]);
					}
				}
			}
		}

		return OutVerts.Num() >= 3;
	}

	// Extract the 4 corner vertices of a quad-like polygroup (in cyclic order around boundary[0]).
	static bool ExtractQuadCorners(
		const FDynamicMesh3& Mesh,
		const FGroupTopology& Topology,
		int32 GroupID,
		TArray<int32>& OutFourCornerVerts,
		TArray<int32>& OutFourGroupEdges)
	{
		OutFourCornerVerts.Reset();
		OutFourGroupEdges.Reset();

		const FGroupTopology::FGroup* Group = Topology.FindGroupByID(GroupID);
		if (!Group || Group->Boundaries.Num() == 0)
		{
			return false;
		}

		const FGroupTopology::FGroupBoundary& Bnd = Group->Boundaries[0];
		if (Bnd.GroupEdges.Num() != 4)
		{
			return false;
		}

		OutFourGroupEdges = Bnd.GroupEdges;

		// Walk the 4 group edges and collect their 4 ordered corner MeshVertexIDs
		TArray<TPair<int32, int32>> EdgePairs;
		EdgePairs.Reserve(4);
		for (int32 EdgeID : Bnd.GroupEdges)
		{
			const TArray<int32>& Verts = Topology.GetGroupEdgeVertices(EdgeID);
			if (Verts.Num() < 2)
			{
				return false;
			}
			EdgePairs.Add(TPair<int32, int32>(Verts[0], Verts.Last()));
		}

		// Order Edge 0 so its .Value matches one endpoint of Edge 1
		int32 V0 = EdgePairs[0].Key;
		int32 V1 = EdgePairs[0].Value;
		if (V0 == EdgePairs[1].Key || V0 == EdgePairs[1].Value)
		{
			Swap(V0, V1);
		}
		OutFourCornerVerts.Add(V0);
		OutFourCornerVerts.Add(V1);

		int32 Cur = V1;
		for (int32 i = 1; i < 3; ++i)
		{
			if (EdgePairs[i].Key == Cur)
			{
				Cur = EdgePairs[i].Value;
			}
			else if (EdgePairs[i].Value == Cur)
			{
				Cur = EdgePairs[i].Key;
			}
			else
			{
				return false;
			}
			OutFourCornerVerts.Add(Cur);
		}

		return OutFourCornerVerts.Num() == 4;
	}

	// Assign UV coordinates to all triangles of a single group via bilinear interpolation of its 4 corners,
	// or exact vertex->UV lookup for boundary + barycentric/projection fallback for interior vertices.
	static void WriteGroupVertexUVs(
		FDynamicMesh3& Mesh,
		FDynamicMeshUVOverlay* UVOverlay,
		const TArray<int32>& GroupTris,
		const TMap<int32, FVector2f>& VertexToUV,
		TFunctionRef<FVector2f(int32)> FallbackUVForVertex)
	{
		if (!UVOverlay || GroupTris.Num() == 0)
		{
			return;
		}

		TMap<int32, int32> VertToElemID;

		for (int32 Tid : GroupTris)
		{
			if (!Mesh.IsTriangle(Tid))
			{
				continue;
			}
			const FIndex3i TriV = Mesh.GetTriangle(Tid);
			FIndex3i TriUV;
			for (int32 j = 0; j < 3; ++j)
			{
				const int32 Vid = TriV[j];
				if (const int32* ExistingElem = VertToElemID.Find(Vid))
				{
					TriUV[j] = *ExistingElem;
				}
				else
				{
					FVector2f UV;
					if (const FVector2f* MappedUV = VertexToUV.Find(Vid))
					{
						UV = *MappedUV;
					}
					else
					{
						UV = FallbackUVForVertex(Vid);
					}
					const int32 NewElem = UVOverlay->AppendElement(UV);
					VertToElemID.Add(Vid, NewElem);
					TriUV[j] = NewElem;
				}
			}
			UVOverlay->SetTriangle(Tid, TriUV);
		}
	}

	// Bilinear map a quad group whose 4 ordered corners have target UVs [UV0, UV1, UV2, UV3].
	// Handles subdivisions along the 4 edges cleanly by arc-length interpolation!
	static void AssignQuadGroupCornerUVs(
		FDynamicMesh3& Mesh,
		const FGroupTopology& Topology,
		FDynamicMeshUVOverlay* UVOverlay,
		int32 GroupID,
		const FVector2f CornerUV[4],
		const TArray<int32>& CornerVerts,
		const TArray<int32>& GroupEdges,
		double UnitsPerUVTile)
	{
		TMap<int32, FVector2f> VertUV;
		for (int32 i = 0; i < 4; ++i)
		{
			VertUV.Add(CornerVerts[i], CornerUV[i]);
		}

		// Interpolate any intermediate vertices along each of the 4 group edges
		for (int32 e = 0; e < 4; ++e)
		{
			const TArray<int32>& Span = Topology.GetGroupEdgeVertices(GroupEdges[e]);
			if (Span.Num() <= 2)
			{
				continue;
			}
			const int32 StartV = CornerVerts[e];
			const int32 EndV = CornerVerts[(e + 1) % 4];
			const bool bForward = (Span[0] == StartV);

			double TotalLen = 0.0;
			TArray<double> CumLen;
			CumLen.SetNum(Span.Num());
			CumLen[0] = 0.0;
			for (int32 k = 1; k < Span.Num(); ++k)
			{
				TotalLen += Distance(Mesh.GetVertex(Span[k - 1]), Mesh.GetVertex(Span[k]));
				CumLen[k] = TotalLen;
			}

			for (int32 k = 1; k < Span.Num() - 1; ++k)
			{
				const double T = (TotalLen > KINDA_SMALL_NUMBER) ? (CumLen[k] / TotalLen) : (double(k) / double(Span.Num() - 1));
				const float Alpha = static_cast<float>(bForward ? T : (1.0 - T));
				VertUV.Add(Span[k], FMath::Lerp(CornerUV[e], CornerUV[(e + 1) % 4], Alpha));
			}
		}

		const FGroupTopology::FGroup* Group = Topology.FindGroupByID(GroupID);
		if (!Group)
		{
			return;
		}

		// Vertices strictly inside the face (not on any of the 4 edges) are mapped with the affine frame spanned by
		// corners 0 / 1 / 3, in the SAME UV frame as the corners (so they follow the quad's offset, rotation and scale).
		const FVector3d P0 = Mesh.GetVertex(CornerVerts[0]);
		const FVector3d EdgeU = Mesh.GetVertex(CornerVerts[1]) - P0;
		const FVector3d EdgeV = Mesh.GetVertex(CornerVerts[3]) - P0;
		const FVector2f UV0 = CornerUV[0];
		const FVector2f DeltaU = CornerUV[1] - CornerUV[0];
		const FVector2f DeltaV = CornerUV[3] - CornerUV[0];
		const double UU = EdgeU.Dot(EdgeU);
		const double VV = EdgeV.Dot(EdgeV);
		const double UVDot = EdgeU.Dot(EdgeV);
		const double Det = UU * VV - UVDot * UVDot;

		auto InteriorUV = [&](int32 Vid) -> FVector2f
		{
			if (FMath::Abs(Det) <= UE_DOUBLE_SMALL_NUMBER)
			{
				return UV0;
			}
			const FVector3d Rel = Mesh.GetVertex(Vid) - P0;
			const double RU = Rel.Dot(EdgeU);
			const double RV = Rel.Dot(EdgeV);
			const float S = static_cast<float>((RU * VV - RV * UVDot) / Det);
			const float T = static_cast<float>((RV * UU - RU * UVDot) / Det);
			return UV0 + DeltaU * S + DeltaV * T;
		};

		WriteGroupVertexUVs(Mesh, UVOverlay, Group->Triangles, VertUV, InteriorUV);
	}

	// Does the cyclic corner order of a quad polygroup run in the same direction as the winding of its triangles?
	static bool QuadCornersFollowWinding(const FDynamicMesh3& Mesh, const TArray<int32>& GroupTris, const TArray<int32>& CornerVerts)
	{
		const FVector3d P0 = Mesh.GetVertex(CornerVerts[0]);
		const FVector3d P1 = Mesh.GetVertex(CornerVerts[1]);
		const FVector3d P2 = Mesh.GetVertex(CornerVerts[2]);
		const FVector3d P3 = Mesh.GetVertex(CornerVerts[3]);
		// FDynamicMesh3 triangle normals are (C-A)x(B-A); build the polygon normal with the same convention
		const FVector3d PolyNormal = (P2 - P0).Cross(P1 - P0) + (P3 - P0).Cross(P2 - P0);
		return PolyNormal.Dot(FAnvilMeshOps::ComputeGroupAverageNormal(Mesh, GroupTris)) > 0.0;
	}

	// Reorder the 4 corners (and matching edges) of a quad so that laying them out as (0,0) (W,0) (W,H) (0,H) gives a
	// texture that is NOT mirrored and whose V axis points the same way as the planar projection's (down on walls).
	// Without this the result depends on where the boundary loop happens to start and which way it runs.
	static void OrientQuadCornersUpright(const FDynamicMesh3& Mesh, const TArray<int32>& GroupTris, TArray<int32>& CornerVerts, TArray<int32>& GroupEdges)
	{
		if (CornerVerts.Num() != 4 || GroupEdges.Num() != 4)
		{
			return;
		}

		// With UE's winding, an un-mirrored mapping needs the corner order to run AGAINST the triangle winding
		if (QuadCornersFollowWinding(Mesh, GroupTris, CornerVerts))
		{
			// Reverse the cycle, keeping edge i between corners i and i+1
			const TArray<int32> V = CornerVerts;
			const TArray<int32> E = GroupEdges;
			CornerVerts = { V[0], V[3], V[2], V[1] };
			GroupEdges = { E[3], E[2], E[1], E[0] };
		}

		FVector3d AxisU, AxisV;
		FAnvilMeshOps::GetOrthonormalBasisForNormal(FAnvilMeshOps::ComputeGroupAverageNormal(Mesh, GroupTris), AxisU, AxisV);

		// Pick the start corner whose "V edge" (corner 0 -> corner 3) best matches the projection's V axis
		int32 BestStart = 0;
		double BestScore = -TNumericLimits<double>::Max();
		for (int32 Start = 0; Start < 4; ++Start)
		{
			FVector3d Dir = Mesh.GetVertex(CornerVerts[(Start + 3) % 4]) - Mesh.GetVertex(CornerVerts[Start]);
			if (!Dir.Normalize())
			{
				continue;
			}
			const double Score = Dir.Dot(AxisV);
			if (Score > BestScore + 1e-6)
			{
				BestScore = Score;
				BestStart = Start;
			}
		}
		if (BestStart != 0)
		{
			const TArray<int32> V = CornerVerts;
			const TArray<int32> E = GroupEdges;
			for (int32 i = 0; i < 4; ++i)
			{
				CornerVerts[i] = V[(i + BestStart) % 4];
				GroupEdges[i] = E[(i + BestStart) % 4];
			}
		}
	}

	// Bring a freshly unwrapped UV island (its triangles own their UV elements) to world texel density, un-mirror it if
	// needed and move its bounds' min corner to (OffsetU, 0). Returns the island's max U after placement.
	static float NormalizeAndPlaceIsland(const FDynamicMesh3& Mesh, FDynamicMeshUVOverlay* UVOverlay, const TArray<int32>& Tris, double SafeTile, float OffsetU)
	{
		TSet<int32> Elements;
		double Area3D = 0.0;
		double SignedAreaUV = 0.0;
		FBox2f Bounds(ForceInit);
		for (int32 Tid : Tris)
		{
			if (!Mesh.IsTriangle(Tid) || !UVOverlay->IsSetTriangle(Tid))
			{
				continue;
			}
			Area3D += Mesh.GetTriArea(Tid);
			const FIndex3i TriUV = UVOverlay->GetTriangle(Tid);
			FVector2f A, B, C;
			UVOverlay->GetTriElements(Tid, A, B, C);
			Bounds += A;
			Bounds += B;
			Bounds += C;
			SignedAreaUV += 0.5 * (static_cast<double>(B.X - A.X) * (C.Y - A.Y) - static_cast<double>(B.Y - A.Y) * (C.X - A.X));
			Elements.Add(TriUV.A);
			Elements.Add(TriUV.B);
			Elements.Add(TriUV.C);
		}
		if (Elements.Num() == 0 || !Bounds.bIsValid)
		{
			return OffsetU;
		}

		const double AbsAreaUV = FMath::Abs(SignedAreaUV);
		const double DesiredAreaUV = Area3D / (SafeTile * SafeTile);
		const float Scale = (AbsAreaUV > UE_DOUBLE_SMALL_NUMBER && DesiredAreaUV > UE_DOUBLE_SMALL_NUMBER)
			? static_cast<float>(FMath::Sqrt(DesiredAreaUV / AbsAreaUV))
			: 1.0f;
		// With UE's triangle winding an un-mirrored island has NEGATIVE signed UV area (same as the planar floor projection)
		const bool bMirrored = (SignedAreaUV > 0.0);

		const FVector2f Size = Bounds.GetSize() * Scale;
		for (int32 ElemID : Elements)
		{
			FVector2f P = (UVOverlay->GetElement(ElemID) - Bounds.Min) * Scale;
			if (bMirrored)
			{
				P.X = Size.X - P.X;
			}
			P.X += OffsetU;
			UVOverlay->SetElement(ElemID, P);
		}
		return OffsetU + Size.X;
	}
}

void FAnvilMeshOps::GetOrthonormalBasisForNormal(const FVector3d& Normal, FVector3d& OutTangentU, FVector3d& OutTangentV)
{
	FVector3d N = Normal;
	if (!N.Normalize())
	{
		N = FVector3d::UnitZ();
	}

	// Hammer / Source-2 axis-aligned projection convention:
	// Floors/ceilings (|Nz| dominant) project onto World X/Y; vertical walls project horizontally + World Z up.
	const double AbsX = FMath::Abs(N.X);
	const double AbsY = FMath::Abs(N.Y);
	const double AbsZ = FMath::Abs(N.Z);

	if (AbsZ >= AbsX && AbsZ >= AbsY)
	{
		OutTangentU = FVector3d::UnitX();
		OutTangentV = FVector3d::UnitY();
	}
	else if (AbsX >= AbsY)
	{
		OutTangentU = FVector3d::UnitY();
		OutTangentV = -FVector3d::UnitZ();
	}
	else
	{
		OutTangentU = FVector3d::UnitX();
		OutTangentV = -FVector3d::UnitZ();
	}

	// Orthogonalize against exact face normal for sloped faces
	OutTangentU = OutTangentU - N * OutTangentU.Dot(N);
	if (!OutTangentU.Normalize())
	{
		OutTangentU = FVector3d::UnitX();
	}
	OutTangentV = N.Cross(OutTangentU);
	OutTangentV.Normalize();
	// Ensure V points "down" on walls so upright textures aren't upside-down
	if (AbsZ < 0.707 && OutTangentV.Z > 0.0)
	{
		OutTangentV = -OutTangentV;
	}
}

void FAnvilMeshOps::ApplyBoxPlanarUVs(
	FDynamicMesh3& Mesh,
	const TArray<int32>* OptionalTriangles,
	double UnitsPerUVTile,
	const FTransform& ActorTransform,
	bool bWorldSpace)
{
	AAnvilMeshActor::EnsureMeshAttributes(Mesh);
	FDynamicMeshUVOverlay* UVOverlay = Mesh.Attributes()->PrimaryUV();
	if (!UVOverlay)
	{
		return;
	}

	const double SafeTile = FMath::Max(1.0, UnitsPerUVTile);

	// Group triangles by PolyGroup so each polygroup gets one clean continuous UV island
	TMap<int32, TArray<int32>> GroupToTris;
	if (OptionalTriangles)
	{
		for (int32 Tid : *OptionalTriangles)
		{
			if (Mesh.IsTriangle(Tid))
			{
				GroupToTris.FindOrAdd(Mesh.GetTriangleGroup(Tid)).Add(Tid);
			}
		}
	}
	else
	{
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			GroupToTris.FindOrAdd(Mesh.GetTriangleGroup(Tid)).Add(Tid);
		}
	}

	for (const TPair<int32, TArray<int32>>& Pair : GroupToTris)
	{
		const TArray<int32>& Tris = Pair.Value;
		if (Tris.Num() == 0)
		{
			continue;
		}

		FVector3d Normal = ComputeGroupAverageNormal(Mesh, Tris);
		if (bWorldSpace)
		{
			// Inverse-transpose transform: with non-uniform actor scale the world normal is not just the rotated local one,
			// and picking the wrong dominant axis here stretches the projection.
			Normal = VectorUtil::TransformNormal(ActorTransform, Normal);
			if (!Normal.Normalize())
			{
				Normal = FVector3d::UnitZ();
			}
		}

		FVector3d AxisU, AxisV;
		GetOrthonormalBasisForNormal(Normal, AxisU, AxisV);

		TMap<int32, int32> VertToElem;
		for (int32 Tid : Tris)
		{
			const FIndex3i TriV = Mesh.GetTriangle(Tid);
			FIndex3i TriUV;
			for (int32 j = 0; j < 3; ++j)
			{
				const int32 Vid = TriV[j];
				if (const int32* Found = VertToElem.Find(Vid))
				{
					TriUV[j] = *Found;
				}
				else
				{
					FVector3d Pos = Mesh.GetVertex(Vid);
					if (bWorldSpace)
					{
						Pos = FVector3d(ActorTransform.TransformPosition(FVector(Pos)));
					}
					const float U = static_cast<float>(Pos.Dot(AxisU) / SafeTile);
					const float V = static_cast<float>(Pos.Dot(AxisV) / SafeTile);
					const int32 NewElem = UVOverlay->AppendElement(FVector2f(U, V));
					VertToElem.Add(Vid, NewElem);
					TriUV[j] = NewElem;
				}
			}
			UVOverlay->SetTriangle(Tid, TriUV);
		}
	}
}

void FAnvilMeshOps::ApplyGroupPlanarUVs(
	FDynamicMesh3& Mesh,
	const TArray<int32>& GroupIDs,
	double UnitsPerUVTile,
	const FTransform& ActorTransform,
	bool bWorldSpace)
{
	TArray<int32> Tris;
	CollectTrianglesForGroups(Mesh, GroupIDs, Tris);
	if (Tris.Num() > 0)
	{
		ApplyBoxPlanarUVs(Mesh, &Tris, UnitsPerUVTile, ActorTransform, bWorldSpace);
	}
}

bool FAnvilMeshOps::UnwrapConforming(FDynamicMesh3& Mesh, const TArray<int32>& GroupIDs, double UnitsPerUVTile)
{
	AAnvilMeshActor::EnsureMeshAttributes(Mesh);
	TArray<int32> Tris;
	CollectTrianglesForGroups(Mesh, GroupIDs, Tris);
	if (Tris.Num() == 0)
	{
		return false;
	}

	FDynamicMeshUVOverlay* UVOverlay = Mesh.Attributes()->PrimaryUV();
	if (!UVOverlay)
	{
		return false;
	}
	const double SafeTile = FMath::Max(1.0, UnitsPerUVTile);

	// The conformal solver flattens exactly ONE connected patch per call (a selection of several separate faces solved
	// as one system gives garbage for all but one of them), and each patch comes out at an arbitrary scale.
	// So: unwrap every connected patch on its own, bring each to world texel density and lay them out side by side.
	FMeshConnectedComponents Components(&Mesh);
	Components.FindConnectedTriangles(Tris);

	FDynamicMeshUVEditor UVEditor(&Mesh, 0, true);
	TArray<int32> FailedTris;
	float NextIslandU = 0.0f;
	for (const FMeshConnectedComponents::FComponent& Component : Components)
	{
		FUVEditResult Result;
		if (UVEditor.SetTriangleUVsFromFreeBoundarySpectralConformal(Component.Indices, false, true, &Result))
		{
			NextIslandU = AnvilUVInternal::NormalizeAndPlaceIsland(Mesh, UVOverlay, Component.Indices, SafeTile, NextIslandU) + 0.25f;
		}
		else
		{
			FailedTris.Append(Component.Indices);
		}
	}

	if (FailedTris.Num() > 0)
	{
		// Fallback to planar projection where conformal fails (e.g. closed shell without seams)
		ApplyBoxPlanarUVs(Mesh, &FailedTris, UnitsPerUVTile, FTransform::Identity, false);
	}
	return true;
}

bool FAnvilMeshOps::UnwrapSquare(
	FDynamicMesh3& Mesh,
	const FGroupTopology& Topology,
	const TArray<int32>& GroupIDs,
	double UnitsPerUVTile)
{
	AAnvilMeshActor::EnsureMeshAttributes(Mesh);
	FDynamicMeshUVOverlay* UVOverlay = Mesh.Attributes()->PrimaryUV();
	if (!UVOverlay || GroupIDs.Num() == 0)
	{
		return false;
	}

	const double SafeTile = FMath::Max(1.0, UnitsPerUVTile);

	// Case 1: Multiple faces selected -> try Follow Quads (Length) first, then normalize into a crisp square/rect!
	if (GroupIDs.Num() > 1)
	{
		// Find an endpoint quad of the strip (one with <= 1 neighbor inside GroupIDs) so the strip lays out cleanly from start to end
		TSet<int32> GroupSet(GroupIDs);
		int32 EndpointGroup = GroupIDs[0];
		for (int32 Gid : GroupIDs)
		{
			int32 SelectedNbrs = 0;
			const FGroupTopology::FGroup* GroupInfo = Topology.FindGroupByID(Gid);
			if (!GroupInfo)
			{
				continue; // stale ID
			}
			const TArray<int32>& Nbrs = GroupInfo->NeighbourGroupIDs;
			for (int32 N : Nbrs)
			{
				if (GroupSet.Contains(N))
				{
					++SelectedNbrs;
				}
			}
			if (SelectedNbrs <= 1)
			{
				EndpointGroup = Gid;
				break;
			}
		}

		if (UnwrapFollowQuads(Mesh, Topology, GroupIDs, EndpointGroup, EAnvilFollowQuadsSpacing::LengthAvg, UnitsPerUVTile))
		{
			// Snap origin cleanly to (0, 0)
			FBox2f UVBounds;
			FVector2f WorldRef;
			TArray<FAnvilUVTriangle2D> DummyTris;
			if (GatherGroupUVData(Mesh, GroupIDs, UnitsPerUVTile, DummyTris, UVBounds, WorldRef))
			{
				TransformGroupUVs(Mesh, GroupIDs, UVBounds.Min, -UVBounds.Min, FVector2f(1.f, 1.f), 0.f, false, false);
			}
			return true;
		}
	}

	// Case 2: Single quad or arbitrary polygon -> straighten its 4 corners onto an axis-aligned rectangle!
	bool bAnyDone = false;
	for (int32 Gid : GroupIDs)
	{
		TArray<int32> CornerVerts, GroupEdges;
		if (AnvilUVInternal::ExtractQuadCorners(Mesh, Topology, Gid, CornerVerts, GroupEdges))
		{
			// Deterministic, un-mirrored, upright layout regardless of where the boundary loop starts / which way it runs
			if (const FGroupTopology::FGroup* QuadGroup = Topology.FindGroupByID(Gid))
			{
				AnvilUVInternal::OrientQuadCornersUpright(Mesh, QuadGroup->Triangles, CornerVerts, GroupEdges);
			}

			const FVector3d P0 = Mesh.GetVertex(CornerVerts[0]);
			const FVector3d P1 = Mesh.GetVertex(CornerVerts[1]);
			const FVector3d P2 = Mesh.GetVertex(CornerVerts[2]);
			const FVector3d P3 = Mesh.GetVertex(CornerVerts[3]);

			const double W0 = Distance(P0, P1);
			const double W1 = Distance(P3, P2);
			const double H0 = Distance(P0, P3);
			const double H1 = Distance(P1, P2);

			const float UMax = static_cast<float>(0.5 * (W0 + W1) / SafeTile);
			const float VMax = static_cast<float>(0.5 * (H0 + H1) / SafeTile);

			const FVector2f RectUV[4] = {
				FVector2f(0.f, 0.f),
				FVector2f(UMax, 0.f),
				FVector2f(UMax, VMax),
				FVector2f(0.f, VMax)
			};

			AnvilUVInternal::AssignQuadGroupCornerUVs(Mesh, Topology, UVOverlay, Gid, RectUV, CornerVerts, GroupEdges, UnitsPerUVTile);
			bAnyDone = true;
		}
		else
		{
			// Non-quad polygon: planar project onto PCA / primary edge axis and map bounding box to clean 0..W x 0..H rectangle
			TArray<int32> Tris;
			CollectTrianglesForGroups(Mesh, { Gid }, Tris);
			if (Tris.Num() > 0)
			{
				ApplyBoxPlanarUVs(Mesh, &Tris, UnitsPerUVTile, FTransform::Identity, false);
				FBox2f UVBounds;
				FVector2f WorldRef;
				TArray<FAnvilUVTriangle2D> DummyTris;
				if (GatherGroupUVData(Mesh, { Gid }, UnitsPerUVTile, DummyTris, UVBounds, WorldRef))
				{
					TransformGroupUVs(Mesh, { Gid }, UVBounds.Min, -UVBounds.Min, FVector2f(1.f, 1.f), 0.f, false, false);
				}
				bAnyDone = true;
			}
		}
	}

	return bAnyDone;
}

bool FAnvilMeshOps::UnwrapFollowQuads(
	FDynamicMesh3& Mesh,
	const FGroupTopology& Topology,
	const TArray<int32>& GroupIDs,
	int32 SeedGroupID,
	EAnvilFollowQuadsSpacing Spacing,
	double UnitsPerUVTile)
{
	AAnvilMeshActor::EnsureMeshAttributes(Mesh);
	FDynamicMeshUVOverlay* UVOverlay = Mesh.Attributes()->PrimaryUV();
	if (!UVOverlay || GroupIDs.Num() == 0)
	{
		return false;
	}

	const double SafeTile = FMath::Max(1.0, UnitsPerUVTile);

	struct FQuadInfo
	{
		int32 GroupID = INDEX_NONE;
		TArray<int32> CornerVerts; // 4 ordered corner MeshVertexIDs
		TArray<int32> GroupEdges;  // 4 ordered GroupEdgeIDs
		FVector2f CornerUV[4];
		bool bResolved = false;
	};

	TMap<int32, FQuadInfo> QuadMap;
	for (int32 Gid : GroupIDs)
	{
		FQuadInfo Info;
		Info.GroupID = Gid;
		if (AnvilUVInternal::ExtractQuadCorners(Mesh, Topology, Gid, Info.CornerVerts, Info.GroupEdges))
		{
			QuadMap.Add(Gid, MoveTemp(Info));
		}
	}

	if (QuadMap.Num() == 0)
	{
		// Fallback to planar if no quad polygroups exist in selection
		ApplyGroupPlanarUVs(Mesh, GroupIDs, UnitsPerUVTile, FTransform::Identity, false);
		return false;
	}

	// Pick seed quad (prefer SeedGroupID if valid quad, else first endpoint quad)
	int32 ActiveSeed = QuadMap.Contains(SeedGroupID) ? SeedGroupID : QuadMap.CreateConstIterator().Key();

	// Compute average lengths across all quads if LengthAvg mode is requested
	double GlobalAvgSide = 0.0;
	int32 SideCount = 0;
	for (const TPair<int32, FQuadInfo>& Pair : QuadMap)
	{
		const TArray<int32>& CV = Pair.Value.CornerVerts;
		for (int32 i = 0; i < 4; ++i)
		{
			GlobalAvgSide += Distance(Mesh.GetVertex(CV[i]), Mesh.GetVertex(CV[(i + 1) % 4]));
			++SideCount;
		}
	}
	if (SideCount > 0)
	{
		GlobalAvgSide /= static_cast<double>(SideCount);
	}

	// Resolve connected components of quads via BFS
	TSet<int32> Visited;
	float NextIslandOffsetX = 0.0f;

	TArray<int32> AllQuadIDs;
	QuadMap.GetKeys(AllQuadIDs);
	// Move ActiveSeed to front
	if (AllQuadIDs.Remove(ActiveSeed) > 0)
	{
		AllQuadIDs.Insert(ActiveSeed, 0);
	}

	for (int32 StartID : AllQuadIDs)
	{
		if (Visited.Contains(StartID))
		{
			continue;
		}

		FQuadInfo& Seed = QuadMap[StartID];

		// Orient seed quad cleanly so its shared edge with the first neighbor runs along V (vertical),
		// causing the strip to unroll neatly left-to-right along U!
		int32 SharedEdgeLocalIdx = 1; // Default right edge
		for (int32 e = 0; e < 4; ++e)
		{
			const FGroupTopology::FGroupEdge& GE = Topology.Edges[Seed.GroupEdges[e]];
			const int32 OtherG = GE.OtherGroupID(StartID);
			if (QuadMap.Contains(OtherG))
			{
				SharedEdgeLocalIdx = e;
				break;
			}
		}

		// Rotate corner arrays so SharedEdgeLocalIdx becomes index 1 (right vertical edge: Corner 1 -> Corner 2)
		const int32 RotShift = (SharedEdgeLocalIdx + 3) % 4;
		if (RotShift != 0)
		{
			TArray<int32> RotV, RotE;
			RotV.SetNum(4);
			RotE.SetNum(4);
			for (int32 i = 0; i < 4; ++i)
			{
				RotV[i] = Seed.CornerVerts[(i + RotShift) % 4];
				RotE[i] = Seed.GroupEdges[(i + RotShift) % 4];
			}
			Seed.CornerVerts = MoveTemp(RotV);
			Seed.GroupEdges = MoveTemp(RotE);
		}

		const FVector3d P0 = Mesh.GetVertex(Seed.CornerVerts[0]);
		const FVector3d P1 = Mesh.GetVertex(Seed.CornerVerts[1]);
		const FVector3d P2 = Mesh.GetVertex(Seed.CornerVerts[2]);
		const FVector3d P3 = Mesh.GetVertex(Seed.CornerVerts[3]);

		const double BaseU = 0.5 * (Distance(P0, P1) + Distance(P3, P2)) / SafeTile;
		const double BaseV = 0.5 * (Distance(P0, P3) + Distance(P1, P2)) / SafeTile;

		const float SeedW = static_cast<float>(FMath::Max(0.001, BaseU));
		const float SeedH = static_cast<float>(FMath::Max(0.001, BaseV));

		// The corner cycle may run with or against the triangle winding. Laying it out counter-clockwise in UV space is
		// only un-mirrored in the latter case, so flip V otherwise (the rest of the strip unfolds from the seed and
		// inherits its handedness).
		bool bFlipSeedV = false;
		if (const FGroupTopology::FGroup* SeedGroup = Topology.FindGroupByID(StartID))
		{
			bFlipSeedV = AnvilUVInternal::QuadCornersFollowWinding(Mesh, SeedGroup->Triangles, Seed.CornerVerts);
		}
		const float SeedV0 = bFlipSeedV ? SeedH : 0.0f;
		const float SeedV1 = bFlipSeedV ? 0.0f : SeedH;

		Seed.CornerUV[0] = FVector2f(NextIslandOffsetX, SeedV0);
		Seed.CornerUV[1] = FVector2f(NextIslandOffsetX + SeedW, SeedV0);
		Seed.CornerUV[2] = FVector2f(NextIslandOffsetX + SeedW, SeedV1);
		Seed.CornerUV[3] = FVector2f(NextIslandOffsetX, SeedV1);
		Seed.bResolved = true;
		Visited.Add(StartID);

		// BFS walk through neighbor quads
		TQueue<int32> Queue;
		Queue.Enqueue(StartID);

		float ComponentMaxU = NextIslandOffsetX + SeedW;

		while (!Queue.IsEmpty())
		{
			int32 CurID = INDEX_NONE;
			Queue.Dequeue(CurID);
			const FQuadInfo& Cur = QuadMap[CurID];

			for (int32 e = 0; e < 4; ++e)
			{
				const int32 GEId = Cur.GroupEdges[e];
				const FGroupTopology::FGroupEdge& GE = Topology.Edges[GEId];
				const int32 NbrID = GE.OtherGroupID(CurID);
				if (NbrID == IndexConstants::InvalidID || Visited.Contains(NbrID) || !QuadMap.Contains(NbrID))
				{
					continue;
				}

				FQuadInfo& Nbr = QuadMap[NbrID];

				// Current quad's shared edge goes from CurV_A -> CurV_B with UVs CurUV_A -> CurUV_B
				const int32 CurIdxA = e;
				const int32 CurIdxB = (e + 1) % 4;
				const int32 CurVA = Cur.CornerVerts[CurIdxA];
				const int32 CurVB = Cur.CornerVerts[CurIdxB];
				const FVector2f CurUVA = Cur.CornerUV[CurIdxA];
				const FVector2f CurUVB = Cur.CornerUV[CurIdxB];

				// Find matching corner indices in Nbr
				int32 NbrIdxA = Nbr.CornerVerts.IndexOfByKey(CurVA);
				int32 NbrIdxB = Nbr.CornerVerts.IndexOfByKey(CurVB);
				if (NbrIdxA == INDEX_NONE || NbrIdxB == INDEX_NONE)
				{
					continue;
				}

				// The other two corners in Nbr opposite to (NbrIdxA, NbrIdxB)
				// In a cyclic quad [0,1,2,3], if A and B are adjacent:
				// The vertex adjacent to A (not B) is OppA; the vertex adjacent to B (not A) is OppB.
				int32 NbrOppA = INDEX_NONE;
				int32 NbrOppB = INDEX_NONE;
				for (int32 k = 0; k < 4; ++k)
				{
					if (k == NbrIdxA || k == NbrIdxB) continue;
					const bool bAdjToA = ((k + 1) % 4 == NbrIdxA) || ((NbrIdxA + 1) % 4 == k);
					if (bAdjToA)
					{
						NbrOppA = k;
					}
					else
					{
						NbrOppB = k;
					}
				}
				if (NbrOppA == INDEX_NONE || NbrOppB == INDEX_NONE)
				{
					continue;
				}

				// Outward 2D UV direction perpendicular to shared edge in Cur (away from Cur's interior!)
				const FVector2f EdgeVecUV = CurUVB - CurUVA;
				const FVector2f CurCenterUV = 0.25f * (Cur.CornerUV[0] + Cur.CornerUV[1] + Cur.CornerUV[2] + Cur.CornerUV[3]);
				const FVector2f SharedMidUV = 0.5f * (CurUVA + CurUVB);

				FVector2f OutDir(-EdgeVecUV.Y, EdgeVecUV.X);
				if (!OutDir.Normalize())
				{
					OutDir = FVector2f(1.f, 0.f);
				}
				if (FVector2f::DotProduct(OutDir, SharedMidUV - CurCenterUV) < 0.0f)
				{
					OutDir = -OutDir;
				}

				// Compute advance distance in UV units based on Spacing mode!
				const double LenA = Distance(Mesh.GetVertex(Nbr.CornerVerts[NbrIdxA]), Mesh.GetVertex(Nbr.CornerVerts[NbrOppA]));
				const double LenB = Distance(Mesh.GetVertex(Nbr.CornerVerts[NbrIdxB]), Mesh.GetVertex(Nbr.CornerVerts[NbrOppB]));
				const double CurSpanLenUV = FVector2f::Distance(Cur.CornerUV[(e + 3) % 4], CurUVA);

				float StepA = 0.0f;
				float StepB = 0.0f;

				if (Spacing == EAnvilFollowQuadsSpacing::Even)
				{
					StepA = static_cast<float>(FMath::Max(0.001, CurSpanLenUV));
					StepB = StepA;
				}
				else if (Spacing == EAnvilFollowQuadsSpacing::LengthAvg)
				{
					const float AvgStep = static_cast<float>(FMath::Max(0.001, 0.5 * (LenA + LenB) / SafeTile));
					StepA = AvgStep;
					StepB = AvgStep;
				}
				else // Length (exact world arc length per side, keeping perpendicular straightness)
				{
					const float AvgStep = static_cast<float>(FMath::Max(0.001, 0.5 * (LenA + LenB) / SafeTile));
					StepA = AvgStep;
					StepB = AvgStep;
				}

				Nbr.CornerUV[NbrIdxA] = CurUVA;
				Nbr.CornerUV[NbrIdxB] = CurUVB;
				Nbr.CornerUV[NbrOppA] = CurUVA + OutDir * StepA;
				Nbr.CornerUV[NbrOppB] = CurUVB + OutDir * StepB;
				Nbr.bResolved = true;

				for (int32 c = 0; c < 4; ++c)
				{
					ComponentMaxU = FMath::Max(ComponentMaxU, Nbr.CornerUV[c].X);
				}

				Visited.Add(NbrID);
				Queue.Enqueue(NbrID);
			}
		}

		NextIslandOffsetX = ComponentMaxU + 0.25f;
	}

	// Write UVs for every resolved quad
	for (const TPair<int32, FQuadInfo>& Pair : QuadMap)
	{
		if (Pair.Value.bResolved)
		{
			AnvilUVInternal::AssignQuadGroupCornerUVs(
				Mesh, Topology, UVOverlay, Pair.Key,
				Pair.Value.CornerUV, Pair.Value.CornerVerts, Pair.Value.GroupEdges, UnitsPerUVTile);
		}
	}

	// Any remaining non-quad faces in GroupIDs get clean planar UVs
	TArray<int32> NonQuads;
	for (int32 Gid : GroupIDs)
	{
		if (!QuadMap.Contains(Gid))
		{
			NonQuads.Add(Gid);
		}
	}
	if (NonQuads.Num() > 0)
	{
		ApplyGroupPlanarUVs(Mesh, NonQuads, UnitsPerUVTile, FTransform::Identity, false);
	}

	return true;
}

void FAnvilMeshOps::TransformGroupUVs(
	FDynamicMesh3& Mesh,
	const TArray<int32>& GroupIDs,
	const FVector2f& PivotUV,
	const FVector2f& TranslateUV,
	const FVector2f& ScaleUV,
	float RotateDeg,
	bool bFlipH,
	bool bFlipV)
{
	AAnvilMeshActor::EnsureMeshAttributes(Mesh);
	FDynamicMeshUVOverlay* UVOverlay = Mesh.Attributes()->PrimaryUV();
	if (!UVOverlay || GroupIDs.Num() == 0)
	{
		return;
	}

	TArray<int32> Tris;
	CollectTrianglesForGroups(Mesh, GroupIDs, Tris);
	if (Tris.Num() == 0)
	{
		return;
	}

	// Ensure selected triangles have their own UV island elements so editing them doesn't drag unselected neighboring faces
	TSet<int32> TriSet(Tris);
	TMap<int32, int32> RemapSharedElems;
	TSet<int32> ElementsToTransform;

	for (int32 Tid : Tris)
	{
		if (!UVOverlay->IsSetTriangle(Tid))
		{
			continue;
		}
		FIndex3i TriUV = UVOverlay->GetTriangle(Tid);
		bool bModifiedTri = false;
		for (int32 j = 0; j < 3; ++j)
		{
			const int32 ElemID = TriUV[j];
			if (ElemID == IndexConstants::InvalidID) continue;

			if (const int32* Remapped = RemapSharedElems.Find(ElemID))
			{
				TriUV[j] = *Remapped;
				bModifiedTri = true;
				ElementsToTransform.Add(*Remapped);
				continue;
			}

			// Check if this UV element is used by any triangle OUTSIDE our selection
			bool bSharedOutside = false;
			Mesh.EnumerateVertexTriangles(UVOverlay->GetParentVertex(ElemID), [&](int32 OtherTid)
			{
				if (!TriSet.Contains(OtherTid) && UVOverlay->IsSetTriangle(OtherTid))
				{
					const FIndex3i OtherUV = UVOverlay->GetTriangle(OtherTid);
					if (OtherUV.A == ElemID || OtherUV.B == ElemID || OtherUV.C == ElemID)
					{
						bSharedOutside = true;
					}
				}
			});

			if (bSharedOutside)
			{
				const int32 DupElem = UVOverlay->AppendElement(UVOverlay->GetElement(ElemID));
				RemapSharedElems.Add(ElemID, DupElem);
				TriUV[j] = DupElem;
				bModifiedTri = true;
				ElementsToTransform.Add(DupElem);
			}
			else
			{
				ElementsToTransform.Add(ElemID);
			}
		}
		if (bModifiedTri)
		{
			UVOverlay->SetTriangle(Tid, TriUV);
		}
	}

	const float Rad = FMath::DegreesToRadians(RotateDeg);
	const float CosA = FMath::Cos(Rad);
	const float SinA = FMath::Sin(Rad);
	const float FlipX = bFlipH ? -1.0f : 1.0f;
	const float FlipY = bFlipV ? -1.0f : 1.0f;

	for (int32 ElemID : ElementsToTransform)
	{
		FVector2f P = UVOverlay->GetElement(ElemID) - PivotUV;
		P.X *= ScaleUV.X * FlipX;
		P.Y *= ScaleUV.Y * FlipY;
		if (!FMath::IsNearlyZero(RotateDeg))
		{
			const float RX = P.X * CosA - P.Y * SinA;
			const float RY = P.X * SinA + P.Y * CosA;
			P.X = RX;
			P.Y = RY;
		}
		P += PivotUV + TranslateUV;
		UVOverlay->SetElement(ElemID, P);
	}
}

void FAnvilMeshOps::NormalizeGroupUVsToWorldScale(FDynamicMesh3& Mesh, const TArray<int32>& GroupIDs, double UnitsPerUVTile)
{
	AAnvilMeshActor::EnsureMeshAttributes(Mesh);
	FDynamicMeshUVOverlay* UVOverlay = Mesh.Attributes()->PrimaryUV();
	if (!UVOverlay || GroupIDs.Num() == 0)
	{
		return;
	}

	TArray<int32> Tris;
	CollectTrianglesForGroups(Mesh, GroupIDs, Tris);
	if (Tris.Num() == 0)
	{
		return;
	}

	double TotalArea3D = 0.0;
	double TotalAreaUV = 0.0;
	FBox2f UVBounds(ForceInit);

	for (int32 Tid : Tris)
	{
		TotalArea3D += Mesh.GetTriArea(Tid);
		if (UVOverlay->IsSetTriangle(Tid))
		{
			FVector2f A, B, C;
			UVOverlay->GetTriElements(Tid, A, B, C);
			UVBounds += A;
			UVBounds += B;
			UVBounds += C;
			const FVector2f E1 = B - A;
			const FVector2f E2 = C - A;
			TotalAreaUV += 0.5 * FMath::Abs(static_cast<double>(E1.X) * E2.Y - static_cast<double>(E1.Y) * E2.X);
		}
	}

	const double SafeTile = FMath::Max(1.0, UnitsPerUVTile);
	const double DesiredAreaUV = TotalArea3D / (SafeTile * SafeTile);
	if (TotalAreaUV <= KINDA_SMALL_NUMBER || DesiredAreaUV <= KINDA_SMALL_NUMBER)
	{
		return;
	}

	const float ScaleFactor = static_cast<float>(FMath::Sqrt(DesiredAreaUV / TotalAreaUV));
	TransformGroupUVs(Mesh, GroupIDs, UVBounds.Min, FVector2f::ZeroVector, FVector2f(ScaleFactor, ScaleFactor), 0.f, false, false);
}

void FAnvilMeshOps::FitGroupUVsToUnitSquare(FDynamicMesh3& Mesh, const TArray<int32>& GroupIDs)
{
	FBox2f UVBounds;
	FVector2f WorldRef;
	TArray<FAnvilUVTriangle2D> Dummy;
	if (!GatherGroupUVData(Mesh, GroupIDs, 100.0, Dummy, UVBounds, WorldRef))
	{
		return;
	}
	const FVector2f Size = UVBounds.GetSize();
	const float SX = (Size.X > KINDA_SMALL_NUMBER) ? (1.0f / Size.X) : 1.0f;
	const float SY = (Size.Y > KINDA_SMALL_NUMBER) ? (1.0f / Size.Y) : 1.0f;
	TransformGroupUVs(Mesh, GroupIDs, UVBounds.Min, -UVBounds.Min, FVector2f(SX, SY), 0.f, false, false);
}

bool FAnvilMeshOps::GatherGroupUVData(
	const FDynamicMesh3& Mesh,
	const TArray<int32>& GroupIDs,
	double UnitsPerUVTile,
	TArray<FAnvilUVTriangle2D>& OutTriangles,
	FBox2f& OutUVBounds,
	FVector2f& OutWorldRefSize)
{
	OutTriangles.Reset();
	OutUVBounds = FBox2f(ForceInit);
	OutWorldRefSize = FVector2f(1.f, 1.f);

	if (!Mesh.HasAttributes() || !Mesh.Attributes()->PrimaryUV())
	{
		return false;
	}

	const FDynamicMeshUVOverlay* UVOverlay = Mesh.Attributes()->PrimaryUV();
	TArray<int32> Tris;
	CollectTrianglesForGroups(Mesh, GroupIDs, Tris);
	if (Tris.Num() == 0)
	{
		return false;
	}

	double TotalArea3D = 0.0;
	double TotalAreaUV = 0.0;

	OutTriangles.Reserve(Tris.Num());
	for (int32 Tid : Tris)
	{
		TotalArea3D += Mesh.GetTriArea(Tid);
		if (!UVOverlay->IsSetTriangle(Tid))
		{
			continue;
		}
		FAnvilUVTriangle2D Tri2D;
		UVOverlay->GetTriElements(Tid, Tri2D.A, Tri2D.B, Tri2D.C);
		OutTriangles.Add(Tri2D);
		OutUVBounds += Tri2D.A;
		OutUVBounds += Tri2D.B;
		OutUVBounds += Tri2D.C;

		const FVector2f E1 = Tri2D.B - Tri2D.A;
		const FVector2f E2 = Tri2D.C - Tri2D.A;
		TotalAreaUV += 0.5 * FMath::Abs(static_cast<double>(E1.X) * E2.Y - static_cast<double>(E1.Y) * E2.X);
	}

	if (OutTriangles.Num() == 0)
	{
		return false;
	}

	const double SafeTile = FMath::Max(1.0, UnitsPerUVTile);
	const double DesiredAreaUV = TotalArea3D / (SafeTile * SafeTile);
	const FVector2f CurSize = OutUVBounds.GetSize();
	if (TotalAreaUV > KINDA_SMALL_NUMBER && DesiredAreaUV > KINDA_SMALL_NUMBER)
	{
		const float Scale = static_cast<float>(FMath::Sqrt(DesiredAreaUV / TotalAreaUV));
		OutWorldRefSize = CurSize * Scale;
	}
	else
	{
		OutWorldRefSize = CurSize;
	}
	return true;
}

// =========================================================================
// Texture lock: plane mappings captured before an edit and re-applied after
// =========================================================================

namespace AnvilUVFrameLocal
{
	/** Triangles of each group, for the groups in OnlyGroups (all groups when null). */
	TMap<int32, TArray<int32>> BucketTriangles(const FDynamicMesh3& Mesh, const TArray<int32>* OnlyGroups)
	{
		TSet<int32> Wanted;
		if (OnlyGroups)
		{
			Wanted.Append(*OnlyGroups);
		}
		TMap<int32, TArray<int32>> Out;
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			const int32 Gid = Mesh.GetTriangleGroup(Tid);
			if (!OnlyGroups || Wanted.Contains(Gid))
			{
				Out.FindOrAdd(Gid).Add(Tid);
			}
		}
		return Out;
	}

	double Det3(const double A[3][3])
	{
		return A[0][0] * (A[1][1] * A[2][2] - A[1][2] * A[2][1])
			- A[0][1] * (A[1][0] * A[2][2] - A[1][2] * A[2][0])
			+ A[0][2] * (A[1][0] * A[2][1] - A[1][1] * A[2][0]);
	}

	/** Solves the 3x3 system M x = B (Cramer). False when M is singular. */
	bool Solve3(const double M[3][3], const FVector3d& B, FVector3d& X)
	{
		const double D = Det3(M);
		if (FMath::Abs(D) < 1e-12)
		{
			return false;
		}
		for (int32 Col = 0; Col < 3; ++Col)
		{
			double T[3][3];
			for (int32 r = 0; r < 3; ++r)
			{
				for (int32 c = 0; c < 3; ++c)
				{
					T[r][c] = (c == Col) ? B[r] : M[r][c];
				}
			}
			X[Col] = Det3(T) / D;
		}
		return true;
	}
}

void FAnvilMeshOps::CaptureUVFrames(const FDynamicMesh3& Mesh, const TArray<int32>* OnlyGroups, TMap<int32, FAnvilUVFrame>& OutFrames)
{
	OutFrames.Reset();
	const FDynamicMeshUVOverlay* UVs = Mesh.HasAttributes() ? Mesh.Attributes()->PrimaryUV() : nullptr;
	if (!UVs)
	{
		return;
	}

	for (const TPair<int32, TArray<int32>>& Pair : AnvilUVFrameLocal::BucketTriangles(Mesh, OnlyGroups))
	{
		FAnvilUVFrame& Frame = OutFrames.Add(Pair.Key);

		// Samples: one per UV element (a vertex on a seam inside the face gives two).
		TArray<TPair<FVector3d, FVector2f>> Samples;
		TSet<int32> SeenElements;
		FVector3d Sum = FVector3d::Zero();
		for (int32 Tid : Pair.Value)
		{
			if (!UVs->IsSetTriangle(Tid))
			{
				continue;
			}
			const FIndex3i Tri = Mesh.GetTriangle(Tid);
			const FIndex3i Elems = UVs->GetTriangle(Tid);
			for (int32 j = 0; j < 3; ++j)
			{
				if (!SeenElements.Contains(Elems[j]))
				{
					SeenElements.Add(Elems[j]);
					Samples.Emplace(Mesh.GetVertex(Tri[j]), UVs->GetElement(Elems[j]));
					Sum += Mesh.GetVertex(Tri[j]);
				}
			}
		}
		if (Samples.Num() < 3)
		{
			continue;
		}

		Frame.Origin = Sum / double(Samples.Num());
		Frame.Normal = ComputeGroupAverageNormal(Mesh, Pair.Value);
		GetOrthonormalBasisForNormal(Frame.Normal, Frame.AxisX, Frame.AxisY);

		// Least squares: [x y 1] . Row = uv, for U and V separately.
		double M[3][3] = {};
		FVector3d BU = FVector3d::Zero();
		FVector3d BV = FVector3d::Zero();
		FBox2f UVBox(ForceInit);
		for (const TPair<FVector3d, FVector2f>& S : Samples)
		{
			const FVector3d Rel = S.Key - Frame.Origin;
			const double P[3] = { Rel.Dot(Frame.AxisX), Rel.Dot(Frame.AxisY), 1.0 };
			for (int32 r = 0; r < 3; ++r)
			{
				for (int32 c = 0; c < 3; ++c)
				{
					M[r][c] += P[r] * P[c];
				}
				BU[r] += P[r] * S.Value.X;
				BV[r] += P[r] * S.Value.Y;
			}
			UVBox += S.Value;
		}
		if (!AnvilUVFrameLocal::Solve3(M, BU, Frame.RowU) || !AnvilUVFrameLocal::Solve3(M, BV, Frame.RowV))
		{
			continue;
		}

		// Valid only if the plane reproduces every UV: a bent unwrap is left to stretch instead of being replaced.
		const double Tol = 1e-3 * FMath::Max(1.0, double(UVBox.GetSize().GetMax()));
		bool bFits = true;
		for (const TPair<FVector3d, FVector2f>& S : Samples)
		{
			const FVector3d Rel = S.Key - Frame.Origin;
			const FVector3d P(Rel.Dot(Frame.AxisX), Rel.Dot(Frame.AxisY), 1.0);
			if (FMath::Abs(P.Dot(Frame.RowU) - S.Value.X) > Tol || FMath::Abs(P.Dot(Frame.RowV) - S.Value.Y) > Tol)
			{
				bFits = false;
				break;
			}
		}
		Frame.bValid = bFits;
	}
}

void FAnvilMeshOps::ApplyUVFrames(FDynamicMesh3& Mesh, const TMap<int32, FAnvilUVFrame>& Frames, const TArray<int32>& Groups, const TSet<int32>* FixedVertices)
{
	AAnvilMeshActor::EnsureMeshAttributes(Mesh);
	FDynamicMeshUVOverlay* UVs = Mesh.Attributes()->PrimaryUV();
	if (!UVs || Groups.Num() == 0)
	{
		return;
	}

	for (const TPair<int32, TArray<int32>>& Pair : AnvilUVFrameLocal::BucketTriangles(Mesh, &Groups))
	{
		const FAnvilUVFrame* Frame = Frames.Find(Pair.Key);
		if (!Frame || !Frame->bValid)
		{
			continue;
		}

		// The face may have tilted: turn its new positions back into the old plane before evaluating, around the
		// part of the face that stayed put (or its middle when all of it moved).
		TSet<int32> Verts;
		for (int32 Tid : Pair.Value)
		{
			const FIndex3i Tri = Mesh.GetTriangle(Tid);
			Verts.Add(Tri.A);
			Verts.Add(Tri.B);
			Verts.Add(Tri.C);
		}
		FVector3d FixedSum = FVector3d::Zero();
		FVector3d AllSum = FVector3d::Zero();
		int32 NumFixed = 0;
		for (int32 Vid : Verts)
		{
			AllSum += Mesh.GetVertex(Vid);
			if (FixedVertices && FixedVertices->Contains(Vid))
			{
				FixedSum += Mesh.GetVertex(Vid);
				++NumFixed;
			}
		}
		const FVector3d Pivot = NumFixed > 0 ? FixedSum / double(NumFixed) : AllSum / double(FMath::Max(1, Verts.Num()));

		const FVector3d NewNormal = ComputeGroupAverageNormal(Mesh, Pair.Value);
		const FQuat Unturn = (NewNormal.SquaredLength() > 0.5 && Frame->Normal.SquaredLength() > 0.5)
			? FQuat::FindBetweenNormals(NewNormal, Frame->Normal)
			: FQuat::Identity;

		TMap<int32, int32> VertToElem;
		for (int32 Tid : Pair.Value)
		{
			const FIndex3i Tri = Mesh.GetTriangle(Tid);
			FIndex3i TriUV;
			for (int32 j = 0; j < 3; ++j)
			{
				if (const int32* Found = VertToElem.Find(Tri[j]))
				{
					TriUV[j] = *Found;
					continue;
				}
				const FVector3d P = Pivot + Unturn.RotateVector(Mesh.GetVertex(Tri[j]) - Pivot);
				const FVector3d Rel = P - Frame->Origin;
				const FVector3d X(Rel.Dot(Frame->AxisX), Rel.Dot(Frame->AxisY), 1.0);
				const int32 Elem = UVs->AppendElement(FVector2f(float(X.Dot(Frame->RowU)), float(X.Dot(Frame->RowV))));
				VertToElem.Add(Tri[j], Elem);
				TriUV[j] = Elem;
			}
			UVs->SetTriangle(Tid, TriUV);
		}
	}
}

void FAnvilMeshOps::SplitNonPlanarGroups(FDynamicMesh3& Mesh, const TArray<int32>& Groups, double AngleToleranceDeg)
{
	const double CosTol = FMath::Cos(FMath::DegreesToRadians(AngleToleranceDeg));
	for (const TPair<int32, TArray<int32>>& Pair : AnvilUVFrameLocal::BucketTriangles(Mesh, &Groups))
	{
		const int32 Gid = Pair.Key;
		FMeshConnectedComponents Components(&Mesh);
		Components.FindConnectedTriangles(Pair.Value, [&](int32 T0, int32 T1)
		{
			return Mesh.GetTriangleGroup(T0) == Gid && Mesh.GetTriangleGroup(T1) == Gid &&
				Mesh.GetTriNormal(T0).Dot(Mesh.GetTriNormal(T1)) >= CosTol;
		});
		if (Components.Num() < 2)
		{
			continue;
		}
		// The biggest piece keeps the id, so a selection of the face keeps pointing at its main part.
		int32 Keep = 0;
		for (int32 c = 1; c < Components.Num(); ++c)
		{
			if (Components[c].Indices.Num() > Components[Keep].Indices.Num())
			{
				Keep = c;
			}
		}
		for (int32 c = 0; c < Components.Num(); ++c)
		{
			if (c == Keep)
			{
				continue;
			}
			const int32 NewGroup = Mesh.AllocateTriangleGroup();
			for (int32 Tid : Components[c].Indices)
			{
				Mesh.SetTriangleGroup(Tid, NewGroup);
			}
		}
	}
}

void FAnvilMeshOps::WrapUVsFromNeighbours(FDynamicMesh3& Mesh, const TArray<int32>& Groups, const TMap<int32, FAnvilUVFrame>& Known, double UnitsPerUVTile, bool bTakeMaterial)
{
	if (Groups.Num() == 0)
	{
		return;
	}
	TMap<int32, FAnvilUVFrame> Frames = Known;
	TMap<int32, TArray<int32>> Buckets = AnvilUVFrameLocal::BucketTriangles(Mesh, &Groups);
	TSet<int32> Todo;
	for (const TPair<int32, TArray<int32>>& Pair : Buckets)
	{
		Todo.Add(Pair.Key);
	}

	bool bProgress = true;
	while (bProgress && Todo.Num() > 0)
	{
		bProgress = false;
		for (auto It = Todo.CreateIterator(); It; ++It)
		{
			const int32 Gid = *It;
			const TArray<int32>& Tris = Buckets[Gid];

			// The textured neighbour this face shares the most edge length with.
			TMap<int32, double> SharedLength;
			TMap<int32, TSet<int32>> SharedVerts;
			TMap<int32, TMap<int32, double>> SharedMaterialLength;   // neighbour face -> its material along the shared edge -> length
			const FDynamicMeshMaterialAttribute* MatAttr = Mesh.HasAttributes() ? Mesh.Attributes()->GetMaterialID() : nullptr;
			for (int32 Tid : Tris)
			{
				const FIndex3i TriEdges = Mesh.GetTriEdges(Tid);
				for (int32 j = 0; j < 3; ++j)
				{
					const FIndex2i EdgeT = Mesh.GetEdgeT(TriEdges[j]);
					const int32 Other = EdgeT.A == Tid ? EdgeT.B : EdgeT.A;
					if (Other == IndexConstants::InvalidID)
					{
						continue;
					}
					const int32 Nbr = Mesh.GetTriangleGroup(Other);
					const FAnvilUVFrame* Frame = Nbr != Gid ? Frames.Find(Nbr) : nullptr;
					if (!Frame || !Frame->bValid)
					{
						continue;
					}
					const FIndex2i EdgeV = Mesh.GetEdgeV(TriEdges[j]);
					const double Len = Distance(Mesh.GetVertex(EdgeV.A), Mesh.GetVertex(EdgeV.B));
					SharedLength.FindOrAdd(Nbr) += Len;
					if (MatAttr)
					{
						SharedMaterialLength.FindOrAdd(Nbr).FindOrAdd(MatAttr->GetValue(Other)) += Len;
					}
					TSet<int32>& Verts = SharedVerts.FindOrAdd(Nbr);
					Verts.Add(EdgeV.A);
					Verts.Add(EdgeV.B);
				}
			}
			int32 Best = INDEX_NONE;
			double BestLength = 0.0;
			for (const TPair<int32, double>& L : SharedLength)
			{
				if (L.Value > BestLength)
				{
					BestLength = L.Value;
					Best = L.Key;
				}
			}
			if (Best == INDEX_NONE)
			{
				continue;
			}

			// The whole face takes one material: the one it continues. (Per triangle, the two halves of a bevel
			// strip could each pick a different neighbour and the strip would look torn.)
			if (bTakeMaterial && MatAttr)
			{
				int32 BestMat = INDEX_NONE;
				double BestMatLength = -1.0;
				for (const TPair<int32, double>& M : SharedMaterialLength[Best])
				{
					if (M.Value > BestMatLength)
					{
						BestMatLength = M.Value;
						BestMat = M.Key;
					}
				}
				if (BestMat != INDEX_NONE)
				{
					FDynamicMeshMaterialAttribute* Writable = Mesh.Attributes()->GetMaterialID();
					for (int32 Tid : Tris)
					{
						Writable->SetValue(Tid, BestMat);
					}
				}
			}

			// Fold the neighbour's mapping over the shared edge onto this face.
			TMap<int32, FAnvilUVFrame> Folded;
			Folded.Add(Gid, Frames[Best]);
			ApplyUVFrames(Mesh, Folded, { Gid }, &SharedVerts[Best]);

			// Its own plane mapping, for the faces further out.
			TMap<int32, FAnvilUVFrame> Own;
			const TArray<int32> Single = { Gid };
			CaptureUVFrames(Mesh, &Single, Own);
			if (const FAnvilUVFrame* Frame = Own.Find(Gid))
			{
				Frames.Add(Gid, *Frame);
			}
			It.RemoveCurrent();
			bProgress = true;
		}
	}

	// Islands with nothing textured around them.
	if (Todo.Num() > 0)
	{
		TArray<int32> Rest;
		for (int32 Gid : Todo)
		{
			Rest.Append(Buckets[Gid]);
		}
		ApplyBoxPlanarUVs(Mesh, &Rest, UnitsPerUVTile, FTransform::Identity, false);
	}
}
