#include "AnvilViewportUtils.h"
#include "AnvilMeshActor.h"
#include "AnvilMeshOps.h"
#include "AnvilSettings.h"

#include "EditorViewportClient.h"
#include "EngineUtils.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "CanvasItem.h"
#include "CanvasTypes.h"
#include "DynamicMeshBuilder.h"
#include "Materials/Material.h"
#include "Materials/MaterialRenderProxy.h"
#include "SceneManagement.h"

using namespace UE::Geometry;

namespace
{
	/** Colored material proxy owned by the draw interface: it lives for the frame that draws it and then deletes itself. */
	class FAnvilFrameMaterialProxy : public FDynamicPrimitiveResource, public FColoredMaterialRenderProxy
	{
	public:
		FAnvilFrameMaterialProxy(const FMaterialRenderProxy* InParent, const FLinearColor& InColor)
			: FColoredMaterialRenderProxy(InParent, InColor)
		{
		}

		virtual void InitPrimitiveResource(FRHICommandListBase& RHICmdList) override {}
		virtual void ReleasePrimitiveResource() override { delete this; }
	};
}

FAnvilViewRay::FAnvilViewRay(FEditorViewportClient* InViewportClient, int32 MouseX, int32 MouseY)
	: ViewFamily(FSceneViewFamily::ConstructionValues(InViewportClient->Viewport, InViewportClient->GetScene(), InViewportClient->EngineShowFlags))
	, Pixel(MouseX, MouseY)
{
	View = InViewportClient->CalcSceneView(&ViewFamily);
	if (View)
	{
		View->DeprojectFVector2D(Pixel, Origin, Direction);
		Direction.Normalize();
	}
}

FAnvilFaceHit AnvilViewport::PickFaceInWorld(UWorld* World, const FRay& WorldRay, bool bHitBackfaces)
{
	FAnvilFaceHit Best;
	if (!World)
	{
		return Best;
	}

	double BestDist = TNumericLimits<double>::Max();
	for (TActorIterator<AAnvilMeshActor> It(World); It; ++It)
	{
		AAnvilMeshActor* Candidate = *It;
		if (!Candidate || !Candidate->GetAnvilMesh() || Candidate->IsHiddenEd())
		{
			continue;
		}

		// Cheap reject before walking the triangles of every brush in the level.
		const FBox Bounds = Candidate->GetComponentsBoundingBox(true);
		if (Bounds.IsValid && !FMath::LineBoxIntersection(Bounds.ExpandBy(1.0), WorldRay.Origin, WorldRay.Origin + WorldRay.Direction * 1000000.0, WorldRay.Direction * 1000000.0))
		{
			continue;
		}

		int32 Group = INDEX_NONE;
		double Dist = 0.0;
		FVector Pos, Normal;
		if (FAnvilMeshOps::PickFace(*Candidate->GetAnvilMesh(), Candidate->GetGroupTopology(), Candidate->GetActorTransform(), WorldRay, bHitBackfaces, Group, Dist, Pos, Normal)
			&& Dist < BestDist)
		{
			BestDist = Dist;
			Best.Actor = Candidate;
			Best.GroupID = Group;
			Best.Distance = Dist;
			Best.WorldPos = Pos;
			Best.WorldNormal = Normal;
		}
	}
	return Best;
}

bool AnvilViewport::RaycastSceneOrPlane(UWorld* World, const FAnvilViewRay& Ray, double FallbackPlaneZ, FVector& OutWorldPoint, FVector& OutWorldNormal)
{
	if (!Ray.IsValid())
	{
		return false;
	}
	const FAnvilEditorState& State = FAnvilEditorState::Get();

	if (World)
	{
		FHitResult Hit;
		const FCollisionQueryParams Params(SCENE_QUERY_STAT(AnvilRay), true);
		if (World->LineTraceSingleByChannel(Hit, Ray.Origin, Ray.Origin + Ray.Direction * 100000.0, ECC_Visibility, Params))
		{
			OutWorldPoint = State.SnapPointToGrid(Hit.ImpactPoint);
			OutWorldNormal = Hit.ImpactNormal;
			return true;
		}
	}

	FVector PlaneHit;
	if (IntersectRayPlane(Ray, FVector(0.0, 0.0, FallbackPlaneZ), FVector::UpVector, PlaneHit) && FVector::Distance(PlaneHit, Ray.Origin) < 100000.0)
	{
		OutWorldPoint = State.SnapPointToGrid(PlaneHit);
		OutWorldPoint.Z = FallbackPlaneZ;
		OutWorldNormal = FVector::UpVector;
		return true;
	}
	return false;
}

