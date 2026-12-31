# Character shine: implementation plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Armour and weapons the game marks as shiny mirror their surroundings and catch the sun and lamps.

**Architecture:** The character pass gets a shine path for shiny groups. It looks up a small cube map of the zone around
the player, which a new module, `surroundings`, draws one face a frame at the world's end through the zone's existing
off-screen drawing. Until a cube is ready, a plain sky gradient stands in.

**Tech stack:** C++20 and HLSL 5.0, Direct3D 12, 32-bit; tests on WARP with the debug layer; Python with numpy and PIL
for the look book.

**Spec:** [character-shine.md](character-shine.md), approved by Alex 2026-12-30.

**Status:** nothing built.

## Global constraints

- Shiny means material dword 10 is not 0. Nothing is guessed from colour.
- Skin, cloth, hair and leather are pixel-identical to v0.69. With shine off, the whole picture is.
- At most 0.4 ms of GPU time at 2560x1440 on the 4070 Ti, everything counted.
- No ray tracing, no helper process, no screen-traced reflections, no menu entry, no slider.
- On by default. `[chars] shine` and `/hifi nativechars shine [on|off]` turn it off. Per-pixel lighting only.
- Not in scope: wet stone, floors, other scenery.
- Before any GPU code, read `docs/d3d12/` (sync, barriers, descriptors) and fix a page in the commit that changes what
  it says.
- Every index into a root view is clamped. Every bound descriptor is valid, a null view if need be.
- Nothing is installed, pushed or released without Alex's word.
- Commit messages end with the attribution line in force in the session.

## Review focus

Inputs the spec implies but doesn't spell out, most likely first. Each has a test in the task named.

1. **No sun, weather or player known** (login screen, Mog House): plain gradient, no black armour, no NaN. Task 3.
2. **A zone change while a set is half drawn:** the old zone never shows. Task 6.
3. **A cave or a dark night:** armour is no brighter than what surrounds it. Tasks 3 and 7.
4. **A broken strength in a material** (NaN, negative, huge): treated as 1, or held in range. Task 2.
5. **The device or the characters' heap made again:** the cubes' views are written again. Task 7.

## Refinements of the design

- **The two cubes are made once per device and never replaced.** A zone change marks them "not ready". Releasing them
  would mean rewriting descriptors that a queued list may still read.
- **The backend calls `surroundings`, right after `worldfx::on_world_end`,** not World FX itself. World FX's lamp cube
  code is skipped when a zone has no lamps, and `surroundings` must run anyway.
- **It measures its own GPU time** and adds its line to `/hifi gpu`.
- **A third, unblurred cube** takes the faces as they are drawn; blurring reads it and writes a finished one.

## Files

| File | Responsibility |
|---|---|
| `tools/shine_lookbook.py` (new) | contact sheets of every shiny look |
| `src/chars/shine.hpp` (new, header only) | a group's strength; the exception list; the shine's HLSL |
| `src/chars/os2.*` | `group::matt`, from the exception list |
| `src/chars/chardraw.*` | constants, the tenth root parameter, the shine path |
| `src/chars/charinject.*` | takes the option, the gradient and the cubes; writes their views |
| `src/chars/cache.hpp` | `kReserved` 4 to 6 |
| `src/chars/charoptions.hpp` | `kShineByDefault = true` |
| `src/zone/zoneshadow.*` | one cube face of the zone in colour |
| `src/zone/inject.*` | hook for that; the last pass's environment |
| `src/render/surroundings.*` (new) | when and where to draw, the cubes, the blur, the fade, GPU time |
| `src/render/worldfx_core.*` | hands out the current weather |
| `src/game/feed.*` | hands out the player's position |
| `src/backend/backend.cpp`, `src/plugin/main.cpp` | the call each frame; the option, command and status |
| `tests/surroundings_test.cpp` (new), `tests/charinject_test.cpp`, `tests/zone_view.cpp` | tests and pictures |

**Building one test:** `cmd //c ".\build.cmd quick"`, then `cmd //c ".\tools\build_tests.cmd charinject"`. Task 4 adds
`zoneview` and Task 5 `surroundings` to `tools\build_tests.cmd`.
**Running the character test:** `build\charinject_test.exe build\test\chars_pose.bin`.

---

## Milestone 1: the look book

### Task 1: Contact sheets and the exception list

