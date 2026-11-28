#include "SAnvilFastTextureWindow.h"
#include "AnvilEditorMode.h"
#include "AnvilMeshOps.h"
#include "AnvilSettings.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"

#include "Brushes/SlateRoundedBoxBrush.h"
#include "Editor.h"
#include "EditorModeManager.h"
#include "Framework/Application/SlateApplication.h"
#include "ScopedTransaction.h"
#include "Materials/MaterialInterface.h"
#include "Engine/Texture2D.h"
#include "Rendering/DrawElements.h"
#include "Rendering/SlateRenderer.h"
#include "Styling/AppStyle.h"
#include "Styling/CoreStyle.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboBox.h"

#define LOCTEXT_NAMESPACE "AnvilFastTextureWindow"

namespace AnvilUVCanvasLocal
{
	const FLinearColor Background(0.045f, 0.048f, 0.055f, 1.0f);
	const FLinearColor TileLine(1.0f, 1.0f, 1.0f, 0.10f);
	const FLinearColor SubLine(1.0f, 1.0f, 1.0f, 0.035f);
	const FLinearColor HomeTileLine(1.0f, 1.0f, 1.0f, 0.55f);
	const FLinearColor Accent(1.0f, 0.60f, 0.16f, 1.0f);
	const FLinearColor RefColor(0.25f, 0.65f, 1.0f, 0.85f);
	const FLinearColor TextColor(0.86f, 0.88f, 0.92f, 1.0f);
	const FLinearColor SubduedText(0.55f, 0.58f, 0.63f, 1.0f);
	constexpr double HandleHitTolerance = 11.0;
	constexpr int32 MaxTexturedTiles = 196;

	FSlateFontInfo Font(int32 Size, bool bBold = false)
	{
		return FCoreStyle::GetDefaultFontStyle(bBold ? "Bold" : "Regular", Size);
	}

	FString FormatNumber(float Value)
	{
		return FString::Printf(TEXT("%.3f"), Value);
	}
}

// =========================================================================
// SAnvilUVCanvas
// =========================================================================

void SAnvilUVCanvas::Construct(const FArguments& InArgs)
{
	TextureBrush.DrawAs = ESlateBrushDrawType::Image;
	TextureBrush.Tiling = ESlateBrushTileType::NoTile;
	// The texture tiles, grid and wireframe are drawn in UV space and routinely extend past the widget when zoomed in
	SetClipping(EWidgetClipping::ClipToBounds);
	SetCanTick(true);
	RefreshFromSelection(true);
}

UAnvilEditorMode* SAnvilUVCanvas::GetAnvilMode() const
{
	// The tab can outlive Anvil mode and even the level editor (shutdown): never touch the global mode tools then
	if (!GLevelEditorModeToolsIsValid() || IsEngineExitRequested())
	{
		return nullptr;
	}
	return Cast<UAnvilEditorMode>(GLevelEditorModeTools().GetActiveScriptableMode(UAnvilEditorMode::EM_AnvilEditorModeId));
}

namespace AnvilFastTextureInternal
{
	// Faces the canvas shows / edits: the selected faces, or every face of the active mesh when nothing is selected
	static void GatherTargetGroups(UAnvilEditorMode* Mode, AAnvilMeshActor* Actor, TArray<int32>& OutGroupIDs)
	{
		OutGroupIDs.Reset();
		if (!Mode || !Actor || !Actor->GetAnvilMesh())
		{
			return;
		}
		OutGroupIDs = Mode->GetSelectedGroups().Array();
		if (OutGroupIDs.Num() == 0)
		{
			for (const UE::Geometry::FGroupTopology::FGroup& G : Actor->GetGroupTopology().Groups)
			{
				OutGroupIDs.Add(G.GroupID);
			}
		}
		OutGroupIDs.Sort();
	}
}

void SAnvilUVCanvas::RefreshFromSelection(bool bForceFrame)
{
	CachedTris.Reset();
	OutlineEdges.Reset();
	InnerEdges.Reset();
	bHasValidUVs = false;
	PreviewTexture = FAnvilEditorState::Get().GetDefaultGreyboxTexture();

	UAnvilEditorMode* Mode = GetAnvilMode();
	AAnvilMeshActor* Actor = Mode ? Mode->GetActiveMeshActor() : nullptr;
	TArray<int32> GroupIDs;
	AnvilFastTextureInternal::GatherTargetGroups(Mode, Actor, GroupIDs);

	// Other faces (or another brush) than last time: bring them into view.
	if (bForceFrame || Actor != ShownActor.Get() || GroupIDs != ShownGroups)
	{
		bPendingFrame = true;
	}
	ShownActor = Actor;
	ShownGroups = GroupIDs;

	if (!Actor || GroupIDs.Num() == 0)
	{
		return;
	}

	bHasValidUVs = FAnvilMeshOps::GatherGroupUVData(
		*Actor->GetAnvilMesh(),
		GroupIDs,
		FAnvilEditorState::Get().GetUnitsPerUVTile(),
		CachedTris,
		CachedUVBounds,
		CachedWorldRefSize);
	RebuildEdgeCache();

	// The texture of the faces' material is the backdrop, so the UVs can be placed against what they will show.
	if (UMaterialInterface* Mat = FAnvilMeshOps::GetPrimaryMaterialForGroups(Actor, GroupIDs))
	{
		TArray<UTexture*> UsedTextures;
		Mat->GetUsedTextures(UsedTextures);
		for (UTexture* Tex : UsedTextures)
		{
			UTexture2D* Tex2D = Cast<UTexture2D>(Tex);
			if (Tex2D && Tex2D->CompressionSettings != TC_Normalmap && Tex2D->CompressionSettings != TC_Masks)
			{
				PreviewTexture = Tex2D;
				break;
			}
		}
	}
}

void SAnvilUVCanvas::RebuildEdgeCache()
{
	// An edge used by one triangle is on the outline of a UV island; shared ones are the inner triangulation.
	TMap<TPair<FIntPoint, FIntPoint>, int32> Uses;
	auto Key = [](const FVector2f& P) { return FIntPoint(FMath::RoundToInt(P.X * 8192.f), FMath::RoundToInt(P.Y * 8192.f)); };
	auto EdgeKey = [&](const FVector2f& A, const FVector2f& B)
	{
		FIntPoint KA = Key(A), KB = Key(B);
		if (KB.X < KA.X || (KB.X == KA.X && KB.Y < KA.Y))
		{
			Swap(KA, KB);
		}
		return TPair<FIntPoint, FIntPoint>(KA, KB);
	};
	for (const FAnvilUVTriangle2D& Tri : CachedTris)
	{
		++Uses.FindOrAdd(EdgeKey(Tri.A, Tri.B));
		++Uses.FindOrAdd(EdgeKey(Tri.B, Tri.C));
		++Uses.FindOrAdd(EdgeKey(Tri.C, Tri.A));
	}
	auto Classify = [&](const FVector2f& A, const FVector2f& B)
	{
		(Uses.FindRef(EdgeKey(A, B)) == 1 ? OutlineEdges : InnerEdges).Emplace(A, B);
	};
	for (const FAnvilUVTriangle2D& Tri : CachedTris)
	{
		Classify(Tri.A, Tri.B);
		Classify(Tri.B, Tri.C);
		Classify(Tri.C, Tri.A);
	}
}

