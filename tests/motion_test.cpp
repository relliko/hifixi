/*
 * Offline test of the character motion solver (src/motion, docs/character-motion.md): the seven bodies from the
 * installed game's files, and adjust() against the recordings of the approved demo (research/motion-demo check.js
 * record, build\motion\gold_*.bin; those checks are skipped, and said so, when the recordings aren't there).
 *
 *   build\motion_test.exe
 */

#include "motion_scenes.hpp"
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
	// ------------------------------------------------------------------------------------------------ the solver
	using scenes::recording;
	bool load_body(const std::string &race, mo::skeleton &sk, mo::body &b)
	{
		for (const want_body &w : kBodies)
			if (race == w.name)
			{
				const std::vector<uint8_t> d = sk2(w.rel);
				return mo::read_skeleton(d.data(), d.size(), sk) && mo::find_body(sk, b);
			}
		return false;
	}
	float apart(const mo::bone &a, const mo::bone &b) { return std::hypot(a.m[9] - b.m[9], a.m[10] - b.m[10], a.m[11] - b.m[11]); }
	float angle(const mo::bone &a, const mo::bone &b)
	{
		float tr = 0, la = 0, lb = 0;
		for (int i = 0; i < 9; ++i)
			tr += a.m[i] * b.m[i], la += a.m[i] * a.m[i], lb += b.m[i] * b.m[i];
		return std::acos(std::clamp((tr / std::sqrt(la * lb) * 3 - 1) / 2, -1.0f, 1.0f)) * 57.29578f;
	}
	std::string num(double v, int digits = 3)
	{
		char t[32];
		std::snprintf(t, sizeof(t), "%.*f", digits, v);
		return t;
	}
	// A child's turn against its parent, from the rows
	mo::bone local(const mo::bone &c, const mo::bone &p)
	{
		mo::bone o = {};
		for (int i = 0; i < 3; ++i)
			for (int k = 0; k < 3; ++k)
				o.m[i * 3 + k] = c.m[i * 3] * p.m[k * 3] + c.m[i * 3 + 1] * p.m[k * 3 + 1] + c.m[i * 3 + 2] * p.m[k * 3 + 2];
		return o;
	}

	// A whole scene through the solver at so many frames a second (120: every recorded step)
	struct played
	{
		std::vector<std::vector<mo::bone>> out;
		std::vector<uint32_t> at;
		uint32_t left_alone = 0;
	};
	struct how
	{
		mo::options o;
		double hz = 120;
		bool measured = false;
		float scale = 1.0f, weight = 1.0f;
		bool slot_fight = true;
	};
	played play(const recording &r, const mo::skeleton &sk, const mo::body &b, const mo::surface *g, const how &h)
	{
		played p;
		auto s = std::make_unique<mo::state>();
		std::memset(s.get(), 0, sizeof(*s));
		std::vector<mo::bone> scaled(r.bones);
		for (double t = 0; ; t += 1.0 / h.hz)
		{
			const uint32_t i = uint32_t(std::lround(t * 120));
			if (i >= r.steps)
				break;
			mo::input in;
			r.fill(i, in);
			in.sk = &sk, in.b = &b, in.ground = g, in.dt = 1.0 / h.hz, in.weight = h.weight;
			if (h.measured)
				in.stride = -1.0f;
			if (h.scale != 1.0f)
			{
				for (uint32_t k = 0; k < r.bones; ++k)
					for (int c = 0; c < 12; ++c)
						scaled[k].m[c] = c < 9 ? in.pose[k].m[c] * h.scale : in.root[c - 9] + (in.pose[k].m[c] - in.root[c - 9]) * h.scale;
				in.pose = scaled.data();
			}
			p.out.emplace_back(r.bones);
			p.at.push_back(i);
			if (!mo::adjust(*s, in, h.o, p.out.back().data()))
				p.left_alone++;
		}
		return p;
	}

	const std::string kRecordings = "build\\motion\\";

	void golden(const mo::skeleton &sk, mo::body b, const char *which, std::initializer_list<const char *> list, const mo::options &o, bool head_and_loose)
	{
		// (the demo counts a knee's 1 to 62 degrees from how she stands, not from the skeleton's rest pose)
		const float stands[2][2] = { { -2.20f, -2.35f }, { 2.99f, 3.20f } };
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
			check(p.left_alone == 0 && far < 0.01f && turn < (std::string(scene) == "look" ? 6.0f : 1.0f), std::string("the demo's ") + scene + " (" + which + "): furthest " + num(far * 100, 2) + " cm (bone " + std::to_string(far_bone) + " at " +
				num(far_at / 120.0, 2) + " s), " + num(turn, 2) + " degrees (bone " + std::to_string(turn_bone) + " at " + num(turn_at / 120.0, 2) + " s)");
			if (head_and_loose)
				check(tip < 0.02f, std::string("  its loose parts: furthest ") + num(tip * 100, 2) + " cm");
		}
	}

	// How far the toes slide while they're down (yalms a second, the middle over the time they're within 2 cm of the
	// lowest they get), the game's or ours
	struct measures
	{
		double slide = 0, ankle = 0, knee_min = 99, knee_max = -99, knee_off = 0, bone = 0, tail = 0, still = 0;
	};
	measures measure(const recording &r, const played *p, const mo::skeleton &sk, const mo::body &b, const mo::surface &g, float scale = 1.0f)
	{
		measures m;
		double slid = 0, time = 0;
		const auto pose = [&](size_t n) { return p ? p->out[n].data() : r.pose(uint32_t(n)); };
		const size_t steps = p ? p->out.size() : r.steps;
		for (size_t n = 1; n < steps; ++n)
		{
			const mo::bone *a = pose(n - 1), *c = pose(n), *game = r.pose(p ? p->at[n] : uint32_t(n));
			for (const mo::leg &l : b.legs)
			{
				float y, nn[3];
				g.at(&c[l.toe].m[9], y, nn);
				if (y - c[l.toe].m[10] < 0.05f * l.length / 0.834f * scale)
				{
					slid += std::hypot(c[l.toe].m[9] - a[l.toe].m[9], c[l.toe].m[11] - a[l.toe].m[11]);
					time += 1.0 / 120;
				}
				const uint8_t shin = sk.parent[l.ankle];
				m.ankle = std::max<double>(m.ankle, angle(local(c[l.ankle], c[shin]), local(game[l.ankle], game[shin])));
				for (int k = 0; k < l.knees; ++k)
				{
					// (the turn from the rest pose about the parent's z, and what's left of it about any other axis)
					const float *q = sk.rest_q[l.knee[k]];
					const mo::bone t = local(c[l.knee[k]], c[sk.parent[l.knee[k]]]);
					// rows of the rest turn
					const float x = q[0], yy = q[1], z = q[2], w = q[3];
					const mo::bone rest = { { 1 - 2 * (yy * yy + z * z), 2 * (x * yy + z * w), 2 * (x * z - yy * w), 2 * (x * yy - z * w), 1 - 2 * (x * x + z * z), 2 * (yy * z + x * w), 2 * (x * z + yy * w), 2 * (yy * z - x * w), 1 - 2 * (x * x + yy * yy), 0, 0, 0 } };
					// D (row vectors) = rest^T t: v rest^-1 -> then t
					float d[9] = {};
					for (int i = 0; i < 3; ++i)
						for (int j = 0; j < 3; ++j)
							for (int e = 0; e < 3; ++e)
								d[i * 3 + j] += rest.m[e * 3 + i] * t.m[e * 3 + j];
					const float sc = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
					const double bend = -std::atan2(d[1], d[0]) * 57.29578;
					m.knee_min = std::min(m.knee_min, bend), m.knee_max = std::max(m.knee_max, bend);
					m.knee_off = std::max<double>(m.knee_off, std::acos(std::clamp(d[8] / sc, -1.0f, 1.0f)) * 57.29578);
				}
			}
			for (uint32_t k = 2; k < sk.bones; ++k) // (the hips are moved from the root on purpose)
				m.bone = std::max<double>(m.bone, std::fabs(apart(c[k], c[sk.parent[k]]) - apart(game[k], game[sk.parent[k]]) * scale));
			for (uint32_t k = 0; k < b.chain_count; ++k)
				if (b.chains[k].kind == mo::part::tail)
					m.tail = std::max<double>(m.tail, apart(a[b.chains[k].bone[b.chains[k].count - 1]], c[b.chains[k].bone[b.chains[k].count - 1]]) * 120);
		}
		m.slide = time > 0 ? slid / time : 0;
		return m;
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
			const measures m = measure(r, &p, sk, b, g), game = measure(r, nullptr, sk, b, g);
			const std::string s = scene;
			const bool uneven = s == "rocks" || s == "hill";
			check(p.left_alone == 0 && m.slide <= game.slide * 0.667 + 0.01, s + ": slides " + num(m.slide, 2) + " yalms a second, the game " + num(game.slide, 2));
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
			std::vector<mo::state> s(24);
			std::vector<mo::bone> out(mo::kMaxBones);
			std::vector<double> took;
			const scenes::ground g("run"); // (the ground is timed where it is: the game's)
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
			check(took[500] < (hz == 60 ? 0.4 : 0.8), "24 characters at " + std::to_string(hz) + " frames a second: " + num(took[500]) + " ms a frame (1 in 100 over " + num(took[990]) + ")");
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

int main()
{
	test_bodies();
	test_feet();
	test_head_and_loose();
	test_stops();
	test_robust();
	test_time();
	std::printf("%d passed, %d failed\n", passes, failures);
	return failures != 0;
}
