#pragma once

#include "CoreMinimal.h"
#include "InputCoreTypes.h"
#include "AnvilSettings.h"

class UAnvilEditorMode;
class FEditorViewportClient;
class FSceneView;
class FPrimitiveDrawInterface;
class FCanvas;

/**
 * One interactive viewport tool (Block, Loop Cut, Knife, Clip, Bevel/Inset).
 *
 * The mode owns at most one tool at a time and forwards viewport input to it. A tool keeps all of its
 * own state, talks to the mesh through the mode's public API, and never handles Escape or the right
 * mouse button itself: the mode turns both into StepBack() / Cancel() so RMB-drag always flies the camera.
 */
class ANVILEDITOR_API FAnvilTool
{
public:
	explicit FAnvilTool(UAnvilEditorMode& InMode) : Mode(InMode) {}
	virtual ~FAnvilTool() = default;

	virtual EAnvilActiveTool GetType() const = 0;

	/** Start the tool. Return false (and say why) if it cannot run with the current selection. */
	virtual bool Begin(FText& OutFailReason) { return true; }

	/** The tool is being dropped without committing: undo any live preview applied to the mesh. */
	virtual void Cancel() {}

	/**
	 * Escape / right-click. Return true if the tool only stepped back (e.g. dropped the first knife point)
	 * and wants to stay active; false lets the mode cancel it.
	 */
	virtual bool StepBack() { return false; }

	virtual void OnMouseMove(FEditorViewportClient* ViewportClient, int32 MouseX, int32 MouseY) {}

	/** Keyboard, mouse wheel and left mouse button. Return true to consume. */
	virtual bool OnInputKey(FEditorViewportClient* ViewportClient, FKey Key, EInputEvent Event) { return false; }

	virtual void Render(const FSceneView* View, FPrimitiveDrawInterface* PDI) {}
	virtual void DrawHUD(FCanvas* Canvas, const FSceneView* View) {}

	/** One-line usage hint shown at the bottom of the viewport. */
	virtual FString GetStatusText() const { return FString(); }

protected:
	UAnvilEditorMode& Mode;
};