void SAnvilUVCanvas::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	SLeafWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);
	const FVector2D Size = AllottedGeometry.GetLocalSize();
	if (bPendingFrame && bHasValidUVs && Size.X > 32.0 && Size.Y > 32.0)
	{
		FrameSelection(Size);
		bPendingFrame = false;
	}
}

void SAnvilUVCanvas::FrameSelection(const FVector2D& ViewSize)
{
	if (!bHasValidUVs)
	{
		return;
	}
	const FVector2f Center = CachedUVBounds.GetCenter();
	const FVector2f Size = CachedUVBounds.GetSize();
	ViewPanUV = FVector2D(Center.X, Center.Y);
	const float MaxDim = FMath::Max3(Size.X, Size.Y, 0.25f);
	// Leave room for the readout and the handles.
	const float Fit = FMath::Min(static_cast<float>(ViewSize.X) / (MaxDim * 1.5f), static_cast<float>(ViewSize.Y) / (MaxDim * 1.6f));
	PixelsPerUVUnit = FMath::Clamp(Fit, 8.f, 6000.f);
}

// UV space as the texture is sampled: U right, V down.
FVector2D SAnvilUVCanvas::UVToScreen(const FVector2f& UV, const FVector2D& ViewSize) const
{
	return FVector2D(
		ViewSize.X * 0.5 + (static_cast<double>(UV.X) - ViewPanUV.X) * PixelsPerUVUnit,
		ViewSize.Y * 0.5 + (static_cast<double>(UV.Y) - ViewPanUV.Y) * PixelsPerUVUnit);
}

FVector2f SAnvilUVCanvas::ScreenToUV(const FVector2D& ScreenPos, const FVector2D& ViewSize) const
{
	return FVector2f(
		static_cast<float>((ScreenPos.X - ViewSize.X * 0.5) / PixelsPerUVUnit + ViewPanUV.X),
		static_cast<float>((ScreenPos.Y - ViewSize.Y * 0.5) / PixelsPerUVUnit + ViewPanUV.Y));
}

float SAnvilUVCanvas::SnapUVDelta(float Val) const
{
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	if (!State.bUVSnapToGrid)
	{
		return Val;
	}
	// One UV tile spans ReferenceTextureResolution texels (see FAnvilEditorState::GetUnitsPerUVTile), so that - not the
	// texel density - is what converts a snap size in pixels to UV units
	const float RefPx = static_cast<float>(FMath::Max(16, State.ReferenceTextureResolution));
	const float StepUV = static_cast<float>(FMath::Max(1, State.UVGridSnapPixels)) / RefPx;
	if (StepUV <= KINDA_SMALL_NUMBER)
	{
		return Val;
	}
	return FMath::RoundToFloat(Val / StepUV) * StepUV;
}

SAnvilUVCanvas::EDragAction SAnvilUVCanvas::HitTestHandles(const FVector2D& LocalPos, const FVector2D& ViewSize) const
{
	using namespace AnvilUVCanvasLocal;
	if (!bHasValidUVs)
	{
		return EDragAction::None;
	}

	const FVector2D TL = UVToScreen(CachedUVBounds.Min, ViewSize);
	const FVector2D BR = UVToScreen(CachedUVBounds.Max, ViewSize);
	const FVector2D Mid = 0.5 * (TL + BR);
	const double Tol = HandleHitTolerance;

	auto Near = [&](const FVector2D& P) { return FVector2D::Distance(LocalPos, P) <= Tol * 1.3; };
	if (Near(TL)) return EDragAction::ScaleNW;
	if (Near(FVector2D(BR.X, TL.Y))) return EDragAction::ScaleNE;
	if (Near(FVector2D(TL.X, BR.Y))) return EDragAction::ScaleSW;
	if (Near(BR)) return EDragAction::ScaleSE;

	const bool bInX = LocalPos.X >= TL.X - Tol && LocalPos.X <= BR.X + Tol;
	const bool bInY = LocalPos.Y >= TL.Y - Tol && LocalPos.Y <= BR.Y + Tol;
	if (bInX && FMath::Abs(LocalPos.Y - TL.Y) <= Tol) return EDragAction::ScaleN;
	if (bInX && FMath::Abs(LocalPos.Y - BR.Y) <= Tol) return EDragAction::ScaleS;
	if (bInY && FMath::Abs(LocalPos.X - TL.X) <= Tol) return EDragAction::ScaleW;
	if (bInY && FMath::Abs(LocalPos.X - BR.X) <= Tol) return EDragAction::ScaleE;

	if (LocalPos.X >= TL.X && LocalPos.X <= BR.X && LocalPos.Y >= TL.Y && LocalPos.Y <= BR.Y)
	{
		return EDragAction::MoveUV;
	}
	(void)Mid;
	return EDragAction::None;
}

