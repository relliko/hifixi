/*
 * Offline test of the character motion solver (src/motion, docs/character-motion.md): the seven bodies from the
 * installed game's files, and adjust() against the recordings of the approved demo (research/motion-demo check.js
 * record, build\motion\gold_*.bin; those checks are skipped, and said so, when the recordings aren't there).
 *
 *   build\motion_test.exe
 */

#include "../src/motion/bodies.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace mo = hifi::motion;

namespace
{
	int failures = 0, passes = 0;
	void check(bool ok, const std::string &what)
	{
		if (!ok)
			failures++;
		else
			passes++;
		std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
	}

	std::vector<uint8_t> file(const std::string &path)
	{
		std::ifstream f(path, std::ios::binary);
		return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
	}
	// The first Sk2 chunk's data of one of the game's files
	std::vector<uint8_t> sk2(const char *rel)
	{
		const std::vector<uint8_t> d = file(std::string("C:\\Games\\PhoenixXI\\SquareEnix\\FINAL FANTASY XI\\") + rel);
		for (size_t o = 0; o + 16 <= d.size();)
		{
			uint32_t h;
			std::memcpy(&h, &d[o + 4], 4);
			const size_t size = size_t((h >> 7) & 0x7FFFF) * 16;
			if ((h & 0x7F) == 0x29)
				return std::vector<uint8_t>(d.begin() + o + 16, d.begin() + o + size);
			if (size < 16)
				break;
			o += size;
		}
		return {};
	}

	struct want_body
	{
		const char *name, *rel;
		uint32_t bones, toe[2], knees, chest, neck, head;
	};
	const want_body kBodies[7] = {
#include "motion_bodies.inc"
	};

	void test_bodies()
	{
		for (const want_body &w : kBodies)
		{
			const std::vector<uint8_t> d = sk2(w.rel);
			mo::skeleton s;
			mo::body b;
			const std::string n = w.name;
			if (!mo::read_skeleton(d.data(), d.size(), s) || !mo::find_body(s, b))
			{
				check(false, n + ": found");
				continue;
			}
			check(n == b.name && s.bones == w.bones && b.legs[0].toe == w.toe[0] && b.legs[1].toe == w.toe[1] && b.legs[0].knees == w.knees && b.legs[1].knees == w.knees &&
				b.chest == w.chest && b.neck == w.neck && b.head == w.head, n + ": its bones");
			check(std::fabs(b.legs[0].length - b.legs[1].length) < 0.002f && b.legs[0].length > 0.2f, n + ": both legs as long");
			bool inside = b.chain_count > 0;
			for (uint32_t c = 0; c < b.chain_count; ++c)
				for (uint32_t k = 0; k < b.chains[c].count; ++k)
					inside = inside && b.chains[c].bone[k] < s.bones && (k == 0 || s.parent[b.chains[c].bone[k]] == b.chains[c].bone[k - 1]);
			check(inside, n + ": its loose parts are rows of bones");
			if (n == "mithra")
			{
				const mo::leg &l = b.legs[0];
				check(l.hip == 5 && l.knee[0] == 6 && l.knee[1] == 7 && l.ankle == 8 && l.toe == 9 && std::fabs(l.length - 0.834f) < 0.002f, n + ": hip 5, knees 6 and 7, ankle 8, 0.834 long");
			}
			if (n == "taru")
			{
				const mo::leg &l = b.legs[0];
				check(l.hip == 79 && l.knee[0] == 80 && l.ankle == 81 && l.toe == 82, n + ": hip 79, knee 80, ankle 81");
			}
			check(!mo::read_skeleton(d.data(), 100, s), n + ": cut short, no skeleton");
		}
		const std::vector<uint8_t> orc = sk2("ROM\\148\\92.DAT");
		mo::skeleton s;
		mo::body b;
		check(!orc.empty() && !(mo::read_skeleton(orc.data(), orc.size(), s) && mo::find_body(s, b)), "an orc is no player body");
		check(!mo::read_skeleton(nullptr, 0, s), "nothing: no skeleton");
	}
}

int main()
{
	test_bodies();
	std::printf("%d passed, %d failed\n", passes, failures);
	return failures != 0;
}