bool AnvilViewport::IntersectRayPlane(const FAnvilViewRay& Ray, const FVector& PlaneOrigin, const FVector& PlaneNormal, FVector& OutPoint)
{
	if (!Ray.IsValid())
	{
		return false;
	}
	const double Denom = FVector::DotProduct(Ray.Direction, PlaneNormal);
	if (FMath::Abs(Denom) < 1e-4)
	{
		return false;
	}
	const double T = FVector::DotProduct(PlaneOrigin - Ray.Origin, PlaneNormal) / Denom;
	if (T <= 0.0)
	{
		return false;
	}
	OutPoint = Ray.Origin + Ray.Direction * T;
	return true;
}

void AnvilViewport::DrawDimensionLabel(FCanvas* Canvas, const FSceneView* View, const FVector& WorldA, const FVector& WorldB)
{
	if (!Canvas || !View || !GEngine)
	{
		return;
	}
	const double Len = FVector::Distance(WorldA, WorldB);
	if (Len < 0.1)
	{
		return;
	}

	const FVector Mid = 0.5 * (WorldA + WorldB);
	FVector2D ScreenPos;
	if (!View->WorldToPixel(Mid, ScreenPos))
	{
		return;
	}

	const FVector D = (WorldB - WorldA).GetAbs();
	FLinearColor Color(0.45f, 0.78f, 1.0f); // Z blue
	if (D.X >= D.Y && D.X >= D.Z)
	{
		Color = FLinearColor(1.0f, 0.42f, 0.42f); // X red
	}
	else if (D.Y >= D.X && D.Y >= D.Z)
	{
		Color = FLinearColor(0.45f, 1.0f, 0.48f); // Y green
	}

	const bool bIsInteger = FMath::Abs(Len - FMath::RoundToDouble(Len)) < 0.05;
	const FString Label = bIsInteger
		? FString::Printf(TEXT("%.0f"), FMath::RoundToDouble(Len))
		: FString::Printf(TEXT("%.2f"), Len);

	// Same look as the size box labels: large, on a dark pill.
	const float DPIScale = FMath::Max(0.01f, Canvas->GetDPIScale());
	const FVector2D Pos = ScreenPos / DPIScale;
	const UFont* Font = GEngine->GetLargeFont();
	const float TextScale = 1.25f;
	int32 TextW = 0, TextH = 0;
	StringSize(Font, TextW, TextH, *Label);
	const FVector2D BoxSize(static_cast<float>(TextW) * TextScale + 12.0f, static_cast<float>(TextH) * TextScale + 6.0f);
	FCanvasTileItem Background(Pos - BoxSize * 0.5, BoxSize, FLinearColor(0.02f, 0.02f, 0.03f, 0.78f));
	Background.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Background);

	FCanvasTextItem TextItem(Pos, FText::FromString(Label), Font, Color);
	TextItem.Scale = FVector2D(TextScale, TextScale);
	TextItem.bCentreX = true;
	TextItem.bCentreY = true;
	TextItem.EnableShadow(FLinearColor(0.f, 0.f, 0.f, 0.9f));
	Canvas->DrawItem(TextItem);
}

namespace AnvilViewportLocal
{
	// Bright on purpose: these are read at a glance over any material.
	const FLinearColor AxisColors[3] = {
		FLinearColor(1.0f, 0.22f, 0.20f),
		FLinearColor(0.30f, 1.0f, 0.25f),
		FLinearColor(0.25f, 0.60f, 1.0f) };
	const FLinearColor SizeBoxColor(1.0f, 0.86f, 0.12f);
	const double MinMeasuredSize = 0.1;
}

