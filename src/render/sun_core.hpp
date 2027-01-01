#pragma once

// The sun's bright core (docs/clouds-as-the-game.md, "The sun"). The game draws it as the first piece of its lens flare,
// the one that sits on the light; "The game's lens flare" left out (HideFlare) leaves out the rings over the screen and the
// screen's wash, and keeps this piece. Shared by what hides the flare (src/game/feed.cpp), what records its pieces
// (src/game/fxdraw.cpp) and World FX's core, which knows the sun's height. All on the game's thread.

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace hifi::sun_core
{
	inline bool g_only = false;     // the rings left out: of a flare's pieces only the sun's core is drawn (feed.cpp)
	inline bool g_recorder = false; // HiFi XI records the flare's pieces, so it can draw the core alone (fxdraw.cpp)
	inline float g_up = 1.0f;       // the sine of the sun's height by the hour (worldfx_core.cpp)

	// A flare that is the sun's: its texture's name (lf01, lf02, lf03 in every weather folder; the moon's is molf)
	inline bool of_sun(const uint8_t name[16]) { return std::memcmp(name + 8, "lf0", 3) == 0; }

	// How much of it shows at the sun's height: nothing once it's set (no depth is drawn at sea, so the game's own test
	// would let it shine up through the water)
	inline float shown(float up)
	{
		const float t = std::clamp((up + 0.03f) / 0.04f, 0.0f, 1.0f);
		return t * t * (3.0f - 2.0f * t);
	}
	// A second, smaller copy on it (kCopySize its size), stronger toward the horizon: the sky there is nearly as bright as
	// the screen goes, and the core at the game's strength is lost in it
	constexpr float kCopySize = 0.18f, kCopyStrength = 2.5f;
	inline float low(float up)
	{
		const float t = std::clamp((0.5f - up) / 0.4f, 0.0f, 1.0f);
		return t * t * (3.0f - 2.0f * t);
	}
}
