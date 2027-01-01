/*
 * Offline test of the character motion solver (src/motion, docs/character-motion.md): the seven bodies from the
 * installed game's files, and adjust() against the recordings of the approved demo (research/motion-demo check.js
 * record, build\motion\gold_*.bin; those checks are skipped, and said so, when the recordings aren't there).
 *
 *   build\motion_test.exe
 */

#include "motion_scenes.hpp"
#include "../src/bake/dat.hpp"
#include "../src/motion/stance.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>
#include <functional>
#include "full_speed.hpp"

namespace mo = hifi::motion;

namespace
{
	using namespace scenes;
	int failures = 0, passes = 0;
	void check(bool ok, const std::string &what)
	{
		if (!ok)
			failures++;
		else
			passes++;
		std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
	}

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
	// ------------------------------------------------------------------------------------------------ the solver
	std::string num(double v, int digits = 3)
	{
		char t[32];
		std::snprintf(t, sizeof(t), "%.*f", digits, v);
		return t;
	}
	void golden(const mo::skeleton &sk, mo::body b, const char *which, std::initializer_list<const char *> list, const mo::options &o, bool head_and_loose)
	{
		// (the demo counts a knee's 1 to 62 degrees from how she stands, not from the skeleton's rest pose)
		const float stands[2][2] = { { -2.20f, -2.35f }, { 2.99f, 3.20f } };
		b.legs[0].reach = b.legs[1].reach = 0; // (and it lets a leg lock straight)
		for (int i = 0; i < 2; ++i)
			for (int k = 0; k < 2; ++k)
				b.legs[i].least[k] = (stands[i][k] + 1.0f) / 57.29578f, b.legs[i].most[k] = (stands[i][k] + 62.0f) / 57.29578f;
		for (uint32_t c = 0; c < b.chain_count; ++c) // (its livelier tail)
			if (b.chains[c].kind == mo::part::tail)
				b.chains[c].stiff = 260, b.chains[c].drag = 30, b.chains[c].push = 12, b.chains[c].fastest = 1e6f;
		for (const char *scene : list)
		{
			recording r;
			if (!r.load(kRecordings + "gold_" + which + "_" + scene + ".bin"))
			{
				std::printf("----  no recording of the demo's %s (%s): not compared\n", scene, which);
				continue;
			}
			const scenes::ground g(scene);
			how h;
			h.o = o;
			h.o.weight = false; // (the demo had none)
			const played p = play(r, sk, b, &g, h);
			float far = 0, turn = 0, tip = 0;
			uint32_t far_at = 0, far_bone = 0, turn_at = 0, turn_bone = 0;
			std::vector<uint8_t> bones = { 0, 1, 2, 3 };
			for (const mo::leg &l : b.legs)
				for (uint8_t k : { l.hip, l.knee[0], l.knees == 2 ? l.knee[1] : l.knee[0], l.ankle, l.toe })
					bones.push_back(k);
			if (head_and_loose)
				bones.push_back(b.chest), bones.push_back(b.neck), bones.push_back(b.head);
			for (size_t n = 0; n < p.out.size(); ++n)
			{
				for (uint8_t k : bones)
				{
					const float d = apart(p.out[n][k], r.demo(p.at[n])[k]), a = angle(p.out[n][k], r.demo(p.at[n])[k]);
					if (d > far)
						far = d, far_at = p.at[n], far_bone = k;
					if (a > turn)
						turn = a, turn_at = p.at[n], turn_bone = k;
				}
				if (head_and_loose)
					for (uint32_t c = 0; c < b.chain_count; ++c)
						for (uint32_t k = 0; k < b.chains[c].count; ++k)
							tip = std::max(tip, apart(p.out[n][b.chains[c].bone[k]], r.demo(p.at[n])[b.chains[c].bone[k]]));
			}
			// (looking at something, the demo's head stopped as short of it as the animation holds the head low: 5 degrees)
			// (a step begun in the middle of another no longer jumps to the ground first, as the demo's did on the hill)
			check(p.left_alone == 0 && far < (std::string(scene) == "hill" ? 0.015f : 0.01f) && turn < (std::string(scene) == "look" ? 6.0f : std::string(scene) == "hill" ? 2.0f : 1.0f), std::string("the demo's ") + scene + " (" + which + "): furthest " + num(far * 100, 2) + " cm (bone " + std::to_string(far_bone) + " at " +
				num(far_at / 120.0, 2) + " s), " + num(turn, 2) + " degrees (bone " + std::to_string(turn_bone) + " at " + num(turn_at / 120.0, 2) + " s)");
			if (head_and_loose)
				check(tip < 0.02f, std::string("  its loose parts: furthest ") + num(tip * 100, 2) + " cm");
		}
	}

	void test_feet()
	{
		mo::skeleton sk;
		mo::body b;
		if (!load_body("mithra", sk, b))
			return;
		mo::options o;
		o.head = o.loose = false;
		golden(sk, b, "feet", { "run", "rocks", "hill", "duel", "moving" }, o, false);
		for (const char *scene : scenes::kScenes)
		{
			recording r;
			if (!r.load(kRecordings + "in_mithra_" + scene + ".bin"))
				continue;
			const scenes::ground g(scene);
			how h;
			h.o = o;
			h.measured = true;
			const played p = play(r, sk, b, &g, h);
			const measures m = measure(r, &p, sk, b, g);
			const std::string s = scene;
			const bool uneven = s == "rocks" || s == "hill";
			check(p.left_alone == 0 && m.slide <= m.game_slide * 0.667 + kSlideLeft, s + ": planted feet slide " + num(m.slide, 2) + " yalms a second, the game " + num(m.game_slide, 2));
			check(m.ankle < (uneven ? 15.5 : 24.5), s + ": ankles at most " + num(m.ankle, 1) + " degrees from the game's");
			check(m.knee_min > -4.0 && m.knee_max < b.legs[0].most[0] * 57.29578 + 0.5 && m.knee_off < 0.5, s + ": knees " + num(m.knee_min, 1) + " to " + num(m.knee_max, 1) + " degrees, " + num(m.knee_off, 2) + " off their hinge");
			check(m.bone < 0.0002, s + ": every bone as long as it was (" + num(m.bone * 1000, 3) + " mm)");
			// a scaled character (a child, a large NPC): the same, its feet on the ground
			for (float scale : { 0.7f, 1.4f })
			{
				how z = h;
				z.scale = scale;
				if (s == "stairs" || s == "duel")
					continue;
				const played q = play(r, sk, b, &g, z);
				const measures n = measure(r, &q, sk, b, g, scale);
				float size = 0;
				for (const auto &f : q.out)
					for (int k = 0; k < 3; ++k)
						size = std::max(size, std::fabs(std::hypot(f[b.head].m[k * 3], f[b.head].m[k * 3 + 1], f[b.head].m[k * 3 + 2]) - scale));
				check(q.left_alone == 0 && n.bone < 0.0003 && size < 0.001f, s + ", " + num(scale, 1) + " its size: bones and scale kept");
				// standing still at the end: both feet at the height they have on flat ground
				if (s == "rocks")
				{
					float worst = 0;
					const auto &e = q.out.back();
					for (const mo::leg &l : b.legs)
					{
						float y, nn[3];
						g.at(&e[l.toe].m[9], y, nn);
						const float flat = r.step(r.steps - 1)[2] - r.pose(r.steps - 1)[l.toe].m[10];
						worst = std::max(worst, std::fabs(y - e[l.toe].m[10] - flat * scale));
					}
					check(worst < 0.03f * scale, "  its toes on the ground, " + num(worst * 100, 1) + " cm off");
				}
			}
		}
	}

	mo::bone turned_about(const mo::bone &x, const float o[3], float a) // (about +y through o)
	{
		mo::bone r = x;
		const float c = std::cos(a), s = std::sin(a);
		for (int k = 0; k < 4; ++k)
		{
			const float px = x.m[k * 3] - (k == 3 ? o[0] : 0), pz = x.m[k * 3 + 2] - (k == 3 ? o[2] : 0);
			r.m[k * 3] = px * c + pz * s + (k == 3 ? o[0] : 0), r.m[k * 3 + 2] = -px * s + pz * c + (k == 3 ? o[2] : 0);
		}
		return r;
	}
	void facing(const mo::bone &head, const mo::body &b, float &yaw, float &up)
	{
		float d[3] = {};
		for (int k = 0; k < 3; ++k)
			d[k] = b.face[0] * head.m[k] + b.face[1] * head.m[3 + k] + b.face[2] * head.m[6 + k];
		yaw = std::atan2(-d[2], d[0]) * 57.29578f, up = std::atan2(-d[1], std::hypot(d[0], d[2])) * 57.29578f;
	}

