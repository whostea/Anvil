#pragma once

#include "CoreMinimal.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "GroupTopology.h"
#include "AnvilSettings.h"

class AAnvilMeshActor;
class AStaticMeshActor;
class UStaticMesh;
class UMaterialInterface;
class UWorld;
class FSceneView;

struct FAnvilUVTriangle2D
{
	FVector2f A;
	FVector2f B;
	FVector2f C;
};

/**
 * A face's texture mapping as a plane: UV = RowU/RowV . (x, y, 1), with x, y measured along AxisX / AxisY from
 * Origin in the face's plane. Captured from a face's current UVs (whatever unwrap made them) and re-applied after
 * the face changed shape, so the texture stays where it was instead of stretching or resetting.
 */
struct FAnvilUVFrame
{
	FVector3d Origin = FVector3d::Zero();
	FVector3d AxisX = FVector3d::UnitX();
	FVector3d AxisY = FVector3d::UnitY();
	FVector3d Normal = FVector3d::UnitZ();
	FVector3d RowU = FVector3d::Zero();
	FVector3d RowV = FVector3d::Zero();
	/** False when the face's UVs are not a plane mapping (bent unwrap, degenerate face). */
	bool bValid = false;
};

/**
 * Clean-room geometry, topology, UV unwrapping, and StaticMesh conversion engine for Anvil.
 */
class ANVILEDITOR_API FAnvilMeshOps
{
public:
	// =========================================================================
	// Primitive Builders (clean quad polygroups + Texel-Density world UVs)
	// =========================================================================
	static void BuildBox(UE::Geometry::FDynamicMesh3& OutMesh, const FVector3d& Min, const FVector3d& Max, double UnitsPerUVTile);
	static void BuildCylinder(UE::Geometry::FDynamicMesh3& OutMesh, double Radius, double Height, int32 Sides, double UnitsPerUVTile);
	static void BuildStairs(UE::Geometry::FDynamicMesh3& OutMesh, double Width, double Depth, double Height, int32 NumSteps, double UnitsPerUVTile);
	static void BuildWedge(UE::Geometry::FDynamicMesh3& OutMesh, double Width, double Depth, double Height, double UnitsPerUVTile);
	static void BuildArch(UE::Geometry::FDynamicMesh3& OutMesh, double Width, double Depth, double Height, double Thickness, int32 Segments, double UnitsPerUVTile);
	static void BuildSphere(UE::Geometry::FDynamicMesh3& OutMesh, double Radius, int32 Slices, int32 Stacks, double UnitsPerUVTile);

	// =========================================================================
	// Ray Picking & Topology Queries
	// =========================================================================
	static bool PickFace(
		const UE::Geometry::FDynamicMesh3& Mesh,
		const UE::Geometry::FGroupTopology& Topology,
		const FTransform& ActorTransform,
		const FRay& WorldRay,
		bool bHitBackfaces,
		int32& OutGroupID,
		double& OutHitDist,
		FVector& OutHitWorldPos,
		FVector& OutHitWorldNormal);

	static bool PickEdge(
		const UE::Geometry::FDynamicMesh3& Mesh,
		const UE::Geometry::FGroupTopology& Topology,
		const FTransform& ActorTransform,
		const FSceneView* View,
		const FVector2D& MousePos,
		double MaxPixelDist,
		bool bHitBackfaces,
		int32& OutGroupEdgeID,
		double& OutEdgeT,
		FVector& OutWorldPoint);

	static bool PickVertex(
		const UE::Geometry::FDynamicMesh3& Mesh,
		const UE::Geometry::FGroupTopology& Topology,
		const FTransform& ActorTransform,
		const FSceneView* View,
		const FVector2D& MousePos,
		double MaxPixelDist,
		bool bHitBackfaces,
		int32& OutCornerID,
		FVector& OutWorldPoint);

	static void FindEdgeLoop(const UE::Geometry::FGroupTopology& Topology, int32 StartGroupEdgeID, TSet<int32>& OutEdgeLoop);
	static void FindEdgeRing(const UE::Geometry::FGroupTopology& Topology, int32 StartGroupEdgeID, TSet<int32>& OutEdgeRing);
	static void FindFaceLoop(const UE::Geometry::FGroupTopology& Topology, int32 StartGroupID, int32 SecondGroupID, TSet<int32>& OutFaceLoop);
	static void SelectCoplanarFaces(const UE::Geometry::FDynamicMesh3& Mesh, const UE::Geometry::FGroupTopology& Topology, int32 SeedGroupID, double AngleThresholdDeg, bool bSameMaterialOnly, TSet<int32>& OutGroups);
	static void GrowFaceSelection(const UE::Geometry::FGroupTopology& Topology, TSet<int32>& InOutGroups);
	static void ShrinkFaceSelection(const UE::Geometry::FGroupTopology& Topology, TSet<int32>& InOutGroups);

