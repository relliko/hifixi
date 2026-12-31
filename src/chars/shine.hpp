#pragma once

// Shine (docs/character-shine.md): the parts of a model the game marks shiny (a material whose dword 10 isn't 0; how
// much in dword 9, the texture's alpha shading it) mirror what's around them and catch the sun and the lamps.
//
// matt_at: the few places the game marks that aren't metal, found in the look book (tools/shine_lookbook.py, all of
// the armour looks 0-255 of Elvaan male and Mithra; Alex, 2026-12-30: matt). They share their textures with real
// plates, so each is a box on the texture: a triangle lying wholly inside is matt. os2::decode asks it for each shiny
// triangle and gives those a group of their own (group::matt).

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace hifi::chars::shine
{
	struct spot
	{
		char name[13];         // the texture's name, characters 4-15: the game writes over 0-3 once it has drawn a mesh
		float u0, v0, u1, v1;
	};
	inline constexpr spot kMatt[] = {
		// the Mithra's tail tip under the Eisenbrust and Kampfbrust (body look 138)
		{ "    mt_b1_20", 0.926f, 0.898f, 1.0f, 0.945f },
		// the cloth top of the Fighter's Lorica (body look 64)
		{ "    hm_bi1_1", 0.0f, 0.08f, 0.43f, 0.53f }, { "    hf_bi1_1", 0.0f, 0.08f, 0.43f, 0.53f }, { "    em_bi1_1", 0.0f, 0.08f, 0.43f, 0.53f },
		{ "    ef_bi1_1", 0.0f, 0.08f, 0.43f, 0.53f }, { "    tr_bi1_1", 0.0f, 0.08f, 0.43f, 0.53f }, { "    mt_bi1_1", 0.0f, 0.08f, 0.43f, 0.53f },
		{ "    gl_bi1_1", 0.0f, 0.08f, 0.43f, 0.53f },
		// the hood of the Noble's Tunic (body look 57)
		{ "    hm_bf2_7", 0.76f, 0.80f, 1.01f, 1.01f }, { "    hf_bf2_7", 0.76f, 0.80f, 1.01f, 1.01f }, { "    em_bf2_7", 0.76f, 0.80f, 1.01f, 1.01f },
		{ "    ef_bf2_7", 0.76f, 0.80f, 1.01f, 1.01f }, { "    tr_bf2_7", 0.0f, 0.17f, 0.17f, 0.48f }, { "    mt_bf2_7", 0.76f, 0.80f, 1.01f, 1.01f },
		{ "    gl_bf2_7", 0.76f, 0.80f, 1.01f, 1.01f },
	};

	// Whether a triangle (its corners' u, v) of the texture named `name` (16 characters) lies in one of those places
	inline bool matt_at(const uint8_t name[16], const float uv[6])
	{
		for (const spot &s : kMatt)
			if (std::memcmp(name + 4, s.name, 12) == 0)
			{
				bool in = true;
				for (int k = 0; k < 6; k += 2)
					in = in && uv[k] >= s.u0 && uv[k] <= s.u1 && uv[k + 1] >= s.v0 && uv[k + 1] <= s.v1;
				if (in)
					return true;
			}
		return false;
	}
}
