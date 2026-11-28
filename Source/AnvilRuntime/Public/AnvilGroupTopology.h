#pragma once

#include "CoreMinimal.h"
#include "GroupTopology.h"
#include "DynamicMesh/DynamicMesh3.h"

/**
 * The polygon topology every Anvil tool works on: faces = polygroups, edges = runs of mesh edges between two
 * faces (or along an open border), vertices = corners.
 *
 * The engine's FGroupTopology only puts a corner where three or more faces meet. Along an open border (a face
 * with no neighbour on one side) that glues every border edge of the face into ONE long "edge" - an extruded
 * edge's three free sides, the rim of a deleted face, etc. - so clicking one of them selects all of them and an
 * edge extrude cannot find its new outer edge. Like Hammer / Blender, Anvil edges are straight: wherever a run
 * of mesh edges bends, there is a corner.
 */
class FAnvilGroupTopology : public UE::Geometry::FGroupTopology
{
public:
	/** Bend (in degrees) along a run of mesh edges that splits it into two edges. */
	static constexpr double BendDegrees = 0.5;

	explicit FAnvilGroupTopology(const UE::Geometry::FDynamicMesh3* Mesh)
		: FGroupTopology(Mesh, false)
	{
		ShouldAddExtraCornerAtVert = &FAnvilGroupTopology::IsBend;
		RebuildTopology();
	}

	static bool IsBend(const FGroupTopology& Topology, int32 Vid, const UE::Geometry::FIndex2i& AttachedEids)
	{
		const UE::Geometry::FDynamicMesh3* Mesh = Topology.GetMesh();
		if (!Mesh || !Mesh->IsEdge(AttachedEids.A) || !Mesh->IsEdge(AttachedEids.B))
		{
			return false;
		}
		const UE::Geometry::FIndex2i EA = Mesh->GetEdgeV(AttachedEids.A);
		const UE::Geometry::FIndex2i EB = Mesh->GetEdgeV(AttachedEids.B);
		const int32 OtherA = EA.A == Vid ? EA.B : EA.A;
		const int32 OtherB = EB.A == Vid ? EB.B : EB.A;
		FVector3d DirA = Mesh->GetVertex(Vid) - Mesh->GetVertex(OtherA);
		FVector3d DirB = Mesh->GetVertex(OtherB) - Mesh->GetVertex(Vid);
		if (!DirA.Normalize() || !DirB.Normalize())
		{
			return false;
		}
		return DirA.Dot(DirB) < FMath::Cos(FMath::DegreesToRadians(BendDegrees));
	}
};
