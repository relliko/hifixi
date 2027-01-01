#include "bodies.hpp"

#include <cmath>
#include <initializer_list>

namespace hifi::motion
{
	namespace
	{
		constexpr float kDeg = 3.14159265358979f / 180.0f;

		// The numbers of the approved demo (research/motion-demo/index.html, CHAINS); the tail calmer than its (stiff 260,
		// drag 30, push 12, as fast as it likes: its end reached 20 yalms a second when a leg caught it)
		chain row(part kind, std::initializer_list<uint8_t> bones, uint8_t end = 0, float tip = 0.0f)
		{
			chain c;
			c.kind = kind;
			for (uint8_t b : bones)
				c.bone[c.count++] = b;
			c.end = end;
			switch (kind)
			{
			case part::tail: c.tip = 0.11f, c.stiff = 260.0f, c.drag = 45.0f, c.gravity = 1.0f, c.radius = 0.035f, c.limit_deg = 14.0f, c.push = 9.0f, c.fastest = 4.0f; break;
			case part::cloth: c.tip = 0.15f, c.stiff = 120.0f, c.drag = 10.0f, c.gravity = 9.0f, c.radius = 0.03f, c.limit_deg = 48.0f, c.push = 11.0f; break;
			case part::hair: c.tip = 0.07f, c.stiff = 170.0f, c.drag = 11.0f, c.gravity = 3.0f, c.radius = 0.01f, c.limit_deg = 40.0f, c.push = 9.0f; break;
			}
			if (tip > 0.0f)
				c.tip = tip;
			return c;
		}
		// Flaps of one bone each, hanging from the waist
		void flaps(body &b, std::initializer_list<uint8_t> bones)
		{
			for (uint8_t i : bones)
			{
				chain c = row(part::cloth, { i });
				c.hang = true;
				b.chains[b.chain_count++] = c;
			}
		}
		void add(body &b, const chain &c) { b.chains[b.chain_count++] = c; }

		// A world direction of the rest pose (it stands upright, looking along +x) in bone i's own axes
		void own_axes(const skeleton &s, uint32_t i, const float world[3], float out[3])
		{
			float v[3] = { world[0], world[1], world[2] };
			uint8_t up[kMaxBones];
			uint32_t n = 0;
			for (uint32_t b = i;; b = s.parent[b])
			{
				up[n++] = uint8_t(b);
				if (b == 0)
					break;
			}
			while (n-- > 0) // (from the root down: v turned back by each bone's rest turn)
			{
				const float *q = s.rest_q[up[n]], l = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
				const float x = -q[0] / l, y = -q[1] / l, z = -q[2] / l, w = q[3] / l;
				const float tx = 2 * (y * v[2] - z * v[1]), ty = 2 * (z * v[0] - x * v[2]), tz = 2 * (x * v[1] - y * v[0]);
				const float r[3] = { v[0] + w * tx + y * tz - z * ty, v[1] + w * ty + z * tx - x * tz, v[2] + w * tz + x * ty - y * tx };
				v[0] = r[0], v[1] = r[1], v[2] = r[2];
			}
			out[0] = v[0], out[1] = v[1], out[2] = v[2];
		}

		struct entry
		{
			const char *name;
			uint32_t bones;
			int16_t toe[2]; // slots 9 and 8
			uint8_t knees;
			float knee_max_deg; // (the furthest any walk, run, stance or swing of the race's bends one)
			float toe_height;
			uint8_t ranged; // (the bones every one of the race's bows and crossbows is made for: this and the four after it)
		};
		constexpr entry kBodies[] = {
			{ "hume_m", 94, { 37, 31 }, 2, 73.0f, 0.038f, 89 },
			{ "hume_f", 97, { 17, 11 }, 2, 81.0f, 0.019f, 78 },
			{ "elvaan_m", 99, { 15, 9 }, 2, 61.0f, 0.034f, 72 },
			{ "elvaan_f", 99, { 9, 15 }, 2, 68.0f, 0.025f, 26 },
			{ "taru", 93, { 82, 77 }, 1, 109.0f, 0.011f, 45 },
			{ "mithra", 108, { 9, 15 }, 2, 66.0f, 0.018f, 89 },
			{ "galka", 107, { 17, 10 }, 2, 59.0f, 0.045f, 102 },
		};
	}

