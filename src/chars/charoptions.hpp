#pragma once

// The native character renderer's options ([chars] in HiFi XI's settings) and their defaults, in one place: the
// plugin's follow functions and the settings schema (the menu, the presets) read them from here.
//
//   [chars] perpixel  HiFi XI's characters lit per pixel (/hifi nativechars perpixel)
//   [chars] detail    detail maps guessed from each texture (tex::make_detail): relief, metal's shine, cavities; per
//                     pixel only (/hifi nativechars detail)
//
// HiFi XI always draws the characters itself (Alex, 2026-10-26: the game's own drawing no longer an option); per-pixel
// light on by default (Alex, 2026-10-25: "all these things should be on by default"): the option's fallback and the
// Balanced, High and Ultra presets follow it. Characters are always skinned on the GPU (no switch: it's how HiFi XI
// draws them).

namespace hifi::chars::options
{
	constexpr bool kPerPixelByDefault = true;
	// (off by default: a guess from the colours alone, 2026-10-30; Alex: "as long as its a toggle its fine")
	constexpr bool kDetailByDefault = false;
	// [chars] shine: the parts the game marks shiny mirror what's around them (docs/character-shine.md); per pixel only,
	// no menu entry (/hifi nativechars shine)
	constexpr bool kShineByDefault = true;
	// [chars] motion: feet on the ground, weight, the head leading, tails and flaps on springs (docs/character-motion.md);
	// no menu entry (/hifi nativechars motion)
	constexpr bool kMotionByDefault = true;
}
