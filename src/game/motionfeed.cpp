#include "motionfeed.hpp"

#include "game.hpp"
#include "../motion/bodies.hpp"
#include "../motion/ground.hpp"
#include "../motion/skeleton.hpp"
#include "../motion/solver.hpp"
#include "../motion/stance.hpp"
#include "../bake/dat.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <future>
#include <memory>
#include <new>
#include <vector>
#include <windows.h>

namespace hifi::game::motionfeed
{
	namespace
	{
		namespace mo = hifi::motion;
		using bone = chars::bone;

		constexpr double kForget = 2.0;      // seconds unseen
		constexpr double kGone = 0.25;       // seconds not drawn after which it begins again (the solver's own limit)
		constexpr double kMostStep = 0.1;    // (one the game held still for longer goes on from where it was)
		constexpr float kJump = 3.0f;        // yalms in one step: moved there, not walked
		constexpr float kBlendMove = 60.0f / 16.0f, kBlendSwing = 60.0f / 12.0f, kLetGo = 5.0f; // (a second; the game's blends)
		constexpr float kFade = 5.0f;        // (how fast a character's correction comes and goes, a second)
		constexpr double kMostFade = 0.05;   // (seconds of that in one frame, however long it was)
		constexpr float kStance = 4.0f;      // (how fast yours becomes a fight's and back, a second)
		constexpr float kChangeIn = 8.0f / 60.0f, kChangeOut = 8.0f / 60.0f; // (seconds the drawing motion comes in and goes over, the game's own)
		constexpr float kWaitForSet = 0.5f;  // (seconds for its file to be read before the weapon is just there)
		constexpr float kTakes = 0.12f;      // (seconds the weapon takes from hip to hand where no motion carries it)
		constexpr float kInHand = 0.03f;     // (yalms from the grip at which a motion has it in the hand)
		constexpr float kSettle = 4.0f;      // (how fast the far limit follows the crowd, a second)
		constexpr uint32_t kMostKnown = 256; // (characters remembered)
		constexpr uint32_t kSkeletons = 64;

		// A skeleton the game has loaded: whether it's a player's body, and as the solver needs it
		struct frame_of
		{
			uintptr_t resource = 0;
			uint32_t handle = 0, header = 0;
			uint64_t used = 0, id = 0;     // (id: another one for every skeleton read)
			std::vector<uint8_t> data;     // (as read: the Elvaan's two have the same size, bones and name)
			bool body = false;
			mo::skeleton sk;
			mo::body b;
		};

		// What's kept of one that's adjusted
		struct kept
		{
			mo::state s;
			mo::bone raw[mo::kMaxBones], out[mo::kMaxBones];
			double at = 0;          // when it was last solved
			bool solved = false;    // out is of raw (else raw is as it was left)
			float root[3] = {}, velocity[3] = {};
			float moving = 0, swing = 0, swing_legs = 0, live = 1, body = 1;
			bool fighting = false, begun = false;
			bool paced = false;     // velocity is known (two places of it seen)
		};
		struct one
		{
			uintptr_t actor = 0;
			uint64_t skeleton = 0;  // (its frame_of's id)
			uint32_t seq = 0;       // the frame it was last drawn in
			double seen = 0;
			float distance = 0;
			bool chosen = false;     // among the nearest
			bool held = false;       // one of the kMost adjusted: till its correction has faded out
			float strength = 0;      // how much of its correction it has
			std::unique_ptr<kept> k; // (while it's held)
		};

		// What's read of the game for one character
		struct facts
		{
			float matrix[16];
			uint32_t family, linked, whole, upper; // (names; 0: no motion in that layer)
			float look[3], look_valid;
		};

		struct state
		{
			bool on = false, camera = false;
			bool weapon = false; // (yours drawn out of a fight)
			uintptr_t player = 0;
			uint32_t seq = 0, adjusted = 0, held = 0, zone = 0; // (held: how many are)
			uint32_t left = 0, last_left = 0; // (of those, the ones the solver left as the game had them)
			float eye[3] = {}, far_at = kFar;
			double now = 0, last = 0, tick = 0;
			std::vector<one> known;
			std::vector<std::unique_ptr<frame_of>> skeletons;
			uint64_t uses = 0, ids = 0, unread = 0, faults = 0;
			// the cost: this frame's so far, and the last 300 frames'
			int64_t spent = 0;
			float cost[300] = {};
			uint32_t costs = 0, last_adjusted = 0;
			std::unique_ptr<mo::ground> ground;
			// the tests'
			double (*clock)() = nullptr;
			const mo::surface *made = nullptr;
			test::apply_fn instead = nullptr;
		};
		state g;

		// Your armed stance: its motions read from the game's files on a thread of their own, how much of it is shown
		struct stance
		{
			uint32_t file = 0;                         // whose set is in (or being read)
			std::unique_ptr<mo::armed_set> set;        // (null: none, or not yet)
			std::future<std::unique_ptr<mo::armed_set>> coming;
			float amount = 0;
			double at = 0;
			mo::armed how;
			// The weapon drawn and put away by the game's own motion
			enum { nothing, drawing, putting_away } doing = nothing;
			bool out = false;                          // it's out, or was before this change began
			const mo::change *change = nullptr;        // (in `set`; the last one's while it fades)
			bool putting = false;                      // it's putting away that's shown
			bool sounded = false;                      // its sound is played, or past
			float done = 0, share = 0, waited = 0;     // how far along, how much of it is shown, seconds waited for the set