int32 SAnvilUVCanvas::OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect,
	FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const
{
	using namespace AnvilUVCanvasLocal;

	const FVector2D ViewSize = AllottedGeometry.GetLocalSize();
	const FAnvilEditorState& State = FAnvilEditorState::Get();
	const FSlateBrush* White = FAppStyle::GetBrush("WhiteBrush");

	auto Box = [&](int32 Layer, const FVector2D& Pos, const FVector2D& Size, const FSlateBrush* Brush, const FLinearColor& Color)
	{
		FSlateDrawElement::MakeBox(OutDrawElements, Layer,
			AllottedGeometry.ToPaintGeometry(FVector2f(Size), FSlateLayoutTransform(FVector2f(Pos))),
			Brush, ESlateDrawEffect::None, Color);
	};
	auto Lines = [&](int32 Layer, const TArray<FVector2D>& Points, const FLinearColor& Color, float Thickness)
	{
		FSlateDrawElement::MakeLines(OutDrawElements, Layer, AllottedGeometry.ToPaintGeometry(), Points, ESlateDrawEffect::None, Color, true, Thickness);
	};
	auto Text = [&](int32 Layer, const FVector2D& Pos, const FString& String, const FSlateFontInfo& InFont, const FLinearColor& Color)
	{
		FSlateDrawElement::MakeText(OutDrawElements, Layer,
			AllottedGeometry.ToPaintGeometry(FVector2f(800.f, 30.f), FSlateLayoutTransform(FVector2f(Pos))),
			String, InFont, ESlateDrawEffect::None, Color);
	};

	// --- Backdrop -----------------------------------------------------------------------------------------
	Box(LayerId++, FVector2D::ZeroVector, ViewSize, White, Background);

	const FVector2f VisMin = ScreenToUV(FVector2D::ZeroVector, ViewSize);
	const FVector2f VisMax = ScreenToUV(ViewSize, ViewSize);
	const int32 TileU0 = FMath::FloorToInt(VisMin.X), TileU1 = FMath::CeilToInt(VisMax.X);
	const int32 TileV0 = FMath::FloorToInt(VisMin.Y), TileV1 = FMath::CeilToInt(VisMax.Y);

	// The texture repeats the way it does on the faces; the 0..1 tile is at full strength.
	if (UTexture2D* Tex = PreviewTexture.Get())
	{
		TextureBrush.SetResourceObject(Tex);
		TextureBrush.ImageSize = FVector2D(Tex->GetSizeX(), Tex->GetSizeY());
		const bool bTileAll = (TileU1 - TileU0) * (TileV1 - TileV0) <= MaxTexturedTiles;
		for (int32 U = TileU0; U < TileU1; ++U)
		{
			for (int32 V = TileV0; V < TileV1; ++V)
			{
				const bool bHome = U == 0 && V == 0;
				if (!bHome && !bTileAll)
				{
					continue;
				}
				const FVector2D TL = UVToScreen(FVector2f(U, V), ViewSize);
				const FVector2D BR = UVToScreen(FVector2f(U + 1, V + 1), ViewSize);
				Box(LayerId, TL, BR - TL, &TextureBrush, bHome ? FLinearColor(1.f, 1.f, 1.f, 1.f) : FLinearColor(1.f, 1.f, 1.f, 0.30f));
			}
		}
		++LayerId;
	}

	// --- Grid ---------------------------------------------------------------------------------------------
	if (State.bUVShowGrid)
	{
		// Snap grid: the steps a drag snaps to (one tile = ReferenceTextureResolution pixels).
		const float RefPx = static_cast<float>(FMath::Max(16, State.ReferenceTextureResolution));
		const float SubStep = static_cast<float>(FMath::Max(1, State.UVGridSnapPixels)) / RefPx;
		if (SubStep * PixelsPerUVUnit >= 10.0f && SubStep < 0.99f)
		{
			for (float U = FMath::FloorToFloat(VisMin.X / SubStep) * SubStep; U <= VisMax.X; U += SubStep)
			{
				Lines(LayerId, { UVToScreen(FVector2f(U, VisMin.Y), ViewSize), UVToScreen(FVector2f(U, VisMax.Y), ViewSize) }, SubLine, 1.0f);
			}
			for (float V = FMath::FloorToFloat(VisMin.Y / SubStep) * SubStep; V <= VisMax.Y; V += SubStep)
			{
				Lines(LayerId, { UVToScreen(FVector2f(VisMin.X, V), ViewSize), UVToScreen(FVector2f(VisMax.X, V), ViewSize) }, SubLine, 1.0f);
			}
		}

		// Tile borders with their numbers along the top and left edges.
		const int32 LabelEvery = PixelsPerUVUnit >= 60.f ? 1 : (PixelsPerUVUnit >= 20.f ? 4 : 16);
		for (int32 U = TileU0; U <= TileU1; ++U)
		{
			Lines(LayerId, { UVToScreen(FVector2f(U, VisMin.Y), ViewSize), UVToScreen(FVector2f(U, VisMax.Y), ViewSize) }, TileLine, 1.0f);
			if (U % LabelEvery == 0)
			{
				Text(LayerId + 1, FVector2D(UVToScreen(FVector2f(U, 0.f), ViewSize).X + 4.0, 4.0), FString::FromInt(U), Font(8), SubduedText);
			}
		}
		for (int32 V = TileV0; V <= TileV1; ++V)
		{
			Lines(LayerId, { UVToScreen(FVector2f(VisMin.X, V), ViewSize), UVToScreen(FVector2f(VisMax.X, V), ViewSize) }, TileLine, 1.0f);
			const double LabelY = UVToScreen(FVector2f(0.f, V), ViewSize).Y;
			if (V % LabelEvery == 0 && V != 0 && LabelY > 22.0)
			{
				Text(LayerId + 1, FVector2D(4.0, UVToScreen(FVector2f(0.f, V), ViewSize).Y + 2.0), FString::FromInt(V), Font(8), SubduedText);
			}
		}

		// The 0..1 tile.
		const FVector2D H0 = UVToScreen(FVector2f(0.f, 0.f), ViewSize);
		const FVector2D H1 = UVToScreen(FVector2f(1.f, 1.f), ViewSize);
		Lines(LayerId + 1, { H0, FVector2D(H1.X, H0.Y), H1, FVector2D(H0.X, H1.Y), H0 }, HomeTileLine, 1.5f);
		LayerId += 2;
	}

	if (!bHasValidUVs)
	{
		const FString Hint = TEXT("Select an Anvil brush (and faces in Face mode) to edit its UVs");
		Text(LayerId++, FVector2D(ViewSize.X * 0.5 - 230.0, ViewSize.Y * 0.5 - 10.0), Hint, Font(11), SubduedText);
		return LayerId;
	}

	// --- The faces' UVs ----------------------------------------------------------------------------------
	{
		// Filled islands.
		TArray<FSlateVertex> Verts;
		TArray<SlateIndex> Indices;
		Verts.Reserve(CachedTris.Num() * 3);
		Indices.Reserve(CachedTris.Num() * 3);
		const FSlateRenderTransform& RenderTransform = AllottedGeometry.GetAccumulatedRenderTransform();
		const FColor FillColor = Accent.CopyWithNewOpacity(0.22f).ToFColorSRGB();
		for (const FAnvilUVTriangle2D& Tri : CachedTris)
		{
			for (const FVector2f& P : { Tri.A, Tri.B, Tri.C })
			{
				Indices.Add(static_cast<SlateIndex>(Verts.Num()));
				Verts.Add(FSlateVertex::Make(RenderTransform, FVector2f(UVToScreen(P, ViewSize)), FVector2f::ZeroVector, FillColor));
			}
		}
		if (Verts.Num() > 0 && FSlateApplication::IsInitialized())
		{
			const FSlateResourceHandle Handle = FSlateApplication::Get().GetRenderer()->GetResourceHandle(*White);
			FSlateDrawElement::MakeCustomVerts(OutDrawElements, LayerId++, Handle, Verts, Indices, nullptr, 0, 0);
		}

		for (const TPair<FVector2f, FVector2f>& Edge : InnerEdges)
		{
			Lines(LayerId, { UVToScreen(Edge.Key, ViewSize), UVToScreen(Edge.Value, ViewSize) }, FLinearColor(1.f, 1.f, 1.f, 0.16f), 1.0f);
		}
		++LayerId;
		for (const TPair<FVector2f, FVector2f>& Edge : OutlineEdges)
		{
			Lines(LayerId, { UVToScreen(Edge.Key, ViewSize), UVToScreen(Edge.Value, ViewSize) }, FLinearColor(1.f, 1.f, 1.f, 0.95f), 1.6f);
		}
		++LayerId;
	}

	// --- 1:1 world size reference --------------------------------------------------------------------------
	{
		const FVector2D R0 = UVToScreen(CachedUVBounds.Min, ViewSize);
		const FVector2D R1 = UVToScreen(CachedUVBounds.Min + CachedWorldRefSize, ViewSize);
		Lines(LayerId, { R0, FVector2D(R1.X, R0.Y), R1, FVector2D(R0.X, R1.Y), R0 }, RefColor, 1.4f);
		Text(LayerId + 1, FVector2D(R0.X + 4.0, R1.Y + 3.0), TEXT("1:1 world"), Font(8, true), RefColor);
		LayerId += 2;
	}

	// --- Transform box with eight handles -----------------------------------------------------------------
	{
		const FVector2D TL = UVToScreen(CachedUVBounds.Min, ViewSize);
		const FVector2D BR = UVToScreen(CachedUVBounds.Max, ViewSize);
		const EDragAction Highlight = ActiveDrag != EDragAction::None ? ActiveDrag : HoverAction;
		const bool bMoveHot = Highlight == EDragAction::MoveUV;

		if (bMoveHot)
		{
			Box(LayerId, TL, BR - TL, White, Accent.CopyWithNewOpacity(0.10f));
		}
		Lines(LayerId + 1, { TL, FVector2D(BR.X, TL.Y), BR, FVector2D(TL.X, BR.Y), TL }, Accent, bMoveHot ? 2.4f : 1.8f);

		const FVector2D Mid = 0.5 * (TL + BR);
		const TPair<FVector2D, EDragAction> Handles[8] = {
			{ TL, EDragAction::ScaleNW }, { FVector2D(BR.X, TL.Y), EDragAction::ScaleNE },
			{ FVector2D(TL.X, BR.Y), EDragAction::ScaleSW }, { BR, EDragAction::ScaleSE },
			{ FVector2D(Mid.X, TL.Y), EDragAction::ScaleN }, { FVector2D(Mid.X, BR.Y), EDragAction::ScaleS },
			{ FVector2D(TL.X, Mid.Y), EDragAction::ScaleW }, { FVector2D(BR.X, Mid.Y), EDragAction::ScaleE } };
		for (const TPair<FVector2D, EDragAction>& Handle : Handles)
		{
			const bool bHot = Highlight == Handle.Value;
			const double Outer = bHot ? 13.0 : 10.0;
			const double Inner = Outer - 3.0;
			Box(LayerId + 2, Handle.Key - FVector2D(Outer, Outer) * 0.5, FVector2D(Outer, Outer), White, FLinearColor(0.f, 0.f, 0.f, 0.85f));
			Box(LayerId + 3, Handle.Key - FVector2D(Inner, Inner) * 0.5, FVector2D(Inner, Inner), White, bHot ? FLinearColor::White : Accent);
		}
		LayerId += 4;
	}

	// --- Readout ------------------------------------------------------------------------------------------
	{
		const float RefPx = static_cast<float>(FMath::Max(16, State.ReferenceTextureResolution));
		const FVector2f Size = CachedUVBounds.GetSize();
		const FString Line1 = FString::Printf(TEXT("U %s   V %s"), *FormatNumber(CachedUVBounds.Min.X), *FormatNumber(CachedUVBounds.Min.Y));
		const FString Line2 = FString::Printf(TEXT("%s x %s tiles    %.0f x %.0f px"), *FormatNumber(Size.X), *FormatNumber(Size.Y), Size.X * RefPx, Size.Y * RefPx);
		FString Line3;
		if (LastMouseLocal.X >= 0.0)
		{
			const FVector2f Cursor = ScreenToUV(LastMouseLocal, ViewSize);
			Line3 = FString::Printf(TEXT("cursor  %s, %s"), *FormatNumber(Cursor.X), *FormatNumber(Cursor.Y));
		}

		const FVector2D PanelPos(10.0, ViewSize.Y - 72.0);
		// The draw colour tints the brush, so the brush itself stays white.
		static const FSlateRoundedBoxBrush PanelBrush(FLinearColor::White, 6.f);
		Box(LayerId, PanelPos, FVector2D(300.0, 62.0), &PanelBrush, FLinearColor(0.f, 0.f, 0.f, 0.66f));
		Text(LayerId + 1, PanelPos + FVector2D(10.0, 6.0), Line1, Font(10, true), TextColor);
		Text(LayerId + 1, PanelPos + FVector2D(10.0, 24.0), Line2, Font(9), Accent);
		Text(LayerId + 1, PanelPos + FVector2D(10.0, 42.0), Line3, Font(8), SubduedText);

		const FString Help = TEXT("Drag box: move   Edges / corners: scale (Shift: uniform)   RMB / MMB: pan   Wheel: zoom   F: frame   Esc: cancel");
		Text(LayerId + 1, FVector2D(ViewSize.X - 640.0, ViewSize.Y - 22.0), Help, Font(8), SubduedText);
		LayerId += 2;
	}

	return LayerId;
}