	/** Compute live 3D line segments previewing where a Loop Cut will slice around the quad ring. */
	static bool ComputeLoopCutPreview(
		const UE::Geometry::FDynamicMesh3& Mesh,
		const UE::Geometry::FGroupTopology& Topology,
		int32 StartGroupEdgeID,
		double EdgeT,
		int32 NumCuts,
		TArray<TPair<FVector3d, FVector3d>>& OutLocalSegments);

	// =========================================================================
	// Mesh Editing Operations
	// =========================================================================
	static bool ExtrudeFaces(
		UE::Geometry::FDynamicMesh3& Mesh,
		const TArray<int32>& GroupIDs,
		const FVector3d& LocalDelta,
		double UnitsPerUVTile,
		TArray<int32>& OutTopGroupIDs,
		TArray<int32>& OutSideGroupIDs);

	/**
	 * Open edges grow a new face that continues the surface. A closed edge (two faces on it already) grows a fin:
	 * a two-sided sheet standing on the edge, like Blender's edge extrude. OutFinTipVertices receives the fin's
	 * outer vertices (the ones a drag should move).
	 */
	static bool ExtrudeEdges(
		UE::Geometry::FDynamicMesh3& Mesh,
		const UE::Geometry::FGroupTopology& Topology,
		const TArray<int32>& GroupEdgeIDs,
		const FVector3d& LocalDelta,
		double UnitsPerUVTile,
		TArray<int32>* OutFinTipVertices = nullptr);

	/**
	 * Blender F: one new face over a ring of vertices given in order. Attaches to open edges along the ring
	 * (facing the same way as the surface around them); where the ring runs along closed edges it becomes a
	 * separate face with its own vertices.
	 */
	static bool FillPolygon(UE::Geometry::FDynamicMesh3& Mesh, const TArray<int32>& OrderedVertices, double UnitsPerUVTile, int32& OutGroupID);

	static bool InsetFaces(
		UE::Geometry::FDynamicMesh3& Mesh,
		const TArray<int32>& GroupIDs,
		double InsetDist,
		double UnitsPerUVTile,
		TArray<int32>& OutInnerGroupIDs);

	static bool BevelEdges(
		UE::Geometry::FDynamicMesh3& Mesh,
		const UE::Geometry::FGroupTopology& Topology,
		const TArray<int32>& GroupEdgeIDs,
		double Width,
		int32 Segments,
		double Roundness,
		double UnitsPerUVTile);

	static bool BevelFaces(
		UE::Geometry::FDynamicMesh3& Mesh,
		const UE::Geometry::FGroupTopology& Topology,
		const TArray<int32>& GroupIDs,
		double Width,
		int32 Segments,
		double Roundness,
		double UnitsPerUVTile);

	static bool InsertLoopCut(
		UE::Geometry::FDynamicMesh3& Mesh,
		UE::Geometry::FGroupTopology& Topology,
		int32 GroupEdgeID,
		double EdgeT,
		int32 NumCuts);

	static bool CutFaceBetweenPoints(
		UE::Geometry::FDynamicMesh3& Mesh,
		const UE::Geometry::FGroupTopology& Topology,
		int32 GroupID,
		const FVector3d& LocalP0,
		const FVector3d& LocalP1);

	static bool ClipMeshByPlane(
		UE::Geometry::FDynamicMesh3& MeshInOut,
		UE::Geometry::FDynamicMesh3* OutBackHalfMesh,
		const FVector3d& LocalPlaneOrigin,
		const FVector3d& LocalPlaneNormal,
		EAnvilClipKeepMode KeepMode,
		bool bCapHoles,
		double UnitsPerUVTile);

	static bool ConnectElements(
		UE::Geometry::FDynamicMesh3& Mesh,
		const UE::Geometry::FGroupTopology& Topology,
		const TSet<int32>& CornerIDs,
		const TSet<int32>& GroupEdgeIDs);

