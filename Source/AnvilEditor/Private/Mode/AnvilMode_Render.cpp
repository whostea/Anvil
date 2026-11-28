// Viewport overlay (wireframe, selection / hover highlights) and HUD (dimensions, status line).

#include "AnvilEditorMode.h"
#include "AnvilMeshOps.h"
#include "AnvilSettings.h"
#include "AnvilViewportUtils.h"

#include "Editor.h"
#include "SceneManagement.h"
#include "CanvasTypes.h"

using namespace UE::Geometry;

namespace AnvilRenderLocal
{
	const FLinearColor WireColor(0.30f, 0.80f, 1.0f, 1.0f);
	const FLinearColor SelectColor(1.0f, 0.60f, 0.10f, 1.0f);
	const FLinearColor HoverColor(0.25f, 1.0f, 0.45f, 1.0f);
	const FLinearColor StatusColor(0.80f, 0.84f, 0.90f);
	const FLinearColor ToolStatusColor(0.95f, 0.85f, 0.45f);

	const TCHAR* SelectModeName(EAnvilSelectMode Mode)
	{
		switch (Mode)
		{
		case EAnvilSelectMode::Object: return TEXT("OBJECT");
		case EAnvilSelectMode::Vertex: return TEXT("VERTEX");
		case EAnvilSelectMode::Edge:   return TEXT("EDGE");
		case EAnvilSelectMode::Face:   return TEXT("FACE");
		}
		return TEXT("");
	}
}