**Files:** create `tools/shine_lookbook.py`, `src/chars/shine.hpp`; modify `src/chars/os2.hpp`, `os2.cpp`; test
`tests/charmodel_test.cpp`.

**Produces:**
- `bool hifi::chars::shine::listed(const uint8_t name[16], const char (*list)[17], size_t count)`
- `bool hifi::chars::shine::excluded(const uint8_t name[16])`: `listed` with the real list
- `bool os2::group::matt = false`, set by `os2::decode`

- [ ] **Step 1: Branch and commit the documents.** From dev-pack 15e00a3, in a worktree of its own:
  branch `dev-shine`; commit `docs/character-shine.md` and `docs/character-shine-plan.md`.

- [ ] **Step 2: Write `tools/shine_lookbook.py <out folder>`.** It uses `chars.read_chunks`, `chars.Mesh`,
  `chars.pose`, `chars.skin` and `chartex.Tex` from `../research/ffxi-re/tools`. For Elvaan male (base 13424) and Mithra
  (23176): heads (+40), bodies (+296), hands (+552), legs (+808), feet (+1064), each 0-255, and main hand (+1320) 0-511.
  Each model with shiny triangles gets one cell: left as textured, right the same in grey with shiny texels in magenta,
  as strong as `min(1, alpha / 128)`. Label: slot, look, strengths, texture names. Sheets of 6 x 8 cells, one set per
  slot and race. It runs 8 processes at once.

- [ ] **Step 3: Check it against the survey.** Its printed totals must be head 135, body 169, hands 45, legs 39, feet 35
  and main hand 383, both races together. Another number means its reader is wrong.

- [ ] **Step 4: Look at every sheet.** List each texture name whose shiny part is skin, cloth, hair or leather, with its
  sheet and cell. Show Alex the sheets and the list. **Stop for his answer.**

- [ ] **Step 5: Write the failing test** in `charmodel_test.cpp`:

```cpp
const char list[1][17] = { "tim     testmatt" };
check(shine::listed((const uint8_t *)"tim     testmatt", list, 1), "a listed texture is matt");
check(shine::listed((const uint8_t *)"\1\2\3\4    testmatt", list, 1), "found by its last 12 characters");
check(!shine::listed((const uint8_t *)"tim     hf_axe1_", list, 1), "another isn't");
check(!shine::listed((const uint8_t *)"tim     testmatt", nullptr, 0), "an empty list lists nothing");
```

  The first 4 bytes don't count because the game overwrites them with an address once it has drawn the mesh (`0x8001`).

- [ ] **Step 6: Implement.** `listed` compares bytes 4-15. The real list holds the names Alex agreed to; it may be empty. `decode` sets `matt` on each group from its texture's name.

- [ ] **Step 7: Build and run `charmodel_test` and `charinject_test`.** Expected: exit code 0.

- [ ] **Step 8: Commit** "Shine: the look book, and the textures left matt".

---

## Milestone 2: the shine, with the plain gradient

### Task 2: Strength and the switch, nothing drawn differently

**Files:** modify `src/chars/shine.hpp`, `chardraw.*`, `charinject.*`, `charoptions.hpp`; test `tests/charinject_test.cpp`.

**Consumes:** `os2::group::matt`.

**Produces:**
- `float shine::strength(const os2::group &g)`: 0 when the group has no material, dword 10 is 0 or it is matt; else
  `clamp(dword 9 / 64, 0.3, 1.6)`; 1 when dword 9 is not finite or not above 0
- in `src/chars/shine.hpp`, namespace `hifi::chars` (`surroundings` fills it too), with a member `shine_look shine` in
  `char_options`:

```cpp
struct shine_look
{
	bool on = false;
	float sky[3] = {}, side[3] = {}; // the plain gradient: from above, from the side (below: half the side's)
	uint32_t ready = 0;              // cubes to read: 0 none, 1 the front, 2 both (fading)
	uint32_t front = 0;              // which of the two views is the front
	float fade = 1.0f;               // the front's share while ready is 2
};
```

- `void inject::set_shine(const shine_look &look)`
- draw constant 10, `float shine_strength`; `Num32BitValues` 9 to 10
- frame constants after `camera`: `float4 shine` (x on, y fade, z ready, w front), `float4 shine_sky`,
  `float4 shine_side`