	void test_head_and_loose()
	{
		mo::skeleton sk;
		mo::body b;
		for (const want_body &w : kBodies)
		{
			recording r;
			if (!load_body(w.name, sk, b) || !r.load(kRecordings + "in_" + w.name + "_run.bin"))
				continue;
			float yaw, up;
			facing(r.pose(0)[b.head], b, yaw, up);
			check(std::fabs(yaw) < 25 && std::fabs(up) < 25, std::string(w.name) + ": standing, the head looks ahead (" + num(yaw, 1) + ", " + num(up, 1) + " degrees)");
		}
		load_body("mithra", sk, b);
		golden(sk, b, "all", { "run", "rocks", "hill", "duel", "moving", "look" }, mo::options(), true);

		recording duel, run;
		if (!duel.load(kRecordings + "in_mithra_duel.bin") || !run.load(kRecordings + "in_mithra_run.bin"))
			return;
		const scenes::ground flat("run");
		auto s = std::make_unique<mo::state>();
		std::vector<mo::bone> out(run.bones), other(run.bones), held(run.bones);
		mo::input in;
		const auto begin = [&](const recording &r, uint32_t i) {
			in = mo::input();
			r.fill(i, in);
			in.sk = &sk, in.b = &b, in.ground = &flat, in.dt = 1.0 / 120;
			in.velocity[0] = in.velocity[1] = in.velocity[2] = 0;
		};
		mo::options no_head;
		no_head.head = no_head.loose = false;
		for (float swing : { 0.0f, 1.0f })
			for (float height : { 0.3f, 3.5f })
			{
				begin(duel, 60);
				in.moving = 0, in.swing = swing, in.swing_legs = 0, in.look = true, in.fighting = true;
				in.target[0] = in.root[0] + 2, in.target[1] = in.root[1] - height, in.target[2] = in.root[2];
				*s = mo::state();
				mo::adjust(*s, in, no_head, out.data());
				const float a = angle(out[b.chest], in.pose[b.chest]), rise = in.pose[b.neck].m[9] - out[b.neck].m[9];
				check(swing == 0 ? a < 0.1f : a > 5 && a < 15.1f && (height > 1) == (rise > 0), std::string(swing == 0 ? "no swing" : "a swing") + " at something " + num(height, 1) + " tall: the chest tilts " + num(a, 1) + " degrees" + (swing == 0 ? "" : rise > 0 ? ", back" : ", forward"));
			}
		mo::options only_head;
		only_head.loose = only_head.feet = only_head.body = false;
		const auto watch = [&](float degrees, float seconds, float &yaw, float &up) { // (a target that many degrees round to the side, 2 yalms off, 1.4 up)
			const float a = degrees / 57.29578f + in.yaw;
			in.target[0] = in.root[0] + 2 * std::cos(a), in.target[1] = in.root[1] - 1.4f, in.target[2] = in.root[2] - 2 * std::sin(a);
			for (int n = 0; n < int(seconds * 120); ++n)
				mo::adjust(*s, in, only_head, out.data());
			facing(out[b.head], b, yaw, up);
			yaw = std::remainder(yaw - in.yaw * 57.29578f, 360.0f);
		};
		begin(run, 0);
		in.look = true;
		*s = mo::state();
		float yaw, up, base, most = 0, least = 999;
		facing(in.pose[b.head], b, base, up);
		watch(50, 2, yaw, up);
		check(std::fabs(yaw - 50) < 6, "a target at 50 degrees: the head at " + num(yaw, 1));
		watch(170, 2, yaw, up);
		for (float a = 170; a <= 190; a += 0.5f)
			watch(a, 0.05f, yaw, up), most = std::max(most, yaw), least = std::min(least, yaw);
		check(most < 92 + std::fabs(base) && least > 60, "round behind, 170 to 190 degrees: the head stays on its side, " + num(least, 1) + " to " + num(most, 1));
		// the game's own look half way there already
		watch(40, 2, yaw, up);
		held.assign(in.pose, in.pose + run.bones);
		for (uint32_t k = b.neck; k < run.bones; ++k)
			for (uint32_t p = k;; p = sk.parent[p])
			{
				if (p == b.neck)
				{
					held[k] = turned_about(in.pose[k], &in.pose[b.neck].m[9], 25 / 57.29578f);
					break;
				}
				if (p < b.neck)
					break;
			}
		in.pose = held.data();
		float with_look;
		watch(40, 2, with_look, up);
		check(std::fabs(with_look - 40) < 6, "with the game's own look of 25 degrees in the pose: the head at " + num(with_look, 1) + ", without at " + num(yaw, 1));
		// nothing to look at, turning: the head goes first
		begin(run, 0);
		*s = mo::state();
		mo::options body_and_head;
		body_and_head.loose = body_and_head.feet = false;
		mo::adjust(*s, in, body_and_head, out.data());
		in.yaw += 1.2f;
		for (uint32_t k = 0; k < run.bones; ++k)
			held[k] = turned_about(run.pose(0)[k], in.root, 1.2f);
		in.pose = held.data();
		float ahead = 0;
		for (int n = 0; n < 24; ++n)
		{
			mo::adjust(*s, in, body_and_head, out.data());
			float h, u;
			facing(out[b.head], b, h, u);
			ahead = std::max(ahead, h - base - s->yaw * 57.29578f);
		}
		check(ahead > 4, "a turn: the head up to " + num(ahead, 1) + " degrees ahead of the body");

		double worst_tail = 0;
		for (const want_body &w : kBodies)
		{
			if (!load_body(w.name, sk, b))
				continue;
			double tail = 0, under = 0, in_leg = 0;
			for (const char *scene : scenes::kScenes)
			{
				recording r;
				if (!r.load(kRecordings + "in_" + w.name + "_" + scene + ".bin"))
					continue;
				const scenes::ground g(scene);
				how h;
				h.measured = true;
				const played p = play(r, sk, b, &g, h);
				tail = std::max(tail, measure(r, &p, sk, b, g).tail);
				for (size_t n = 60; n < p.out.size(); ++n)
					for (uint32_t c = 0; c < b.chain_count; ++c)
						for (uint32_t k = 1; k < b.chains[c].count; ++k)
						{
							const mo::bone &x = p.out[n][b.chains[c].bone[k]], &was = r.pose(p.at[n])[b.chains[c].bone[k]];
							float y, nn[3];
							g.at(&x.m[9], y, nn);
							float y0;
							g.at(&was.m[9], y0, nn);
							under = std::max<double>(under, (x.m[10] - y) - std::max(0.0f, was.m[10] - y0));
							if (b.chains[c].kind != mo::part::cloth)
								continue;
							for (const mo::leg &l : b.legs)
							{
								const uint8_t ks = l.knee[l.knees - 1], ends[3] = { l.hip, ks, l.ankle };
								const auto depth = [&](const mo::bone *f, const mo::bone &q, int part) {
									const float *a = &f[ends[part]].m[9], *e = &f[ends[part + 1]].m[9], *o = &q.m[9];
									float w2 = 0, d = 0;
									for (int i = 0; i < 3; ++i)
										w2 += (e[i] - a[i]) * (e[i] - a[i]), d += (o[i] - a[i]) * (e[i] - a[i]);
									d = std::clamp(d / w2, 0.0f, 1.0f);
									float s2 = 0;
									for (int i = 0; i < 3; ++i)
										s2 += std::pow(o[i] - a[i] - (e[i] - a[i]) * d, 2.0f);
									return (part ? 0.06f : 0.085f) * l.length / 0.834f - std::sqrt(s2);
								};
								for (int part = 0; part < 2; ++part)
									in_leg = std::max<double>(in_leg, depth(p.out[n].data(), x, part) - std::max(0.0f, depth(r.pose(p.at[n]), was, part)));
							}
						}
			}
			worst_tail = std::max(worst_tail, tail);
			check(tail < 12, std::string(w.name) + ": the tail's end at most " + num(tail, 1) + " yalms a second");
			check(under < 0.01 && in_leg < 0.01, std::string(w.name) + ": loose parts at most " + num(under * 100, 1) + " cm further under the ground, " + num(in_leg * 100, 1) + " cm further into a leg than the game's");
		}
	}

	constexpr double kSteepLeft = 0.045, kSteepStop = 0.3; // (yalms; seconds, over the walk's three stops)
	// Up, down and across a hillside steeper than the demo's: the ankles where the ground has them, bar what the leg's
	// stretch at the end of a step takes on level ground
	void test_steep()
	{
		for (const want_body &w : kBodies)
		{
			mo::skeleton sk;
			mo::body b;
			if (!load_body(w.name, sk, b))
				continue;
			// how high the planted ankles are over the pose's own height from the ground, on average
			const auto high = [&](const mo::surface &g, float yaw, double &stop) {
				recording r;
				const float to[3] = { 0, 0, 0 };
				if (!r.load(kRecordings + "in_" + w.name + "_stairs.bin") || !r.move(g, to, yaw, 0))
					return 1e9;
				how h;
				h.measured = true;
				const played p = play(r, sk, b, &g, h);
				double sum = 0;
				double hung[2] = {}; // (over 5 cm up while it stands)
				int n = 0;
				for (uint32_t i = 0; i < r.steps; ++i)
					for (int k = 0; k < 2; ++k)
					{
						if (!(p.held[i] >> k & 1))
							continue;
						const mo::bone &a = p.out[i][b.legs[k].ankle], &t = p.out[i][b.legs[k].toe];
						const float mid[3] = { (a.m[9] + t.m[9]) / 2, a.m[10], (a.m[11] + t.m[11]) / 2 };
						float y, normal[3];
						g.at(mid, y, normal);
						const double off = double(y) - a.m[10] - (r.step(i)[2] - r.pose(i)[b.legs[k].ankle].m[10]);
						const float *v = r.step(i);
						if (std::hypot(v[5], v[7]) > 0.05f)
							sum += std::max(0.0, off), n++;
						else if (off > 0.05)
							hung[k] += 1.0 / 120;
					}
				stop = std::max({ stop, hung[0], hung[1] });
				return n ? sum / n : 1e9;
			};
			double none = 0, stop = 0, worst = 0;
			const double level = high(scenes::ground("run"), 0, none);
			for (const float yaw : { 0.0f, 1.5708f, 3.14159f })
				worst = std::max(worst, high(steep_hill(), yaw, stop));
			check(worst < level + kSteepLeft && stop < kSteepStop, std::string(w.name) + ": on a steep hill planted feet hang " + num(worst * 100, 1) + " cm, on the level " + num(level * 100, 1) + "; after its stops a foot hangs " + num(stop, 2) + " s in all at most");
		}
	}

	// What the branch review found: running without getting anywhere, a ledge beside a foot, a start where no feet are wanted
	void test_review()
	{
		mo::skeleton sk;
		mo::body b;
		if (!load_body("mithra", sk, b))
			return;
		recording run, stand;
		if (!run.load(kRecordings + "in_mithra_run.bin") || !stand.load(kRecordings + "in_mithra_look.bin"))
			return;
		const auto fresh = [] { auto s = std::make_unique<mo::state>(); std::memset(s.get(), 0, sizeof(mo::state)); return s; };
		{
			// standing, a run, and from `hit` on the same run held where it is (at several moments of a step: a foot is down in some)
			uint32_t from = 0;
			while (from + 240 < run.steps && !(run.step(from)[8] >= 1.0f && run.step(from + 239)[8] >= 1.0f && std::hypot(run.step(from)[5], run.step(from)[7]) > 1.0f))
				from++;
			const scenes::ground flat("run");
			std::vector<mo::bone> pose(run.bones), out(run.bones);
			double off = 0;
			int looked = 0;
			for (uint32_t hit = from + 30; hit < from + 90 && from + 240 < run.steps; hit += 6)
			{
				auto s = fresh();
				const float *v0 = run.step(hit);
				for (uint32_t i = 0; i < from + 240; ++i)
				{
					const float *v = run.step(i);
					mo::input in;
					run.fill(i, in);
					pose.assign(run.pose(i), run.pose(i) + run.bones);
					if (i >= hit)
					{
						for (mo::bone &p : pose)
							for (int k = 0; k < 3; ++k)
								p.m[9 + k] += v0[1 + k] - v[1 + k];
						std::memcpy(in.root, v0 + 1, 12);
						in.velocity[0] = in.velocity[1] = in.velocity[2] = 0;
					}
					in.pose = pose.data(), in.sk = &sk, in.b = &b, in.ground = &flat, in.stride = -1, in.dt = i ? 1.0 / 120 : 0;
					mo::adjust(*s, in, mo::options(), out.data());
					if (i > hit + 48 && std::fabs(s->yaw - in.yaw) < 0.02f) // (in its turn the body follows a little later, on purpose)
						for (const mo::leg &l : b.legs)
							off = std::max<double>(off, apart(out[l.ankle], pose[l.ankle])), looked++;
				}
			}
			check(looked > 500 && off < 0.2, "running against a wall: the legs run on, an ankle " + num(off * 100, 1) + " cm from the game's at most");
		}
		mo::input in;
		stand.fill(0, in);
		in.sk = &sk, in.b = &b;
		const float fwd[2] = { std::cos(in.yaw), -std::sin(in.yaw) };
		const auto ahead = [&](const float *p) { return (p[0] - in.root[0]) * fwd[0] + (p[2] - in.root[2]) * fwd[1]; };
		{
			struct ledge : mo::surface // (the ground, and a top 60 cm over it from `edge` on)
			{
				float root[3], fwd[2], edge;
				bool at(const float p[3], float &y, float n[3]) const override
				{
					y = root[1] - ((p[0] - root[0]) * fwd[0] + (p[2] - root[2]) * fwd[1] > edge ? 0.6f : 0.0f);
					n[0] = n[2] = 0, n[1] = -1;
					return true;
				}
			} g;
			std::memcpy(g.root, in.root, 12), std::memcpy(g.fwd, fwd, 8);
			const mo::bone *p = stand.pose(0);
			float ankle = -9, toe = -9;
			for (const mo::leg &l : b.legs)
				ankle = std::max(ankle, ahead(&p[l.ankle].m[9])), toe = std::max(toe, ahead(&p[l.toe].m[9]));
			g.edge = ankle + (toe - ankle) * 0.7f;
			auto s = fresh();
			std::vector<mo::bone> out(stand.bones);
			double up = 0;
			for (int i = 0; i < 120; ++i)
			{
				in.ground = &g, in.dt = i ? 1.0 / 60 : 0;
				mo::adjust(*s, in, mo::options(), out.data());
				for (const mo::leg &l : b.legs)
					up = std::max<double>(up, p[l.ankle].m[10] - out[l.ankle].m[10]);
			}
			check(toe > ankle && up < 0.05, "a ledge 60 cm up under a toe: the foot stays down (" + num(up * 100, 1) + " cm up at most)");
		}
		{
			struct below : mo::surface // (she stands on something the zone's ground doesn't have)
			{
				float y0;
				bool at(const float *, float &y, float n[3]) const override { y = y0, n[0] = n[2] = 0, n[1] = -1; return true; }
			} g;
			g.y0 = in.root[1] + 0.5f;
			auto s = fresh();
			std::vector<mo::bone> out(stand.bones);
			double off = 0;
			for (int i = 0; i < 20; ++i)
			{
				in.ground = &g, in.dt = i ? 1.0 / 60 : 0;
				mo::adjust(*s, in, mo::options(), out.data());
				for (const mo::leg &l : b.legs)
					off = std::max<double>(off, apart(out[l.ankle], in.pose[l.ankle]));
			}
			check(off < 0.02, "first seen on a crate the ground doesn't have: the feet the game's from the first frame (" + num(off * 100, 1) + " cm off at most)");
		}
	}

