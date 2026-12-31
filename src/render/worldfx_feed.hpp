#pragma once

// What HiFi XI's game side (src/game) tells World FX's core about the game, and asks of it: worldfx_core.cpp has them,
// the game side's tests stand in for them. Apart from worldfx_core.hpp: nothing of Direct3D 12's here (the game side is
// built beside Ashita's Direct3D 8 headers).

#include <cstdint>

namespace worldfx
{
	// The zone (0: none known; a Mog House 1000 + its room) and whether a character is in (1: logged in, not zoning),
	// every frame on the game's thread
	void set_zone(uint32_t zone, uint32_t in_game);
	// The characters and monsters near, every frame: x, y, z (their feet, the game's world: y is height, down positive)
	// and the radius they push grass within; a word each (nullptr: none), bit 0 set while they're fighting
	void set_actors(const float *xyzr, const uint32_t *flags, uint32_t count);
	// Where weapon skills cut the grass, 7 floats a swath: from x, y, z, its half-width (yalms), to x, y, z
	void add_cuts(const float *swaths, uint32_t count);
	// The lights lit in the game's global light table, 10 words each
	void set_lamps(const uint32_t *words, uint32_t count);
	// Lights for glowing things the game lights nothing with, 10 words each
	void set_glows(const uint32_t *words, uint32_t count);
	// The game's weather, grass::kWeatherWords words
	void set_weather(const uint32_t *words, uint32_t count);
	// The game's Vana'diel clock (Earth seconds since 2002-01-01 JST, as FFXiMain 1039E0 has it): the moon's phase
	void set_moon_clock(uint32_t clock);

	// Whether World FX draws into the game's world: 1 or 0
	uint32_t drawing();
	// Whether it casts the characters' and monsters' shadows now, so the game's own can be left out: 1 or 0
	uint32_t casts_characters();
	// What of the weather World FX draws of its own now: bits, hifi::game::kWeatherFx* (src/game/game.hpp). With
	// kWeatherFxAll set it draws all of the zone's weather (its sky, sun, moon, stars, clouds and whatever the weather
	// brings): the game's own weather elements are all left out, sky layers too.
	uint32_t weather_drawn();

	// The game's visibility tests (src/render/vistest.hpp): the entry the game's calls of a kind go to (0: none), the
	// game's own test and on or off, and the counts for /hifi status
	uintptr_t vis_entry_for(uint32_t kind);
	void vis_setup(uintptr_t original, uint32_t on);
	void vis_stats(uint32_t out[12]);
}