- [ ] **Step 1: Write the failing tests.** `strength` for dword 9 = 64, 20, 128, 200, NaN, -5, 1e30 gives 1, 0.3125,
  1.6, 1.6, 1, 1, 1.6; for dword 10 = 0, a matt group and no material it gives 0.

- [ ] **Step 2: Add the picture test's groundwork.** The Mithra is read from bytes the test holds, so patch one mesh's
  materials before decoding: dword 10 = 1.0, dword 9 = 64.0. Find its pixels by drawing once without that mesh; the
  pixels that change are the *shiny set*. Check that it has more than 500 pixels.

- [ ] **Step 3: Write the test** "shine off: the picture byte for byte as without `set_shine`", per pixel and per vertex.

- [ ] **Step 4: Run.** Expected: compile errors for the missing names.

- [ ] **Step 5: Implement** the function, the constants and the plumbing. The shader doesn't use them yet.
  `static_assert(sizeof(gpu_constants) == 192)`. `flags & 1` stays as it is, because it also decides the alpha test.

- [ ] **Step 6: Run.** Expected: all pass, debug layer 0 messages.

- [ ] **Step 7: Commit** "Shine: strength and switch, nothing drawn yet".

### Task 3: The shine itself

**Files:** modify `src/chars/shine.hpp` (`kHlsl`), `chardraw.cpp`, `src/render/sun_shadows.hpp` (`sl_glint`); test
`tests/charinject_test.cpp`.

**Consumes:** the constants of Task 2.

**Produces:** HLSL `float3 shine_around(float3 r, float rough)`, which Task 7 extends; `float3 sl_glint(float3 P,
float3 n, float3 ng, float3 v, float3 f0, float rough, bool self)`.

- [ ] **Step 1: Write the failing tests,** per pixel, on the patched Mithra, with `sky` (0.6, 0.7, 0.9) and `side`
  (0.4, 0.4, 0.4):

  - every pixel outside the shiny set is identical to shine off
  - over 80% of the shiny set differs by more than 3 of 255
  - strength 128 changes the shiny set more than 64 does, and 20 less
  - with the sun's shadow over everything, the brightest shiny pixel is darker than in the sun
  - a lamp 1.5 yalms in front brightens the shiny set; the same lamp behind a cube that hides it doesn't
  - no sun, `sky` and `side` all 0: no shiny pixel brighter than with shine off (review focus 3)
  - sun unknown, camera known, gradient set: every shiny pixel is finite, and on average not darker than half of shine
    off (review focus 1)
  - camera unknown: identical to shine off
  - per vertex: identical to shine off
  - see-through at alpha 0x40: the shiny set changes, by less than on the opaque Mithra
  - detail maps on: the shiny set is the same as with them off

- [ ] **Step 2: Run.** Expected: "over 80%" fails and the identity checks pass.

- [ ] **Step 3: Implement the shine.** These values are the approved look; the tests don't pin them, so use them exactly.