	// Bones the game has shrunk to nothing (hair and ears under a hat: a real Mithra's 89 to 93): the rest is corrected
	// as without them, and they stay at nothing. And real characters as the running game had them (build\motion\live_*.bin,
	// made from research/ffxi-re/data/livechars; skipped when they aren't there)
	void test_hidden_bones()
	{
		mo::skeleton sk;
		mo::body b;
		recording r;
		if (!load_body("mithra", sk, b) || !r.load(kRecordings + "in_mithra_run.bin"))
			return;
		const scenes::ground flat("run");
		auto s1 = std::make_unique<mo::state>(), s2 = std::make_unique<mo::state>();
		std::memset(s1.get(), 0, sizeof(mo::state)), std::memset(s2.get(), 0, sizeof(mo::state));
		std::vector<mo::bone> pose, whole(r.bones), out(r.bones);
		uint32_t did = 0, steps = 0;
		double off = 0, left = 0;
		for (uint32_t i = 0; i < r.steps; i += 2, ++steps)
		{
			mo::input in;
			r.fill(i, in);
			in.sk = &sk, in.b = &b, in.ground = &flat, in.stride = -1, in.dt = i ? 1.0 / 60 : 0;
			mo::adjust(*s1, in, mo::options(), whole.data());
			pose.assign(r.pose(i), r.pose(i) + r.bones);
			for (uint32_t k = 89; k < 94; ++k)
				std::memset(pose[k].m, 0, 9 * sizeof(float));
			in.pose = pose.data();
			did += mo::adjust(*s2, in, mo::options(), out.data());
			for (uint32_t k = 0; k < r.bones; ++k)
				if (k >= 89 && k < 94)
					for (int c = 0; c < 9; ++c)
						left = std::max<double>(left, std::fabs(out[k].m[c]));
				else if (k != 65)
					off = std::max<double>(off, apart(out[k], whole[k]));
		}
		check(did == steps && off < 1e-4 && left == 0, "bones shrunk to nothing: corrected in " + std::to_string(did) + " of " + std::to_string(steps) + " frames, as without them to " + num(off * 1000, 2) + " mm");

		for (const char *name : { "20261024-012100_99", "20261024-012100_108", "20261024-012100_107", "20261030-183337_108", "20261030-183419_108", "20261030-183626_108" })
		{
			std::ifstream f(kRecordings + "live_" + name + ".bin", std::ios::binary);
			uint32_t bones = 0;
			float root[3];
			if (!f.read(reinterpret_cast<char *>(&bones), 4) || !f.read(reinterpret_cast<char *>(root), 12))
				continue;
			std::vector<mo::bone> live(bones), made(bones);
			f.read(reinterpret_cast<char *>(live.data()), std::streamsize(bones * sizeof(mo::bone)));
			for (const want_body &w : kBodies)
			{
				if (w.bones != bones || std::string(w.name) == "elvaan_f" || !load_body(w.name, sk, b))
					continue;
				auto s = std::make_unique<mo::state>();
				std::memset(s.get(), 0, sizeof(mo::state));
				mo::input in;
				in.sk = &sk, in.b = &b, in.pose = live.data();
				std::memcpy(in.root, root, 12);
				const float dir[2] = { live[b.legs[0].toe].m[9] - live[b.legs[0].ankle].m[9], live[b.legs[0].toe].m[11] - live[b.legs[0].ankle].m[11] };
				in.yaw = std::atan2(-dir[1], dir[0]);
				in.look = true;
				in.target[0] = root[0] - dir[1] * 20, in.target[1] = root[1] - 1.2f, in.target[2] = root[2] + dir[0] * 20;
				bool all = true;
				for (int i = 0; i < 90; ++i)
				{
					in.dt = i ? 1.0 / 60 : 0;
					all = mo::adjust(*s, in, mo::options(), made.data()) && all;
				}
				check(all && angle(made[b.head], live[b.head]) > 25, std::string("a real ") + w.name + " from the running game (" + name + "): corrected, its head turns " + num(angle(made[b.head], live[b.head]), 0) + " degrees");
			}
		}
	}

	void test_time()
	{
		std::vector<recording> all;
		mo::skeleton sk[7];
		mo::body b[7];
		int n = 0;
		for (const want_body &w : kBodies)
		{
			recording r;
			if (load_body(w.name, sk[n], b[n]) && r.load(kRecordings + "in_" + w.name + "_" + scenes::kScenes[n] + ".bin"))
				all.push_back(std::move(r)), n++;
		}
		if (n != 7)
			return;
		for (int hz : { 60, 30 })
		{
			std::vector<double> took;
			const scenes::ground g("run"); // (the ground is timed where it is: the game's)
			const double limit = hz == 60 ? 0.4 : 0.8;
			const double middle = full_speed::best_of(limit, [&] {
			std::vector<mo::state> s(24);
			std::vector<mo::bone> out(mo::kMaxBones);
			took.clear();
			for (uint32_t frame = 0; frame < 1000; ++frame)
			{
				const auto start = std::chrono::steady_clock::now();
				for (uint32_t c = 0; c < 24; ++c)
				{
					const recording &r = all[c % 7];
					mo::input in;
					r.fill((frame * (120 / hz) + c * 40) % r.steps, in);
					in.sk = &sk[c % 7], in.b = &b[c % 7], in.ground = &g, in.stride = -1, in.dt = 1.0 / hz;
					mo::adjust(s[c], in, mo::options(), out.data());
				}
				took.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
			}
			std::sort(took.begin(), took.end());
			return took[500];
			});
			check(middle < limit, "24 characters at " + std::to_string(hz) + " frames a second: " + num(middle) + " ms a frame (1 in 100 over " + num(took[990]) + ")");
		}
	}

