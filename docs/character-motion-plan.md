# Character motion: implementation plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Player characters plant their feet, carry their weight, lead with the head and let tails and flaps follow,
standing, moving and fighting.

**Architecture:** After the game has posed a character, `charmodel` copies its bones into HiFi XI's frame. A new module,
`src/motion`, changes that copy before it is published. The solver has no game or graphics code, so it runs offline
against the approved demo. The ground comes from the zone's collision mesh, read on a worker thread.

**Tech stack:** C++20 (tests C++20 too), 32-bit, MSVC; Python with numpy for the exports; the demo page (three.js) for
looking at results.

**Spec:** [character-motion.md](character-motion.md), approved by Alex 2026-12-30.

**Status:** nothing built.

## Global constraints

- Only HiFi XI's copy of the bones changes. Nothing is written to the game's memory that HiFi XI doesn't write today.
- Swing timing stays the game's. No retiming, no new patch in the game's code.
- With `[chars] motion` off, or for a body not listed, the bones are bit for bit the game's.
- Ankles stay within 15 degrees of the animation on uneven ground, 24 elsewhere. Knees bend only on the game's hinges.
- On a stop each foot decides once. No extra settling steps.
- Full strength within 25 yalms of the camera, none at 35, at most 24 characters, the player first.
- At most 0.5 ms of the game thread for 24 characters. At most 8 MB for the ground.
- Real time, in steps of at most 1/120 s, at most 8 a frame.
- On by default, no slider, no menu entry. `/hifi nativechars motion [on|off]`.
- The demo's hat tip and its smoother blend between motions are not built.
- `research/motion-demo/data*.js` and everything dumped from it hold Square Enix data: never committed or published.
- Nothing is installed, pushed or released without Alex's word.
- Commit messages end with the attribution line in force in the session.

## Review focus

Inputs the spec implies but doesn't spell out, most likely first. Each has a test in the task named.

1. **A character whose bones are scaled** (children, large NPCs): scale kept, reach measured with it. Task 3.
2. **An emote or other whole-body motion while "standing"** (`/dance`, `/kneel`): the feet are the game's. Task 7.
3. **Two floors above each other** (bridges, Jeuno, a balcony): the foot takes the floor she stands on. Task 6.
4. **The zone number lags after a zone line:** no foot goes to the old zone's ground. Tasks 6 and 7.
5. **A new character at an old one's address:** no springs or held feet carried over. Task 7.

## Refinements of the design

- **What a character is doing is read from actor +0x7D8,** the game's own name for the movement playing (manual 1.3.4).
  Feet are adjusted only for `idl`, `wlk`, `run`, `btl`, `mvl`, `mvr` and `mvb`. Sitting, chairs, fishing, resting,
  jumping and death have other names. Riding is told by the linked actor at +0x768.
- **Emotes** start on top without changing that name, so the newest whole-body motion's name in the queue is read too.
- **The demo page is the viewer** for the real solver's output. No second viewer is written.
- **The tail of the Galka** (bones 18-23) gets the springs too. The demo had only the Mithra's.

## Files

| File | Responsibility |
|---|---|
| `src/motion/skeleton.*` (new) | parents, rest pose and attachment slots from an Sk2 chunk |
| `src/motion/bodies.*` (new) | the seven bodies: legs, spine, chains, limits |
| `src/motion/solver.*` (new) | `adjust`: body, feet, head and chest, loose parts; the state per character |
| `src/motion/ground.*` (new) | the zone's walkable triangles; height and slope at a point |
| `src/game/motionfeed.*` (new) | reads actors, picks who is adjusted, keeps the states, calls the solver |
| `src/game/charmodel.*` | the call after `gather`; cloth stepped with the corrected bones |
| `src/game/fxdraw.cpp` | weapon trails moved with the hand |
| `src/chars/charoptions.hpp`, `src/plugin/main.cpp` | the option, the command, the status line |
| `build.cmd`, `tools/build_tests.cmd` | `MOTION` sources; the test blocks `motion` and `motionplay` |
| `tests/motion_test.cpp`, `tests/motion_play.cpp` (new) | the tests; the player that writes clips |
| `../research/motion-demo/` | the golden dump, the seven bodies' exports, the clip viewer |
| `../research/ffxi-re/notes-motion.md` (new) | what Task 1 reads |

**Building one test:** `cmd //c ".\build.cmd quick"`, then `cmd //c ".\tools\build_tests.cmd motion"`.
**Running it:** `build\motion_test.exe`.

