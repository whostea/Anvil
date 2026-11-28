#pragma once

#include "CoreMinimal.h"
#include "Toolkits/BaseToolkit.h"

class UAnvilEditorMode;

/**
 * Toolkit of the Anvil mode.
 *
 * The whole UI lives in the level viewport (SAnvilViewportToolbar: header, category rail, panel, quick strip),
 * so the mode panel only carries a short hint pointing there. The toolkit owns the overlay: it adds it to the
 * viewport on Init and removes it when the mode exits.
 */
class ANVILEDITOR_API FAnvilEditorModeToolkit : public FModeToolkit
{
public:
	FAnvilEditorModeToolkit() = default;
	virtual ~FAnvilEditorModeToolkit() override;

	virtual void Init(const TSharedPtr<IToolkitHost>& InitToolkitHost, TWeakObjectPtr<UEdMode> InOwningMode) override;
	virtual FName GetToolkitFName() const override;
	virtual FText GetBaseToolkitName() const override;
	virtual TSharedPtr<SWidget> GetInlineContent() const override;

private:
	TSharedPtr<SWidget> ToolkitWidget;
	/** The Anvil UI laid over the level viewport while the mode is active. */
	TSharedPtr<SWidget> ViewportToolbar;
};