void UAnvilEditorMode::Render(const FSceneView* View, FViewport* Viewport, FPrimitiveDrawInterface* PDI)
{
	using namespace AnvilRenderLocal;
	Super::Render(View, Viewport, PDI);

	// Nothing the mode draws is clickable. Drawn into the hit-proxy pass it would cover the gizmo and the brush
	// with "nothing here": the gizmo handles over a selected face could not be grabbed, and a material dropped
	// from the Content Browser onto a selected face found no actor to land on.
	if (!PDI || PDI->IsHitTesting())
	{
		return;
	}

	const FAnvilEditorState& State = FAnvilEditorState::Get();
	AAnvilMeshActor* Actor = ActiveActor.Get();
	const FDynamicMesh3* Mesh = Actor ? Actor->GetAnvilMesh() : nullptr;

	if (Mesh && State.SelectMode != EAnvilSelectMode::Object)
	{
		const FGroupTopology& Topo = Actor->GetGroupTopology();
		const FTransform Xform = Actor->GetActorTransform();
		const bool bToolActive = ActiveTool != nullptr;

		// Overlay lines are pulled a little towards the camera. Lying exactly on the surface they z-fight with it
		// and flicker from frame to frame (worse with temporal AA jittering the depth).
		const bool bPerspective = View->IsPerspectiveProjection();
		const FVector Eye = View->ViewMatrices.GetViewOrigin();
		const FVector ViewDir = View->GetViewDirection();
		auto TowardEye = [&](const FVector& P)
		{
			return bPerspective ? P + (Eye - P) * 0.0025 : P - ViewDir * 2.0;
		};

		// Polygon wireframe, with selected / hovered edges on top.
		const bool bEdgeMode = State.SelectMode == EAnvilSelectMode::Edge;
		for (int32 Eid = 0; Eid < Topo.Edges.Num(); ++Eid)
		{
			const bool bSelected = bEdgeMode && SelectedEdges.Contains(Eid);
			const bool bHovered = bEdgeMode && !bToolActive && Eid == HoveredEdge;
			if (!bSelected && !bHovered && !State.bShowWireframeOverlay)
			{
				continue;
			}

			FLinearColor EdgeColor = WireColor;
			float Thickness = 1.8f;
			uint8 DepthPriority = SDPG_World;
			if (bSelected)
			{
				EdgeColor = SelectColor;
				Thickness = 3.2f;
				DepthPriority = SDPG_Foreground;
			}
			else if (bHovered)
			{
				EdgeColor = HoverColor;
				Thickness = 3.0f;
				DepthPriority = SDPG_Foreground;
			}

			const TArray<int32>& Verts = Topo.Edges[Eid].Span.Vertices;
			for (int32 k = 0; k < Verts.Num() - 1; ++k)
			{
				if (!Mesh->IsVertex(Verts[k]) || !Mesh->IsVertex(Verts[k + 1]))
				{
					continue;
				}
				const FVector PA = TowardEye(Xform.TransformPosition(FVector(Mesh->GetVertex(Verts[k]))));
				const FVector PB = TowardEye(Xform.TransformPosition(FVector(Mesh->GetVertex(Verts[k + 1]))));
				PDI->DrawLine(PA, PB, EdgeColor, DepthPriority, Thickness, 0.0f, true);
			}
		}

		// Faces: translucent fill + crisp outline.
		if (State.SelectMode == EAnvilSelectMode::Face)
		{
			auto DrawFaceHighlight = [&](int32 GroupID, const FLinearColor& Color, float FillAlpha, float BorderThickness)
			{
				const FGroupTopology::FGroup* Group = Topo.FindGroupByID(GroupID);
				if (!Group)
				{
					return;
				}
				AnvilViewport::DrawSelectionFill(PDI, View, *Mesh, Group->Triangles, Xform, Color.CopyWithNewOpacity(FillAlpha));

				for (const FGroupTopology::FGroupBoundary& Boundary : Group->Boundaries)
				{
					for (int32 Eid : Boundary.GroupEdges)
					{
						const TArray<int32>& V = Topo.GetGroupEdgeVertices(Eid);
						for (int32 k = 0; k < V.Num() - 1; ++k)
						{
							const FVector PA = TowardEye(Xform.TransformPosition(FVector(Mesh->GetVertex(V[k]))));
							const FVector PB = TowardEye(Xform.TransformPosition(FVector(Mesh->GetVertex(V[k + 1]))));
							PDI->DrawLine(PA, PB, Color, SDPG_World, BorderThickness, 0.0f, true);
						}
					}
				}
			};

			for (int32 Gid : SelectedGroups)
			{
				DrawFaceHighlight(Gid, SelectColor, 0.30f, 2.6f);
			}
			if (!bToolActive && HoveredGroup != INDEX_NONE && !SelectedGroups.Contains(HoveredGroup))
			{
				DrawFaceHighlight(HoveredGroup, HoverColor, 0.14f, 2.0f);
			}
		}

		// Vertices
		if (State.SelectMode == EAnvilSelectMode::Vertex)
		{
			for (int32 Cid = 0; Cid < Topo.Corners.Num(); ++Cid)
			{
				const int32 Vid = Topo.Corners[Cid].VertexID;
				if (!Mesh->IsVertex(Vid))
				{
					continue;
				}
				const FVector W = Xform.TransformPosition(FVector(Mesh->GetVertex(Vid)));
				const bool bSelected = SelectedCorners.Contains(Cid);
				const bool bHovered = !bToolActive && Cid == HoveredCorner;
				const FLinearColor Color = bSelected ? SelectColor : (bHovered ? HoverColor : FLinearColor(0.35f, 0.85f, 1.0f));
				PDI->DrawPoint(W, Color, bSelected ? 10.0f : (bHovered ? 9.0f : 6.0f), SDPG_Foreground);
			}
		}
	}

	// Size box of the selection (of the brush in Object mode); DrawHUD puts the numbers on its coloured edges.
	if (State.bShowDimensions && Mesh && !ActiveTool && State.SelectMode != EAnvilSelectMode::Edge)
	{
		FBox Box(ForceInit);
		if (GetSelectionWorldBounds(Box))
		{
			AnvilViewport::DrawSizeBox(PDI, View, Box);
		}
	}

	// Where Ctrl + drag has landed the selection.
	if (bIsDraggingSubElements && bDragSurfaceSnapped)
	{
		const double Radius = FMath::Max(1.0, View->WorldToScreen(DragSnapPoint).W * 0.012);
		FVector AxisU, AxisV;
		DragSnapNormal.FindBestAxisVectors(AxisU, AxisV);
		DrawCircle(PDI, DragSnapPoint, AxisU, AxisV, HoverColor, Radius, 32, SDPG_Foreground, 2.0f);
		PDI->DrawPoint(DragSnapPoint, HoverColor, 8.0f, SDPG_Foreground);
	}

	if (ActiveTool)
	{
		ActiveTool->Render(View, PDI);
	}
}