	// Shaking: how sharply a knee's path (against the actor) turns from step to step, its third difference
	void test_shaking()
	{
		for (const want_body &w : kBodies)
		{
			mo::skeleton sk;
			mo::body b;
			if (!load_body(w.name, sk, b))
				continue;
			float usual[2] = {}, most[2] = {};
			for (const char *scene : scenes::kScenes)
			{
				recording r;
				if (!r.load(kRecordings + "in_" + w.name + "_" + scene + ".bin"))
					continue;
				const scenes::ground g(scene);
				how h;
				h.measured = true;
				const played p = play(r, sk, b, &g, h);
				for (int ours = 0; ours < 2; ++ours)
				{
					std::vector<float> all;
					for (size_t n = 3; n < p.out.size(); ++n)
						for (const mo::leg &l : b.legs)
						{
							float d[3] = {};
							const float by[4] = { -1, 3, -3, 1 };
							for (int k = 0; k < 4; ++k)
							{
								const mo::bone *f = ours ? p.out[n - 3 + k].data() : r.pose(uint32_t(n - 3 + k));
								for (int c = 0; c < 3; ++c)
									d[c] += by[k] * (f[l.knee[l.knees - 1]].m[9 + c] - r.step(uint32_t(n - 3 + k))[1 + c]);
							}
							all.push_back(std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]));
						}
					std::sort(all.begin(), all.end());
					most[ours] = std::max(most[ours], all.back());
					usual[ours] = std::max(usual[ours], all[all.size() * 95 / 100]);
				}
			}
			// (1.7 for the Tarutaru: the demo's stairs have her glide up a ramp between the steps, as the game never does)
			check(usual[1] < usual[0] * 1.7f && most[1] < std::max(0.1f, most[0] * 1.15f), std::string(w.name) + ": the knees' shaking, 95 in 100 under " + num(usual[1] * 1000, 0) + " mm, the game " + num(usual[0] * 1000, 0) + "; the most " + num(most[1] * 1000, 0) + ", the game " + num(most[0] * 1000, 0));
		}
	}

	void test_stops()
	{
		mo::skeleton sk;
		mo::body b;
		if (!load_body("mithra", sk, b))
			return;
		struct stop
		{
			const char *scene;
			double from, to, limit;
		};
		for (const stop &t : { stop { "run", 4.3, 5.75, 0.40 }, stop { "run", 9.1, 10.9, 0.40 }, stop { "stairs", 2.6, 4.7, 0.60 }, stop { "rocks", 3.0, 5.1, 0.60 }, stop { "rocks", 7.9, 10.8, 0.60 } })
		{
			recording r;
			if (!r.load(kRecordings + "in_mithra_" + t.scene + ".bin"))
				continue;
			const scenes::ground g(t.scene);
			how h;
			h.measured = true;
			h.o.loose = h.o.head = false;
			const played p = play(r, sk, b, &g, h);
			double last = 0;
			int moves[2] = {};
			bool was[2] = { true, true };
			for (size_t n = size_t(t.from * 120) + 1; n < size_t(t.to * 120) && n < p.out.size(); ++n)
				for (int k = 0; k < 2; ++k)
				{
					const uint8_t toe = b.legs[k].toe;
					const float v = apart(p.out[n][toe], p.out[n - 1][toe]) * 120;
					if (v > 0.25f)
						last = std::max(last, n / 120.0 - t.from);
					if (v > 0.5f && !was[k])
						moves[k]++;
					if (v > 0.5f || v < 0.1f)
						was[k] = v > 0.5f;
				}
			check(last <= t.limit && moves[0] <= 1 && moves[1] <= 1, std::string(t.scene) + ", the stop at " + num(t.from, 1) + " s: feet still after " + num(last, 2) + " s, steps begun after it " + std::to_string(moves[0]) + " and " + std::to_string(moves[1]));
		}
	}

	// Turned on the spot, standing: the feet step round after the body, one at a time and each once, and don't stay
	// crossed under it (Alex, 2026-12-31). A turn too small to see leaves them where they are
	void test_turns()
	{
		for (const want_body &w : kBodies)
		{
			mo::skeleton sk;
			mo::body b;
			recording r;
			if (!load_body(w.name, sk, b) || !r.load(kRecordings + "in_" + w.name + "_look.bin"))
				continue;
			struct flat : mo::surface
			{
				float y0 = 0;
				bool at(const float *, float &y, float n[3]) const override { y = y0, n[0] = n[2] = 0, n[1] = -1; return true; }
			} ground;
			ground.y0 = r.step(0)[2];
			const float z = b.legs[0].length / 0.833885f;
			const auto gap = [&](const std::vector<mo::bone> &p, float yaw) { // (the feet's, across the way it faces)
				const float *m = p[b.legs[1].ankle].m, *n = p[b.legs[0].ankle].m;
				return (m[9] - n[9]) * std::sin(yaw) + (m[11] - n[11]) * std::cos(yaw);
			};
			double off = 0, narrow = 1, last = 0, small = 0;
			int steps = 0, together = 0;
			for (const int degrees : { 10, -10, 30, -30, 45, -45, 60, -60, 75, -75, 90, -90, 135, 180 })
				for (const float seconds : { 0.1f, 0.25f, 0.6f })
				{
					auto s = std::make_unique<mo::state>();
					std::memset(s.get(), 0, sizeof(*s));
					std::vector<mo::bone> pose(r.bones), out(r.bones), was;
					const int turning = int(std::lround(seconds * 60));
					float yaw = 0;
					int begun[2] = {};
					bool moves[2] = {};
					for (int f = 0; f < 240; ++f)
					{
						if (f >= 60 && f < 60 + turning)
							yaw += float(degrees) / 57.29578f / float(turning);
						// (the pose of one moment: what the feet do is the solver's alone)
						const float about[3] = { r.step(0)[1], r.step(0)[2], r.step(0)[3] };
						for (uint32_t k = 0; k < r.bones; ++k)
							pose[k] = turned_about(r.pose(0)[k], about, yaw);
						mo::input in;
						r.fill(0, in);
						in.sk = &sk, in.b = &b, in.pose = pose.data(), in.ground = &ground;
						in.yaw += yaw;
						in.velocity[0] = in.velocity[1] = in.velocity[2] = 0;
						in.moving = in.swing = in.swing_legs = 0, in.walks = 0, in.look = in.fighting = false;
						in.dt = f ? 1.0 / 60 : 0.0;
						was = out;
						if (!mo::adjust(*s, in, mo::options(), out.data()))
							out = pose;
						for (int k = 0; k < 2 && f > 0; ++k)
						{
							const uint32_t a = b.legs[k].ankle;
							const double v = std::hypot(out[a].m[9] - was[a].m[9], out[a].m[11] - was[a].m[11]) * 60;
							begun[k] += s->foot[k].step > 0 && !moves[k];
							moves[k] = s->foot[k].step > 0;
							if (v > 0.1 * z && f >= 60 + turning)
								last = std::max(last, (f - 60 - turning) / 60.0);
						}
						together += moves[0] && moves[1];
					}
					for (int k = 0; k < 2; ++k)
					{
						const uint32_t a = b.legs[k].ankle;
						// (against how far from the middle it stands: 0.35 of that is the 20 degrees it may be left turned by; hardly out
						// of its place it's left too)
						const double d = std::hypot(out[a].m[9] - pose[a].m[9], out[a].m[11] - pose[a].m[11]);
						const double part = d < 0.055 * z ? 0.0 : d / std::hypot(pose[a].m[9] - r.step(0)[1], pose[a].m[11] - r.step(0)[3]);
						if (std::abs(degrees) == 10)
							small = std::max(small, double(begun[k]));
						else
							off = std::max(off, part), steps = std::max(steps, begun[k]);
					}
					if (std::abs(degrees) != 10)
						narrow = std::min<double>(narrow, gap(out, r.step(0)[4] + yaw) / gap(pose, r.step(0)[4] + yaw));
				}
			check(off < 0.4 && narrow > 0.7, std::string(w.name) + ", turned on the spot: its feet at rest " + num(off * 57.3, 0) + " degrees round from the game's at most, their gap " + num(narrow * 100, 0) + "% of the game's at least");
			check(last < 0.9 && steps <= 2 && together == 0 && small == 0, "  still " + num(last, 2) + " s after the turn; " + std::to_string(steps) + " steps a foot at most, both in the air in " + std::to_string(together) + " frames; 10 degrees: " + num(small, 0) + " steps");
		}
	}

	// A tap of the keys: a step or two with a turn in it. The feet come to rest under the body, each in one go, whatever
	// the run was doing (after a real run a foot stays where it landed: test_stops)
	void test_taps()
	{
		for (const want_body &w : kBodies)
		{
			mo::skeleton sk;
			mo::body b;
			recording stand, run;
			if (!load_body(w.name, sk, b) || !stand.load(kRecordings + "in_" + w.name + "_look.bin") || !run.load(kRecordings + "in_" + w.name + "_run.bin"))
				continue;
			struct flat : mo::surface
			{
				float y0 = 0;
				bool at(const float *, float &y, float n[3]) const override { y = y0, n[0] = n[2] = 0, n[1] = -1; return true; }
			} ground;
			ground.y0 = stand.step(0)[2];
			const float z = b.legs[0].length / 0.833885f;
			uint32_t full = 120;
			while (full + 200 < run.steps && run.step(full)[8] < 0.99f)
				full++;
			// (a recorded pose stood at root, facing yaw)
			const auto placed = [](const recording &r, uint32_t i, const float root[3], float yaw) {
				std::vector<mo::bone> p(r.pose(i), r.pose(i) + r.bones);
				const float *v = r.step(i), about[3] = { v[1], v[2], v[3] };
				for (mo::bone &m : p)
				{
					m = turned_about(m, about, yaw - v[4]);
					for (int k = 0; k < 3; ++k)
						m.m[9 + k] += root[k] - about[k];
				}
				return p;
			};
			double off = 0, narrow = 9;
			int again = 0, taps = 0;
			double last = 0;
			for (const float seconds : { 0.1f, 0.2f, 0.3f, 0.5f })
				for (const int degrees : { -60, -30, 0, 30, 60 })
					for (uint32_t phase = 0; phase < 80; phase += 10)
					{
						auto s = std::make_unique<mo::state>();
						std::memset(s.get(), 0, sizeof(*s));
						const int running = int(std::lround(seconds * 60));
						float root[3] = { 0, ground.y0, 0 }, yaw = 0, moving = 0;
						std::vector<mo::bone> pose, out(stand.bones), was;
						bool moves[2] = {};
						int begun[2] = {};
						for (int f = 0; f < 210; ++f)
						{
							const bool runs = f >= 60 && f < 60 + running;
							yaw += runs ? float(degrees) / 57.29578f / float(running) : 0.0f;
							moving = std::clamp(moving + (runs ? 1.0f : -1.0f) * 3.75f / 60, 0.0f, 1.0f); // (the game's blend: 16 ticks)
							mo::input in;
							in.velocity[0] = runs ? 5 * std::cos(yaw) : 0.0f, in.velocity[2] = runs ? -5 * std::sin(yaw) : 0.0f;
							root[0] += in.velocity[0] / 60, root[2] += in.velocity[2] / 60;
							pose = placed(stand, 0, root, yaw);
							const std::vector<mo::bone> q = placed(run, full + phase + uint32_t(f) * 2 % 80, root, yaw);
							for (size_t k = 0; k < pose.size(); ++k)
								for (int c = 0; c < 12; ++c)
									pose[k].m[c] += (q[k].m[c] - pose[k].m[c]) * moving;
							in.sk = &sk, in.b = &b, in.pose = pose.data(), in.ground = &ground;
							std::memcpy(in.root, root, 12);
							in.yaw = yaw, in.moving = moving, in.walks = runs ? 1 : 0, in.dt = f ? 1.0 / 60 : 0.0;
							was = out;
							if (!mo::adjust(*s, in, mo::options(), out.data()))
								out = pose;
							for (int k = 0; k < 2; ++k)
							{
								const uint32_t a = b.legs[k].ankle;
								const bool after = f >= 60 + running; // (a step the run began itself isn't one of the stop's)
								if (after && std::hypot(out[a].m[9] - was[a].m[9], out[a].m[11] - was[a].m[11]) * 60 > 0.1 * z)
									last = std::max(last, (f - 60 - running) / 60.0);
								begun[k] += after && s->foot[k].step > 0 && !moves[k];
								moves[k] = s->foot[k].step > 0;
							}
						}
						taps++, again = std::max({ again, begun[0], begun[1] });
						const float *m = out[b.legs[1].ankle].m, *n = out[b.legs[0].ankle].m, *gm = pose[b.legs[1].ankle].m, *gn = pose[b.legs[0].ankle].m;
						const auto gap = [&](const float *x, const float *y) { return (x[9] - y[9]) * std::sin(yaw) + (x[11] - y[11]) * std::cos(yaw); };
						narrow = std::min<double>(narrow, gap(m, n) / gap(gm, gn));
						off = std::max({ off, std::hypot(m[9] - gm[9], m[11] - gm[11]) / double(z), std::hypot(n[9] - gn[9], n[11] - gn[11]) / double(z) });
					}
			check(off < 0.1 && narrow > 0.7, std::string(w.name) + ", " + std::to_string(taps) + " taps: the feet at rest " + num(off * 100, 1) + " cm (of the Mithra's) from the game's at most, their gap " + num(narrow * 100, 0) + "% of the game's at least");
			// (the run fading out, 0.27 s, then a quarter second for each foot in turn, and its landing)
			check(again <= 1 && last < 1.05, "  still " + num(last, 2) + " s after it, " + std::to_string(again) + " step a foot at most");
		}
	}

	// A slope through where the actor stands, up along the way it faces (or down); height: the floor that much lower than it
	struct tilted : mo::surface
	{
		float up = 0, y0 = 0, x0 = 0, z0 = 0, yaw = 0;
		void under(const mo::input &in, float height = 0) { y0 = in.root[1] + height, x0 = in.root[0], z0 = in.root[2], yaw = in.yaw; }
		bool at(const float *p, float &y, float n[3]) const override
		{
			const float l = std::sqrt(up * up + 1);
			y = y0 - up * ((p[0] - x0) * std::cos(yaw) - (p[2] - z0) * std::sin(yaw));
			n[0] = -up * std::cos(yaw) / l, n[1] = -1 / l, n[2] = up * std::sin(yaw) / l;
			return std::fabs(y - p[1]) < 1.5f;
		}
	};
	// In a fight on a hillside: a wide stance has a foot nearly half a yalm from where level ground would be, and it still
	// goes to the ground (Alex, 2026-12-31: from 40 degrees on both feet were the game's). Off the ground they're the game's
	void test_hillside()
	{
		for (const want_body &w : kBodies)
		{
			mo::skeleton sk;
			mo::body b;
			recording r;
			if (!load_body(w.name, sk, b) || !r.load(kRecordings + "in_" + w.name + "_duel.bin"))
				continue;
			uint32_t stance = 0;
			while (stance + 1 < r.steps && !(r.step(stance)[16] != 0 && r.step(stance)[9] == 0 && r.step(stance)[8] < 0.01f && std::hypot(r.step(stance)[5], r.step(stance)[7]) < 0.05f))
				stance++;
			const auto stood = [&](float degrees, float height, float &knee) { // (the further toe from the ground)
				auto s = std::make_unique<mo::state>();
				std::memset(s.get(), 0, sizeof(*s));
				std::vector<mo::bone> out(r.bones);
				tilted g;
				g.up = std::tan(degrees / 57.29578f);
				for (int k = 0; k < 120; ++k)
				{
					mo::input in;
					r.fill(stance, in);
					in.sk = &sk, in.b = &b, in.walks = 0, in.moving = in.swing = in.swing_legs = 0;
					in.velocity[0] = in.velocity[1] = in.velocity[2] = 0;
					g.under(in, height);
					in.ground = &g, in.dt = k ? 1.0 / 60 : 0.0;
					mo::adjust(*s, in, mo::options(), out.data());
				}
				double off = 0;
				for (const mo::leg &l : b.legs)
				{
					float y, n[3];
					g.at(&out[l.toe].m[9], y, n);
					off = std::max<double>(off, std::fabs(y - out[l.toe].m[10] - b.toe_height));
					knee = std::max(knee, apart(out[l.ankle], r.pose(stance)[l.ankle]));
				}
				return off;
			};
			double worst = 0;
			float moved = 0, none = 0;
			for (const float degrees : { 30.0f, -30.0f, 35.0f, -35.0f, 40.0f, -40.0f })
				worst = std::max(worst, stood(degrees, 0, moved));
			check(worst < 0.11, std::string(w.name) + ", its fighting stance on slopes to 40 degrees: a toe " + num(worst * 100, 0) + " cm from the ground at most");
			stood(0, 0.5f, none), stood(40, 0.5f, none);
			check(none < 0.001f, "  half a yalm over the ground, level or not: the feet the game's");
		}
	}

	// The armed stance and run against the game's motions as research\ffxi-re's chars.py poses them (stance_oracle.py)
	void test_stance()
	{
		for (const want_body &w : kBodies)
		{
			mo::skeleton sk;
			mo::body b;
			const std::vector<uint8_t> f = file(kRecordings + "stance_" + w.name + ".bin");
			if (!load_body(w.name, sk, b) || f.size() < 8)
			{
				std::printf("ok    skipped: no stance_%s.bin (tests\\stance_oracle.py)\n", w.name);
				continue;
			}
			uint32_t head[2];
			std::memcpy(head, f.data(), 8);
			const size_t pose = size_t(head[0]) * sizeof(mo::bone), each = 12 + 2 * pose;
			check(head[0] == sk.bones && f.size() == 8 + each * head[1], std::string(w.name) + ": " + std::to_string(head[1]) + " poses to match");
			const auto size_of = [](const mo::bone &m) { return std::hypot(m.m[0], m.m[1], m.m[2]); };
			double off = 0, turn = 0, moved = 0, half = 0, none = 0, sizes = 0;
			int sets = 0, wrong = 0, given_back = 0, shown = 0, kept_held = 0;
			uint32_t loaded = 0;
			mo::armed_set set;
			std::vector<bool> limb(sk.bones);
			for (const int end : { int(sk.slot[0x7F]), int(sk.slot[0x7E]), int(b.head), int(b.legs[0].toe), int(b.legs[1].toe) })
				for (int i = end; i > 1; i = sk.parent[i])
					limb[i] = true;
			for (uint32_t k = 0; k < head[1]; ++k)
			{
				const uint8_t *p = f.data() + 8 + each * k;
				uint32_t id, moving;
				float phase;
				std::memcpy(&id, p, 4), std::memcpy(&moving, p + 4, 4), std::memcpy(&phase, p + 8, 4);
				std::vector<mo::bone> from(sk.bones), want(sk.bones);
				std::memcpy(from.data(), p + 12, pose), std::memcpy(want.data(), p + 12 + pose, pose);
				if (id != loaded)
				{
					std::string why;
					std::vector<uint8_t> dat;
					set = mo::armed_set();
					sets += hifi::bake::read_file(hifi::bake::dat_path(id, why), dat) && mo::read_armed(dat, sk.bones, set);
					loaded = id;
				}
				// (the actor somewhere, turned; its bones with it)
				const float root[16] = { std::cos(0.7f), 0, -std::sin(0.7f), 0, 0, 1, 0, 0, std::sin(0.7f), 0, std::cos(0.7f), 0, 120, -8, -340, 1 };
				const auto placed = [&](std::vector<mo::bone> v) {
					for (mo::bone &m : v)
						for (int r = 0; r < 4; ++r)
						{
							const float x = m.m[r * 3], y = m.m[r * 3 + 1], z = m.m[r * 3 + 2];
							for (int c = 0; c < 3; ++c)
								m.m[r * 3 + c] = x * root[c] + y * root[4 + c] + z * root[8 + c] + (r == 3 ? root[12 + c] : 0.0f);
						}
					return v;
				};
				const std::vector<mo::bone> game = placed(from), goal = placed(want);
				mo::armed how;
				how.amount = 1, how.moving = moving ? 1.0f : 0.0f, how.how = moving == 2 ? mo::gait::walk : mo::gait::run;
				how.stand_phase = how.going_phase = phase;
				std::vector<mo::bone> out = game;
				mo::arm(sk, set, how, root, out.data());
				for (uint32_t i = 0; i < sk.bones; ++i)
					if (std::fabs(want[i].m[9]) + std::fabs(want[i].m[10]) + std::fabs(want[i].m[11]) < 50) // (some are parked 100,000 yalms off)
						off = std::max<double>(off, apart(out[i], goal[i])), turn = std::max<double>(turn, size_of(goal[i]) > 1e-4f ? angle(out[i], goal[i]) : 0.0f), sizes = std::max<double>(sizes, std::fabs(size_of(out[i]) - size_of(goal[i]))), moved = std::max<double>(moved, apart(game[i], goal[i]));
				// what the unarmed pose has shrunk to nothing, a crossbow nobody holds: the armed run has it whole a little under
				// the ground, where it showed (Alex, 2026-12-31). Put away it stays; what a hand holds is as it was
				{
					const int held = int(mo::kItemFirst);
					std::vector<mo::bone> shrunk = game;
					// (the items nobody holds, and the bow's own bones: what hangs from the torso and is neither an item nor the body)
					std::vector<bool> gone(sk.bones);
					for (uint32_t s_ = mo::kItemFirst + 1; s_ <= mo::kItemLast; ++s_)
						if (sk.slot[s_] > 0 && sk.slot[s_] != sk.slot[held])
							gone[sk.slot[s_]] = true;
					if (std::string(w.name) == "mithra")
						gone[89] = gone[90] = gone[91] = gone[92] = gone[93] = true;
					for (uint32_t i = 1; i < sk.bones; ++i)
						if (gone[i])
							std::fill_n(shrunk[i].m, 9, 0.0f);
					mo::away away;
					mo::put_away(sk, shrunk.data(), root[13], held, -1, away);
					mo::arm(sk, set, how, root, shrunk.data());
					const std::vector<mo::bone> armed = shrunk;
					mo::hide(sk, away, shrunk.data());
					for (uint32_t i = 1; i < sk.bones; ++i)
						if (gone[i])
							given_back += size_of(armed[i]) > 0.01f, shown += size_of(shrunk[i]) > 1e-6f;
					const int h = sk.slot[held];
					kept_held += h > 0 && std::memcmp(&armed[h], &shrunk[h], sizeof(mo::bone)) != 0;
				}
				// none of it: untouched, bit for bit; half of it: a body still, between the two
				how.amount = 0;
				out = game;
				mo::arm(sk, set, how, root, out.data());
				none += std::memcmp(out.data(), game.data(), pose) != 0;
				how.amount = 0.5f;
				mo::arm(sk, set, how, root, out.data());
				for (uint32_t i = 2; i < sk.bones; ++i)
				{
					const uint32_t p_ = sk.parent[i];
					if (!limb[i])
						continue; // (what's carried goes from the hip to the hand)
					const double was = apart(game[i], game[p_]), to = apart(goal[i], goal[p_]), now = apart(out[i], out[p_]);
					if (was < 50 && to < 50)
						half = std::max(half, std::max(std::min(was, to) - now, now - std::max(was, to)));
				}
				const float hand = apart(out[sk.slot[0x7F]], game[sk.slot[0x7F]]) + apart(out[sk.slot[0x7F]], goal[sk.slot[0x7F]]);
				wrong += hand > 3 * apart(game[sk.slot[0x7F]], goal[sk.slot[0x7F]]) + 0.05f;
			}
			check(shown == 0 && kept_held == 0 && given_back > 0, std::string(w.name) + ": what nobody holds stays put away: the armed motions give " + std::to_string(given_back) + " of them back, " + std::to_string(shown) + " still shown; " + std::to_string(kept_held) + " held ones changed");
			check(sets == 3 && off < 0.001 && sizes < 0.001 && turn < 0.2 && moved > 0.1, "  standing, walking, running with a sword, a big one and two: " + num(off * 1000, 2) + " mm and " + num(turn, 2) + " degrees from the game's at most (" + num(moved * 100, 0) + " cm from unarmed)");
			check(none == 0 && half < 0.02 && wrong == 0, "  none of it: untouched; half of it: every bone its length (" + num(half * 1000, 1) + " mm)");
			check(mo::armed_file(b, -1, false) == 0 && mo::armed_file(b, 14, false) == 0 && mo::armed_file(b, 99, true) == 0, "  no weapon, a type the game hasn't: no set");
			uint32_t first = 0;
			std::memcpy(&first, f.data() + 8, 4);
			uint32_t two = 0;
			std::memcpy(&two, f.data() + 8 + each * 18, 4);
			check(mo::armed_file(b, 1, false) == first && mo::armed_file(b, 0, true) == two, "  its files: " + std::to_string(first) + ", " + std::to_string(two));
		}
		// bytes that aren't a motion
		mo::clip c;
		mo::armed_set s;
		std::vector<uint8_t> junk(4096, 0xFF);
		check(!mo::read_clip(junk.data(), junk.size(), 108, c) && !mo::read_clip(junk.data(), 5, 108, c) && !mo::read_clip(nullptr, 0, 108, c) && !mo::read_armed(junk, 108, s) && !mo::read_armed({}, 108, s), "no motion in it: none read");
	}

	// The game stops a run dead, and starts one so. The body drawn has weight: it eases to rest where the actor is, never
	// past it, over feet that land once (Alex, 2026-12-31: "the hard stop is kind of uncanny")
	void test_momentum()
	{
		for (const want_body &w : kBodies)
		{
			mo::skeleton sk;
			mo::body b;
			recording stand, run;
			if (!load_body(w.name, sk, b) || !stand.load(kRecordings + "in_" + w.name + "_look.bin") || !run.load(kRecordings + "in_" + w.name + "_run.bin"))
				continue;
			struct flat : mo::surface
			{
				bool at(const float *, float &y, float n[3]) const override { y = 0, n[0] = n[2] = 0, n[1] = -1; return true; }
			} ground;
			const float z = b.legs[0].length / 0.833885f, V = 5;
			uint32_t full = 120;
			while (full + 200 < run.steps && run.step(full)[8] < 0.99f)
				full++;
			const auto placed = [](const recording &r, uint32_t i, const float root[3]) {
				std::vector<mo::bone> p(r.pose(i), r.pose(i) + r.bones);
				const float *v = r.step(i), about[3] = { v[1], v[2], v[3] };
				for (mo::bone &m : p)
				{
					m = turned_about(m, about, -v[4]);
					for (int k = 0; k < 3; ++k)
						m.m[9 + k] += root[k] - about[k];
				}
				return p;
			};
			double brake = 0, start = 0, past = 0, behind = 0, rest = 0, settled = 0, slide = 0, back = 0, off = 0;
			int steps = 0;
			std::vector<double> ends;
			for (const int hz : { 60, 30, 144 })
				for (uint32_t phase = 0; phase < 80; phase += 10)
				{
					auto s = std::make_unique<mo::state>();
					std::memset(s.get(), 0, sizeof(*s));
					float root[3] = {}, moving = 0;
					std::vector<mo::bone> out(stand.bones), was;
					double speed_was = 0, at_was = 0;
					int begun[2] = {};
					bool moves[2] = {};
					const int go = hz / 2, stop = go + int(1.5 * hz), end = stop + int(1.5 * hz);
					std::vector<mo::bone> pose;
					for (int f = 0; f < end; ++f)
					{
						const bool runs = f >= go && f < stop;
						root[0] += runs ? V / hz : 0.0f;
						moving = std::clamp(moving + (runs ? 1.0f : -1.0f) * 3.75f / hz, 0.0f, 1.0f);
						pose = placed(stand, 0, root);
						const std::vector<mo::bone> q = placed(run, full + (phase + uint32_t(f * 120 / hz)) % 80, root);
						for (size_t k = 0; k < pose.size(); ++k)
							for (int c = 0; c < 12; ++c)
								pose[k].m[c] += (q[k].m[c] - pose[k].m[c]) * moving;
						mo::input in;
						in.sk = &sk, in.b = &b, in.pose = pose.data(), in.ground = &ground;
						std::memcpy(in.root, root, 12);
						in.velocity[0] = runs ? V : 0.0f;
						in.moving = moving, in.walks = runs ? 1 : 0, in.dt = f ? 1.0 / hz : 0.0;
						was = out;
						if (!mo::adjust(*s, in, mo::options(), out.data()))
							out = pose;
						if (f == 0)
							continue;
						// (the animation's own sway left out: how far the body is drawn off the game's, and how fast it goes)
						const double lag = pose[1].m[9] - out[1].m[9], speed = (root[0] - lag - at_was) * hz;
						at_was = root[0] - lag;
						if (hz == 60)
						{
							if (f >= stop)
								brake = std::max(brake, speed_was - speed), past = std::max(past, -lag), back = std::max(back, -speed);
							else if (f >= go)
								start = std::max(start, speed - speed_was), behind = std::max(behind, lag);
							if (f >= stop && std::fabs(speed) > 0.1)
								settled = std::max(settled, double(f - stop) / hz);
							for (int k = 0; k < 2 && f > stop; ++k)
							{
								begun[k] += s->foot[k].step > 0 && !moves[k];
								// (a foot that's down doesn't slide under the body coming over it)
								const uint32_t t = b.legs[k].toe;
								if (s->foot[k].planted && s->foot[k].step <= 0 && moves[k] == false)
									slide = std::max(slide, std::hypot(double(out[t].m[9] - was[t].m[9]), double(out[t].m[11] - was[t].m[11])) * hz);
							}
							for (int k = 0; k < 2; ++k)
								moves[k] = s->foot[k].step > 0;
						}
						speed_was = speed;
					}
					steps = std::max({ steps, begun[0], begun[1] });
					rest = std::max<double>(rest, std::fabs(out[1].m[9] - pose[1].m[9]));
					for (const mo::leg &l : b.legs)
						off = std::max<double>(off, std::hypot(out[l.ankle].m[9] - pose[l.ankle].m[9], out[l.ankle].m[11] - pose[l.ankle].m[11]) / z);
				}
			check(brake < 1.3 && start < 1.3, std::string(w.name) + ", a run stopped dead: the hips lose " + num(brake, 1) + " yalms a second in a 60th at most, and gain " + num(start, 1) + " starting (the game's 5.0)");
			check(past < 0.03 && rest < 0.01 && settled < 0.5 && behind < 0.5, "  " + num(past * 100, 1) + " cm past where it stands at most, at rest " + num(rest * 100, 1) + " from it after " + num(settled, 2) + " s; " + num(behind * 100, 0) + " cm behind in the run");
			check(steps <= 1 && off < 0.27, "  " + std::to_string(steps) + " steps a foot after it at most, a foot " + num(off * 100, 0) + " cm from the game's at rest; a foot that's down slides at " + num(slide, 2));
		}
	}

	// What Alex saw in the game with the body's weight (2026-12-31): stopped on stairs she stood a step too high for a third of a
	// second and then sank; her hips went forward in a stop ("like a hip thrust"); in circles she was drawn off her way
	void test_feel()
	{
		for (const want_body &w : kBodies)
		{
			mo::skeleton sk;
			mo::body b;
			recording stand, run;
			if (!load_body(w.name, sk, b) || !stand.load(kRecordings + "in_" + w.name + "_look.bin") || !run.load(kRecordings + "in_" + w.name + "_run.bin"))
				continue;
			const float z = b.legs[0].length / 0.833885f;
			uint32_t full = 120;
			while (full + 200 < run.steps && run.step(full)[8] < 0.99f)
				full++;
			const auto placed = [](const recording &r, uint32_t i, const float root[3], float yaw) {
				std::vector<mo::bone> p(r.pose(i), r.pose(i) + r.bones);
				const float *v = r.step(i), about[3] = { v[1], v[2], v[3] };
				for (mo::bone &m : p)
				{
					m = turned_about(m, about, yaw - v[4]);
					for (int k = 0; k < 3; ++k)
						m.m[9 + k] += root[k] - about[k];
				}
				return p;
			};
			// a second and a half of running the way `path` goes, then a second standing: each frame's pose and result
			const auto go = [&](const mo::surface &g, uint32_t phase, int runs_for, int frames, const std::function<void(int, float *, float &)> &path, const std::function<void(int, const std::vector<mo::bone> &, const std::vector<mo::bone> &, const float *)> &see) {
				auto s = std::make_unique<mo::state>();
				std::memset(s.get(), 0, sizeof(*s));
				float root[3] = {}, was[3] = {}, yaw = 0, moving = 1;
				std::vector<mo::bone> out(stand.bones);
				for (int f = 0; f < frames; ++f)
				{
					const bool runs = f < runs_for;
					std::memcpy(was, root, 12);
					path(std::min(f, runs_for), root, yaw);
					moving = std::clamp(moving + (runs ? 1.0f : -1.0f) * 3.75f / 60, 0.0f, 1.0f);
					std::vector<mo::bone> pose = placed(stand, 0, root, yaw);
					const std::vector<mo::bone> q = placed(run, full + (phase + uint32_t(f) * 2) % 80, root, yaw);
					for (size_t k = 0; k < pose.size(); ++k)
						for (int c = 0; c < 12; ++c)
							pose[k].m[c] += (q[k].m[c] - pose[k].m[c]) * moving;
					mo::input in;
					in.sk = &sk, in.b = &b, in.pose = pose.data(), in.ground = &g, in.yaw = yaw;
					std::memcpy(in.root, root, 12);
					if (runs && f > 0)
						in.velocity[0] = (root[0] - was[0]) * 60, in.velocity[2] = (root[2] - was[2]) * 60;
					in.paced = f > 0, in.moving = moving, in.walks = runs ? 1 : 0, in.dt = f ? 1.0 / 60 : 0.0;
					if (!mo::adjust(*s, in, mo::options(), out.data()))
						out = pose;
					see(f, pose, out, root);
				}
			};
			struct flat : mo::surface
			{
				bool at(const float *, float &y, float n[3]) const override { y = 0, n[0] = n[2] = 0, n[1] = -1; return true; }
			} level;

			// stairs, up and down, stopping all along a step
			const tall_stairs steps;
			double sinks = 0, low = 0, toe_off = 0;
			int late = 0, stops = 0, bad = 0;
			std::string which;
			for (const int way : { 1, -1 })
				for (float at = 2.0f; at < 2.49f; at += 0.05f)
					for (uint32_t phase = 0; phase < 80; phase += 20)
					{
						double least = 9, most = -9, last = 0;
						go(steps, phase, 90, 165, [&](int f, float *root, float &yaw) {
							root[0] = at - float(way * (90 - f)) * 5 / 60;
							const float k = std::clamp(std::floor((root[0] - 1.0f) / 0.5f) + 1.0f, 0.0f, 9.0f);
							root[1] = -0.25f * k, yaw = way > 0 ? 0.0f : 3.14159265f;
						}, [&](int f, const std::vector<mo::bone> &pose, const std::vector<mo::bone> &out, const float *) {
							const double up = pose[1].m[10] - out[1].m[10];
							if (f >= 90 + 21) // (0.35 s after it)
								least = std::min(least, up), most = std::max(most, up);
							last = up;
							if (f == 164)
								for (const mo::leg &l : b.legs)
								{
									float y = 0, n[3];
									steps.at(&out[l.toe].m[9], y, n);
									const double o = std::fabs(y - out[l.toe].m[10] - b.toe_height);
									if (o > 0.08 || most - least > 0.05 * std::max(z, 0.7f))
										which = " (" + std::string(way > 0 ? "up" : "down") + " at " + num(at, 2) + ", phase " + std::to_string(phase) + ": " + num((most - least) * 100, 0) + ", toe " + num(o * 100, 0) + ")", bad++;
									toe_off = std::max(toe_off, o);
								}
						});
						stops++, late += most - least > 0.05 * std::max(z, 0.7f);
						sinks = std::max(sinks, most - least), low = std::max(low, -last);
					}
			// (two: the Elvaan man, whose feet hardly fit the step, stopped on its edge shifts 8 cm once more)
			check(late <= 2 && sinks < 0.085 && low < 0.1 * z && toe_off < 0.08, std::string(w.name) + ", stopped on stairs: " + std::to_string(late) + " of " + std::to_string(stops) + " stops with the body going up or down after a third of a second, " + num(sinks * 100, 0) + " cm at most; at rest " + num(low * 100, 0) + " cm under the step it stands on, a toe " + num(toe_off * 100, 0) + " cm off the ground; " + std::to_string(bad) + " feet" + which);

			// stopped close to a step's edge and not square to it, one foot over it: it stood at its height for a quarter of a
			// second, then sank to the step below (Alex, 2026-12-31: "the annoying float and drop", Lower Jeuno; video 20.19.33)
			double sunk = 0, apart = 9, apart_game = 9, moved = 0;
			int low_ones = 0, tries = 0;
			std::string worst;
			for (const int way : { 1, -1 })
				for (const float turn : { 0.3f, 0.6f, 0.9f, 1.2f, 1.5f, -0.6f, -1.2f })
					for (const float at : { 2.005f, 2.03f, 2.06f, 2.1f, 2.44f, 2.47f, 2.495f })
					{
						double rest = 0;
						const uint32_t phase = uint32_t(tries * 20) % 80;
						go(steps, phase, 60, 125, [&](int f, float *root, float &yaw) {
							root[0] = at - float(way * (60 - f)) * 5 / 60 * std::cos(turn);
							root[2] = -float(60 - f) * 5 / 60 * std::sin(turn);
							const float k = std::clamp(std::floor((root[0] - 1.0f) / 0.5f) + 1.0f, 0.0f, 9.0f);
							root[1] = -0.25f * k, yaw = way > 0 ? -turn : 3.14159265f + turn;
						}, [&](int f, const std::vector<mo::bone> &pose, const std::vector<mo::bone> &out, const float *) {
							if (f < 124)
								return;
							rest = out[1].m[10] - pose[1].m[10];
							const auto between = [&](const std::vector<mo::bone> &q) { return double(std::hypot(q[b.legs[0].ankle].m[9] - q[b.legs[1].ankle].m[9], q[b.legs[0].ankle].m[11] - q[b.legs[1].ankle].m[11])); };
							apart = std::min(apart, between(out)), apart_game = std::min(apart_game, between(pose));
							moved = std::max<double>(moved, std::hypot(out[1].m[9] - pose[1].m[9], out[1].m[11] - pose[1].m[11]));
						});
						tries++, low_ones += rest > 0.08;
						if (rest > sunk)
							sunk = rest, worst = std::string(way > 0 ? "up" : "down") + " at " + num(at, 2) + ", turned " + num(turn, 1);
					}
			check(low_ones == 0 && moved < 0.5 * z && apart > std::min(0.5 * apart_game, 0.2 * z), "  by a step's edge, at an angle: " + std::to_string(low_ones) + " of " + std::to_string(tries) + " stops end a step down, " + num(sunk * 100, 0) + " cm at most (" + worst + "); the body " + num(moved * 100, 0) + " cm from its place at most, the feet " + num(apart * 100, 0) + " apart at least (the game's " + num(apart_game * 100, 0) + ")");

			// The game moves a character as a ball of half a yalm: on stairs it's at the next step's height up to 43 cm before it's
			// over it, and a stop leaves it so. Drawn there she hovered, then sank (Alex, 2026-12-31, going up, in the game)
			double hover = 0, off = 0, jolt = 0;
			int hovers = 0, stood = 0;
			std::string where;
			for (const int way : { 1, -1 })
				for (const float turn : { 0.0f, 0.7f })
					for (float at = 2.02f; at < 2.5f; at += 0.04f)
					{
						std::vector<double> over;
						const uint32_t phase = uint32_t(stood * 20) % 80;
						go(steps, phase, 60, 125, [&](int f, float *root, float &yaw) {
							root[0] = at - float(way * (60 - f)) * 5 / 60 * std::cos(turn);
							root[2] = -float(60 - f) * 5 / 60 * std::sin(turn);
							root[1] = -0.25f * std::clamp(std::floor((root[0] + 0.433f - 1.0f) / 0.5f) + 1.0f, 0.0f, 9.0f);
							yaw = way > 0 ? -turn : 3.14159265f + turn;
						}, [&](int, const std::vector<mo::bone> &pose, const std::vector<mo::bone> &out, const float *root) {
							// (the body over the floor under it, less what the pose has it over the root)
							over.push_back(-0.25 * std::clamp(std::floor((root[0] - 1.0f) / 0.5f) + 1.0f, 0.0f, 9.0f) - out[1].m[10] + pose[1].m[10] - root[1]);
						});
						double most = -9; // (from a fifth of a second on: stopped just past an edge going down, she comes down the rest of it)
						for (size_t f = 60 + 12; f < over.size(); ++f)
							most = std::max(most, over[f]);
						for (size_t f = 30; f < over.size(); ++f)
							if (std::fabs(over[f] - over[f - 1]) < 0.15) // (not where the floor itself goes up a step)
								jolt = std::max(jolt, std::fabs(over[f] - over[f - 1]));
						stood++, hovers += most - over.back() > 0.08, off = std::max(off, std::fabs(over.back()));
						if (most - over.back() > hover)
							hover = most - over.back(), where = std::string(way > 0 ? "up" : "down") + " at " + num(at, 2) + ", turned " + num(turn, 1);
					}
			check(hovers == 0 && off < 0.08, "  placed as the game's ball is: " + std::to_string(hovers) + " of " + std::to_string(stood) + " stops hover, then sink, " + num(hover * 100, 0) + " cm at most (" + where + "); at rest " + num(off * 100, 0) + " cm off the step under it at most; " + num(jolt * 100, 0) + " cm in a frame at most");

			// a stop on the level: the hips not pushed out in front of the chest
			double thrust = 0, tip = 0;
			for (uint32_t phase = 0; phase < 80; phase += 10)
				go(level, phase, 90, 165, [&](int f, float *root, float &) { root[0] = float(f) * 5 / 60; }, [&](int f, const std::vector<mo::bone> &pose, const std::vector<mo::bone> &out, const float *) {
					if (f < 90)
						return;
					const auto ahead = [&](const std::vector<mo::bone> &p) { return double(p[1].m[9] - p[b.neck].m[9]); }; // (the hips of the neck)
					thrust = std::max(thrust, ahead(out) - ahead(pose));
					tip = std::max<double>(tip, angle(out[mo::kTorso], pose[mo::kTorso]));
				});
			check(thrust < std::max(0.03 * z, 0.015) && tip < 5, "  a stop: the hips " + num(thrust * 100, 1) + " cm further out before the neck than in the game's pose at most, the torso " + num(tip, 1) + " degrees from it");

			// circles of 2 yalms: the body behind on its way, not inside it
			double inside = 0, trails = 0;
			go(level, 0, 360, 360, [&](int f, float *root, float &yaw) {
				const float a = float(f) * 5 / 60 / 2;
				root[0] = 2 * std::sin(a), root[2] = 2 * std::cos(a) - 2, yaw = a;
			}, [&](int f, const std::vector<mo::bone> &pose, const std::vector<mo::bone> &out, const float *root) {
				if (f < 120)
					return;
				const double x = root[0] + out[1].m[9] - pose[1].m[9], y = root[2] + out[1].m[11] - pose[1].m[11] + 2;
				inside = std::max(inside, std::fabs(std::hypot(x, y) - 2)), trails = std::max(trails, std::hypot(x - root[0], y - 2 - root[2]));
			});
			check(inside < 0.06 && trails < 0.31, "  round in circles: " + num(inside * 100, 1) + " cm off its way at most, " + num(trails * 100, 0) + " behind");
		}
	}

	// The pose itself taking another stance (the armed one, or a fight's): the feet step into it, one at a time, and don't
	// stay where the last one had them
	void test_new_stance()
	{
		for (const want_body &w : kBodies)
		{
			mo::skeleton sk;
			mo::body b;
			const std::vector<uint8_t> f = file(kRecordings + "stance_" + w.name + ".bin");
			if (!load_body(w.name, sk, b) || f.size() < 8)
				continue;
			const size_t pose = size_t(sk.bones) * sizeof(mo::bone);
			std::vector<mo::bone> from(sk.bones), to(sk.bones), now(sk.bones), out(sk.bones);
			std::memcpy(from.data(), f.data() + 20, pose), std::memcpy(to.data(), f.data() + 20 + pose, pose);
			struct flat : mo::surface
			{
				bool at(const float *, float &y, float n[3]) const override { y = 0, n[0] = n[2] = 0, n[1] = -1; return true; }
			} ground;
			auto s = std::make_unique<mo::state>();
			std::memset(s.get(), 0, sizeof(*s));
			int together = 0, begun[2] = {};
			bool stepping[2] = {};
			double went = 0;
			for (int k = 0; k < 2; ++k)
				went = std::max<double>(went, std::hypot(from[b.legs[k].ankle].m[9] - to[b.legs[k].ankle].m[9], from[b.legs[k].ankle].m[11] - to[b.legs[k].ankle].m[11]));
			for (int i = 0; i < 180; ++i)
			{
				const float t = std::clamp((i - 60) / 15.0f, 0.0f, 1.0f);
				for (uint32_t k = 0; k < sk.bones; ++k)
					for (int c = 0; c < 12; ++c)
						now[k].m[c] = from[k].m[c] + (to[k].m[c] - from[k].m[c]) * t;
				mo::input in;
				in.sk = &sk, in.b = &b, in.pose = now.data(), in.ground = &ground, in.walks = 0, in.dt = i ? 1.0 / 60 : 0.0;
				mo::adjust(*s, in, mo::options(), out.data());
				for (int k = 0; k < 2; ++k)
					begun[k] += s->foot[k].step > 0 && !stepping[k], stepping[k] = s->foot[k].step > 0;
				together += stepping[0] && stepping[1];
			}
			double off = 0;
			for (const mo::leg &l : b.legs)
				off = std::max<double>(off, std::hypot(out[l.ankle].m[9] - to[l.ankle].m[9], out[l.ankle].m[11] - to[l.ankle].m[11]));
			check(off < 0.055 && together == 0 && begun[0] <= 2 && begun[1] <= 2, std::string(w.name) + " taking its fighting stance, a foot " + num(went * 100, 0) + " cm: " + num(off * 100, 1) + " cm from it at rest, steps " + std::to_string(begun[0]) + " and " + std::to_string(begun[1]) + ", both in the air " + std::to_string(together));
		}
	}

	// A weapon in the hand stays in it. The game hangs it from the torso and puts it on the hand's place (slots 0x70-0x7D
	// on 0x7F and 0x7E): corrected each by its own way, they came up to 10 cm apart
	void test_grip()
	{
		for (const want_body &w : kBodies)
		{
			mo::skeleton sk;
			mo::body b;
			if (!load_body(w.name, sk, b))
				continue;
			int held = 0;
			double off = 0, turn = 0;
			for (const char *scene : { "duel", "moving", "hill" })
			{
				recording r;
				if (!r.load(kRecordings + "in_" + w.name + "_" + scene + ".bin"))
					continue;
				const scenes::ground g(scene);
				auto s = std::make_unique<mo::state>();
				std::memset(s.get(), 0, sizeof(*s));
				std::vector<mo::bone> out(r.bones);
				for (uint32_t f = 0; f < r.steps; f += 2)
				{
					mo::input in;
					r.fill(f, in);
					in.sk = &sk, in.b = &b, in.ground = &g, in.dt = f ? 1.0 / 60 : 0.0;
					if (!mo::adjust(*s, in, mo::options(), out.data()))
						continue;
					for (const int grip : { sk.slot[0x7F], sk.slot[0x7E] })
						for (int k = 0x70; k <= 0x7D; ++k)
							if (const int d = sk.slot[k]; d > 0 && apart(in.pose[d], in.pose[grip]) < 0.001f && angle(in.pose[d], in.pose[grip]) < 0.2f)
								held++, off = std::max<double>(off, apart(out[d], out[grip])), turn = std::max<double>(turn, angle(out[d], out[grip]));
				}
			}
			check(held > 100 && off < 0.0015 && turn < 0.4, std::string(w.name) + ": what the hands hold is " + num(off * 100, 2) + " cm and " + num(turn, 1) + " degrees from them at most (" + std::to_string(held) + " times)");
		}
	}

	// What isn't in use, a gun in a sword fight, the game has under the ground, where a hillside shows it (Alex, 2026-12-31):
	// it's shrunk to nothing there, and whole wherever it's seen
	void test_parked()
	{
		int bodies = 0;
		for (const want_body &w : kBodies)
		{
			mo::skeleton sk;
			mo::body b;
			recording r;
			if (!load_body(w.name, sk, b) || !r.load(kRecordings + "in_" + w.name + "_duel.bin"))
				continue;
			int parked = 0, seen = 0, shrunk = 0;
			for (const float degrees : { 0.0f, 35.0f, -35.0f })
			{
				auto s = std::make_unique<mo::state>();
				std::memset(s.get(), 0, sizeof(*s));
				std::vector<mo::bone> out(r.bones);
				tilted g;
				g.up = std::tan(degrees / 57.29578f);
				for (uint32_t f = 0; f < r.steps; f += 2)
				{
					mo::input in;
					r.fill(f, in);
					in.sk = &sk, in.b = &b, in.dt = f ? 1.0 / 60 : 0.0;
					g.under(in);
					in.ground = &g;
					mo::adjust(*s, in, mo::options(), out.data());
					for (uint32_t k = 0; k < r.bones; ++k)
					{
						const float under = r.pose(f)[k].m[10] - in.root[1], was = std::hypot(r.pose(f)[k].m[0], r.pose(f)[k].m[1], r.pose(f)[k].m[2]), size = std::hypot(out[k].m[0], out[k].m[1], out[k].m[2]);
						if (under > 0.1f)
							parked++, seen += size > 0.001f;
						else if (under < 0.03f)
							shrunk += size < was * 0.999f;
					}
				}
			}
			// (each of the places an item may hang from, whatever that hangs from itself: the Elvaan man's from the hips)
			int left = 0;
			for (uint32_t k = mo::kItemFirst; k <= mo::kItemLast; ++k)
			{
				const uint32_t item = uint32_t(sk.slot[k]);
				std::vector<mo::bone> pose(r.pose(0), r.pose(0) + r.bones), out(r.bones);
				pose[item].m[10] = r.step(0)[2] + 0.15f;
				auto s = std::make_unique<mo::state>();
				std::memset(s.get(), 0, sizeof(*s));
				mo::input in;
				r.fill(0, in);
				in.sk = &sk, in.b = &b, in.pose = pose.data();
				left += !mo::adjust(*s, in, mo::options(), out.data()) || std::hypot(out[item].m[0], out[item].m[1], out[item].m[2]) > 0.001f;
			}
			check(left == 0, std::string(w.name) + ": an item put under the ground from " + std::to_string(left) + " of its 14 places still drawn");
			bodies += parked > 0;
			check(seen == 0 && shrunk == 0, std::string(w.name) + ": " + std::to_string(parked) + " times a bone was put away under the ground, " + std::to_string(seen) + " of them still drawn; " + std::to_string(shrunk) + " others shrunk");
		}
		check(bodies >= 4, "  (" + std::to_string(bodies) + " bodies put something away)");
	}

	// The game puts a character on each stair step at once; the body rides up along them instead, the feet on the steps
	void test_steps()
	{
		for (const want_body &w : kBodies)
		{
			mo::skeleton sk;
			mo::body b;
			if (!load_body(w.name, sk, b))
				continue;
			for (const char *scene : { "stairs", "run" })
			{
				recording r, slow;
				const tall_stairs steps;
				const float to[3] = { 0, 0, 0 };
				if (!r.load(kRecordings + "in_" + w.name + "_" + scene + ".bin") || !r.move(steps, to, 0, 0))
				{
					check(false, std::string(w.name) + " " + scene + ": its walk up real steps");
					continue;
				}
				how h;
				h.measured = true;
				const played p = play(r, sk, b, &steps, h);
				const measures m = measure(r, &p, sk, b, steps);
				const double jump = hips_jump(r, &p), game = hips_jump(r, nullptr);
				// (the same walk had the stairs been a ramp: its slope and the animation's own bounce)
				double ramp = 0;
				for (uint32_t i = 2; i < r.steps; ++i)
				{
					const auto hips = [&](uint32_t k) { return r.pose(k)[1].m[10] - r.step(k)[2] - 0.25f * std::clamp((r.step(k)[1] - 0.75f) / 0.5f, 0.0f, 9.0f); };
					ramp = std::max<double>(ramp, std::fabs(hips(i) - hips(i - 2)));
				}
				check(p.left_alone == 0 && game > 0.2 && jump < ramp + 0.02, std::string(w.name) + " " + scene + ", steps of 25 cm: the hips go up " + num(jump * 100, 1) + " cm in a frame at most, up a ramp " + num(ramp * 100, 1) + ", the game's " + num(game * 100, 1));
				check(m.slide <= m.game_slide * 0.667 + kSlideLeft && m.ankle < 24.5 && m.knee_off < 0.5 && m.bone < 0.0003 && m.knee_max < b.legs[0].most[0] * 57.29578 + 0.5, "  feet slide " + num(m.slide, 2) + ", the game's " + num(m.game_slide, 2) + "; ankles " + num(m.ankle, 1) + "; knees to " + num(m.knee_max, 1));
			}
			// standing still on a step, wherever on it: the body stays put
			recording r;
			const tall_stairs steps;
			if (!r.load(kRecordings + "in_" + w.name + "_look.bin"))
				continue;
			double off = 0, moves = 0;
			for (const float x : { 1.0f, 1.12f, 1.25f, 1.4f, 3.05f, 5.3f })
			{
				recording q = r;
				const float to[3] = { x, 0, 0 };
				if (!q.move(steps, to, 0.4f, 0))
					continue;
				how h;
				h.o.head = false;
				const played p = play(q, sk, b, &steps, h);
				for (uint32_t i = 240; i < q.steps; ++i)
				{
					off = std::max<double>(off, std::fabs(p.out[i][1].m[10] - q.pose(i)[1].m[10]));
					moves = std::max<double>(moves, std::fabs(p.out[i][1].m[10] - p.out[i - 2][1].m[10] - q.pose(i)[1].m[10] + q.pose(i - 2)[1].m[10]));
				}
			}
			check(off < 0.3 && moves < 0.003, std::string(w.name) + ": standing on steps, the hips at most " + num(off * 100, 1) + " cm from the game's and still (" + num(moves * 1000, 1) + " mm a frame)");
		}
	}

	void test_robust()
	{
		mo::skeleton sk;
		mo::body b;
		recording r;
		if (!load_body("mithra", sk, b) || !r.load(kRecordings + "in_mithra_run.bin"))
			return;
		const scenes::ground flat("run");
		auto s = std::make_unique<mo::state>();
		std::memset(s.get(), 0, sizeof(*s));
		std::vector<mo::bone> out(r.bones), bad(r.bones), first(r.bones);
		mo::input in;
		const auto step = [&](uint32_t i) {
			in = mo::input();
			r.fill(i, in);
			in.sk = &sk, in.b = &b, in.ground = &flat, in.dt = 1.0 / 120;
		};
		const mo::options o;
		const auto same = [&](const mo::bone *a, const mo::bone *c) { return std::memcmp(a, c, r.bones * sizeof(mo::bone)) == 0; };
		for (uint32_t i = 200; i < 240; ++i)
			step(i), mo::adjust(*s, in, o, out.data());
		const float nan = std::numeric_limits<float>::quiet_NaN();
		for (int what = 0; what < 5; ++what)
		{
			step(240);
			std::memcpy(bad.data(), in.pose, r.bones * sizeof(mo::bone));
			struct broken : mo::surface
			{
				bool at(const float *, float &y, float n[3]) const override { y = n[0] = n[1] = n[2] = std::numeric_limits<float>::quiet_NaN(); return true; }
			} hole;
			const char *const name[5] = { "a bone", "its place", "its speed", "the ground", "its turn" };
			if (what == 0)
				bad[7].m[4] = nan, in.pose = bad.data();
			if (what == 1)
				in.root[1] = nan;
			if (what == 2)
				in.velocity[0] = std::numeric_limits<float>::infinity();
			if (what == 3)
				in.ground = &hole;
			if (what == 4)
				in.yaw = nan;
			const bool ok = mo::adjust(*s, in, o, out.data());
			bool finite = true;
			if (what != 0)
				for (const mo::bone &x : out)
					for (float v : x.m)
						finite = finite && std::isfinite(v);
			check(what == 3 ? finite : !ok && std::memcmp(out.data(), in.pose, r.bones * sizeof(mo::bone)) == 0, std::string("not a number in ") + name[what] + ": the game's pose");
			step(241);
			check(mo::adjust(*s, in, o, out.data()), "  and the next frame works");
		}
		step(300);
		in.weight = 0;
		check(!mo::adjust(*s, in, o, out.data()) && same(out.data(), in.pose), "weight 0: the game's pose, bit for bit");
		how full, half;
		half.weight = 0.5f;
		const played pf = play(r, sk, b, &flat, full), ph = play(r, sk, b, &flat, half);
		float off = 0;
		for (size_t n = 0; n < pf.out.size(); ++n)
			for (uint32_t k = 0; k < r.bones; ++k)
				for (int c = 9; c < 12; ++c)
					off = std::max(off, std::fabs(ph.out[n][k].m[c] - (pf.out[n][k].m[c] + r.pose(pf.at[n])[k].m[c]) / 2));
		check(off < 0.001f, "weight 0.5: halfway (" + num(off * 1000, 2) + " mm)");
		for (uint32_t i = 200; i < 260; ++i)
			step(i), mo::adjust(*s, in, o, first.data());
		in.dt = 0;
		mo::adjust(*s, in, o, out.data());
		float moved = 0;
		for (uint32_t k = 0; k < r.bones; ++k)
			moved = std::max(moved, apart(first[k], out[k]));
		check(moved < 0.001f, "no time gone by: the same again (" + num(moved * 1000, 2) + " mm)");
		// a gap, a jump: as a character never seen
		for (int what = 0; what < 2; ++what)
		{
			auto fresh = std::make_unique<mo::state>();
			std::memset(fresh.get(), 0, sizeof(*fresh));
			for (uint32_t i = 200; i < 260; ++i)
				step(i), mo::adjust(*s, in, o, out.data());
			step(700);
			if (what == 0)
				std::memcpy(in.root, r.step(259) + 1, 12);
			std::vector<mo::bone> moved_pose(in.pose, in.pose + r.bones);
			for (mo::bone &x : moved_pose)
				for (int c = 0; c < 3; ++c)
					x.m[9 + c] += in.root[c] - r.step(700)[1 + c] + (what == 1 && c == 0 ? 50.0f : 0.0f);
			if (what == 1)
				in.root[0] += 50;
			in.pose = moved_pose.data();
			in.dt = what == 0 ? 0.5 : 1.0 / 120;
			mo::adjust(*s, in, o, out.data());
			mo::adjust(*fresh, in, o, first.data());
			check(same(out.data(), first.data()), what == 0 ? "half a second unseen: begun again" : "50 yalms in one frame: begun again");
		}
		// no ground: the feet the game's, the rest still on
		how none;
		const played pn = play(r, sk, b, nullptr, none);
		check(pn.left_alone == 0, "no ground known: the rest still works");
		for (const char *scene : { "run", "rocks" })
		{
			recording q;
			if (!q.load(kRecordings + "in_mithra_" + scene + ".bin"))
				continue;
			const scenes::ground g(scene);
			std::vector<mo::bone> end[3];
			const double hz[3] = { 30, 60, 120 };
			for (int k = 0; k < 3; ++k)
			{
				how h;
				h.hz = hz[k];
				h.o.loose = false;
				const played e = play(q, sk, b, &g, h);
				size_t n = e.out.size() - 1;
				while (e.at[n] % 4 != 0) // (a moment all three have)
					n--;
				end[k] = e.out[n];
			}
			// The body ends in one place. A foot that was down at the stop stays there (up to 20 cm from its place), and
			// where that was goes by the frames: on flat ground they agree anyway, among rocks one may not
			float d = 0, toe = 0;
			for (int k = 0; k < 2; ++k)
			{
				for (uint8_t c : { mo::kHips, mo::kTorso, b.chest })
					d = std::max(d, apart(end[k][c], end[2][c]));
				for (const mo::leg &l : b.legs)
					toe = std::max(toe, apart(end[k][l.toe], end[2][l.toe]));
			}
			check(d < 0.01f && toe < (g.kind == 0 ? 0.01f : 0.2f), std::string(scene) + ": 30, 60 and 120 frames a second end alike (body " + num(d * 100, 2) + " cm, toes " + num(toe * 100, 2) + " cm)");
		}
	}
}