FReply SAnvilUVCanvas::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	const FVector2D LocalPos = MyGeometry.AbsoluteToLocal(MouseEvent.GetScreenSpacePosition());
	const FVector2D ViewSize = MyGeometry.GetLocalSize();
	const FKey Button = MouseEvent.GetEffectingButton();

	// A drag is already running on another button. Starting a second one would overwrite its state and lose the
	// pre-drag snapshot (leaving the mesh edited with no undo record), so extra buttons are ignored until it ends.
	if (ActiveDrag != EDragAction::None)
	{
		return FReply::Handled();
	}

	if (Button == EKeys::RightMouseButton || Button == EKeys::MiddleMouseButton)
	{
		ActiveDrag = EDragAction::PanView;
		DragButton = Button;
		DragStartMouse = LocalPos;
		DragStartPanUV = ViewPanUV;
		return FReply::Handled().CaptureMouse(SharedThis(this)).SetUserFocus(SharedThis(this), EFocusCause::Mouse);
	}

	if (Button == EKeys::LeftMouseButton && bHasValidUVs)
	{
		const EDragAction HitAction = HitTestHandles(LocalPos, ViewSize);
		UAnvilEditorMode* Mode = GetAnvilMode();
		AAnvilMeshActor* Actor = Mode ? Mode->GetActiveMeshActor() : nullptr;
		if (HitAction != EDragAction::None && Actor && Actor->GetAnvilMesh())
		{
			TArray<int32> GroupIDs;
			AnvilFastTextureInternal::GatherTargetGroups(Mode, Actor, GroupIDs);
			if (GroupIDs.Num() > 0)
			{
				// Only enter the drag state once everything it needs has been captured
				ActiveDrag = HitAction;
				DragButton = Button;
				DragActor = Actor;
				DragGroupIDs = MoveTemp(GroupIDs);
				DragPreSnapshot = Actor->CaptureSnapshot();
				bDragChangedUVs = false;
				DragStartMouse = LocalPos;
				DragStartUV = ScreenToUV(LocalPos, ViewSize);
				DragStartBounds = CachedUVBounds;
				return FReply::Handled().CaptureMouse(SharedThis(this)).SetUserFocus(SharedThis(this), EFocusCause::Mouse);
			}
		}
	}

	// Take keyboard focus so F (frame) works after clicking the canvas
	return FReply::Handled().SetUserFocus(SharedThis(this), EFocusCause::Mouse);
}

