#pragma once

// The surroundings (docs/character-shine.md): a small picture of the zone all round the player, a cube map, for what's
// shiny on a character to mirror (src/chars/shine.hpp shine_around). Drawn a side a frame at the world's end
// (on_world_end, the backend's), from the host's face source (the zone's, src/zone/inject face_hook) over the sky's
// gradient; the sixth side's frame blurs the set into a finished cube, a level sharper to blurrier, which then fades in
// over the last one. When: scheduler. The two finished cubes are made once a device and kept: a zone change only says
// they aren't to be read (their descriptors may still be read by lists on the way).
//
// Between lists every texture here rests in PIXEL_SHADER_RESOURCE; the character passes read the finished cubes through
// their own views, with no barrier: their lists come before this frame's world end on the one queue, so they read what
// earlier frames finished. Everything on the thread that records the game's frame, but set_*, look, status and cost.

#include "../chars/shine.hpp"
#include <d3d12.h>
#include <cstdint>
#include <string>

namespace hifi::surroundings
{
	constexpr uint32_t kSize = 128, kLevels = 6;
	constexpr float kNear = 0.3f, kFar = 400.0f; // (yalms)
	constexpr float kMoved = 2.0f;               // a new set once the player has moved this far (yalms),
	constexpr double kOld = 5.0;                 // the last one is this old (seconds),
	constexpr float kLight = 0.05f;              // or the light's brightness has changed by this share
	constexpr float kTurn = 3.0f;                // or its direction by this much (degrees)
	// The game's sky deepens to a violet blue overhead; mirrored as it is it turned white plates purple (zone_view,
	// 2026-12-30): each colour of it goes this far toward the horizon's
	constexpr float kSkyCalm = 0.5f;
	constexpr double kFade = 0.25;               // a finished set fades in over the last one for this long
	constexpr double kLost = 1.0;                // a set is still read this long after its place was last known

	// Where it's to be taken from and the light there: the map, toward the sun, its colour, the ambient
	struct place
	{
		bool known = false;
		float at[3] = {};
		uint32_t map = 0;
		float sun_dir[3] = {}, sun[3] = {}, ambient[3] = {};
	};

	// Which side to draw when, no GPU in it
	class scheduler
	{
	public:
		struct step
		{
			int face = -1;       // the side to draw now (0 to 5: Direct3D's order), -1 none
			bool filter = false; // ... the last of its set: blur it into cube front()
		};
		step next(const place &p, double now);
		// The step just given couldn't be drawn: the set starts again, what was ready still is
		void failed();
		uint32_t ready(double now) const; // 0 none, 1 the front, 2 the front fading in over the other
		uint32_t front() const { return _s.front; }
		float fade(double now) const;     // the front's share
		const float *centre() const { return _s.centre; } // where the set being drawn, or the last, is taken from
		uint32_t sets() const { return _sets; }
		double taken_at() const { return _s.taken_at; }

	private:
		struct state
		{
			uint32_t map = 0, front = 0;
			bool have = false;            // the front is a finished set of this map
			double fade_from = -1e9;      // when the front began to fade in over the other (long ago: it's done)
			int drawing = -1;             // sides drawn of the set under way; -1 none is
			float centre[3] = {};
			place light;                  // the place and light it was taken with
			double taken_at = -1e9, known_at = -1e9;
		};
		state _s, _before;
		uint32_t _sets = 0;
	};

	// Draws a side seen through world_to_clip over what's in rtv (R16G16B16A16_FLOAT, size square; dsv D32 cleared to 1),
	// taken from centre: triangles drawn, or -1 when it can't be drawn now. May set any list state.
	using face_fn = int32_t (*)(void *context, ID3D12GraphicsCommandList *list, const float world_to_clip[16], D3D12_CPU_DESCRIPTOR_HANDLE rtv,
		D3D12_CPU_DESCRIPTOR_HANDLE dsv, UINT size, const float centre[3]);
	void set_face_source(face_fn fn, void *context);
	void set_place(const place &p);
	// The sky behind it: the 8 gradient colours at their 8 heights (0 the horizon .. 1 overhead, rising) and what's below
	// the horizon, all 0..1 (grass_render.hpp weather's), as the game has them: calmed here (kSkyCalm)
	void set_sky(const float clear[3], const float colors[8][3], const float heights[8]);

	void on_world_end(ID3D12Device *device, ID3D12GraphicsCommandList *list);
	// Each present, after the frame's lists are on the queue: the GPU's times read back
	void on_present(ID3D12CommandQueue *queue);

	// The device's two finished cubes (R16G16B16A16_FLOAT, kLevels levels); false while there are none
	bool cubes(ID3D12Resource *out[2]);
	// What the character pass is told: ready, front, fade
	void look(chars::shine_look &l);
	// The light and sky as last known, for the plain gradient. lit: a zone was drawn just now, so the rest means something;
	// sky: the weather's sky is known (its clear colour, 8 colours at 8 heights: set_sky's)
	struct air
	{
		bool lit = false, sky = false;
		float fog[3] = {}, ambient[3] = {};
		float clear[3] = {}, colors[8][3] = {}, heights[8] = {};
	};
	// What's mirrored while there's no cube: the sky halfway up it (the fog's colour when it isn't known) above, a share of
	// the ambient at the sides. Not lit: no shine at all (l.on false), or metal would mirror black
	void plain(chars::shine_look &l, const air &a);
	// The GPU's time for a side and for the blur (ms, the last ones; 0 before any)
	void cost(float &face, float &blur);
	std::string status();
	void release();

	// (tests: the seconds on_world_end and look go by from here on; below 0 the real clock again)
	void set_clock(double seconds);
}
