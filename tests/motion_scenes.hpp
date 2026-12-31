#pragma once

// The approved demo's scenes for the motion solver's tests and player (research/motion-demo/index.html SCENES): their
// ground, and the recordings of the game's poses in them (check.js record; build\motion).

#include "../src/motion/solver.hpp"
#include <cmath>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace scenes
{
	namespace mo = hifi::motion;
	inline const char *const kScenes[7] = { "run", "stairs", "rocks", "look", "duel", "moving", "hill" };

	// The demo's stairs: 8 of 0.14, 0.6 deep, from x 3
	struct ground : mo::surface
	{
		int kind = 0; // 0 flat, 1 stairs, 2 rocks, 3 hill
		float lift = 0.0f;
		explicit ground(const std::string &scene) { kind = scene == "stairs" ? 1 : scene == "rocks" ? 2 : scene == "hill" ? 3 : 0; }
		static double bump(double x, double z) { return .15 * std::sin(x * 1.5 + .6) * std::cos(z * 1.6 + x * .5) + .025 * std::sin(x * 3.7 + z * 2); }
		double up(double x, double z) const
		{
			switch (kind)
			{
			case 1: return x < 3 ? 0 : x >= 7.8 ? 1.12 : (std::floor((x - 3) / .6) + 1) * .14;
			case 2: return bump(x, z) + .13 * z;
			case 3: return .24 * x + .5 * bump(x, z);
			}
			return 0;
		}
		bool at(const float p[3], float &y, float n[3]) const override
		{
			const double x = p[0], z = p[2], e = .09;
			y = float(-up(x, z)) - lift;
			n[0] = 0, n[1] = -1, n[2] = 0;
			if (kind >= 2)
			{
				const double a = (up(x + e, z) - up(x - e, z)) / (2 * e), b = (up(x, z + e) - up(x, z - e)) / (2 * e), l = std::sqrt(a * a + b * b + 1);
				n[0] = float(-a / l), n[1] = float(-1 / l), n[2] = float(-b / l);
			}
			return true;
		}
	};

	struct recording
	{
		uint32_t bones = 0, steps = 0, width = 0;
		std::vector<float> f;
		bool load(const std::string &path)
		{
			std::ifstream s(path, std::ios::binary);
			uint32_t h[3] = {};
			if (!s.read(reinterpret_cast<char *>(h), 12))
				return false;
			bones = h[0], steps = h[1], width = h[2];
			f.resize(size_t(steps) * width);
			return bool(s.read(reinterpret_cast<char *>(f.data()), std::streamsize(f.size() * 4)));
		}
		const float *step(uint32_t i) const { return &f[size_t(i) * width]; }
		const mo::bone *pose(uint32_t i) const { return reinterpret_cast<const mo::bone *>(step(i) + 17); }
		const mo::bone *demo(uint32_t i) const { return reinterpret_cast<const mo::bone *>(step(i) + 17 + bones * 12); }
		void fill(uint32_t i, mo::input &in) const
		{
			const float *v = step(i);
			std::memcpy(in.root, v + 1, 12);
			in.yaw = v[4];
			std::memcpy(in.velocity, v + 5, 12);
			in.moving = v[8], in.swing = v[9], in.swing_legs = v[10], in.stride = v[11];
			std::memcpy(in.target, v + 12, 12);
			in.look = v[15] != 0, in.fighting = v[16] != 0;
			in.pose = pose(i);
		}
	};
}
