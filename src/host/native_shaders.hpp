#pragma once

// The native renderers' shaders, each listed beside the renderer whose init compiles them: compiled ahead at the start
// (shaderwarm.hpp; src/plugin/main.cpp).

#include "shaderwarm.hpp"

namespace hifi::zone
{
	std::vector<shaderwarm::job> zone_shader_jobs();   // zone_renderer (src/zone/draw.cpp)
	std::vector<shaderwarm::job> shadow_shader_jobs(); // zone_shadow (src/zone/zoneshadow.cpp)
}
namespace hifi::chars
{
	std::vector<shaderwarm::job> char_shader_jobs(); // char_renderer (src/chars/chardraw.cpp)
	std::vector<shaderwarm::job> aura_shader_jobs(); // aura_ring (the same)
}
namespace hifi::surroundings
{
	std::vector<shaderwarm::job> shader_jobs(); // the cubes for shine (src/render/surroundings.cpp)
}
namespace hifi
{
	inline std::vector<shaderwarm::job> native_shader_jobs()
	{
		std::vector<shaderwarm::job> all;
		for (const auto &jobs : { zone::zone_shader_jobs(), zone::shadow_shader_jobs(), chars::char_shader_jobs(), chars::aura_shader_jobs(), surroundings::shader_jobs() })
			all.insert(all.end(), jobs.begin(), jobs.end());
		return all;
	}
}
