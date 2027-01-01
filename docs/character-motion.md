# Character motion: design

Status: approved by Alex 2026-12-30. The solver, the ground and the wiring into the character path are built and tested
offline (branch dev-motion); installed, and working in the game (Alex, 2026-12-31); the weapon trail is built and tested offline, not seen in the game. The look was approved in the browser demo
(`research/motion-demo/index.html`), which is the reference for how everything below should feel.
Alex took swing retiming out the same day; it is under "Possible later".

Characters keep FFXI's own animations. HiFi XI adjusts the pose just before drawing it: feet stay on the ground, the
body has weight, the head leads, and tails and coat flaps follow through. In a fight the same holds during swings, which
keep the game's own timing.

## Why

FFXI's animations are good, but they play on rails. Feet slide and hang over slopes, and bodies start and stop without
weight. At today's resolution and frame rate that shows more than the models do.

## Goals

1. Feet grip the ground: at most two thirds of the game's sliding in every demo scene, and a visible fit on slopes.
2. In a fight, planted feet, eyes on the target and a chest that tilts toward it, with the game's own swings.
3. Every player race and every NPC that uses a player body, at close range.
4. Nothing but the picture changes: position, speed, timing, sounds and everything sent to the server stay the game's.
5. At most 0.5 ms of the game thread for 24 characters. This is a target; nothing has been measured.
6. The same motion at 30, 60 and 144 frames a second.

**Not in this design:** new animations, changed swing timing, monsters' own bodies, mounts and riders, weapon skills and
spells, faces, cloth the game already simulates, bodies pushing each other, new menu entries.

**It has failed if** a leg flattens or an ankle twists, a stop has extra steps in it, a foot pops, a character floats
or sinks, or a blade and its trail visibly come apart.

## What was checked

**One leg solver covers every body but the Tarutaru's.** Read from each race's skeleton and its walk and run
(`research/motion-demo/races.py`):

| Body | Knee | Foot bones (attachment slots 9 and 8) |
|---|---|---|
| Hume M and F, Elvaan M and F, Mithra, Galka | two hinges on one axis, up to 72 and 64 degrees | 37/31, 17/11, 15/9, 9/15, 9/15, 17/10 |
| Tarutaru | one hinge, up to 104 degrees; the thigh joint isn't a hinge | 82/77 |

Bone numbers differ for every race, so legs are found by walking up from slots 8 and 9, never by fixed numbers. Which
of the two slots is the left foot also differs.

**The walkable ground is the ground you see.** 2,500 points each on level and sloped ground in six zones
(`research/motion-demo/ground.py`): Lower Jeuno, Southern San d'Oria, Metalworks, West Ronfaure, Valkurm Dunes and
Gusgen Mines. The middle and the 90th percentile gap were both 0.0 cm. In Lower Jeuno, 3% of level points were more
than 5 cm off. Up to 4% of level points in the two towns had no drawn ground near them. So feet use the collision
mesh, which `src/bake/collision` already reads.

**The game listens to its own feet.** Footstep sounds come from slots 8 and 9 changing height (manual 7.7.1). Moving
the feet in the game's own bones could drop or double footsteps.

**A weapon trail doesn't follow the blade.** It is a recorded path (manual, type 0x54). The timing stays the game's,
but the blade moves with the corrected body: a little from the chest and the lean, more where the hips lower on a slope.
HiFi XI draws the trail itself (`record_trail`, `src/game/fxdraw.cpp`), so it is moved by as much as the hand was: each
sample of the trail once, by the hand's move in the frame the sample was new. The game shortens every sample's blade in
place each frame (`01C260`), so new ones are told by how far the ring's head went on, not by where they are.

## Approaches

**A. Correct a copy of the bones after the game has posed them (chosen).** Only the copy HiFi XI draws is changed, so
sounds, effects and targeting still read the game's bones, and no new patch goes into the game.
The price: something attached to a hand or foot by the game can sit slightly off, by as much as the correction moved it.

**B. Write the corrected bones back into the game.** Effects would follow exactly, but footsteps are read from the same
bones, and the game doesn't pose every character every frame, so corrections could pile up.

**C. Replace the animations with new ones.** The largest possible change, but it needs thousands of motions for every
race and weapon, and it would stop looking like FFXI.

## How it works

Once per character and frame, on the game's thread:

1. **The game poses the character**, swings included, as today.
2. `charmodel` copies the bones into the frame, as today.
3. **`motion::adjust`** (new) changes that copy, in this order: body, feet, chest and head, loose parts.
4. Everything HiFi XI draws from the copy follows by itself: the mesh, its shadows, FSR's motion, en-spells and the
   sword in the hand.