---

## Milestone 1: the solver, offline

### Task 1: What still has to be read, and the golden data

**Files:** create `../research/ffxi-re/notes-motion.md`; modify `../research/motion-demo/check.js`,
`export_motion.py`; create `../research/motion-demo/save.py`.

**Produces:**
- `notes-motion.md`: the four answers below, each with its address and byte pattern
- `build/test/motion_golden_<scene>.bin`: u32 bones, u32 steps, then per 1/120 s step: time, root xyz, yaw, velocity
  xyz, moving 0-1, swing weight 0-1, look target xyz and its valid flag, the pose before the upgrade (12 floats a bone),
  the pose after it (12 floats a bone)

- [ ] **Step 1: Branch and commit the documents.** From dev-shine f2bc50a, in a worktree of its own at
  `C:\code\LSB\hifixi-motion`, branch `dev-motion`. Copy in and commit `docs/character-motion.md` and
  `docs/character-motion-plan.md`.

- [ ] **Step 2: Read four things in the dump** with `../research/ffxi-re/tools/pol1.py dis`, and write them down:
  1. Where the seven motion queues start inside the player at instance node +0x24 (`01A420`, `01B040`), so the newest
     element of layers 0 and 1 and its motion's name (+0x34, a slot whose resource has its name at +0x20) can be read.
  2. The actor's heading as the pose uses it (the matrix `02A140` hands to `0347D0`).
  3. Which actor a weapon trail belongs to: the field of CYyAfterImage that `01BA98` takes its matrix from.
  4. That actor +0x8C is the distance to the camera, and what +0x854 holds when there is no look target.

  A fact that can't be found is written as not found. Then: 1 missing = no emote check, and the chest doesn't tilt;
  2 missing = yaw from bone 0 less its rest rotation; 3 missing = trails stay the game's; 4 missing = distance from the
  frame's camera.

