#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "Styling/SlateBrush.h"
#include "Styling/SlateTypes.h"
#include "UObject/WeakObjectPtr.h"
#include "AnvilSettings.h"

class UAnvilEditorMode;
class FUICommandInfo;
class FAssetThumbnail;
class SToolTip;
class SVerticalBox;
class SHorizontalBox;
class SWrapBox;
class UMaterialInterface;

/**
 * The whole Anvil UI, laid over the level viewport while the mode is active (the mode panel only holds a hint).
 *
 *   Header (top centre):   big icon buttons, Blender style - select modes, selection helpers, texture lock and
 *                          gizmo space, grid size and snapping, view toggles, texel density.
 *   Category rail (left):  Smart / Create / Tools / Mesh / Texture. Clicking the open category again collapses
 *                          the panel next to it.
 *   Panel:                 the open category. Smart lists, with labels, what can run on the current selection
 *                          (most used first); the other categories are icon grids plus their settings.
 *   Quick strip (bottom):  icon-only row of the commands that can run right now.
 *
 * Every button runs an FAnvilEditorCommands entry through the mode's command list, so state and shortcuts always
 * match the hotkeys and the right-click menu. Hovering shows a custom tooltip: icon, name, shortcut badge, what
 * the command does and whether it can run on the current selection.
 */
class SAnvilViewportToolbar : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAnvilViewportToolbar) {}
	SLATE_END_ARGS()

	enum ECategory : int32
	{
		CatSmart = 0,
		CatCreate,
		CatTools,
		CatMesh,
		CatTexture,
		CatNum
	};

	void Construct(const FArguments& InArgs, TWeakObjectPtr<UAnvilEditorMode> InMode);
	virtual ~SAnvilViewportToolbar() override;

	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;

private:
	struct FEntry
	{
		TSharedPtr<FUICommandInfo> Command;
		FText Label;   // empty = the command's own label
		FText Chord;   // empty = the command's live shortcut
	};

	/** Every command worth offering in SelectMode, in default order. */
	static TArray<FEntry> GetCandidates(EAnvilSelectMode SelectMode);

	// --- Layout ---
	TSharedRef<SWidget> BuildHeader();
	TSharedRef<SWidget> BuildRail();
	TSharedRef<SWidget> BuildPanel();
	TSharedRef<SWidget> BuildSmartPage();
	TSharedRef<SWidget> BuildCreatePage();
	TSharedRef<SWidget> BuildToolsPage();
	TSharedRef<SWidget> BuildMeshPage();
	TSharedRef<SWidget> BuildTexturePage();
	TSharedRef<SWidget> BuildQuickStrip();

	// --- Building blocks ---
	/** Tooltip for a command: icon, name, shortcut badge, description, "unavailable now" line. */
	TSharedRef<SToolTip> MakeCommandTooltip(const TSharedPtr<FUICommandInfo>& Command, const FText& LabelOverride = FText::GetEmpty());
	/** Same look for things that are not commands. */
	TSharedRef<SToolTip> MakeTextTooltip(const FSlateBrush* Icon, const FText& Title, const FText& Body);
	TSharedRef<SWidget> MakeTooltipBody(const FSlateBrush* Icon, const TAttribute<FText>& Title, const TAttribute<FText>& Chord,
		const FText& Body, const TAttribute<EVisibility>& UnavailableVisibility);
	/** Square icon button; toggles show their checked state. bShowChord prints the shortcut in the corner. */
	TSharedRef<SWidget> MakeIconButton(const TSharedPtr<FUICommandInfo>& Command, float IconSize, float BoxSize, bool bShowChord);
	TSharedRef<SWidget> MakeIconGrid(std::initializer_list<TSharedPtr<FUICommandInfo>> Commands);
	/** Row of the Smart page: icon, label, shortcut badge. */
	TSharedRef<SWidget> MakeWideButton(const TSharedPtr<FUICommandInfo>& Command, const FText& LabelOverride, const FText& ChordOverride);
	TSharedRef<SWidget> MakeSectionTitle(const FText& Title);
	TSharedRef<SWidget> MakeNote(const FText& Text);
	TSharedRef<SWidget> MakeIntRow(const FText& Label, int32 MinValue, int32 MaxValue, int32 FAnvilEditorState::* Member);
	TSharedRef<SWidget> MakeFloatRow(const FText& Label, float MinValue, float MaxValue, float Step, float FAnvilEditorState::* Member);
	TSharedRef<SWidget> MakeHeaderSeparator();
	TSharedRef<SWidget> MakePrimitivePicker();

	// --- Commands ---
	bool CanExecute(const TSharedPtr<FUICommandInfo>& Command) const;
	void Execute(const TSharedPtr<FUICommandInfo>& Command) const;
	bool IsChecked(const TSharedPtr<FUICommandInfo>& Command) const;

	// --- Materials ---
	/** Make Material active and, when faces are selected, paint them right away. */
	void ChooseMaterial(UMaterialInterface* Material);
	void RebuildRecentMaterials();

	void RebuildContextLists(const TArray<FEntry>& Entries);

	TWeakObjectPtr<UAnvilEditorMode> Mode;
	TSharedPtr<SVerticalBox> SmartBox;
	TSharedPtr<SHorizontalBox> QuickBox;
	TSharedPtr<SWrapBox> RecentMaterialsBox;
	TArray<TSharedPtr<FAssetThumbnail>> RecentThumbnails;
	TArray<TSharedPtr<int32>> TexelDensityOptions;

	/** Commands that could run when the context lists were last built; they are rebuilt only when this changes. */
	TArray<FName> AvailableCommands;
	bool bBuiltOnce = false;

	FSlateBrush PanelBrush;
	FSlateBrush HotBrush;
	FSlateBrush BadgeBrush;
	FSlateBrush TooltipBrush;
	FSlateBrush LineBrush;
	FButtonStyle IconButtonStyle;
};
