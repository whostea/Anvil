#pragma once

#include "CoreMinimal.h"
#include "SceneView.h"
#include "DynamicMesh/DynamicMesh3.h"

class FEditorViewportClient;
class FCanvas;
class FViewport;
class FPrimitiveDrawInterface;
class UWorld;
class AAnvilMeshActor;

/**
 * Scene view + deprojected mouse ray for one viewport pixel.
 * Stack-only: View points into ViewFamily and dies with this object.
 * The caller must pass a viewport client that has a live FViewport.
 */
struct ANVILEDITOR_API FAnvilViewRay
{
	FAnvilViewRay(FEditorViewportClient* InViewportClient, int32 MouseX, int32 MouseY);

	bool IsValid() const { return View != nullptr; }
	FRay ToRay() const { return FRay(Origin, Direction); }

	FSceneViewFamilyContext ViewFamily;
	FSceneView* View = nullptr;
	FVector2D Pixel = FVector2D::ZeroVector;
	FVector Origin = FVector::ZeroVector;
	FVector Direction = FVector::ForwardVector;
};

/** Result of picking Anvil geometry under the cursor across every Anvil actor in the level. */
struct FAnvilFaceHit
{
	AAnvilMeshActor* Actor = nullptr;
	int32 GroupID = INDEX_NONE;
	double Distance = 0.0;
	FVector WorldPos = FVector::ZeroVector;
	FVector WorldNormal = FVector::UpVector;

	bool IsValid() const { return Actor != nullptr; }
};

/** Stateless picking and drawing helpers shared by the mode and its tools. */
namespace AnvilViewport
{
	/** Closest Anvil face along the ray, over all Anvil actors of the world. */
	ANVILEDITOR_API FAnvilFaceHit PickFaceInWorld(UWorld* World, const FRay& WorldRay, bool bHitBackfaces);

	/**
	 * Grid-snapped point under the cursor: scene geometry first, otherwise the horizontal plane Z = FallbackPlaneZ.
	 * Returns false only when the ray misses both (looking above the horizon with nothing in front).
	 */
	ANVILEDITOR_API bool RaycastSceneOrPlane(UWorld* World, const FAnvilViewRay& Ray, double FallbackPlaneZ, FVector& OutWorldPoint, FVector& OutWorldNormal);

	/** Ray vs. plane. Returns false for parallel rays and hits behind the origin. */
	ANVILEDITOR_API bool IntersectRayPlane(const FAnvilViewRay& Ray, const FVector& PlaneOrigin, const FVector& PlaneNormal, FVector& OutPoint);

	/** Length label at the middle of a world segment, tinted by its dominant axis (X red, Y green, Z blue). */
	ANVILEDITOR_API void DrawDimensionLabel(FCanvas* Canvas, const FSceneView* View, const FVector& WorldA, const FVector& WorldB);

	/**
	 * The corner of Box nearest the camera and the far ends of the three box edges that leave it (X, Y, Z).
	 * The size box and its labels both use it, so the numbers sit on the coloured edges.
	 */
	ANVILEDITOR_API void GetBoxAxisEdges(const FSceneView* View, const FBox& WorldBox, FVector& OutCorner, FVector OutEnds[3]);

	/** Dashed yellow box with its three measured edges drawn solid in axis colours (X red, Y green, Z blue). */
	ANVILEDITOR_API void DrawSizeBox(FPrimitiveDrawInterface* PDI, const FSceneView* View, const FBox& WorldBox);

	/** Large X / Y / Z size labels on the three measured edges of a world box (see DrawSizeBox). */
	ANVILEDITOR_API void DrawBoxDimensions(FCanvas* Canvas, const FSceneView* View, const FBox& WorldBox);

	/** Dark rounded hint strip at the bottom centre of the viewport. */
	ANVILEDITOR_API void DrawStatusPill(FCanvas* Canvas, FViewport* Viewport, const FString& Text, const FLinearColor& TextColor);

	/**
	 * Selection / hover tint over mesh triangles that face the camera. Drawn in the foreground layer, which is
	 * composited after tone mapping: it looks the same in every view mode, Shaded Unlit included (a translucent
	 * fill in the world layer is lost there, the unlit pass replaces the scene colour it was blended into).
	 */
	ANVILEDITOR_API void DrawSelectionFill(
		FPrimitiveDrawInterface* PDI,
		const FSceneView* View,
		const UE::Geometry::FDynamicMesh3& Mesh,
		const TArray<int32>& Triangles,
		const FTransform& LocalToWorld,
		const FLinearColor& Color);

	/** Translucent fill over a set of mesh triangles (local space, lifted along LocalNormal to avoid z-fighting). */
	ANVILEDITOR_API void DrawTriangleFill(
		FPrimitiveDrawInterface* PDI,
		const FSceneView* View,
		const UE::Geometry::FDynamicMesh3& Mesh,
		const TArray<int32>& Triangles,
		const FTransform& LocalToWorld,
		const FVector3d& LocalNormal,
		const FLinearColor& Color);
}
