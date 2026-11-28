# Generates the Anvil toolbar / panel icons (Resources/Icons/*.svg).
#
#   python make_icons.py
#
# Every icon is 20x20 line art. White is the neutral geometry (tinted by the Slate foreground colour),
# orange marks what the command selects / creates / changes, blue marks guides.
# File name == FAnvilEditorCommands member name, so FAnvilStyle picks the icons up automatically.

import os

W = "#FFFFFF"
A = "#FF9D2E"   # accent: the affected element
B = "#4FC3FF"   # guide / secondary

HEAD = '<svg xmlns="http://www.w3.org/2000/svg" width="20" height="20" viewBox="0 0 20 20">'
GROUP = '<g fill="none" stroke="%s" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round">' % W

CUBE_OUT = "M10 2.5 L16.5 6 V13.5 L10 17.5 L3.5 13.5 V6 Z"
CUBE_IN = "M3.5 6 L10 9.5 L16.5 6 M10 9.5 V17.5"


def path(d, stroke=None, fill=None, width=None, opacity=None):
    s = '<path d="%s"' % d
    if stroke:
        s += ' stroke="%s"' % stroke
    if fill:
        s += ' fill="%s"' % fill
    if width:
        s += ' stroke-width="%s"' % width
    if opacity:
        s += ' opacity="%s"' % opacity
    return s + "/>"


def rect(x, y, w, h, stroke=None, fill=None, opacity=None, fill_opacity=None):
    s = '<rect x="%s" y="%s" width="%s" height="%s"' % (x, y, w, h)
    if stroke:
        s += ' stroke="%s"' % stroke
    if fill:
        s += ' fill="%s"' % fill
    if opacity:
        s += ' opacity="%s"' % opacity
    if fill_opacity:
        s += ' fill-opacity="%s"' % fill_opacity
    return s + "/>"


def circle(cx, cy, r, stroke=None, fill=None, opacity=None):
    s = '<circle cx="%s" cy="%s" r="%s"' % (cx, cy, r)
    if stroke:
        s += ' stroke="%s"' % stroke
    if fill:
        s += ' fill="%s"' % fill
    if opacity:
        s += ' opacity="%s"' % opacity
    return s + "/>"


def cube(opacity=None, stroke=None):
    return path(CUBE_OUT + " " + CUBE_IN, stroke=stroke, opacity=opacity)


def dot(cx, cy, r=2.2, color=A):
    return circle(cx, cy, r, stroke="none", fill=color)


def grid3(opacity="0.6"):
    return rect(3, 3, 14, 14, opacity=opacity) + path("M7.67 3 V17 M12.33 3 V17 M3 7.67 H17 M3 12.33 H17", opacity=opacity)


def padlock():
    return rect(2.5, 9.5, 8, 7, fill=W, fill_opacity="0.25") + path("M4.5 9.5 V7 A2 2 0 0 1 8.5 7 V9.5")


