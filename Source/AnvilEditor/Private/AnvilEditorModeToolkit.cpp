#include "AnvilEditorModeToolkit.h"
#include "AnvilEditorMode.h"
#include "SAnvilViewportToolbar.h"

#include "Styling/AppStyle.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "AnvilEditorModeToolkit"

FAnvilEditorModeToolkit::~FAnvilEditorModeToolkit()
{
	if (ViewportToolbar.IsValid() && IsHosted())
	{
		GetToolkitHost()->RemoveViewportOverlayWidget(ViewportToolbar.ToSharedRef());
	}
}

void FAnvilEditorModeToolkit::Init(const TSharedPtr<IToolkitHost>& InitToolkitHost, TWeakObjectPtr<UEdMode> InOwningMode)
{
	ToolkitWidget = SNew(SBox)
		.Padding(FMargin(10.f))
		[
			SNew(STextBlock)
			.AutoWrapText(true)
			.ColorAndOpacity(FSlateColor::UseSubduedForeground())
			.Text(LOCTEXT("Hint",
				"Anvil works right in the viewport:\n\n"
				"- top bar: select modes, selection, texture lock, grid, view, texel density\n"
				"- left: categories Smart / Create / Tools / Mesh / Texture (click the open one to fold it)\n"
				"- bottom: what can run on the current selection\n\n"
				"Hover any button for its description and shortcut. Right-click in the viewport for the full menu."))
		];

	FModeToolkit::Init(InitToolkitHost, InOwningMode);

	if (UAnvilEditorMode* Mode = Cast<UAnvilEditorMode>(InOwningMode.Get()))
	{
		ViewportToolbar = SNew(SAnvilViewportToolbar, Mode);
		GetToolkitHost()->AddViewportOverlayWidget(ViewportToolbar.ToSharedRef());
	}
}

FName FAnvilEditorModeToolkit::GetToolkitFName() const
{
	return FName("AnvilEditorMode");
}

FText FAnvilEditorModeToolkit::GetBaseToolkitName() const
{
	return LOCTEXT("ToolkitName", "Anvil Level Editor");
}

TSharedPtr<SWidget> FAnvilEditorModeToolkit::GetInlineContent() const
{
	return ToolkitWidget;
}

#undef LOCTEXT_NAMESPACE
