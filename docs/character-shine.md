# Character shine: design

Status: approved by Alex 2026-12-30; milestones 1 to 3 built on dev-shine (from dev-pack 15e00a3), not installed. What
changed from the approved text while building is written into it, marked (built).

Metal armour and weapons mirror their surroundings and catch the sun and the lamps. Everything else about a character
stays as it is.

## Why

Characters are what players look at most, and metal gear is painted to look shiny but doesn't react to anything. The
offline test of 2026-12-30 made the difference easy to see on armour, where bounced light had been hard to see.

FFXI's own data says which parts are shiny. HiFi XI already reads it, but uses it only for a very faint sun highlight
(`kSpec` 0.08, `src/chars/chardraw.cpp:99`). So nothing is guessed from colour, which is what put metal on skin in the
detail maps of November.

## Goals

1. Shiny parts mirror the place the character stands in: sky outdoors, dark stone and lamps indoors.
2. The sun and the lamps make glints on them, and a shadow takes the glint away.
3. Skin, cloth, hair and leather are pixel-identical to v0.69.
4. At most 0.4 ms of GPU time at 2560x1440 on the 4070 Ti, everything counted. This is a target, not a measurement.
5. Works on any card HiFi XI runs on: no ray tracing, no helper process.

**Not in this design:** wet stone, polished floors or any other scenery; characters mirrored in each other or in the
ground; shine for gear the game doesn't mark; new menu settings.

**It has failed if** a face or cloth looks metallic, armour flickers or pops while walking or zoning, armour glows in
the dark, or white armour turns grey.

## What the game's data gives us

A model is drawn in groups of triangles, each with a texture and a material of 11 dwords
(`research/ffxi-re/notes-characters.md`, "Materials").

| Data | Meaning | Use here |
|---|---|---|
| dword 10, a float, not 0 | this group is shiny | the only switch: `flags & 1`, already set at `chardraw.cpp:1940` |
| dword 9, a float | how strong, 20 to 128 | the group's strength |
| the texture's alpha | varies the shine within the group | the mask, `saturate(2 * alpha)` |

Surveyed 2026-12-30: Elvaan male and Mithra, looks 0-255 for armour and 0-511 for main-hand weapons, both races counted
together.

| Slot | Models with shiny triangles | Average mask |
|---|---|---|
| Head | 135 of 418 (32%) | 0.89 |
| Body | 169 of 512 (33%) | 0.85 |
| Hands | 45 of 497 (9%) | 0.89 |
| Legs | 39 of 512 (8%) | 0.81 |
| Feet | 35 of 498 (7%) | 0.83 |
| Main hand | 383 of 1,014 (38%) | 0.83 |

What that means for the design:

- **The group is the real switch; the alpha only shades it.** The mask is rarely low inside a shiny group. Skin stays
  matt because it is in other groups. That holds for the armour in the test pictures; milestone 1 checks it for the rest.
- **Some weapons shine all over.** 28% of the shiny weapon groups have a full, flat mask, and 41 of 193 Elvaan weapon
  models are shiny on every triangle, grip included. The texel's brightness therefore also limits the shine, so a dark
  leather grip mirrors less than the blade.
- **Mixed sets stay mixed.** Koenig's plates are marked and its white boots aren't. We follow the game.
- **137 Elvaan weapons end with a shiny material that no triangle uses.** It is the last command before the end marker,
  so it's leftover data. They stay matt.
- Most strengths lie between 30 and 100. The three sets in the test (Koenig, Adaman, hauberk) are 60 to 70.

The texture pack needs no change. It keeps the alpha, with plain averaged mip levels for the mask kinds
(`docs/texture-pack/format.md`, "alpha_kind").

## Approaches

**A. A small image of the surroundings, looked up in the character pass (chosen).** The renderer keeps a low-resolution
cube map of the zone around the player. Shiny pixels look up what lies in the direction they mirror.
Cheap per pixel, steady in motion, and it works for what is off screen, which is most of what convex armour mirrors.
It is taken from one place, so for characters far from the player it is only roughly right.

**B. Walking the reflection through the picture on screen.** This is what cost most of the test's 1.2 to 1.5 ms. It can
only mirror what is on screen, breaks at the edges and needs a copy of the picture. Compared with A alone on the armour
scene, 7,778 pixels differed visibly, against 70,928 that the shine itself changed, and the two pictures look the same
at normal size. It earns its cost on floors, not on armour.