FReply SAnvilUVCanvas::OnMouseMove(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	const FVector2D LocalPos = MyGeometry.AbsoluteToLocal(MouseEvent.GetScreenSpacePosition());
	const FVector2D ViewSize = MyGeometry.GetLocalSize();
	LastMouseLocal = LocalPos;

	if (ActiveDrag == EDragAction::None)
	{
		HoverAction = HitTestHandles(LocalPos, ViewSize);
		return FReply::Unhandled();
	}

	if (ActiveDrag == EDragAction::PanView)
	{
		const FVector2D DeltaPx = LocalPos - DragStartMouse;
		ViewPanUV = DragStartPanUV - DeltaPx / PixelsPerUVUnit;
		return FReply::Handled();
	}

	// The drag works on the actor + faces captured at mouse-down, so it keeps working (and can still be committed)
	// even if Anvil mode is left or the selection changes while the button is held.
	AAnvilMeshActor* Actor = DragActor.Get();
	if (!Actor || !Actor->GetAnvilMesh())
	{
		// The actor was destroyed mid-drag: nothing left to edit
		FinishDrag(false);
		return FReply::Handled().ReleaseMouseCapture();
	}

	const FVector2f DeltaUV = ScreenToUV(LocalPos, ViewSize) - DragStartUV;

	FVector2f Pivot = DragStartBounds.Min;
	FVector2f Translate = FVector2f::ZeroVector;
	FVector2f Scale(1.f, 1.f);

	const FVector2f BaseSize = DragStartBounds.GetSize();
	const float SafeW = FMath::Max(0.001f, BaseSize.X);
	const float SafeH = FMath::Max(0.001f, BaseSize.Y);

	if (ActiveDrag == EDragAction::MoveUV)
	{
		Translate.X = SnapUVDelta(DeltaUV.X);
		Translate.Y = SnapUVDelta(DeltaUV.Y);
	}
	else
	{
		// Scale about the opposite corner / edge. On screen "top" is the smaller V.
		const bool bMoveL = (ActiveDrag == EDragAction::ScaleNW || ActiveDrag == EDragAction::ScaleSW || ActiveDrag == EDragAction::ScaleW);
		const bool bMoveR = (ActiveDrag == EDragAction::ScaleNE || ActiveDrag == EDragAction::ScaleSE || ActiveDrag == EDragAction::ScaleE);
		const bool bMoveT = (ActiveDrag == EDragAction::ScaleNW || ActiveDrag == EDragAction::ScaleNE || ActiveDrag == EDragAction::ScaleN);
		const bool bMoveB = (ActiveDrag == EDragAction::ScaleSW || ActiveDrag == EDragAction::ScaleSE || ActiveDrag == EDragAction::ScaleS);

		Pivot.X = bMoveL ? DragStartBounds.Max.X : DragStartBounds.Min.X;
		Pivot.Y = bMoveT ? DragStartBounds.Max.Y : DragStartBounds.Min.Y;

		if (bMoveR) Scale.X = FMath::Max(0.01f, (SafeW + SnapUVDelta(DeltaUV.X)) / SafeW);
		if (bMoveL) Scale.X = FMath::Max(0.01f, (SafeW - SnapUVDelta(DeltaUV.X)) / SafeW);
		if (bMoveB) Scale.Y = FMath::Max(0.01f, (SafeH + SnapUVDelta(DeltaUV.Y)) / SafeH);
		if (bMoveT) Scale.Y = FMath::Max(0.01f, (SafeH - SnapUVDelta(DeltaUV.Y)) / SafeH);

		if (MouseEvent.IsShiftDown())
		{
			const float Uniform = (bMoveL || bMoveR) ? Scale.X : Scale.Y;
			Scale = FVector2f(Uniform, Uniform);
		}
	}

	// A click without an effective move (or one still below the snap step) must not touch the mesh or create an undo entry
	const bool bIsIdentity = Translate.IsNearlyZero() && Scale.Equals(FVector2f(1.f, 1.f));
	if (bIsIdentity && !bDragChangedUVs)
	{
		return FReply::Handled();
	}
	bDragChangedUVs = true;

	// Every move re-applies the transform to the PRE-DRAG UVs. Only the UV overlay changes during the drag, so restoring
	// just that overlay is exact and avoids a full mesh copy + collision rebuild per mouse move. Fall back to the full
	// snapshot if the mesh was changed by something else in the meantime.
	const UE::Geometry::FDynamicMesh3& PreMesh = DragPreSnapshot.Mesh;
	const UE::Geometry::FDynamicMesh3* CurMesh = Actor->GetAnvilMesh();
	const bool bSameTopology =
		PreMesh.HasAttributes() && CurMesh->HasAttributes() &&
		PreMesh.Attributes()->PrimaryUV() != nullptr && CurMesh->Attributes()->PrimaryUV() != nullptr &&
		PreMesh.MaxTriangleID() == CurMesh->MaxTriangleID() && PreMesh.TriangleCount() == CurMesh->TriangleCount() &&
		PreMesh.MaxVertexID() == CurMesh->MaxVertexID() && PreMesh.VertexCount() == CurMesh->VertexCount();
	if (!bSameTopology)
	{
		Actor->ApplySnapshot(DragPreSnapshot);
	}

	const TArray<int32>& GroupIDs = DragGroupIDs;
	Actor->EditAnvilMesh([&](UE::Geometry::FDynamicMesh3& Mesh)
	{
		if (bSameTopology)
		{
			Mesh.Attributes()->PrimaryUV()->Copy(*PreMesh.Attributes()->PrimaryUV());
		}
		FAnvilMeshOps::TransformGroupUVs(Mesh, GroupIDs, Pivot, Translate, Scale, 0.f, false, false);
	}, false, false);

	RefreshFromSelection(false);
	return FReply::Handled();
}

void SAnvilUVCanvas::OnMouseLeave(const FPointerEvent& MouseEvent)
{
	SLeafWidget::OnMouseLeave(MouseEvent);
	if (ActiveDrag == EDragAction::None)
	{
		HoverAction = EDragAction::None;
		LastMouseLocal = FVector2D(-1.0, -1.0);
	}
}

FCursorReply SAnvilUVCanvas::OnCursorQuery(const FGeometry& MyGeometry, const FPointerEvent& CursorEvent) const
{
	switch (ActiveDrag != EDragAction::None ? ActiveDrag : HoverAction)
	{
	case EDragAction::PanView: return FCursorReply::Cursor(EMouseCursor::GrabHandClosed);
	case EDragAction::MoveUV:  return FCursorReply::Cursor(EMouseCursor::CardinalCross);
	case EDragAction::ScaleNW:
	case EDragAction::ScaleSE: return FCursorReply::Cursor(EMouseCursor::ResizeSouthEast);
	case EDragAction::ScaleNE:
	case EDragAction::ScaleSW: return FCursorReply::Cursor(EMouseCursor::ResizeSouthWest);
	case EDragAction::ScaleN:
	case EDragAction::ScaleS:  return FCursorReply::Cursor(EMouseCursor::ResizeUpDown);
	case EDragAction::ScaleW:
	case EDragAction::ScaleE:  return FCursorReply::Cursor(EMouseCursor::ResizeLeftRight);
	default:                   return FCursorReply::Unhandled();
	}
}

