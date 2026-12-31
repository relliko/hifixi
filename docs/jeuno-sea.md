# The sea round Jeuno

Approved by Alex 2026-12-31 from offline pictures ("A": the sea melts into the sky). Not installed without a separate OK.

**Why.** Upper and Lower Jeuno showed the game's flat sea: HiFi XI makes its water from a zone's collision, which has no
sea there. And in all three districts the game's sheets stop about 900 yalms out, an edge the game's fog hid and a raised
draw distance shows as a hard line.

**What.** In Upper Jeuno, Lower Jeuno and Port Jeuno one open sea is drawn with World FX's water shader at the height of
the game's own sheets (244: 25.70, 245: 17.50, 246: 15.00), out to 19,000 yalms with its rim
lifted to the camera's height (so it ends at the horizon itself), and fades with distance into the sky's
colour at the horizon (1 - exp(-(d / 2200)^1.3); near the city next to nothing). The game's sheets there (lows, 2low,
lowc) are hidden while it's drawn. "The sea to the horizon" and "Water" off bring the game's sea back.

**Not in it.** Ru'Lude Gardens (clouds lie under it, no sea); other zones; the distant land; the city's own fog.

**Approaches.**
- *The engine makes the surface itself* (chosen): a table of three heights (src/render/open_sea.hpp). No zone files change,
  so nothing is made again on a player's PC.
- *The bake makes it*: the sea bake needs the zone's water file, which Upper Jeuno hasn't; every install would need its
  files made again, and the Python oracle changed with it, for the same picture.
- *Fog brought closer*: hides the edge, and undoes the draw distance.
