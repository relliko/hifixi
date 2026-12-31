/*
 * Runs the character motion solver over a recorded scene and writes what it makes of it, for the demo page to show
 * (research/motion-demo/index.html ?race=<name>&clips=clips): u32 bones, u32 steps, then steps x bones x 12 floats.
 * Prints what the page can't measure.
 *
 *   build\motion_play.exe time
 *       (24 characters of all seven bodies on real ground, stairs and slopes: what they cost a frame)
 *
 *   build\motion_play.exe <race> <scene> <folder>
 *   build\motion_play.exe <race> <scene> <folder> <name> <zone> <x> <y> <z> <yaw in degrees> <glide seconds>
 *       (the same walk in a real zone, on its own ground: <race>_<name>.bin, back in the walk's own directions with its
 *       start at 0 0 0, and height_<name>.bin, the root's height at each step)
 */

#include "motion_scenes.hpp"
#include "../src/game/game.hpp"
#include "../src/motion/ground.hpp"
#include "game_dump.hpp"
#include "game_stubs.hpp"
#include <cstdio>
#include <cstdlib>
#include <thread>

using namespace scenes;

namespace
{
	int time_them()
	{
		const struct
		{
			uint32_t zone;
			float to[3], yaw;
		} spots[] = { { 245, { 26.85f, -1.5f, 53.78f }, 270 }, { 245, { -334.32f, 6.52f, 786.37f }, 45 }, { 237, { 94.7f, -15.02f, -30.99f }, 0 }, { 100, { -629.33f, -6.63f, -417.33f }, 270 } };
		uintptr_t base = 0;
		if (dump::map(dump::kDumps[0], base) == 0)
			return 2;
		mo::ground real[4];
		mo::skeleton sk[7];
		mo::body b[7];
		std::vector<recording> all;
		for (int k = 0; k < 4; ++k)
			for (int n = 0; n < 1000 && real[k].zone() != spots[k].zone; ++n)
			{
				real[k].want(spots[k].zone);
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
		for (uint32_t c = 0; c < 24; ++c)
		{
			recording r;
			const auto &at = spots[c % 4];
			if ((c < 7 && !load_body(kBodies[c].name, sk[c], b[c])) || !r.load(kRecordings + "in_" + kBodies[c % 7].name + "_stairs.bin") || !r.move(real[c % 4], at.to, at.yaw / 57.29578f, 0))
			{
				std::printf("LOOK character %u: no walk\n", c);
				return 1;
			}
			all.push_back(std::move(r));
		}
		bool ok = true;
		for (const int hz : { 60, 30 })
		{
			std::vector<mo::state> s(24);
			std::vector<mo::bone> out(mo::kMaxBones);
			std::vector<double> took;
			uint32_t alone = 0;
			for (uint32_t frame = 0; frame < 2000; ++frame)
			{
				const auto from = std::chrono::steady_clock::now();
				for (uint32_t c = 0; c < 24; ++c)
				{
					const recording &r = all[c];
					mo::input in;
					r.fill((frame * (120 / hz) + c * 40) % r.steps, in);
					in.sk = &sk[c % 7], in.b = &b[c % 7], in.ground = &real[c % 4], in.stride = -1, in.dt = 1.0 / hz;
					alone += !mo::adjust(s[c], in, mo::options(), out.data());
				}
				took.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count());
			}
			std::sort(took.begin(), took.end());
			const bool fits = took[1000] < (hz == 60 ? 0.45 : 0.9) && alone == 0;
			ok = ok && fits;
			std::printf("%-4s 24 characters on real ground at %d frames a second: %.3f ms a frame (1 in 100 over %.3f)\n", fits ? "ok" : "LOOK", hz, took[1000], took[1980]);
		}
		return ok ? 0 : 1;
	}
}