**C. The game's own method: a fixed shine image.** Nearly free, but it is the same everywhere: armour would mirror
daylight in a cave. The game's image is almost black apart from one face.

**D. Ray tracing in a 64-bit helper.** Exact, but needs a ray tracing card and a second process for a blurred result.

## How it looks

For each pixel of a shiny group, per-pixel lighting only:

1. **Metal amount** = mask x strength, where strength = dword 9 / 64, held between 0.15 and 1.6 (built: 0.3 before; the
   faintest, 10 to 25, are leather and a suit's silk). Past 1 the metal is sharper, not brighter (built: brighter burnt
   dark steel white).
2. **Colour of the reflection** = the texel's own hue, brighter for brighter texels: gold mirrors gold, steel grey.
   `hue x lerp(0.55, 1.0, brightness)`.
3. **Sharpness**: roughness from 0.34 on dark texels to 0.17 on bright ones, choosing the cube's blur level.
4. **Reflection** = the cube in the mirrored direction x the colour x the usual rise toward grazing angles.
5. **Glints** from the sun and the lamps, sharper and brighter than now, each through the shadow the pixel already
   looks up (`ss_sun_seen`, the lamps' cubes). They replace today's highlight on shiny groups. Matt groups keep theirs.
6. **The painted light gives way**: down to half of it where the metal is strongest, so plates don't end up too bright.
7. The reflection is laid on so that it can't pass white, then fogged with the rest.

Three places the game marks aren't metal and stay matte (built; Alex, from the look book): the Mithra's tail tip under
the Eisenbrust, the cloth top of the Fighter's Lorica, the Noble's Tunic's hood (`src/chars/shine.hpp`, `kMatt`: a box
on the texture, as they share it with real plates).

## The surroundings cube

- **Size:** 6 faces of 128 x 128, half-float, 6 blur levels. Two of them, about 2.1 MB in all, an unblurred one
  the sides are drawn into, and one small depth.
- **Where:** 1.4 yalms above the player's feet (the feed's `me`, `src/game/feed.cpp`). If the player isn't known, the
  camera. The place is fixed for a whole set of six faces, so the faces always match.
- **What is drawn:** the zone's own meshes from their placements, without characters, effects or water. Colour,
  texture, vertex colour, ambient, sun with its shadow, and the lamps' glow. The empty part is the sky from the
  weather record's gradient (`grass_render.hpp`, `weather::sky_colors`). The sun's disc is left out: the glint is the
  sun. That sky is mirrored halfway paler than the game draws it (built, `kSkyCalm`): its violet blue overhead turned
  white plates purple.
- **How:** a third pipeline in `zone_shadow` beside the depth and ground ones. The class already lists the placements
  seen through a cube face and already has a lit colour pass, the grass's ground map. The new pixel shader drops that
  pass's facing-up rule and adds the shadow and lamp look-ups.
- **When:** one face a frame, at the world's end, where World FX draws the lamps' cubes. Characters read what earlier
  frames finished, as they do with the shadow maps. After the sixth face the set is blurred, then faded in over the
  old one in a quarter of a second.
- **How often:** a new set starts when the player has moved 2 yalms, the zone's light has changed visibly, or 5 seconds
  have passed. Otherwise nothing is drawn.
- **Zone change:** both cubes stop being read at once, so the old zone never shows in armour. They are kept, not
  released: lists on the way may still read their views (built).