			// Another weapon's: read once this one's has faded out
			void want(uint32_t id, uint32_t bones)
			{
				if (coming.valid())
				{
					if (coming.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
						return;
					set = coming.get();
				}
				if (id == file || amount > 0.0f || share > 0.0f)
					return;
				set.reset();
				file = id;
				if (id != 0)
					coming = std::async(std::launch::async, [id, bones] {
						std::unique_ptr<mo::armed_set> s;
						try
						{
							std::string why;
							const std::wstring path = bake::dat_path(id, why);
							std::vector<uint8_t> dat;
							s = std::make_unique<mo::armed_set>();
							// (the copy an overlay has of it, as the game reads it)
							if (path.empty() || !bake::read_file(bake::overlaid(path), dat) || !mo::read_armed(dat, bones, *s))
								s.reset();
						}
						catch (const std::bad_alloc &) // (no memory left: her own stance)
						{
							s.reset();
						}
						return s;
					});
			}
			void drop()
			{
				if (coming.valid())
					coming.wait(), coming.get();
				set.reset();
				file = 0, amount = 0;
				doing = nothing, out = false, change = nullptr, done = share = waited = 0;
			}
		};
		stance g_stance;

		// The sounds of drawing and putting away: the game's own, from what you wear, played by the game at its own volume.
		// Two of its functions (both dumps): one finds a resource of the actor's by type and name (0CE480: thiscall, its handle
		// into out), the other plays a sound by what a 3D chunk holds ("SeSep", the sound's number at +8; 0382C0: cdecl, pan 0
		// to 127, volume 0 to 127; nothing while the sound is off). Not found: no sound
		constexpr const char *kFindOwn = "83EC24538BD955568B8BE407000057C744241400000000E8";
		constexpr const char *kPlaySound = "A1????????83EC1085C074528B44241885C07D0AC744241800000000EB0D";
		struct sounds
		{
			bool looked = false;
			uintptr_t find_own = 0, play = 0;
			test::sound_fn instead = nullptr;
		};
		sounds g_sounds;
		bool play_own(uintptr_t actor, const char *what, int volume)
		{
			using find_fn = uint32_t *(__fastcall *)(uintptr_t, uintptr_t, uint32_t *, uint32_t, uint32_t, int32_t, uint32_t, uint32_t);
			using play_fn = void(__cdecl *)(const void *, int32_t, int32_t);
			__try
			{
				uint32_t is = 0, handle = 0;
				std::memcpy(&is, what, 4);
				reinterpret_cast<find_fn>(g_sounds.find_own)(actor, 0, &handle, 0x3D, is, -1, 0, 0);
				const uintptr_t resource = handle != 0 ? *reinterpret_cast<const uint32_t *>(uintptr_t(handle)) : 0;
				if (resource == 0 || std::memcmp(reinterpret_cast<const void *>(resource + 0x30), "SeSep", 5) != 0)
					return false;
				static uint32_t payload[8]; // (the number alone is read, but the weapon may be changed before it is)
				std::memcpy(payload, reinterpret_cast<const void *>(resource + 0x30), 12);
				reinterpret_cast<play_fn>(g_sounds.play)(payload, 64, volume);
				return true;
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				return false;
			}
		}
		// (quieter with the camera's distance, as the game's: all of it to 3 yalms, none at 30)
		void sound_of(uintptr_t actor, const char *what, const float *root)
		{
			float far_ = 0;
			if (g.camera)
				far_ = std::sqrt((root[0] - g.eye[0]) * (root[0] - g.eye[0]) + (root[1] - g.eye[1]) * (root[1] - g.eye[1]) * 9.0f + (root[2] - g.eye[2]) * (root[2] - g.eye[2]));
			const int volume = int(127.0f * std::clamp(1.0f - (far_ - 3.0f) / 27.0f, 0.0f, 1.0f));
			if (what[0] == 0 || volume <= 0)
				return;
			if (g_sounds.instead != nullptr)
			{
				g_sounds.instead(what, volume);
				return;
			}
			if (!g_sounds.looked)
				g_sounds.looked = true, g_sounds.find_own = find(kFindOwn), g_sounds.play = find(kPlaySound);
			if (g_sounds.find_own != 0 && g_sounds.play != 0)
				play_own(actor, what, volume);
		}

		double seconds()
		{
			if (g.clock != nullptr)
				return g.clock();
			if (g.tick == 0)
			{
				LARGE_INTEGER f;
				QueryPerformanceFrequency(&f);
				g.tick = 1.0 / double(f.QuadPart);
			}
			LARGE_INTEGER t;
			QueryPerformanceCounter(&t);
			return double(t.QuadPart) * g.tick;
		}
		int64_t ticks()
		{
			LARGE_INTEGER t;
			QueryPerformanceCounter(&t);
			return t.QuadPart;
		}

		constexpr uint32_t name(const char (&s)[4]) { return uint32_t(uint8_t(s[0])) | uint32_t(uint8_t(s[1])) << 8 | uint32_t(uint8_t(s[2])) << 16; }
		// The movements whose feet are adjusted (their fourth character is the layer, '?' or a space)
		bool moves(uint32_t n)
		{
			n &= 0xFFFFFF;
			return n == name("wlk") || n == name("run") || n == name("mvl") || n == name("mvr") || n == name("mvb");
		}
		bool fights(uint32_t n)
		{
			n &= 0xFFFFFF;
			return n == name("btl") || n == name("mvl") || n == name("mvr") || n == name("mvb");
		}
		bool stands(uint32_t n) { return (n & 0xFFFFFF) == name("idl") || (n & 0xFFFFFF) == name("btl"); }
		bool swings(uint32_t n) { return (n & 0xFFFF) == (name("at ") & 0xFFFF) || (n & 0xFFFF) == (name("am ") & 0xFFFF); }

