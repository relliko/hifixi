#pragma once

// Shine (docs/character-shine.md): the parts of a model the game marks shiny (a material whose dword 10 isn't 0; how
// much in dword 9, the texture's alpha shading it) mirror what's around them and catch the sun and the lamps.
//
// matt_at: the few places the game marks that aren't metal, found in the look book (tools/shine_lookbook.py, all of
// the armour looks 0-255 of Elvaan male and Mithra; Alex, 2026-12-30: matt). They share their textures with real
// plates, so each is a box on the texture: a triangle lying wholly inside is matt. os2::decode asks it for each shiny
// triangle and gives those a group of their own (group::matt).

//
// strength: how shiny a group is. shine_look: what the character pass is told each frame (charinject's set_shine). kHlsl:
// the shine's light, put before the character pass's shader (chardraw.cpp shade), after sun_shadows.hpp's.

#include "os2.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace hifi::chars
{
	// What shiny parts mirror while there's no picture of the surroundings: a plain gradient, sky above, side round
	// about, half of it below
	struct shine_look
	{
		bool on = false;
		float sky[3] = {}, side[3] = {};
		uint32_t ready = 0; // (the surroundings' cubes to read: 0 none, 1 the front, 2 both, fading)
		uint32_t front = 0; // (which of the two is the front)
		float fade = 1.0f;  // (the front's share while ready is 2)
	};
}

namespace hifi::chars::shine
{
	// The plain gradient's side from the ambient light: what stands round about isn't the light but surfaces lit by it, and
	// the game's walls and ground send back about this much
	inline constexpr float kSideShare = 0.4f;

	// How much a group shines, 1 as most armour does (dword 9 at 64); 0 for one that isn't shiny. The faintest (leather,
	// a suit's silk: 10 to 25) stay faint. A broken number counts as 1.
	inline float strength(const os2::group &g)
	{
		float env, s;
		std::memcpy(&env, &g.material[10], 4);
		std::memcpy(&s, &g.material[9], 4);
		if (!g.has_material || g.matt || env == 0.0f)
			return 0.0f;
		return std::isfinite(s) && s > 0.0f ? std::clamp(s / 64.0f, 0.15f, 1.6f) : 1.0f;
	}

	inline const char *kHlsl = R"(
// (shine.hpp) How much of what's around comes back off a surface of reflectance f0 (the split sum's fit)
float3 shine_env(float3 f0, float rough, float nv)
{
	const float4 r = rough * float4(-1, -0.0275, -0.572, 0.022) + float4(1, 0.0425, 1.04, -0.04);
	const float a = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
	return f0 * (-1.04 * a + r.z) + (1.04 * a + r.w);
}
// A light's glint (GGX), l toward it; all the directions of length 1
float3 shine_glint(float3 n, float3 v, float3 l, float3 f0, float rough)
{
	const float3 h = normalize(v + l);
	const float nl = saturate(dot(n, l)), nh = saturate(dot(n, h)), nv = max(dot(n, v), 0.05);
	const float a = max(rough * rough, 0.02), a2 = a * a, q = nh * nh * (a2 - 1) + 1;
	const float3 f = f0 + (max(1 - rough, f0) - f0) * pow(1 - saturate(dot(v, h)), 5);
	return f * (a2 / (3.14159 * q * q)) * (0.5 / lerp(2 * nl * nv, nl + nv, a)) * nl;
}
// The lamps' glints at P: the block's lamps as sl_glow walks them, their reach, their cubes' shadows and fade the same
float3 sl_glint(float3 P, float3 n, float3 ng, float3 v, float3 f0, float rough, bool self)
{
	const uint count = min(uint(ss_lamp_head.x), 16u);
	float3 sum = 0.0;
	[loop] for (uint i = 0; i < count; ++i)
	{
		const float4 a = ss_lamp_pos[i], c = ss_lamp_col[i];
		const float3 to = a.xyz - P;
		const float d2 = dot(to, to);
		const float reach = a.w * (sl_tuned() ? kSlReach : 1.0);
		const float k = saturate(1.0 - d2 / max(reach * reach, 1e-6));
		[branch] if (k > 0.0)
		{
			float3 add = shine_glint(n, v, to * rsqrt(d2 + 1e-4), f0, rough) * c.rgb * (k * k * 2.2);
			[branch] if (c.w > 0.5)
			{
				const int cube = int(floor(c.w + 0.001)) - 2;
				const float faded = cube >= 0 ? saturate((frac(c.w + 0.001) - 0.002) / 0.48) : 0.0;
				add *= lerp(1.0 - smoothstep(0.6 * kSlBare, kSlBare, sqrt(d2)), 1.0, faded);
				[branch] if (sl_luma(add) > 0.002)
				{
					const float2 hidden = sl_blocked(P, ng, a.xyz, a.w, cube, self);
					add *= (1.0 - hidden.x) * (1.0 - ss_lamp_head.y * hidden.y);
				}
			}
			sum += add;
		}
	}
	return sum;
}
)";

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