- **No cube yet** (the first frames in a zone, a zone the native renderer doesn't have, a failed allocation): a plain
  gradient takes its place, sky colour from above, 0.4 of the ambient at the sides, half that below. Shine never turns
  black or disappears.

## Where it goes in the code

| Part | Change |
|---|---|
| `src/zone/zoneshadow` | the colour pipeline for a cube face |
| `src/render/surroundings` (new) | owns the two cubes, chooses place and time, draws, blurs, fades; one hook for the zone's drawing, as `set_floor_source` has |
| `src/backend/backend` | calls it at the world's end, after World FX (built: World FX skips its lamp cubes where there are no lamps); its own line in `/hifi gpu` |
| `src/chars/cache` | `kReserved` from 4 to 8: the two cubes' views side by side in the characters' heap, two such pairs used in turn |
| `src/chars/chardraw` | a tenth root parameter, a table of 2 at t8-t9; the shine shader; dword 9 passed with the draw |
| `src/chars/charinject` | hands the pass the cubes, their fade and the fallback's colours |
| `docs/d3d12/descriptors.md`, `barriers.md` | the new table and the cubes' states, in the same commit |

It must work with these:

- **See-through characters** use the same shader into their private target, so the shine fades with the body.
- **Detail maps** (off by default): on a shiny group the game's mask replaces the guessed metal. On others nothing
  changes.
- **The texture pack's relief** bends the reflection as it bends the light, at a quarter of its strength, or the plates
  look crumpled.
- **The light split:** only the sun's glint counts as the sun's share; the reflection doesn't.
- **En-spells, overlays, shadows and cloth** don't change.
- **Per-vertex lighting** (`[chars] perpixel` off): no shine, as today.
- **GPU safety:** every index into a root view stays clamped, and an unready cube is a valid empty texture behind a
  branch, never an empty slot. Releases follow the +2 rule (`docs/d3d12/sync.md`).

## What it costs (measured 2026-12-30)

4070 Ti, 2560x1440, zone_view, 200 to 400 frames each, the middle one:

| Scene | Characters without | With | A side of the surroundings | The last side and the blur |
|---|---|---|---|---|
| Three in armour, Lower Jeuno | 0.209 ms | 0.212 ms | 0.038 ms | 0.100 ms |
| Under trees, East Ronfaure | 0.148 ms | 0.151 ms | 0.058 ms | 0.123 ms |
| One filling the screen, day | 0.305 ms | 0.313 ms | 0.038 ms | 0.100 ms |
| The same by night, lamps | 0.473 ms | 0.509 ms | 0.038 ms | 0.131 ms |

At most 0.17 ms in any frame, and only 6 frames in 5 seconds draw a side while standing still. A crowd isn't in it.

## Settings

On by default, with no slider and no menu entry. `/hifi nativechars shine [on|off]` and `[chars] shine` turn it off, for
comparing and in case of trouble. `/hifi status` says whether the cube is ready, where it was taken and how old it is.

## Milestones

Each ends with something to look at, and none is installed without Alex's word.

1. **Look book, offline.** Every shiny head, body and weapon of two races drawn with only its shiny groups lit up, as
   contact sheets. Checks that nothing marked is skin or cloth. If some is, it goes on a short exception list by
   texture name.
2. **The shader, offline.** Shine in the character pass with the fallback gradient only. zone_view pictures of the
   test's scenes, plus weapons and gear with strengths 20, 40, 100 and 128.
3. **The cube, offline.** zone_view with the real cube: Lower Jeuno by day and at night, Chateau d'Oraguille, East
   Ronfaure under trees, a cave. GPU time measured with nothing else on the card.
4. **In game.** Alex walks, turns, zones and sits in a crowded town with it. Then the release decision.

## Tests

- `charinject_test`: with shine on, every pixel outside shiny groups is identical to shine off; with shine off, the
  whole picture is identical to today's.
- The same with the texture pack on, see-through, detail maps on and per-vertex lighting.
- The cube: face directions and seams (a zone of six coloured walls), the zone change drops it, the fallback before the
  first set, a player standing still draws no faces between refreshes.
- The debug layer and GPU-based validation: 0 messages, including a cube released while a frame is still using it.
- A black surrounding and a dark night give no light from nowhere.

## Risks

- **Flicker while walking.** The cube steps every 2 yalms. The fade should hide it. If it doesn't, the reflection
  direction can be corrected for the character's distance from the cube's centre.
- **Cost of a face.** One face can see much of a zone, and that hasn't been measured. If it is too much: faces of 64,
  then a shorter drawing distance.
- **Characters far from the player** mirror the player's surroundings: someone in the sun, seen from a cave, mirrors
  the cave. Acceptable at that distance, since the reflections are small.
- **Taste.** White plates like Koenig's turn a little greyer as they become metal. The "painted light gives way" value
  decides how much, and milestone 2 is where Alex judges it.

## My calls, for Alex to check

- Gear the game doesn't mark stays matt, even where it looks like metal.
- On by default, no menu entry.
- No screen-traced reflections on characters.
- The player's surroundings serve every character in view.
- 128-pixel faces, a new set every 2 yalms or 5 seconds.