		bool draws(uint32_t n) { return (n & 0xFFFFFF) == name("nto") || (n & 0xFFFFFF) == name("bto"); } // (ntob, bton: drawing, sheathing)

		template <typename T>
		T at(uintptr_t p) { return *reinterpret_cast<const T *>(p); }

		// The newest motion's name in a layer's queue (0: none). Inside read_facts's __try
		uint32_t newest(uintptr_t queue)
		{
			uintptr_t e = at<uint32_t>(queue + 4), last = 0;
			for (int n = 0; e != 0 && n < 16; ++n)
				last = e, e = at<uint32_t>(e + 4);
			if (last == 0)
				return 0;
			const uintptr_t handle = at<uint32_t>(last + 0x34), resource = handle != 0 ? at<uint32_t>(handle) : 0;
			return resource != 0 ? at<uint32_t>(resource + 0x20) : 0;
		}

		// (no C++ objects: SEH)
		bool read_facts(uintptr_t actor, uintptr_t node, uintptr_t matrix, facts &f)
		{
			__try
			{
				std::memcpy(f.matrix, reinterpret_cast<const void *>(matrix), 64);
				f.family = at<uint32_t>(actor + 0x7D8);
				f.linked = at<uint32_t>(actor + 0x768);
				std::memcpy(f.look, reinterpret_cast<const void *>(actor + 0x848), 12);
				f.look_valid = at<float>(actor + 0x854);
				f.whole = newest(node + 0x24);
				f.upper = newest(node + 0x24 + 0x14);
				return true;
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				return false;
			}
		}
		// What an actor's hands have (the slots its items hang from; below 0: none), and whether the game itself says which
		// hand is out (+0x83E, +0x83F: the off hand, the main one)
		struct wielded
		{
			uint32_t family, linked;
			uint16_t out, by_hand; // (out: the game has it drawn, +0x83C)
			int8_t main, off, type; // (type: the main one's, which its motions go by; below 0: none)
			int8_t change;          // (which of them draws it and puts it away: its item's info byte 4)
			uint8_t two;            // (a weapon in each hand)
		};
		bool read_wielded(uintptr_t actor, wielded &w)
		{
			__try
			{
				w.family = at<uint32_t>(actor + 0x7D8);
				w.linked = at<uint32_t>(actor + 0x768);
				w.out = at<uint16_t>(actor + 0x83C);
				w.by_hand = at<uint16_t>(actor + 0x83E);
				w.type = at<int8_t>(actor + 0x87B);
				w.change = at<int8_t>(actor + 0x87C);
				w.two = at<uint8_t>(actor + 0x8B5);
				w.main = at<int8_t>(actor + 0x87E);
				w.off = at<int8_t>(actor + 0x888);
				return true;
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				return false;
			}
		}
		// What layer 0 is playing (the queue at the player's start: each motion laid over the ones before it by its weight,
		// 01B230), its frames, and the matrix the body is posed with
		struct motions
		{
			bool plain = false;                 // the newest is a standing or a going one
			bool standing = false, moving = false;
			float weight = 0;                   // how much of it is going
			float stand_phase = 0, going_phase = 0;
			mo::gait how = mo::gait::run;
		};
		bool gait_of(uint32_t n, mo::gait &how)
		{
			n &= 0xFFFFFF;
			how = n == name("wlk") ? mo::gait::walk : n == name("mvl") ? mo::gait::left : n == name("mvr") ? mo::gait::right : n == name("mvb") ? mo::gait::back : mo::gait::run;
			return moves(n);
		}
		bool read_motions(uintptr_t node, uintptr_t matrix, motions &m, float *root)
		{
			__try
			{
				std::memcpy(root, reinterpret_cast<const void *>(matrix), 64);
				uintptr_t e = at<uint32_t>(node + 0x24 + 4);
				bool first = true;
				for (int n = 0; e != 0 && n < 16; ++n, e = at<uint32_t>(e + 4))
				{
					const uintptr_t handle = at<uint32_t>(e + 0x34), resource = handle != 0 ? at<uint32_t>(handle) : 0;
					const uint32_t is = resource != 0 ? at<uint32_t>(resource + 0x20) : 0;
					const float weight = first ? 1.0f : at<float>(e + 0x10), frame = at<float>(e + 0x24);
					first = false;
					mo::gait how;
					const bool goes = gait_of(is, how);
					m.plain = goes || stands(is);
					if (goes)
						m.moving = true, m.how = how, m.going_phase = frame;
					else if (m.plain)
						m.standing = true, m.stand_phase = frame;
					if (weight >= 0.0f && weight <= 1.0f)
						m.weight += ((goes ? 1.0f : 0.0f) - m.weight) * weight;
				}
				return true;
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				return false;
			}
		}
		bool read_skeleton_words(uintptr_t node, uintptr_t sk2, uint32_t &handle, uint32_t &header)
		{
			__try
			{
				handle = at<uint32_t>(node + 0xC);
				header = at<uint32_t>(sk2 + 0x24);
				return true;
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				return false;
			}
		}
		bool same_bytes(uintptr_t p, const uint8_t *data, size_t size)
		{
			__try
			{
				return std::memcmp(reinterpret_cast<const void *>(p), data, size) == 0;
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				return false;
			}
		}
		// 1 corrected, 0 left as it was, -1 it failed
		int solve(mo::state &s, const mo::input &in, const mo::options &o, bone *out)
		{
			__try
			{
				return mo::adjust(s, in, o, out) ? 1 : 0;
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				return -1;
			}
		}

