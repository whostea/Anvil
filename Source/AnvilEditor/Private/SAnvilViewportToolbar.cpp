#include "SAnvilViewportToolbar.h"
#include "AnvilEditorCommands.h"
#include "AnvilEditorMode.h"
#include "AnvilStyle.h"
#include "AnvilTool.h"

#include "AssetThumbnail.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Brushes/SlateColorBrush.h"
#include "Framework/Commands/UICommandList.h"
#include "Materials/MaterialInterface.h"
#include "PropertyCustomizationHelpers.h"
#include "Styling/AppStyle.h"
#include "Styling/CoreStyle.h"
#include "ThumbnailRendering/ThumbnailManager.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/SToolTip.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Input/SSpinBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "AnvilViewportToolbar"

namespace AnvilViewportToolbarLocal
{
	const FLinearColor AccentColor(1.0f, 0.62f, 0.18f);
	const FLinearColor TextColor(0.93f, 0.93f, 0.93f);
	const FLinearColor SubduedColor(1.f, 1.f, 1.f, 0.52f);
	const int32 MaxSmartButtons = 9;
	const int32 MaxQuickButtons = 12;
	const float PanelWidth = 304.f;
	const float PanelMaxHeight = 620.f;
	const float HeaderIcon = 24.f;
	const float HeaderBox = 38.f;
	const float GridIcon = 24.f;
	const float GridBox = 46.f;
	/** Room for the engine's own viewport toolbar above the header. */
	const float TopInset = 40.f;

	FSlateFontInfo Font(const char* Weight, int32 Size)
	{
		return FCoreStyle::GetDefaultFontStyle(Weight, Size);
	}

	bool IsToggleCommand(const TSharedPtr<FUICommandInfo>& Command)
	{
		const EUserInterfaceActionType Type = Command->GetUserInterfaceType();
		return Type == EUserInterfaceActionType::ToggleButton || Type == EUserInterfaceActionType::RadioButton || Type == EUserInterfaceActionType::Check;
	}

	struct FCategoryInfo
	{
		FName Icon;
		FText Name;
		FText Tip;
	};

	const FCategoryInfo& GetCategory(int32 Index)
	{
		static const FCategoryInfo Categories[] = {
			{ "Anvil.TabSmart",   LOCTEXT("CatSmart", "Smart"),     LOCTEXT("CatSmartTip", "What can be done with the current selection right now, with labels and shortcuts. The commands you use most move to the top.") },
			{ "Anvil.TabCreate",  LOCTEXT("CatCreate", "Create"),   LOCTEXT("CatCreateTip", "Shapes for the Block Tool, their settings, and turning a Static Mesh actor into a brush.") },
			{ "Anvil.TabTools",   LOCTEXT("CatTools", "Tools"),     LOCTEXT("CatToolsTip", "Interactive tools: Extrude, Inset, Bevel, Loop Cut, Knife, Clip - and their settings.") },
			{ "Anvil.TabMesh",    LOCTEXT("CatMesh", "Mesh"),       LOCTEXT("CatMeshTip", "Operations on faces, edges and vertices, and on whole brushes (merge, separate, mirror, merge vertices).") },
			{ "Anvil.TabTexture", LOCTEXT("CatTexture", "Texture"), LOCTEXT("CatTextureTip", "Materials (active, recent palette, paint and pick), UV projections, the Fast Texture editor and texture lock.") },
		};
		return Categories[FMath::Clamp(Index, 0, int32(UE_ARRAY_COUNT(Categories)) - 1)];
	}
}

// =========================================================================
// Construction
// =========================================================================

void SAnvilViewportToolbar::Construct(const FArguments& InArgs, TWeakObjectPtr<UAnvilEditorMode> InMode)
{
	using namespace AnvilViewportToolbarLocal;

	Mode = InMode;

	// Rounded brushes are white and tinted where they are used: SBorder multiplies the brush colour by its tint.
	PanelBrush = FSlateRoundedBoxBrush(FLinearColor(0.012f, 0.013f, 0.016f, 0.84f), 9.f);
	HotBrush = FSlateRoundedBoxBrush(FLinearColor::White, 6.f);
	BadgeBrush = FSlateRoundedBoxBrush(FLinearColor(1.0f, 0.62f, 0.18f, 0.18f), 4.f);
	TooltipBrush = FSlateRoundedBoxBrush(FLinearColor(0.035f, 0.037f, 0.043f, 0.97f), 7.f, FLinearColor(1.f, 1.f, 1.f, 0.10f), 1.f);
	LineBrush = FSlateColorBrush(FLinearColor(1.f, 1.f, 1.f, 0.12f));

	IconButtonStyle = FButtonStyle()
		.SetNormal(FSlateNoResource())
		.SetHovered(FSlateRoundedBoxBrush(FLinearColor(1.f, 1.f, 1.f, 0.10f), 6.f))
		.SetPressed(FSlateRoundedBoxBrush(FLinearColor(1.f, 1.f, 1.f, 0.20f), 6.f))
		.SetDisabled(FSlateNoResource())
		.SetNormalPadding(FMargin(0.f))
		.SetPressedPadding(FMargin(0.f));

	for (int32 Pixels : { 64, 128, 256, 512, 1024, 2048 })
	{
		TexelDensityOptions.Add(MakeShared<int32>(Pixels));
	}
	FAnvilEditorState::Get().OnMaterialsChanged.AddSP(this, &SAnvilViewportToolbar::RebuildRecentMaterials);

	// Only the bars and panels take the mouse; the rest of the viewport stays clickable through the overlay.
	SetVisibility(EVisibility::SelfHitTestInvisible);
	SetCanTick(true);

	ChildSlot
	[
		SNew(SOverlay)
		.Visibility(EVisibility::SelfHitTestInvisible)

		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Top).Padding(FMargin(0.f, TopInset, 0.f, 0.f))
		[
			BuildHeader()
		]

		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(FMargin(10.f, TopInset + HeaderBox + 26.f, 0.f, 0.f))
		[
			SNew(SHorizontalBox)
			.Visibility(EVisibility::SelfHitTestInvisible)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top)
			[
				BuildRail()
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top).Padding(6.f, 0.f, 0.f, 0.f)
			[
				BuildPanel()
			]
		]

		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Bottom).Padding(FMargin(0.f, 0.f, 0.f, 44.f))
		[
			BuildQuickStrip()
		]
	];
}

SAnvilViewportToolbar::~SAnvilViewportToolbar()
{
	FAnvilEditorState::Get().OnMaterialsChanged.RemoveAll(this);
}

// =========================================================================
// Commands
// =========================================================================