void AnvilViewport::GetBoxAxisEdges(const FSceneView* View, const FBox& WorldBox, FVector& OutCorner, FVector OutEnds[3])
{
	const FVector Eye = (View && View->IsPerspectiveProjection())
		? View->ViewMatrices.GetViewOrigin()
		: WorldBox.GetCenter() - (View ? View->GetViewDirection() : FVector::ForwardVector) * 1000000.0;

	for (int32 Axis = 0; Axis < 3; ++Axis)
	{
		OutCorner[Axis] = FMath::Abs(Eye[Axis] - WorldBox.Min[Axis]) <= FMath::Abs(Eye[Axis] - WorldBox.Max[Axis]) ? WorldBox.Min[Axis] : WorldBox.Max[Axis];
	}
	for (int32 Axis = 0; Axis < 3; ++Axis)
	{
		OutEnds[Axis] = OutCorner;
		OutEnds[Axis][Axis] = (OutCorner[Axis] == WorldBox.Min[Axis]) ? WorldBox.Max[Axis] : WorldBox.Min[Axis];
	}
}

void AnvilViewport::DrawSizeBox(FPrimitiveDrawInterface* PDI, const FSceneView* View, const FBox& WorldBox)
{
	using namespace AnvilViewportLocal;
	if (!PDI || !View || !WorldBox.IsValid)
	{
		return;
	}

	FVector Corner;
	FVector Ends[3];
	GetBoxAxisEdges(View, WorldBox, Corner, Ends);
	const FVector Size = WorldBox.GetSize();

	// Dashes of a constant size on screen.
	double DashSize;
	if (View->IsPerspectiveProjection())
	{
		DashSize = FVector::Distance(View->ViewMatrices.GetViewOrigin(), WorldBox.GetCenter()) * 0.008;
	}
	else
	{
		const double ScaleX = View->ViewMatrices.GetProjectionMatrix().M[0][0];
		DashSize = (FMath::Abs(ScaleX) > 1e-9 ? 2.0 / FMath::Abs(ScaleX) : 1000.0) * 0.004;
	}
	DashSize = FMath::Max3(DashSize, 0.5, Size.GetMax() / 150.0);

	for (int32 Axis = 0; Axis < 3; ++Axis)
	{
		if (Size[Axis] < MinMeasuredSize)
		{
			continue;
		}
		const int32 U = (Axis + 1) % 3;
		const int32 V = (Axis + 2) % 3;
		for (int32 i = 0; i < 4; ++i)
		{
			FVector A;
			A[Axis] = WorldBox.Min[Axis];
			A[U] = (i & 1) ? WorldBox.Max[U] : WorldBox.Min[U];
			A[V] = (i & 2) ? WorldBox.Max[V] : WorldBox.Min[V];
			FVector B = A;
			B[Axis] = WorldBox.Max[Axis];

			if (A[U] == Corner[U] && A[V] == Corner[V])
			{
				PDI->DrawLine(A, B, AxisColors[Axis], SDPG_Foreground, 3.0f, 0.0f, true);
			}
			else
			{
				DrawDashedLine(PDI, A, B, SizeBoxColor, DashSize, SDPG_Foreground);
			}
		}
	}
}

