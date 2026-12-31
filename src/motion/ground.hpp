#pragma once

// The walkable ground of the zone, for the motion solver's feet (docs/character-motion.md): the zone file's own
// collision, which is what the game stands characters on (within 1 cm of the drawn ground at 90% of the points measured,
// research/motion-demo/ground.py). Its floors only: no water, nothing steeper than 45 degrees, no undersides. Read on a
// thread of its own; want() and at() are one thread's (the game's).

#include "solver.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace hifi::motion
{
	class ground : public surface
	{
	public:
		ground();
		~ground() override; // (stop)
		ground(const ground &) = delete;
		ground &operator=(const ground &) = delete;

		// The zone the player is in, every frame (0: none; a Mog House's 1000 and up have none). Another than before: the
		// old one's ground is gone at once, and the new one's is there some frames later. One that can't be read isn't
		// tried again until another was asked for
		void want(uint32_t zone);
		// The zone whose ground is there now (0: none)
		uint32_t zone() const;
		// The floor nearest p's height, at most kAbove yalms over it and kBelow under
		bool at(const float p[3], float &y, float normal[3]) const override;
		size_t bytes() const;
		// (for /hifi status: "Lower Jeuno..." isn't known here, so "zone 245: 10,828 triangles, 0.4 MB, read in 30 ms")
		std::string status() const;
		// The thread ended, all of it dropped
		void stop();

		static constexpr float kAbove = 1.0f, kBelow = 2.0f;

	private:
		struct impl;
		std::unique_ptr<impl> impl_;
	};
}