bool SAnvilViewportToolbar::CanExecute(const TSharedPtr<FUICommandInfo>& Command) const
{
	const UAnvilEditorMode* M = Mode.Get();
	const TSharedPtr<FUICommandList> List = M ? M->GetCommandList() : nullptr;
	return Command.IsValid() && List.IsValid() && List->CanExecuteAction(Command.ToSharedRef());
}

void SAnvilViewportToolbar::Execute(const TSharedPtr<FUICommandInfo>& Command) const
{
	const UAnvilEditorMode* M = Mode.Get();
	if (const TSharedPtr<FUICommandList> List = M ? M->GetCommandList() : nullptr)
	{
		List->ExecuteAction(Command.ToSharedRef());
	}
}

bool SAnvilViewportToolbar::IsChecked(const TSharedPtr<FUICommandInfo>& Command) const
{
	const UAnvilEditorMode* M = Mode.Get();
	const TSharedPtr<FUICommandList> List = M ? M->GetCommandList() : nullptr;
	return List.IsValid() && List->GetCheckState(Command.ToSharedRef()) == ECheckBoxState::Checked;
}

// =========================================================================
// Tooltips
// =========================================================================

TSharedRef<SWidget> SAnvilViewportToolbar::MakeTooltipBody(const FSlateBrush* Icon, const TAttribute<FText>& Title, const TAttribute<FText>& Chord,
	const FText& Body, const TAttribute<EVisibility>& UnavailableVisibility)
{
	using namespace AnvilViewportToolbarLocal;

	return SNew(SBox)
		.MinDesiredWidth(220.f)
		.MaxDesiredWidth(360.f)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 10.f, 0.f)
				[
					SNew(SBox).WidthOverride(30.f).HeightOverride(30.f)
					.Visibility(Icon ? EVisibility::Visible : EVisibility::Collapsed)
					[
						SNew(SImage).Image(Icon).ColorAndOpacity(FSlateColor(FLinearColor::White))
					]
				]
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(Title)
					.Font(Font("Bold", 13))
					.ColorAndOpacity(FSlateColor(TextColor))
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(12.f, 0.f, 0.f, 0.f)
				[
					SNew(SBorder)
					.BorderImage(&BadgeBrush)
					.Padding(FMargin(7.f, 2.f))
					.Visibility_Lambda([Chord]() { return Chord.Get().IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
					[
						SNew(STextBlock)
						.Text(Chord)
						.Font(Font("Bold", 11))
						.ColorAndOpacity(FSlateColor(AccentColor))
					]
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)
			[
				SNew(STextBlock)
				.Text(Body)
				.AutoWrapText(true)
				.Font(Font("Regular", 10))
				.LineHeightPercentage(1.1f)
				.ColorAndOpacity(FSlateColor(FLinearColor(1.f, 1.f, 1.f, 0.78f)))
				.Visibility(Body.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible)
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)
			[
				SNew(STextBlock)
				.Text(LOCTEXT("Unavailable", "Not available for the current selection"))
				.Font(Font("Italic", 10))
				.ColorAndOpacity(FSlateColor(FLinearColor(1.f, 0.42f, 0.36f)))
				.Visibility(UnavailableVisibility)
			]
		];
}

TSharedRef<SToolTip> SAnvilViewportToolbar::MakeCommandTooltip(const TSharedPtr<FUICommandInfo>& Command, const FText& LabelOverride)
{
	const FText Title = LabelOverride.IsEmpty() ? Command->GetLabel() : LabelOverride;
	return SNew(SToolTip)
		.BorderImage(&TooltipBrush)
		.TextMargin(FMargin(12.f, 10.f))
		[
			MakeTooltipBody(Command->GetIcon().GetIcon(), Title,
				TAttribute<FText>::CreateLambda([Command]() { return Command->GetInputText(); }),
				Command->GetDescription(),
				TAttribute<EVisibility>::CreateLambda([this, Command]() { return CanExecute(Command) ? EVisibility::Collapsed : EVisibility::Visible; }))
		];
}

TSharedRef<SToolTip> SAnvilViewportToolbar::MakeTextTooltip(const FSlateBrush* Icon, const FText& Title, const FText& Body)
{
	return SNew(SToolTip)
		.BorderImage(&TooltipBrush)
		.TextMargin(FMargin(12.f, 10.f))
		[
			MakeTooltipBody(Icon, Title, FText::GetEmpty(), Body, EVisibility::Collapsed)
		];
}

// =========================================================================
// Building blocks
// =========================================================================

TSharedRef<SWidget> SAnvilViewportToolbar::MakeIconButton(const TSharedPtr<FUICommandInfo>& Command, float IconSize, float BoxSize, bool bShowChord)
{
	using namespace AnvilViewportToolbarLocal;

	const bool bToggle = IsToggleCommand(Command);
	return SNew(SBox)
		.WidthOverride(BoxSize)
		.HeightOverride(BoxSize)
		[
			SNew(SBorder)
			.BorderImage(&HotBrush)
			.Padding(FMargin(0.f))
			// Checked toggles sit on an orange plate.
			.BorderBackgroundColor_Lambda([this, Command, bToggle]()
			{
				return (bToggle && IsChecked(Command)) ? FSlateColor(FLinearColor(1.0f, 0.62f, 0.18f, 0.34f)) : FSlateColor(FLinearColor::Transparent);
			})
			[
				SNew(SButton)
				.ButtonStyle(&IconButtonStyle)
				.ContentPadding(FMargin(0.f))
				.IsFocusable(false)
				.HAlign(HAlign_Fill)
				.VAlign(VAlign_Fill)
				.ToolTip(MakeCommandTooltip(Command))
				.OnClicked_Lambda([this, Command]()
				{
					if (CanExecute(Command))
					{
						Execute(Command);
					}
					return FReply::Handled();
				})
				[
					SNew(SOverlay)
					// With a shortcut label the icon moves up to leave room for it underneath.
					+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 0.f, bShowChord ? 9.f : 0.f))
					[
						SNew(SBox).WidthOverride(IconSize).HeightOverride(IconSize)
						[
							SNew(SImage)
							.Image(Command->GetIcon().GetIcon())
							// Unavailable commands stay hoverable (the tooltip says why) but are dimmed.
							.ColorAndOpacity_Lambda([this, Command]()
							{
								return FSlateColor(CanExecute(Command) ? FLinearColor::White : FLinearColor(1.f, 1.f, 1.f, 0.26f));
							})
						]
					]
					+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Bottom).Padding(FMargin(0.f, 0.f, 0.f, 2.f))
					[
						SNew(STextBlock)
						.Visibility(bShowChord ? EVisibility::HitTestInvisible : EVisibility::Collapsed)
						.Clipping(EWidgetClipping::ClipToBounds)
						.Text_Lambda([Command]()
						{
							// Long key names are shortened so they fit under the icon.
							FString Chord = Command->GetInputText().ToString();
							Chord.ReplaceInline(TEXT("Backspace"), TEXT("Bksp"));
							Chord.ReplaceInline(TEXT("Delete"), TEXT("Del"));
							return FText::FromString(Chord);
						})
						.Font(Font("Bold", 7))
						.ColorAndOpacity(FSlateColor(FLinearColor(1.0f, 0.62f, 0.18f, 0.8f)))
					]
				]
			]
		];
}

