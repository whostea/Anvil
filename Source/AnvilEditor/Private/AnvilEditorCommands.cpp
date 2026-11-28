#include "AnvilEditorCommands.h"
#include "AnvilStyle.h"

#define LOCTEXT_NAMESPACE "AnvilEditorCommands"

FAnvilEditorCommands::FAnvilEditorCommands()
	: TCommands<FAnvilEditorCommands>(
		TEXT("AnvilEditor"),
		LOCTEXT("ContextDescription", "Anvil Level Editor"),
		NAME_None,
		FAnvilStyle::GetStyleSetName())
{
}

void FAnvilEditorCommands::RegisterCommands()
{
	// Tooltips deliberately carry no hotkey text: menus and buttons append the live chord themselves.

	// Selection modes: 1 / 2 / 3 are vertices / edges / faces as in Blender, 4 goes back to whole brushes.
	UI_COMMAND(ModeVertex, "Vertex", "Select and transform vertices", EUserInterfaceActionType::RadioButton, FInputChord(EKeys::One));
	UI_COMMAND(ModeEdge, "Edge", "Select and transform edges", EUserInterfaceActionType::RadioButton, FInputChord(EKeys::Two));
	UI_COMMAND(ModeFace, "Face", "Select and transform faces", EUserInterfaceActionType::RadioButton, FInputChord(EKeys::Three));
	UI_COMMAND(ModeObject, "Object", "Select and transform whole brushes", EUserInterfaceActionType::RadioButton, FInputChord(EKeys::Four));

	// Selection actions
	UI_COMMAND(SelectLoop, "Select Loop", "Extend the selection to the whole edge loop (edges) or face loop (two adjacent faces)", EUserInterfaceActionType::Button, FInputChord(EKeys::L));
	UI_COMMAND(SelectRing, "Select Ring", "Extend the selection to the whole edge ring", EUserInterfaceActionType::Button, FInputChord(EKeys::G));
	UI_COMMAND(GrowSelection, "Grow Selection", "Add the neighbours of every selected face", EUserInterfaceActionType::Button, FInputChord(EModifierKey::Control, EKeys::Equals));
	UI_COMMAND(ShrinkSelection, "Shrink Selection", "Remove the outer ring of selected faces", EUserInterfaceActionType::Button, FInputChord(EModifierKey::Control, EKeys::Hyphen));
	UI_COMMAND(SelectAll, "Select All", "Select every element of the active brush", EUserInterfaceActionType::Button, FInputChord(EModifierKey::Control, EKeys::A));
	UI_COMMAND(InvertSelection, "Invert Selection", "Swap selected and unselected elements of the active brush", EUserInterfaceActionType::Button, FInputChord(EModifierKey::Control, EKeys::I));
	UI_COMMAND(ClearSelection, "Clear Selection", "Deselect all elements", EUserInterfaceActionType::Button, FInputChord(EKeys::Escape));

	// Editing toggles
	UI_COMMAND(ToggleHitBackfaces, "X-Ray Picking", "Allow picking elements that face away from the camera", EUserInterfaceActionType::ToggleButton, FInputChord());
	UI_COMMAND(ToggleTextureLockTranslation, "Texture Lock (Move)", "Keep UVs attached to faces when moving them. Off re-projects UVs in world space", EUserInterfaceActionType::ToggleButton, FInputChord());
	UI_COMMAND(ToggleTextureLockScale, "Texture Lock (Scale)", "Stretch UVs with the face when scaling. Off re-tiles to keep texel density", EUserInterfaceActionType::ToggleButton, FInputChord());
	UI_COMMAND(ToggleTextureLockComponentEdits, "Texture Lock (Edits)", "Keep UVs seamless on faces created by extrude / bevel / cuts", EUserInterfaceActionType::ToggleButton, FInputChord());
	UI_COMMAND(TogglePowerOfTwoGrid, "Power-of-2 Grid", "Step the grid through 1, 2, 4, 8, 16... instead of 1, 5, 10, 50...", EUserInterfaceActionType::ToggleButton, FInputChord());
	UI_COMMAND(ToggleAbsoluteGridSnap, "Absolute Grid Snap", "Snap dragged elements to world grid lines instead of moving in grid-sized steps", EUserInterfaceActionType::ToggleButton, FInputChord());
	UI_COMMAND(ToggleLocalGizmo, "Align Gizmo to Selection", "Orient the gizmo to the selected face normal instead of world axes", EUserInterfaceActionType::ToggleButton, FInputChord());

	// View toggles
	UI_COMMAND(ToggleShowDimensions, "Show Dimensions", "Draw edge lengths and bounding sizes in the viewport", EUserInterfaceActionType::ToggleButton, FInputChord());
	UI_COMMAND(ToggleWireframeOverlay, "Show Face Edges", "Draw the polygon wireframe over the active brush", EUserInterfaceActionType::ToggleButton, FInputChord());
	UI_COMMAND(ToggleShadedUnlit, "Shaded Unlit", "Flat studio shading that needs no lights in the level", EUserInterfaceActionType::ToggleButton, FInputChord(EModifierKey::Alt, EKeys::Zero));

	// Grid
	UI_COMMAND(GridSmaller, "Smaller Grid", "Halve the grid size", EUserInterfaceActionType::Button, FInputChord(EKeys::LeftBracket));
	UI_COMMAND(GridLarger, "Larger Grid", "Double the grid size", EUserInterfaceActionType::Button, FInputChord(EKeys::RightBracket));

	// Interactive tools
	UI_COMMAND(ToolBlockCreate, "Block Tool", "Drag a footprint, then set the height, to create the chosen primitive", EUserInterfaceActionType::ToggleButton, FInputChord(EModifierKey::Shift, EKeys::B));
	UI_COMMAND(ToolLoopCut, "Loop Cut", "Hover an edge and click to cut a loop through the face ring. Scroll changes the cut count", EUserInterfaceActionType::ToggleButton, FInputChord(EModifierKey::Control, EKeys::R));
	UI_COMMAND(ToolKnifeCut, "Knife", "Click two points on a face to cut it", EUserInterfaceActionType::ToggleButton, FInputChord(EKeys::C));
	UI_COMMAND(ToolClipPlane, "Clip", "Drag a line to slice the selected brushes with a plane", EUserInterfaceActionType::ToggleButton, FInputChord(EModifierKey::Shift, EKeys::X));
	UI_COMMAND(ToolBevel, "Bevel", "Bevel the selected edges or faces. Move the mouse for width, scroll for segments", EUserInterfaceActionType::ToggleButton, FInputChord(EKeys::B));
	UI_COMMAND(ToolInset, "Inset", "Inset the selected faces. Move the mouse for distance", EUserInterfaceActionType::ToggleButton, FInputChord(EKeys::I));

	// Direct mesh actions
	UI_COMMAND(ActionExtrude, "Extrude", "Extrude the selected faces or edges by one grid step (or hold Shift while dragging the gizmo)", EUserInterfaceActionType::Button, FInputChord(EModifierKey::Shift, EKeys::E));
	UI_COMMAND(ActionConnect, "Connect", "Connect the selected vertices or edges with new edges", EUserInterfaceActionType::Button, FInputChord(EKeys::V));
	UI_COMMAND(ActionDissolve, "Dissolve / Merge", "Dissolve the selected edges, or merge the selected faces into one", EUserInterfaceActionType::Button, FInputChord(EKeys::BackSpace));
	UI_COMMAND(ActionDelete, "Delete", "Delete the selected faces (edges are dissolved)", EUserInterfaceActionType::Button, FInputChord());
	UI_COMMAND(ActionFillHole, "Fill Holes", "Cap every open boundary loop of the brush", EUserInterfaceActionType::Button, FInputChord(EKeys::P));
	UI_COMMAND(ActionFill, "Fill", "Make a face from the selected edges or vertices, like F in Blender: two edges become a quad, a ring of open edges closes its hole", EUserInterfaceActionType::Button, FInputChord(EKeys::F));
	UI_COMMAND(ActionBridge, "Bridge", "Connect two selected faces with a tunnel", EUserInterfaceActionType::Button, FInputChord(EModifierKey::Alt, EKeys::B));
	UI_COMMAND(ActionFlipNormals, "Flip Normals", "Turn the brush inside out", EUserInterfaceActionType::Button, FInputChord(EModifierKey::Shift, EKeys::F));
	UI_COMMAND(ActionSubdivide, "Subdivide", "Slice the selected faces into a grid (Cuts X / Y in the panel)", EUserInterfaceActionType::Button, FInputChord(EModifierKey::Control, EKeys::D));
	UI_COMMAND(ActionWeldVertices, "Merge Vertices", "Weld points that sit in the same place into one (Blender: Merge by Distance). With vertices selected they are first pulled into their centre (Merge at Center); with faces or edges selected only their points are merged; with nothing selected the whole brush", EUserInterfaceActionType::Button, FInputChord(EKeys::M));
	UI_COMMAND(ActionExtractFaces, "Extract to New Brush", "Move the selected faces into a new Anvil actor", EUserInterfaceActionType::Button, FInputChord(EModifierKey::Alt, EKeys::N));
	UI_COMMAND(ActionDetachFaces, "Detach", "Disconnect the selected faces from their neighbours inside the same brush", EUserInterfaceActionType::Button, FInputChord(EKeys::N));
	UI_COMMAND(ActionMergeActors, "Merge Brushes", "Merge all selected Anvil actors into the first one", EUserInterfaceActionType::Button, FInputChord());
	UI_COMMAND(ActionSeparateIslands, "Separate Islands", "Split disconnected pieces into separate Anvil actors", EUserInterfaceActionType::Button, FInputChord());
	UI_COMMAND(ActionMirrorX, "Mirror X", "Mirror the brush across its local X side", EUserInterfaceActionType::Button, FInputChord());

	// Materials & UV
	UI_COMMAND(ActionOpenFastTexture, "Fast Texture", "Open the 2D UV editor for the selected faces", EUserInterfaceActionType::Button, FInputChord(EModifierKey::Control, EKeys::G));
	UI_COMMAND(ActionApplyMaterial, "Apply Material", "Apply a material to the selected faces (whole brush if none). Uses the material selected in the Content Browser, otherwise the active one", EUserInterfaceActionType::Button, FInputChord(EKeys::T));
	UI_COMMAND(ActionPickMaterial, "Pick Material", "Make the material of the selected face the active one (Shift+RMB picks from the face under the cursor)", EUserInterfaceActionType::Button, FInputChord(EModifierKey::Shift, EKeys::T));
	UI_COMMAND(ActionUVPlanar, "Planar UV", "Box / face planar projection at the current texel density", EUserInterfaceActionType::Button, FInputChord());
	UI_COMMAND(ActionUVSquare, "Square UV", "Straighten a face or a curved strip into a clean rectangle", EUserInterfaceActionType::Button, FInputChord());
	UI_COMMAND(ActionUVFollowQuads, "Follow Quads UV", "Lay connected quads out edge to edge starting from the last selected face", EUserInterfaceActionType::Button, FInputChord());
	UI_COMMAND(ActionUVConforming, "Conforming UV", "Angle-preserving unwrap of the selected faces", EUserInterfaceActionType::Button, FInputChord());

	// Quick primitives
	UI_COMMAND(SpawnBox, "Box", "Spawn a box in front of the camera", EUserInterfaceActionType::Button, FInputChord());
	UI_COMMAND(SpawnCylinder, "Cylinder", "Spawn a cylinder in front of the camera", EUserInterfaceActionType::Button, FInputChord());
	UI_COMMAND(SpawnStairs, "Stairs", "Spawn solid stairs in front of the camera", EUserInterfaceActionType::Button, FInputChord());
	UI_COMMAND(SpawnWedge, "Wedge", "Spawn a ramp in front of the camera", EUserInterfaceActionType::Button, FInputChord());
	UI_COMMAND(SpawnArch, "Arch", "Spawn an arch in front of the camera", EUserInterfaceActionType::Button, FInputChord());
	UI_COMMAND(SpawnSphere, "Sphere", "Spawn a sphere in front of the camera", EUserInterfaceActionType::Button, FInputChord());

	// Brushes are static meshes already (built automatically); this turns a regular Static Mesh actor into a brush.
	UI_COMMAND(ActionConvertStaticMesh, "Static Mesh to Anvil", "Replace the selected Static Mesh actors with editable Anvil brushes", EUserInterfaceActionType::Button, FInputChord());
}

#undef LOCTEXT_NAMESPACE