ICONS = {
    # --- Select modes -----------------------------------------------------------
    "ModeVertex": cube("0.45") + dot(10, 9.5, 3.3) + dot(3.5, 6, 1.9) + dot(16.5, 6, 1.9),
    "ModeEdge": cube("0.45") + path("M10 9.5 V17.5 M3.5 6 L10 9.5", stroke=A, width="3"),
    "ModeFace": cube("0.45") + path("M10 2.5 L16.5 6 L10 9.5 L3.5 6 Z", stroke=A, fill=A),
    "ModeObject": path(CUBE_OUT, stroke=A, fill=A, opacity="0.35") + cube(stroke=A),

    # --- Selection --------------------------------------------------------------
    "SelectLoop": grid3() + path("M3 7.67 H17", stroke=A, width="2.4"),
    "SelectRing": grid3() + path("M3 7.67 V12.33 M7.67 7.67 V12.33 M12.33 7.67 V12.33 M17 7.67 V12.33", stroke=A, width="2.4"),
    "GrowSelection": rect(7.5, 7.5, 5, 5, stroke=A, fill=A)
        + path("M10 5 V2 M8.5 3.5 L10 2 L11.5 3.5 M10 15 V18 M8.5 16.5 L10 18 L11.5 16.5 M5 10 H2 M3.5 8.5 L2 10 L3.5 11.5 M15 10 H18 M16.5 8.5 L18 10 L16.5 11.5"),
    "ShrinkSelection": rect(8.25, 8.25, 3.5, 3.5, stroke=A, fill=A)
        + path("M10 2 V5.5 M8.5 4 L10 5.5 L11.5 4 M10 18 V14.5 M8.5 16 L10 14.5 L11.5 16 M2 10 H5.5 M4 8.5 L5.5 10 L4 11.5 M18 10 H14.5 M16 8.5 L14.5 10 L16 11.5"),
    "SelectAll": rect(3, 3, 6, 6, stroke=A, fill=A) + rect(11, 3, 6, 6, stroke=A, fill=A) + rect(3, 11, 6, 6, stroke=A, fill=A) + rect(11, 11, 6, 6, stroke=A, fill=A),
    "InvertSelection": rect(3, 3, 14, 14) + path("M3 3 H17 L3 17 Z", stroke=A, fill=A),
    "ClearSelection": rect(3, 3, 14, 14, opacity="0.5") + path("M7 7 L13 13 M13 7 L7 13", stroke=A, width="1.8"),

    # --- Editing toggles --------------------------------------------------------
    "ToggleHitBackfaces": path(CUBE_OUT) + path(CUBE_IN, opacity="0.6") + path("M10 10.8 L3.5 13.5 M10 10.8 L16.5 13.5 M10 10.8 V2.5", stroke=B),
    "ToggleTextureLockTranslation": padlock() + path("M14.5 3 V11 M10.5 7 H18.5 M13.3 4.2 L14.5 3 L15.7 4.2 M13.3 9.8 L14.5 11 L15.7 9.8 M11.7 5.8 L10.5 7 L11.7 8.2 M17.3 5.8 L18.5 7 L17.3 8.2", stroke=A),
    "ToggleTextureLockScale": padlock() + path("M11.5 9.5 L18 3 M14.5 3 H18 V6.5 M11.5 6 V9.5 H15", stroke=A),
    "ToggleTextureLockComponentEdits": padlock() + path("M12 5 L15 3.5 L18 5 V9 L15 10.5 L12 9 Z M12 5 L15 6.5 L18 5 M15 6.5 V10.5", stroke=A, width="1.2"),
    "ToggleLocalGizmo": path("M8 13 L16.5 10.5 M14.6 9.3 L16.5 10.5 L15.3 12.4", stroke=A)
        + path("M8 13 L3.5 8 M3.6 10.2 L3.5 8 L5.7 8.1", stroke=B)
        + path("M8 13 L10.5 3.5 M8.7 4.9 L10.5 3.5 L11.4 5.6"),
    "TogglePowerOfTwoGrid": rect(3, 3, 14, 14) + path("M5 3 V17 M9 3 V17 M3 5 H17 M3 9 H17", opacity="0.6"),
    "ToggleAbsoluteGridSnap": grid3() + path("M7.67 4.5 V10.8 M4.5 7.67 H10.8", stroke=A, width="1.8") + dot(7.67, 7.67, 2.0),

    # --- View toggles -----------------------------------------------------------
    "ToggleShowDimensions": path("M3 6 V14 M17 6 V14", ) + path("M3 10 H17 M5 8.3 L3 10 L5 11.7 M15 8.3 L17 10 L15 11.7", stroke=A),
    "ToggleWireframeOverlay": cube(stroke=B) + path("M10 10.8 L3.5 13.5 M10 10.8 L16.5 13.5 M10 10.8 V2.5", stroke=B, opacity="0.5"),
    "ToggleShadedUnlit": circle(10, 10, 7) + path("M10 3 A7 7 0 0 1 10 17 A3.5 7 0 0 0 10 3 Z", stroke=A, fill=A),

    # --- Grid -------------------------------------------------------------------
    "GridSmaller": rect(2.5, 2.5, 10, 10) + path("M5.83 2.5 V12.5 M9.17 2.5 V12.5 M2.5 5.83 H12.5 M2.5 9.17 H12.5", opacity="0.6") + path("M12.5 15.5 H18", stroke=A, width="2"),
    "GridLarger": rect(2.5, 2.5, 10, 10) + path("M7.5 2.5 V12.5 M2.5 7.5 H12.5", opacity="0.6") + path("M12.5 15.5 H18 M15.25 12.75 V18.25", stroke=A, width="2"),

    # --- Interactive tools ------------------------------------------------------
    "ToolBlockCreate": path("M8.5 5 L14 8 V14 L8.5 17.5 L3 14 V8 Z M3 8 L8.5 11 L14 8 M8.5 11 V17.5") + path("M15.5 2 V7 M13 4.5 H18", stroke=A, width="2"),
    "ToolLoopCut": cube() + path("M3.5 9.75 L10 13.5 L16.5 9.75", stroke=A, width="2"),
    "ToolKnifeCut": path("M3.5 16.5 L11 6.5 L13.5 9 Z", fill=W) + path("M12.2 7.8 L16.5 3.5", stroke=A, width="2.6"),
    "ToolClipPlane": cube("0.55") + path("M6.5 1.5 L13.5 5.5 V18.5 L6.5 14.5 Z", stroke=A, fill=A, opacity="0.85"),
    "ToolBevel": path("M3 17 V8 M8 3 H17") + path("M3 8 L8 3", stroke=A, width="2.2") + path("M3 17 H17 V3", opacity="0.35"),
    "ToolInset": rect(3, 3, 14, 14) + path("M3 3 L7 7 M17 3 L13 7 M3 17 L7 13 M17 17 L13 13", opacity="0.5") + rect(7, 7, 6, 6, stroke=A),
    "ActionExtrude": path("M7 12 H3 V17 H17 V12 H13") + path("M7 12 V5 H13 V12", stroke=A) + path("M8.3 9.2 L10 7.5 L11.7 9.2", stroke=A),

    # --- Mesh actions -----------------------------------------------------------
    "ActionConnect": path("M4 3 V17 M16 3 V17") + path("M4 10 H16", stroke=A, width="1.8") + dot(4, 10, 1.9) + dot(16, 10, 1.9),
    "ActionDissolve": rect(3, 3, 14, 14) + path("M10 3 V7 M10 13 V17", stroke=A, opacity="0.6") + path("M8 8 L12 12 M12 8 L8 12", stroke=A, width="1.8"),
    "ActionDelete": path("M4 6 H16 M8 6 V4 H12 V6 M5.5 6 L6.5 17 H13.5 L14.5 6 M8.5 9 V14 M11.5 9 V14"),
    "ActionFillHole": rect(3, 3, 14, 14) + rect(7, 7, 6, 6, stroke=A, fill=A),
    "ActionFill": path("M4 4 L16 5 L15 16 L5 15 Z", stroke="none", fill=A, opacity="0.35") + path("M4 4 L16 5 M5 15 L15 16", width="1.8") + path("M4 4 L5 15 M16 5 L15 16", stroke=A, width="1.6") + dot(4, 4, 1.7, W) + dot(16, 5, 1.7, W) + dot(5, 15, 1.7, W) + dot(15, 16, 1.7, W),
    "ActionBridge": rect(2.5, 6, 4, 8) + rect(13.5, 6, 4, 8) + path("M6.5 6 H13.5 M6.5 14 H13.5", stroke=A, width="1.8"),
    "ActionFlipNormals": path("M3 10 H17", width="2") + path("M7 10 V4 M5.3 5.7 L7 4 L8.7 5.7", opacity="0.5") + path("M13 10 V16 M11.3 14.3 L13 16 L14.7 14.3", stroke=A, width="1.8"),
    "ActionSubdivide": rect(3, 3, 14, 14) + path("M10 3 V17 M3 10 H17", stroke=A),
    "ActionWeldVertices": dot(4, 10, 1.8, W) + dot(16, 10, 1.8, W) + path("M6.5 10 H7.5 M13.5 10 H12.5") + dot(10, 10, 2.6),
    "ActionExtractFaces": rect(3, 8, 9, 9) + rect(9, 3, 8, 8, stroke=A, fill=A, fill_opacity="0.3"),
    "ActionDetachFaces": rect(3, 4, 6, 12) + rect(11.5, 4, 5.5, 12, stroke=A) + path("M9 8 H11.5 M9 12 H11.5", opacity="0.35"),
    "ActionMergeActors": path("M3 3 H12 V8 H17 V17 H8 V12 H3 Z", fill=W, opacity="0.3") + path("M3 3 H12 V8 H17 V17 H8 V12 H3 Z", stroke=A),
    "ActionSeparateIslands": rect(3, 3, 7, 7) + rect(10.5, 10.5, 6.5, 6.5, stroke=A) + path("M11.5 5 H15 V8.5", opacity="0.5"),
    "ActionMirrorX": path("M10 2 V18", stroke=B) + path("M8 5 L3 15 H8 Z") + path("M12 5 L17 15 H12 Z", stroke=A, fill=A, opacity="0.9"),

    # --- Material & UV ----------------------------------------------------------
    "ActionOpenFastTexture": rect(3, 3, 14, 14) + rect(3, 3, 7, 7, stroke="none", fill=W, opacity="0.3") + rect(10, 10, 7, 7, stroke="none", fill=W, opacity="0.3") + path("M6 7 L13 5.5 L14.5 12 L7.5 14 Z", stroke=A),
    "ActionApplyMaterial": rect(3.5, 3, 10, 4.5, stroke=A, fill=A) + path("M13.5 5.25 H16.5 V9.5 H10 V12") + rect(9, 12, 2, 5.5, fill=W),
    "ActionPickMaterial": path("M4 16 L5 13 L11.5 6.5 L13.5 8.5 L7 15 Z") + dot(14.7, 5.3, 2.4),
    "ActionUVPlanar": path("M10 11 L17 14.5 L10 18 L3 14.5 Z") + path("M6 2 V8 M4.6 6.6 L6 8 L7.4 6.6 M10 2 V8 M8.6 6.6 L10 8 L11.4 6.6 M14 2 V8 M12.6 6.6 L14 8 L15.4 6.6", stroke=A),
    "ActionUVSquare": path("M3 6 L15 3 L17 15 L5 17 Z", opacity="0.45") + rect(5, 5, 10, 10, stroke=A),
    "ActionUVFollowQuads": rect(3, 4, 4.5, 4.5) + rect(7.5, 4, 4.5, 4.5) + rect(12, 4, 4.5, 4.5) + rect(12, 8.5, 4.5, 4.5) + rect(12, 13, 4.5, 4.5) + path("M5 6.25 H14.25 V14.5 M12.9 13.2 L14.25 14.5 L15.6 13.2", stroke=A),
    "ActionUVConforming": path("M4 6 L10 3 L16 6 L17 13 L10 17 L3 13 Z") + path("M10 10 L4 6 M10 10 L10 3 M10 10 L16 6 M10 10 L17 13 M10 10 L10 17 M10 10 L3 13", stroke=A, width="1.1"),

    # --- Primitives -------------------------------------------------------------
    "SpawnBox": cube(),
    "SpawnCylinder": '<ellipse cx="10" cy="5.5" rx="6" ry="2.5"/>' + path("M4 5.5 V14.5 A6 2.5 0 0 0 16 14.5 V5.5"),
    "SpawnStairs": path("M3 17 V13 H7.5 V9 H12 V5 H17 V17 Z"),
    "SpawnWedge": path("M3 17 H17 V6 Z"),
    "SpawnArch": path("M3 17 V9 A7 7 0 0 1 17 9 V17 H13.5 V9.5 A3.5 3.5 0 0 0 6.5 9.5 V17 Z"),
    "SpawnSphere": circle(10, 10, 7) + '<ellipse cx="10" cy="10" rx="7" ry="2.6" opacity="0.5"/>' + '<ellipse cx="10" cy="10" rx="2.6" ry="7" opacity="0.5"/>',

    # --- Static mesh ------------------------------------------------------------
    "ActionConvertStaticMesh": rect(2, 6.5, 5.5, 7) + path("M8.7 10 H11.3 M10.2 8.8 L11.4 10 L10.2 11.2") + rect(12.5, 6.5, 5.5, 7, stroke=A) + path("M12.5 10 H18 M15.25 6.5 V13.5", stroke=A, width="1"),

    # --- Not commands: mode icon and panel tabs -----------------------------------
    "Mode": path("M3 6 H14 C14 8 15.5 9 17.5 9 V10.5 C14.5 10.5 12.5 11.5 12 13 V14 H14.5 V16.5 H5 V14 H7.5 V13 C7.5 11 6 9.5 3 9 Z", fill=W),
    "TabSmart": path("M11.5 2.5 L4.5 11 H9.5 L8.5 17.5 L15.5 9 H10.5 Z", fill=A, stroke=A),
    "TabCreate": path("M8.5 5 L14 8 V14 L8.5 17.5 L3 14 V8 Z M3 8 L8.5 11 L14 8 M8.5 11 V17.5") + path("M15.5 2 V7 M13 4.5 H18", stroke=A, width="2"),
    "TabTools": path("M3.5 16.5 L11 6.5 L13.5 9 Z", fill=W) + path("M12.2 7.8 L16.5 3.5", stroke=A, width="2.6"),
    "TabMesh": cube() + dot(10, 9.5, 2.0) + dot(3.5, 6, 1.6) + dot(16.5, 6, 1.6),
    "TabTexture": rect(3, 3, 14, 14) + rect(3, 3, 7, 7, stroke="none", fill=A) + rect(10, 10, 7, 7, stroke="none", fill=A),
    "Mouse": path("M6 7.5 A4 4 0 0 1 14 7.5 V12.5 A4 4 0 0 1 6 12.5 Z M10 3.5 V8.5 M6 8.5 H14"),
}


def main():
    out_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "Icons")
    os.makedirs(out_dir, exist_ok=True)
    for name, body in ICONS.items():
        with open(os.path.join(out_dir, name + ".svg"), "w", encoding="utf-8", newline="\n") as f:
            f.write(HEAD + GROUP + body + "</g></svg>\n")
    print("wrote %d icons to %s" % (len(ICONS), out_dir))


if __name__ == "__main__":
    main()