void AnvilViewport::DrawBoxDimensions(FCanvas* Canvas, const FSceneView* View, const FBox& WorldBox)
{
	using namespace AnvilViewportLocal;
	if (!Canvas || !View || !GEngine || !WorldBox.IsValid)
	{
		return;
	}

	FVector Corner;
	FVector Ends[3];
	GetBoxAxisEdges(View, WorldBox, Corner, Ends);
	const FVector Size = WorldBox.GetSize();
	const TCHAR* AxisNames[3] = { TEXT("X"), TEXT("Y"), TEXT("Z") };
	const UFont* Font = GEngine->GetLargeFont();
	const float DPIScale = FMath::Max(0.01f, Canvas->GetDPIScale());

	for (int32 Axis = 0; Axis < 3; ++Axis)
	{
		if (Size[Axis] < MinMeasuredSize)
		{
			continue;
		}
		FVector2D ScreenPos;
		if (!View->WorldToPixel(0.5 * (Corner + Ends[Axis]), ScreenPos))
		{
			continue;
		}
		ScreenPos /= DPIScale;

		const bool bIsInteger = FMath::Abs(Size[Axis] - FMath::RoundToDouble(Size[Axis])) < 0.05;
		const FString Label = bIsInteger
			? FString::Printf(TEXT("%s %.0f"), AxisNames[Axis], FMath::RoundToDouble(Size[Axis]))
			: FString::Printf(TEXT("%s %.1f"), AxisNames[Axis], Size[Axis]);

		const float TextScale = 1.5f;
		int32 TextW = 0, TextH = 0;
		StringSize(Font, TextW, TextH, *Label);
		const FVector2D BoxSize(static_cast<float>(TextW) * TextScale + 16.0f, static_cast<float>(TextH) * TextScale + 8.0f);
		FCanvasTileItem Background(ScreenPos - BoxSize * 0.5, BoxSize, FLinearColor(0.02f, 0.02f, 0.03f, 0.82f));
		Background.BlendMode = SE_BLEND_Translucent;
		Canvas->DrawItem(Background);

		FCanvasTextItem TextItem(ScreenPos, FText::FromString(Label), Font, AxisColors[Axis]);
		TextItem.Scale = FVector2D(TextScale, TextScale);
		TextItem.bCentreX = true;
		TextItem.bCentreY = true;
		TextItem.EnableShadow(FLinearColor(0.f, 0.f, 0.f, 0.9f));
		Canvas->DrawItem(TextItem);
	}
}

void AnvilViewport::DrawSelectionFill(
	FPrimitiveDrawInterface* PDI,
	const FSceneView* View,
	const FDynamicMesh3& Mesh,
	const TArray<int32>& Triangles,
	const FTransform& LocalToWorld,
	const FLinearColor& Color)
{
	if (!PDI || !View || !GEngine || !GEngine->GeomMaterial || Triangles.Num() == 0)
	{
		return;
	}

	// The foreground layer has no depth test, so faces looking away from the camera are dropped here;
	// without that the far side of the brush would shine through the near one.
	const bool bPerspective = View->IsPerspectiveProjection();
	const FVector3d LocalEye(LocalToWorld.InverseTransformPosition(View->ViewMatrices.GetViewOrigin()));
	const FVector3d LocalViewDir(LocalToWorld.InverseTransformVector(View->GetViewDirection()));

	FDynamicMeshBuilder Builder(View->GetFeatureLevel());
	int32 NumAdded = 0;
	for (int32 Tid : Triangles)
	{
		if (!Mesh.IsTriangle(Tid))
		{
			continue;
		}
		FVector3d A, B, C;
		Mesh.GetTriVertices(Tid, A, B, C);
		const FVector3d Normal = Mesh.GetTriNormal(Tid);
		const double Facing = bPerspective ? Normal.Dot(LocalEye - A) : -Normal.Dot(LocalViewDir);
		if (Facing <= 0.0)
		{
			continue;
		}
		const int32 I0 = Builder.AddVertex(FVector3f(A), FVector2f::ZeroVector, FVector3f::XAxisVector, FVector3f::YAxisVector, FVector3f::ZAxisVector, FColor::White);
		const int32 I1 = Builder.AddVertex(FVector3f(B), FVector2f::ZeroVector, FVector3f::XAxisVector, FVector3f::YAxisVector, FVector3f::ZAxisVector, FColor::White);
		const int32 I2 = Builder.AddVertex(FVector3f(C), FVector2f::ZeroVector, FVector3f::XAxisVector, FVector3f::YAxisVector, FVector3f::ZAxisVector, FColor::White);
		Builder.AddTriangle(I0, I1, I2);
		++NumAdded;
	}
	if (NumAdded == 0)
	{
		return;
	}

	FAnvilFrameMaterialProxy* Proxy = new FAnvilFrameMaterialProxy(GEngine->GeomMaterial->GetRenderProxy(), Color);
	PDI->RegisterDynamicResource(Proxy);
	Builder.Draw(PDI, LocalToWorld.ToMatrixWithScale(), Proxy, SDPG_Foreground, true, false);
}