5. **Cloth meshes** (banners, some gear) are simulated against the bones. `step_cloth` already sets the pointer to
   them, so it gets the corrected bones, in the 4 x 4 form the game expects.

If anything is missing or a number isn't finite, the character is drawn exactly as the game posed it.

### Body

- Lean into a change of speed, up to 15 degrees, 40% as strong when stopping.
- **It has weight** (Alex, 2026-12-31: the hard stop is "kind of uncanny"). The game takes an actor from 5 yalms a second to
  none in one frame. The body drawn follows the actor's place on a spring, up to 29 cm behind it in a run, so at a stop it is
  still coming: it slows over about 0.3 s and comes to rest where the actor stands, not past it. The feet land where
  they'll stand and the body comes over them. Starting is eased the same way. Only what's drawn: the actor's place, the
  camera and everything sent stay the game's. None on a mount. `options::weight` off is the demo's motion.
  Braking she leans back a third as much, and her hips aren't pushed forward under it (Alex: "like a hip thrust").
- **Stopped on stairs** the feet go to the step the actor stands on, and the body to that height at once. They used to go to
  the nearest place that was level, often the step below, and the body sank after them a third of a second later.
  Close to an edge (7 cm) and not square to it, a foot moved along itself can't always get there: it went to the step below
  and the body hovered, then sank (Alex, 2026-12-31: "the annoying float and drop"). The whole stance moves onto the step
  then, both feet and the body, the shortest way (21 cm at most for the Mithra, up to 44 for others; a wide stance is drawn in).