	static bool DissolveEdges(UE::Geometry::FDynamicMesh3& Mesh, const UE::Geometry::FGroupTopology& Topology, const TArray<int32>& GroupEdgeIDs);
	static bool MergeFaces(UE::Geometry::FDynamicMesh3& Mesh, const TArray<int32>& GroupIDs);
	/**
	 * Removes vertices that are no corner of any face: inside one flat face, or on a straight edge / border that
	 * runs through them (left behind by dissolving loop cuts, merging faces...). Their triangle edges look like
	 * real edges in the wireframe. Only vertices touching OnlyGroups (all when null). Returns how many went.
	 */
	static int32 RemoveRedundantVertices(UE::Geometry::FDynamicMesh3& Mesh, const TSet<int32>* OnlyGroups = nullptr);
	static bool DeleteFaces(UE::Geometry::FDynamicMesh3& Mesh, const TArray<int32>& GroupIDs);
	static bool FillOpenHoles(UE::Geometry::FDynamicMesh3& Mesh, double UnitsPerUVTile);
	static bool BridgeTwoFaces(UE::Geometry::FDynamicMesh3& Mesh, const UE::Geometry::FGroupTopology& Topology, int32 GroupA, int32 GroupB, double UnitsPerUVTile);
	static bool SubdivideFaces(UE::Geometry::FDynamicMesh3& Mesh, const UE::Geometry::FGroupTopology& Topology, const TArray<int32>& GroupIDs, int32 CutsX, int32 CutsY, double UnitsPerUVTile);
	static bool FlipNormals(UE::Geometry::FDynamicMesh3& Mesh);
	static bool WeldVertices(UE::Geometry::FDynamicMesh3& Mesh, double Tolerance = 0.05);
	/**
	 * Blender "Merge by Distance": every edge shorter than Tolerance collapses into one vertex (inner edges too,
	 * e.g. after scaling a selection to zero), then coincident open seams are stitched. OnlyVertices limits it
	 * to those vertices. Returns the number of vertices removed.
	 */
	static int32 MergeVerticesByDistance(UE::Geometry::FDynamicMesh3& Mesh, double Tolerance, const TSet<int32>* OnlyVertices = nullptr);
	static bool MirrorMesh(UE::Geometry::FDynamicMesh3& Mesh, const FVector3d& LocalOrigin, const FVector3d& LocalNormal);
	static bool ExtractFaces(UE::Geometry::FDynamicMesh3& SourceMesh, const TArray<int32>& GroupIDs, UE::Geometry::FDynamicMesh3& OutExtractedMesh, bool bRemoveFromSource);
	static bool DetachFaces(UE::Geometry::FDynamicMesh3& Mesh, const TArray<int32>& GroupIDs);
	static bool SeparateConnectedIslands(const UE::Geometry::FDynamicMesh3& SourceMesh, TArray<UE::Geometry::FDynamicMesh3>& OutIslands);

	/** Recompute clean coplanar polygroups on a mesh (used when importing StaticMesh). */
	static void RebuildCoplanarPolygroups(UE::Geometry::FDynamicMesh3& Mesh, double AngleToleranceDeg = 5.0);

	// =========================================================================
	// UV Unwrap & Fast Texture Operations (AnvilUVOps.cpp)
	// =========================================================================
	/** Fit a plane mapping to the current UVs of each group (see FAnvilUVFrame). Groups that are not a plane mapping get bValid = false. */
	static void CaptureUVFrames(const UE::Geometry::FDynamicMesh3& Mesh, const TArray<int32>* OnlyGroups, TMap<int32, FAnvilUVFrame>& OutFrames);

	/**
	 * Texture lock for faces whose shape changed: give each group back the mapping captured before the edit,
	 * evaluated at its new vertex positions. When the face tilted, the mapping tilts with it around the centroid
	 * of the group's FixedVertices (the ones the edit did not move), so a face hinged on an edge keeps the texture
	 * along that edge. Groups without a valid frame are left alone.
	 */
	static void ApplyUVFrames(UE::Geometry::FDynamicMesh3& Mesh, const TMap<int32, FAnvilUVFrame>& Frames, const TArray<int32>& Groups, const TSet<int32>* FixedVertices);

	/**
	 * Split every group in Groups whose triangles are not all in one plane into flat pieces (the first keeps the
	 * id). A face that bends is a crease you can see but cannot select.
	 */
	/**
	 * Texture new faces as the continuation of the faces next to them: the neighbour's mapping is folded over
	 * the shared edge onto the new face (like paper bent over a corner), so the texture runs on without a jump.
	 * Works outwards from faces with a known mapping (Known, plus each face done along the way); faces that
	 * touch nothing textured get the default world projection.
	 * With bTakeMaterial each face also takes, as a whole, the material of the face it continues.
	 */
	static void WrapUVsFromNeighbours(UE::Geometry::FDynamicMesh3& Mesh, const TArray<int32>& Groups, const TMap<int32, FAnvilUVFrame>& Known, double UnitsPerUVTile, bool bTakeMaterial = false);

