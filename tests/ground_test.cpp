/*
 * Offline test of the zone's walkable ground (src/motion/ground, docs/character-motion.md) on the installed game's zones.
 *
 *   build\ground_test.exe            (six zones, and the thread's behaviour)
 *   build\ground_test.exe --all      (every zone's size and time instead)
 */

#include "../src/bake/bake.hpp"
#include "../src/bake/collision.hpp"
#include "../src/bake/dat.hpp"
#include "../src/game/game.hpp"
#include "../src/motion/ground.hpp"
#include "game_dump.hpp"
#include "game_stubs.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <random>
#include <thread>
#include "full_speed.hpp"

namespace mo = hifi::motion;
namespace co = hifi::bake::collision;

// Every byte the program holds, and the most of them at once
namespace
{
	std::atomic<size_t> held { 0 }, held_most { 0 };
	void *take(size_t n)
	{
		size_t *p = static_cast<size_t *>(std::malloc(n + 16));
		if (p == nullptr)
			throw std::bad_alloc();
		*p = n;
		const size_t now = held.fetch_add(n) + n;
		size_t most = held_most.load();
		while (now > most && !held_most.compare_exchange_weak(most, now))
			;
		return reinterpret_cast<char *>(p) + 16;
	}
	void give(void *p) noexcept
	{
		if (p == nullptr)
			return;
		size_t *q = reinterpret_cast<size_t *>(static_cast<char *>(p) - 16);
		held.fetch_sub(*q);
		std::free(q);
	}
}
void *operator new(size_t n) { return take(n); }
void *operator new[](size_t n) { return take(n); }
void operator delete(void *p) noexcept { give(p); }
void operator delete[](void *p) noexcept { give(p); }
void operator delete(void *p, size_t) noexcept { give(p); }
void operator delete[](void *p, size_t) noexcept { give(p); }

namespace
{
	int failures = 0, passes = 0;
	void check(bool ok, const std::string &what)
	{
		std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
		(ok ? passes : failures)++;
	}
	std::string num(double v, int digits = 2)
	{
		char t[32];
		std::snprintf(t, sizeof(t), "%.*f", digits, v);
		return t;
	}
	double seconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
	bool wait(mo::ground &g, uint32_t zone, double most = 5.0)
	{
		for (const double from = seconds(); seconds() - from < most;)
		{
			g.want(zone);
			if (g.zone() == zone)
				return true;
			if (g.zone() == 0 && g.status().find("being read") == std::string::npos && g.status() != "no zone")
				return false; // (it said why there is none)
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		return false;
	}

	// The slow and sure way: every triangle over a point
	struct hit
	{
		double y;
		bool floor; // (walkable: up, not steep, dry)
	};
	struct zone_triangles
	{
		std::vector<co::triangle> t;
		static void normal(const co::triangle &t, double n[3])
		{
			double a[3], b[3];
			for (int k = 0; k < 3; ++k)
				a[k] = t.p[1][k] - t.p[0][k], b[k] = t.p[2][k] - t.p[0][k];
			n[0] = a[1] * b[2] - a[2] * b[1], n[1] = a[2] * b[0] - a[0] * b[2], n[2] = a[0] * b[1] - a[1] * b[0];
			const double l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) * (t.mirrored ? 1 : -1);
			for (int k = 0; k < 3; ++k)
				n[k] = l != 0 ? n[k] / l : 0; // (out of the mesh: a floor's points up, y negative)
		}
		static bool floor(const co::triangle &t)
		{
			double n[3];
			normal(t, n);
			return n[1] < -0.70710678 && t.terrain != co::kShallow && t.terrain != co::kDeep;
		}
		std::vector<hit> over(double x, double z, double seam = 1e-6) const
		{
			std::vector<hit> out;
			for (const co::triangle &q : t)
			{
				const double(&p)[3][3] = q.p;
				const double e = (p[1][2] - p[2][2]) * (p[0][0] - p[2][0]) + (p[2][0] - p[1][0]) * (p[0][2] - p[2][2]);
				if (std::fabs(e) < 1e-9)
					continue;
				const double u = ((p[1][2] - p[2][2]) * (x - p[2][0]) + (p[2][0] - p[1][0]) * (z - p[2][2])) / e;
				const double v = ((p[2][2] - p[0][2]) * (x - p[2][0]) + (p[0][0] - p[2][0]) * (z - p[2][2])) / e;
				if (u >= -seam && v >= -seam && u + v <= 1 + seam)
					out.push_back({ u * p[0][1] + v * p[1][1] + (1 - u - v) * p[2][1], floor(q) });
			}
			return out;
		}
	};
	bool load(uint32_t zone, zone_triangles &z)
	{
		std::vector<uint8_t> dat;
		hifi::bake::result r;
		return co::read_zone(zone, dat, r) && co::triangles(dat, z.t, r);
	}