		// (another skeleton where one was, with the same handle: told by its bytes, 8 KB)
		frame_of *skeleton_of(uintptr_t sk2, uint32_t handle, uint32_t header, uint32_t count)
		{
			g.uses++;
			frame_of *oldest = nullptr;
			for (const auto &f : g.skeletons)
			{
				if (f->resource == sk2 && f->handle == handle && f->header == header && f->sk.bones == count && same_bytes(sk2 + 0x30, f->data.data(), f->data.size()))
				{
					f->used = g.uses;
					return f.get();
				}
				if (oldest == nullptr || f->used < oldest->used)
					oldest = f.get();
			}
			const uint32_t size = ((header >> 7) & 0x7FFFF) * 16;
			if (size <= 16 || size > (1u << 20))
				return nullptr;
			std::vector<uint8_t> data(size - 16);
			if (!read(sk2 + 0x30, data.data(), data.size()))
				return nullptr;
			if (g.skeletons.size() < kSkeletons)
			{
				g.skeletons.push_back(std::make_unique<frame_of>());
				oldest = g.skeletons.back().get();
			}
			*oldest = frame_of();
			oldest->resource = sk2, oldest->handle = handle, oldest->header = header, oldest->used = g.uses;
			oldest->body = mo::read_skeleton(data.data(), data.size(), oldest->sk) && oldest->sk.bones == count && mo::find_body(oldest->sk, oldest->b);
			oldest->id = ++g.ids;
			oldest->data = std::move(data);
			oldest->sk.bones = count; // (what it's looked up by, for one that isn't a body too)
			return oldest;
		}

		// Where the camera is: the point that VIEW x PROJECTION takes to x, y and w 0
		bool eye_of(const float *m, float out[3])
		{
			double a[3][4];
			const int column[3] = { 0, 1, 3 };
			for (int i = 0; i < 3; ++i)
			{
				for (int k = 0; k < 3; ++k)
					a[i][k] = m[k * 4 + column[i]];
				a[i][3] = -double(m[12 + column[i]]);
			}
			const auto det = [&](int x, int y, int z) {
				return a[0][x] * (a[1][y] * a[2][z] - a[1][z] * a[2][y]) - a[0][y] * (a[1][x] * a[2][z] - a[1][z] * a[2][x]) + a[0][z] * (a[1][x] * a[2][y] - a[1][y] * a[2][x]);
			};
			const double d = det(0, 1, 2);
			if (!(std::fabs(d) > 1e-9))
				return false;
			out[0] = float(det(3, 1, 2) / d), out[1] = float(det(0, 3, 2) / d), out[2] = float(det(0, 1, 3) / d);
			return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
		}

		float ease(float x, float to, float step) { return x + std::clamp(to - x, -step, step); }

		// Drawn lately, or in the last frame however long that was
		bool in_view(const one &o) { return o.seen >= g.last || g.now - o.seen <= kGone; }
		void hold(one &o)
		{
			g.held += !o.held;
			o.held = true;
		}
		void let_go(one &o)
		{
			g.held -= o.held;
			o.held = false;
			o.strength = 0;
			o.k.reset();
		}
		// So much of the way from the game's pose to the corrected one
		void corrected(const kept &k, float strength, bone *bones, uint32_t count)
		{
			if (strength >= 1.0f)
			{
				std::memcpy(bones, k.out, size_t(count) * sizeof(bone));
				return;
			}
			for (uint32_t i = 0; i < count; ++i)
				for (int c = 0; c < 12; ++c)
					bones[i].m[c] = k.raw[i].m[c] + (k.out[i].m[c] - k.raw[i].m[c]) * strength;
		}

		// (put: a crossbow that isn't in use was put away, whatever comes of the rest)
		bool run(uintptr_t actor, uintptr_t node, uintptr_t sk2, uintptr_t matrix, bone *bones, uint32_t count, uint32_t seq, bool &put)
		{
			uint32_t handle = 0, header = 0;
			if (!read_skeleton_words(node, sk2, handle, header))
			{
				g.unread++;
				return false;
			}
			const frame_of *const sk = skeleton_of(sk2, handle, header, count);
			if (sk == nullptr || !sk->body)
				return false;
			put = mo::put_ranged_away(sk->sk, sk->b, bones);

			facts f;
			if (!read_facts(actor, node, matrix, f))
			{
				g.unread++;
				return false;
			}
			const float *const m = f.matrix, *const root = m + 12;
			const float across = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]), up = std::sqrt(m[4] * m[4] + m[5] * m[5] + m[6] * m[6]);
			const float distance = std::sqrt((root[0] - g.eye[0]) * (root[0] - g.eye[0]) + (root[1] - g.eye[1]) * (root[1] - g.eye[1]) + (root[2] - g.eye[2]) * (root[2] - g.eye[2]));
			if (!std::isfinite(across + up + distance) || across < 0.01f || up < 0.01f)
				return false;