	bool find_body(const skeleton &s, body &out)
	{
		out = body();
		const entry *e = nullptr;
		uint32_t which = 0;
		for (uint32_t i = 0; i < sizeof(kBodies) / sizeof(kBodies[0]); ++i)
			if (kBodies[i].bones == s.bones && kBodies[i].toe[0] == s.slot[9] && kBodies[i].toe[1] == s.slot[8])
				e = &kBodies[i], which = i;
		if (e == nullptr)
			return false;
		for (int k = 0; k < 2; ++k)
		{
			leg &l = out.legs[k];
			l.toe = uint8_t(e->toe[k]);
			l.ankle = s.parent[l.toe];
			l.knees = e->knees;
			uint8_t b = s.parent[l.ankle];
			for (int n = e->knees - 1; n >= 0; --n, b = s.parent[b])
				l.knee[n] = b;
			l.hip = b;
			for (uint8_t j = l.ankle; j != l.hip; j = s.parent[j])
				l.length += std::sqrt(s.rest_t[j][0] * s.rest_t[j][0] + s.rest_t[j][1] * s.rest_t[j][1] + s.rest_t[j][2] * s.rest_t[j][2]);
			if (l.length < 0.05f || l.hip <= kTorso)
				return false;
		}
		out.name = e->name;
		out.toe_height = e->toe_height;
		out.ranged = e->ranged;
		out.chest = uint8_t(s.slot[7]);
		out.neck = uint8_t(s.slot[3]);
		for (uint32_t i = out.neck + 1u; i < s.bones && out.head == 0; ++i)
			if (s.parent[i] == out.neck)
				out.head = uint8_t(i);
		if (out.chest == 0 || out.neck == 0 || out.head == 0)
			return false;
		for (leg &l : out.legs)
		{
			l.reach = 0.985f;
			for (int n = 0; n < 2; ++n)
				l.least[n] = 1.0f * kDeg, l.most[n] = e->knee_max_deg * kDeg;
		}
		// The waist's flaps: the bones the idling and running motions' third layer moves (research/motion-demo/bodies.py)
		switch (which)
		{
		case 0:
			for (uint8_t b : { uint8_t(38), uint8_t(40), uint8_t(44), uint8_t(46) })
				add(out, row(part::cloth, { b, uint8_t(b + 1) }));
			flaps(out, { 42, 43 });
			break;
		case 1:
			for (uint8_t b : { uint8_t(4), uint8_t(20), uint8_t(22), uint8_t(24) })
				add(out, row(part::cloth, { b, uint8_t(b + 1) }));
			flaps(out, { 18, 19 });
			break;
		case 2:
			for (uint8_t b : { uint8_t(16), uint8_t(19), uint8_t(21), uint8_t(24) })
				add(out, row(part::cloth, { b, uint8_t(b + 1) }));
			flaps(out, { 18, 23 });
			break;
		case 3:
			for (uint8_t b : { uint8_t(16), uint8_t(18), uint8_t(20), uint8_t(24) })
				add(out, row(part::cloth, { b, uint8_t(b + 1) }));
			flaps(out, { 22, 23 });
			break;
		case 4:
			flaps(out, { 83, 84, 85, 86, 87, 88, 89, 90, 91, 92 });
			break;
		case 5:
			add(out, row(part::tail, { 29, 30, 31, 32, 33, 34, 35 }));
			for (uint8_t b : { uint8_t(16), uint8_t(18), uint8_t(20) })
				add(out, row(part::cloth, { b, uint8_t(b + 1) }));
			add(out, row(part::cloth, { 24, 26 }));
			add(out, row(part::cloth, { 27 })); // (24's other side)
			add(out, row(part::hair, { 50 }, 51));
			break;
		case 6:
			add(out, row(part::tail, { 19, 20, 21, 22, 23 }, 0, 0.2f));
			for (uint8_t b : { uint8_t(24), uint8_t(26), uint8_t(28), uint8_t(33) })
				add(out, row(part::cloth, { b, uint8_t(b + 1) }));
			flaps(out, { 30, 31, 32, 35 });
			break;
		}
		// A skirt of flaps all hanging from the waist (every race's but the Mithra's, whose few are as the demo's): each
		// shares its swing with the nearest one on either side of it
		if (which != 5)
			for (uint32_t c = 0; c < out.chain_count; ++c)
			{
				chain &k = out.chains[c];
				if (k.kind != part::cloth)
					continue;
				if (which == 4)
					k.tip = 0.4f; // (their flaps are long for their legs)
				// (wide flaps far apart open too far, and a Tarutaru's pouch hangs on one)
				k.limit_deg = which == 4 ? 20.0f : which == 6 ? 28.0f : 36.0f;
				const float *a = s.rest_t[k.bone[0]];
				const float way = std::atan2(a[2], a[0]);
				float near_by[2] = { 10.0f, 10.0f };
				k.beside[0] = k.beside[1] = uint8_t(c);
				k.share = 0.6f;
				for (uint32_t n = 0; n < out.chain_count; ++n)
				{
					if (n == c || out.chains[n].kind != part::cloth)
						continue;
					const float *b = s.rest_t[out.chains[n].bone[0]];
					float d = std::remainder(std::atan2(b[2], b[0]) - way, 6.2831853f);
					const int to = d > 0 ? 1 : 0;
					d = std::fabs(d);
					if (d < near_by[to])
						near_by[to] = d, k.beside[to] = uint8_t(n);
				}
			}
		const float ahead[3] = { 1, 0, 0 }, down[3] = { 0, 1, 0 };
		own_axes(s, out.head, ahead, out.face);
		for (uint32_t c = 0; c < out.chain_count; ++c)
			if (out.chains[c].hang)
				own_axes(s, out.chains[c].bone[0], down, out.chains[c].down);
		return true;
	}

	bool put_ranged_away(const skeleton &s, const body &b, chars::bone *bones)
	{
		constexpr float kFromRest = 0.15f;
		const uint32_t r = b.ranged;
		if (r == 0 || r >= s.bones)
			return false;
		const float *const m = bones[r].m, *const p = bones[s.parent[r]].m, *const t = s.rest_t[r];
		const float size = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
		float off = 0, whole = 0;
		for (int c = 0; c < 3; ++c)
		{
			const float d = m[9 + c] - (p[9 + c] + t[0] * p[c] + t[1] * p[3 + c] + t[2] * p[6 + c]);
			off += d * d;
		}
		for (int k = 0; k < 9; ++k)
			whole += std::fabs(m[k]);
		if (!(whole > 0.0f) || !(off < kFromRest * kFromRest * size * size))
			return false;
		bool its[kMaxBones] = {};
		for (uint32_t i = r; i < s.bones; ++i)
			if (its[i] = i == r || its[s.parent[i]]; its[i])
				for (int k = 0; k < 9; ++k)
					bones[i].m[k] = 0.0f;
		return true;
	}
}
