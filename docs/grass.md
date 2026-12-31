# The grass

How the blades are drawn (src/render/grass.hlsl `vs_main`, src/render/grass_render.cpp "The cells that reach within the
draw distance"). Their colour and light: docs/own-frame/grass-colour.md. Where they grow: src/bake/grass.cpp (points,
about 3 a square yalm; the files are unchanged since GRS2).

- **Many thin blades round each point**: GrassTuft x `kBladesATuft` near the camera, spread 0.55 of a yalm round it, so
  the points don't show. Clumps (0.75 of a yalm) share a height and a lean; broad patches are thick or thin.
- **Thinner with distance, blade by blade**: `blades_kept` (whole to 8 yalms, then falling). The last blades kept
  shrink into the ground, the rest widen to hold the field's fullness. **The C++ has the same curve**: change both. A
  cell is drawn with as many as its nearest corner keeps, so a cell's edge never shows.
- **Fewer segments with distance** (4, 3, 2, 1), a draw's own: shade.w.
- **Out of the camera's sight** a cell is drawn with one blade a point: the point's wear and light are written by that
  blade's first vertex. Don't drop the draw, or paths stop wearing in behind the camera.
- **Light once a point** (`point_light`): the shadows' and lamps' lookups are most of a blade's cost, so the first vertex
  of the point keeps them in the memory (its first 12 bytes) for the others, a frame late. Nothing kept yet (a zone's
  first frame): every vertex looks them up. Tests that change the light must draw two frames.
- **Lit by how it faces**: the sun wrapped round the blade, through it from behind (a low sun ahead), a soft sheen, dark
  at the foot; the ground's shadow share stays what the ground loses.
- Short blades stand sheltered from the wind; wear, cuts, pushing, snow and the motion for FSR as before.

Pictures and timing: tests/zone_view.cpp ZONE_VIEW_GRASS (and _HEIGHT, _TUFT, _DISTANCE), ZONE_VIEW_WALK, ZONE_VIEW_WIND.

Tests: `grass_test.exe` runs whole; run_suites.py runs it as eight shares side by side (`part <k> <n>`), about 90 seconds in
place of ten minutes or more. A new section starts with `if (section("name"))` and a line in `kSectionSeconds`.
