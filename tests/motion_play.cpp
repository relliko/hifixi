/*
 * Runs the character motion solver over a recorded scene and writes what it makes of it, for the demo page to show
 * (research/motion-demo/index.html ?race=<name>&clips=clips): u32 bones, u32 steps, then steps x bones x 12 floats.
 * Prints what the page can't measure.
 *
 *   build\motion_play.exe <race> <scene> <folder>
 */

#include "motion_scenes.hpp"
#include <cstdio>

using namespace scenes;

int main(int argc, char **argv)
{
	if (argc != 4)
		return 2;
	const std::string race = argv[1], scene = argv[2];
	mo::skeleton sk;
	mo::body b;
	recording r;
	if (!load_body(race, sk, b) || !r.load(kRecordings + "in_" + race + "_" + scene + ".bin"))
		return 1;
	const ground g(scene);
	how h;
	h.measured = true;
	const played p = play(r, sk, b, &g, h);
	std::ofstream f(std::string(argv[3]) + "/" + race + "_" + scene + ".bin", std::ios::binary);
	const uint32_t head[2] = { r.bones, uint32_t(p.out.size()) };
	f.write(reinterpret_cast<const char *>(head), 8);
	for (const auto &step : p.out)
		f.write(reinterpret_cast<const char *>(step.data()), std::streamsize(step.size() * sizeof(mo::bone)));
	const measures m = measure(r, &p, sk, b, g), game = measure(r, nullptr, sk, b, g);
	const bool uneven = scene == "rocks" || scene == "hill";
	const bool ok = f && p.left_alone == 0 && m.slide <= m.game_slide * 0.667 + kSlideLeft && m.ankle < (uneven ? 15.5 : 24.5) && m.knee_off < 0.5 && m.bone < 0.0003;
	std::printf("%-4s %-9s %-7s slides %.2f, the game %.2f; ankles %4.1f; knees %5.1f to %5.1f, the game %5.1f to %5.1f; off the hinge %.2f; stride %.2f; bones %.2f mm\n", ok ? "ok" : "LOOK", argv[1], argv[2], m.slide, m.game_slide,
		m.ankle, m.knee_min, m.knee_max, game.knee_min, game.knee_max, m.knee_off, p.stride, m.bone * 1000);
	return ok ? 0 : 1;
}
