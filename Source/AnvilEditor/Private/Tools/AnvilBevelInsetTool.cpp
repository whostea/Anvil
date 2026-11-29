#include "Tools/AnvilTools.h"
#include "AnvilEditorMode.h"
#include "AnvilMeshOps.h"
#include "AnvilSettings.h"

#include "EditorViewportClient.h"
#include "CanvasItem.h"
#include "CanvasTypes.h"
#include "Engine/Engine.h"
#include "ScopedTransaction.h"
#include "Materials/MaterialInterface.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/MemoryWriter.h"

using namespace UE::Geometry;

namespace AnvilBevelLocal
{
	/** Below this the tool shows (and applies) nothing. */
	constexpr double MinAmount = 0.1;

	/** World units per pixel of mouse travel near the brush, so the amount follows the cursor at any zoom. */
	double GetUnitsPerPixel(FEditorViewportClient* ViewportClient, const AAnvilMeshActor* Target)
	{
		if (!ViewportClient || !ViewportClient->Viewport)
		{
			return 0.25;
		}
		if (!ViewportClient->IsPerspective())
		{
			return FMath::Max(0.02, static_cast<double>(ViewportClient->GetOrthoUnitsPerPixel(ViewportClient->Viewport)));
		}
		const FVector Focus = Target ? Target->GetComponentsBoundingBox(true).GetCenter() : FVector::ZeroVector;
		return FMath::Max(0.02, FVector::Distance(ViewportClient->GetViewLocation(), Focus) * 0.0009);
	}
}

namespace AnvilBevelLocal
{
	/**
	 * Every applied bevel / inset leaves its exact input behind in Saved/AnvilRepro (mesh before, selection,
	 * amount, segments, roundness, material slots, mesh after), so a bad result seen in the editor can be
	 * replayed offline by the AnvilInspect commandlet instead of guessed at.
	 */
	void SaveRepro(const FAnvilMeshSnapshot& Before, const FDynamicMesh3& After, const TArray<int32>& Elements, bool bIsBevel, bool bOnEdges,
		double Amount, int32 Segments, double Roundness, double UnitsPerUVTile)
	{
		TArray<uint8> Bytes;
		FMemoryWriter Ar(Bytes);
		int32 Version = 1;
		Ar << Version;
		int32 Kind = bIsBevel ? (bOnEdges ? 0 : 1) : 2;
		Ar << Kind;
		TArray<int32> Ids = Elements;
		Ar << Ids;
		Ar << Amount << Segments << Roundness << UnitsPerUVTile;
		TArray<FString> Slots;
		for (const TObjectPtr<UMaterialInterface>& M : Before.Materials)
		{
			Slots.Add(M ? M->GetPathName() : FString(TEXT("None")));
		}
		Ar << Slots;
		FDynamicMesh3 BeforeCopy(Before.Mesh);
		BeforeCopy.Serialize(Ar);
		FDynamicMesh3 AfterCopy(After);
		AfterCopy.Serialize(Ar);

		const FString Dir = FPaths::ProjectSavedDir() / TEXT("AnvilRepro");
		const FString Stamp = FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S"));
		FFileHelper::SaveArrayToFile(Bytes, *(Dir / FString::Printf(TEXT("%s_%s.bin"), bIsBevel ? TEXT("bevel") : TEXT("inset"), *Stamp)));
	}
}

bool FAnvilBevelInsetTool::Begin(FText& OutFailReason)
{
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	AAnvilMeshActor* ActiveActor = Mode.GetActiveMeshActor();

	bOnEdges = bIsBevel && State.SelectMode == EAnvilSelectMode::Edge;
	if (bOnEdges)
	{
		Elements = Mode.GetSelectedEdges().Array();
	}
	else if (State.SelectMode == EAnvilSelectMode::Face)
	{
		Elements = Mode.GetSelectedGroups().Array();
	}

	if (!ActiveActor || !ActiveActor->GetAnvilMesh() || Elements.Num() == 0)
	{
		OutFailReason = bIsBevel
			? NSLOCTEXT("Anvil", "BevelNeedsSel", "Bevel: select edges or faces first")
			: NSLOCTEXT("Anvil", "InsetNeedsSel", "Inset: select faces first");
		return false;
	}

	Actor = ActiveActor;
	PreSnapshot = ActiveActor->CaptureSnapshot();
	// Like Blender: the tool starts at zero and the amount grows as the mouse moves away from where it was.
	// (Starting from the last used width made B instantly carve a huge bevel.)
	BaseValue = 0.0;
	CurrentValue = 0.0;
	// The mouse anchor is taken on the first move: the tool may be started from a panel button, where the
	// last known viewport cursor position is stale and would make the amount jump.
	bHasAnchor = false;
	return true;
}

