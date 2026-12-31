#include "bodies.hpp"

#include <cmath>
#include <initializer_list>

namespace hifi::motion
{
	namespace
	{
		constexpr float kDeg = 3.14159265358979f / 180.0f;

		// The numbers of the approved demo (research/motion-demo/index.html, CHAINS)
		chain row(part kind, std::initializer_list<uint8_t> bones, uint8_t end = 0, float tip = 0.0f)
		{
			chain c;
			c.kind = kind;
			for (uint8_t b : bones)
				c.bone[c.count++] = b;
			c.end = end;
			switch (kind)
			{
			case part::tail: c.tip = 0.11f, c.stiff = 260.0f, c.drag = 30.0f, c.gravity = 1.0f, c.radius = 0.035f, c.limit_deg = 14.0f, c.push = 12.0f; break;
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

		struct entry
		{
			const char *name;
			uint32_t bones;
			int16_t toe[2]; // slots 9 and 8
			uint8_t knees;
			float knee_max_deg; // (the furthest any walk, run, stance or swing of the race's bends one)
		};
		constexpr entry kBodies[] = {
			{ "hume_m", 94, { 37, 31 }, 2, 73.0f },
			{ "hume_f", 97, { 17, 11 }, 2, 81.0f },
			{ "elvaan_m", 99, { 15, 9 }, 2, 61.0f },
			{ "elvaan_f", 99, { 9, 15 }, 2, 68.0f },
			{ "taru", 93, { 82, 77 }, 1, 109.0f },
			{ "mithra", 108, { 9, 15 }, 2, 66.0f },
			{ "galka", 107, { 17, 10 }, 2, 59.0f },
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
		out.chest = uint8_t(s.slot[7]);
		out.neck = uint8_t(s.slot[3]);
		for (uint32_t i = out.neck + 1u; i < s.bones && out.head == 0; ++i)
			if (s.parent[i] == out.neck)
				out.head = uint8_t(i);
		if (out.chest == 0 || out.neck == 0 || out.head == 0)
			return false;
		for (leg &l : out.legs)
			for (int n = 0; n < 2; ++n)
				l.least[n] = 1.0f * kDeg, l.most[n] = e->knee_max_deg * kDeg;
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
		return true;
	}
}