TSharedRef<SWidget> SAnvilViewportToolbar::MakeIconGrid(std::initializer_list<TSharedPtr<FUICommandInfo>> Commands)
{
	using namespace AnvilViewportToolbarLocal;

	TSharedRef<SWrapBox> Box = SNew(SWrapBox)
		.PreferredSize(PanelWidth - 10.f)
		.InnerSlotPadding(FVector2D(2.f, 2.f));
	for (const TSharedPtr<FUICommandInfo>& Command : Commands)
	{
		Box->AddSlot()[MakeIconButton(Command, GridIcon, GridBox, true)];
	}
	return Box;
}

TSharedRef<SWidget> SAnvilViewportToolbar::MakeWideButton(const TSharedPtr<FUICommandInfo>& Command, const FText& LabelOverride, const FText& ChordOverride)
{
	using namespace AnvilViewportToolbarLocal;

	const FText Label = LabelOverride.IsEmpty() ? Command->GetLabel() : LabelOverride;
	return SNew(SButton)
		.ButtonStyle(&IconButtonStyle)
		.ContentPadding(FMargin(8.f, 5.f))
		.IsFocusable(false)
		.HAlign(HAlign_Fill)
		.VAlign(VAlign_Center)
		.ToolTip(MakeCommandTooltip(Command, LabelOverride))
		.OnClicked_Lambda([this, Command]()
		{
			if (CanExecute(Command))
			{
				Execute(Command);
			}
			return FReply::Handled();
		})
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 12.f, 0.f)
			[
				SNew(SBox).WidthOverride(32.f).HeightOverride(32.f)
				[
					SNew(SImage).Image(Command->GetIcon().GetIcon()).ColorAndOpacity(FSlateColor(FLinearColor::White))
				]
			]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Text(Label)
				.Font(Font("Bold", 13))
				.ColorAndOpacity(FSlateColor(TextColor))
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(6.f, 0.f, 0.f, 0.f)
			[
				SNew(SBorder)
				.BorderImage(&BadgeBrush)
				.Padding(FMargin(7.f, 2.f))
				.Visibility_Lambda([Command, ChordOverride]()
				{
					return (ChordOverride.IsEmpty() && Command->GetInputText().IsEmpty()) ? EVisibility::Collapsed : EVisibility::Visible;
				})
				[
					SNew(STextBlock)
					.Text_Lambda([Command, ChordOverride]() { return ChordOverride.IsEmpty() ? Command->GetInputText() : ChordOverride; })
					.Font(Font("Bold", 11))
					.ColorAndOpacity(FSlateColor(AccentColor))
				]
			]
		];
}

TSharedRef<SWidget> SAnvilViewportToolbar::MakeSectionTitle(const FText& Title)
{
	return SNew(SBox)
		.Padding(FMargin(4.f, 10.f, 4.f, 4.f))
		[
			SNew(STextBlock)
			.Text(Title.ToUpper())
			.Font(AnvilViewportToolbarLocal::Font("Bold", 9))
			.ColorAndOpacity(FSlateColor(FLinearColor(1.f, 1.f, 1.f, 0.45f)))
		];
}

TSharedRef<SWidget> SAnvilViewportToolbar::MakeNote(const FText& Text)
{
	return SNew(SBox)
		.Padding(FMargin(4.f, 6.f, 4.f, 2.f))
		[
			SNew(STextBlock)
			.Text(Text)
			.AutoWrapText(true)
			.Font(AnvilViewportToolbarLocal::Font("Regular", 9))
			.ColorAndOpacity(FSlateColor(AnvilViewportToolbarLocal::SubduedColor))
		];
}

TSharedRef<SWidget> SAnvilViewportToolbar::MakeIntRow(const FText& Label, int32 MinValue, int32 MaxValue, int32 FAnvilEditorState::* Member)
{
	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(4.f, 2.f)
		[
			SNew(STextBlock).Text(Label).Font(AnvilViewportToolbarLocal::Font("Regular", 10)).ColorAndOpacity(FSlateColor(FLinearColor(1.f, 1.f, 1.f, 0.82f)))
		]
		+ SHorizontalBox::Slot().AutoWidth().Padding(4.f, 2.f)
		[
			SNew(SBox).WidthOverride(96.f)
			[
				SNew(SSpinBox<int32>)
				.MinValue(MinValue).MaxValue(MaxValue)
				.Value_Lambda([Member]() { return FAnvilEditorState::Get().*Member; })
				.OnValueChanged_Lambda([Member](int32 V) { FAnvilEditorState::Get().*Member = V; })
			]
		];
}

TSharedRef<SWidget> SAnvilViewportToolbar::MakeFloatRow(const FText& Label, float MinValue, float MaxValue, float Step, float FAnvilEditorState::* Member)
{
	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(4.f, 2.f)
		[
			SNew(STextBlock).Text(Label).Font(AnvilViewportToolbarLocal::Font("Regular", 10)).ColorAndOpacity(FSlateColor(FLinearColor(1.f, 1.f, 1.f, 0.82f)))
		]
		+ SHorizontalBox::Slot().AutoWidth().Padding(4.f, 2.f)
		[
			SNew(SBox).WidthOverride(96.f)
			[
				SNew(SSpinBox<float>)
				.MinValue(MinValue).MaxValue(MaxValue).Delta(Step)
				.Value_Lambda([Member]() { return FAnvilEditorState::Get().*Member; })
				.OnValueChanged_Lambda([Member](float V) { FAnvilEditorState::Get().*Member = V; })
			]
		];
}

TSharedRef<SWidget> SAnvilViewportToolbar::MakeHeaderSeparator()
{
	return SNew(SBox)
		.WidthOverride(1.f)
		.HeightOverride(AnvilViewportToolbarLocal::HeaderBox - 10.f)
		.Padding(FMargin(0.f))
		[
			SNew(SImage).Image(&LineBrush)
		];
}

// =========================================================================
// Header
// =========================================================================