void FAnvilBevelInsetTool::Cancel()
{
	if (AAnvilMeshActor* Target = Actor.Get())
	{
		Target->ApplySnapshot(PreSnapshot, true);
	}
}

void FAnvilBevelInsetTool::ApplyPreview()
{
	AAnvilMeshActor* Target = Actor.Get();
	if (!Target)
	{
		return;
	}
	const FAnvilEditorState& State = FAnvilEditorState::Get();

	// Always rebuild from the untouched mesh; collision is rebuilt once on commit.
	Target->ApplySnapshot(PreSnapshot, false);
	if (CurrentValue < AnvilBevelLocal::MinAmount)
	{
		return;
	}
	Target->EditAnvilMesh([&](FDynamicMesh3& Mesh)
	{
		const FAnvilGroupTopology Topo(&Mesh);
		if (!bIsBevel)
		{
			TArray<int32> Inner;
			FAnvilMeshOps::InsetFaces(Mesh, Elements, CurrentValue, State.GetUnitsPerUVTile(), Inner);
		}
		else if (bOnEdges)
		{
			FAnvilMeshOps::BevelEdges(Mesh, Topo, Elements, CurrentValue, State.BevelSegments, State.BevelRoundness, State.GetUnitsPerUVTile());
		}
		else
		{
			FAnvilMeshOps::BevelFaces(Mesh, Topo, Elements, CurrentValue, State.BevelSegments, State.BevelRoundness, State.GetUnitsPerUVTile());
		}
	}, true, false);
}

void FAnvilBevelInsetTool::OnMouseMove(FEditorViewportClient* ViewportClient, int32 MouseX, int32 MouseY)
{
	if (!bHasAnchor)
	{
		bHasAnchor = true;
		AnchorMouseX = MouseX;
		AnchorMouseY = MouseY;
		LastMouseX = MouseX;
		LastMouseY = MouseY;
		return;
	}
	LastMouseX = MouseX;
	LastMouseY = MouseY;

	const double UnitsPerPixel = AnvilBevelLocal::GetUnitsPerPixel(ViewportClient, Actor.Get());
	LastUnitsPerPixel = UnitsPerPixel;
	double NewValue = FMath::Max(0.0, static_cast<double>(MouseX - AnchorMouseX) * UnitsPerPixel);
	// Ctrl snaps the amount to whole units for clean, repeatable numbers.
	if (ViewportClient && ViewportClient->IsCtrlPressed())
	{
		NewValue = FMath::RoundToDouble(NewValue);
	}
	if (!FMath::IsNearlyEqual(NewValue, CurrentValue, 1e-4))
	{
		CurrentValue = NewValue;
		ApplyPreview();
	}
}

bool FAnvilBevelInsetTool::OnInputKey(FEditorViewportClient* ViewportClient, FKey Key, EInputEvent Event)
{
	if (Key == EKeys::MouseScrollUp || Key == EKeys::MouseScrollDown)
	{
		if (bIsBevel && Event == IE_Pressed)
		{
			FAnvilEditorState& State = FAnvilEditorState::Get();
			State.BevelSegments = FMath::Clamp(State.BevelSegments + (Key == EKeys::MouseScrollUp ? 1 : -1), 0, 16);
			ApplyPreview();
		}
		// Swallow the wheel either way: zooming the camera mid-drag would shift the anchor.
		return true;
	}

	if (Key == EKeys::LeftMouseButton || Key == EKeys::Enter)
	{
		if (Event == IE_Pressed || Event == IE_DoubleClick)
		{
			Commit();
		}
		return true;
	}
	return false;
}

