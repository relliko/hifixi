#pragma once

// The approved demo's scenes for the motion solver's tests and player (research/motion-demo/index.html SCENES): their
// ground, and the recordings of the game's poses in them (check.js record; build\motion).

#include "../src/motion/solver.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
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

	// Real stairs, as Lower Jeuno's: 0.25 high, 0.5 deep, nine of them, up along x from 1 (down: the other way about), and
	// a kerb across the way at 7. The game puts the root on each step at once
	struct tall_stairs : mo::surface
	{
		float kerb = 0.0f;
		bool at(const float p[3], float &y, float n[3]) const override
		{
			const float k = std::clamp(std::floor((p[0] - 1.0f) / 0.5f) + 1.0f, 0.0f, 9.0f);
			y = -0.25f * k - (p[0] > 7.0f ? kerb : 0.0f);
			n[0] = 0, n[1] = -1, n[2] = 0;
			return std::fabs(y - p[1]) < 1.5f;
		}
	};
	// A steep hillside, as Lower Jeuno's ramp and West Ronfaure's: 33 degrees, up along x
	struct steep_hill : mo::surface
	{
		static constexpr float kUp = 0.65f;
		bool at(const float p[3], float &y, float n[3]) const override
		{
			const float l = std::sqrt(kUp * kUp + 1);
			y = -kUp * p[0];
			n[0] = -kUp / l, n[1] = -1 / l, n[2] = 0;
			return true;
		}
	};
	struct recording
	{
		uint32_t bones = 0, steps = 0, width = 0;
		std::vector<float> f;
		float lost[3] = {}; // (where move found no ground)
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
		// The same walk somewhere else: turned by `yaw` about its start, which goes to `to`, and standing on that ground (at
		// its height, or gliding there over `glide` seconds). False where there's no ground on the way
		bool move(const mo::surface &g, const float to[3], float yaw, float glide)
		{
			const float c = std::cos(yaw), s = std::sin(yaw), from[3] = { f[1], f[2], f[3] };
			float height = to[1], shown = 0;
			for (uint32_t i = 0; i < steps; ++i)
			{
				float *v = &f[size_t(i) * width];
				const auto turn = [&](float *p) { const float x = p[0], z = p[2]; p[0] = c * x + s * z, p[2] = c * z - s * x; };
				float root[3] = { v[1] - from[0], 0, v[3] - from[2] }, n[3];
				turn(root);
				root[0] += to[0], root[1] = height, root[2] += to[2];
				if (!g.at(root, height, n))
				{
					std::memcpy(lost, root, sizeof(lost));
					return false;
				}
				shown = i == 0 || glide <= 0 ? height : shown + (height - shown) * (1 - std::exp(-1.0f / 120 / glide));
				const float old[3] = { v[1], v[2], v[3] };
				const auto place = [&](float *p) {
					for (int k = 0; k < 3; ++k)
						p[k] -= old[k];
					turn(p);
					p[0] += root[0], p[1] += shown, p[2] += root[2];
				};
				for (uint32_t b = 0; b < bones; ++b)
				{
					float *m = v + 17 + b * 12;
					turn(m), turn(m + 3), turn(m + 6);
					place(m + 9);
				}
				place(v + 12);
				turn(v + 5);
				v[1] = root[0], v[2] = shown, v[3] = root[2], v[4] += yaw;
			}
			return true;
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

	inline std::vector<uint8_t> file(const std::string &path)
	{
		std::ifstream f(path, std::ios::binary);
		return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
	}
	// The first Sk2 chunk's data of one of the game's files
	inline std::vector<uint8_t> sk2(const char *rel)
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
	inline const want_body kBodies[7] = {
#include "motion_bodies.inc"
	};

	inline bool load_body(const std::string &race, mo::skeleton &sk, mo::body &b)
	{
		for (const want_body &w : kBodies)
			if (race == w.name)
			{
				const std::vector<uint8_t> d = sk2(w.rel);
				return mo::read_skeleton(d.data(), d.size(), sk) && mo::find_body(sk, b);
			}
		return false;
	}
	inline float apart(const mo::bone &a, const mo::bone &b) { return std::hypot(a.m[9] - b.m[9], a.m[10] - b.m[10], a.m[11] - b.m[11]); }
	inline float angle(const mo::bone &a, const mo::bone &b)
	{
		float tr = 0, la = 0, lb = 0;
		for (int i = 0; i < 9; ++i)
			tr += a.m[i] * b.m[i], la += a.m[i] * a.m[i], lb += b.m[i] * b.m[i];
		return std::acos(std::clamp((tr / std::sqrt(la * lb) * 3 - 1) / 2, -1.0f, 1.0f)) * 57.29578f;
	}
	inline const std::string kRecordings = "build\\motion\\";

	// A child's turn against its parent, from the rows
	inline mo::bone local(const mo::bone &c, const mo::bone &p)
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
		std::vector<uint8_t> held; // (bit k: foot k is planted, not stepping)
		uint32_t left_alone = 0;
		float stride = 0; // (as measured, at the end)
	};
	struct how
	{
		mo::options o = { .weight = false }; // (as the demo; test_momentum has its own)
		double hz = 120;
		bool measured = false;
		float scale = 1.0f, weight = 1.0f;
		bool slot_fight = true;
	};
	inline played play(const recording &r, const mo::skeleton &sk, const mo::body &b, const mo::surface *g, const how &h)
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
			p.stride = s->stride;
			p.held.push_back(uint8_t((s->foot[0].planted && s->foot[0].step <= 0) | (s->foot[1].planted && s->foot[1].step <= 0) << 1));
		}
		return p;
	}

	// The furthest the hips go up or down in a frame of 1/60 s (a scene at 120)
	inline double hips_jump(const recording &r, const played *p)
	{
		double most = 0;
		for (uint32_t i = 2; i < r.steps; ++i)
			most = std::max<double>(most, std::fabs((p ? p->out[i][1] : r.pose(i)[1]).m[10] - (p ? p->out[i - 2][1] : r.pose(i - 2)[1]).m[10]));
		return most;
	}

	// How fast the toes slide while the foot is planted and they're down (yalms a second), and the game's at the same
	// moments; a foot landing, letting go or taking a small step is meant to move
	constexpr double kSlideLeft = 0.08; // (yalms a second allowed beside two thirds of the game's: 1.3 mm a frame at 60)
	struct measures
	{
		double slide = 0, game_slide = 0, ankle = 0, knee_min = 99, knee_max = -99, knee_off = 0, bone = 0, tail = 0, still = 0;
	};
	inline measures measure(const recording &r, const played *p, const mo::skeleton &sk, const mo::body &b, const mo::surface &g, float scale = 1.0f)
	{
		measures m;
		double slid = 0, game_slid = 0, time = 0;
		const auto pose = [&](size_t n) { return p ? p->out[n].data() : r.pose(uint32_t(n)); };
		const size_t steps = p ? p->out.size() : r.steps;
		for (size_t n = 1; n < steps; ++n)
		{
			const mo::bone *a = pose(n - 1), *c = pose(n), *game = r.pose(p ? p->at[n] : uint32_t(n));
			for (const mo::leg &l : b.legs)
			{
				float y = 1e9f, nn[3];
				g.at(&c[l.toe].m[9], y, nn);
				if (p && (p->held[n] & p->held[n - 1] & (&l == &b.legs[0] ? 1 : 2)) && y - c[l.toe].m[10] < (b.toe_height + 0.032f * l.length / 0.834f) * scale)
				{
					slid += std::hypot(c[l.toe].m[9] - a[l.toe].m[9], c[l.toe].m[11] - a[l.toe].m[11]);
					const mo::bone &g1 = r.pose(p->at[n])[l.toe], &g0 = r.pose(p->at[n - 1])[l.toe];
					game_slid += std::hypot(g1.m[9] - g0.m[9], g1.m[11] - g0.m[11]) * scale;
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
			{
				// (what the hands may hold goes with the hand, not with the torso it hangs from: motion_test's test_grip)
				if (std::find(sk.slot + mo::kItemFirst, sk.slot + mo::kItemLast + 1, int16_t(k)) != sk.slot + mo::kItemLast + 1)
					continue;
				// (the game parks some bones 100,000 yalms away: a float has no millimetres there)
				const float long_as = apart(game[k], game[sk.parent[k]]) * scale;
				m.bone = std::max<double>(m.bone, std::fabs(apart(c[k], c[sk.parent[k]]) - long_as) - long_as * 1e-6f);
			}
			for (uint32_t k = 0; k < b.chain_count; ++k)
				if (b.chains[k].kind == mo::part::tail)
					m.tail = std::max<double>(m.tail, apart(a[b.chains[k].bone[b.chains[k].count - 1]], c[b.chains[k].bone[b.chains[k].count - 1]]) * 120);
		}
		m.slide = time > 0 ? slid / time : 0, m.game_slide = time > 0 ? game_slid / time : 0;
		return m;
	}
}
