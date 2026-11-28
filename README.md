# Anvil

Hammer / Source 2 style level editor for Unreal Engine 5.7, as an editor mode plugin.

- Brushes are Static Mesh actors, edited in place: vertices, edges, faces (1 / 2 / 3, 4 = object).
- Extrude, inset, bevel, loop cut, knife, clip, fill (F), merge vertices (M), bridge, subdivide, mirror.
- Materials: drop onto faces, paint (Alt+RMB) / pick (Shift+RMB), recent palette, Fast Texture UV editor (Ctrl+G).
- The whole UI lives in the viewport: top bar, category rail on the left, quick strip at the bottom,
  every button with a tooltip (description + live shortcut).

Tests: `-run=AnvilSelfTest -nullrhi`, `-ExecCmds="Anvil.SmokeTest exit"`, `-ExecCmds="Anvil.UIShots"`.
Icons: `python Resources/make_icons.py`.
