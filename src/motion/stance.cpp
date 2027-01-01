#include "stance.hpp"

#include "../bake/dat.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace hifi::motion
{
	namespace
	{
		struct turn // x y z w
		{
			float q[4] = { 0, 0, 0, 1 };
		};
		// a, then b (032B50)
		turn operator*(const turn &a, const turn &b)
		{
			const float *p = a.q, *q = b.q;
			return { { q[0] * p[3] + q[3] * p[0] + (p[1] * q[2] - q[1] * p[2]), q[3] * p[1] + q[1] * p[3] + (q[0] * p[2] - p[0] * q[2]),
				p[3] * q[2] + q[3] * p[2] + (p[0] * q[1] - p[1] * q[0]), q[3] * p[3] - (q[2] * p[2] + q[1] * p[1] + q[0] * p[0]) } };
		}
		turn unit(turn a)
		{
			const float l = std::sqrt(a.q[0] * a.q[0] + a.q[1] * a.q[1] + a.q[2] * a.q[2] + a.q[3] * a.q[3]);
			if (!(l > 1e-9f))
				return {};
			for (float &v : a.q)
				v /= l;
			return a;
		}
		turn between(const turn &a, const turn &b, float t)
		{
			float c = 0;
			for (int k = 0; k < 4; ++k)
				c += a.q[k] * b.q[k];
			const float s = c < 0 ? -1.0f : 1.0f, angle = std::acos(std::min(1.0f, std::fabs(c)));
			const float from = angle > 1e-3f ? std::sin((1 - t) * angle) / std::sin(angle) : 1 - t, to = angle > 1e-3f ? std::sin(t * angle) / std::sin(angle) : t;
			turn o;
			for (int k = 0; k < 4; ++k)
				o.q[k] = a.q[k] * from + b.q[k] * s * to;
			return unit(o);
		}
		struct axes // rows, each of length 1
		{
			float m[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
		};
		axes rows_of(const turn &t) // (032FE0)
		{
			const float x = t.q[0], y = t.q[1], z = t.q[2], w = t.q[3];
			return { { 1 - 2 * (z * z + y * y), 2 * (z * w + y * x), 2 * (z * x - y * w), 2 * (y * x - z * w), 1 - 2 * (z * z + x * x), 2 * (w * x + z * y),
				2 * (y * w + z * x), 2 * (z * y - w * x), 1 - 2 * (y * y + x * x) } };
		}
		turn turn_of(const axes &a)
		{
			const float *m = a.m, t = m[0] + m[4] + m[8];
			if (t > 0)
				return unit({ { m[5] - m[7], m[6] - m[2], m[1] - m[3], 1 + t } });
			if (m[0] > m[4] && m[0] > m[8])
				return unit({ { 1 + m[0] - m[4] - m[8], m[3] + m[1], m[6] + m[2], m[5] - m[7] } });
			if (m[4] > m[8])
				return unit({ { m[3] + m[1], 1 + m[4] - m[0] - m[8], m[7] + m[5], m[6] - m[2] } });
			return unit({ { m[6] + m[2], m[7] + m[5], 1 + m[8] - m[0] - m[4], m[1] - m[3] } });
		}
		void row(const float *v, const axes &a, float *out)
		{
			const float x = v[0], y = v[1], z = v[2];
			for (int c = 0; c < 3; ++c)
				out[c] = x * a.m[c] + y * a.m[3 + c] + z * a.m[6 + c];
		}
		axes operator*(const axes &a, const axes &b)
		{
			axes o;
			for (int r = 0; r < 3; ++r)
				row(&a.m[r * 3], b, &o.m[r * 3]);
			return o;
		}
		axes back(const axes &a) { return { { a.m[0], a.m[3], a.m[6], a.m[1], a.m[4], a.m[7], a.m[2], a.m[5], a.m[8] } }; }
		// The rows made of length 1, their lengths out; false: shrunk to nothing
		bool measure(const float *rows, axes &a, float size[3])
		{
			bool sound = true;
			for (int r = 0; r < 3; ++r)
			{
				const float *v = rows + r * 3;
				size[r] = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
				if (!(size[r] > 1e-5f))
					size[r] = 0, sound = false;
				else
					for (int c = 0; c < 3; ++c)
						a.m[r * 3 + c] = v[c] / size[r];
			}
			return sound;
		}

		// Where a bone is against its parent
		struct place
		{
			turn q;
			float t[3] = {}, size[3] = { 1, 1, 1 }; // (its size with its parents')
		};
		place mix(const place &a, const place &b, float t)
		{
			if (t <= 0)
				return a;
			if (t >= 1)
				return b;
			place o;
			o.q = between(a.q, b.q, t);
			for (int c = 0; c < 3; ++c)
				o.t[c] = a.t[c] + (b.t[c] - a.t[c]) * t, o.size[c] = a.size[c] + (b.size[c] - a.size[c]) * t;
			return o;
		}
		// A clip's bone (the k-th of it) at a phase: turn, then the rest's; shift added to the rest's (034620)
		place at(const clip &c, size_t k, float phase, const skeleton &sk, const float *parent_size)
		{
			phase = std::isfinite(phase) ? std::clamp(phase, 0.0f, float(c.frames)) : 0.0f;
			const uint32_t a = std::min(uint32_t(phase), c.frames), b = std::min(a + 1, c.frames), i = c.bones[k];
			const float s = phase - float(a), *u = &c.values[(k * (c.frames + 1) + a) * 10], *v = &c.values[(k * (c.frames + 1) + b) * 10];
			turn q, rest;
			float same = 0;
			for (int n = 0; n < 4; ++n)
				same += u[n] * v[n], rest.q[n] = sk.rest_q[i][n];
			for (int n = 0; n < 4; ++n)
				q.q[n] = u[n] * (1 - s) + v[n] * (same < 0 ? -s : s);
			place p;
			p.q = unit(unit(q) * rest);
			for (int n = 0; n < 3; ++n)
			{
				p.t[n] = (sk.rest_t[i][n] + u[4 + n] * (1 - s) + v[4 + n] * s) * parent_size[n];
				p.size[n] = (u[7 + n] * (1 - s) + v[7 + n] * s) * parent_size[n];
			}
			return p;
		}

		struct files
		{
			const char *body;
			uint32_t one, two; // (the client's tables at 35D754 and 35D7C4, by race)
		};
		constexpr files kFiles[] = { { "hume_m", 9672, 40815 }, { "hume_f", 12848, 42095 }, { "elvaan_m", 16024, 43375 }, { "elvaan_f", 19200, 44655 },
			{ "taru", 22376, 45935 }, { "mithra", 25776, 47215 }, { "galka", 28952, 48495 } };
		constexpr int kTypes = 14; // (weapon types 0-13 have a set)
	}

	bool read_clip(const uint8_t *data, size_t size, uint32_t skeleton_bones, clip &out)
	{
		out = clip();
		if (data == nullptr || size < 10 || skeleton_bones > kMaxBones)
			return false;
		uint16_t elements, frames;
		std::memcpy(&elements, data + 2, 2);
		std::memcpy(&frames, data + 4, 2);
		if (elements == 0 || elements > skeleton_bones || frames == 0 || frames > 1024 || size < 10 + size_t(elements) * 84)
			return false;
		const uint8_t *const base = data + 10;
		const size_t room = size - 10;
		clip c;
		c.frames = frames - 1u;
		struct element
		{
			uint32_t bone, at[10];
			float still[10];
		};
		std::vector<element> all(elements);
		for (uint32_t e = 0; e < elements; ++e)
		{
			uint32_t w[21];
			std::memcpy(w, base + size_t(e) * 84, 84);
			element &x = all[e];
			x.bone = w[0];
			if (x.bone >= skeleton_bones)
				return false;
			for (int n = 0; n < 10; ++n)
			{
				const int from = n < 4 ? 1 + n : n < 7 ? 9 + n - 4 : 15 + n - 7;
				x.at[n] = w[from] & 0x7FFFFFFF; // (0: the same throughout)
				std::memcpy(&x.still[n], &w[from + (n < 4 ? 4 : 3)], 4);
				if (x.at[n] != 0 && size_t(x.at[n]) * 4 + size_t(frames) * 4 > room)
					return false;
			}
		}
		std::sort(all.begin(), all.end(), [](const element &a, const element &b) { return a.bone < b.bone; });
		c.values.reserve(size_t(elements) * frames * 10);
		for (const element &x : all)
		{
			if (!c.bones.empty() && c.bones.back() == x.bone)
				return false;
			c.bones.push_back(uint8_t(x.bone));
			for (uint32_t f = 0; f < frames; ++f)
				for (int n = 0; n < 10; ++n)
				{
					float v = x.still[n];
					if (x.at[n] != 0)
						std::memcpy(&v, base + (size_t(x.at[n]) + f) * 4, 4);
					if (!std::isfinite(v))
						return false;
					c.values.push_back(v);
				}
		}
		out = std::move(c);
		return true;
	}

	bool read_armed(const std::vector<uint8_t> &dat, uint32_t skeleton_bones, armed_set &out)
	{
		out = armed_set();
		armed_set s;
		for (const bake::chunk &c : bake::chunks(dat))
		{
			if (c.type != 0x2B)
				continue;
			const auto is = [&](const char *n) { return std::memcmp(c.name, n, 4) == 0; };
			clip *const to = is("btl0") ? &s.legs : is("btl1") ? &s.body : is("run1") ? &s.going[size_t(gait::run)] : is("wlk1") ? &s.going[size_t(gait::walk)] :
				is("mvl1") ? &s.going[size_t(gait::left)] : is("mvr1") ? &s.going[size_t(gait::right)] : is("mvb1") ? &s.going[size_t(gait::back)] : nullptr;
			if (to != nullptr && !read_clip(c.body, c.size, skeleton_bones, *to))
				return false;
		}
		if (!s.legs || !s.body || !s.going[size_t(gait::run)] || !s.going[size_t(gait::walk)])
			return false;
		// (drawing and putting away: which motion and how long from the file's own schedulers, as the game plays them. With two
		// weapons "in N" only starts one for each hand: the main one's, "in1N", stands for both. None: the stance fades in)
		const std::vector<bake::chunk> all = bake::chunks(dat);
		const auto read_change = [&](const char *const (&names)[2], change &to) {
			for (const char *n : names)
				for (const bake::chunk &c : all)
				{
					if (c.type != 0x07 || std::memcmp(c.name, n, 4) != 0 || c.size < 0x40)
						continue;
					uint32_t from = 0;
					std::memcpy(&from, c.body + 0x14, 4); // (the op list, from the chunk's start: its header is 16 bytes)
					for (size_t p = from - 16; from >= 16 && p + 4 <= c.size;)
					{
						uint32_t w = 0;
						std::memcpy(&w, c.body + p, 4);
						const size_t size = size_t(w >> 8 & 0x1F) * 4;
						if ((w & 0xFF) == 0 || size == 0 || p + size > c.size)
							break;
						if ((w & 0xFF) == 0x05 && size >= 12)
						{
							int16_t lasts = 0;
							std::memcpy(&lasts, c.body + p + 6, 2);
							change got;
							for (const bake::chunk &m : all)
								if (m.type == 0x2B && std::memcmp(m.name, c.body + p + 8, 3) == 0)
									if (clip *const half = m.name[3] == '0' ? &got.legs : m.name[3] == '1' ? &got.body : nullptr; half != nullptr)
										read_clip(m.body, m.size, skeleton_bones, *half);
							got.seconds = float(lasts) / 60.0f;
							// (the sound's op, 57 "sinr" or "sotr", by the waits of those before it)
							int after = 0;
							for (size_t q = from - 16; q + 8 <= c.size;)
							{
								uint32_t v = 0;
								int16_t wait = 0;
								std::memcpy(&v, c.body + q, 4), std::memcpy(&wait, c.body + q + 4, 2);
								const size_t long_ = size_t(v >> 8 & 0x1F) * 4;
								if ((v & 0xFF) == 0 || long_ == 0)
									break;
								if ((v & 0xFF) == 0x57 && lasts > 0)
								{
									got.taken = std::clamp(float(after) / float(lasts), 0.1f, 0.9f);
									if (long_ >= 12 && q + 12 <= c.size)
										std::memcpy(got.sound, c.body + q + 8, 4);
									break;
								}
								if (long_ >= 8)
									after += wait;
								q += long_;
							}
							if (got && got.seconds < 5.0f)
							{
								to = std::move(got);
								return;
							}
						}
						p += size;
					}
				}
		};
		for (int n = 0; n < kChanges; ++n)
		{
			const char d = char('0' + n);
			const char in0[5] = { 'i', 'n', ' ', d, 0 }, in1[5] = { 'i', 'n', '1', d, 0 }, out0[5] = { 'o', 'u', 't', d, 0 }, out1[5] = { 'o', 't', '1', d, 0 };
			read_change({ in0, in1 }, s.draw[n]);
			read_change({ out0, out1 }, s.sheathe[n]);
		}
		out = std::move(s);
		return true;
	}

	uint32_t armed_file(const body &b, int type, bool two)
	{
		if (type < 0 || type >= kTypes)
			return 0;
		for (const files &f : kFiles)
			if (std::strcmp(f.body, b.name) == 0)
				return (two ? f.two : f.one) + uint32_t(type);
		return 0;
	}

	void arm(const skeleton &sk, const armed_set &set, const armed &how, const float *root, bone *bones)
	{
		const bool doing = how.doing != nullptr && *how.doing && how.doing_share > 0.0f;
		if ((!(how.amount > 0.0f) && !doing) || !set.legs || !set.body || sk.bones == 0 || sk.bones > kMaxBones)
			return;
		const float amount = std::clamp(how.amount, 0.0f, 1.0f), moving = std::clamp(how.moving, 0.0f, 1.0f);
		const clip &named = set.going[size_t(how.how) < size_t(gait::count) ? size_t(how.how) : 0], &going = named ? named : set.going[0];
		// (each bone's place in the clips: -1 not in it)
		int16_t in_legs[kMaxBones], in_body[kMaxBones], in_going[kMaxBones], does_legs[kMaxBones], does_body[kMaxBones];
		const auto index = [&](const clip &c, int16_t *in) {
			std::fill_n(in, kMaxBones, int16_t(-1));
			for (size_t k = 0; k < c.bones.size(); ++k)
				if (c.bones[k] < sk.bones)
					in[c.bones[k]] = int16_t(k);
		};
		index(set.legs, in_legs), index(set.body, in_body), index(going, in_going);
		if (doing)
			index(how.doing->legs, does_legs), index(how.doing->body, does_body);

		axes was[kMaxBones], now[kMaxBones], actor;
		float size[kMaxBones][3], armed_size[kMaxBones][3], from[kMaxBones][3], actor_size[3];
		const float rows[9] = { root[0], root[1], root[2], root[4], root[5], root[6], root[8], root[9], root[10] };
		if (!measure(rows, actor, actor_size))
			return;
		for (uint32_t i = 0; i < sk.bones; ++i)
		{
			const uint32_t p = sk.parent[i];
			const axes &was_p = i == 0 ? actor : was[p], &now_p = i == 0 ? actor : now[p];
			const float *const size_p = i == 0 ? actor_size : armed_size[p], *const from_p = i == 0 ? root + 12 : from[p], *const to_p = i == 0 ? root + 12 : &bones[p].m[9];
			const bool there = measure(bones[i].m, was[i], size[i]);
			if (!there) // (a bow out of a fight, shrunk to nothing: it has no turn of its own)
				was[i] = was_p;
			std::memcpy(from[i], &bones[i].m[9], 12);
			// where the game has it against its parent
			place game;
			const float d[3] = { from[i][0] - from_p[0], from[i][1] - from_p[1], from[i][2] - from_p[2] };
			game.q = turn_of(was[i] * back(was_p));
			row(d, back(was_p), game.t);
			std::memcpy(game.size, size[i], sizeof(game.size));
			// and where it belongs armed: the stance standing; moving, the game's own legs and the armed walk's or run's body
			place want = game;
			if (in_legs[i] >= 0)
				want = mix(at(set.legs, size_t(in_legs[i]), how.stand_phase, sk, size_p), game, moving);
			else if (in_body[i] >= 0)
				want = mix(at(set.body, size_t(in_body[i]), how.stand_phase, sk, size_p), in_going[i] >= 0 ? at(going, size_t(in_going[i]), how.going_phase, sk, size_p) : game, moving);
			if (!there)
				game.q = want.q;
			want = mix(game, want, amount);
			// (drawing or putting away, over either: on the move with the arms and the body alone)
			if (doing && does_legs[i] >= 0)
				want = mix(want, at(how.doing->legs, size_t(does_legs[i]), how.done * float(how.doing->legs.frames), sk, size_p), how.doing_share * (1.0f - moving));
			else if (doing && does_body[i] >= 0)
				want = mix(want, at(how.doing->body, size_t(does_body[i]), how.done * float(how.doing->body.frames), sk, size_p), how.doing_share);
			std::memcpy(armed_size[i], want.size, sizeof(want.size));
			now[i] = rows_of(want.q) * now_p;
			for (int k = 0; k < 9; ++k)
				bones[i].m[k] = now[i].m[k] * want.size[k / 3];
			float t[3];
			row(want.t, now_p, t);
			for (int c = 0; c < 3; ++c)
				bones[i].m[9 + c] = to_p[c] + t[c];
		}
	}

	void put_away(const skeleton &sk, const bone *bones, float root_y, int main, int off, away &out)
	{
		out = away();
		const auto at = [&](int slot) { return slot >= int(kItemFirst) && slot <= int(kItemLast) ? int(sk.slot[slot]) : -1; };
		const int held[2] = { at(main), at(off) };
		bool item[kMaxBones] = {}, in_hand[kMaxBones] = {};
		for (uint32_t k = kItemFirst; k <= kItemLast; ++k)
			if (sk.slot[k] > 0 && uint32_t(sk.slot[k]) < sk.bones)
				item[sk.slot[k]] = true;
		for (uint32_t i = 2; i < sk.bones && i < kMaxBones; ++i)
		{
			const uint32_t p = sk.parent[i];
			in_hand[i] = int(i) == held[0] || int(i) == held[1] || in_hand[p];
			if (in_hand[i])
				continue;
			const float *const m = bones[i].m;
			float size = 0;
			for (int k = 0; k < 9; ++k)
				size += std::fabs(m[k]);
			out.bone[i] = out.bone[p] || size < 1e-3f || (item[i] && m[10] - root_y > 0.04f);
		}
	}

	void hide(const skeleton &sk, const away &what, bone *bones)
	{
		for (uint32_t i = 2; i < sk.bones && i < kMaxBones; ++i)
			if (what.bone[i])
				std::fill_n(bones[i].m, 9, 0.0f);
	}
}