```hlsl
// t the texel, rgb the matt colour as drawn, n the lit facing, ng the mesh's own, v toward the camera, mask saturate(2 * t.a)
float3 shine_env(float3 f0, float rough, float nv) // (how much of the surroundings comes back)
{
	const float4 r = rough * float4(-1, -0.0275, -0.572, 0.022) + float4(1, 0.0425, 1.04, -0.04);
	const float a = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
	return f0 * (-1.04 * a + r.z) + (1.04 * a + r.w);
}
float3 shine_glint(float3 n, float3 v, float3 l, float3 f0, float rough)
{
	const float3 h = normalize(v + l);
	const float nl = saturate(dot(n, l)), nh = saturate(dot(n, h)), nv = max(dot(n, v), 0.05);
	const float a = max(rough * rough, 0.02), a2 = a * a, q = nh * nh * (a2 - 1) + 1;
	const float3 f = f0 + (max(1 - rough, f0) - f0) * pow(1 - saturate(dot(v, h)), 5);
	return f * (a2 / (3.14159 * q * q)) * (0.5 / lerp(2 * nl * nv, nl + nv, a)) * nl;
}
```

  In `shade`, where `flags & 1`, `shine_strength > 0`, `shine.x > 0`, `options.x > 0` and `camera.w > 0`:

  1. `amount = mask * shine_strength`, `m = saturate(amount)`
  2. `c = saturate(2 * t.rgb)`, `top = max(c.r, c.g, c.b, 0.05)`, `l = luma(c)`
  3. `f0 = lerp(0.02, saturate(c / top) * lerp(0.55, 1.0, l), m)`
  4. `rough = lerp(0.8, lerp(0.34, 0.17, saturate(l * 1.4)), m)`
  5. the facing: `normalize(lerp(ng, n, 0.25))` where the pack's relief is used, else `ng`
  6. `add = shine_around(reflect(-v, facing), rough) * shine_env(f0, rough, nv)`
  7. sun: `shine_glint` with roughness at least 0.18, times the sun's colour and `in_sun`; none when its direction is
     unknown. Lamps: `sl_glint` with roughness at least 0.12. Together `spec`; `add += spec / (1 + 0.6 * luma(spec))`
  8. `add *= 1.15 * max(1, amount)`
  9. `keep = lerp(1, 0.5, saturate(1.2 * max(f0.r, f0.g, f0.b)))`
  10. `rgb = 1 - (1 - saturate(rgb * keep)) * (1 - saturate(add))`, before the lamps' glow and the fog
  11. the light split's share: only the sun's glint counts as the sun's

  `char_spec` is skipped there, and so are the detail map's metal and cavity. `shine_around` for now is the gradient:
  `side` to `sky` by how far `r` points up (the world's y is down), `side` to `side * 0.5` by how far down.
  `sl_glint` walks the lamps as `sl_glow` does, with the same reach, cube fade and `sl_blocked`, and gives
  `shine_glint` x colour x k x k x 2.2.

- [ ] **Step 4: Run.** Expected: all pass, plain and with `CHARS_PERPIXEL=1`, `CHARS_DETAIL=1` and `ZONE_GPU=1`.

- [ ] **Step 5: Run `grass_test`, `zoneinject_test` and `worldfx_core_test`,** which share `sun_shadows.hpp`.
  Expected: exit code 0.

- [ ] **Step 6: Commit** "Shine: marked metal mirrors a plain sky and catches the sun and lamps".

### Task 4: Pictures for Alex

**Files:** modify `tests/zone_view.cpp`, `tools/build_tests.cmd` (`zoneview`).

- [ ] **Step 1: Add to zone_view** `ZONE_VIEW_SHINE=off|plain`, and `ZONE_VIEW_AIR="sun rgb  ambient rgb  fog rgb  fog
  start end  sky rgb"`, the game's own light, which the made-up day light is no match for. `plain` takes `sky` from it
  and `side` from its ambient. Without either, the picture is byte for byte today's.

- [ ] **Step 2: Render off and plain** at 2560x1440: the armour scene (map 245, view `-30.4 -1.5 -49.2 5 -1`, air
  `1.218 1.218 1.171 .741 .745 .757 .345 .380 .486 0 450.5 .604 .725 .855`, characters `elvaan-m:3:95:95:95:95:95`,
  `mithra:1:55:55:55:55:55`, `hume-m:2:58:58:58:58:58` at `-31.2,-46.0|-30.3,-46.3|-29.4,-45.9`). Then the same place
  with four weapons and with gear of strength 20, 40, 100 and 128, chosen from the look book.

- [ ] **Step 3: Show Alex the pairs. Stop for his answer** on brightness, on how grey white plates turn (`keep`), and on
  the weapons. Change only the values he names, and note them in the design.

- [ ] **Step 4: Commit** "zone_view: shine, and the game's own light".

---

## Milestone 3: the surroundings

### Task 5: One face of the zone in colour

**Files:** modify `src/zone/zoneshadow.*`; create `tests/surroundings_test.cpp`; modify `build.cmd`,
`tools/build_tests.cmd` (`surroundings`).

**Produces:**

```cpp
struct face_light { float sun_dir[4], sun[4], ambient[4], fog[4], fog_range[4], centre[4]; }; // fog_range: start, end
uint32_t zone_shadow::record_face(ID3D12GraphicsCommandList *list, gpu_zone &z, const float world_to_clip[16],
	D3D12_CPU_DESCRIPTOR_HANDLE rtv, D3D12_CPU_DESCRIPTOR_HANDLE dsv, uint32_t size, const face_light &light);
void cube_face(uint32_t face, const float centre[3], float near_plane, float far_plane, float world_to_clip[16]);
```

- [ ] **Step 1: Write the failing test** on WARP with the debug layer. A made-up zone, as `zoneinject_test` makes its
  cards: a room of six walls 10 yalms from the middle, vertex-coloured red +x, green -x, blue +y, yellow -y, cyan +z,
  magenta -z. Draw all six faces of a 32-texel cube, then check:

  - each face's middle texel is its wall's hue
  - sampling the cube 1 degree either side of an edge gives the two walls it joins
  - with ambient alone, no texel is black; with the sun, the wall facing it is the brightest
  - a blended piece isn't drawn, and an alpha-tested one has its holes
  - `record` and its ground map give the same bytes as before the change
  - 0 debug messages

- [ ] **Step 2: Run.** Expected: compile error, no `record_face`.

- [ ] **Step 3: Implement.** The placement culling is `record`'s, which already handles a cube face. New root parameters
  6 (CBV b2, the sun and lamp block) and 7 (SRV t6, its buffer), bound as `chardraw.cpp`'s `begin` binds its 7 and 8,
  including `retire::later`; bound for the older passes too. The pixel shader: `ps_ground` without its facing-up rule,
  the normal turned toward the centre, `hemi_ambient(ambient, n, 0.7, 1.1, 0.2, fog, sun)`, the sun times
  `ss_sun_seen`, then `sl_lit(sl_glow(...))`, then the fog by the distance from the centre. Target `kGroundFormat`,
  depth LESS, no culling.

- [ ] **Step 4: Run `surroundings_test`, `zoneinject_test` and `grass_test`.** Expected: exit code 0.

- [ ] **Step 5: Commit** "Zone: one cube face of the surroundings in colour", with `docs/d3d12/descriptors.md`.

### Task 6: The module that keeps the cubes

**Files:** create `src/render/surroundings.hpp`, `surroundings.cpp`; modify `build.cmd` (into `PASSES`); test
`tests/surroundings_test.cpp`.

**Consumes:** `record_face`, `cube_face`.

**Produces:**

```cpp
namespace hifi::surroundings
{
	struct place { bool known = false; float at[3] = {}; uint32_t map = 0; float sun_dir[3] = {}, sun[3] = {}, ambient[3] = {}; };
	class scheduler // (no GPU: the tests drive it)
	{
	public:
		struct step { int face = -1; bool filter = false; }; // the face to draw now; filter: blur the set after it
		step next(const place &p, double now);
		void failed();                  // the face couldn't be drawn: the set starts again
		uint32_t ready(double now) const; // 0, 1, 2 as shine_look::ready
		uint32_t front() const;
		float fade(double now) const;
		const float *centre() const;    // the set's place, the same for its six faces
	};
	using face_fn = uint32_t (*)(void *, ID3D12GraphicsCommandList *, const float world_to_clip[16], D3D12_CPU_DESCRIPTOR_HANDLE rtv,
		D3D12_CPU_DESCRIPTOR_HANDLE dsv, UINT size, const float centre[3]);
	void set_face_source(face_fn fn, void *context);
	void set_place(const place &p);
	void set_sky(const float clear[3], const float colors[8][3], const float heights[8]); // 0..1
	void on_world_end(ID3D12Device *device, ID3D12GraphicsCommandList *list);
	void on_present(ID3D12CommandQueue *queue);
	bool cubes(ID3D12Resource *out[2]); // the device's two, alive until release()
	void look(chars::shine_look &l);    // fills ready, front, fade
	std::string status();
	float gpu_ms();
	void release();
}
```

  Constants: `kSize 128`, `kLevels 6`, `kMoved 2.0f` yalms, `kOld 5.0` s, `kFade 0.25` s, `kLight 0.05` (share of
  brightness changed), `kTurn 3.0f` degrees.

- [ ] **Step 1: Write the failing scheduler tests:**

  - a first place: faces 0 to 5 on six calls, `filter` with the sixth only, `ready` 0 until then and 1 after
  - standing still: no face for 5 s, then a new set
  - 1.9 yalms: nothing; 2.1 yalms: a set; the place moving on meanwhile doesn't move `centre()`
  - the second set done: `ready` 2, `front` the other cube, `fade` 0 to 1 in 0.25 s, then `ready` 1
  - no set starts while a fade runs
  - the sun's or ambient's brightness changed 4%: nothing; 6%: a set; the sun turned 4 degrees: a set
  - another map after face 3: `ready` 0 at once, and the next face is 0 at the new place (review focus 2)
  - `known` false: no face, `ready` 0
  - `failed()` after face 2: the next face is 0, `ready` unchanged

- [ ] **Step 2: Write the failing GPU tests** with the room of Task 5: after seven frames, level 0 of the front has six
  walls of the right hue; level 5 differs less between neighbouring directions than level 0; with no zone drawn the sky
  gradient fills it, clear colour below the horizon; `release()` with a list still queued is silent; 0 debug messages
  over 40 frames with three zone changes.

- [ ] **Step 3: Run.** Expected: compile error.

- [ ] **Step 4: Implement.** Three textures made once per device: the unblurred cube and the two finished ones, all
  R16G16B16A16_FLOAT, the finished with 6 levels; one D32 of 128. Each face: clear, the sky as a full-screen pass, the
  face source. Blur: 36 full-screen passes with a 7 x 7 tap lobe around each texel's direction, Gaussian
  `exp(-r2 / 5)`, step `1 / size of the level`, always into the cube that isn't the front. Between lists every texture
  rests in PIXEL_SHADER_RESOURCE. If a texture can't be made: `cubes` false, `ready` 0, one log line, no retry until the
  device changes. Own timestamps, read three frames later. Breadcrumbs with `gpu_crash::mark`.

- [ ] **Step 5: Run.** Expected: all pass, also with `HIFIXI_GBV=1` and `ZONE_GPU=1`.

- [ ] **Step 6: Commit** "Surroundings: a cube of the zone around the player", with `docs/d3d12/barriers.md`.

### Task 7: Armour reads the cubes

**Files:** modify `src/chars/cache.hpp`, `chardraw.cpp`, `charinject.*`, `shine.hpp`; test `tests/charinject_test.cpp`.

**Produces:** `void inject::set_surroundings(ID3D12Resource *const cubes[2])`, nullptr for none.

- [ ] **Step 1: Write the failing tests,** cubes made by the test, each one colour on every face:

  - `ready` 1, front red: the shiny set turns redder; the rest is identical
  - `ready` 2, red to blue: `fade` 0 looks like red alone, 1 like blue alone, 0.5 between
  - `ready` 0 with cubes given: byte for byte the plain gradient
  - a cube red on +x only: the reddest shiny pixels are those whose mirrored direction points to +x
  - a black cube, no sun, no lamps: no shiny pixel brighter than with shine off (review focus 3)
  - the cache stopped and started again, the same cubes: the picture as before (review focus 5)
  - two frames in flight across `set_surroundings(nullptr)`: 0 debug messages

- [ ] **Step 2: Run.** Expected: compile error.

- [ ] **Step 3: Implement.** `kReserved` 6; slots 4 and 5 hold the two TextureCube views, null views until there are
  cubes. They are written only when the cubes or the heap differ from the last write. Root parameter 9: a table of 2 at
  t8-t9, pixel shader only, set in `begin`. `shine_around` reads level `rough * 6.5`, at most 5; the second cube only
  under a `[branch]` for `ready` 2; the gradient when `ready` is 0.

- [ ] **Step 4: Run** with the variants of Task 3. Expected: all pass.

- [ ] **Step 5: Commit** "Shine: armour mirrors the surroundings", with `docs/d3d12/descriptors.md`.

### Task 8: Joined up in the plugin

**Files:** modify `src/zone/inject.*`, `src/render/worldfx_core.*`, `src/game/feed.*`, `src/backend/backend.cpp`,
`src/plugin/main.cpp`; tests `tests/feed_test.cpp`, `tests/zoneinject_test.cpp`, `tests/worldfx_core_test.cpp`.

**Produces:**
- `struct zone::inject::environment { uint32_t map; float sun_dir[3], sun[3], ambient[3], fog[3], fog_start, fog_end; uint64_t at; }`
  and `bool zone::inject::last_environment(environment &out)`: the last pass's, false when none
- `surroundings::face_fn zone::inject::face_hook()`, locking and drawing the second map as `record_zone_floor` does
- `bool worldfx::weather_now(grass::weather &out)`: false when the weather is unknown or stale
- `bool feed::own_position(float out[3])`: the game's axes, y down, as `send_actors` turns them; false when unknown

- [ ] **Step 1: Write the failing tests:** `own_position` for a fake entity at Ashita (1, 2, 3) gives (1, 3, 2), and
  false without an index or a server id; `last_environment` gives the frame's map and light, and false before the first
  pass; `weather_now` gives the weather sent, and false when it is stale.

- [ ] **Step 2: Implement the four functions and run their tests.** Expected: exit code 0.

- [ ] **Step 3: Wire the frame.** Backend: `surroundings::on_world_end` right after `worldfx::on_world_end`;
  `surroundings::on_present` beside `retire::on_present`. Plugin, in `follow_nativechars`: the place is `own_position`
  raised 1.4 yalms, else the camera; known only while the environment is at most 250 ms old. The sky comes from
  `weather_now`; without it, the fog's colour. Then `set_surroundings` and `set_shine`, with `sky` the gradient's middle
  colour and `side` the ambient. With the option or per-pixel lighting off, `known` is false, so nothing is drawn.
  `Release` calls `surroundings::release`.

- [ ] **Step 4: Add the command and status.** `/hifi nativechars shine [on|off]`, handled as `detail` is, needing
  per-pixel lighting. `/hifi status`: "Surroundings for shine: ready, taken 1.2 s ago at x y z, 14 sets, 0.08 ms", or
  why not. `/hifi gpu`: one line "surroundings".

- [ ] **Step 5: Build everything** with `cmd //c ".\build.cmd"` and run `python -I tests\run_suites.py`. Expected: 0
  failed, or only `hifps_step_test` or `framegen_test` with something else on the GPU, passing alone.

- [ ] **Step 6: Commit** "Shine in the plugin: on by default, /hifi nativechars shine".

### Task 9: Pictures and cost

**Files:** modify `tests/zone_view.cpp`, `docs/character-shine.md`.

- [ ] **Step 1: Add `ZONE_VIEW_SHINE=cube`:** the real module, enough frames for one set, its place the first character.
  It prints the GPU time of a face, the blur and the character pass.

- [ ] **Step 2: Render off, plain and cube,** several at a time: the armour scene; the wet-night arch (245,
  `-32.8 -1.8 -51 5 0`, night, lamps); Chateau d'Oraguille (233, `-7 -2.8 20.6 72 8`, lamps); East Ronfaure under trees
  (101, `329.3 -30.4 -107.3 211 5`); a cave from the look book's armour, any dungeon map.

- [ ] **Step 3: Check them.** The cave's armour must not show daylight. The shoulder plates in the armour scene must show
  sky above and stone below.

- [ ] **Step 4: Measure at 2560x1440 with nothing else on the GPU.** Ask Alex to close other games first; check with
  `nvidia-smi`. 200 frames, each number the middle one, three runs. Cost = character pass with shine less without, plus
  the dearest frame of `surroundings`. Expected: at most 0.4 ms. If it's more, in this order: faces of 64, then a far
  plane of 150 yalms; measure again.

- [ ] **Step 5: Show Alex the pictures and the cost. Stop for his answer.** Write the measured numbers into the design.

- [ ] **Step 6: Commit** "Shine: the surroundings in zone_view, cost measured".

---

## Milestone 4: in game

### Task 10: Staged install and Alex's check

**Files:** create `build/shine-install/` (git-ignored); modify `docs/character-shine.md`.

- [ ] **Step 1: Review the branch** against the design with a fresh reviewer, fix what's real, and run every suite again,
  `charinject_test` and `surroundings_test` also with `HIFIXI_GBV=1`.

- [ ] **Step 2: Stage** `hifixi.dll` with `install_shine.ps1` and `restore_shine.ps1`, as `build/lamps16-install` has
  them: hash checked, backup kept, refuses while the game runs. Dry run on a copy of the folder. Check that restore
  gives back the same bytes.

- [ ] **Step 3: Ask Alex before installing. Stop for his answer.**

- [ ] **Step 4: Alex plays on Phoenix,** in metal gear, with `/hifi nativechars shine` to compare:

  | Try | Should be |
  |---|---|
  | Walk and turn in Jeuno | reflections move smoothly, no pops |
  | Zone in and out of a house or cave | never the old place's light |
  | A crowded town | same frame rate as with shine off, within 0.4 ms |
  | Night by a lamp, then out of its light | a glint, then none |
  | Login screen, Mog House | armour neither black nor glowing |
  | Warp out | the shine fades with the body |

- [ ] **Step 5: Read `/hifi status` and the log** for the session: sets drawn, failures 0, no GPU error.

- [ ] **Step 6: Write what he saw** into the design and ask whether to keep it on, change it, or put it back. Pushing and
  releasing are his decision, separately.
