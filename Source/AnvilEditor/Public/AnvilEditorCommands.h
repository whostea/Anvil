#pragma once

#include "CoreMinimal.h"
#include "Framework/Commands/Commands.h"
#include "Styling/AppStyle.h"

/**
 * Every user-facing Anvil action. This is the single source of truth for labels, tooltips and hotkeys:
 * the viewport hotkeys, the right-click menu and the mode panel are all generated from these commands,
 * so a chord rebound in Editor Preferences > Keyboard Shortcuts > "Anvil Level Editor" applies everywhere.
 */
class ANVILEDITOR_API FAnvilEditorCommands : public TCommands<FAnvilEditorCommands>
{
public:
	FAnvilEditorCommands();

	virtual void RegisterCommands() override;

	// Selection modes
	TSharedPtr<FUICommandInfo> ModeObject;
	TSharedPtr<FUICommandInfo> ModeVertex;
	TSharedPtr<FUICommandInfo> ModeEdge;
	TSharedPtr<FUICommandInfo> ModeFace;

	// Selection actions
	TSharedPtr<FUICommandInfo> SelectLoop;
	TSharedPtr<FUICommandInfo> SelectRing;
	TSharedPtr<FUICommandInfo> GrowSelection;
	TSharedPtr<FUICommandInfo> ShrinkSelection;
	TSharedPtr<FUICommandInfo> SelectAll;
	TSharedPtr<FUICommandInfo> InvertSelection;
	TSharedPtr<FUICommandInfo> ClearSelection;

	// Editing toggles
	TSharedPtr<FUICommandInfo> ToggleHitBackfaces;
	TSharedPtr<FUICommandInfo> ToggleTextureLockTranslation;
	TSharedPtr<FUICommandInfo> ToggleTextureLockScale;
	TSharedPtr<FUICommandInfo> ToggleTextureLockComponentEdits;
	TSharedPtr<FUICommandInfo> TogglePowerOfTwoGrid;
	TSharedPtr<FUICommandInfo> ToggleAbsoluteGridSnap;
	TSharedPtr<FUICommandInfo> ToggleLocalGizmo;

	// View toggles
	TSharedPtr<FUICommandInfo> ToggleShowDimensions;
	TSharedPtr<FUICommandInfo> ToggleWireframeOverlay;
	TSharedPtr<FUICommandInfo> ToggleShadedUnlit;

	// Grid
	TSharedPtr<FUICommandInfo> GridSmaller;
	TSharedPtr<FUICommandInfo> GridLarger;

	// Interactive tools
	TSharedPtr<FUICommandInfo> ToolBlockCreate;
	TSharedPtr<FUICommandInfo> ToolLoopCut;
	TSharedPtr<FUICommandInfo> ToolKnifeCut;
	TSharedPtr<FUICommandInfo> ToolClipPlane;
	TSharedPtr<FUICommandInfo> ToolBevel;
	TSharedPtr<FUICommandInfo> ToolInset;

	// Direct mesh actions
	TSharedPtr<FUICommandInfo> ActionExtrude;
	TSharedPtr<FUICommandInfo> ActionConnect;
	TSharedPtr<FUICommandInfo> ActionDissolve;
	TSharedPtr<FUICommandInfo> ActionDelete;
	TSharedPtr<FUICommandInfo> ActionFillHole;
	TSharedPtr<FUICommandInfo> ActionFill;
	TSharedPtr<FUICommandInfo> ActionBridge;
	TSharedPtr<FUICommandInfo> ActionFlipNormals;
	TSharedPtr<FUICommandInfo> ActionSubdivide;
	TSharedPtr<FUICommandInfo> ActionWeldVertices;
	TSharedPtr<FUICommandInfo> ActionExtractFaces;
	TSharedPtr<FUICommandInfo> ActionDetachFaces;
	TSharedPtr<FUICommandInfo> ActionMergeActors;
	TSharedPtr<FUICommandInfo> ActionSeparateIslands;
	TSharedPtr<FUICommandInfo> ActionMirrorX;

	// Materials & UV
	TSharedPtr<FUICommandInfo> ActionOpenFastTexture;
	TSharedPtr<FUICommandInfo> ActionApplyMaterial;
	TSharedPtr<FUICommandInfo> ActionPickMaterial;
	TSharedPtr<FUICommandInfo> ActionUVPlanar;
	TSharedPtr<FUICommandInfo> ActionUVSquare;
	TSharedPtr<FUICommandInfo> ActionUVFollowQuads;
	TSharedPtr<FUICommandInfo> ActionUVConforming;

	// Quick primitives (spawned in front of the camera)
	TSharedPtr<FUICommandInfo> SpawnBox;
	TSharedPtr<FUICommandInfo> SpawnCylinder;
	TSharedPtr<FUICommandInfo> SpawnStairs;
	TSharedPtr<FUICommandInfo> SpawnWedge;
	TSharedPtr<FUICommandInfo> SpawnArch;
	TSharedPtr<FUICommandInfo> SpawnSphere;

	// Static Mesh actor -> brush
	TSharedPtr<FUICommandInfo> ActionConvertStaticMesh;
};