TSharedRef<SWidget> SAnvilViewportToolbar::BuildHeader()
{
	using namespace AnvilViewportToolbarLocal;
	const FAnvilEditorCommands& C = FAnvilEditorCommands::Get();

	TSharedRef<SHorizontalBox> Bar = SNew(SHorizontalBox);
	auto AddIcons = [this, &Bar](std::initializer_list<TSharedPtr<FUICommandInfo>> Commands)
	{
		for (const TSharedPtr<FUICommandInfo>& Command : Commands)
		{
			Bar->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(1.f, 0.f)[MakeIconButton(Command, HeaderIcon, HeaderBox, false)];
		}
	};
	auto AddSeparator = [this, &Bar]()
	{
		Bar->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(7.f, 0.f)[MakeHeaderSeparator()];
	};

	AddIcons({ C.ModeVertex, C.ModeEdge, C.ModeFace, C.ModeObject });
	AddSeparator();
	AddIcons({ C.SelectLoop, C.SelectRing, C.GrowSelection, C.ShrinkSelection, C.ToggleHitBackfaces });
	AddSeparator();
	AddIcons({ C.ToggleTextureLockTranslation, C.ToggleTextureLockScale, C.ToggleTextureLockComponentEdits, C.ToggleLocalGizmo });
	AddSeparator();

	// Grid:  [-] 16 [+]  [2^n] [absolute]
	AddIcons({ C.GridSmaller });
	Bar->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(2.f, 0.f)
	[
		SNew(SBox)
		.MinDesiredWidth(34.f)
		.HAlign(HAlign_Center)
		.ToolTip(MakeTextTooltip(FAnvilStyle::GetBrush("Anvil.GridLarger"), LOCTEXT("GridSizeTitle", "Grid Size"),
			LOCTEXT("GridSizeBody", "Current grid step in units. Everything you move, scale or draw snaps to it. Change it with the buttons on either side or with [ and ] on the keyboard.")))
		[
			SNew(STextBlock)
			.Font(Font("Bold", 13))
			.ColorAndOpacity(FSlateColor(TextColor))
			.Text_Lambda([]() { return FText::AsNumber(FAnvilEditorState::Get().GetEffectiveGridSize()); })
		]
	];
	AddIcons({ C.GridLarger, C.TogglePowerOfTwoGrid, C.ToggleAbsoluteGridSnap });
	AddSeparator();
	AddIcons({ C.ToggleShadedUnlit, C.ToggleShowDimensions, C.ToggleWireframeOverlay, C.ActionOpenFastTexture });
	AddSeparator();

	// Texel density:  [ 1 ] m = [ 256 v ] px
	Bar->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(2.f, 0.f)
	[
		SNew(SHorizontalBox)
		.ToolTip(MakeTextTooltip(FAnvilStyle::GetBrush("Anvil.TabTexture"), LOCTEXT("TDTitle", "Texel Density"),
			LOCTEXT("TDBody", "How many texture pixels cover how many metres. New brushes, World Scale UVs and the blue box in the UV editor use it, so textures keep the same sharpness on every surface.")))
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SNew(SBox).WidthOverride(46.f)
			[
				SNew(SSpinBox<float>)
				.MinValue(0.1f).MaxValue(16.0f).Delta(0.25f)
				.Value_Lambda([]() { return FAnvilEditorState::Get().TexelDensityMeters; })
				.OnValueChanged_Lambda([](float V) { FAnvilEditorState::Get().TexelDensityMeters = FMath::Max(0.1f, V); })
			]
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(5.f, 0.f)
		[
			SNew(STextBlock).Text(LOCTEXT("MetersIs", "m =")).Font(Font("Regular", 10)).ColorAndOpacity(FSlateColor(SubduedColor))
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SNew(SComboBox<TSharedPtr<int32>>)
			.OptionsSource(&TexelDensityOptions)
			.OnGenerateWidget_Lambda([](TSharedPtr<int32> Val)
			{
				return SNew(STextBlock).Text(FText::AsNumber(*Val));
			})
			.OnSelectionChanged_Lambda([](TSharedPtr<int32> NewVal, ESelectInfo::Type)
			{
				if (NewVal.IsValid())
				{
					FAnvilEditorState::Get().TexelDensityPixels = *NewVal;
				}
			})
			[
				SNew(STextBlock).Text_Lambda([]() { return FText::AsNumber(FAnvilEditorState::Get().TexelDensityPixels); })
			]
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(5.f, 0.f, 4.f, 0.f)
		[
			SNew(STextBlock).Text(LOCTEXT("Px", "px")).Font(Font("Regular", 10)).ColorAndOpacity(FSlateColor(SubduedColor))
		]
	];

	return SNew(SBorder)
		.BorderImage(&PanelBrush)
		.Padding(FMargin(6.f, 4.f))
		[
			Bar
		];
}

// =========================================================================
// Category rail + panel
// =========================================================================

TSharedRef<SWidget> SAnvilViewportToolbar::BuildRail()
{
	using namespace AnvilViewportToolbarLocal;

	TSharedRef<SVerticalBox> Rail = SNew(SVerticalBox);
	for (int32 Index = 0; Index < CatNum; ++Index)
	{
		const FCategoryInfo& Info = GetCategory(Index);
		const FSlateBrush* Icon = FAnvilStyle::GetBrush(Info.Icon);
		Rail->AddSlot().AutoHeight().Padding(0.f, 1.f)
		[
			SNew(SBox).WidthOverride(46.f).HeightOverride(46.f)
			[
				SNew(SBorder)
				.BorderImage(&HotBrush)
				.Padding(FMargin(0.f))
				.BorderBackgroundColor_Lambda([Index]()
				{
					return FAnvilEditorState::Get().PanelTab == Index ? FSlateColor(FLinearColor(1.0f, 0.62f, 0.18f, 0.34f)) : FSlateColor(FLinearColor::Transparent);
				})
				[
					SNew(SButton)
					.ButtonStyle(&IconButtonStyle)
					.ContentPadding(FMargin(0.f))
					.IsFocusable(false)
					.HAlign(HAlign_Center)
					.VAlign(VAlign_Center)
					.ToolTip(MakeTextTooltip(Icon, Info.Name, FText::Format(LOCTEXT("CatTipFmt", "{0}\n\nClick again to fold the panel away."), Info.Tip)))
					.OnClicked_Lambda([Index]()
					{
						// The open category folds the panel; any other opens it.
						int32& Tab = FAnvilEditorState::Get().PanelTab;
						Tab = (Tab == Index) ? -1 : Index;
						return FReply::Handled();
					})
					[
						SNew(SBox).WidthOverride(26.f).HeightOverride(26.f)
						[
							SNew(SImage).Image(Icon).ColorAndOpacity(FSlateColor(FLinearColor::White))
						]
					]
				]
			]
		];
	}

	return SNew(SBorder)
		.BorderImage(&PanelBrush)
		.Padding(FMargin(4.f))
		[
			Rail
		];
}

TSharedRef<SWidget> SAnvilViewportToolbar::BuildPanel()
{
	using namespace AnvilViewportToolbarLocal;

	return SNew(SBorder)
		.BorderImage(&PanelBrush)
		.Padding(FMargin(8.f, 6.f))
		.Visibility_Lambda([]() { return FAnvilEditorState::Get().PanelTab >= 0 ? EVisibility::Visible : EVisibility::Collapsed; })
		[
			SNew(SBox)
			.WidthOverride(PanelWidth)
			.MaxDesiredHeight(PanelMaxHeight)
			[
				SNew(SVerticalBox)
				// Category name
				+ SVerticalBox::Slot().AutoHeight().Padding(4.f, 2.f, 4.f, 2.f)
				[
					SNew(STextBlock)
					.Font(Font("Bold", 15))
					.ColorAndOpacity(FSlateColor(TextColor))
					.Text_Lambda([]() { return GetCategory(FAnvilEditorState::Get().PanelTab).Name; })
				]
				+ SVerticalBox::Slot().FillHeight(1.f)
				[
					SNew(SScrollBox)
					+ SScrollBox::Slot()
					[
						SNew(SWidgetSwitcher)
						.WidgetIndex_Lambda([]() { return FMath::Clamp(FAnvilEditorState::Get().PanelTab, 0, int32(CatNum) - 1); })
						+ SWidgetSwitcher::Slot()[BuildSmartPage()]
						+ SWidgetSwitcher::Slot()[BuildCreatePage()]
						+ SWidgetSwitcher::Slot()[BuildToolsPage()]
						+ SWidgetSwitcher::Slot()[BuildMeshPage()]
						+ SWidgetSwitcher::Slot()[BuildTexturePage()]
					]
				]
			]
		];
}

// =========================================================================
// Pages
// =========================================================================

TSharedRef<SWidget> SAnvilViewportToolbar::BuildSmartPage()
{
	using namespace AnvilViewportToolbarLocal;

	return SNew(SVerticalBox)

		// What the list is about.
		+ SVerticalBox::Slot().AutoHeight().Padding(4.f, 0.f, 4.f, 6.f)
		[
			SNew(STextBlock)
			.Font(Font("Bold", 10))
			.ColorAndOpacity(FSlateColor(AccentColor))
			.Text_Lambda([this]()
			{
				const UAnvilEditorMode* M = Mode.Get();
				if (!M)
				{
					return FText::GetEmpty();
				}
				if (M->GetActiveTool())
				{
					return LOCTEXT("CtxTool", "TOOL RUNNING");
				}
				if (!M->GetActiveMeshActor())
				{
					return LOCTEXT("CtxNoBrush", "NO BRUSH SELECTED");
				}
				const int32 Count = M->GetElementSelectionCount();
				switch (FAnvilEditorState::Get().SelectMode)
				{
				case EAnvilSelectMode::Vertex: return FText::Format(LOCTEXT("CtxVerts", "{0} VERTICES SELECTED"), FText::AsNumber(Count));
				case EAnvilSelectMode::Edge:   return FText::Format(LOCTEXT("CtxEdges", "{0} EDGES SELECTED"), FText::AsNumber(Count));
				case EAnvilSelectMode::Face:   return FText::Format(LOCTEXT("CtxFaces", "{0} FACES SELECTED"), FText::AsNumber(Count));
				default:                       return LOCTEXT("CtxBrush", "WHOLE BRUSH");
				}
			})
		]

		// The commands.
		+ SVerticalBox::Slot().AutoHeight()
		[
			SAssignNew(SmartBox, SVerticalBox)
			.Visibility_Lambda([this]()
			{
				const UAnvilEditorMode* M = Mode.Get();
				return (M && !M->GetActiveTool()) ? EVisibility::Visible : EVisibility::Collapsed;
			})
		]

		// A running tool explains itself instead.
		+ SVerticalBox::Slot().AutoHeight().Padding(4.f, 2.f, 4.f, 4.f)
		[
			SNew(STextBlock)
			.AutoWrapText(true)
			.Font(Font("Bold", 13))
			.ColorAndOpacity(FSlateColor(TextColor))
			.Visibility_Lambda([this]()
			{
				const UAnvilEditorMode* M = Mode.Get();
				return (M && M->GetActiveTool()) ? EVisibility::Visible : EVisibility::Collapsed;
			})
			.Text_Lambda([this]()
			{
				const UAnvilEditorMode* M = Mode.Get();
				const FAnvilTool* Tool = M ? M->GetActiveTool() : nullptr;
				return Tool ? FText::FromString(Tool->GetStatusText()) : FText::GetEmpty();
			})
		]

		// Mouse gestures that have no button.
		+ SVerticalBox::Slot().AutoHeight()
		[
			MakeSectionTitle(LOCTEXT("SecMouse", "Mouse"))
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(4.f, 0.f, 4.f, 4.f)
		[
			SNew(STextBlock)
			.AutoWrapText(true)
			.Font(Font("Regular", 10))
			.LineHeightPercentage(1.15f)
			.ColorAndOpacity(FSlateColor(FLinearColor(1.f, 1.f, 1.f, 0.62f)))
			.Text_Lambda([this]()
			{
				const UAnvilEditorMode* M = Mode.Get();
				if (M && M->GetActiveTool())
				{
					return LOCTEXT("GestTool", "Esc / RMB click - back\nRMB drag - camera");
				}
				switch (FAnvilEditorState::Get().SelectMode)
				{
				case EAnvilSelectMode::Face:
					return LOCTEXT("GestFace", "Shift + drag - extrude\nCtrl + drag - snap to surface\nScale to 0 - flatten\nAlt + RMB - paint material   Shift + RMB - pick");
				case EAnvilSelectMode::Edge:
					return LOCTEXT("GestEdge", "Shift + drag - extrude (closed edge: fin)\nCtrl + drag - snap to surface\nDouble-click - edge loop");
				case EAnvilSelectMode::Vertex:
					return LOCTEXT("GestVertex", "Ctrl + drag - snap to surface\nScale to 0 - line the points up, then M merges them");
				default:
					return LOCTEXT("GestObject", "RMB - actor menu (Anvil section)\nDrop a material on a face - paint it");
				}
			})
		];
}

TSharedRef<SWidget> SAnvilViewportToolbar::MakePrimitivePicker()
{
	using namespace AnvilViewportToolbarLocal;
	const FAnvilEditorCommands& C = FAnvilEditorCommands::Get();

	struct FPrim { EAnvilPrimitiveType Type; TSharedPtr<FUICommandInfo> Command; };
	const FPrim Prims[] = {
		{ EAnvilPrimitiveType::Box,      C.SpawnBox },
		{ EAnvilPrimitiveType::Cylinder, C.SpawnCylinder },
		{ EAnvilPrimitiveType::Stairs,   C.SpawnStairs },
		{ EAnvilPrimitiveType::Wedge,    C.SpawnWedge },
		{ EAnvilPrimitiveType::Arch,     C.SpawnArch },
		{ EAnvilPrimitiveType::Sphere,   C.SpawnSphere },
	};

	TSharedRef<SWrapBox> Box = SNew(SWrapBox).PreferredSize(PanelWidth - 10.f).InnerSlotPadding(FVector2D(2.f, 2.f));
	for (const FPrim& Prim : Prims)
	{
		const EAnvilPrimitiveType Type = Prim.Type;
		const FSlateBrush* Icon = Prim.Command->GetIcon().GetIcon();
		Box->AddSlot()
		[
			SNew(SBox).WidthOverride(GridBox).HeightOverride(GridBox)
			[
				SNew(SBorder)
				.BorderImage(&HotBrush)
				.Padding(FMargin(0.f))
				.BorderBackgroundColor_Lambda([Type]()
				{
					return FAnvilEditorState::Get().PrimitiveType == Type ? FSlateColor(FLinearColor(1.0f, 0.62f, 0.18f, 0.34f)) : FSlateColor(FLinearColor::Transparent);
				})
				[
					SNew(SButton)
					.ButtonStyle(&IconButtonStyle)
					.ContentPadding(FMargin(0.f))
					.IsFocusable(false)
					.HAlign(HAlign_Center)
					.VAlign(VAlign_Center)
					.ToolTip(MakeTextTooltip(Icon, Prim.Command->GetLabel(),
						LOCTEXT("PrimTip", "Shape the Block Tool draws (B, then drag a rectangle and its height).\nClick the shape that is already selected to drop one in front of the camera.")))
					.OnClicked_Lambda([this, Type]()
					{
						FAnvilEditorState& State = FAnvilEditorState::Get();
						if (State.PrimitiveType == Type)
						{
							if (UAnvilEditorMode* M = Mode.Get())
							{
								M->SpawnPrimitiveInFrontOfCamera(Type);
							}
						}
						State.PrimitiveType = Type;
						return FReply::Handled();
					})
					[
						SNew(SBox).WidthOverride(GridIcon).HeightOverride(GridIcon)
						[
							SNew(SImage).Image(Icon).ColorAndOpacity(FSlateColor(FLinearColor::White))
						]
					]
				]
			]
		];
	}
	return Box;
}

TSharedRef<SWidget> SAnvilViewportToolbar::BuildCreatePage()
{
	const FAnvilEditorCommands& C = FAnvilEditorCommands::Get();
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[MakeSectionTitle(LOCTEXT("SecShape", "Shape"))]
		+ SVerticalBox::Slot().AutoHeight()[MakePrimitivePicker()]
		+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 4.f, 0.f, 0.f)
		[
			MakeWideButton(C.ToolBlockCreate, LOCTEXT("DrawShape", "Draw in Viewport"), FText::GetEmpty())
		]

		+ SVerticalBox::Slot().AutoHeight()[MakeSectionTitle(LOCTEXT("SecShapeSettings", "Shape Settings"))]
		+ SVerticalBox::Slot().AutoHeight()[MakeIntRow(LOCTEXT("P_CylSides", "Cylinder / Sphere Sides"), 3, 64, &FAnvilEditorState::CylinderSides)]
		+ SVerticalBox::Slot().AutoHeight()[MakeIntRow(LOCTEXT("P_Steps", "Stair Steps"), 1, 64, &FAnvilEditorState::StairSteps)]
		+ SVerticalBox::Slot().AutoHeight()[MakeIntRow(LOCTEXT("P_ArchSeg", "Arch Segments"), 3, 48, &FAnvilEditorState::ArchSegments)]

		+ SVerticalBox::Slot().AutoHeight()[MakeSectionTitle(LOCTEXT("SecConvert", "From Static Mesh"))]
		+ SVerticalBox::Slot().AutoHeight()[MakeIconGrid({ C.ActionConvertStaticMesh })]
		+ SVerticalBox::Slot().AutoHeight()
		[
			MakeNote(LOCTEXT("StaticMeshNote", "Brushes are Static Mesh actors: the mesh is rebuilt a moment after you stop editing and is saved inside the level. There is nothing to bake."))
		];
}

TSharedRef<SWidget> SAnvilViewportToolbar::BuildToolsPage()
{
	const FAnvilEditorCommands& C = FAnvilEditorCommands::Get();
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[MakeSectionTitle(LOCTEXT("SecTools", "Tools"))]
		+ SVerticalBox::Slot().AutoHeight()[MakeIconGrid({ C.ActionExtrude, C.ToolInset, C.ToolBevel, C.ToolLoopCut, C.ToolKnifeCut, C.ToolClipPlane })]

		+ SVerticalBox::Slot().AutoHeight()[MakeSectionTitle(LOCTEXT("SecToolSettings", "Tool Settings"))]
		+ SVerticalBox::Slot().AutoHeight()[MakeIntRow(LOCTEXT("P_LoopCuts", "Loop Cuts"), 1, 16, &FAnvilEditorState::LoopCutCount)]
		+ SVerticalBox::Slot().AutoHeight()[MakeFloatRow(LOCTEXT("P_BevelW", "Bevel Width"), 0.5f, 256.f, 1.0f, &FAnvilEditorState::BevelWidth)]
		+ SVerticalBox::Slot().AutoHeight()[MakeIntRow(LOCTEXT("P_BevelSeg", "Bevel Segments"), 0, 16, &FAnvilEditorState::BevelSegments)]
		+ SVerticalBox::Slot().AutoHeight()[MakeFloatRow(LOCTEXT("P_BevelRnd", "Bevel Roundness"), -1.f, 2.f, 0.1f, &FAnvilEditorState::BevelRoundness)]
		+ SVerticalBox::Slot().AutoHeight()[MakeFloatRow(LOCTEXT("P_Inset", "Inset Distance"), 0.5f, 256.f, 1.0f, &FAnvilEditorState::InsetDistance)];
}

TSharedRef<SWidget> SAnvilViewportToolbar::BuildMeshPage()
{
	const FAnvilEditorCommands& C = FAnvilEditorCommands::Get();
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[MakeSectionTitle(LOCTEXT("SecElements", "Faces, Edges, Vertices"))]
		+ SVerticalBox::Slot().AutoHeight()
		[
			MakeIconGrid({
				C.ActionFill, C.ActionConnect, C.ActionSubdivide, C.ActionDissolve, C.ActionDelete,
				C.ActionWeldVertices, C.ActionFillHole, C.ActionBridge, C.ActionDetachFaces, C.ActionExtractFaces })
		]
		+ SVerticalBox::Slot().AutoHeight()[MakeSectionTitle(LOCTEXT("SecSubdivide", "Subdivide"))]
		+ SVerticalBox::Slot().AutoHeight()[MakeIntRow(LOCTEXT("P_SubX", "Cuts X"), 0, 16, &FAnvilEditorState::SubdivideCutsX)]
		+ SVerticalBox::Slot().AutoHeight()[MakeIntRow(LOCTEXT("P_SubY", "Cuts Y"), 0, 16, &FAnvilEditorState::SubdivideCutsY)]

		+ SVerticalBox::Slot().AutoHeight()[MakeSectionTitle(LOCTEXT("SecBrush", "Whole Brush"))]
		+ SVerticalBox::Slot().AutoHeight()
		[
			MakeIconGrid({ C.ActionMergeActors, C.ActionSeparateIslands, C.ActionFlipNormals, C.ActionMirrorX })
		];
}

TSharedRef<SWidget> SAnvilViewportToolbar::BuildTexturePage()
{
	using namespace AnvilViewportToolbarLocal;
	const FAnvilEditorCommands& C = FAnvilEditorCommands::Get();

	SAssignNew(RecentMaterialsBox, SWrapBox).PreferredSize(PanelWidth - 10.f).InnerSlotPadding(FVector2D(3.f, 3.f));
	RebuildRecentMaterials();

	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[MakeSectionTitle(LOCTEXT("SecMaterial", "Active Material"))]
		+ SVerticalBox::Slot().AutoHeight().Padding(2.f, 0.f)
		[
			SNew(SObjectPropertyEntryBox)
			.AllowedClass(UMaterialInterface::StaticClass())
			.AllowClear(true)
			.DisplayThumbnail(true)
			.ThumbnailPool(UThumbnailManager::Get().GetSharedThumbnailPool())
			.ObjectPath_Lambda([]()
			{
				const UMaterialInterface* Mat = FAnvilEditorState::Get().ActiveMaterial.Get();
				return Mat ? Mat->GetPathName() : FString();
			})
			.OnObjectChanged_Lambda([this](const FAssetData& AssetData)
			{
				ChooseMaterial(Cast<UMaterialInterface>(AssetData.GetAsset()));
			})
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 4.f, 0.f, 0.f)[MakeIconGrid({ C.ActionApplyMaterial, C.ActionPickMaterial })]

		+ SVerticalBox::Slot().AutoHeight()[MakeSectionTitle(LOCTEXT("SecRecent", "Recent - click to paint the selection"))]
		+ SVerticalBox::Slot().AutoHeight().Padding(2.f, 0.f)[RecentMaterialsBox.ToSharedRef()]

		+ SVerticalBox::Slot().AutoHeight()[MakeSectionTitle(LOCTEXT("SecUV", "UV"))]
		+ SVerticalBox::Slot().AutoHeight()[MakeIconGrid({ C.ActionOpenFastTexture, C.ActionUVPlanar, C.ActionUVSquare, C.ActionUVFollowQuads, C.ActionUVConforming })]

		+ SVerticalBox::Slot().AutoHeight()[MakeSectionTitle(LOCTEXT("SecTexLock", "Texture Lock"))]
		+ SVerticalBox::Slot().AutoHeight()[MakeIconGrid({ C.ToggleTextureLockTranslation, C.ToggleTextureLockScale, C.ToggleTextureLockComponentEdits })]
		+ SVerticalBox::Slot().AutoHeight()
		[
			MakeNote(LOCTEXT("MaterialHowTo",
				"Drag a material from the Content Browser onto a face; dropped on a selected face it paints the whole selection. "
				"Alt+RMB paints the face under the cursor, Shift+RMB picks its material."))
		];
}

// =========================================================================
// Quick strip
// =========================================================================

TSharedRef<SWidget> SAnvilViewportToolbar::BuildQuickStrip()
{
	return SNew(SBorder)
		.BorderImage(&PanelBrush)
		.Padding(FMargin(5.f, 4.f))
		.Visibility_Lambda([this]()
		{
			const UAnvilEditorMode* M = Mode.Get();
			return (M && !M->GetActiveTool() && QuickBox.IsValid() && QuickBox->NumSlots() > 0) ? EVisibility::Visible : EVisibility::Collapsed;
		})
		[
			SAssignNew(QuickBox, SHorizontalBox)
		];
}

// =========================================================================
// Context lists (Smart page + quick strip)
// =========================================================================

TArray<SAnvilViewportToolbar::FEntry> SAnvilViewportToolbar::GetCandidates(EAnvilSelectMode SelectMode)
{
	const FAnvilEditorCommands& C = FAnvilEditorCommands::Get();
	const FText None;
	TArray<FEntry> Out;

	switch (SelectMode)
	{
	case EAnvilSelectMode::Face:
		Out = {
			{ C.ActionExtrude, None, None },
			{ C.ToolInset, None, None },
			{ C.ToolBevel, None, None },
			{ C.ActionApplyMaterial, None, None },
			{ C.ToolLoopCut, None, None },
			{ C.ToolKnifeCut, None, None },
			{ C.ActionSubdivide, None, None },
			{ C.ActionDelete, LOCTEXT("DeleteFaces", "Delete Faces"), LOCTEXT("DeleteKey", "Del") },
			{ C.ActionBridge, None, None },
			{ C.ActionDissolve, LOCTEXT("MergeFaces", "Merge Faces"), None },
			{ C.ActionWeldVertices, None, None },
			{ C.ActionOpenFastTexture, None, None },
			{ C.ActionPickMaterial, None, None },
			{ C.ActionDetachFaces, None, None },
			{ C.ActionExtractFaces, None, None },
			{ C.SelectLoop, None, None },
			{ C.GrowSelection, None, None },
			{ C.ShrinkSelection, None, None },
			{ C.SelectAll, None, None },
		};
		break;
	case EAnvilSelectMode::Edge:
		Out = {
			{ C.ActionExtrude, None, None },
			{ C.ActionFill, None, None },
			{ C.ToolBevel, None, None },
			{ C.ActionConnect, None, None },
			{ C.ToolLoopCut, None, None },
			{ C.SelectLoop, None, None },
			{ C.SelectRing, None, None },
			{ C.ActionDissolve, LOCTEXT("DissolveEdges", "Dissolve Edges"), None },
			{ C.ActionWeldVertices, None, None },
			{ C.ToolKnifeCut, None, None },
			{ C.SelectAll, None, None },
		};
		break;
	case EAnvilSelectMode::Vertex:
		Out = {
			{ C.ActionWeldVertices, None, None },
			{ C.ActionFill, None, None },
			{ C.ActionConnect, None, None },
			{ C.ToolLoopCut, None, None },
			{ C.ToolKnifeCut, None, None },
			{ C.SelectAll, None, None },
		};
		break;
	default:
		Out = {
			{ C.ToolBlockCreate, None, None },
			{ C.ModeFace, LOCTEXT("EditFaces", "Edit Faces"), None },
			{ C.ModeEdge, LOCTEXT("EditEdges", "Edit Edges"), None },
			{ C.ModeVertex, LOCTEXT("EditVertices", "Edit Vertices"), None },
			{ C.ToolClipPlane, None, None },
			{ C.ActionApplyMaterial, LOCTEXT("PaintBrush", "Material on Brush"), None },
			{ C.ActionWeldVertices, None, None },
			{ C.ActionMergeActors, None, None },
		};
		break;
	}
	return Out;
}

void SAnvilViewportToolbar::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	SCompoundWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);

	const UAnvilEditorMode* M = Mode.Get();
	if (!M || !FAnvilEditorCommands::IsRegistered())
	{
		return;
	}

	TArray<FEntry> Available = GetCandidates(FAnvilEditorState::Get().SelectMode);
	Available.RemoveAll([this](const FEntry& Entry) { return !CanExecute(Entry.Command); });

	TArray<FName> Names;
	Names.Reserve(Available.Num());
	for (const FEntry& Entry : Available)
	{
		Names.Add(Entry.Command->GetCommandName());
	}

	// Rebuild only when what is possible changed. Re-sorting after every click would make the buttons
	// jump around under the cursor; the usage order is picked up the next time the selection changes kind.
	if (bBuiltOnce && Names == AvailableCommands)
	{
		return;
	}
	bBuiltOnce = true;
	AvailableCommands = MoveTemp(Names);

	const FAnvilEditorState& State = FAnvilEditorState::Get();
	Available.StableSort([&State](const FEntry& A, const FEntry& B)
	{
		return State.GetCommandUsage(A.Command->GetCommandName()) > State.GetCommandUsage(B.Command->GetCommandName());
	});
	RebuildContextLists(Available);
}

