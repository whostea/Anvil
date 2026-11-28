#include "Tests/AnvilSelfTestCommandlet.h"
#include "AnvilMeshOps.h"
#include "AnvilMeshActor.h"
#include "AnvilSettings.h"

#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "DynamicMeshEditor.h"
#include "GroupTopology.h"
#include "MeshQueries.h"

using namespace UE::Geometry;

DEFINE_LOG_CATEGORY_STATIC(LogAnvilSelfTest, Log, All);

namespace AnvilSelfTest
{
	constexpr double Tile = 100.0;

	struct FContext
	{
		int32 NumChecks = 0;
		int32 NumFailed = 0;

		void Check(bool bCondition, const FString& TestName, const FString& What)
		{
			++NumChecks;
			if (!bCondition)
			{
				++NumFailed;
				UE_LOG(LogAnvilSelfTest, Error, TEXT("FAIL  %s: %s"), *TestName, *What);
			}
		}
	};

	double Volume(const FDynamicMesh3& Mesh)
	{
		return TMeshQueries<FDynamicMesh3>::GetVolumeArea(Mesh).X;
	}

	int32 NumGroups(const FDynamicMesh3& Mesh)
	{
		return FAnvilGroupTopology(&Mesh).Groups.Num();
	}

	/** Structural sanity that every operation must preserve. */
	void Validate(FContext& Ctx, const FString& TestName, const FDynamicMesh3& Mesh, bool bExpectClosed)
	{
		Ctx.Check(Mesh.TriangleCount() > 0, TestName, TEXT("mesh is empty"));
		Ctx.Check(Mesh.CheckValidity(FDynamicMesh3::FValidityOptions::Permissive(), EValidityCheckFailMode::ReturnOnly), TestName, TEXT("FDynamicMesh3::CheckValidity failed"));

		int32 Degenerate = 0, NoGroup = 0, NoUV = 0, BadUV = 0, NoMaterial = 0;
		const FDynamicMeshAttributeSet* Attribs = Mesh.Attributes();
		const FDynamicMeshUVOverlay* UVs = Attribs ? Attribs->PrimaryUV() : nullptr;
		const FDynamicMeshMaterialAttribute* Materials = (Attribs && Attribs->HasMaterialID()) ? Attribs->GetMaterialID() : nullptr;
		Ctx.Check(Mesh.HasTriangleGroups(), TestName, TEXT("mesh lost its triangle groups"));
		Ctx.Check(UVs != nullptr, TestName, TEXT("mesh has no UV layer"));
		Ctx.Check(Materials != nullptr, TestName, TEXT("mesh has no material id attribute"));

		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			if (Mesh.GetTriArea(Tid) < 1e-7)
			{
				++Degenerate;
			}
			if (Mesh.HasTriangleGroups() && Mesh.GetTriangleGroup(Tid) < 0)
			{
				++NoGroup;
			}
			if (UVs)
			{
				if (!UVs->IsSetTriangle(Tid))
				{
					++NoUV;
				}
				else
				{
					const FIndex3i UVTri = UVs->GetTriangle(Tid);
					for (int32 k = 0; k < 3; ++k)
					{
						const FVector2f UV = UVs->GetElement(UVTri[k]);
						if (!FMath::IsFinite(UV.X) || !FMath::IsFinite(UV.Y))
						{
							++BadUV;
						}
					}
				}
			}
			if (Materials && Materials->GetValue(Tid) < 0)
			{
				++NoMaterial;
			}
		}
		Ctx.Check(Degenerate == 0, TestName, FString::Printf(TEXT("%d degenerate triangles"), Degenerate));
		Ctx.Check(NoGroup == 0, TestName, FString::Printf(TEXT("%d triangles without a polygroup"), NoGroup));
		Ctx.Check(NoUV == 0, TestName, FString::Printf(TEXT("%d triangles without UVs"), NoUV));
		Ctx.Check(BadUV == 0, TestName, FString::Printf(TEXT("%d non-finite UV values"), BadUV));
		Ctx.Check(NoMaterial == 0, TestName, FString::Printf(TEXT("%d triangles with a negative material id"), NoMaterial));

		if (bExpectClosed)
		{
			Ctx.Check(Mesh.IsClosed(), TestName, TEXT("mesh is not closed (open boundary edges)"));
			Ctx.Check(Volume(Mesh) > 0.0, TestName, FString::Printf(TEXT("volume %.2f is not positive (inverted winding)"), Volume(Mesh)));
		}
	}

	void ExpectNear(FContext& Ctx, const FString& TestName, const TCHAR* What, double Actual, double Expected, double RelTol = 1e-3)
	{
		const double Tol = FMath::Max(1.0, FMath::Abs(Expected) * RelTol);
		Ctx.Check(FMath::Abs(Actual - Expected) <= Tol, TestName, FString::Printf(TEXT("%s is %.3f, expected %.3f"), What, Actual, Expected));
	}

	/** 256 x 256 x 128 box sitting on Z = 0, the same shape the Block tool makes. */
	FDynamicMesh3 MakeBox()
	{
		FDynamicMesh3 Mesh;
		FAnvilMeshOps::BuildBox(Mesh, FVector3d(-128, -128, 0), FVector3d(128, 128, 128), Tile);
		AAnvilMeshActor::EnsureMeshAttributes(Mesh);
		return Mesh;
	}
	constexpr double BoxVolume = 256.0 * 256.0 * 128.0;

	/** Polygroup whose average normal points along Dir. */
	int32 FindGroupFacing(const FDynamicMesh3& Mesh, const FVector3d& Dir)
	{
		const FAnvilGroupTopology Topo(&Mesh);
		int32 Best = INDEX_NONE;
		double BestDot = 0.9;
		for (const FGroupTopology::FGroup& Group : Topo.Groups)
		{
			const double Dot = FAnvilMeshOps::ComputeGroupAverageNormal(Mesh, Group.Triangles).Dot(Dir);
			if (Dot > BestDot)
			{
				BestDot = Dot;
				Best = Group.GroupID;
			}
		}
		return Best;
	}

	/** Topology edge shared by the two faces pointing along DirA and DirB. */
	int32 FindEdgeBetween(const FDynamicMesh3& Mesh, const FGroupTopology& Topo, const FVector3d& DirA, const FVector3d& DirB)
	{
		const int32 GroupA = FindGroupFacing(Mesh, DirA);
		const int32 GroupB = FindGroupFacing(Mesh, DirB);
		for (int32 Eid = 0; Eid < Topo.Edges.Num(); ++Eid)
		{
			const FIndex2i G = Topo.Edges[Eid].Groups;
			if ((G.A == GroupA && G.B == GroupB) || (G.A == GroupB && G.B == GroupA))
			{
				return Eid;
			}
		}
		return INDEX_NONE;
	}
}

UAnvilSelfTestCommandlet::UAnvilSelfTestCommandlet()
{
	IsClient = false;
	IsServer = false;
	IsEditor = true;
	LogToConsole = true;
}