- **The game stands her at the next step's height early** (Alex, 2026-12-31: going up she "hovers and drops"). It moves a
  character as a ball of half a yalm, which is on a 25 cm step as soon as it touches the edge, up to 43 cm before she's
  over it, and where steps are narrow (a curved stair's inside) on the one after that. Between edges it falls a little and
  is lifted again, and all of it stops with the movement: she can stand at any height between. So all of the motion is
  worked out from the floor that's under her (`perch_of`), and the name over her head can stand up to two steps higher
  than she does. What her height along the steps jumps by is made up over the next tenths (`give_up`).
  Tests must place the root as the ball is, not on the floor under it. 1,200 stops on Lower Jeuno's curved stairs: 1 ends
  in the air (35 before), 21 go up and down by over 5 cm, 8 at most (63, 17).
- The hips trail a little and drop up to 5 cm at the hardest push.
- The body's turn is eased. **To check in game first:** how fast the game itself turns a character. The demo used
  720 degrees a second on both sides, which was a guess. If the game already eases it, this part is left out.

### Feet

- A foot that is down stays where it landed. It lets go when it is more than 26 cm out of place or the animation lifts
  it.
- Steps are lengthened to match the real speed. The amount is worked out for each motion from its own stride. The
  demo's 25% and 39% are the Mithra's.
- On a stop, each foot decides once: near its place it stays, otherwise it goes straight there. No extra settling steps.
  The stop is taken from the movement playing, as the game lets others glide on for a while after they stop walking.
- **Turning on the spot** the feet step round after the body: once the turn is over each foot put down more than 20
  degrees ago takes one small step to its place, one foot at a time; in a long turn every 50 degrees. Before, they stayed
  up to 26 cm out for good, which left the legs crossed (Alex, 2026-12-31).
- **After a tap of movement** (under 0.6 s) the feet close up under the body the same way, one step each at most. After a
  real run the rule above holds.
- The hips lower so both feet reach, between 42 cm down and 14 cm up for the Mithra, scaled by leg length for others.
- On ground steeper than 25 degrees (all of it from 32) the hips go further down for a planted foot ahead of the body
  that its leg can't reach, and faster once the character stands. The demo had no ground that steep.
- Knees bend only on the game's own hinges, within the range the race's own motions use.
- **Ankles stay within 15 degrees of the animation on uneven ground and 24 degrees elsewhere.** This is the fix Alex
  asked for.

### Head and chest

- The head, neck and chest share a turn toward where she is going, or toward the game's own look target
  (actor +0x848), and stay level when the body leans.
- The game's own small head turn is already in the pose. The correction is measured from the pose, so the two don't
  add up.
- In a fight the eyes stay on the target through the swing, and during a swing the chest tilts up to 15 degrees toward
  its height. Whether a swing is playing is read from the game's motion queue. With no known target there is no aiming.

### Loose parts

Tail, coat flaps and loose hair are chains of the game's own bones on springs, kept out of the legs and the ground.
The chains are listed per race in one table.

The witch hat's bending tip in the demo used joints the game doesn't have, made for that one hat. It is left out.

### What the hands hold

The game hangs a weapon from the torso (attachment slots 0x70-0x7D) and, while it's out, puts it on the hand's place
(0x7F the main hand, 0x7E the off hand). Corrected each by its own way, blade and hand came apart, up to 10 cm on level
ground and 34 on a hill. After the correction whatever the game had on a grip goes on the corrected grip.

**`/hifi weapon` (Alex, 2026-12-31)** carries yours drawn while you aren't fighting. It does what the game's own rule does
(actor +0x87E and +0x888: what the items in each hand hang from), in HiFi XI's copy of your bones only. Nothing of the
game's is written, so there's no battle music, nobody else sees it, and engaging plays the game's drawing with its lock.
Sitting, resting, fishing, riding and emotes are left as the game has them. What neither hand holds stays put
away as it was before: the armed motions have a crossbow whole again at the ground, on bones of its own that are none of the item slots (the
Mithra's 89 to 93), and it came up through it at each stride. It's off again at the next start.

**It's drawn and put away as in the game** (Alex, 2026-12-31): by the game's own motions for the weapon, 1.2 s, which the
file's own schedulers name ("in N" draws, "outN" puts away, N the item's info byte 4 at actor +0x87C; two weapons "in1N"
and "ot1N", the main one's for both hands). Most carry the weapon from the hip to the hand themselves; one they don't
changes places where the game plays its sound. Turned round halfway it goes back the way it came. On the move the legs
stay the run's. Its sound is the weapon's own ("sinr", "sotr": a 3D chunk in each weapon's file), at the moment the file
says, played by the game itself (its 0CE480 finds it among what you wear, its 0382C0 plays it), quieter with the camera's
distance. Without such a motion the stance fades in.

**With it she stands and moves as in a fight** (Alex, 2026-12-31; `src/motion/stance`). The motions are the game's, out of
the player's own files: a race has a set for each weapon type (actor +0x87B), and others for a weapon in each hand
(+0x8B5; the client's tables at 35D754 and 35D7C4). A set's stance (`btl0`, `btl1`) replaces the idle whole. Its walks
and runs (`wlk1`, `run1`, `mvl1`, ...) are upper bodies made to the unarmed ones' legs, frame for frame, so they go over
the game's at the frame it's at, with the weight it blends them by. A quarter second in and out. The set is read on a
thread of its own. While the game itself has the weapon out (+0x83C) nothing is laid over its pose.

**Feet step into a new stance** of the pose's own, here or in a real fight: one at a time, when it has moved a foot's place
by more than 4 cm. They used to stay up to 20 cm off it.

## Which characters

- Player bodies only: seven skeletons (male and female Tarutaru share one), recognised by the skeleton itself.
- Everything within 25 yalms of the camera, fading to the game's pose at 35, at most 24 characters, you first and then
  the nearest. With more than 24 about, the distance they fade out at comes in to where the 25th stands. One pushed out
  by nearer ones keeps its place until it has faded out (a fifth of a second), and the newcomer waits for it, so nobody
  jumps and there are never more than 24 to work out (25 for a moment when you come into view yourself).
- **Left to the game**, with a short fade: riding, sitting, lying down, fishing, crafting, cutscenes, and anything not
  on the walkable ground, such as ships, lifts and jumps. The sign of that last one is feet more than 35 cm from the
  ground found under them, measured to the slope they stand on: a fight's wide stance on a 40 degree hill has a foot nearly
  40 cm from where level ground would be.
- **What isn't in use** (a gun in a sword fight) the game puts 10-20 cm under the ground on bones of the torso's own, where a
  hillside shows it. It's shrunk to nothing while it's there (Alex, 2026-12-31).
- Loose parts and the head keep working where only the feet have to stop. A rider's body stays the game's too: the mount
  is drawn as the game has it, and a body leaning or turning by itself comes off the saddle.
- Someone first seen in full run has no known speed until the next frame: nothing leans until then.
- A bow or a crossbow nobody is using lies at the feet, on bones of its own (`body::ranged` and the four after it). Most of
  the game's motions shrink it there, but ten of the Mithra's fourteen fighting runs, the Elvaan woman's and a few others
  don't, so it stuck out of the ground in a real fight. `put_ranged_away` shrinks it while it's within 0.15 of its rest
  place, for everyone whose motion is corrected; in use it's never nearer than 0.37.
- Bones the game shrinks to nothing (hair and ears under a hat) stay so, and the rest is corrected all the same.
- An emote or a weapon skill keeps its own head too.
- A run that gets nowhere (against a wall) has the animation's own feet after a tenth of a second.

## Where it goes in the code

| Part | Change |
|---|---|
| `src/motion/` (new) | the solver: plain functions on bones, ground and time, with no game or graphics code, so it runs in tests |
| `src/motion/bodies` (new) | per race: legs, knee kind, spine, chains, limits |
| `src/motion/ground` (new) | the zone's walkable triangles in 4-yalm cells, read on a worker thread; height and slope at a point |
| `src/game/charmodel` | calls `adjust` after `gather`, before the bones are published; cloth gets the corrected bones |
| `src/game/fxdraw` | the trail moved with the corrected hand |
| `src/chars/charoptions` | `[chars] motion`, on by default |
| `tests/motion_test` (new) | below |

- **State** per character: where each foot is held, and the springs. It is keyed by actor and skeleton, and dropped on
  zoning, after 2 seconds unseen, or on a jump of more than 3 yalms.
- **Time:** real time, in steps of at most 1/120 second, at most 8 a frame. A longer gap resets the springs.
- **Zone lines:** the ground belongs to one zone. A new zone drops it at once, so nobody stands on the old one.
- **Skipped poses:** the game poses distant characters every second or fourth frame (`[0x48E6C00]`). Corrections always
  start from the game's bones, so on those frames nothing is applied twice.
- **Memory:** the largest zone checked (Gusgen Mines) has about 284,000 walkable triangles. Target at most 8 MB, as the game is a 32-bit
  program.
- **While the ground loads**, feet are left to the game and then faded in.
- **Two draws in one frame** (a character turning see-through) use the same result.

The work starts from `dev-shine` in a branch and folder of its own, so the installed build stays as it is.

## Settings

On by default, with no slider and no menu entry. `/hifi nativechars motion [on|off]` turns it off for comparing.
`/hifi status` says how many characters are adjusted, whether the ground is loaded and what it costs.

## Milestones

Each ends with something to look at. Nothing is installed without Alex's word.

1. **The solver, offline.** The demo's movement scenes through the real code, for all seven bodies, as side-by-side
   clips like the demo. The Tarutaru's knee and the per-race tables are settled here.
2. **The ground, offline.** Real slopes and stairs from real zones, with memory and time measured.
3. **In game, movement.** On Phoenix: running, stopping, stairs, a crowded town, zoning. The turning speed is checked
   here.
4. **In game, fighting.** Feet, eyes, chest and the trail during the game's swings. Then the release decision.

## Tests

- Off, or for any body not listed: the bones are bit for bit the game's.
- The solver against the demo's own numbers for the same input, for the Mithra, within 1 cm and 1 degree.
- For every race and scene: sliding, knee range, ankle limit, longest edge stretch and settling time after a stop.
- 30, 60 and 144 frames a second end in the same pose within 1 cm.
- No ground, no target, a teleport, a bad number, a zone change in the middle of a step.
- Existing character tests pass unchanged with it off.

## Risks

- **Phoenix.** It sends nothing and changes nothing in the game's memory beyond what HiFi XI does today, but whether the server allows it is for Alex to judge, as
  with the rest of HiFi XI.
- **Other players' movement** arrives in steps from the server. Feet held to the ground could make that more visible.
  Milestone 3 looks for it.
- **The tail** still whips on hard turns in the demo. It gets calmer springs in milestone 1.
- **Circling a target** still slides more than running does. It may stay the weakest part.

## My calls, for Alex to check

- On by default, no menu entry.
- Player bodies only; monsters later, if at all.
- The witch hat's bending tip is left out.
- The demo's smoother blend between standing, walking and running is left out too: it would mean changing the game's
  own animation state.

## Possible later: swing retiming

The demo's slower gather, faster cut and short bite on the hit. Nothing above needs redoing to add it, but it needs:

- a patch where the game samples its motions (manual 1.3.2, `01B040`), read but not tried;
- the moment of the hit for every race and weapon (38 to 41 ticks for the Mithra's sword);
- the weapon trail retimed to match (`record_trail`, `src/game/fxdraw.cpp`).

## Possible later: monsters

A random 14,000 of the game's files held 191 different skeletons with a walk or run
(`research/motion-demo/monsters.py`). 118 have marked feet and a leg that bends on a hinge, so the same solver could
probably find their legs by itself. 37 have no usable feet marked, and 36 have legs that need a closer look. Limits, tails
and four-legged walking would still have to be worked out and looked at, by body type rather than model by model.