void SAnvilViewportToolbar::RebuildContextLists(const TArray<FEntry>& Entries)
{
	using namespace AnvilViewportToolbarLocal;

	SmartBox->ClearChildren();
	for (int32 i = 0; i < FMath::Min(Entries.Num(), MaxSmartButtons); ++i)
	{
		SmartBox->AddSlot().AutoHeight().Padding(0.f, 1.f)
		[
			MakeWideButton(Entries[i].Command, Entries[i].Label, Entries[i].Chord)
		];
	}

	QuickBox->ClearChildren();
	for (int32 i = 0; i < FMath::Min(Entries.Num(), MaxQuickButtons); ++i)
	{
		QuickBox->AddSlot().AutoWidth().Padding(1.f, 0.f)
		[
			MakeIconButton(Entries[i].Command, 26.f, 54.f, true)
		];
	}
}

// =========================================================================
// Materials
// =========================================================================

void SAnvilViewportToolbar::ChooseMaterial(UMaterialInterface* Material)
{
	FAnvilEditorState& State = FAnvilEditorState::Get();
	if (!Material)
	{
		State.ActiveMaterial.Reset();
		return;
	}

	// With faces selected, choosing a material means "put it on them".
	UAnvilEditorMode* M = Mode.Get();
	if (M && M->GetActiveMeshActor() && State.SelectMode == EAnvilSelectMode::Face && M->GetSelectedGroups().Num() > 0)
	{
		UAnvilEditorMode::PaintMaterial(M->GetActiveMeshActor(), INDEX_NONE, Material);   // also makes it the active material
	}
	else
	{
		State.SetActiveMaterial(Material);
	}
}