FReply SAnvilUVCanvas::OnMouseButtonUp(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	if (ActiveDrag == EDragAction::None)
	{
		return FReply::Unhandled();
	}

	// Only the button that started the drag ends it
	if (MouseEvent.GetEffectingButton() != DragButton)
	{
		return FReply::Handled();
	}

	FinishDrag(true);
	return FReply::Handled().ReleaseMouseCapture();
}

void SAnvilUVCanvas::OnMouseCaptureLost(const FCaptureLostEvent& CaptureLostEvent)
{
	// Capture can be taken away without a mouse-up (alt-tab, another window grabbing it, the tab closing...).
	// Without this the canvas would stay in drag mode and keep transforming UVs on plain mouse hover.
	// (Also reached after a normal release, where FinishDrag has already run and this is a no-op.)
	FinishDrag(true);
}

void SAnvilUVCanvas::FinishDrag(bool bCommit)
{
	const EDragAction FinishedDrag = ActiveDrag;
	ActiveDrag = EDragAction::None;
	DragButton = EKeys::Invalid;

	if (FinishedDrag == EDragAction::None || FinishedDrag == EDragAction::PanView)
	{
		return;
	}

	AAnvilMeshActor* Actor = DragActor.Get();
	if (Actor && bDragChangedUVs)
	{
		if (bCommit)
		{
			// One transaction for the whole drag. This does not need the editor mode, only the actor.
			const FScopedTransaction Tx(LOCTEXT("TxUVDrag", "Anvil Edit UVs"));
			Actor->Modify();
			if (GUndo)
			{
				GUndo->StoreUndo(Actor, MakeUnique<FAnvilMeshSnapshotChange>(MoveTemp(DragPreSnapshot), Actor->CaptureSnapshot()));
			}
		}
		else
		{
			Actor->ApplySnapshot(DragPreSnapshot);
		}
	}

	DragActor.Reset();
	DragGroupIDs.Reset();
	DragPreSnapshot = FAnvilMeshSnapshot();
	bDragChangedUVs = false;

	RefreshFromSelection(false);
}

FReply SAnvilUVCanvas::OnMouseWheel(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	const FVector2D LocalPos = MyGeometry.AbsoluteToLocal(MouseEvent.GetScreenSpacePosition());
	const FVector2D ViewSize = MyGeometry.GetLocalSize();
	const FVector2f UVBefore = ScreenToUV(LocalPos, ViewSize);

	// Zoom about the cursor.
	const float ZoomFactor = (MouseEvent.GetWheelDelta() > 0.f) ? 1.18f : (1.0f / 1.18f);
	PixelsPerUVUnit = FMath::Clamp(PixelsPerUVUnit * ZoomFactor, 8.0f, 6000.0f);

	const FVector2f UVAfter = ScreenToUV(LocalPos, ViewSize);
	ViewPanUV.X += (UVBefore.X - UVAfter.X);
	ViewPanUV.Y += (UVBefore.Y - UVAfter.Y);
	return FReply::Handled();
}

FReply SAnvilUVCanvas::OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	if (InKeyEvent.GetKey() == EKeys::Escape && ActiveDrag != EDragAction::None)
	{
		// Cancel the drag and put the UVs back
		FinishDrag(false);
		return FReply::Handled().ReleaseMouseCapture();
	}
	if (InKeyEvent.GetKey() == EKeys::F || InKeyEvent.GetKey() == EKeys::Home)
	{
		FrameSelection(MyGeometry.GetLocalSize());
		return FReply::Handled();
	}
	return FReply::Unhandled();
}

// =========================================================================
// SAnvilFastTextureWindow: toolbar + canvas
// =========================================================================