	void test_zone(uint32_t zone, const char *name)
	{
		zone_triangles all;
		if (!load(zone, all))
			return check(false, std::string(name) + ": its triangles");
		mo::ground g;
		const size_t before = held.load();
		held_most = before;
		const double from = seconds();
		if (!wait(g, zone))
			return check(false, std::string(name) + ": its ground");
		const double took = seconds() - from, most = double(held_most.load() - before) / 1e6, kept = double(held.load() - before) / 1e6;
		check(g.bytes() < 8'000'000 && kept < 8 && most < 12, std::string(name) + ": " + num(double(g.bytes()) / 1e6) + " MB (" + num(kept) + " held, " + num(most) + " at the most), ready in " + num(took * 1000, 0) + " ms");

		std::mt19937 rng(zone);
		std::uniform_real_distribution<double> one(0, 1);
		std::vector<double> upto;
		std::vector<uint32_t> floors, wet, steep, under;
		double area = 0;
		for (uint32_t i = 0; i < all.t.size(); ++i)
		{
			const co::triangle &t = all.t[i];
			double n[3];
			zone_triangles::normal(t, n);
			const double flat = std::fabs((t.p[1][0] - t.p[0][0]) * (t.p[2][2] - t.p[0][2]) - (t.p[1][2] - t.p[0][2]) * (t.p[2][0] - t.p[0][0])) / 2;
			if (flat < 1e-4)
				continue;
			if (zone_triangles::floor(t))
				floors.push_back(i), upto.push_back(area += flat);
			else if (t.terrain == co::kShallow || t.terrain == co::kDeep)
				wet.push_back(i);
			else if (n[1] > 0.7072)
				under.push_back(i);
			else if (std::fabs(n[1]) < 0.7070 && n[1] < 0)
				steep.push_back(i);
		}
		const auto on = [&](uint32_t i, double p[3]) {
			const co::triangle &t = all.t[i];
			const double s = std::sqrt(one(rng)), r = one(rng);
			for (int k = 0; k < 3; ++k)
				p[k] = (1 - s) * t.p[0][k] + s * (1 - r) * t.p[1][k] + s * r * t.p[2][k];
		};
		double worst = 0, up = -1;
		int none = 0;
		for (int k = 0; k < 1000; ++k)
		{
			const uint32_t i = floors[std::lower_bound(upto.begin(), upto.end(), one(rng) * area) - upto.begin()];
			double p[3];
			on(i, p);
			const float q[3] = { float(p[0]), float(p[1]), float(p[2]) };
			float y, n[3];
			if (!g.at(q, y, n))
			{
				none++;
				continue;
			}
			worst = std::max(worst, std::fabs(double(y) - p[1]));
			up = std::max(up, double(n[1]));
		}
		check(none <= 1 && worst < 0.001 && up < -0.7, std::string(name) + ": 1,000 points on its floors, " + num(worst * 1000) + " mm off at most, " + std::to_string(none) + " not found (on an edge)");

		// against every triangle over the point: the nearest floor, or none
		int wrong = 0, nothing = 0, asked = 0, two = 0;
		const auto compare = [&](double x, double y, double z) {
			const float q[3] = { float(x), float(y), float(z) };
			bool edge = false;
			const auto nearest = [&](double seam) {
				double best = 1e9;
				for (const hit &h : all.over(q[0], q[2], seam))
				{
					const double d = h.y - q[1];
					if (!h.floor)
						continue;
					edge = edge || std::fabs(d + mo::ground::kAbove) < 0.002 || std::fabs(d - mo::ground::kBelow) < 0.002;
					if (d >= -mo::ground::kAbove && d <= mo::ground::kBelow && std::fabs(d) < std::fabs(best))
						best = d;
				}
				return best;
			};
			// (a point on a seam's own width may go either way, and so may one at the reach's very end)
			const double best = nearest(0.0);
			if (std::fabs(best - nearest(0.002)) > 0.001 || edge)
				return;
			float gy, n[3];
			const bool found = g.at(q, gy, n);
			asked++;
			nothing += best == 1e9;
			if (found != (best != 1e9) || (found && std::fabs(std::fabs(double(gy) - q[1]) - std::fabs(best)) > 0.002))
				wrong++;
		};
		for (int k = 0; k < 150; ++k)
		{
			double p[3];
			on(floors[std::lower_bound(upto.begin(), upto.end(), one(rng) * area) - upto.begin()], p);
			compare(p[0], p[1] - 0.5, p[2]);
			compare(p[0], p[1] - 3.0, p[2]);
			compare(p[0], p[1] + 0.8, p[2]);
		}
		for (const std::vector<uint32_t> *kind : { &wet, &steep, &under })
			for (int k = 0; k < 40 && !kind->empty(); ++k)
			{
				double p[3];
				on((*kind)[size_t(one(rng) * double(kind->size() - 1))], p);
				compare(p[0], p[1], p[2]);
			}
		check(wrong == 0 && asked > 400, std::string(name) + ": " + std::to_string(asked) + " points over, under, in water, on steep faces and undersides: " + std::to_string(asked - wrong) + " as every triangle says, " + std::to_string(nothing) + " of them no floor");
		// two floors one over the other
		for (int k = 0; k < 4000 && two < 20; ++k)
		{
			double p[3];
			on(floors[size_t(one(rng) * double(floors.size() - 1))], p);
			float y, n[3];
			const float q[3] = { float(p[0]), float(p[1]) - 3.2f, float(p[2]) };
			if (!g.at(q, y, n) || y > p[1] - 2.0f)
				continue;
			const float upper[3] = { q[0], y, q[2] }, lower[3] = { q[0], float(p[1]), q[2] };
			float a, b;
			two++;
			if (!g.at(upper, a, n) || !g.at(lower, b, n) || std::fabs(a - y) > 0.001f || std::fabs(b - p[1]) > 0.001f)
				wrong = 99999;
		}
		check(wrong != 99999, std::string(name) + ": " + std::to_string(two) + " places with a floor 2 to 4.2 yalms over another: each found from its own height");

		// (points as feet ask for them: near each other, on the floor)
		std::vector<float> points;
		for (int k = 0; k < 4096; ++k)
		{
			double p[3];
			on(floors[std::lower_bound(upto.begin(), upto.end(), one(rng) * area) - upto.begin()], p);
			for (double v : p)
				points.push_back(float(v));
		}
		float sum = 0;
		const double looked = full_speed::best_of(0.2, [&] {
			const double start = seconds();
			for (int k = 0; k < 200'000; ++k)
			{
				float y = 0, n[3];
				g.at(&points[size_t(k % 4096) * 3], y, n);
				sum += y;
			}
			return seconds() - start;
		});
		check(std::isfinite(sum) && looked < 0.2, std::string(name) + ": " + num(looked / 200'000 * 1e9, 0) + " ns a lookup");
	}

	void test_thread()
	{
		mo::ground g;
		float y, n[3];
		const float p[3] = { 0, 0, 0 };
		check(g.zone() == 0 && !g.at(p, y, n) && g.bytes() == 0, "nothing asked for: no ground");
		g.want(245);
		g.want(230);
		bool other = false;
		for (const double from = seconds(); g.zone() != 230 && seconds() - from < 5;)
		{
			g.want(230);
			other = other || g.zone() == 245;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		check(g.zone() == 230 && !other, "Lower Jeuno, then at once San d'Oria: only San d'Oria's is ever there");
		// a point with ground in San d'Oria
		zone_triangles z;
		load(230, z);
		float on[3] = {};
		for (const co::triangle &t : z.t)
			if (zone_triangles::floor(t))
			{
				for (int k = 0; k < 3; ++k)
					on[k] = float((t.p[0][k] + t.p[1][k] + t.p[2][k]) / 3);
				if (g.at(on, y, n))
					break;
			}
		check(g.at(on, y, n), "there's ground at a point of it");
		g.want(0);
		check(!g.at(on, y, n) && g.zone() == 0, "in no zone: gone in the same call");
		check(wait(g, 230) && g.at(on, y, n), "back again: there again");
		g.want(245);
		check(!g.at(on, y, n) && g.zone() != 230, "another zone: the old one's gone in the same call");
		for (uint32_t zone : { 1000u, 1027u, 900u, 4000000000u })
		{
			check(!wait(g, zone, 0.3) && !g.at(on, y, n), "zone " + std::to_string(zone) + ": none, and no harm (" + g.status() + ")");
		}
		wait(g, 230);
		const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
		bool none = true;
		for (float bad : { nan, inf, -inf, 1e9f, -1e9f, 5000.0f, -5000.0f })
			for (int k = 0; k < 3; ++k)
			{
				float q[3] = { on[0], on[1], on[2] };
				q[k] = bad;
				none = none && !g.at(q, y, n);
			}
		check(none, "not a number, and far outside: no ground");
		double longest = 0;
		for (int k = 0; k < 12; ++k)
		{
			mo::ground h;
			h.want(k % 2 ? 100 : 120);
			std::this_thread::sleep_for(std::chrono::milliseconds(k * 6));
			const double from = seconds();
			h.stop();
			longest = std::max(longest, seconds() - from);
			none = none && h.zone() == 0;
		}
		check(longest < 1.0 && none, "stopped while it reads: done within " + num(longest * 1000, 0) + " ms");
		g.stop();
		check(!g.at(on, y, n) && g.bytes() == 0, "stopped: gone");
		// (the longest a call holds the game's thread, over many changes of zone)
		// (what the call itself waits for is there every round, Windows giving the processor to another program isn't)
		const double call = full_speed::best_of(0.004, [&] {
			mo::ground h;
			double most = 0;
			for (int k = 0; k < 400; ++k)
			{
				const double from = seconds();
				h.want(k % 40 < 20 ? 230 : 245);
				most = std::max(most, seconds() - from);
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
			return most;
		});
		check(call < 0.004, "asking for zones holds the game " + num(call * 1000) + " ms at most");
	}

	// Stopped while it reads and every processor it may use is busy: its thread, below normal, still ends soon (two
	// processors of this program's own, not the whole PC)
	void test_busy_stop()
	{
		DWORD_PTR mine = 0, all = 0;
		if (!GetProcessAffinityMask(GetCurrentProcess(), &mine, &all))
			return check(false, "which processors there are");
		DWORD_PTR two = 0;
		for (DWORD_PTR left = mine; left != 0 && (two == 0 || (two & (two - 1)) == 0); left &= left - 1)
			two |= left & (~left + 1);
		SetProcessAffinityMask(GetCurrentProcess(), two);
		double longest = 0;
		for (int k = 0; k < 4; ++k)
		{
			mo::ground g;
			g.want(125); // (the longest to read)
			std::this_thread::sleep_for(std::chrono::milliseconds(20 + k * 20));
			std::atomic<bool> quit { false };
			std::vector<std::thread> busy;
			for (int n = 0; n < 4; ++n)
				busy.emplace_back([&quit, until = seconds() + 2] { // (two seconds at most: without end, so was the wait)
					while (!quit.load(std::memory_order_relaxed) && seconds() < until)
						;
				});
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
			const double from = seconds();
			g.stop();
			longest = std::max(longest, seconds() - from);
			quit = true;
			for (std::thread &t : busy)
				t.join();
		}
		SetProcessAffinityMask(GetCurrentProcess(), mine);
		check(longest < 0.4, "stopped while it reads, the processors busy: done within " + num(longest * 1000, 0) + " ms");
	}
}

int main(int argc, char **argv)
{
	SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
	uintptr_t base = 0;
	const size_t size = dump::map(dump::kDumps[0], base);
	if (size == 0)
	{
		std::printf("no FFXiMain dump\n");
		return 2;
	}
	hifi::game::set_image(base, size);
	const struct
	{
		uint32_t zone;
		const char *name;
	} zones[] = { { 245, "Lower Jeuno" }, { 230, "Southern San d'Oria" }, { 237, "Metalworks" }, { 100, "West Ronfaure" }, { 103, "Valkurm Dunes" }, { 196, "Gusgen Mines" } };
	const bool every = argc > 1 && std::string(argv[1]) == "--all";
	if (!every)
	{
		for (const auto &z : zones)
			test_zone(z.zone, z.name);
		test_thread();
		test_busy_stop();
	}
	else
	{
		size_t big = 0, most = 0;
		double slow = 0;
		uint32_t big_zone = 0, most_zone = 0, slow_zone = 0, there = 0, over8 = 0;
		for (uint32_t zone = 1; zone < 300; ++zone)
		{
			mo::ground g;
			const size_t before = held.load();
			held_most = before;
			const double from = seconds();
			if (!wait(g, zone, 1.5))
			{
				std::printf("      %s\n", g.status().c_str());
				continue;
			}
			there++;
			over8 += g.bytes() > 8'000'000;
			const double took = seconds() - from;
			const size_t peak = held_most.load() - before;
			if (g.bytes() > big)
				big = g.bytes(), big_zone = zone;
			if (peak > most)
				most = peak, most_zone = zone;
			if (took > slow)
				slow = took, slow_zone = zone;
		}
		check(there > 280 && big < 14'000'000 && most < 20'000'000 && slow < 1.0, std::to_string(there) + " zones (" + std::to_string(over8) + " over 8 MB): the biggest " + num(double(big) / 1e6) + " MB (" + std::to_string(big_zone) + "), at the most " + num(double(most) / 1e6) + " MB while read (" + std::to_string(most_zone) + "), the slowest " + num(slow * 1000, 0) + " ms (" + std::to_string(slow_zone) + ")");
	}
	std::printf("%d passed, %d failed\n", passes, failures);
	return failures != 0;
}
