# The sky as the game has it: clouds and the sun

Asked for by Alex 2026-12-31, from two pictures of Lower Jeuno at 18:13 in cloudy weather (the game's clouds and ours),
and one of a sunset there without a sun. Not installed without a separate OK.

## Clouds

**Why.** In cloudy weather after sunset HiFi XI's sky looked clear. Its game-like clouds (CloudStyle 0) took the sky's own
colour: by night 80 % of it, 4 % brighter, so there was nothing to see. The game lays sheets over the sky that have a grey
of their own. By day the cover was a guess for each weather (kWeatherFx), the same in every zone.

**The game's sheets.** `tools/bake_clouds.py` draws each zone and weather's cloud sheets along rays over the sky, as the
client does (texture x vertex colour x the element's colour by the hour, blended by alpha, in sort order), and writes
`data/worldfx-clouds.txt`: how much of the sky they hide high up and low down, how uneven, how mottled, and their grey at
each hour. 569 lines. At the median, 25 degrees up and higher: clouds 82 % hidden (76 % in Lower Jeuno), thunder 90 %,
wind 55 %, sunshine 36 % in patches, mist 25 % all over, fine weather 1 % (35 % low down). Most zones' rain and squalls
have no sheets: there, and wherever else the file has no line, the clouds stay as they were.

**What.** `clouds_as_the_game` (grass_render.cpp) puts the zone's line for the weather and hour into `weather_fx` (blended
through a change), and `cloud_march` (grass.hlsl) follows it: an even sheet hides its share of the whole sky, patches
theirs where our own clouds are, both in the game's grey, mottled by our noise (`sheet_mottle`) as much as the game's
texture is. Our veil and darker sky go under an overcast. The volumetric style (CloudStyle 1) is as it was. Without the
file in HiFi XI's folder: as before.

**To compare.** `python tools/cloud_scenes.py scenes`, `build\grass_test.exe clouds`, then `python tools/cloud_scenes.py
pictures <folder>`: the game's sheets, ours before and ours now through one camera, with figures.

## The sun

**Why.** The sun in the game is a wide soft glow with no disc (`suns`) and, on it, the first piece of its lens flare
(`lf01`..`lf03`): the bright core. HideFlare, on by default, left out the whole flare. With the sun low the glow is lost
in a sky nearly as bright as the screen goes.

**What.** Where HiFi XI records the flare (fxdraw.cpp) HideFlare drops its rings and the wash over the screen, and keeps
the pieces on the sun itself (`src/render/sun_core.hpp`). Low in the sky a small, stronger copy of the same picture sits
on it. It fades as the sun sets: the sea has no depth, so the game's visibility test alone would let it shine through.
Where the effects are left to the game, the whole flare is hidden as before. The moon's flare stays hidden.