int main(int argc, char **argv)
{
	if (argc == 2 && std::string(argv[1]) == "time")
		return time_them();
	if (argc != 4 && argc != 11)
		return 2;
	const std::string race = argv[1], scene = argv[2];
	mo::skeleton sk;
	mo::body b;
	recording r;
	if (!load_body(race, sk, b) || !r.load(kRecordings + "in_" + race + "_" + scene + ".bin"))
		return 1;
	const ground made(scene);
	mo::ground real;
	const mo::surface &g = argc == 11 ? static_cast<const mo::surface &>(real) : made;
	std::string name = scene;
	float to[3] = {}, yaw = 0;
	if (argc == 11)
	{
		uintptr_t base = 0;
		const size_t size = dump::map(dump::kDumps[0], base);
		const uint32_t zone = uint32_t(std::atoi(argv[5]));
		name = argv[4], yaw = float(std::atof(argv[9]) / 57.29577951);
		for (int k = 0; k < 3; ++k)
			to[k] = float(std::atof(argv[6 + k]));
		for (int k = 0; size != 0 && k < 1000 && real.zone() != zone; ++k)
		{
			real.want(zone);
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		if (real.zone() != zone || !r.move(real, to, yaw, float(std::atof(argv[10]))))
		{
			std::printf("LOOK %s %s: no ground on the way at %.2f %.2f %.2f (%s)\n", argv[1], argv[4], r.lost[0], r.lost[1], r.lost[2], real.status().c_str());
			return 1;
		}
		std::ofstream tall(std::string(argv[3]) + "/height_" + name + ".bin", std::ios::binary);
		for (uint32_t i = 0; i < r.steps; ++i)
		{
			const float y = to[1] - r.step(i)[2];
			tall.write(reinterpret_cast<const char *>(&y), 4);
		}
	}
	how h;
	h.measured = true;
	played p = play(r, sk, b, &g, h);
	std::ofstream f(std::string(argv[3]) + "/" + race + "_" + name + ".bin", std::ios::binary);
	const uint32_t head[2] = { r.bones, uint32_t(p.out.size()) };
	f.write(reinterpret_cast<const char *>(head), 8);
	std::vector<std::vector<mo::bone>> shown = p.out;
	if (argc == 11)
		for (auto &step : shown)
			for (mo::bone &b_ : step)
			{
				for (int k = 0; k < 3; ++k)
					b_.m[9 + k] -= to[k];
				for (int k = 0; k < 12; k += 3)
				{
					const float x = b_.m[k], z = b_.m[k + 2];
					b_.m[k] = std::cos(yaw) * x - std::sin(yaw) * z, b_.m[k + 2] = std::sin(yaw) * x + std::cos(yaw) * z;
				}
			}
	for (const auto &step : shown)
		f.write(reinterpret_cast<const char *>(step.data()), std::streamsize(step.size() * sizeof(mo::bone)));
	const measures m = measure(r, &p, sk, b, g), game = measure(r, nullptr, sk, b, g);
	const bool uneven = scene == "rocks" || scene == "hill" || (argc == 11 && name.find("stairs") == std::string::npos);
	const bool ok = f && p.left_alone == 0 && m.slide <= m.game_slide * 0.667 + kSlideLeft && m.ankle < (uneven ? 15.5 : 24.5) && m.knee_off < 0.5 && m.bone < 0.0003;
	std::printf("%-4s %-9s %-7s slides %.2f, the game %.2f; ankles %4.1f; knees %5.1f to %5.1f, the game %5.1f to %5.1f; off the hinge %.2f; stride %.2f; bones %.2f mm\n", ok ? "ok" : "LOOK", argv[1], name.c_str(), m.slide, m.game_slide,
		m.ankle, m.knee_min, m.knee_max, game.knee_min, game.knee_max, m.knee_off, p.stride, m.bone * 1000);
	if (argc == 11)
	{
		// how far the planted toes are from the ground under them, and the game's
		double off = 0, game_off = 0, worst = 0;
		int n = 0, low = 0, all = 0;
		for (size_t i = 0; i < p.out.size(); ++i)
			for (int k = 0; k < 2; ++k)
			{
				if (!(p.held[i] >> k & 1))
					continue;
				const uint32_t toe = b.legs[k].toe;
				float y, q[3], normal[3];
				all++;
				if (!g.at(&p.out[i][toe].m[9], y, normal))
					continue;
				const double d = y - p.out[i][toe].m[10] - b.toe_height;
				off += std::fabs(d), worst = std::max(worst, std::fabs(d)), n++;
				low += d < -0.03;
				std::memcpy(q, &r.pose(p.at[i])[toe].m[9], 12);
				if (g.at(q, y, normal))
					game_off += std::fabs(y - q[1] - b.toe_height);
			}
		const double jump = hips_jump(r, &p), game_jump = hips_jump(r, nullptr);
		std::printf("     hips jump %.1f cm in a frame at most, the game's %.1f\n", jump * 100, game_jump * 100);
		std::printf("     planted toes %.1f cm off the ground on average (%.1f at most, %.1f%% over 3 cm into it), the game's %.1f; planted without ground %d of %d; left to the game %u of %zu steps\n", off / n * 100, worst * 100, 100.0 * low / n, game_off / n * 100, all - n, all, p.left_alone, p.out.size());
	}
	return ok ? 0 : 1;
}