void SAnvilViewportToolbar::RebuildRecentMaterials()
{
	using namespace AnvilViewportToolbarLocal;

	if (!RecentMaterialsBox.IsValid())
	{
		return;
	}
	RecentMaterialsBox->ClearChildren();
	RecentThumbnails.Reset();

	const float ThumbSize = 48.f;
	for (const TWeakObjectPtr<UMaterialInterface>& Weak : FAnvilEditorState::Get().RecentMaterials)
	{
		UMaterialInterface* Material = Weak.Get();
		if (!Material)
		{
			continue;
		}
		const TSharedPtr<FAssetThumbnail> Thumbnail = MakeShared<FAssetThumbnail>(Material, int32(ThumbSize), int32(ThumbSize), UThumbnailManager::Get().GetSharedThumbnailPool());
		RecentThumbnails.Add(Thumbnail);

		RecentMaterialsBox->AddSlot()
		[
			SNew(SButton)
			.ButtonStyle(&IconButtonStyle)
			.ContentPadding(FMargin(2.f))
			.IsFocusable(false)
			.ToolTip(MakeTextTooltip(nullptr, FText::FromString(Material->GetName()),
				FText::Format(LOCTEXT("RecentTip", "{0}\n\nClick: paint the selected faces (or just make it active)."), FText::FromString(Material->GetPathName()))))
			.OnClicked_Lambda([this, Weak]()
			{
				ChooseMaterial(Weak.Get());
				return FReply::Handled();
			})
			[
				SNew(SBorder)
				.Padding(FMargin(2.f))
				.BorderImage(&HotBrush)
				// The active material is framed in the accent colour.
				.BorderBackgroundColor_Lambda([Weak]()
				{
					return FAnvilEditorState::Get().ActiveMaterial == Weak ? FSlateColor(AccentColor) : FSlateColor(FLinearColor::Transparent);
				})
				[
					SNew(SBox).WidthOverride(ThumbSize).HeightOverride(ThumbSize)
					[
						Thumbnail->MakeThumbnailWidget()
					]
				]
			]
		];
	}

	if (RecentThumbnails.Num() == 0)
	{
		RecentMaterialsBox->AddSlot()
		[
			MakeNote(LOCTEXT("NoRecent", "Nothing yet - paint a face and it shows up here."))
		];
	}
}

#undef LOCTEXT_NAMESPACE