// motion_test [names]: all of it, or the sections named (several of these may run side by side)
int main(int argc, char **argv)
{
	const struct
	{
		const char *name;
		void (*run)();
	} sections[] = { { "bodies", test_bodies }, { "feet", test_feet }, { "head", test_head_and_loose }, { "shaking", test_shaking }, { "stops", test_stops }, { "turns", test_turns }, { "taps", test_taps }, { "hillside", test_hillside }, { "parked", test_parked }, { "grip", test_grip }, { "stance", test_stance }, { "newstance", test_new_stance }, { "momentum", test_momentum }, { "feel", test_feel },
		{ "steps", test_steps }, { "robust", test_robust }, { "steep", test_steep }, { "review", test_review }, { "hidden", test_hidden_bones }, { "time", test_time } };
	for (int i = 1; i < argc; ++i)
		if (std::none_of(std::begin(sections), std::end(sections), [&](const auto &s) { return std::string(s.name) == argv[i]; }))
		{
			std::printf("no section %s\n", argv[i]);
			return 2;
		}
	for (const auto &s : sections)
		if (argc < 2 || std::any_of(argv + 1, argv + argc, [&](const char *a) { return std::string(s.name) == a; }))
			s.run();
	std::printf("%d passed, %d failed\n", passes, failures);
	return failures != 0;
}