	static void SplitNonPlanarGroups(UE::Geometry::FDynamicMesh3& Mesh, const TArray<int32>& Groups, double AngleToleranceDeg = 1.0);

	static void ApplyBoxPlanarUVs(
		UE::Geometry::FDynamicMesh3& Mesh,
		const TArray<int32>* OptionalTriangles,
		double UnitsPerUVTile,
		const FTransform& ActorTransform = FTransform::Identity,
		bool bWorldSpace = false);

	static void ApplyGroupPlanarUVs(
		UE::Geometry::FDynamicMesh3& Mesh,
		const TArray<int32>& GroupIDs,
		double UnitsPerUVTile,
		const FTransform& ActorTransform = FTransform::Identity,
		bool bWorldSpace = false);

	static bool UnwrapConforming(
		UE::Geometry::FDynamicMesh3& Mesh,
		const TArray<int32>& GroupIDs,
		double UnitsPerUVTile);

	/**
	 * Straighten any single quad/polygon OR curved multi-face strip into a clean axis-aligned
	 * rectangle at exact world-scale Texel Density.
	 */
	static bool UnwrapSquare(
		UE::Geometry::FDynamicMesh3& Mesh,
		const UE::Geometry::FGroupTopology& Topology,
		const TArray<int32>& GroupIDs,
		double UnitsPerUVTile);

	/**
	 * Blender / Scythe-style Follow Active Quads: walks connected quad/polygroup faces from the
	 * seed face and lays them out edge-to-edge in straight UV space with Length / Even / LengthAvg spacing.
	 */
	static bool UnwrapFollowQuads(
		UE::Geometry::FDynamicMesh3& Mesh,
		const UE::Geometry::FGroupTopology& Topology,
		const TArray<int32>& GroupIDs,
		int32 SeedGroupID,
		EAnvilFollowQuadsSpacing Spacing,
		double UnitsPerUVTile);

	static void TransformGroupUVs(
		UE::Geometry::FDynamicMesh3& Mesh,
		const TArray<int32>& GroupIDs,
		const FVector2f& PivotUV,
		const FVector2f& TranslateUV,
		const FVector2f& ScaleUV,
		float RotateDeg,
		bool bFlipH,
		bool bFlipV);

	static void NormalizeGroupUVsToWorldScale(
		UE::Geometry::FDynamicMesh3& Mesh,
		const TArray<int32>& GroupIDs,
		double UnitsPerUVTile);

	static void FitGroupUVsToUnitSquare(
		UE::Geometry::FDynamicMesh3& Mesh,
		const TArray<int32>& GroupIDs);

	static bool GatherGroupUVData(
		const UE::Geometry::FDynamicMesh3& Mesh,
		const TArray<int32>& GroupIDs,
		double UnitsPerUVTile,
		TArray<FAnvilUVTriangle2D>& OutTriangles,
		FBox2f& OutUVBounds,
		FVector2f& OutWorldRefSize);

	// =========================================================================
	// Materials & Static Mesh Pipeline
	// =========================================================================
	static void AssignMaterialToGroups(AAnvilMeshActor* Actor, const TArray<int32>& GroupIDs, UMaterialInterface* Material);
	static UMaterialInterface* GetPrimaryMaterialForGroups(const AAnvilMeshActor* Actor, const TArray<int32>& GroupIDs);
	static AAnvilMeshActor* ConvertStaticMeshActorToAnvil(AStaticMeshActor* SourceActor, UWorld* World);

	// =========================================================================
	// Shared Geometry Helpers
	// =========================================================================
	static void CollectTrianglesForGroups(const UE::Geometry::FDynamicMesh3& Mesh, const TArray<int32>& GroupIDs, TArray<int32>& OutTriangles);
	static FVector3d ComputeGroupAverageNormal(const UE::Geometry::FDynamicMesh3& Mesh, const TArray<int32>& GroupTris);
	static FVector3d ComputeGroupCentroid(const UE::Geometry::FDynamicMesh3& Mesh, const TArray<int32>& GroupTris);
	static void GetOrthonormalBasisForNormal(const FVector3d& Normal, FVector3d& OutTangentU, FVector3d& OutTangentV);
};