void UAnvilEditorMode::DrawHUD(FEditorViewportClient* ViewportClient, FViewport* Viewport, const FSceneView* View, FCanvas* Canvas)
{
	using namespace AnvilRenderLocal;
	Super::DrawHUD(ViewportClient, Viewport, View, Canvas);
	if (!Canvas || !View)
	{
		return;
	}

	const FAnvilEditorState& State = FAnvilEditorState::Get();
	AAnvilMeshActor* Actor = ActiveActor.Get();
	const FDynamicMesh3* Mesh = Actor ? Actor->GetAnvilMesh() : nullptr;

	if (ActiveTool)
	{
		ActiveTool->DrawHUD(Canvas, View);
	}

	// Dimensions of the selection.
	if (State.bShowDimensions && Mesh)
	{
		const FGroupTopology& Topo = Actor->GetGroupTopology();
		const FTransform Xform = Actor->GetActorTransform();

		auto DrawEdgeLength = [&](int32 Eid)
		{
			if (!Topo.Edges.IsValidIndex(Eid))
			{
				return;
			}
			const TArray<int32>& V = Topo.GetGroupEdgeVertices(Eid);
			if (V.Num() >= 2 && Mesh->IsVertex(V[0]) && Mesh->IsVertex(V.Last()))
			{
				AnvilViewport::DrawDimensionLabel(Canvas, View,
					Xform.TransformPosition(FVector(Mesh->GetVertex(V[0]))),
					Xform.TransformPosition(FVector(Mesh->GetVertex(V.Last()))));
			}
		};

		if (State.SelectMode == EAnvilSelectMode::Edge && SelectedEdges.Num() > 0 && SelectedEdges.Num() <= 12)
		{
			for (int32 Eid : SelectedEdges)
			{
				DrawEdgeLength(Eid);
			}
		}
		else if (State.SelectMode != EAnvilSelectMode::Edge && !ActiveTool)
		{
			FBox Box(ForceInit);
			if (GetSelectionWorldBounds(Box))
			{
				AnvilViewport::DrawBoxDimensions(Canvas, View, Box);
			}
		}
	}

	// Bottom line: the active tool's hint, otherwise a compact status (mode, grid, selection).
	if (ActiveTool)
	{
		AnvilViewport::DrawStatusPill(Canvas, Viewport, ActiveTool->GetStatusText(), ToolStatusColor);
	}
	else
	{
		FString Status = FString::Printf(TEXT("%s   |   Grid %s"), SelectModeName(State.SelectMode), *FString::SanitizeFloat(State.GetEffectiveGridSize(), 0));
		if (Actor)
		{
			if (State.SelectMode != EAnvilSelectMode::Object)
			{
				Status += FString::Printf(TEXT("   |   %d selected"), GetElementSelectionCount());
			}
			const FVector Size = Actor->GetComponentsBoundingBox(true).GetSize();
			Status += FString::Printf(TEXT("   |   %s  %.0f x %.0f x %.0f"), *Actor->GetActorLabel(), Size.X, Size.Y, Size.Z);
		}
		else
		{
			Status += TEXT("   |   no brush selected  (Block Tool draws one)");
		}
		AnvilViewport::DrawStatusPill(Canvas, Viewport, Status, StatusColor);
	}
}