			one *c = nullptr;
			for (one &o : g.known)
				if (o.actor == actor && o.skeleton == sk->id)
					c = &o;
			if (c == nullptr)
			{
				if (g.known.size() >= kMostKnown)
					return false;
				g.known.emplace_back();
				c = &g.known.back();
				c->actor = actor, c->skeleton = sk->id;
				c->seen = -1e9;
			}
			const bool again = c->seq == seq && c->k != nullptr;
			const double unseen = g.now - c->seen;
			const bool there = in_view(*c); // (before this draw)
			c->seq = seq, c->seen = g.now, c->distance = distance;
			const bool you = actor == g.player;
			const float close = g.far_at * (kNear / kFar);
			const float weight = you ? 1.0f : std::clamp((g.far_at - distance) / (g.far_at - close), 0.0f, 1.0f);
			// (just come into view, not a long frame: all of its correction at once, there's nothing on the screen for it to jump from. After that
			// it comes and goes over some frames, whatever the crowd does)
			if (!there)
			{
				let_go(*c);
				c->chosen = you || g.held < kMost;
				if (c->chosen && weight > 0.0f)
					hold(*c), c->strength = weight;
			}
			else
				c->strength = ease(c->strength, c->held && c->chosen ? weight : 0.0f, float(std::min(unseen, kMostFade)) * kFade);
			if (!c->held || c->strength <= 0.0f)
				return false; // (its place given to another at the next begin)
			if (c->k == nullptr)
				c->k = std::make_unique<kept>();
			kept &k = *c->k;
			const size_t bytes = size_t(count) * sizeof(bone);
			if (!again)
				g.adjusted++;
			// (its second draw in the frame, or a frame the game didn't pose it in: distant ones are posed every second or
			// fourth. The same bones again: solved anew they'd be moved by where it is now, and the pose is from before)
			if (k.begun && (again || unseen <= kGone) && std::memcmp(k.raw, bones, bytes) == 0)
			{
				if (k.solved)
					corrected(k, c->strength, bones, count);
				return k.solved;
			}

			const bool fresh = !k.begun || unseen > kGone;
			if (fresh)
				k = kept();
			const double dt = fresh ? 0.0 : g.now - k.at;
			const float step = float(std::min(dt, kMostStep));
			const float moved[3] = { root[0] - k.root[0], root[1] - k.root[1], root[2] - k.root[2] };
			const float gone = std::sqrt(moved[0] * moved[0] + moved[1] * moved[1] + moved[2] * moved[2]);
			if (fresh || gone > kJump)
				k.velocity[0] = k.velocity[1] = k.velocity[2] = 0, k.paced = false; // (it may be in full run: known from its next place)
			else if (dt > 1e-5)
			{
				// (others' places come from the server in steps, eased by the game: evened out a little more. Along the ground:
				// what a stair or a slope adds isn't speed to lean into)
				const float share = you || !k.paced ? 1.0f : 1.0f - std::exp(-float(dt) / 0.1f);
				k.paced = true;
				k.velocity[0] += (moved[0] / float(dt) - k.velocity[0]) * share;
				k.velocity[2] += (moved[2] / float(dt) - k.velocity[2]) * share;
			}
			std::memcpy(k.root, root, 12);
			k.at = g.now;

			// what it's doing
			const uint32_t dead = name("cor");
			const bool swing_whole = swings(f.whole), swing = swing_whole || swings(f.upper);
			const bool known_move = moves(f.family) || stands(f.family);
			const bool whole = f.whole == 0 || moves(f.whole) || stands(f.whole) || swing_whole; // (no emote, no weapon skill)
			const bool upright = std::fabs(m[4]) + std::fabs(m[6]) < 0.02f * up && m[5] > 0;
			const float to_move = moves(f.family) ? 1.0f : 0.0f, to_swing = swing ? 1.0f : 0.0f, to_whole = swing_whole ? 1.0f : 0.0f;
			// (a rider sits on a mount that's drawn as the game has it: the body neither leans nor turns by itself)
			const float to_body = f.linked == 0 ? 1.0f : 0.0f;
			const float to_live = (f.family & 0xFFFFFF) == dead ? 0.0f : 1.0f;
			if (fresh)
				k.moving = to_move, k.swing = to_swing, k.swing_legs = to_whole, k.live = to_live, k.body = to_body;
			k.moving = ease(k.moving, to_move, step * kBlendMove);
			k.swing = ease(k.swing, to_swing, step * kBlendSwing);
			k.swing_legs = ease(k.swing_legs, to_whole, step * kBlendSwing);
			k.live = ease(k.live, to_live, step * kLetGo);
			k.body = ease(k.body, to_body, step * kLetGo);
			if (fights(f.family))
				k.fighting = true;
			else if ((f.family & 0xFFFFFF) == name("idl") || (f.family & 0xFFFFFF) == name("wlk"))
				k.fighting = false; // (a run is in a fight if what came before it was)

			mo::input in;
			in.sk = &sk->sk, in.b = &sk->b, in.pose = k.raw;
			std::memcpy(k.raw, bones, bytes);
			std::memcpy(in.root, root, 12);
			std::memcpy(in.velocity, k.velocity, 12);
			in.paced = k.paced;
			in.walks = known_move ? moves(f.family) : -1;
			in.yaw = std::atan2(-m[2], m[0]);
			in.moving = k.moving, in.swing = k.swing, in.swing_legs = k.swing_legs;
			in.fighting = k.fighting;
			in.feet = known_move && whole && f.linked == 0 && upright;
			const float ahead = std::hypot(f.look[0] - root[0], f.look[2] - root[2]);
			// (an emote's or a weapon skill's head is its own: only a movement's own motion, or a swing, has it turned)
			const bool its_own = whole || ((f.whole ^ f.family) & 0xFFFFFF) == 0;
			in.look = its_own && f.look_valid >= 0.0f && ahead >= 0.3f && ahead < 100.0f && std::isfinite(f.look[1]);
			if (in.look)
				std::memcpy(in.target, f.look, 12);
			in.ground = g.made != nullptr ? g.made : g.ground != nullptr && g.ground->zone() != 0 ? g.ground.get() : nullptr;
			in.weight = k.live;
			in.dt = double(step);
			in.body = k.body;
			const int did = solve(k.s, in, mo::options(), k.out);
			k.begun = true;
			k.solved = did == 1;
			g.left += k.solved ? 0 : 1;
			if (did < 0)
			{
				g.faults++;
				k.s = mo::state();
			}
			if (k.solved)
				corrected(k, c->strength, bones, count);
			return k.solved;
		}