int32 UAnvilSelfTestCommandlet::Main(const FString& Params)
{
	using namespace AnvilSelfTest;
	FContext Ctx;

	const FVector3d Up = FVector3d::UnitZ();
	const FVector3d Down = -FVector3d::UnitZ();
	const FVector3d Right = FVector3d::UnitY();
	const FVector3d Left = -FVector3d::UnitY();
	const FVector3d Front = FVector3d::UnitX();
	const FVector3d Back = -FVector3d::UnitX();

	// ---------------------------------------------------------------- primitives
	{
		struct FPrim { const TCHAR* Name; TFunction<void(FDynamicMesh3&)> Build; };
		const FPrim Prims[] = {
			{ TEXT("BuildBox"),      [](FDynamicMesh3& M) { FAnvilMeshOps::BuildBox(M, FVector3d(-128, -128, 0), FVector3d(128, 128, 128), Tile); } },
			{ TEXT("BuildCylinder"), [](FDynamicMesh3& M) { FAnvilMeshOps::BuildCylinder(M, 96.0, 192.0, 16, Tile); } },
			{ TEXT("BuildCylinder3"),[](FDynamicMesh3& M) { FAnvilMeshOps::BuildCylinder(M, 96.0, 192.0, 3, Tile); } },
			{ TEXT("BuildStairs"),   [](FDynamicMesh3& M) { FAnvilMeshOps::BuildStairs(M, 192.0, 256.0, 128.0, 8, Tile); } },
			{ TEXT("BuildStairs1"),  [](FDynamicMesh3& M) { FAnvilMeshOps::BuildStairs(M, 192.0, 256.0, 128.0, 1, Tile); } },
			{ TEXT("BuildWedge"),    [](FDynamicMesh3& M) { FAnvilMeshOps::BuildWedge(M, 192.0, 256.0, 128.0, Tile); } },
			{ TEXT("BuildArch"),     [](FDynamicMesh3& M) { FAnvilMeshOps::BuildArch(M, 256.0, 64.0, 192.0, 32.0, 8, Tile); } },
			{ TEXT("BuildSphere"),   [](FDynamicMesh3& M) { FAnvilMeshOps::BuildSphere(M, 96.0, 16, 8, Tile); } },
		};
		for (const FPrim& Prim : Prims)
		{
			FDynamicMesh3 Mesh;
			Prim.Build(Mesh);
			AAnvilMeshActor::EnsureMeshAttributes(Mesh);
			Validate(Ctx, Prim.Name, Mesh, true);
		}

		const FDynamicMesh3 Box = MakeBox();
		const FAnvilGroupTopology Topo(&Box);
		Ctx.Check(Topo.Groups.Num() == 6, TEXT("BuildBox"), FString::Printf(TEXT("%d faces, expected 6"), Topo.Groups.Num()));
		Ctx.Check(Topo.Edges.Num() == 12, TEXT("BuildBox"), FString::Printf(TEXT("%d edges, expected 12"), Topo.Edges.Num()));
		Ctx.Check(Topo.Corners.Num() == 8, TEXT("BuildBox"), FString::Printf(TEXT("%d corners, expected 8"), Topo.Corners.Num()));
		ExpectNear(Ctx, TEXT("BuildBox"), TEXT("volume"), Volume(Box), BoxVolume);
	}

	// ---------------------------------------------------------------- extrude
	{
		const TCHAR* Name = TEXT("ExtrudeFaces");
		FDynamicMesh3 Mesh = MakeBox();
		TArray<int32> Top, Side;
		const bool bOk = FAnvilMeshOps::ExtrudeFaces(Mesh, { FindGroupFacing(Mesh, Up) }, Up * 64.0, Tile, Top, Side);
		Ctx.Check(bOk, Name, TEXT("returned false"));
		Validate(Ctx, Name, Mesh, true);
		ExpectNear(Ctx, Name, TEXT("volume"), Volume(Mesh), BoxVolume + 256.0 * 256.0 * 64.0);
		Ctx.Check(Top.Num() == 1, Name, FString::Printf(TEXT("%d cap faces returned, expected 1"), Top.Num()));
		Ctx.Check(Side.Num() == 4, Name, FString::Printf(TEXT("%d side faces returned, expected 4"), Side.Num()));
		Ctx.Check(NumGroups(Mesh) == 10, Name, FString::Printf(TEXT("%d faces, expected 10"), NumGroups(Mesh)));
	}
	{
		// Zero-length extrude is what Shift+drag starts from: it must succeed and return the new cap.
		const TCHAR* Name = TEXT("ExtrudeFaces(zero)");
		FDynamicMesh3 Mesh = MakeBox();
		TArray<int32> Top, Side;
		const bool bOk = FAnvilMeshOps::ExtrudeFaces(Mesh, { FindGroupFacing(Mesh, Up) }, FVector3d::Zero(), Tile, Top, Side);
		Ctx.Check(bOk && Top.Num() == 1, Name, TEXT("zero-length extrude did not return one cap face"));
		Ctx.Check(Mesh.CheckValidity(FDynamicMesh3::FValidityOptions::Permissive(), EValidityCheckFailMode::ReturnOnly), Name, TEXT("CheckValidity failed"));
	}
	{
		const TCHAR* Name = TEXT("ExtrudeFaces(two adjacent)");
		FDynamicMesh3 Mesh = MakeBox();
		TArray<int32> Top, Side;
		const bool bOk = FAnvilMeshOps::ExtrudeFaces(Mesh, { FindGroupFacing(Mesh, Up), FindGroupFacing(Mesh, Front) }, FVector3d(32, 0, 32), Tile, Top, Side);
		Ctx.Check(bOk, Name, TEXT("returned false"));
		Validate(Ctx, Name, Mesh, true);
		Ctx.Check(Volume(Mesh) > BoxVolume, Name, TEXT("volume did not grow"));
	}

	// ---------------------------------------------------------------- inset
	{
		const TCHAR* Name = TEXT("InsetFaces");
		FDynamicMesh3 Mesh = MakeBox();
		TArray<int32> Inner;
		const bool bOk = FAnvilMeshOps::InsetFaces(Mesh, { FindGroupFacing(Mesh, Up) }, 16.0, Tile, Inner);
		Ctx.Check(bOk, Name, TEXT("returned false"));
		Validate(Ctx, Name, Mesh, true);
		ExpectNear(Ctx, Name, TEXT("volume"), Volume(Mesh), BoxVolume);
		Ctx.Check(Inner.Num() == 1, Name, FString::Printf(TEXT("%d inner faces returned, expected 1"), Inner.Num()));
		Ctx.Check(NumGroups(Mesh) == 10, Name, FString::Printf(TEXT("%d faces, expected 10"), NumGroups(Mesh)));
	}
	for (const FVector3d& Dir : { Up, Front })
	{
		// The ring an inset cuts out of a face is still that face's surface: its material, its texture running on
		// without a seam into the inner face, nothing moved on the face's outer corners.
		const FString Name = FString::Printf(TEXT("InsetFaces(keeps material and texture, %s)"), *Dir.ToString());
		FDynamicMesh3 Mesh = MakeBox();
		FDynamicMeshMaterialAttribute* Mat = Mesh.Attributes()->GetMaterialID();
		const int32 Face = FindGroupFacing(Mesh, Dir);
		FDynamicMeshUVOverlay* UVs = Mesh.Attributes()->PrimaryUV();
		// Shift the face's texture, so a fresh projection cannot match it by chance.
		TSet<int32> FaceElements;
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			if (Mesh.GetTriangleGroup(Tid) == Face)
			{
				const FIndex3i TE = UVs->GetTriangle(Tid);
				FaceElements.Append({ TE.A, TE.B, TE.C });
			}
		}
		for (int32 E : FaceElements)
		{
			UVs->SetElement(E, UVs->GetElement(E) + FVector2f(0.37f, 0.21f));
		}
		TMap<FVector3d, FVector2f> CornerUV;
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			const bool bFace = Mesh.GetTriangleGroup(Tid) == Face;
			Mat->SetValue(Tid, bFace ? 2 : 0);
			if (bFace)
			{
				const FIndex3i TV = Mesh.GetTriangle(Tid);
				const FIndex3i TE = UVs->GetTriangle(Tid);
				for (int32 j = 0; j < 3; ++j)
				{
					CornerUV.Add(Mesh.GetVertex(TV[j]), UVs->GetElement(TE[j]));
				}
			}
		}
		TArray<int32> Inner;
		Ctx.Check(FAnvilMeshOps::InsetFaces(Mesh, { Face }, 40.0, Tile, Inner), Name, TEXT("returned false"));
		Validate(Ctx, Name, Mesh, true);
		int32 WrongMaterial = 0;
		int32 Moved = 0;
		int32 Seams = 0;
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			if (Mesh.GetTriNormal(Tid).Dot(Dir) < 0.999)
			{
				continue;
			}
			WrongMaterial += Mat->GetValue(Tid) != 2 ? 1 : 0;
			const FIndex3i TV = Mesh.GetTriangle(Tid);
			const FIndex3i TE = UVs->GetTriangle(Tid);
			for (int32 j = 0; j < 3; ++j)
			{
				if (const FVector2f* Old = CornerUV.Find(Mesh.GetVertex(TV[j])))
				{
					Moved += (UVs->GetElement(TE[j]) - *Old).Length() > 1e-3f ? 1 : 0;
				}
			}
			const FIndex3i Nbrs = Mesh.GetTriNeighbourTris(Tid);
			for (int32 j = 0; j < 3; ++j)
			{
				if (Nbrs[j] == IndexConstants::InvalidID || Mesh.GetTriNormal(Nbrs[j]).Dot(Dir) < 0.999)
				{
					continue;
				}
				// Both triangles must give the shared corners the same UV.
				for (int32 k = 0; k < 2; ++k)
				{
					const int32 Vid = TV[(j + k) % 3];
					const FIndex3i NV = Mesh.GetTriangle(Nbrs[j]);
					const FIndex3i NE = UVs->GetTriangle(Nbrs[j]);
					const int32 NC = NV.A == Vid ? 0 : (NV.B == Vid ? 1 : 2);
					Seams += (UVs->GetElement(TE[(j + k) % 3]) - UVs->GetElement(NE[NC])).Length() > 1e-3f ? 1 : 0;
				}
			}
		}
		Ctx.Check(WrongMaterial == 0, Name, FString::Printf(TEXT("%d triangles of the face lost its material"), WrongMaterial));
		Ctx.Check(Moved == 0, Name, FString::Printf(TEXT("%d corners of the face moved in UV space"), Moved));
		Ctx.Check(Seams == 0, Name, FString::Printf(TEXT("%d texture jumps between the ring and the inner face"), Seams));
	}

	// ---------------------------------------------------------------- bevel
	for (int32 Segments : { 0, 1, 4 })
	{
		const FString Name = FString::Printf(TEXT("BevelEdges(segments=%d)"), Segments);
		FDynamicMesh3 Mesh = MakeBox();
		const FAnvilGroupTopology Topo(&Mesh);
		const int32 Edge = FindEdgeBetween(Mesh, Topo, Up, Front);
		Ctx.Check(Edge != INDEX_NONE, Name, TEXT("test setup: edge not found"));
		const bool bOk = FAnvilMeshOps::BevelEdges(Mesh, Topo, { Edge }, 16.0, Segments, 1.0, Tile);
		Ctx.Check(bOk, Name, TEXT("returned false"));
		Validate(Ctx, Name, Mesh, true);
		Ctx.Check(Volume(Mesh) < BoxVolume, Name, TEXT("volume did not shrink"));
	}
	{
		const TCHAR* Name = TEXT("BevelFaces");
		FDynamicMesh3 Mesh = MakeBox();
		const FAnvilGroupTopology Topo(&Mesh);
		const bool bOk = FAnvilMeshOps::BevelFaces(Mesh, Topo, { FindGroupFacing(Mesh, Up) }, 16.0, 2, 1.0, Tile);
		Ctx.Check(bOk, Name, TEXT("returned false"));
		Validate(Ctx, Name, Mesh, true);
		Ctx.Check(Volume(Mesh) < BoxVolume, Name, TEXT("volume did not shrink"));
	}

	// ---------------------------------------------------------------- open borders are straight edges
	{
		// Extruding one rim edge of a hole: the new quad has three free sides. Each must be an edge of its own,
		// so the outer one can be selected (and dragged by Shift+drag) without the two sides.
		const TCHAR* Name = TEXT("Topology(open border corners)");
		FDynamicMesh3 Mesh = MakeBox();
		FAnvilMeshOps::DeleteFaces(Mesh, { FindGroupFacing(Mesh, Up) });
		const FAnvilGroupTopology Before(&Mesh);
		int32 RimEdge = INDEX_NONE;
		for (int32 Eid = 0; Eid < Before.Edges.Num(); ++Eid)
		{
			const TArray<int32>& V = Before.Edges[Eid].Span.Vertices;
			if (Before.IsBoundaryEdge(Eid) && V.Num() == 2 && Mesh.GetVertex(V[0]).Z > 127.0 && Mesh.GetVertex(V[1]).Z > 127.0)
			{
				RimEdge = Eid;
				break;
			}
		}
		Ctx.Check(RimEdge != INDEX_NONE, Name, TEXT("every rim edge of the hole is an edge of its own"));
		if (RimEdge != INDEX_NONE)
		{
			Ctx.Check(FAnvilMeshOps::ExtrudeEdges(Mesh, Before, { RimEdge }, Up * 64.0, Tile), Name, TEXT("rim edge extrude returned false"));
			const FAnvilGroupTopology After(&Mesh);
			int32 Outer = 0;
			for (int32 Eid = 0; Eid < After.Edges.Num(); ++Eid)
			{
				const TArray<int32>& V = After.Edges[Eid].Span.Vertices;
				if (V.Num() == 2 && Mesh.GetVertex(V[0]).Z > 191.0 && Mesh.GetVertex(V[1]).Z > 191.0)
				{
					++Outer;
				}
			}
			Ctx.Check(Outer == 1, Name, FString::Printf(TEXT("%d edges run along the top of the extruded quad, expected exactly 1"), Outer));
		}
	}

	// ---------------------------------------------------------------- bevel keeps materials, flat faces, texture
	{
		const TCHAR* Name = TEXT("BevelEdges(corner)");
		FDynamicMesh3 Mesh = MakeBox();
		FDynamicMeshMaterialAttribute* Mat = Mesh.Attributes()->GetMaterialID();
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			Mat->SetValue(Tid, 3);
		}
		// Two edges that meet in one corner, like a wall's vertical edge and its top edge.
		const FAnvilGroupTopology Topo(&Mesh);
		const int32 E1 = FindEdgeBetween(Mesh, Topo, Up, Front);
		const int32 E2 = FindEdgeBetween(Mesh, Topo, Front, Right);
		const int32 FrontGroup = FindGroupFacing(Mesh, Front);

		TMap<int32, FAnvilUVFrame> FramesBefore;
		FAnvilMeshOps::CaptureUVFrames(Mesh, nullptr, FramesBefore);
		Ctx.Check(FramesBefore.Contains(FrontGroup) && FramesBefore[FrontGroup].bValid, Name, TEXT("box faces have a plane texture mapping"));

		Ctx.Check(FAnvilMeshOps::BevelEdges(Mesh, Topo, { E1, E2 }, 20.0, 0, 1.0, Tile), Name, TEXT("returned false"));
		Validate(Ctx, Name, Mesh, true);

		int32 WrongMaterial = 0;
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			WrongMaterial += Mat->GetValue(Tid) != 3 ? 1 : 0;
		}
		Ctx.Check(WrongMaterial == 0, Name, FString::Printf(TEXT("%d triangles lost the material of the faces they were cut from"), WrongMaterial));

		// Every face is flat: a bent face is an edge you can see but not select.
		const FAnvilGroupTopology After(&Mesh);
		int32 Bent = 0;
		for (const FGroupTopology::FGroup& Group : After.Groups)
		{
			const FVector3d N = FAnvilMeshOps::ComputeGroupAverageNormal(Mesh, Group.Triangles);
			for (int32 Tid : Group.Triangles)
			{
				if (Mesh.GetTriNormal(Tid).Dot(N) < 0.999)
				{
					++Bent;
					break;
				}
			}
		}
		Ctx.Check(Bent == 0, Name, FString::Printf(TEXT("%d faces are not flat"), Bent));

		// The front face got smaller but its texture did not move.
		TMap<int32, FAnvilUVFrame> FramesAfter;
		FAnvilMeshOps::CaptureUVFrames(Mesh, nullptr, FramesAfter);
		if (FramesAfter.Contains(FrontGroup) && FramesBefore.Contains(FrontGroup))
		{
			const FAnvilUVFrame& A = FramesBefore[FrontGroup];
			const FAnvilUVFrame& B = FramesAfter[FrontGroup];
			const FVector3d Probe(128.0, -40.0, 30.0);   // a point on the front face that the bevel did not touch
			auto Eval = [](const FAnvilUVFrame& F, const FVector3d& P)
			{
				const FVector3d R = P - F.Origin;
				const FVector3d X(R.Dot(F.AxisX), R.Dot(F.AxisY), 1.0);
				return FVector2d(X.Dot(F.RowU), X.Dot(F.RowV));
			};
			Ctx.Check(B.bValid && (Eval(A, Probe) - Eval(B, Probe)).Length() < 1e-3, Name, TEXT("the texture on the faces next to the bevel stayed where it was"));
		}
		else
		{
			Ctx.Check(false, Name, TEXT("the front face is still there after the bevel"));
		}
	}


	// ---------------------------------------------------------------- bevel of a pillar standing on a floor
	for (int32 Case = 0; Case < 4; ++Case)
	{
		const int32 Segments = (Case % 2) * 2;
		const bool bInsetPillar = Case >= 2;
		// A vertical edge whose bottom end is on another face (the floor): the cut in the floor must stay floor -
		// no sliver faces, floor material - and every new face must continue a neighbour's texture.
		const FString Name = FString::Printf(TEXT("BevelEdges(pillar on floor, %s, segments=%d)"), bInsetPillar ? TEXT("inset + extrude") : TEXT("box"), Segments);
		FDynamicMesh3 Mesh = MakeBox();
		FDynamicMeshMaterialAttribute* Mat = Mesh.Attributes()->GetMaterialID();
		int32 Floor = FindGroupFacing(Mesh, Down);
		FVector3d FloorDir = Down;
		if (bInsetPillar)
		{
			// The way a pillar is usually made: inset the top of a slab, pull the middle up.
			TArray<int32> Inner, Top, Side;
			FAnvilMeshOps::InsetFaces(Mesh, { FindGroupFacing(Mesh, Up) }, 80.0, Tile, Inner);
			FAnvilMeshOps::ExtrudeFaces(Mesh, Inner, Up * 288.0, Tile, Top, Side);
			FloorDir = Up;
			Floor = INDEX_NONE;   // the floor around the pillar is the four inset strips
		}
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			const bool bFloor = Mesh.GetTriNormal(Tid).Dot(FloorDir) > 0.999 && (!bInsetPillar || Mesh.GetTriCentroid(Tid).Z < 129.0);
			Mat->SetValue(Tid, bFloor ? 5 : 3);
		}
		const FAnvilGroupTopology Topo(&Mesh);
		int32 Edge = INDEX_NONE;
		if (bInsetPillar)
		{
			// A vertical pillar edge: both ends above the slab top or on it, running along Z.
			for (int32 Eid = 0; Eid < Topo.Edges.Num() && Edge == INDEX_NONE; ++Eid)
			{
				const TArray<int32>& V = Topo.Edges[Eid].Span.Vertices;
				const FVector3d A = Mesh.GetVertex(V[0]);
				const FVector3d B = Mesh.GetVertex(V.Last());
				if (FMath::Abs(A.X - B.X) < 0.01 && FMath::Abs(A.Y - B.Y) < 0.01 && FMath::Min(A.Z, B.Z) > 127.0 && FMath::Max(A.Z, B.Z) > 400.0)
				{
					Edge = Eid;
				}
			}
		}
		else
		{
			Edge = FindEdgeBetween(Mesh, Topo, Front, Right);
		}
		Ctx.Check(Edge != INDEX_NONE, Name, TEXT("test setup: pillar edge not found"));
		const int32 FacesBefore = NumGroups(Mesh);
		TSet<int32> OldGroups;
		for (const FGroupTopology::FGroup& G : Topo.Groups)
		{
			OldGroups.Add(G.GroupID);
		}
		Ctx.Check(FAnvilMeshOps::BevelEdges(Mesh, Topo, { Edge }, 24.0, Segments, 1.0, Tile), Name, TEXT("returned false"));
		Validate(Ctx, Name, Mesh, true);
		Ctx.Check(NumGroups(Mesh) == FacesBefore + Segments + 1, Name, FString::Printf(TEXT("%d faces, expected %d (no slivers)"), NumGroups(Mesh), FacesBefore + Segments + 1));

		int32 FloorTrisWrong = 0;
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			const bool bFloor = Mesh.GetTriNormal(Tid).Dot(FloorDir) > 0.999 && (!bInsetPillar || Mesh.GetTriCentroid(Tid).Z < 129.0);
			if (bFloor)
			{
				FloorTrisWrong += ((Floor != INDEX_NONE && Mesh.GetTriangleGroup(Tid) != Floor) || Mat->GetValue(Tid) != 5) ? 1 : 0;
			}
		}
		Ctx.Check(FloorTrisWrong == 0, Name, FString::Printf(TEXT("%d floor triangles are not part of the floor face / lost its material"), FloorTrisWrong));

		// Each new face shares an edge with some face across which the texture runs on without a jump.
		const FDynamicMeshUVOverlay* UVs = Mesh.Attributes()->PrimaryUV();
		TMap<int32, bool> NewGroupContinuous;
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			if (!OldGroups.Contains(Mesh.GetTriangleGroup(Tid)))
			{
				NewGroupContinuous.FindOrAdd(Mesh.GetTriangleGroup(Tid), false);
			}
		}
		for (int32 Eid : Mesh.EdgeIndicesItr())
		{
			const FIndex2i T = Mesh.GetEdgeT(Eid);
			if (T.B == IndexConstants::InvalidID)
			{
				continue;
			}
			const int32 GA = Mesh.GetTriangleGroup(T.A);
			const int32 GB = Mesh.GetTriangleGroup(T.B);
			if (GA == GB || (!NewGroupContinuous.Contains(GA) && !NewGroupContinuous.Contains(GB)))
			{
				continue;
			}
			const FIndex2i V = Mesh.GetEdgeV(Eid);
			bool bSame = true;
			for (int32 Vid : { V.A, V.B })
			{
				FVector2f UVA, UVB;
				for (int32 Side = 0; Side < 2; ++Side)
				{
					const int32 Tri = Side == 0 ? T.A : T.B;
					const FIndex3i TV = Mesh.GetTriangle(Tri);
					const FIndex3i TE = UVs->GetTriangle(Tri);
					const int32 Corner = TV.A == Vid ? 0 : (TV.B == Vid ? 1 : 2);
					(Side == 0 ? UVA : UVB) = UVs->GetElement(TE[Corner]);
				}
				bSame &= (UVA - UVB).Length() < 1e-3f;
			}
			if (bSame)
			{
				if (bool* C = NewGroupContinuous.Find(GA)) { *C = true; }
				if (bool* C = NewGroupContinuous.Find(GB)) { *C = true; }
			}
		}
		int32 Jumps = 0;
		for (const TPair<int32, bool>& G : NewGroupContinuous)
		{
			Jumps += G.Value ? 0 : 1;
		}
		Ctx.Check(NewGroupContinuous.Num() == Segments + 1, Name, FString::Printf(TEXT("%d new faces, expected %d"), NewGroupContinuous.Num(), Segments + 1));
		Ctx.Check(Jumps == 0, Name, FString::Printf(TEXT("%d new faces do not continue the texture of any neighbour"), Jumps));
	}


	// ---------------------------------------------------------------- rounded bevel of a pillar: no holes, nothing inside out
	for (int32 Segments = 1; Segments <= 5; ++Segments)
	{
		for (const double Width : { 12.0, 40.0 })
		{
			const FString Name = FString::Printf(TEXT("BevelEdges(pillar, rounded, segments=%d, width=%.0f)"), Segments, Width);
			FDynamicMesh3 Mesh = MakeBox();
			TArray<int32> Inner, Top, Side;
			FAnvilMeshOps::InsetFaces(Mesh, { FindGroupFacing(Mesh, Up) }, 80.0, Tile, Inner);
			FAnvilMeshOps::ExtrudeFaces(Mesh, Inner, Up * 288.0, Tile, Top, Side);
			const FAnvilGroupTopology Topo(&Mesh);
			int32 Edge = INDEX_NONE;
			for (int32 Eid = 0; Eid < Topo.Edges.Num() && Edge == INDEX_NONE; ++Eid)
			{
				const TArray<int32>& V = Topo.Edges[Eid].Span.Vertices;
				const FVector3d A = Mesh.GetVertex(V[0]);
				const FVector3d B = Mesh.GetVertex(V.Last());
				if (FMath::Abs(A.X - B.X) < 0.01 && FMath::Abs(A.Y - B.Y) < 0.01 && FMath::Max(A.Z, B.Z) > 400.0)
				{
					Edge = Eid;
				}
			}
			Ctx.Check(FAnvilMeshOps::BevelEdges(Mesh, Topo, { Edge }, Width, Segments, 1.0, Tile), Name, TEXT("returned false"));
			Validate(Ctx, Name, Mesh, true);

			// Every triangle faces out of the solid: a ray from just in front of it does not start inside.
			// For this shape (a slab with a pillar on it, both convex) "out" = away from the part it belongs to.
			int32 Inverted = 0;
			int32 Degenerate = 0;
			for (int32 Tid : Mesh.TriangleIndicesItr())
			{
				const FVector3d C = Mesh.GetTriCentroid(Tid);
				const FVector3d N = Mesh.GetTriNormal(Tid);
				if (Mesh.GetTriArea(Tid) < 1e-3)
				{
					++Degenerate;
					continue;
				}
				const bool bPillar = C.Z > 128.5 || (FMath::Abs(N.Z) < 0.5 && C.Z > 127.0 && FMath::Abs(C.X) < 49.0 && FMath::Abs(C.Y) < 49.0);
				const FVector3d Centre = bPillar ? FVector3d(0, 0, 272) : FVector3d(0, 0, 64);
				if (N.Dot(C - Centre) < 0.0)
				{
					++Inverted;
				}
			}
			Ctx.Check(Inverted == 0, Name, FString::Printf(TEXT("%d triangles face into the solid (they show as holes)"), Inverted));
			Ctx.Check(Degenerate == 0, Name, FString::Printf(TEXT("%d zero-area triangles"), Degenerate));
		}
	}


	// ---------------------------------------------------------------- bevel inside a room (inside-out brush)
	for (int32 Segments = 0; Segments <= 4; ++Segments)
	{
		// Rooms are brushes with their faces turned inwards. A bevel there must not tear the mesh or turn
		// triangles around either.
		const FString Name = FString::Printf(TEXT("BevelEdges(room, segments=%d)"), Segments);
		FDynamicMesh3 Mesh = MakeBox();
		FAnvilMeshOps::FlipNormals(Mesh);
		const FAnvilGroupTopology Topo(&Mesh);
		// Faces are flipped, so "facing Front" finds the back wall: any vertical edge will do.
		int32 Edge = INDEX_NONE;
		for (int32 Eid = 0; Eid < Topo.Edges.Num() && Edge == INDEX_NONE; ++Eid)
		{
			const TArray<int32>& V = Topo.Edges[Eid].Span.Vertices;
			const FVector3d A = Mesh.GetVertex(V[0]);
			const FVector3d B = Mesh.GetVertex(V.Last());
			if (FMath::Abs(A.X - B.X) < 0.01 && FMath::Abs(A.Y - B.Y) < 0.01)
			{
				Edge = Eid;
			}
		}
		Ctx.Check(FAnvilMeshOps::BevelEdges(Mesh, Topo, { Edge }, 24.0, Segments, 1.0, Tile), Name, TEXT("returned false"));
		int32 Open = 0;
		for (int32 Eid : Mesh.EdgeIndicesItr())
		{
			Open += Mesh.IsBoundaryEdge(Eid) ? 1 : 0;
		}
		Ctx.Check(Open == 0, Name, FString::Printf(TEXT("%d open edges (holes)"), Open));
		int32 Outward = 0;
		const FVector3d Centre(0, 0, 64);
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			if (Mesh.GetTriNormal(Tid).Dot(Mesh.GetTriCentroid(Tid) - Centre) > 0.0)
			{
				++Outward;
			}
		}
		Ctx.Check(Outward == 0, Name, FString::Printf(TEXT("%d triangles turned out of the room (they show as holes)"), Outward));
		const FDynamicMeshUVOverlay* UVs = Mesh.Attributes()->PrimaryUV();
		int32 Collapsed = 0;
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			FVector2f A, B, C;
			UVs->GetTriElements(Tid, A, B, C);
			Collapsed += (FMath::Abs((B - A) ^ (C - A)) < 1e-8f && Mesh.GetTriArea(Tid) > 1.0) ? 1 : 0;
		}
		Ctx.Check(Collapsed == 0, Name, FString::Printf(TEXT("%d triangles with collapsed UVs"), Collapsed));
	}


	// ---------------------------------------------------------------- bevel faces take one material, from the faces of the edge
	for (int32 Segments = 0; Segments <= 3; ++Segments)
	{
		// Every face of the box has its own material. The strip(s) of a vertical bevel touch four faces: the two
		// walls of the edge along their long sides, the top and bottom at their short ends. A strip must be one
		// material - a wall's - never half wall, half ceiling (the ceiling half looks like a hole).
		const FString Name = FString::Printf(TEXT("BevelEdges(materials per face, segments=%d)"), Segments);
		FDynamicMesh3 Mesh = MakeBox();
		FDynamicMeshMaterialAttribute* Mat = Mesh.Attributes()->GetMaterialID();
		const int32 FrontGroup = FindGroupFacing(Mesh, Front);
		const int32 RightGroup = FindGroupFacing(Mesh, Right);
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			const int32 G = Mesh.GetTriangleGroup(Tid);
			Mat->SetValue(Tid, G == FrontGroup ? 2 : (G == RightGroup ? 3 : (Mesh.GetTriNormal(Tid).Z > 0.5 ? 1 : 0)));
		}
		TSet<int32> OldGroups;
		const FAnvilGroupTopology Topo(&Mesh);
		for (const FGroupTopology::FGroup& G : Topo.Groups)
		{
			OldGroups.Add(G.GroupID);
		}
		Ctx.Check(FAnvilMeshOps::BevelEdges(Mesh, Topo, { FindEdgeBetween(Mesh, Topo, Front, Right) }, 24.0, Segments, 1.0, Tile), Name, TEXT("returned false"));

		TMap<int32, TSet<int32>> NewFaceMaterials;
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			if (!OldGroups.Contains(Mesh.GetTriangleGroup(Tid)))
			{
				NewFaceMaterials.FindOrAdd(Mesh.GetTriangleGroup(Tid)).Add(Mat->GetValue(Tid));
			}
		}
		int32 Mixed = 0;
		int32 Foreign = 0;
		for (const TPair<int32, TSet<int32>>& F : NewFaceMaterials)
		{
			Mixed += F.Value.Num() > 1 ? 1 : 0;
			for (int32 M : F.Value)
			{
				Foreign += (M != 2 && M != 3) ? 1 : 0;
			}
		}
		Ctx.Check(Mixed == 0, Name, FString::Printf(TEXT("%d new faces are made of more than one material"), Mixed));
		Ctx.Check(Foreign == 0, Name, FString::Printf(TEXT("%d new faces took the material of the top / bottom instead of a wall of the edge"), Foreign));
	}

	// ---------------------------------------------------------------- texture lock on a bent face
	{
		// An unwrapped face (scaled and shifted UVs) whose top edge is pushed out: the texture must keep its size
		// and stay put along the bottom edge instead of stretching.
		const TCHAR* Name = TEXT("ApplyUVFrames(hinged face)");
		FDynamicMesh3 Mesh = MakeBox();
		const int32 FrontGroup = FindGroupFacing(Mesh, Front);
		FDynamicMeshUVOverlay* UVs = Mesh.Attributes()->PrimaryUV();
		TArray<int32> FrontTris;
		FAnvilMeshOps::CollectTrianglesForGroups(Mesh, { FrontGroup }, FrontTris);
		TSet<int32> Elems;
		for (int32 Tid : FrontTris)
		{
			const FIndex3i E = UVs->GetTriangle(Tid);
			Elems.Add(E.A); Elems.Add(E.B); Elems.Add(E.C);
		}
		for (int32 E : Elems)
		{
			UVs->SetElement(E, UVs->GetElement(E) * 2.f + FVector2f(0.3f, 0.7f));
		}

		TMap<int32, FAnvilUVFrame> Frames;
		FAnvilMeshOps::CaptureUVFrames(Mesh, nullptr, Frames);
		Ctx.Check(Frames.Contains(FrontGroup) && Frames[FrontGroup].bValid, Name, TEXT("a scaled + shifted unwrap is still a plane mapping"));

		// Bottom-front vertex and top-front vertex at the same Y.
		auto UVAt = [&](const FVector3d& P) -> FVector2f
		{
			for (int32 Tid : FrontTris)
			{
				const FIndex3i T = Mesh.GetTriangle(Tid);
				const FIndex3i E = UVs->GetTriangle(Tid);
				for (int32 j = 0; j < 3; ++j)
				{
					if (DistanceSquared(Mesh.GetVertex(T[j]), P) < 1e-4)
					{
						return UVs->GetElement(E[j]);
					}
				}
			}
			return FVector2f(-999.f, -999.f);
		};
		const FVector2f BottomBefore = UVAt(FVector3d(128, -128, 0));
		const FVector2f TopBefore = UVAt(FVector3d(128, -128, 128));

		TSet<int32> Fixed;
		for (int32 Vid : Mesh.VertexIndicesItr())
		{
			FVector3d P = Mesh.GetVertex(Vid);
			if (P.X > 127.0 && P.Z > 127.0)
			{
				Mesh.SetVertex(Vid, P + FVector3d(96.0, 0.0, 0.0));   // push the top edge out: the face tilts
			}
			else
			{
				Fixed.Add(Vid);
			}
		}
		FAnvilMeshOps::ApplyUVFrames(Mesh, Frames, { FrontGroup }, &Fixed);

		const FVector2f BottomAfter = UVAt(FVector3d(128, -128, 0));
		const FVector2f TopAfter = UVAt(FVector3d(224, -128, 128));
		Ctx.Check((BottomAfter - BottomBefore).Length() < 1e-3, Name, TEXT("the texture stays put along the edge that did not move"));
		const double Ratio = (TopAfter - BottomAfter).Length() / FMath::Max(1e-6, double((TopBefore - BottomBefore).Length()));
		ExpectNear(Ctx, Name, TEXT("texture length along the tilted face / before (x1000)"), Ratio * 1000.0, FMath::Sqrt(128.0 * 128.0 + 96.0 * 96.0) / 128.0 * 1000.0, 1e-3);
	}

	// ---------------------------------------------------------------- loop cut
	for (int32 NumCuts : { 1, 3 })
	{
		const FString Name = FString::Printf(TEXT("InsertLoopCut(cuts=%d)"), NumCuts);
		FDynamicMesh3 Mesh = MakeBox();
		FAnvilGroupTopology Topo(&Mesh);
		const int32 Edge = FindEdgeBetween(Mesh, Topo, Up, Front);

		TArray<TPair<FVector3d, FVector3d>> Preview;
		const bool bPreview = FAnvilMeshOps::ComputeLoopCutPreview(Mesh, Topo, Edge, 0.5, NumCuts, Preview);
		Ctx.Check(bPreview, Name, TEXT("preview returned false"));
		Ctx.Check(Preview.Num() == 4 * NumCuts, Name, FString::Printf(TEXT("preview has %d segments, expected %d"), Preview.Num(), 4 * NumCuts));

		const bool bOk = FAnvilMeshOps::InsertLoopCut(Mesh, Topo, Edge, 0.5, NumCuts);
		Ctx.Check(bOk, Name, TEXT("returned false"));
		Validate(Ctx, Name, Mesh, true);
		ExpectNear(Ctx, Name, TEXT("volume"), Volume(Mesh), BoxVolume);
		const int32 Expected = 6 + 4 * NumCuts;
		Ctx.Check(NumGroups(Mesh) == Expected, Name, FString::Printf(TEXT("%d faces, expected %d"), NumGroups(Mesh), Expected));
	}

	// ---------------------------------------------------------------- dissolve / merge
	for (int32 NumCuts = 1; NumCuts <= 3; ++NumCuts)
	{
		const FString Name = FString::Printf(TEXT("DissolveEdges(loop cuts=%d)"), NumCuts);
		FDynamicMesh3 Mesh = MakeBox();
		{
			FAnvilGroupTopology Topo(&Mesh);
			FAnvilMeshOps::InsertLoopCut(Mesh, Topo, FindEdgeBetween(Mesh, Topo, Up, Front), 0.5, NumCuts);
		}
		// The loop cut made 4 new edges, each between two halves of an original face: both sides share a normal.
		const FAnvilGroupTopology Topo(&Mesh);
		TArray<int32> CutEdges;
		for (int32 Eid = 0; Eid < Topo.Edges.Num(); ++Eid)
		{
			const FIndex2i G = Topo.Edges[Eid].Groups;
			const FGroupTopology::FGroup* A = Topo.FindGroupByID(G.A);
			const FGroupTopology::FGroup* B = Topo.FindGroupByID(G.B);
			if (A && B && FAnvilMeshOps::ComputeGroupAverageNormal(Mesh, A->Triangles).Dot(FAnvilMeshOps::ComputeGroupAverageNormal(Mesh, B->Triangles)) > 0.99)
			{
				CutEdges.Add(Eid);
			}
		}
		Ctx.Check(CutEdges.Num() == 4 * NumCuts, Name, FString::Printf(TEXT("test setup: %d cut edges found, expected %d"), CutEdges.Num(), 4 * NumCuts));
		const bool bOk = FAnvilMeshOps::DissolveEdges(Mesh, Topo, CutEdges);
		Ctx.Check(bOk, Name, TEXT("returned false"));
		Validate(Ctx, Name, Mesh, true);
		ExpectNear(Ctx, Name, TEXT("volume"), Volume(Mesh), BoxVolume);
		Ctx.Check(NumGroups(Mesh) == 6, Name, FString::Printf(TEXT("%d faces after dissolving the loop, expected 6"), NumGroups(Mesh)));
		// The cut's vertices are no corners any more: left in, their triangle edges show as fake edges.
		Ctx.Check(Mesh.VertexCount() == 8 && Mesh.TriangleCount() == 12, Name,
			FString::Printf(TEXT("%d vertices / %d triangles after dissolving, expected the box's 8 / 12 (leftover cut vertices)"), Mesh.VertexCount(), Mesh.TriangleCount()));
		const FDynamicMeshUVOverlay* UVs = Mesh.Attributes()->PrimaryUV();
		int32 Collapsed = 0;
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			FVector2f A, B, C;
			UVs->GetTriElements(Tid, A, B, C);
			Collapsed += (FMath::Abs((B - A) ^ (C - A)) < 1e-8f) ? 1 : 0;
		}
		Ctx.Check(Collapsed == 0, Name, FString::Printf(TEXT("%d triangles with collapsed UVs"), Collapsed));
	}
	for (int32 Segments = 0; Segments <= 2; ++Segments)
	{
		// Bevel of a flat edge (between two faces in one plane, e.g. a loop cut): the strip is a face of its own
		// between two edges parallel to the old one, not split along a diagonal between the two sides.
		const FString Name = FString::Printf(TEXT("BevelEdges(flat loop, segments=%d)"), Segments);
		FDynamicMesh3 Mesh = MakeBox();
		{
			FAnvilGroupTopology Topo(&Mesh);
			FAnvilMeshOps::InsertLoopCut(Mesh, Topo, FindEdgeBetween(Mesh, Topo, Up, Front), 0.5, 1);
		}
		const FAnvilGroupTopology Topo(&Mesh);
		TArray<int32> CutEdges;
		for (int32 Eid = 0; Eid < Topo.Edges.Num(); ++Eid)
		{
			const FIndex2i G = Topo.Edges[Eid].Groups;
			const FGroupTopology::FGroup* A = Topo.FindGroupByID(G.A);
			const FGroupTopology::FGroup* B = Topo.FindGroupByID(G.B);
			if (A && B && FAnvilMeshOps::ComputeGroupAverageNormal(Mesh, A->Triangles).Dot(FAnvilMeshOps::ComputeGroupAverageNormal(Mesh, B->Triangles)) > 0.99)
			{
				CutEdges.Add(Eid);
			}
		}
		Ctx.Check(CutEdges.Num() == 4, Name, FString::Printf(TEXT("test setup: %d cut edges found, expected 4"), CutEdges.Num()));
		const int32 GroupsBefore = NumGroups(Mesh);
		Ctx.Check(FAnvilMeshOps::BevelEdges(Mesh, Topo, CutEdges, 20.0, Segments, 1.0, Tile), Name, TEXT("returned false"));
		Validate(Ctx, Name, Mesh, true);
		ExpectNear(Ctx, Name, TEXT("volume"), Volume(Mesh), BoxVolume);
		int32 Slanted = 0;
		FString Where;
		for (int32 Eid : Mesh.EdgeIndicesItr())
		{
			const FIndex2i T = Mesh.GetEdgeT(Eid);
			if (T.B == IndexConstants::InvalidID || Mesh.GetTriangleGroup(T.A) == Mesh.GetTriangleGroup(T.B))
			{
				continue;
			}
			const FIndex2i V = Mesh.GetEdgeV(Eid);
			const FVector3d D = (Mesh.GetVertex(V.B) - Mesh.GetVertex(V.A)).GetSafeNormal();
			if (FMath::Max3(FMath::Abs(D.X), FMath::Abs(D.Y), FMath::Abs(D.Z)) < 0.9999)
			{
				++Slanted;
				Where = Mesh.GetVertex(V.A).ToString() + TEXT(" -> ") + Mesh.GetVertex(V.B).ToString();
			}
		}
		Ctx.Check(Slanted == 0, Name, FString::Printf(TEXT("%d face edges run on a slant (a face cut along a diagonal), e.g. %s"), Slanted, *Where));
		Ctx.Check(NumGroups(Mesh) >= GroupsBefore + 4, Name, FString::Printf(TEXT("%d faces, expected at least %d (a strip for each bevelled edge)"), NumGroups(Mesh), GroupsBefore + 4));
	}
	{
		const TCHAR* Name = TEXT("SubdivideFaces+MergeFaces");
		FDynamicMesh3 Mesh = MakeBox();
		{
			const FAnvilGroupTopology Topo(&Mesh);
			const bool bOk = FAnvilMeshOps::SubdivideFaces(Mesh, Topo, { FindGroupFacing(Mesh, Up) }, 1, 1, Tile);
			Ctx.Check(bOk, Name, TEXT("subdivide returned false"));
		}
		Validate(Ctx, Name, Mesh, true);
		ExpectNear(Ctx, Name, TEXT("volume"), Volume(Mesh), BoxVolume);
		Ctx.Check(NumGroups(Mesh) == 9, Name, FString::Printf(TEXT("%d faces after 1x1 subdivide, expected 9"), NumGroups(Mesh)));

		TArray<int32> TopCells;
		{
			const FAnvilGroupTopology Topo(&Mesh);
			for (const FGroupTopology::FGroup& Group : Topo.Groups)
			{
				if (FAnvilMeshOps::ComputeGroupAverageNormal(Mesh, Group.Triangles).Dot(Up) > 0.99)
				{
					TopCells.Add(Group.GroupID);
				}
			}
		}
		Ctx.Check(TopCells.Num() == 4, Name, FString::Printf(TEXT("%d top cells, expected 4"), TopCells.Num()));
		const bool bMerged = FAnvilMeshOps::MergeFaces(Mesh, TopCells);
		Ctx.Check(bMerged, Name, TEXT("merge returned false"));
		Validate(Ctx, Name, Mesh, true);
		Ctx.Check(NumGroups(Mesh) == 6, Name, FString::Printf(TEXT("%d faces after merging back, expected 6"), NumGroups(Mesh)));
		Ctx.Check(Mesh.VertexCount() == 8, Name, FString::Printf(TEXT("%d vertices after merging back, expected 8 (leftover subdivide vertices)"), Mesh.VertexCount()));
		ExpectNear(Ctx, Name, TEXT("volume after merge"), Volume(Mesh), BoxVolume);
	}

	// ---------------------------------------------------------------- connect / knife
	{
		const TCHAR* Name = TEXT("ConnectElements(edges)");
		FDynamicMesh3 Mesh = MakeBox();
		const FAnvilGroupTopology Topo(&Mesh);
		TSet<int32> Edges;
		Edges.Add(FindEdgeBetween(Mesh, Topo, Up, Front));
		Edges.Add(FindEdgeBetween(Mesh, Topo, Up, Back));
		const bool bOk = FAnvilMeshOps::ConnectElements(Mesh, Topo, TSet<int32>(), Edges);
		Ctx.Check(bOk, Name, TEXT("returned false"));
		Validate(Ctx, Name, Mesh, true);
		Ctx.Check(NumGroups(Mesh) == 7, Name, FString::Printf(TEXT("%d faces, expected 7"), NumGroups(Mesh)));
	}
	{
		const TCHAR* Name = TEXT("ConnectElements(corners)");
		FDynamicMesh3 Mesh = MakeBox();
		const FAnvilGroupTopology Topo(&Mesh);
		// The two diagonal corners of the top face.
		TSet<int32> Corners;
		for (int32 Cid = 0; Cid < Topo.Corners.Num(); ++Cid)
		{
			const FVector3d P = Mesh.GetVertex(Topo.Corners[Cid].VertexID);
			if (P.Z > 127.0 && ((P.X > 0 && P.Y > 0) || (P.X < 0 && P.Y < 0)))
			{
				Corners.Add(Cid);
			}
		}
		Ctx.Check(Corners.Num() == 2, Name, TEXT("test setup: diagonal corners not found"));
		const bool bOk = FAnvilMeshOps::ConnectElements(Mesh, Topo, Corners, TSet<int32>());
		Ctx.Check(bOk, Name, TEXT("returned false"));
		Validate(Ctx, Name, Mesh, true);
		Ctx.Check(NumGroups(Mesh) == 7, Name, FString::Printf(TEXT("%d faces, expected 7"), NumGroups(Mesh)));
	}
	{
		const TCHAR* Name = TEXT("CutFaceBetweenPoints");
		FDynamicMesh3 Mesh = MakeBox();
		const FAnvilGroupTopology Topo(&Mesh);
		// Middle of the +X border of the top face to the middle of its -X border.
		const bool bOk = FAnvilMeshOps::CutFaceBetweenPoints(Mesh, Topo, FindGroupFacing(Mesh, Up), FVector3d(128, 0, 128), FVector3d(-128, 0, 128));
		Ctx.Check(bOk, Name, TEXT("returned false"));
		Validate(Ctx, Name, Mesh, true);
		ExpectNear(Ctx, Name, TEXT("volume"), Volume(Mesh), BoxVolume);
		Ctx.Check(NumGroups(Mesh) == 7, Name, FString::Printf(TEXT("%d faces, expected 7"), NumGroups(Mesh)));
	}

	// ---------------------------------------------------------------- clip
	{
		const TCHAR* Name = TEXT("ClipMeshByPlane(front)");
		FDynamicMesh3 Mesh = MakeBox();
		FAnvilMeshOps::ClipMeshByPlane(Mesh, nullptr, FVector3d(0, 0, 64), Front, EAnvilClipKeepMode::Front, true, Tile);
		Validate(Ctx, Name, Mesh, true);
		ExpectNear(Ctx, Name, TEXT("volume"), Volume(Mesh), BoxVolume * 0.5);
		Ctx.Check(Mesh.GetBounds().Min.X > -1.0, Name, FString::Printf(TEXT("kept the wrong side (min X = %.1f, expected 0)"), Mesh.GetBounds().Min.X));
	}
	{
		const TCHAR* Name = TEXT("ClipMeshByPlane(back)");
		FDynamicMesh3 Mesh = MakeBox();
		FAnvilMeshOps::ClipMeshByPlane(Mesh, nullptr, FVector3d(0, 0, 64), Front, EAnvilClipKeepMode::Back, true, Tile);
		Validate(Ctx, Name, Mesh, true);
		ExpectNear(Ctx, Name, TEXT("volume"), Volume(Mesh), BoxVolume * 0.5);
		Ctx.Check(Mesh.GetBounds().Max.X < 1.0, Name, FString::Printf(TEXT("kept the wrong side (max X = %.1f, expected 0)"), Mesh.GetBounds().Max.X));
	}
	{
		const TCHAR* Name = TEXT("ClipMeshByPlane(both)");
		FDynamicMesh3 Mesh = MakeBox();
		FDynamicMesh3 BackHalf;
		// Off-centre and tilted, so the two halves differ.
		const FVector3d Normal = FVector3d(1.0, 0.5, 0.0).GetSafeNormal();
		const bool bHasBack = FAnvilMeshOps::ClipMeshByPlane(Mesh, &BackHalf, FVector3d(32, 0, 64), Normal, EAnvilClipKeepMode::Both, true, Tile);
		Ctx.Check(bHasBack, Name, TEXT("returned false / no back half"));
		Validate(Ctx, Name, Mesh, true);
		Validate(Ctx, FString(Name) + TEXT(" back half"), BackHalf, true);
		ExpectNear(Ctx, Name, TEXT("sum of both volumes"), Volume(Mesh) + Volume(BackHalf), BoxVolume);
	}
	{
		const TCHAR* Name = TEXT("ClipMeshByPlane(no caps)");
		FDynamicMesh3 Mesh = MakeBox();
		FAnvilMeshOps::ClipMeshByPlane(Mesh, nullptr, FVector3d(0, 0, 64), Front, EAnvilClipKeepMode::Front, false, Tile);
		Validate(Ctx, Name, Mesh, false);
		Ctx.Check(!Mesh.IsClosed(), Name, TEXT("mesh is closed although capping was off"));
	}

	// ---------------------------------------------------------------- delete / fill / extrude edges
	{
		const TCHAR* Name = TEXT("DeleteFaces+FillOpenHoles");
		FDynamicMesh3 Mesh = MakeBox();
		Ctx.Check(FAnvilMeshOps::DeleteFaces(Mesh, { FindGroupFacing(Mesh, Up) }), Name, TEXT("delete returned false"));
		Validate(Ctx, Name, Mesh, false);
		Ctx.Check(!Mesh.IsClosed(), Name, TEXT("mesh still closed after deleting a face"));
		Ctx.Check(NumGroups(Mesh) == 5, Name, FString::Printf(TEXT("%d faces after delete, expected 5"), NumGroups(Mesh)));

		Ctx.Check(FAnvilMeshOps::FillOpenHoles(Mesh, Tile), Name, TEXT("fill returned false"));
		Validate(Ctx, Name, Mesh, true);
		ExpectNear(Ctx, Name, TEXT("volume"), Volume(Mesh), BoxVolume);
		Ctx.Check(NumGroups(Mesh) == 6, Name, FString::Printf(TEXT("%d faces after fill, expected 6"), NumGroups(Mesh)));
	}
	{
		const TCHAR* Name = TEXT("ExtrudeEdges");
		FDynamicMesh3 Mesh = MakeBox();
		FAnvilMeshOps::DeleteFaces(Mesh, { FindGroupFacing(Mesh, Up) });
		const FAnvilGroupTopology Topo(&Mesh);
		TArray<int32> OpenEdges;
		for (int32 Eid = 0; Eid < Topo.Edges.Num(); ++Eid)
		{
			const FIndex2i G = Topo.Edges[Eid].Groups;
			if (G.A == IndexConstants::InvalidID || G.B == IndexConstants::InvalidID)
			{
				OpenEdges.Add(Eid);
			}
		}
		Ctx.Check(OpenEdges.Num() == 4, Name, FString::Printf(TEXT("test setup: %d open edges, expected 4"), OpenEdges.Num()));
		const int32 TrisBefore = Mesh.TriangleCount();
		const bool bOk = FAnvilMeshOps::ExtrudeEdges(Mesh, Topo, { OpenEdges[0] }, Up * 64.0, Tile);
		Ctx.Check(bOk, Name, TEXT("returned false"));
		Validate(Ctx, Name, Mesh, false);
		Ctx.Check(Mesh.TriangleCount() == TrisBefore + 2, Name, FString::Printf(TEXT("%d triangles added, expected 2"), Mesh.TriangleCount() - TrisBefore));
		ExpectNear(Ctx, Name, TEXT("max Z"), Mesh.GetBounds().Max.Z, 192.0);
	}

	// ---------------------------------------------------------------- detach / weld / flip / mirror
	{
		const TCHAR* Name = TEXT("DetachFaces+WeldVertices");
		FDynamicMesh3 Mesh = MakeBox();
		Ctx.Check(FAnvilMeshOps::DetachFaces(Mesh, { FindGroupFacing(Mesh, Up) }), Name, TEXT("detach returned false"));
		Validate(Ctx, Name, Mesh, false);
		Ctx.Check(!Mesh.IsClosed(), Name, TEXT("mesh still closed after detaching a face"));
		Ctx.Check(Mesh.VertexCount() == 12, Name, FString::Printf(TEXT("%d vertices after detach, expected 12"), Mesh.VertexCount()));

		Ctx.Check(FAnvilMeshOps::WeldVertices(Mesh, 0.25), Name, TEXT("weld returned false"));
		Validate(Ctx, Name, Mesh, true);
		Ctx.Check(Mesh.VertexCount() == 8, Name, FString::Printf(TEXT("%d vertices after weld, expected 8"), Mesh.VertexCount()));
		ExpectNear(Ctx, Name, TEXT("volume"), Volume(Mesh), BoxVolume);
	}
	{
		const TCHAR* Name = TEXT("FlipNormals");
		FDynamicMesh3 Mesh = MakeBox();
		FAnvilMeshOps::FlipNormals(Mesh);
		Validate(Ctx, Name, Mesh, false);
		ExpectNear(Ctx, Name, TEXT("volume"), Volume(Mesh), -BoxVolume);
	}
	{
		const TCHAR* Name = TEXT("MirrorMesh");
		FDynamicMesh3 Mesh = MakeBox();
		FAnvilMeshOps::MirrorMesh(Mesh, FVector3d(-128, 0, 64), FVector3d::UnitX());
		Validate(Ctx, Name, Mesh, true);
		Ctx.Check(Volume(Mesh) > 0.0, Name, TEXT("mirrored mesh is inside out"));
	}

	// ---------------------------------------------------------------- bridge / extract / islands
	{
		const TCHAR* Name = TEXT("BridgeTwoFaces");
		// Two boxes side by side with a gap; bridge the faces that look at each other.
		FDynamicMesh3 Mesh = MakeBox();
		{
			FDynamicMesh3 Other;
			FAnvilMeshOps::BuildBox(Other, FVector3d(256, -128, 0), FVector3d(512, 128, 128), Tile);
			AAnvilMeshActor::EnsureMeshAttributes(Other);
			FDynamicMeshEditor Editor(&Mesh);
			FMeshIndexMappings Mappings;
			Editor.AppendMesh(&Other, Mappings);
		}
		Validate(Ctx, TEXT("AppendMesh(two boxes)"), Mesh, true);

		TArray<FDynamicMesh3> Islands;
		Ctx.Check(FAnvilMeshOps::SeparateConnectedIslands(Mesh, Islands) && Islands.Num() == 2, TEXT("SeparateConnectedIslands"), FString::Printf(TEXT("%d islands, expected 2"), Islands.Num()));
		for (const FDynamicMesh3& Island : Islands)
		{
			Validate(Ctx, TEXT("SeparateConnectedIslands"), Island, true);
			ExpectNear(Ctx, TEXT("SeparateConnectedIslands"), TEXT("island volume"), Volume(Island), BoxVolume);
		}

		// Face of the first box at X = 128 facing +X, face of the second box at X = 256 facing -X.
		const FAnvilGroupTopology Topo(&Mesh);
		int32 FaceA = INDEX_NONE, FaceB = INDEX_NONE;
		for (const FGroupTopology::FGroup& Group : Topo.Groups)
		{
			const FVector3d N = FAnvilMeshOps::ComputeGroupAverageNormal(Mesh, Group.Triangles);
			const FVector3d C = FAnvilMeshOps::ComputeGroupCentroid(Mesh, Group.Triangles);
			if (N.Dot(Front) > 0.99 && FMath::Abs(C.X - 128.0) < 1.0) FaceA = Group.GroupID;
			if (N.Dot(Back) > 0.99 && FMath::Abs(C.X - 256.0) < 1.0) FaceB = Group.GroupID;
		}
		Ctx.Check(FaceA != INDEX_NONE && FaceB != INDEX_NONE, Name, TEXT("test setup: facing faces not found"));
		const bool bOk = FAnvilMeshOps::BridgeTwoFaces(Mesh, Topo, FaceA, FaceB, Tile);
		Ctx.Check(bOk, Name, TEXT("returned false"));
		Validate(Ctx, Name, Mesh, true);
		ExpectNear(Ctx, Name, TEXT("volume"), Volume(Mesh), BoxVolume * 2.5);
	}
	{
		const TCHAR* Name = TEXT("ExtractFaces");
		FDynamicMesh3 Mesh = MakeBox();
		FDynamicMesh3 Extracted;
		const bool bOk = FAnvilMeshOps::ExtractFaces(Mesh, { FindGroupFacing(Mesh, Up) }, Extracted, true);
		Ctx.Check(bOk, Name, TEXT("returned false"));
		AAnvilMeshActor::EnsureMeshAttributes(Extracted);
		Validate(Ctx, Name, Mesh, false);
		Validate(Ctx, FString(Name) + TEXT(" extracted part"), Extracted, false);
		Ctx.Check(Extracted.TriangleCount() == 2, Name, FString::Printf(TEXT("extracted %d triangles, expected 2"), Extracted.TriangleCount()));
		Ctx.Check(Mesh.TriangleCount() == 10, Name, FString::Printf(TEXT("%d triangles left, expected 10"), Mesh.TriangleCount()));
	}

	// ---------------------------------------------------------------- selection queries
	{
		const TCHAR* Name = TEXT("Loops and rings");
		const FDynamicMesh3 Mesh = MakeBox();
		const FAnvilGroupTopology Topo(&Mesh);
		const int32 Edge = FindEdgeBetween(Mesh, Topo, Up, Front);

		TSet<int32> Loop, Ring, FaceLoop, Coplanar;
		FAnvilMeshOps::FindEdgeLoop(Topo, Edge, Loop);
		FAnvilMeshOps::FindEdgeRing(Topo, Edge, Ring);
		Ctx.Check(Loop.Contains(Edge), Name, TEXT("edge loop does not contain its seed edge"));
		Ctx.Check(Ring.Num() == 4, Name, FString::Printf(TEXT("edge ring has %d edges, expected 4"), Ring.Num()));

		FAnvilMeshOps::FindFaceLoop(Topo, FindGroupFacing(Mesh, Up), FindGroupFacing(Mesh, Front), FaceLoop);
		Ctx.Check(FaceLoop.Num() == 4, Name, FString::Printf(TEXT("face loop has %d faces, expected 4"), FaceLoop.Num()));

		FAnvilMeshOps::SelectCoplanarFaces(Mesh, Topo, FindGroupFacing(Mesh, Up), 10.0, false, Coplanar);
		Ctx.Check(Coplanar.Num() == 1, Name, FString::Printf(TEXT("coplanar flood on a box face selected %d faces, expected 1"), Coplanar.Num()));

		TSet<int32> Grown;
		Grown.Add(FindGroupFacing(Mesh, Up));
		FAnvilMeshOps::GrowFaceSelection(Topo, Grown);
		Ctx.Check(Grown.Num() == 5, Name, FString::Printf(TEXT("grow from one box face gave %d faces, expected 5"), Grown.Num()));
		FAnvilMeshOps::ShrinkFaceSelection(Topo, Grown);
		Ctx.Check(Grown.Num() == 1, Name, FString::Printf(TEXT("shrink back gave %d faces, expected 1"), Grown.Num()));
	}

	// ---------------------------------------------------------------- picking
	{
		const TCHAR* Name = TEXT("PickFace");
		const FDynamicMesh3 Mesh = MakeBox();
		const FAnvilGroupTopology Topo(&Mesh);
		// Rotated, non-uniformly scaled, translated actor: the pick must agree with the transformed geometry.
		const FTransform Xform(FRotator(0, 90, 0), FVector(1000, 2000, 300), FVector(2, 1, 0.5));
		const FVector WorldTopCenter = Xform.TransformPosition(FVector(0, 0, 128));

		int32 Group = INDEX_NONE;
		double Dist = 0.0;
		FVector Pos, Normal;
		const bool bHit = FAnvilMeshOps::PickFace(Mesh, Topo, Xform, FRay(WorldTopCenter + FVector(0, 0, 500), FVector(0, 0, -1)), false, Group, Dist, Pos, Normal);
		Ctx.Check(bHit, Name, TEXT("ray straight down onto the top face missed"));
		Ctx.Check(Group == FindGroupFacing(Mesh, Up), Name, TEXT("hit a face other than the top one"));
		ExpectNear(Ctx, Name, TEXT("hit distance"), Dist, 500.0);
		Ctx.Check(FVector::Dist(Pos, WorldTopCenter) < 0.5, Name, TEXT("hit position is off"));
		Ctx.Check(Normal.Z > 0.99, Name, FString::Printf(TEXT("hit normal is (%.2f %.2f %.2f), expected +Z"), Normal.X, Normal.Y, Normal.Z));

		// From below looking up, the top face is a back face: it must be skipped unless back faces are allowed,
		// in which case the bottom face (closer) wins.
		const bool bHitBottom = FAnvilMeshOps::PickFace(Mesh, Topo, Xform, FRay(Xform.TransformPosition(FVector(0, 0, -500)), FVector(0, 0, 1)), false, Group, Dist, Pos, Normal);
		Ctx.Check(bHitBottom && Group == FindGroupFacing(Mesh, Down), Name, TEXT("ray from below did not hit the bottom face"));
	}

	// ---------------------------------------------------------------- UVs
	{
		auto UVBounds = [](const FDynamicMesh3& Mesh, const TArray<int32>& Groups)
		{
			TArray<FAnvilUVTriangle2D> Tris;
			FBox2f Bounds(ForceInit);
			FVector2f WorldRef;
			FAnvilMeshOps::GatherGroupUVData(Mesh, Groups, Tile, Tris, Bounds, WorldRef);
			return Bounds;
		};

		{
			const TCHAR* Name = TEXT("ApplyGroupPlanarUVs");
			FDynamicMesh3 Mesh = MakeBox();
			const TArray<int32> Groups = { FindGroupFacing(Mesh, Up) };
			FAnvilMeshOps::ApplyGroupPlanarUVs(Mesh, Groups, Tile);
			Validate(Ctx, Name, Mesh, true);
			// A 256 x 256 face at 100 units per tile spans 2.56 tiles each way.
			const FBox2f Bounds = UVBounds(Mesh, Groups);
			ExpectNear(Ctx, Name, TEXT("UV width"), Bounds.GetSize().X, 2.56, 1e-2);
			ExpectNear(Ctx, Name, TEXT("UV height"), Bounds.GetSize().Y, 2.56, 1e-2);
		}
		{
			const TCHAR* Name = TEXT("ApplyBoxPlanarUVs");
			FDynamicMesh3 Mesh = MakeBox();
			FAnvilMeshOps::ApplyBoxPlanarUVs(Mesh, nullptr, Tile);
			Validate(Ctx, Name, Mesh, true);
			// Front face is 256 wide x 128 tall.
			const FBox2f Bounds = UVBounds(Mesh, { FindGroupFacing(Mesh, Front) });
			const FVector2f Size = Bounds.GetSize();
			ExpectNear(Ctx, Name, TEXT("UV long side"), FMath::Max(Size.X, Size.Y), 2.56, 1e-2);
			ExpectNear(Ctx, Name, TEXT("UV short side"), FMath::Min(Size.X, Size.Y), 1.28, 1e-2);
		}
		{
			const TCHAR* Name = TEXT("UnwrapSquare");
			FDynamicMesh3 Mesh = MakeBox();
			const FAnvilGroupTopology Topo(&Mesh);
			const TArray<int32> Groups = { FindGroupFacing(Mesh, Front) };
			Ctx.Check(FAnvilMeshOps::UnwrapSquare(Mesh, Topo, Groups, Tile), Name, TEXT("returned false"));
			Validate(Ctx, Name, Mesh, true);
			const FVector2f Size = UVBounds(Mesh, Groups).GetSize();
			ExpectNear(Ctx, Name, TEXT("UV long side"), FMath::Max(Size.X, Size.Y), 2.56, 1e-2);
			ExpectNear(Ctx, Name, TEXT("UV short side"), FMath::Min(Size.X, Size.Y), 1.28, 1e-2);
		}
		{
			const TCHAR* Name = TEXT("UnwrapFollowQuads");
			FDynamicMesh3 Mesh = MakeBox();
			const FAnvilGroupTopology Topo(&Mesh);
			// The four side faces form a quad strip 4 x 256 long and 128 tall.
			const TArray<int32> Groups = { FindGroupFacing(Mesh, Front), FindGroupFacing(Mesh, Right), FindGroupFacing(Mesh, Back), FindGroupFacing(Mesh, Left) };
			Ctx.Check(FAnvilMeshOps::UnwrapFollowQuads(Mesh, Topo, Groups, Groups[0], EAnvilFollowQuadsSpacing::Length, Tile), Name, TEXT("returned false"));
			Validate(Ctx, Name, Mesh, true);
			const FVector2f Size = UVBounds(Mesh, Groups).GetSize();
			ExpectNear(Ctx, Name, TEXT("UV strip length"), FMath::Max(Size.X, Size.Y), 10.24, 1e-2);
			ExpectNear(Ctx, Name, TEXT("UV strip height"), FMath::Min(Size.X, Size.Y), 1.28, 1e-2);
		}
		{
			const TCHAR* Name = TEXT("UnwrapConforming");
			FDynamicMesh3 Mesh = MakeBox();
			const TArray<int32> Groups = { FindGroupFacing(Mesh, Up), FindGroupFacing(Mesh, Front) };
			Ctx.Check(FAnvilMeshOps::UnwrapConforming(Mesh, Groups, Tile), Name, TEXT("returned false"));
			Validate(Ctx, Name, Mesh, true);
		}
		{
			// Moving the UVs of one face must not drag the UVs of its neighbours along.
			const TCHAR* Name = TEXT("TransformGroupUVs");
			FDynamicMesh3 Mesh = MakeBox();
			const TArray<int32> Moved = { FindGroupFacing(Mesh, Up) };
			const TArray<int32> Neighbour = { FindGroupFacing(Mesh, Front) };
			const FBox2f NeighbourBefore = UVBounds(Mesh, Neighbour);
			const FBox2f MovedBefore = UVBounds(Mesh, Moved);
			FAnvilMeshOps::TransformGroupUVs(Mesh, Moved, FVector2f::ZeroVector, FVector2f(3.0f, 5.0f), FVector2f(1.0f, 1.0f), 0.0f, false, false);
			Validate(Ctx, Name, Mesh, true);
			const FBox2f NeighbourAfter = UVBounds(Mesh, Neighbour);
			const FBox2f MovedAfter = UVBounds(Mesh, Moved);
			Ctx.Check(NeighbourBefore.Min.Equals(NeighbourAfter.Min, 1e-3f) && NeighbourBefore.Max.Equals(NeighbourAfter.Max, 1e-3f), Name, TEXT("the neighbouring face's UVs moved too"));
			ExpectNear(Ctx, Name, TEXT("U offset"), MovedAfter.Min.X - MovedBefore.Min.X, 3.0, 1e-2);
			ExpectNear(Ctx, Name, TEXT("V offset"), MovedAfter.Min.Y - MovedBefore.Min.Y, 5.0, 1e-2);
		}
	}

	// ---------------------------------------------------------------- a realistic chain
	{
		// What a few minutes of blocking out does to one brush: every step must leave a solid mesh.
		const TCHAR* Name = TEXT("Chain");
		FDynamicMesh3 Mesh = MakeBox();
		TArray<int32> Top, Side, Inner;

		FAnvilMeshOps::ExtrudeFaces(Mesh, { FindGroupFacing(Mesh, Up) }, Up * 64.0, Tile, Top, Side);
		Validate(Ctx, TEXT("Chain: extrude"), Mesh, true);

		if (Top.Num() > 0)
		{
			FAnvilMeshOps::InsetFaces(Mesh, Top, 32.0, Tile, Inner);
			Validate(Ctx, TEXT("Chain: inset"), Mesh, true);
		}
		if (Inner.Num() > 0)
		{
			Top.Reset();
			Side.Reset();
			FAnvilMeshOps::ExtrudeFaces(Mesh, Inner, Down * 48.0, Tile, Top, Side);
			Validate(Ctx, TEXT("Chain: extrude inwards"), Mesh, true);
		}
		{
			FAnvilGroupTopology Topo(&Mesh);
			const int32 Edge = FindEdgeBetween(Mesh, Topo, Front, Down);
			if (Edge != INDEX_NONE)
			{
				FAnvilMeshOps::InsertLoopCut(Mesh, Topo, Edge, 0.25, 2);
				Validate(Ctx, TEXT("Chain: loop cut"), Mesh, true);
			}
		}
		FAnvilMeshOps::ClipMeshByPlane(Mesh, nullptr, FVector3d(16, 0, 0), FVector3d(1, 1, 0).GetSafeNormal(), EAnvilClipKeepMode::Front, true, Tile);
		Validate(Ctx, TEXT("Chain: clip"), Mesh, true);
		{
			const FAnvilGroupTopology Topo(&Mesh);
			TArray<int32> AllGroups;
			for (const FGroupTopology::FGroup& Group : Topo.Groups) AllGroups.Add(Group.GroupID);
			FAnvilMeshOps::ApplyGroupPlanarUVs(Mesh, AllGroups, Tile);
			Validate(Ctx, TEXT("Chain: planar UVs"), Mesh, true);
		}
		Ctx.Check(Volume(Mesh) > 0.0, Name, TEXT("final volume is not positive"));
	}

	UE_LOG(LogAnvilSelfTest, Display, TEXT("Anvil self test: %d checks, %d failed"), Ctx.NumChecks, Ctx.NumFailed);
	return Ctx.NumFailed;
}
