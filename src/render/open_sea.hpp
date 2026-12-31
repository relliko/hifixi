#pragma once

// The open sea round Jeuno (docs/jeuno-sea.md): the zones whose sea World FX draws whole itself, at the height of the
// game's own sea sheets there (their generators t_ju/effe/sea: sea1, sea2, col1, down), out to the horizon. Upper and
// Lower Jeuno have no sea in their collision for the bakes to find, and all three's sheets stop some 900 yalms out.

#include <cstdint>

namespace hifi::open_sea
{
	struct zone_sea
	{
		uint32_t zone;
		float y;    // the surface (the game's y, down positive): the higher of the sheets, 'lows' and '2low'
		float x, z; // the sheets' middle
	};
	constexpr zone_sea kZones[] = {
		{ 244, 25.70f, 20.0f, -30.0f },    // Upper Jeuno
		{ 245, 17.50f, -114.0f, -215.0f }, // Lower Jeuno
		{ 246, 15.00f, -34.0f, 35.0f },    // Port Jeuno
	};
	// The game's sheets there, hidden while ours is drawn (4 characters each; only in these zones)
	constexpr char kSheets[] = "2lowlowclows";
	constexpr uint32_t kSheetCount = (sizeof(kSheets) - 1) / 4;
	// How far out the surface goes, and how far World FX draws it (past it: no fade at its end, where the world's bare clear
	// would show). Its rim, marked by this edge distance (the bakes' stop at 8), is lifted to the camera's height as it's
	// drawn (grass.hlsl water_vs), so it ends at the horizon itself, all sky colour there, with no gap under the sky
	constexpr float kReach = 19000.0f, kDrawn = 200000.0f, kRim = 9.0f;

	constexpr const zone_sea *find(uint32_t zone)
	{
		for (const zone_sea &s : kZones)
			if (s.zone == zone)
				return &s;
		return nullptr;
	}
}