void FAnvilBevelInsetTool::Commit()
{
	FAnvilEditorState& State = FAnvilEditorState::Get();
	if (bIsBevel)
	{
		State.BevelWidth = static_cast<float>(CurrentValue);
	}
	else
	{
		State.InsetDistance = static_cast<float>(CurrentValue);
	}

	if (CurrentValue < AnvilBevelLocal::MinAmount)
	{
		// Nothing was dialled in: leave the mesh as it was and record nothing.
		if (AAnvilMeshActor* Target = Actor.Get())
		{
			Target->ApplySnapshot(PreSnapshot, true);
		}
		Mode.FinishActiveTool();
		return;
	}

	if (AAnvilMeshActor* Target = Actor.Get())
	{
		if (Target->GetAnvilMesh())
		{
			AnvilBevelLocal::SaveRepro(PreSnapshot, *Target->GetAnvilMesh(), Elements, bIsBevel, bOnEdges, CurrentValue,
				State.BevelSegments, State.BevelRoundness, State.GetUnitsPerUVTile());
		}
		Target->CommitMeshEdit(true, true);
		const FScopedTransaction Tx(bIsBevel
			? NSLOCTEXT("Anvil", "TxBevel", "Anvil Bevel")
			: NSLOCTEXT("Anvil", "TxInset", "Anvil Inset"));
		Mode.RecordMeshChange(Target, MoveTemp(PreSnapshot));
	}

	// Must be the last statement: the mode retires this tool.
	Mode.FinishActiveTool();
}

