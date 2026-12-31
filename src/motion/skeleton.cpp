#include "skeleton.hpp"

#include <cmath>
#include <cstring>

namespace hifi::motion
{
	bool read_skeleton(const uint8_t *sk2, size_t size, skeleton &out)
	{
		out = skeleton();
		if (sk2 == nullptr || size < 4)
			return false;
		uint16_t bones, slots;
		std::memcpy(&bones, sk2 + 2, 2);
		if (bones == 0 || bones > kMaxBones || size < 4 + size_t(bones) * 30 + 4)
			return false;
		for (uint32_t i = 0; i < bones; ++i)
		{
			const uint8_t *r = sk2 + 4 + size_t(i) * 30;
			if (i != 0 && r[0] >= i)
				return false;
			out.parent[i] = i == 0 ? uint8_t(0) : r[0];
			std::memcpy(out.rest_q[i], r + 2, 16);
			std::memcpy(out.rest_t[i], r + 18, 12);
			for (int k = 0; k < 4; ++k)
				if (!std::isfinite(out.rest_q[i][k]) || (k < 3 && !std::isfinite(out.rest_t[i][k])))
					return false;
		}
		const uint8_t *s = sk2 + 4 + size_t(bones) * 30;
		std::memcpy(&slots, s, 2);
		if (slots > 128 || size < 4 + size_t(bones) * 30 + 4 + size_t(slots) * 26)
			return false;
		for (uint32_t i = 0; i < slots; ++i)
		{
			int16_t b;
			std::memcpy(&b, s + 4 + size_t(i) * 26, 2);
			out.slot[i] = b >= 0 && b < int16_t(bones) ? b : int16_t(0);
		}
		out.bones = bones;
		return true;
	}
}