		void forget()
		{
			g.known.clear();
			g.skeletons.clear();
			g.adjusted = g.last_adjusted = g.left = g.last_left = g.held = 0;
			g.camera = false;
			g.far_at = kFar;
			g.spent = 0;
			g.costs = 0;
		}
	}

	void set_on(bool on)
	{
		if (on == g.on)
			return;
		g.on = on;
		forget();
		if (on)
			g.ground = std::make_unique<mo::ground>();
		else
			g.ground.reset(); // (its thread ended, raised for that: tens of milliseconds at most measured, also while it reads)
	}

	bool on() { return g.on; }
	void set_player(uintptr_t actor) { g.player = actor; }

	void set_zone(uint32_t zone)
	{
		if (zone != g.zone)
		{
			g.known.clear();
			g.skeletons.clear();
			g.held = 0;
		}
		g.zone = zone;
		if (g.ground != nullptr)
			g.ground->want(zone); // (another than before: the old one's gone at once)
	}

	void begin(uint32_t seq, const float *view_proj)
	{
		if (!g.on)
			return;
		g.last_left = g.left;
		g.left = 0;
		if (g.last_adjusted = g.adjusted - std::min(g.adjusted, g.last_left); g.seq != 0)
			g.cost[g.costs++ % 300] = float(double(g.spent));
		g.spent = 0;
		g.adjusted = 0;
		g.seq = seq;
		g.ground->want(g.zone); // (and one that has been read taken in)
		g.last = g.now;
		g.now = seconds();
		g.camera = view_proj != nullptr && eye_of(view_proj, g.eye);
		for (one &o : g.known) // (first: a place forgotten with its character would never be free again)
			if (!in_view(o) || o.strength <= 0.0f)
				let_go(o);
		g.known.erase(std::remove_if(g.known.begin(), g.known.end(), [](const one &o) { return g.now - o.seen > kForget && !in_view(o); }), g.known.end());
		// you first, then the nearest: as many as are adjusted. With more than that about, the distance they fade out at
		// comes in to where the first one left out stands. One that nearer ones have pushed out keeps its place among the
		// adjusted till it has faded out, and theirs wait for it: nobody's feet jump when the crowd changes, and there are
		// never more of them to work out (but for you, who never wait)
		static one *order[kMostKnown];
		size_t about = 0;
		for (one &o : g.known)
		{
			o.chosen = false;
			if (in_view(o) && (o.actor == g.player || o.distance < kFar))
				order[about++] = &o;
		}
		std::sort(order, order + about, [](const one *a, const one *b) {
			const bool x = a->actor == g.player, y = b->actor == g.player;
			return x != y ? x : a->distance < b->distance;
		});
		for (size_t i = 0; i < about && i < kMost; ++i)
		{
			order[i]->chosen = true;
			if (g.held < kMost || order[i]->actor == g.player)
				hold(*order[i]);
		}
		const float to = about > kMost ? std::max(1.0f, order[kMost]->distance) : kFar;
		g.far_at += (to - g.far_at) * (1.0f - std::exp(-float(std::clamp(g.now - g.last, 0.0, 1.0)) * kSettle));
	}

	bool apply(uintptr_t actor, uintptr_t node, uintptr_t sk2, uintptr_t matrix, chars::bone *bones, uint32_t count, uint32_t seq)
	{
		if (g.instead != nullptr)
			return g.instead(bones, count);
		if (!g.on || !g.camera || seq != g.seq || count < 64 || count > mo::kMaxBones)
			return false;
		const int64_t from = ticks();
		bool did = false, put = false;
		try
		{
			did = run(actor, node, sk2, matrix, bones, count, seq, put);
		}
		catch (const std::bad_alloc &) // (no memory left: the bones as they were; nothing may be thrown into the game)
		{
			g.faults++;
		}
		g.spent += ticks() - from;
		return did || put;
	}

	void set_weapon(bool out) { g.weapon = out; }
	bool weapon() { return g.weapon; }

	bool hold_weapon(uintptr_t actor, uintptr_t node, uintptr_t sk2, uintptr_t matrix, chars::bone *bones, uint32_t count)
	{
		stance &s = g_stance;
		if (!g.weapon && s.amount <= 0.0f && !s.out && s.doing == stance::nothing && s.share <= 0.0f)
		{
			if (actor != 0 && actor == g.player)
				s.at = seconds(); // (seen: drawn later, it's drawn before your eyes)
			return false;
		}
		if (actor == 0 || actor != g.player || count < 64 || count > mo::kMaxBones)
			return false;
		wielded w;
		if (!read_wielded(actor, w))
			return false;
		// (read each frame, 8 KB of yours alone: another body may have come to the same place)
		static uint8_t data[1u << 14];
		uint32_t header = 0;
		if (!read(sk2 + 0x24, header))
			return false;
		const uint32_t size = ((header >> 7) & 0x7FFFF) * 16;
		static mo::skeleton sk;
		if (size <= 16 || size - 16 > sizeof(data) || !read(sk2 + 0x30, data, size - 16) || !mo::read_skeleton(data, size - 16, sk) || sk.bones != count)
			return false;
		// (wanted, or still out or on its way)
		const bool about = g.weapon || s.out || s.doing != stance::nothing || s.amount > 0.0f || s.share > 0.0f;
		const bool carried = about && w.linked == 0 && w.by_hand == 0 && (moves(w.family) || stands(w.family) || draws(w.family));

		// The fight's stance over the unarmed one, a quarter second to it and from it. In a fight (the game has the weapon out:
		// +0x83C), in an emote or anything else that isn't standing or going, the pose is the game's
		mo::body b;
		const uint32_t file = about && mo::find_body(sk, b) ? mo::armed_file(b, w.type, w.two != 0) : 0;
		s.want(file, count);
		motions m;
		float root[16];
		const bool known = read_motions(node, matrix, m, root);
		const bool set = s.file == file && s.set != nullptr, plain = carried && known && w.out == 0 && m.plain;
		const double now = seconds();
		const float step = float(std::clamp(now - s.at, 0.0, kMostFade));
		// (not seen for a while, zoning say: as it's wanted, nothing to watch)
		if (now - s.at > kGone)
			s.out = g.weapon, s.doing = stance::nothing, s.share = 0.0f, s.change = nullptr, s.waited = 0.0f;
		s.at = now;

		// Drawn and put away by the game's own motions ("in N", "outN": N at actor +0x87C), which take the weapon from the hip to
		// the hand and back themselves. Turned round halfway it goes back the way it came. Without one, or when she isn't
		// standing or going, the stance just fades in or out
		if (s.doing == stance::nothing && g.weapon != s.out)
		{
			const int n = w.change >= 0 && w.change < mo::kChanges ? w.change : 0;
			const mo::change *const c = set ? &(g.weapon ? s.set->draw : s.set->sheathe)[n] : nullptr;
			s.waited += step;
			if (c != nullptr && *c && plain)
				s.doing = g.weapon ? stance::drawing : stance::putting_away, s.change = c, s.done = 0.0f, s.waited = 0.0f, s.sounded = false;
			else if (set || file == 0 || !plain || s.waited > kWaitForSet)
				s.out = g.weapon, s.waited = 0.0f;
		}
		else if (s.doing != stance::nothing && (s.doing == stance::drawing) != g.weapon)
		{
			const int n = w.change >= 0 && w.change < mo::kChanges ? w.change : 0;
			const mo::change *const c = set ? &(g.weapon ? s.set->draw : s.set->sheathe)[n] : nullptr;
			if (c != nullptr && *c)
				s.doing = g.weapon ? stance::drawing : stance::putting_away, s.change = c, s.done = 1.0f - s.done, s.sounded = s.done > c->taken;
		}
		if (!set)
			s.change = nullptr, s.share = 0.0f;
		if (s.doing != stance::nothing)
		{
			if (s.change == nullptr || !plain)
				s.out = s.doing == stance::drawing, s.doing = stance::nothing;
			else
			{
				s.share = ease(s.share, 1.0f, step / kChangeIn);
				s.done += step / s.change->seconds;
				if (!s.sounded && s.done >= s.change->taken)
					s.sounded = true, sound_of(actor, s.change->sound, root + 12);
				if (s.done >= 1.0f)
					s.done = 1.0f, s.out = s.doing == stance::drawing, s.doing = stance::nothing;
			}
		}
		if (s.doing == stance::nothing)
			s.share = ease(s.share, 0.0f, step / kChangeOut);
		if (s.share <= 0.0f && s.doing == stance::nothing)
			s.change = nullptr;
		// (under the change, where it's whole, what comes after it is already there)
		const bool armed_next = s.doing == stance::nothing ? s.out : (s.doing == stance::drawing) == (s.share >= 1.0f);
		const float to = plain && set && armed_next ? 1.0f : 0.0f;
		s.amount = s.doing != stance::nothing && s.share >= 1.0f ? to : ease(s.amount, to, step * kStance);

		if (known)
		{
			// (one that has just ended goes on where it was while it fades)
			if (m.standing)
				s.how.stand_phase = m.stand_phase;
			if (m.moving)
				s.how.going_phase = m.going_phase, s.how.how = m.how;
			s.how.moving = m.weight;
		}
		bool did = false;
		const bool changing = s.change != nullptr && s.share > 0.0f;
		if ((s.amount > 0.0f || changing) && s.set != nullptr && known)
		{
			s.how.amount = s.amount * s.amount * (3.0f - 2.0f * s.amount);
			s.how.doing = changing ? s.change : nullptr;
			s.how.done = s.done;
			s.how.doing_share = changing ? s.share * s.share * (3.0f - 2.0f * s.share) : 0.0f;
			static mo::away away;
			mo::put_ranged_away(sk, b, bones);
			mo::put_away(sk, bones, root[13], w.main, w.off, away);
			mo::arm(sk, *s.set, s.how, root, bones);
			mo::hide(sk, away, bones);
			did = true;
		}
		if (!carried)
			return did;
		const struct
		{
			int8_t item;
			uint32_t grip;
		} hands[2] = { { w.main, mo::kMainGrip }, { w.off, mo::kOffGrip } };
		// (out, it's in the hand; while it's drawn or put away the motion has it, and only what that has in the hand is held there)
		const float held = s.out || s.doing == stance::drawing ? 1.0f : 0.0f;
		s.putting = s.doing == stance::nothing ? !s.out : s.doing == stance::putting_away;
		for (const auto &h : hands)
		{
			if (h.item < int8_t(mo::kItemFirst) || h.item > int8_t(mo::kItemLast))
				continue; // (nothing in it: -1)
			const int16_t item = sk.slot[uint8_t(h.item)], grip = sk.slot[h.grip];
			if (!(item > 0 && grip > 0 && uint32_t(item) < count && uint32_t(grip) < count))
				continue;
			float share = held;
			if (changing)
			{
				const float *const p = bones[item].m, *const q = bones[grip].m;
				const float apart = std::sqrt((p[9] - q[9]) * (p[9] - q[9]) + (p[10] - q[10]) * (p[10] - q[10]) + (p[11] - q[11]) * (p[11] - q[11]));
				// (one the motion doesn't carry itself changes places where the game has the hand take it)
				const float past = std::clamp((s.done - s.change->taken) * s.change->seconds / kTakes + 0.5f, 0.0f, 1.0f);
				const float by_time = s.putting ? 1.0f - past : past;
				share = std::max(std::clamp((kInHand * 2.0f - apart) / kInHand, 0.0f, 1.0f), by_time * by_time * (3.0f - 2.0f * by_time));
			}
			if (share <= 0.0f)
				continue;
			if (share >= 1.0f)
			{
				did = mo::carry(sk, bones, uint32_t(item), bones[grip]) || did;
				continue;
			}
			static chars::bone at_hip[mo::kMaxBones];
			std::memcpy(at_hip, bones, size_t(count) * sizeof(bone));
			if (mo::carry(sk, bones, uint32_t(item), bones[grip]))
			{
				for (uint32_t i = 0; i < count; ++i)
					for (int c = 0; c < 12; ++c)
						bones[i].m[c] = at_hip[i].m[c] + (bones[i].m[c] - at_hip[i].m[c]) * share;
				did = true;
			}
		}
		return did;
	}

	bool hand_move(uintptr_t actor, float rows[12])
	{
		if (!g.on)
			return false;
		for (const one &o : g.known)
		{
			if (o.actor != actor || o.seq != g.seq || !o.held || o.strength <= 0.0f || o.k == nullptr || !o.k->solved)
				continue;
			const frame_of *sk = nullptr;
			for (const auto &f : g.skeletons)
				if (f->id == o.skeleton)
					sk = f.get();
			const int16_t hand = sk != nullptr && sk->body ? sk->sk.slot[0x7F] : int16_t(0);
			if (hand <= 0 || uint32_t(hand) >= sk->sk.bones)
				return false;
			// (the game's hand undone, then the drawn one; doubles: a zone's places are hundreds of yalms from its middle)
			const float *const a = o.k->raw[hand].m, *const to = o.k->out[hand].m;
			double b[12], inverse[9];
			for (int c = 0; c < 12; ++c)
				b[c] = double(a[c]) + (double(to[c]) - double(a[c])) * double(std::min(o.strength, 1.0f));
			const double det = double(a[0]) * (double(a[4]) * a[8] - double(a[5]) * a[7]) - double(a[1]) * (double(a[3]) * a[8] - double(a[5]) * a[6]) + double(a[2]) * (double(a[3]) * a[7] - double(a[4]) * a[6]);
			if (!(std::fabs(det) > 1e-9)) // (shrunk to nothing)
				return false;
			for (int r = 0; r < 3; ++r)
				for (int c = 0; c < 3; ++c)
				{
					const int i = (c + 1) % 3, j = (c + 2) % 3, k = (r + 1) % 3, l = (r + 2) % 3;
					inverse[r * 3 + c] = (double(a[i * 3 + k]) * a[j * 3 + l] - double(a[i * 3 + l]) * a[j * 3 + k]) / det;
				}
			double m[12];
			for (int c = 0; c < 3; ++c)
			{
				for (int r = 0; r < 3; ++r)
					m[r * 3 + c] = inverse[r * 3] * b[c] + inverse[r * 3 + 1] * b[3 + c] + inverse[r * 3 + 2] * b[6 + c];
				m[9 + c] = b[9 + c] - (a[9] * m[c] + a[10] * m[3 + c] + a[11] * m[6 + c]);
			}
			for (int c = 0; c < 12; ++c)
			{
				if (!std::isfinite(m[c]))
					return false;
				rows[c] = float(m[c]);
			}
			return true;
		}
		return false;
	}

	std::string status()
	{
		if (!g.on)
			return "character motion: off (/hifi nativechars motion on)";
		if (g.costs < 2)
			return "character motion: on, just started: ask again in a moment";
		LARGE_INTEGER f;
		QueryPerformanceFrequency(&f);
		std::vector<float> cost(g.cost, g.cost + std::min(g.costs, 300u));
		std::sort(cost.begin(), cost.end());
		const double ms = 1000.0 / double(f.QuadPart);
		char t[320];
		std::snprintf(t, sizeof(t), "character motion: on, %u characters corrected, %u left as the game has them (%zu about), to %.0f yalms; %.3f ms a frame, %.3f at most in the last %zu; ground: %s; %llu couldn't be read, %llu failed",
			g.last_adjusted, g.last_left, g.known.size(), g.far_at, cost.empty() ? 0.0 : cost[cost.size() / 2] * ms, cost.empty() ? 0.0 : cost.back() * ms, cost.size(),
			g.ground != nullptr ? g.ground->status().c_str() : "none", static_cast<unsigned long long>(g.unread), static_cast<unsigned long long>(g.faults));
		return t;
	}

	void stop()
	{
		set_on(false);
		g.weapon = false;
		g_stance.drop(); // (its thread ended)
		g.player = 0;
		g.zone = 0;
	}

	namespace test
	{
		counts get() { return { g.adjusted - std::min(g.adjusted, g.left), uint32_t(g.known.size()), g.unread, g.faults }; }
		void set_clock(double (*s)()) { g.clock = s; }
		void set_ground(const motion::surface *s) { g.made = s; }
		void set_apply(apply_fn f) { g.instead = f; }
		void settle_stance()
		{
			if (g_stance.coming.valid())
				g_stance.coming.wait();
		}
		float stance() { return g_stance.amount; }
		float change_share() { return g_stance.share; }
		float change_done() { return g_stance.done; }
		void set_sound(sound_fn f) { g_sounds.instead = f; }
		void play_sound(uintptr_t actor, const char *what, const float *root) { sound_of(actor, what, root); }
	}
}