void SAnvilFastTextureWindow::Construct(const FArguments& InArgs)
{
	SnapGridOptions = {
		MakeShared<int32>(8),
		MakeShared<int32>(16),
		MakeShared<int32>(32),
		MakeShared<int32>(64),
		MakeShared<int32>(128),
		MakeShared<int32>(256)
	};
	BarBrush = FSlateRoundedBoxBrush(FLinearColor(0.025f, 0.027f, 0.032f, 1.0f), 0.f);
	GroupBrush = FSlateRoundedBoxBrush(FLinearColor(0.075f, 0.08f, 0.09f, 1.0f), 6.f);

	auto Caption = [](const FText& Label) -> TSharedRef<SWidget>
	{
		return SNew(STextBlock)
			.Text(Label)
			.Font(FCoreStyle::GetDefaultFontStyle("Bold", 8))
			.ColorAndOpacity(FSlateColor(FLinearColor(0.55f, 0.58f, 0.63f)));
	};

	// A labelled rounded group of controls.
	auto Group = [this, Caption](const FText& Label, TSharedRef<SWidget> Content) -> TSharedRef<SWidget>
	{
		return SNew(SBorder)
			.BorderImage(&GroupBrush)
			.Padding(FMargin(8.f, 4.f, 8.f, 6.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(2.f, 0.f, 0.f, 3.f) [ Caption(Label) ]
				+ SVerticalBox::Slot().AutoHeight() [ Content ]
			];
	};

	auto MakeUnwrapPill = [this](const FText& Label, const FText& Tip, EAnvilUnwrapMode Mode) -> TSharedRef<SWidget>
	{
		return SNew(SCheckBox)
			.Style(FAppStyle::Get(), "ToggleButtonCheckbox")
			.Padding(FMargin(9.f, 5.f))
			.ToolTipText(Tip)
			.IsChecked_Lambda([Mode]() { return FAnvilEditorState::Get().UnwrapMode == Mode ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
			.OnCheckStateChanged_Lambda([this, Mode](ECheckBoxState) { ApplyUnwrapMode(Mode); })
			[
				SNew(STextBlock).Text(Label).Font(FCoreStyle::GetDefaultFontStyle("Bold", 10))
			];
	};

	auto MakeSpacingPill = [this](const FText& Label, EAnvilFollowQuadsSpacing Spacing) -> TSharedRef<SWidget>
	{
		return SNew(SCheckBox)
			.Style(FAppStyle::Get(), "ToggleButtonCheckbox")
			.Padding(FMargin(7.f, 5.f))
			.IsChecked_Lambda([Spacing]() { return FAnvilEditorState::Get().FollowQuadsSpacing == Spacing ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
			.OnCheckStateChanged_Lambda([this, Spacing](ECheckBoxState)
			{
				FAnvilEditorState::Get().FollowQuadsSpacing = Spacing;
				ApplyUnwrapMode(EAnvilUnwrapMode::FollowQuads);
			})
			[
				SNew(STextBlock).Text(Label).Font(FCoreStyle::GetDefaultFontStyle("Regular", 10))
			];
	};

	auto MakeToolBtn = [](const FText& Label, const FText& Tip, TFunction<void()> OnClick) -> TSharedRef<SWidget>
	{
		return SNew(SButton)
			.ButtonStyle(FAppStyle::Get(), "Button")
			.ContentPadding(FMargin(9.f, 4.f))
			.ToolTipText(Tip)
			.OnClicked_Lambda([OnClick]() { OnClick(); return FReply::Handled(); })
			[
				SNew(STextBlock).Text(Label).Font(FCoreStyle::GetDefaultFontStyle("Bold", 10))
			];
	};

	// Flip / rotate about the centre of the faces' UVs.
	auto TransformAbout = [this](const FText& TxName, float RotateDeg, bool bFlipH, bool bFlipV)
	{
		ApplyUVTransformAction(TxName, [RotateDeg, bFlipH, bFlipV](UE::Geometry::FDynamicMesh3& Mesh, const TArray<int32>& Groups)
		{
			TArray<FAnvilUVTriangle2D> T; FBox2f B; FVector2f W;
			if (FAnvilMeshOps::GatherGroupUVData(Mesh, Groups, FAnvilEditorState::Get().GetUnitsPerUVTile(), T, B, W))
			{
				FAnvilMeshOps::TransformGroupUVs(Mesh, Groups, B.GetCenter(), FVector2f::ZeroVector, FVector2f(1.f, 1.f), RotateDeg, bFlipH, bFlipV);
			}
		});
	};

	ChildSlot
	[
		SNew(SVerticalBox)

		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SBorder)
			.BorderImage(&BarBrush)
			.Padding(FMargin(8.f, 6.f))
			[
				// Groups wrap onto a second row when the window is narrow instead of being cut off.
				SNew(SWrapBox)
				.UseAllottedSize(true)
				.InnerSlotPadding(FVector2D(6.f, 6.f))

				+ SWrapBox::Slot()
				[
					Group(LOCTEXT("GrpUnwrap", "UNWRAP"),
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().Padding(1.f, 0.f)
						[ MakeUnwrapPill(LOCTEXT("UWExisting", "Existing"), LOCTEXT("UWExistingTip", "Keep the current UVs and edit them directly"), EAnvilUnwrapMode::UseExisting) ]
						+ SHorizontalBox::Slot().AutoWidth().Padding(1.f, 0.f)
						[ MakeUnwrapPill(LOCTEXT("UWPlanar", "Planar"), LOCTEXT("UWPlanarTip", "Project each face flat at the current texel density"), EAnvilUnwrapMode::Planar) ]
						+ SHorizontalBox::Slot().AutoWidth().Padding(1.f, 0.f)
						[ MakeUnwrapPill(LOCTEXT("UWSquare", "Square"), LOCTEXT("UWSquareTip", "Straighten a face or a curved strip of faces into a clean rectangle"), EAnvilUnwrapMode::Square) ]
						+ SHorizontalBox::Slot().AutoWidth().Padding(1.f, 0.f)
						[ MakeUnwrapPill(LOCTEXT("UWFollow", "Follow Quads"), LOCTEXT("UWFollowTip", "Lay connected quads out edge to edge, following the first selected face"), EAnvilUnwrapMode::FollowQuads) ]
						+ SHorizontalBox::Slot().AutoWidth().Padding(1.f, 0.f)
						[ MakeUnwrapPill(LOCTEXT("UWConform", "Conforming"), LOCTEXT("UWConformTip", "Angle-preserving unwrap for organic shapes"), EAnvilUnwrapMode::Conforming) ]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8.f, 0.f, 0.f, 0.f)
						[
							SNew(SHorizontalBox)
							.Visibility_Lambda([]() { return FAnvilEditorState::Get().UnwrapMode == EAnvilUnwrapMode::FollowQuads ? EVisibility::Visible : EVisibility::Collapsed; })
							+ SHorizontalBox::Slot().AutoWidth().Padding(1.f, 0.f) [ MakeSpacingPill(LOCTEXT("SpLen", "Length"), EAnvilFollowQuadsSpacing::Length) ]
							+ SHorizontalBox::Slot().AutoWidth().Padding(1.f, 0.f) [ MakeSpacingPill(LOCTEXT("SpEven", "Even"), EAnvilFollowQuadsSpacing::Even) ]
							+ SHorizontalBox::Slot().AutoWidth().Padding(1.f, 0.f) [ MakeSpacingPill(LOCTEXT("SpAvg", "Avg"), EAnvilFollowQuadsSpacing::LengthAvg) ]
						])
				]

				+ SWrapBox::Slot()
				[
					Group(LOCTEXT("GrpTransform", "TRANSFORM"),
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().Padding(1.f, 0.f)
						[ MakeToolBtn(LOCTEXT("BtnRotCCW", "Rotate -90"), LOCTEXT("BtnRotCCWTip", "Rotate the UVs 90 degrees counter-clockwise"), [TransformAbout]() { TransformAbout(LOCTEXT("TxRotCCW", "Anvil Rotate UV -90"), -90.f, false, false); }) ]
						+ SHorizontalBox::Slot().AutoWidth().Padding(1.f, 0.f)
						[ MakeToolBtn(LOCTEXT("BtnRotCW", "Rotate +90"), LOCTEXT("BtnRotCWTip", "Rotate the UVs 90 degrees clockwise"), [TransformAbout]() { TransformAbout(LOCTEXT("TxRotCW", "Anvil Rotate UV +90"), 90.f, false, false); }) ]
						+ SHorizontalBox::Slot().AutoWidth().Padding(1.f, 0.f)
						[ MakeToolBtn(LOCTEXT("BtnFlipH", "Flip H"), LOCTEXT("BtnFlipHTip", "Mirror the UVs left-right"), [TransformAbout]() { TransformAbout(LOCTEXT("TxFlipH", "Anvil Flip UV H"), 0.f, true, false); }) ]
						+ SHorizontalBox::Slot().AutoWidth().Padding(1.f, 0.f)
						[ MakeToolBtn(LOCTEXT("BtnFlipV", "Flip V"), LOCTEXT("BtnFlipVTip", "Mirror the UVs top-bottom"), [TransformAbout]() { TransformAbout(LOCTEXT("TxFlipV", "Anvil Flip UV V"), 0.f, false, true); }) ])
				]

				+ SWrapBox::Slot()
				[
					Group(LOCTEXT("GrpScale", "SCALE"),
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().Padding(1.f, 0.f)
						[
							MakeToolBtn(LOCTEXT("BtnWorldScale", "1:1 World"), LOCTEXT("BtnWorldScaleTip", "Scale the UVs to the texel density (the blue box)"), [this]()
							{
								ApplyUVTransformAction(LOCTEXT("TxWorldScale", "Anvil Normalize Texel Density"), [](UE::Geometry::FDynamicMesh3& Mesh, const TArray<int32>& Groups)
								{
									FAnvilMeshOps::NormalizeGroupUVsToWorldScale(Mesh, Groups, FAnvilEditorState::Get().GetUnitsPerUVTile());
								});
							})
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(1.f, 0.f)
						[
							MakeToolBtn(LOCTEXT("BtnFit", "Fit Tile"), LOCTEXT("BtnFitTip", "Stretch the UVs over exactly one tile (0..1)"), [this]()
							{
								ApplyUVTransformAction(LOCTEXT("TxFitUV", "Anvil Fit UVs 0..1"), [](UE::Geometry::FDynamicMesh3& Mesh, const TArray<int32>& Groups)
								{
									FAnvilMeshOps::FitGroupUVsToUnitSquare(Mesh, Groups);
								});
							})
						])
				]

				+ SWrapBox::Slot()
				[
					Group(LOCTEXT("GrpSnap", "SNAP"),
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().Padding(1.f, 0.f)
						[
							SNew(SCheckBox)
							.Style(FAppStyle::Get(), "ToggleButtonCheckbox")
							.Padding(FMargin(9.f, 5.f))
							.ToolTipText(LOCTEXT("BtnUVSnapTip", "Moves and scales go in steps of this many pixels of the texture"))
							.IsChecked_Lambda([]() { return FAnvilEditorState::Get().bUVSnapToGrid ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
							.OnCheckStateChanged_Lambda([](ECheckBoxState) { FAnvilEditorState::Get().bUVSnapToGrid = !FAnvilEditorState::Get().bUVSnapToGrid; })
							[ SNew(STextBlock).Text(LOCTEXT("BtnUVSnap", "Snap")).Font(FCoreStyle::GetDefaultFontStyle("Bold", 10)) ]
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(4.f, 0.f)
						[
							SNew(SComboBox<TSharedPtr<int32>>)
							.OptionsSource(&SnapGridOptions)
							.OnGenerateWidget_Lambda([](TSharedPtr<int32> Val)
							{
								return SNew(STextBlock).Text(FText::Format(LOCTEXT("SnapPx", "{0} px"), FText::AsNumber(*Val))).Font(FCoreStyle::GetDefaultFontStyle("Regular", 10));
							})
							.OnSelectionChanged_Lambda([](TSharedPtr<int32> Val, ESelectInfo::Type)
							{
								if (Val.IsValid())
								{
									FAnvilEditorState::Get().UVGridSnapPixels = *Val;
								}
							})
							[
								SNew(STextBlock)
								.Text_Lambda([]() { return FText::Format(LOCTEXT("SnapPx", "{0} px"), FText::AsNumber(FAnvilEditorState::Get().UVGridSnapPixels)); })
								.Font(FCoreStyle::GetDefaultFontStyle("Regular", 10))
							]
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(4.f, 0.f, 1.f, 0.f)
						[
							SNew(SCheckBox)
							.Style(FAppStyle::Get(), "ToggleButtonCheckbox")
							.Padding(FMargin(9.f, 5.f))
							.ToolTipText(LOCTEXT("BtnGridTip", "Show the tile and snap grid"))
							.IsChecked_Lambda([]() { return FAnvilEditorState::Get().bUVShowGrid ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
							.OnCheckStateChanged_Lambda([](ECheckBoxState) { FAnvilEditorState::Get().bUVShowGrid = !FAnvilEditorState::Get().bUVShowGrid; })
							[ SNew(STextBlock).Text(LOCTEXT("BtnGrid", "Grid")).Font(FCoreStyle::GetDefaultFontStyle("Bold", 10)) ]
						])
				]

				+ SWrapBox::Slot().VAlign(VAlign_Bottom)
				[
					MakeToolBtn(LOCTEXT("BtnFrame", "Frame  F"), LOCTEXT("BtnFrameTip", "Fit the edited UVs into the view"), [this]()
					{
						if (UVCanvas.IsValid())
						{
							UVCanvas->RequestFrame();
						}
					})
				]
			]
		]

		+ SVerticalBox::Slot().FillHeight(1.0f)
		[
			SAssignNew(UVCanvas, SAnvilUVCanvas)
		]
	];
}

UAnvilEditorMode* SAnvilFastTextureWindow::GetAnvilMode() const
{
	// The tab can outlive Anvil mode and even the level editor (shutdown): never touch the global mode tools then
	if (!GLevelEditorModeToolsIsValid() || IsEngineExitRequested())
	{
		return nullptr;
	}
	return Cast<UAnvilEditorMode>(GLevelEditorModeTools().GetActiveScriptableMode(UAnvilEditorMode::EM_AnvilEditorModeId));
}

void SAnvilFastTextureWindow::RefreshSelection(bool bAutoFrame)
{
	if (UVCanvas.IsValid())
	{
		UVCanvas->RefreshFromSelection(bAutoFrame);
	}
}

void SAnvilFastTextureWindow::ApplyUnwrapMode(EAnvilUnwrapMode Mode)
{
	FAnvilEditorState::Get().UnwrapMode = Mode;
	UAnvilEditorMode* EdMode = GetAnvilMode();
	if (!EdMode) return;

	switch (Mode)
	{
	case EAnvilUnwrapMode::UseExisting:
		break;
	case EAnvilUnwrapMode::Conforming:
		EdMode->ActionUnwrapConforming();
		break;
	case EAnvilUnwrapMode::Square:
		EdMode->ActionUnwrapSquare();
		break;
	case EAnvilUnwrapMode::FollowQuads:
		EdMode->ActionUnwrapFollowQuads();
		break;
	case EAnvilUnwrapMode::Planar:
		EdMode->ActionApplyPlanarUV();
		break;
	}

	RefreshSelection(true);
}

void SAnvilFastTextureWindow::ApplyUVTransformAction(const FText& TxName, TFunctionRef<void(UE::Geometry::FDynamicMesh3&, const TArray<int32>&)> Op)
{
	UAnvilEditorMode* EdMode = GetAnvilMode();
	AAnvilMeshActor* Actor = EdMode ? EdMode->GetActiveMeshActor() : nullptr;
	if (!EdMode || !Actor || !Actor->GetAnvilMesh()) return;

	TArray<int32> GroupIDs = EdMode->GetSelectedGroups().Array();
	if (GroupIDs.Num() == 0)
	{
		for (const UE::Geometry::FGroupTopology::FGroup& G : Actor->GetGroupTopology().Groups) GroupIDs.Add(G.GroupID);
	}
	if (GroupIDs.Num() == 0) return;

	EdMode->ExecuteWithUndo(TxName, Actor, [&]()
	{
		Actor->EditAnvilMesh([&](UE::Geometry::FDynamicMesh3& Mesh)
		{
			Op(Mesh, GroupIDs);
		}, false, false);
		return true;
	});

	RefreshSelection(false);
}

#undef LOCTEXT_NAMESPACE