- [ ] **Step 3: Add `dump(scene)` to `check.js`,** posting the bytes above to `save.py`, a local server on 127.0.0.1:8773
  that writes them to `hifixi-motion/build/test`. The hat is left out (`hatQ` unused), and swings use the game's own
  timing (`swingStep`'s first branch) and the game's 16-tick blend on both sides.

- [ ] **Step 4: Dump all seven scenes.** Expected: `duel` is 8.7 s x 120 = 1,044 steps of 108 bones; no value is NaN.

- [ ] **Step 5: Make `export_motion.py` take a race** (`hume_m`, `hume_f`, `elvaan_m`, `elvaan_f`, `taru`, `mithra`,
  `galka`; base files 7072, 10248, 13424, 16600, 19776, 23176, 26352) and write `data_<race>.js`, with the same gear
  slots, sword and motion families. Each prints 7 legs-and-arms families found, none missing.

- [ ] **Step 6: Commit** the documents in `hifixi-motion`. (`research/` isn't a repository.)

### Task 2: Skeletons and bodies

**Files:** create `src/motion/skeleton.hpp`, `.cpp`, `src/motion/bodies.hpp`, `.cpp`, `tests/motion_test.cpp`; modify
`build.cmd`, `tools/build_tests.cmd`.

**Produces** (namespace `hifi::motion`):

```cpp
struct skeleton { uint32_t bones; uint8_t parent[128]; float rest_q[128][4], rest_t[128][3]; int16_t slot[128]; };
bool read_skeleton(const uint8_t *sk2, size_t size, skeleton &out); // the chunk's data; false when it isn't one
struct leg { uint8_t hip, knee[2], knees, ankle, toe; float length; }; // knees: hinges, 2 or 1 (then knee[0])
enum class part : uint8_t { tail, cloth, hair };
struct chain { part kind; uint8_t bone[8], count; float tip, stiff, drag, gravity, radius, limit_deg, push; };
struct body { const char *name; leg legs[2]; uint8_t pelvis, chest, neck, head; float knee_max; chain chains[8]; uint32_t chain_count; };
bool find_body(const skeleton &s, body &out); // false: not a player body
```

- [ ] **Step 1: Write the failing tests,** reading the seven skeletons from the installed game:

  | Body | Bones | Toes (slots 9, 8) | Hinges | Head, neck (slots 3, 7) |
  |---|---|---|---|---|
  | Hume M | 94 | 37, 31 | 2 | 51, 50 |
  | Hume F | 97 | 17, 11 | 2 | 29, 28 |
  | Elvaan M | 99 | 15, 9 | 2 | 29, 28 |
  | Elvaan F | 99 | 9, 15 | 2 | 56, 55 |
  | Tarutaru | 93 | 82, 77 | 1 | 6, 5 |
  | Mithra | 108 | 9, 15 | 2 | 39, 38 |
  | Galka | 107 | 17, 10 | 2 | 39, 38 |

  And: the Mithra's first leg is hip 5, knees 6 and 7, ankle 8, toe 9; the Tarutaru's is hip 79, knee 80, ankle 81, toe
  82; `legs[0].length` of the Mithra is 0.834 within 0.002 (hip to ankle); an orc's skeleton (ROM/148/92.DAT) and one cut
  short at 100 bytes give false.

- [ ] **Step 2: Run.** Expected: it doesn't build, `read_skeleton` missing.

- [ ] **Step 3: Implement.** Layout: `Skeleton` in `chars.py`, and `races.py` for the slots. A body is recognised by
  bone count and both toe bones together, since two bodies have 99 bones. Legs are walked up from the toe.

- [ ] **Step 4: Fill the chains.** The Mithra's are the demo's `CHAINS`, with its numbers. The Galka's tail is bones
  18-23 with the Mithra tail's numbers. For the others, list the bones that `idl2` and `run2` of the race's motion files
  drive, and look at each in the demo page before adding it. A body without any has `chain_count` 0.

- [ ] **Step 5: Run.** Expected: every line `ok`, exit code 0.

- [ ] **Step 6: Commit** "Motion: the seven player bodies".

### Task 3: Body and feet

**Files:** create `src/motion/solver.hpp`, `.cpp`; modify `tests/motion_test.cpp`.

**Consumes:** `skeleton`, `body`. **Produces:**

```cpp
using bone = chars::bone;
struct surface { virtual bool at(const float p[3], float &height, float normal[3]) const = 0; }; // y down; the floor at p
struct input {
	const skeleton *sk; const body *b; const bone *pose;   // the game's bones, world space
	float root[3], yaw, velocity[3];                       // yalms a second
	float moving, swing;                                   // 0..1: how much a walk or run, a swing, has the body
	bool fighting, feet;                                   // feet: may be planted
	float stride;                                          // how much longer her steps get; below 0: measured
	bool look; float target[3];
	const surface *ground;                                 // null: feet left alone
	float weight; double dt;                               // 0..1; seconds since the last call
};
struct options { bool body = true, feet = true, head = true, loose = true; };
struct state { /* springs, held feet, tips */ };
bool adjust(state &s, const input &in, const options &o, bone *out); // false: out is the pose, unchanged
```

- [ ] **Step 1: Write the failing tests:**

  - **golden:** `run`, `rocks`, `hill`, `duel`, `moving` with `body` and `feet`: every leg, pelvis and chest bone within
    1 cm and 1 degree of the demo's at every step. (Dump these with the demo's Head and Tail buttons off.)
  - **the measured stride** on `run` settles within 0.05 of the demo's 0.25, and on `moving` of its 0.39
  - **stairs:** not compared, as the demo knew its steps in advance. Measured instead: the whole foot on one step while
    planted, sliding at most two thirds of the game's.
  - **ankles:** the furthest from the game's own is at most 15.5 degrees on `rocks` and `hill`, 24.5 elsewhere.
  - **knees:** each hinge between 0 and `knee_max`, no turn about any other axis above 0.5 degrees.
  - **stops:** no foot travels again after its one decision; still within 0.40 s, on stairs 0.60 s.
  - **bones keep their lengths** and their scale: within 0.1 mm of the pose's. Again with every bone scaled 0.7 and 1.4
    (review focus 1), where feet still reach the ground within 1 cm.
  - **weight 0:** `out` equals `pose` bit for bit. Weight 0.5: halfway, within 1 mm.
  - **a NaN** in the pose, the root, the velocity or from the ground: returns false, `out` is the pose, and the next good
    call works.
  - **30, 60 and 144 calls a second** end `run` and `rocks` within 1 cm of each other.
  - **dt 0:** the same result as the call before. **dt 0.5, or a jump over 3 yalms:** the state starts afresh.

- [ ] **Step 2: Run.** Expected: it doesn't build, `adjust` missing.

- [ ] **Step 3: Implement `adjust` for body and feet,** from the demo's `upgrade` and `feet`, with these changes:
  - a bone's rows are split into rotation and scale first, and put together again at the end
  - the stride's lengthening is `speed / (stride of the motion) - 1`, held between 0 and 0.5, with the stride read from
    the pose while a foot is down. The golden tests hand in the demo's `STRIDE` numbers instead
  - hip limits -0.42 and +0.14 times `length / 0.834`
  - with one hinge the whole bend goes to `knee[0]`
  - standing on a step: heel and toe are looked up apart; when they differ by more than 6 cm, the foot moves along itself,
    at most 15 cm, to where both are on the same level
  - a foot with no ground under it, or ground more than 35 cm from the feet's height, isn't planted; its share fades over
    0.2 s

- [ ] **Step 4: Run.** Expected: every line `ok`.

- [ ] **Step 5: Commit** "Motion: weight and planted feet".

### Task 4: Head, chest and loose parts

**Files:** modify `src/motion/solver.cpp`, `src/motion/bodies.cpp`, `tests/motion_test.cpp`.

- [ ] **Step 1: Write the failing tests:**

  - **golden:** all scenes but `stairs`, everything on: head, neck, chest within 1 cm and 1 degree; chain bones within
    2 cm (with the demo's own spring numbers in a copy of the body)
  - **fighting and swinging:** the chest tilts toward the target's height, at most 15 degrees; with `swing` 0, none
  - **no target:** no aiming, the head leads the way she goes
  - **a target behind her:** the head stops at 88 degrees and doesn't flip sides while it moves from 170 to 190
  - **the game's own look** already in the pose: the head ends on the target, not past it
  - **the tail** with the shipped numbers: at most 12 yalms a second in every scene (the demo reached 20)
  - no chain bone goes below the ground or into a leg's capsule by more than 1 cm

- [ ] **Step 2: Run.** Expected: the new lines FAIL.

- [ ] **Step 3: Implement** from the demo's `upgrade`, `fight` and `loose`. The head's turn is measured from where the pose
  already faces, in both cases. Make the tail calmer by raising its drag and lowering its push until the test holds.

- [ ] **Step 4: Run.** Expected: every line `ok`.

- [ ] **Step 5: Time it:** 24 characters, 1,000 frames at 60 and at 30 a second, all scenes mixed, printed by
  `motion_test`. Expected: the middle frame at most 0.4 ms at 60, leaving room for the ground and the game reads.

- [ ] **Step 6: Commit** "Motion: head, chest and loose parts".

### Task 5: All seven bodies, side by side

**Files:** create `tests/motion_play.cpp`; modify `../research/motion-demo/index.html`, `tools/build_tests.cmd`.

**Produces:** `motion_play.exe <golden-style file in> <file out>`: runs `adjust` over a scene and writes the result.

- [ ] **Step 1: Let the page show clips.** `?race=<name>&clip=<file>` loads that race's data and draws the clip's bones on
  the right, in place of the page's own upgrade. The left side stays as it is.

- [ ] **Step 2: Make the clips:** seven bodies, seven scenes, one process each, side by side.

- [ ] **Step 3: Measure every clip** with the page's checks. Limits: sliding at most two thirds of the game's; ankles 15
  and 24 degrees; the longest edge stretched at most twice the game's own worst and 16 cm at most; no error in the
  console.

- [ ] **Step 4: Look at the legs close up,** 12 pictures a clip, for every body. The demo's flattened legs passed every
  full-body picture. The Tarutaru and the Galka first.

- [ ] **Step 5: Show Alex the page. Stop for their answer.** Put what they change into the design.

- [ ] **Step 6: Commit** "Motion: every body checked".

---

## Milestone 2: the ground, offline

### Task 6: The zone's walkable ground

**Files:** create `src/motion/ground.hpp`, `.cpp`; modify `tests/motion_test.cpp`, `tests/motion_play.cpp`.

**Consumes:** `bake::collision::read_zone`, `open`, `each`; `surface`. **Produces:**

```cpp
class ground : public surface {
public:
	void want(uint32_t zone);        // the game's thread; another zone: the old one is dropped at once
	uint32_t zone() const;           // the zone ready now, 0 none
	bool at(const float p[3], float &height, float normal[3]) const override;
	size_t bytes() const;
	std::string status() const;
	void stop();                     // joins the worker
};
```

- [ ] **Step 1: Write the failing tests:**

  - Lower Jeuno (245), Southern San d'Oria (230), Metalworks (237), West Ronfaure (100), Valkurm Dunes (103), Gusgen Mines
    (196): 1,000 points each on triangles chosen as `ground.py` does; height within 1 mm, normal pointing up
  - at most 8 MB each and 12 MB at the worst while loading; the time printed
  - two floors 2.5 yalms apart: asked at each floor's height, that floor (review focus 3)
  - a point 0.5 yalms above a floor finds it, one 3 yalms above finds nothing
  - water (terrain 8 and 9) and triangles steeper than 45 degrees aren't ground
  - `want(245)`, `want(230)` at once: only 230 is ever ready; after `want(0)`, `at` is false in the same call (review
    focus 4)
  - zone 1000 and up (Mog House) and a zone with no file: never ready, no error, nothing retried
  - NaN and far outside the zone: false
  - `stop()` during loading returns within a second

- [ ] **Step 2: Run.** Expected: it doesn't build, `ground` missing.

- [ ] **Step 3: Implement.** 4-yalm cells, corners shared and kept as floats, triangle lists per cell, built on the
  worker and swapped in whole. The lookup takes the floor nearest to the asked height within 1 yalm up and 2 down.

- [ ] **Step 4: Run.** Expected: every line `ok`.

- [ ] **Step 5: Clips on real ground:** the Mithra, the Tarutaru and the Galka on stairs and a ramp in Lower Jeuno, stairs in
  Metalworks and slopes in West Ronfaure. `motion_play` takes `zone x z yaw` for the start, and the page draws the
  triangles around it. Measure and look as in Task 5.

- [ ] **Step 6: Time it** again with the ground in, 24 characters. Expected: at most 0.45 ms.

- [ ] **Step 7: Show Alex the clips, memory and time. Stop for their answer.**

- [ ] **Step 8: Commit** "Motion: the zone's own ground".

---

## Milestone 3: in game, movement

### Task 7: Wired into the character path

**Files:** create `src/game/motionfeed.hpp`, `.cpp`; modify `src/game/charmodel.cpp`, `.hpp`,
`src/chars/charoptions.hpp`, `src/plugin/main.cpp`, `build.cmd`, `tools/build_tests.cmd`, `tests/charmodel_test.cpp`.

**Produces** (namespace `hifi::game::motionfeed`):

```cpp
void set_on(bool on);
void begin(uint32_t seq, uint32_t zone);  // at the walk's begin: the clock, the ground, who is adjusted
// One model's first skeleton: the bones corrected in place; false: left as they are
bool apply(uintptr_t actor, uintptr_t node, uintptr_t sk2, chars::bone *bones, uint32_t count, uint32_t seq);
std::string status();
void stop();
```

- [ ] **Step 1: Write the failing tests** in `charmodel_test.cpp`, with a stand-in actor carrying the fields from
  `notes-motion.md`:

  - off: the published bones are the game's, bit for bit; every existing check passes unchanged
  - on, a Mithra `idl` on made-up sloped ground: her feet move, the game's own palette is untouched
  - an orc, a 9-bone held item, a second skeleton in the same model: unchanged
  - `si1`, `ci1`, `fh1`, `rx1`, `cor`, `jmp` at +0x7D8, or +0x768 set: feet the game's after 0.2 s, head and loose parts
    still on except for `cor`
  - `idl` with a whole-body motion `dan0` newest in layer 0: feet the game's (review focus 2)
  - the same actor from the walk and the flush in one frame: the same bones, the state moved on once
  - an address used again with another skeleton handle, or unseen for 2 s: a fresh state (review focus 5)
  - 30 characters: 24 adjusted, the player among them however far, the nearest first; at 30 yalms half weight
  - the zone changing from 230 to 245: no foot moved until 245 is ready (review focus 4)
  - an actor whose memory can't be read: unchanged, counted, nothing thrown
  - cloth: `step_cloth` sees the corrected bones, 16 floats each and aligned to 16 bytes, and the game's pointer is put
    back, also when the step faults

- [ ] **Step 2: Run** `build\charmodel_test.exe` and `build\cloth_test.exe`. Expected: the new lines FAIL, the old ones pass.

- [ ] **Step 3: Implement.** `apply` is called in `on_model` right after `gather`, on `r.instance[0]`. All reads of the
  actor are under SEH. The clock is `steady_clock`, read once a walk. Velocity is the change of actor +0x678 over real
  time, smoothed over 0.1 s for everyone but the player. `moving` and `swing` go up and down over 16 and 12 ticks, as the
  game's own blends do. A swing is a newest motion named `at?` or `am?` in layer 0 or 1. The zone is `feed::zone()`, and 0
  while `feed::in()` is false, never the party's.

- [ ] **Step 4: Add the option.** `kMotionByDefault = true`, `[chars] motion`, `/hifi nativechars motion [on|off]`,
  followed in `follow_nativechars`. `/hifi status` gets one line: on or off, characters adjusted, zone ready and its
  memory, the middle and worst cost of the last 300 frames, faults.

- [ ] **Step 5: Run every suite.** `cmd //c ".\build.cmd"`, then `python -I tests\run_suites.py`. Expected: 0 failed.

- [ ] **Step 6: Commit** "Motion in the plugin: on by default, /hifi nativechars motion".

### Task 8: Alex plays with it, movement

- [ ] **Step 1: Review the branch** against the design with a fresh reviewer, fix what's real, run every suite again.

- [ ] **Step 2: Stage** `build/motion-install/` with `install_motion.ps1` and `restore_motion.ps1`, made as
  `build/shine-install` has them: hash checked, backup kept, refuses while the game runs. Dry run on a copy of the folder.
  Check that restore gives back the same bytes.

- [ ] **Step 3: Ask Alex before installing. Stop for their answer.**

- [ ] **Step 4: Alex plays on Phoenix,** comparing with `/hifi nativechars motion`:

  | Try | Should be |
  |---|---|
  | Run, turn, stop | weight, no extra steps |
  | Stairs and a hillside, stopping halfway | both feet down, ankles natural |
  | Turn on the spot and at a run | no lag behind the controls |
  | A crowded town | others don't jitter, no foot pops |
  | A ship, a lift, a bridge | nobody sinks or floats |
  | Sit, fish, ride, `/dance` | as the game has them |
  | Zone, Mog House, cutscene, first person | nothing odd |

- [ ] **Step 5: Settle the turn.** If the game turns her smoothly already, take out the eased turn (`yawS` in the demo).

- [ ] **Step 6: Read the status line and the log:** cost at most 0.5 ms in the crowd, faults 0.

- [ ] **Step 7: Write what they saw into the design,** fix, and repeat from Step 1 until they're happy.

---

## Milestone 4: in game, fighting

### Task 9: The weapon trail moves with the hand

**Files:** modify `src/game/motionfeed.*`, `src/game/fxdraw.cpp`, `tests/fx_test.cpp`.

**Produces:** `bool motionfeed::hand_move(uintptr_t actor, float rows[12])`: the main hand (slot 0x7F) from the game's
place to the corrected one this frame; false when the actor isn't adjusted.

- [ ] **Step 1: Write the failing tests:**

  - no correction: the recorded vertices are bit for bit today's
  - the hand 20 cm lower: the newest sample 20 cm lower; samples recorded before keep the move they had when new
  - the ring wrapping past 80, a trail object used again for another swing, two fighters at once
  - an owner that can't be read, or is gone: the trail as the game has it

- [ ] **Step 2: Run** `build\fx_test.exe`. Expected: the new lines FAIL.

- [ ] **Step 3: Implement** in `record_trail`: the move is stored per trail and ring slot when a sample first appears, and
  applied to its tip and base. If Task 1 didn't find the owner, skip this task and tell Alex.

- [ ] **Step 4: Run** it and every suite. Expected: 0 failed.

- [ ] **Step 5: Commit** "Motion: weapon trails follow the corrected hand".

### Task 10: Alex fights with it

- [ ] **Step 1: Stage and dry run** as in Task 8, and **ask before installing. Stop for their answer.**

- [ ] **Step 2: Alex fights on Phoenix:**

  | Try | Should be |
  |---|---|
  | One target, flat ground | feet planted, eyes on it, swings timed as always |
  | Uphill and downhill, a tall and a small target | the chest tilts, no strange twist |
  | Circling, backing away | feet no worse than the game's |
  | Sword, great weapon, hand to hand, two weapons, bow | nothing odd in the arms |
  | A weapon skill, a spell, being hit | as the game has them |
  | The trail | on the blade |
  | A party fight | cost at most 0.5 ms |

- [ ] **Step 3: Write what they saw into the design and `README.md`,** and fix what's wrong.

- [ ] **Step 4: Ask whether to keep it on, change it or put it back.** Merging, pushing and releasing are Alex's decision,
  separately.