void AnvilViewport::DrawStatusPill(FCanvas* Canvas, FViewport* Viewport, const FString& Text, const FLinearColor& TextColor)
{
	if (!Canvas || !Viewport || !GEngine || Text.IsEmpty())
	{
		return;
	}
	const float DPIScale = FMath::Max(0.01f, Canvas->GetDPIScale());
	const FIntPoint ViewSize = Viewport->GetSizeXY();
	const FVector2D CenterBottom(ViewSize.X * 0.5f / DPIScale, (ViewSize.Y - 34.0f) / DPIScale);

	const UFont* Font = GEngine->GetMediumFont();
	int32 TextW = 0, TextH = 0;
	StringSize(Font, TextW, TextH, *Text);

	const float BoxW = static_cast<float>(TextW) + 28.0f;
	const float BoxH = FMath::Max(26.0f, static_cast<float>(TextH) + 10.0f);
	FCanvasTileItem BgTile(FVector2D(CenterBottom.X - BoxW * 0.5f, CenterBottom.Y - BoxH * 0.5f), FVector2D(BoxW, BoxH), FLinearColor(0.05f, 0.06f, 0.08f, 0.86f));
	BgTile.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(BgTile);

	FCanvasTextItem TextItem(CenterBottom, FText::FromString(Text), Font, TextColor);
	TextItem.bCentreX = true;
	TextItem.bCentreY = true;
	TextItem.EnableShadow(FLinearColor::Black);
	Canvas->DrawItem(TextItem);
}

void AnvilViewport::DrawTriangleFill(
	FPrimitiveDrawInterface* PDI,
	const FSceneView* View,
	const FDynamicMesh3& Mesh,
	const TArray<int32>& Triangles,
	const FTransform& LocalToWorld,
	const FVector3d& LocalNormal,
	const FLinearColor& Color)
{
	if (!PDI || !View || !GEngine || !GEngine->GeomMaterial || Triangles.Num() == 0)
	{
		return;
	}

	// Lift by a constant world distance regardless of actor scale.
	const FVector Scale = LocalToWorld.GetScale3D().GetAbs();
	const double MaxScale = FMath::Max3(Scale.X, Scale.Y, Scale.Z);
	const FVector3f Lift = FVector3f(LocalNormal) * static_cast<float>(0.3 / FMath::Max(MaxScale, 0.001));

	FDynamicMeshBuilder Builder(View->GetFeatureLevel());
	for (int32 Tid : Triangles)
	{
		if (!Mesh.IsTriangle(Tid))
		{
			continue;
		}
		FVector3d A, B, C;
		Mesh.GetTriVertices(Tid, A, B, C);
		const int32 I0 = Builder.AddVertex(FVector3f(A) + Lift, FVector2f::ZeroVector, FVector3f::XAxisVector, FVector3f::YAxisVector, FVector3f::ZAxisVector, FColor::White);
		const int32 I1 = Builder.AddVertex(FVector3f(B) + Lift, FVector2f::ZeroVector, FVector3f::XAxisVector, FVector3f::YAxisVector, FVector3f::ZAxisVector, FColor::White);
		const int32 I2 = Builder.AddVertex(FVector3f(C) + Lift, FVector2f::ZeroVector, FVector3f::XAxisVector, FVector3f::YAxisVector, FVector3f::ZAxisVector, FColor::White);
		Builder.AddTriangle(I0, I1, I2);
	}

	FAnvilFrameMaterialProxy* Proxy = new FAnvilFrameMaterialProxy(GEngine->GeomMaterial->GetRenderProxy(), Color);
	PDI->RegisterDynamicResource(Proxy);
	Builder.Draw(PDI, LocalToWorld.ToMatrixWithScale(), Proxy, SDPG_World, true, false);
}