void FAnvilBevelInsetTool::DrawHUD(FCanvas* Canvas, const FSceneView* View)
{
	// A slider on the screen where the drag started, so it is obvious which way to move: a track to the right
	// with "+" at its end, filled up to the cursor, the amount on a label next to the cursor.
	if (!Canvas || !bHasAnchor)
	{
		return;
	}
	const float DPI = FMath::Max(0.01f, Canvas->GetDPIScale());
	const FVector2D Anchor(AnchorMouseX / DPI, AnchorMouseY / DPI);
	const FVector2D Cursor(LastMouseX / DPI, LastMouseY / DPI);
	// Sized for the viewport: on a 4K screen at 100% the canvas is 2000+ units tall and 2 px lines vanish.
	const double S = Canvas->GetRenderTarget()
		? FMath::Clamp(Canvas->GetRenderTarget()->GetSizeXY().Y / DPI / 1000.0, 1.0, 3.0)
		: 1.0;
	const double Travel = FMath::Max(0.0, Cursor.X - Anchor.X);
	const double TrackLen = FMath::Max(260.0 * S, Travel + 90.0 * S);
	const FVector2D TrackEnd(Anchor.X + TrackLen, Anchor.Y);

	const FLinearColor Accent(1.0f, 0.72f, 0.18f);
	const FLinearColor Dim(0.85f, 0.85f, 0.9f, 0.55f);
	const FLinearColor Shadow(0.0f, 0.0f, 0.0f, 0.65f);

	auto Line = [Canvas, S](const FVector2D& A, const FVector2D& B, const FLinearColor& Color, float Thickness)
	{
		FCanvasLineItem Item(A, B);
		Item.SetColor(Color);
		Item.LineThickness = Thickness * S;
		Canvas->DrawItem(Item);
	};
	auto Label = [Canvas, S](const FVector2D& Pos, const FString& Text, const FLinearColor& Color, double Scale, bool bCentre)
	{
		const UFont* Font = GEngine->GetLargeFont();
		int32 W = 0, H = 0;
		StringSize(Font, W, H, *Text);
		Scale *= S;
		const FVector2D Size(W * Scale + 12.0 * S, H * Scale + 6.0 * S);
		const FVector2D TopLeft = bCentre ? Pos - Size * 0.5 : FVector2D(Pos.X, Pos.Y - Size.Y * 0.5);
		FCanvasTileItem Back(TopLeft, Size, FLinearColor(0.02f, 0.02f, 0.03f, 0.8f));
		Back.BlendMode = SE_BLEND_Translucent;
		Canvas->DrawItem(Back);
		FCanvasTextItem Item(TopLeft + Size * 0.5, FText::FromString(Text), Font, Color);
		Item.Scale = FVector2D(Scale, Scale);
		Item.EnableShadow(FLinearColor(0.f, 0.f, 0.f, 0.9f));
		Item.bCentreX = true;
		Item.bCentreY = true;
		Canvas->DrawItem(Item);
	};

	// Track with a shadow, so it reads over any texture.
	Line(Anchor + FVector2D(S, S), TrackEnd + FVector2D(S, S), Shadow, 3.0f);
	Line(Anchor, TrackEnd, Dim, 2.0f);

	// Tick every whole step that is at least ~24 px apart: 1, 2, 4, 8, 16... units.
	const double PxPerUnit = 1.0 / FMath::Max(1e-4, LastUnitsPerPixel) / DPI;
	double Step = 1.0;
	while (Step * PxPerUnit < 24.0 * S && Step < 4096.0)
	{
		Step *= 2.0;
	}
	for (double X = Step * PxPerUnit; X < TrackLen - 14.0 * S; X += Step * PxPerUnit)
	{
		Line(FVector2D(Anchor.X + X, Anchor.Y - 4.0 * S), FVector2D(Anchor.X + X, Anchor.Y + 4.0 * S), Dim, 1.0f);
	}

	// Filled part: what is dialled in.
	if (Travel > 0.5)
	{
		Line(Anchor + FVector2D(S, S), FVector2D(Anchor.X + Travel, Anchor.Y) + FVector2D(S, S), Shadow, 5.0f);
		Line(Anchor, FVector2D(Anchor.X + Travel, Anchor.Y), Accent, 4.0f);
	}

	// Start mark and the arrow head at the "+" end.
	Line(FVector2D(Anchor.X, Anchor.Y - 9.0 * S), FVector2D(Anchor.X, Anchor.Y + 9.0 * S), FLinearColor::White, 2.0f);
	Line(TrackEnd, TrackEnd + FVector2D(-12.0, -7.0) * S, Accent, 2.5f);
	Line(TrackEnd, TrackEnd + FVector2D(-12.0, 7.0) * S, Accent, 2.5f);
	Label(TrackEnd + FVector2D(10.0, 0.0) * S, TEXT("+"), Accent, 1.2, false);

	// Where the cursor is on the track, when it has wandered off it vertically.
	const FVector2D OnTrack(Anchor.X + Travel, Anchor.Y);
	if (FMath::Abs(Cursor.Y - Anchor.Y) > 12.0 * S)
	{
		for (double T = 0.0; T < 1.0; T += 0.1)
		{
			Line(FMath::Lerp(OnTrack, Cursor, T), FMath::Lerp(OnTrack, Cursor, FMath::Min(1.0, T + 0.05)), Dim, 1.0f);
		}
	}
	FCanvasBoxItem Knob(OnTrack - FVector2D(6.0, 6.0) * S, FVector2D(12.0, 12.0) * S);
	Knob.SetColor(Travel > 0.5 ? Accent : FLinearColor::White);
	Knob.LineThickness = 2.0f * S;
	Canvas->DrawItem(Knob);

	// The amount by the cursor; before anything is dialled in, the hint which way to go.
	const FString Name = bIsBevel ? TEXT("Bevel") : TEXT("Inset");
	FString Text;
	if (CurrentValue < AnvilBevelLocal::MinAmount)
	{
		Text = FString::Printf(TEXT("%s: move the mouse right  -->"), *Name);
	}
	else if (bIsBevel)
	{
		Text = FString::Printf(TEXT("Bevel %.1f   x%d"), CurrentValue, FAnvilEditorState::Get().BevelSegments);
	}
	else
	{
		Text = FString::Printf(TEXT("Inset %.1f"), CurrentValue);
	}
	Label(Cursor + FVector2D(18.0, -24.0) * S, Text, CurrentValue < AnvilBevelLocal::MinAmount ? FLinearColor::White : Accent, 1.3, false);
}

FString FAnvilBevelInsetTool::GetStatusText() const
{
	if (bIsBevel)
	{
		return FString::Printf(TEXT("BEVEL  %.1f  x%d segments  |  Move the mouse right: width (Ctrl: whole units)  |  Scroll: segments  |  LMB / Enter: apply  |  RMB / Esc: cancel"),
			CurrentValue, FAnvilEditorState::Get().BevelSegments);
	}
	return FString::Printf(TEXT("INSET  %.1f  |  Move the mouse right: distance (Ctrl: whole units)  |  LMB / Enter: apply  |  RMB / Esc: cancel"), CurrentValue);
}
