#include "Tools/AnvilTools.h"
#include "AnvilEditorMode.h"
#include "AnvilSettings.h"
#include "AnvilViewportUtils.h"

#include "EditorViewportClient.h"
#include "SceneManagement.h"

bool FAnvilBlockTool::StepBack()
{
	// First right-click / Escape abandons the block in progress, the second one leaves the tool.
	if (Stage != EStage::Idle)
	{
		Stage = EStage::Idle;
		return true;
	}
	return false;
}

FBox FAnvilBlockTool::GetPreviewBox() const
{
	const double H = (Stage == EStage::Footprint) ? 0.0 : Height;
	return FBox(
		FVector(FMath::Min(BaseStart.X, BaseEnd.X), FMath::Min(BaseStart.Y, BaseEnd.Y), FMath::Min(BasePlaneZ, BasePlaneZ + H)),
		FVector(FMath::Max(BaseStart.X, BaseEnd.X), FMath::Max(BaseStart.Y, BaseEnd.Y), FMath::Max(BasePlaneZ, BasePlaneZ + H)));
}

void FAnvilBlockTool::OnMouseMove(FEditorViewportClient* ViewportClient, int32 MouseX, int32 MouseY)
{
	if (!ViewportClient || !ViewportClient->Viewport)
	{
		return;
	}
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	const FAnvilViewRay Ray(ViewportClient, MouseX, MouseY);
	if (!Ray.IsValid())
	{
		return;
	}

	if (Stage == EStage::Idle)
	{
		FVector Normal;
		bHasHoverPoint = AnvilViewport::RaycastSceneOrPlane(Mode.GetWorld(), Ray, 0.0, HoverPoint, Normal);
	}
	else if (Stage == EStage::Footprint)
	{
		// The footprint lives on the horizontal plane through the first point.
		FVector Hit;
		if (AnvilViewport::IntersectRayPlane(Ray, FVector(0.0, 0.0, BasePlaneZ), FVector::UpVector, Hit))
		{
			BaseEnd = State.SnapPointToGrid(Hit);
			BaseEnd.Z = BasePlaneZ;
		}
	}
	else
	{
		// Height: intersect a vertical plane through the footprint corner that faces the camera.
		FVector PlaneNormal = Ray.View->GetViewDirection();
		PlaneNormal.Z = 0.0;
		if (!PlaneNormal.Normalize())
		{
			PlaneNormal = FVector::ForwardVector;
		}
		FVector Hit;
		if (AnvilViewport::IntersectRayPlane(Ray, BaseEnd, PlaneNormal, Hit))
		{
			const double Grid = State.GetEffectiveGridSize();
			double H = State.SnapScalarToGrid(Hit.Z - BasePlaneZ);
			if (FMath::Abs(H) < Grid)
			{
				H = (H >= 0.0 ? 1.0 : -1.0) * Grid;
			}
			Height = H;
		}
	}
}

bool FAnvilBlockTool::OnInputKey(FEditorViewportClient* ViewportClient, FKey Key, EInputEvent Event)
{
	const FAnvilEditorState& State = FAnvilEditorState::Get();

	if (Key == EKeys::LeftMouseButton)
	{
		if (Event == IE_Pressed || Event == IE_DoubleClick)
		{
			if (Stage == EStage::Idle)
			{
				const FIntPoint Mouse = Mode.GetLastMousePos();
				OnMouseMove(ViewportClient, Mouse.X, Mouse.Y);
				if (bHasHoverPoint)
				{
					BaseStart = HoverPoint;
					BaseEnd = HoverPoint;
					BasePlaneZ = HoverPoint.Z;
					Stage = EStage::Footprint;
				}
			}
			else if (Stage == EStage::Height)
			{
				Commit();
			}
		}
		else if (Event == IE_Released && Stage == EStage::Footprint)
		{
			// A click without a drag still gives a usable block: one default-size footprint.
			const double Grid = State.GetEffectiveGridSize();
			const double Default = FMath::Max(128.0, Grid);
			if (FMath::Abs(BaseEnd.X - BaseStart.X) < Grid * 0.5) BaseEnd.X = BaseStart.X + Default;
			if (FMath::Abs(BaseEnd.Y - BaseStart.Y) < Grid * 0.5) BaseEnd.Y = BaseStart.Y + Default;
			Stage = EStage::Height;
		}
		return true;
	}

	if (Event == IE_Pressed && Key == EKeys::Enter && Stage != EStage::Idle)
	{
		Commit();
		return true;
	}
	return false;
}

void FAnvilBlockTool::Commit()
{
	const FBox Box = GetPreviewBox();
	const FVector Size = Stage == EStage::Footprint ? FVector(Box.GetSize().X, Box.GetSize().Y, FMath::Abs(Height)) : Box.GetSize();
	const FVector BaseCenter(Box.GetCenter().X, Box.GetCenter().Y, Stage == EStage::Footprint ? FMath::Min(BasePlaneZ, BasePlaneZ + Height) : Box.Min.Z);

	Stage = EStage::Idle;
	if (Size.X > KINDA_SMALL_NUMBER && Size.Y > KINDA_SMALL_NUMBER)
	{
		Mode.SpawnPrimitiveAt(FAnvilEditorState::Get().PrimitiveType, BaseCenter, Size);
	}
}

void FAnvilBlockTool::Render(const FSceneView* View, FPrimitiveDrawInterface* PDI)
{
	const FLinearColor Color(0.2f, 0.95f, 0.45f);
	if (Stage == EStage::Idle)
	{
		if (bHasHoverPoint)
		{
			PDI->DrawPoint(HoverPoint, Color, 10.0f, SDPG_Foreground);
		}
		return;
	}
	DrawWireBox(PDI, GetPreviewBox(), Color, SDPG_Foreground, 2.5f);
}

void FAnvilBlockTool::DrawHUD(FCanvas* Canvas, const FSceneView* View)
{
	if (Stage != EStage::Idle)
	{
		AnvilViewport::DrawBoxDimensions(Canvas, View, GetPreviewBox());
	}
}

FString FAnvilBlockTool::GetStatusText() const
{
	static const TCHAR* Names[] = { TEXT("BOX"), TEXT("CYLINDER"), TEXT("STAIRS"), TEXT("WEDGE"), TEXT("ARCH"), TEXT("SPHERE") };
	const TCHAR* Name = Names[FMath::Clamp(static_cast<int32>(FAnvilEditorState::Get().PrimitiveType), 0, 5)];
	switch (Stage)
	{
	case EStage::Idle:      return FString::Printf(TEXT("BLOCK TOOL [%s]  |  Drag LMB: footprint  |  RMB / Esc: done"), Name);
	case EStage::Footprint: return FString::Printf(TEXT("BLOCK TOOL [%s]  |  Release to set the height  |  Enter: use last height"), Name);
	default:                return FString::Printf(TEXT("BLOCK TOOL [%s]  |  Move: height  |  LMB / Enter: create  |  RMB / Esc: discard"), Name);
	}
}
