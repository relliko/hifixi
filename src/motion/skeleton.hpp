#pragma once

// A character's skeleton as the motion solver needs it (docs/character-motion.md), out of an Sk2 chunk's data
// (research/ffxi-re/tools/chars.py Skeleton: u16 count at +2, 30 bytes a bone: u8 parent, rest rotation x y z w, rest
// translation; then the attachment slots, 26 bytes each, the bone first).

#include <cstddef>
#include <cstdint>

namespace hifi::motion
{
	constexpr uint32_t kMaxBones = 128; // (a player's skeleton has 93-108)

	struct skeleton
	{
		uint32_t bones = 0;
		uint8_t parent[kMaxBones] = {};     // (bone 0's is itself)
		float rest_q[kMaxBones][4] = {}, rest_t[kMaxBones][3] = {};
		int16_t slot[128] = {};             // the bone of each attachment slot (0: none; the slot is all zeros then)
	};

	// False when it isn't a skeleton of at most kMaxBones whose parents come before their children
	bool read_skeleton(const uint8_t *sk2, size_t size, skeleton &out);
}
