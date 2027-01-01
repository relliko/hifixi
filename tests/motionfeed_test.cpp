/*
 * Offline test of the character motion's game side (src/game/motionfeed): stand-in actors laid out in memory as
 * research/ffxi-re/notes-motion.md has them, posed by the recordings of the demo (build\motion\in_*.bin), on made-up
 * ground and on two real zones' own.
 *
 *   build\motionfeed_test.exe
 */

#include "motion_scenes.hpp"
#include "../src/game/game.hpp"
#include "../src/game/motionfeed.hpp"
#include "../src/motion/ground.hpp"
#include "game_dump.hpp"
#include "game_stubs.hpp"
#include <chrono>
#include <new>
#include <cstdlib>
#include <cstdio>
#include <limits>
#include <thread>
#include "full_speed.hpp"

// (memory running out, when a test says so)
static bool g_no_memory = false;
void *operator new(size_t n)
{
	if (void *p = g_no_memory ? nullptr : std::malloc(n ? n : 1))
		return p;
	throw std::bad_alloc();
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, size_t) noexcept { std::free(p); }

using namespace scenes;
namespace mf = hifi::game::motionfeed;

namespace
{
	int failures = 0, passes = 0;
	void check(bool ok, const std::string &what)
	{
		std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
		(ok ? passes : failures)++;
	}
	std::string num(double v, int d = 2)
	{
		char t[40];
		std::snprintf(t, sizeof(t), "%.*f", d, v);
		return t;
	}

	double now = 100.0;
	double clock_now() { return now; }
	uint32_t seq = 0;

	template <typename T>
	void put(void *at, size_t off, T v) { std::memcpy(static_cast<uint8_t *>(at) + off, &v, sizeof(T)); }
	uint32_t addr(const void *p) { return uint32_t(reinterpret_cast<uintptr_t>(p)); }

	// An address nothing can be read at (a made-up one is sometimes the heap's)
	uint32_t nowhere()
	{
		static void *const p = VirtualAlloc(nullptr, 0x1000, MEM_RESERVE, PAGE_NOACCESS);
		return addr(p);
	}

	struct named // a motion: its queue element, handle and resource
	{
		uint8_t element[0x40] = {}, resource[0x40] = {};
		uint32_t handle = 0;
		void name(const char *four)
		{
			std::memcpy(resource + 0x20, four, 4);
			handle = addr(resource);
			put(element, 0x34, addr(&handle));
		}
	};

	struct body_data
	{
		std::vector<uint8_t> resource; // (the header copy at +0x20, the chunk's data at +0x30)
		uint32_t handle = 0;
		uint32_t bones = 0;
		mo::skeleton sk;
		mo::body b;
		void load(const std::vector<uint8_t> &d)
		{
			resource.assign(0x30 + d.size() + 16, 0);
			std::memcpy(&resource[0x30], d.data(), d.size());
			put(resource.data(), 0x24, uint32_t(0x29 | uint32_t((d.size() + 16) / 16) << 7));
			handle = addr(resource.data());
			put(resource.data(), 0x14, addr(&handle));
			bones = d[2] | d[3] << 8;
			mo::read_skeleton(d.data(), d.size(), sk);
			mo::find_body(sk, b);
		}
		uintptr_t at() const { return uintptr_t(resource.data()); }
	};
	body_data mithra, orc;

	struct actor
	{
		std::vector<uint8_t> a = std::vector<uint8_t>(0x900), node = std::vector<uint8_t>(0x100);
		named old0, whole, upper;
		float matrix[16] = {};
		std::vector<mo::bone> pose, out;
		const body_data *body = &mithra;
		actor()
		{
			family("idl?");
			motions("idl0", "idl1");
			put(a.data(), 0x854, -1.0f);
			put(node.data(), 0xC, addr(&mithra.handle));
		}
		void family(const char *four) { std::memcpy(&a[0x7D8], four, 4); }
		void motions(const char *zero, const char *one)
		{
			// layer 0: an older one, then the newest; layer 1: one
			old0.name("wlk0"), whole.name(zero), upper.name(one);
			put(old0.element, 4, addr(whole.element));
			put(node.data(), 0x24 + 4, addr(old0.element));
			put(node.data(), 0x24 + 0x14 + 4, addr(upper.element));
		}
		// Step i of a recording, moved by d
		void at(const recording &r, uint32_t i, const float *d = nullptr)
		{
			const float *v = r.step(i), c = std::cos(v[4]), s = std::sin(v[4]);
			const float m[16] = { c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, v[1], v[2], v[3], 1 };
			std::memcpy(matrix, m, 64);
			pose.assign(r.pose(i), r.pose(i) + r.bones);
			for (int k = 0; d != nullptr && k < 3; ++k)
			{
				matrix[12 + k] += d[k];
				for (mo::bone &b : pose)
					b.m[9 + k] += d[k];
			}
			// (the recordings have a crossbow whole at the feet: shrunk, as the game's own motions have it out of a fight)
			if (body->b.ranged != 0)
				mo::put_ranged_away(body->sk, body->b, pose.data());
		}
		bool draw(uint32_t count = 0)
		{
			out = pose;
			return mf::apply(uintptr_t(a.data()), uintptr_t(node.data()), body->at(), uintptr_t(matrix), out.data(), count ? count : uint32_t(out.size()), seq);
		}
		bool same() const { return std::memcmp(out.data(), pose.data(), pose.size() * sizeof(mo::bone)) == 0; }
		double foot() const // (how far the ankles are from the game's, the further one)
		{
			double most = 0;
			for (const mo::leg &l : mithra.b.legs)
				most = std::max<double>(most, apart(out[l.ankle], pose[l.ankle]));
			return most;
		}
		double head() const { return angle(out[mithra.b.head], pose[mithra.b.head]); }
		double tail() const
		{
			double most = 0;
			for (uint32_t k = 0; k < mithra.b.chain_count; ++k)
				if (mithra.b.chains[k].kind == mo::part::tail)
					most = std::max<double>(most, angle(out[mithra.b.chains[k].bone[2]], pose[mithra.b.chains[k].bone[2]]));
			return most;
		}
	};

	// A camera at a place: VIEW x PROJECTION (row vectors), looking along +x
	void camera_at(const float eye[3], float out[16])
	{
		const float n = 0.1f, f = 1000.0f, w = 1.5f;
		// view: x' = -z, y' = -y, z' = x (of the point less the eye)
		const float view[16] = { 0, 0, 1, 0, 0, -1, 0, 0, -1, 0, 0, 0, eye[2], eye[1], -eye[0], 1 };
		const float proj[16] = { w, 0, 0, 0, 0, w, 0, 0, 0, 0, f / (f - n), 1, 0, 0, -n * f / (f - n), 0 };
		for (int i = 0; i < 4; ++i)
			for (int j = 0; j < 4; ++j)
			{
				out[i * 4 + j] = 0;
				for (int k = 0; k < 4; ++k)
					out[i * 4 + j] += view[i * 4 + k] * proj[k * 4 + j];
			}
	}
	float eye[3] = { 0, -2, 0 };
	void frame(double dt = 1.0 / 60)
	{
		now += dt;
		float vp[16];
		camera_at(eye, vp);
		mf::begin(++seq, vp);
	}
	// Everything forgotten, on again, on this ground
	void afresh(const mo::surface *g)
	{
		mf::set_on(false);
		mf::set_on(true);
		mf::set_player(0);
		mf::set_zone(0);
		mf::test::set_ground(g);
	}
	// Two standing seconds of the "look" recording on ground g
	recording standing, walking;
	double stand(actor &a, double seconds, uint32_t from = 0, const float *d = nullptr)
	{
		const int n = int(std::lround(seconds * 60));
		for (int i = 0; i < n; ++i)
		{
			frame();
			a.at(standing, from + uint32_t(i) * 2, d);
			a.draw();
		}
		return a.foot();
	}

	struct slope : mo::surface // through the feet's own place at 0, 0
	{
		bool at(const float p[3], float &y, float n[3]) const override
		{
			const float up = 0.4f, l = std::sqrt(up * up + 1);
			y = -up * p[2];
			n[0] = 0, n[1] = -1 / l, n[2] = -up / l;
			return std::fabs(y - p[1]) < 1.5f;
		}
	};

	void test_basics()
	{
		const slope hill;
		actor a;
		mf::test::set_ground(&hill);
		frame();
		a.at(standing, 0);
		check(!mf::on() && !a.draw() && a.same(), "off to begin with: the bones as they were");
		afresh(&hill);
		frame();
		a.at(standing, 0);
		const std::vector<mo::bone> game = a.pose;
		const bool did = a.draw();
		check(did && !a.same() && std::memcmp(game.data(), a.pose.data(), game.size() * sizeof(mo::bone)) == 0, "on, a Mithra standing on a slope: corrected; the game's own bones untouched");
		const double foot = stand(a, 2);
		const mo::leg *l = mithra.b.legs;
		float y[2], n[3];
		double off = 0;
		for (int k = 0; k < 2; ++k)
			if (hill.at(&a.out[l[k].toe].m[9], y[k], n))
				off = std::max<double>(off, std::fabs(y[k] - a.out[l[k].toe].m[10] - mithra.b.toe_height));
		check(foot > 0.02 && off < 0.04, "  its feet on the slope (moved " + num(foot * 100, 1) + " cm, " + num(off * 100, 1) + " cm from it)");

		// drawn twice in a frame: the same bones, its time not run twice
		a.draw();
		const std::vector<mo::bone> first = a.out, game_was = a.pose;
		a.draw();
		check(std::memcmp(first.data(), a.out.data(), first.size() * sizeof(mo::bone)) == 0 && mf::test::get().adjusted == 1, "drawn twice in one frame: the same bones, counted once");
		// a frame the game didn't pose it anew: the same bones
		frame();
		a.draw();
		check(std::memcmp(first.data(), a.out.data(), first.size() * sizeof(mo::bone)) == 0, "a frame the game didn't pose it in: the same bones again");
		// (and the time of those isn't lost or run at once: no jump when it's posed again)
		for (int k = 0; k < 40; ++k)
			frame(), a.draw();
		frame();
		a.at(standing, 242);
		a.draw();
		double jump = 0;
		size_t which = 0;
		for (size_t k = 0; k < first.size(); ++k)
			if (k != 65)
				if (const double j = apart(first[k], a.out[k]) - apart(game_was[k], a.pose[k]); j > jump)
					jump = j, which = k;
		check(jump < 0.1, "  posed again after two thirds of a second: moved " + num(jump * 100, 1) + " cm more than the game's at most (bone " + std::to_string(which) + ")");

		// not a player's body, an item, a skeleton that isn't one
		actor o;
		o.body = &orc;
		o.pose.assign(orc.bones, a.pose[0]);
		std::memcpy(o.matrix, a.matrix, 64);
		put(o.node.data(), 0xC, addr(&orc.handle));
		frame();
		check(!o.draw() && o.same(), "an orc (" + std::to_string(orc.bones) + " bones): left alone");
		a.at(standing, 0);
		check(!a.draw(9) && a.same(), "nine of its bones: left alone");
		// memory that can't be read
		const uint64_t before = mf::test::get().unread;
		std::vector<mo::bone> bones = a.pose;
		const bool r1 = mf::apply(0xAC70A000, uintptr_t(a.node.data()), mithra.at(), uintptr_t(a.matrix), bones.data(), uint32_t(bones.size()), seq);
		const bool r2 = mf::apply(uintptr_t(a.a.data()), nowhere(), nowhere(), nowhere(), bones.data(), uint32_t(bones.size()), seq);
		check(!r1 && !r2 && std::memcmp(bones.data(), a.pose.data(), bones.size() * sizeof(mo::bone)) == 0 && mf::test::get().unread > before, "an actor, a skeleton that can't be read: left alone, counted");
		// bones shrunk to nothing, as a real character's under a hat; and one the solver won't have isn't counted
		{
			actor hat;
			afresh(&hill);
			frame();
			hat.at(standing, 0);
			for (uint32_t k = 89; k < 94; ++k)
				std::memset(hat.pose[k].m, 0, 9 * sizeof(float));
			const bool did_it = hat.draw() && !hat.same() && mf::test::get().adjusted == 1;
			frame();
			hat.at(standing, 2);
			std::memset(hat.pose[1].m, 0, 9 * sizeof(float));
			check(did_it && !hat.draw() && hat.same() && mf::test::get().adjusted == 0, "hair shrunk to nothing under a hat: corrected; a body shrunk to nothing: left, and not counted as corrected");
		}
		// numbers that aren't
		actor bad;
		afresh(&hill);
		frame();
		bad.at(standing, 0);
		bad.matrix[13] = std::numeric_limits<float>::quiet_NaN();
		const bool nan1 = bad.draw() || !bad.same();
		bad.at(standing, 0);
		bad.pose[20].m[4] = std::numeric_limits<float>::infinity();
		const bool nan2 = bad.draw() || !bad.same();
		frame();
		bad.at(standing, 0);
		check(!nan1 && !nan2 && bad.draw(), "a matrix or a bone that isn't a number: left alone, and right again after");
		// no camera: nobody
		now += 1.0 / 60;
		mf::begin(++seq, nullptr);
		bad.at(standing, 4);
		check(!bad.draw() && bad.same(), "no camera known: nobody");
		check(mf::status().find("on") != std::string::npos, "status: " + mf::status());
	}

	void test_doing()
	{
		const slope hill;
		for (const char *what : { "si1 ", "ci1 ", "fh1 ", "rx1 ", "jmp ", "    ", "1dl?", "cor " })
		{
			actor a;
			afresh(&hill);
			const double before = stand(a, 1);
			a.family(what);
			put(a.a.data(), 0x848, a.matrix[12] + 1.0f), put(a.a.data(), 0x84C, a.matrix[13] - 1.2f), put(a.a.data(), 0x850, a.matrix[14] + 3.0f), put(a.a.data(), 0x854, 1.0f);
			frame();
			a.at(standing, 120);
			a.draw();
			const double soon = a.foot();
			const double after = stand(a, 1, 122);
			const bool dead = what[0] == 'c' && what[1] == 'o';
			check(before > 0.02 && soon > before * 0.5 && after < 0.02 && (dead ? a.same() : a.head() > 10), std::string("'") + what + "': the feet let go over some frames (" + num(before * 100, 1) + ", " + num(soon * 100, 1) + ", then " + num(after * 100, 1) + " cm)" + (dead ? ", all of it the game's" : ", the head still turns (" + num(a.head(), 0) + " degrees)"));
		}
		{
			actor a, mount;
			afresh(&hill);
			const double before = stand(a, 1);
			put(a.a.data(), 0x768, addr(mount.a.data()));
			check(before > 0.02 && stand(a, 1, 120) < 0.02, "riding (a linked actor): the feet the game's");
		}
		{
			actor a;
			afresh(&hill);
			const double before = stand(a, 1);
			a.motions("dan0", "idl1");
			put(a.a.data(), 0x848, a.matrix[12] + 1.0f), put(a.a.data(), 0x84C, a.matrix[13] - 1.2f), put(a.a.data(), 0x850, a.matrix[14] + 3.0f), put(a.a.data(), 0x854, 1.0f);
			const double emote = stand(a, 1, 120);
			check(a.head() < 5, "a dance with someone to look at: the head the dance's (" + num(a.head(), 0) + " degrees)");
			a.motions("idl0", "idl1");
			check(before > 0.02 && emote < 0.02 && stand(a, 1, 240) > 0.02, "a dance over the standing: the feet the game's, and planted again after");
			// a swing isn't one of those: its feet stay planted
			a.family("btl?");
			a.motions("at00", "at01");
			check(stand(a, 0.5, 360) > 0.02, "a swing: the feet stay planted");
		}
		{
			// a queue that goes round in a circle, or into nowhere
			actor a;
			afresh(&hill);
			put(a.whole.element, 4, addr(a.old0.element));
			frame();
			a.at(standing, 0);
			a.draw();
			put(a.whole.element, 4, nowhere());
			frame();
			a.at(standing, 2);
			const bool left = !a.draw() && a.same();
			check(left, "a motion queue in a circle: no hang; one into nowhere: left alone");
		}
		{
			// a look target straight ahead of nothing: no target, no turn
			actor a;
			afresh(&hill);
			stand(a, 2);
			const double none = a.head();
			put(a.a.data(), 0x848, a.matrix[12]), put(a.a.data(), 0x84C, a.matrix[13] - 1.2f), put(a.a.data(), 0x850, a.matrix[14] - 3.0f);
			stand(a, 1, 240);
			const double invalid = a.head();
			put(a.a.data(), 0x854, 1.0f);
			stand(a, 1, 360);
			check(none < 15 && invalid < 15 && a.head() > 25, "the look target: not followed while it isn't valid (" + num(invalid, 0) + " degrees), then followed (" + num(a.head(), 0) + ")");
		}
	}

	// A walk and its stop through the feed, against the solver given the recording's own numbers
	void test_walk()
	{
		const scenes::ground flat("run");
		actor a;
		afresh(&flat);
		mf::set_player(uintptr_t(a.a.data()));
		auto s = std::make_unique<mo::state>();
		std::memset(s.get(), 0, sizeof(*s));
		std::vector<mo::bone> direct(walking.bones);
		double apart_most = 0, slid = 0, game = 0;
		std::vector<mo::bone> last;
		for (uint32_t i = 0; i < walking.steps; i += 2)
		{
			frame();
			const float *v = walking.step(i);
			const bool going = std::hypot(v[5], v[7]) > 0.05;
			a.family(going ? "run?" : "idl?");
			a.motions(going ? "run0" : "idl0", going ? "run1" : "idl1");
			a.at(walking, i);
			a.draw();
			mo::input in;
			walking.fill(i, in);
			in.sk = &mithra.sk, in.b = &mithra.b, in.ground = &flat, in.stride = -1, in.walks = going ? 1 : 0, in.dt = i == 0 ? 0 : 1.0 / 60;
			mo::adjust(*s, in, mo::options(), direct.data());
			if (i > 240)
				for (const uint32_t k : { 1u, uint32_t(mithra.b.chest), uint32_t(mithra.b.legs[0].ankle), uint32_t(mithra.b.legs[1].ankle) })
					apart_most = std::max<double>(apart_most, apart(direct[k], a.out[k]));
			if (!last.empty())
				for (int k = 0; k < 2; ++k)
					if (s->foot[k].planted && s->foot[k].step <= 0)
					{
						const uint32_t t = mithra.b.legs[k].toe;
						slid += std::hypot(a.out[t].m[9] - last[t].m[9], a.out[t].m[11] - last[t].m[11]);
						game += std::hypot(walking.pose(i)[t].m[9] - walking.pose(i - 2)[t].m[9], walking.pose(i)[t].m[11] - walking.pose(i - 2)[t].m[11]);
					}
			last = a.out;
		}
		check(slid < game * 0.667, "runs, turns and stops: planted feet slide " + num(slid) + " yalms in all, the game's " + num(game));
		check(apart_most < 0.25, "  as the solver has it from the recording's own numbers, within " + num(apart_most * 100, 1) + " cm");
	}

	void test_who()
	{
		const slope hill;
		afresh(&hill);
		std::vector<std::unique_ptr<actor>> all;
		for (int k = 0; k < 30; ++k)
			all.push_back(std::make_unique<actor>());
		// 30 in a row along x at 3 to 32 yalms, you the furthest
		const auto draw_all = [&](int i, int from, int to) {
			for (int k = from; k < to; ++k)
			{
				const float d[3] = { float(3 + k) - standing.step(0)[1], 0, 0 };
				all[size_t(k)]->at(standing, uint32_t(i) * 2, d);
				all[size_t(k)]->draw();
			}
		};
		mf::set_player(uintptr_t(all[29]->a.data()));
		for (int i = 0; i < 90; ++i)
			frame(), draw_all(i, 0, 30);
		int did = 0, close = 0;
		for (int k = 0; k < 30; ++k)
			did += !all[size_t(k)]->same(), close += k < 23 && !all[size_t(k)]->same();
		check(did <= 24 && close >= 22 && !all[29]->same() && mf::test::get().adjusted <= 24, "30 characters: " + std::to_string(did) + " adjusted, " + std::to_string(close) + " of the 23 nearest, and you however far");
		check(all[29]->foot() > 0.02, "  you at full strength (" + num(all[29]->foot() * 100, 1) + " cm)");
		// the last one in: nobody jumps
		double jump = 0;
		std::vector<std::vector<mo::bone>> was;
		for (auto &a : all)
			was.push_back(a->out);
		for (int i = 90; i < 110; ++i)
		{
			frame(), draw_all(i, 1, 30); // (the nearest gone: everyone moves up a place)
			for (size_t k = 1; k < 30; ++k)
			{
				for (const mo::leg &l : mithra.b.legs)
					jump = std::max<double>(jump, apart(was[k][l.ankle], all[k]->out[l.ankle]));
				was[k] = all[k]->out;
			}
		}
		check(jump < 0.02, "  one of them gone: no foot moves more than " + num(jump * 100, 1) + " cm in a frame");

		// at 30 yalms: half
		actor near_one, far_one, beyond;
		afresh(&hill);
		const auto put_at = [&](actor &a, int i, float x) {
			const float d[3] = { x - standing.step(0)[1], 0, 0 };
			a.at(standing, uint32_t(i) * 2, d);
			a.draw();
		};
		for (int i = 0; i < 90; ++i)
			frame(), put_at(near_one, i, 10), put_at(far_one, i, 29.93f), put_at(beyond, i, 36);
		const double share = far_one.foot() / near_one.foot();
		check(std::fabs(share - 0.5) < 0.05 && beyond.same(), "at 30 yalms " + num(share) + " of it, at 36 none");
	}

	void test_states()
	{
		const slope hill;
		actor a;
		afresh(&hill);
		stand(a, 1);
		// the same address, another skeleton of the same body: afresh
		body_data other = mithra;
		other.handle = addr(other.resource.data());
		put(other.resource.data(), 0x14, addr(&other.handle));
		const uint32_t known = mf::test::get().known;
		put(a.node.data(), 0xC, addr(&other.handle));
		a.body = &other;
		// a fresh solver's first frame, to compare with
		frame();
		a.at(standing, 120);
		a.draw();
		const std::vector<mo::bone> got = a.out;
		actor b;
		b.at(standing, 120);
		b.draw();
		double off = 0;
		for (size_t k = 0; k < got.size(); ++k)
			if (k != 65)
				off = std::max<double>(off, apart(got[k], b.out[k]));
		check(off < 1e-4 && known == 1, "an address used again with another skeleton: begun afresh (" + num(off * 1000, 2) + " mm from a new one)");
		// the Elvaan: both skeletons the same size and number of bones. One loaded where the other was, the same handle
		{
			body_data man, woman, place;
			man.load(sk2(kBodies[2].rel)), woman.load(sk2(kBodies[3].rel));
			place = man;
			place.handle = addr(place.resource.data());
			put(place.resource.data(), 0x14, addr(&place.handle));
			recording look;
			const bool have = look.load(kRecordings + "in_elvaan_f_look.bin") && man.resource.size() == woman.resource.size() && man.bones == woman.bones;
			afresh(&hill);
			actor e, w;
			e.body = &place, w.body = &woman;
			put(e.node.data(), 0xC, addr(&place.handle)), put(w.node.data(), 0xC, addr(&woman.handle));
			frame();
			e.at(look, 0), e.draw();
			std::memcpy(&place.resource[0x30], &woman.resource[0x30], woman.resource.size() - 0x30);
			frame();
			e.at(look, 2), e.draw();
			w.at(look, 2), w.draw();
			check(have && !w.same() && e.out.size() == w.out.size() && std::memcmp(e.out.data(), w.out.data(), e.out.size() * sizeof(mo::bone)) == 0, "an Elvaan woman's skeleton loaded where a man's was: hers, begun afresh");
		}
		{
			actor z;
			afresh(&hill);
			mf::set_zone(245);
			stand(z, 0.2);
			const uint32_t before = mf::test::get().known;
			mf::set_zone(245);
			const uint32_t still = mf::test::get().known;
			mf::set_zone(0);
			check(before == 1 && still == 1 && mf::test::get().known == 0, "another zone: everyone forgotten");
		}
		{
			actor z;
			afresh(&hill);
			frame();
			z.at(standing, 0);
			z.out = z.pose;
			g_no_memory = true;
			bool threw = false, did = true;
			try
			{
				did = mf::apply(uintptr_t(z.a.data()), uintptr_t(z.node.data()), z.body->at(), uintptr_t(z.matrix), z.out.data(), uint32_t(z.out.size()), seq);
				mf::begin(++seq, nullptr);
			}
			catch (...)
			{
				threw = true;
			}
			g_no_memory = false;
			frame();
			z.at(standing, 2);
			check(!threw && !did && z.draw(), "no memory left: left alone, nothing thrown into the game, and right again after");
			afresh(&hill);
			stand(a, 0.2);
		}
		// unseen for two seconds: forgotten
		for (int k = 0; k < 130; ++k)
			frame();
		check(mf::test::get().known == 0, "unseen for two seconds: forgotten");
		// a teleport: nothing carried over
		actor c;
		afresh(&hill);
		stand(c, 1);
		const float d[3] = { 40, 0, 0 };
		eye[0] = 40;
		frame();
		c.at(standing, 120, d);
		c.draw();
		eye[0] = 0;
		double most = 0;
		for (size_t k = 0; k < c.out.size(); ++k)
			if (k != 65)
				most = std::max<double>(most, apart(c.out[k], c.pose[k]));
		check(most < 0.5, "a teleport: at its new place at once (" + num(most * 100, 0) + " cm from the game's pose at most)");
		mf::set_on(false);
		check(mf::test::get().known == 0 && !c.draw() && c.same(), "off: everyone forgotten, the bones the game's");
	}

	// The real zones: the old one's ground gone at once, no foot moved until the new one's is there
	void test_zones()
	{
		afresh(nullptr);
		float at[3] = { -334.32f, 6.52f, 786.37f }, slant[3] = {}; // (Lower Jeuno's ramp, and its height there)
		{
			mo::ground look;
			for (int k = 0; k < 3000 && look.zone() != 245; ++k)
				look.want(245), std::this_thread::sleep_for(std::chrono::milliseconds(1));
			const bool there = look.at(at, at[1], slant);
			check(there && slant[1] > -0.95f, "Lower Jeuno's ramp found, " + num(std::acos(-slant[1]) * 57.3, 0) + " degrees");
		}
		eye[0] = at[0] - 4, eye[1] = at[1] - 2, eye[2] = at[2];
		actor a;
		const auto step = [&](int i) {
			frame();
			const float d[3] = { at[0] - standing.step(0)[1], at[1] - standing.step(0)[2], at[2] - standing.step(0)[3] };
			a.at(standing, uint32_t(i % 700) * 2, d);
			a.draw();
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		};
		mf::set_zone(0);
		for (int i = 0; i < 30; ++i)
			step(i);
		const double none = a.foot();
		mf::set_zone(245);
		int i = 30;
		for (; i < 3000 && mf::status().find("zone 245: ") == std::string::npos; ++i)
			step(i);
		for (int k = 0; k < 60 || (mf::status().find("triangles") == std::string::npos && k < 3000); ++k)
			step(++i);
		for (int k = 0; k < 60; ++k)
			step(++i);
		const double there = a.foot();
		mf::set_zone(230);
		double during = 0;
		for (int k = 0; k < 40; ++k)
			step(++i), during = a.foot();
		check(none < 0.02 && there > 0.03 && during < 0.02, "no zone " + num(none * 100, 1) + " cm, in Lower Jeuno " + num(there * 100, 1) + ", in the next zone at once let go (" + num(during * 100, 1) + "); " + mf::status());
		mf::stop();
		check(!mf::on() || !a.draw(), "stop(): nothing more");
		eye[0] = 0, eye[1] = -2, eye[2] = 0;
	}

	void test_time()
	{
		const slope hill;
		afresh(&hill);
		std::vector<std::unique_ptr<actor>> all;
		for (int k = 0; k < 40; ++k)
			all.push_back(std::make_unique<actor>());
		std::vector<double> took;
		const double middle = full_speed::best_of(0.5, [&] {
		took.clear();
		for (int i = 0; i < 600; ++i)
		{
			for (int k = 0; k < 40; ++k)
			{
				const float d[3] = { float(3 + k % 20) - standing.step(0)[1], 0, 0 };
				all[size_t(k)]->at(standing, uint32_t(i) * 2, d);
				all[size_t(k)]->out = all[size_t(k)]->pose;
			}
			const auto from = std::chrono::steady_clock::now();
			frame();
			for (auto &a : all)
				mf::apply(uintptr_t(a->a.data()), uintptr_t(a->node.data()), mithra.at(), uintptr_t(a->matrix), a->out.data(), uint32_t(a->out.size()), seq);
			took.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count());
		}
		std::sort(took.begin(), took.end());
		return took[300];
		});
		check(middle < 0.5, "40 characters, 24 of them adjusted: " + num(middle, 3) + " ms a frame (1 in 100 over " + num(took[594], 3) + ")");
		check(mf::test::get().faults == 1, "no fault in all of this but the one without memory");
	}
	// ---- what the review of 2026-12-31 found
	struct level_at : mo::surface
	{
		float y0 = 0;
		explicit level_at(float y) : y0(y) {}
		bool at(const float *, float &y, float n[3]) const override { y = y0, n[0] = n[2] = 0, n[1] = -1; return true; }
	};
	bool runs(const recording &r, uint32_t i) { return std::hypot(r.step(i)[5], r.step(i)[7]) > 0.05f; }
	void moves_as(actor &a, bool run) { a.family(run ? "run?" : "idl?"), a.motions(run ? "run0" : "idl0", run ? "run1" : "idl1"); }
	void turn_about_root(actor &a, float yaw)
	{
		const float c = std::cos(yaw), s = std::sin(yaw), o[3] = { a.matrix[12], a.matrix[13], a.matrix[14] };
		const auto turn = [&](float *v) { const float x = v[0], z = v[2]; v[0] = x * c + z * s, v[2] = -x * s + z * c; };
		for (int k = 0; k < 3; ++k)
			turn(a.matrix + k * 4);
		for (mo::bone &b : a.pose)
		{
			for (int k = 0; k < 3; ++k)
				turn(b.m + k * 3), b.m[9 + k] -= o[k];
			turn(b.m + 9);
			for (int k = 0; k < 3; ++k)
				b.m[9 + k] += o[k];
		}
	}

	// A rider sits on a mount drawn as the game has it: turning and setting off, its body stays with the mount's
	void test_rider()
	{
		const slope hill;
		actor a, mount;
		afresh(&hill);
		put(a.a.data(), 0x768, addr(mount.a.data()));
		mf::set_player(uintptr_t(a.a.data()));
		double turn = 0, shift = 0, lean = 0, tail = 0;
		float yaw = 0, along = 0;
		for (int i = 0; i < 180; ++i)
		{
			frame();
			yaw += i > 30 && i < 100 ? 180 / 57.29578f / 60 : 0.0f;
			along += i >= 120 ? 9.0f / 60 : 0.0f;
			const float d[3] = { along, 0, 0 };
			a.at(standing, uint32_t(i) * 2, d);
			turn_about_root(a, yaw);
			a.draw();
			turn = std::max<double>(turn, angle(a.out[mo::kHips], a.pose[mo::kHips]));
			lean = std::max<double>(lean, angle(a.out[mo::kTorso], a.pose[mo::kTorso]));
			shift = std::max<double>(shift, apart(a.out[mo::kHips], a.pose[mo::kHips]));
			tail = std::max(tail, a.tail());
		}
		check(turn < 0.5 && lean < 0.5 && shift < 0.005, "a rider turning and setting off: the hips " + num(turn, 1) + " degrees and " + num(shift * 100, 1) + " cm from the game's, the torso " + num(lean, 1) + " degrees");
		check(tail > 2, "  and the tail still swings (" + num(tail, 1) + " degrees)");
	}

	// Getting on and off in the middle of a turn: the body's own turn and lean go and come over some frames
	void test_mounting()
	{
		const slope hill;
		for (const bool on : { true, false })
		{
			actor a, mount;
			afresh(&hill);
			mf::set_player(uintptr_t(a.a.data()));
			double jump = 0, own[2] = {};
			mo::bone was = {};
			for (int i = 0; i < 120; ++i)
			{
				frame();
				put(a.a.data(), 0x768, (i >= 60) == on ? addr(mount.a.data()) : 0u);
				a.at(standing, uint32_t(i) * 2);
				turn_about_root(a, i > 20 ? float(i - 20) * 180 / 57.29578f / 60 : 0.0f);
				a.draw();
				const mo::bone off = local(a.out[mo::kTorso], a.pose[mo::kTorso]);
				if (i > 50)
					jump = std::max<double>(jump, angle(off, was));
				was = off;
				if (i == 59 || i == 119)
					own[i == 119] = angle(a.out[mo::kTorso], a.pose[mo::kTorso]);
			}
			check(jump < 3 && own[on ? 0 : 1] > 10 && own[on ? 1 : 0] < 0.5, std::string("getting ") + (on ? "on" : "off") + " in a turn: the torso's correction changes by " + num(jump, 1) + " degrees in a frame at most (" + num(own[0], 1) + " before, " + num(own[1], 1) + " after)");
		}
	}

	// A crowd, the furthest drawn first, and one long frame: the nearest keep their correction, nobody else gets it
	void test_crowd_long_frame()
	{
		const slope hill;
		afresh(&hill);
		std::vector<std::unique_ptr<actor>> all;
		for (int k = 0; k < 48; ++k)
			all.push_back(std::make_unique<actor>());
		int lost = 0, got = 0;
		for (int i = 0; i < 150; ++i)
		{
			frame(i == 120 ? 0.26 : 1.0 / 60);
			for (int k = 47; k >= 0; --k)
			{
				const float d[3] = { 5.0f + float(k) * 0.35f - standing.step(0)[1], 0, 0 };
				all[size_t(k)]->at(standing, uint32_t(i) * 2, d);
				const bool did = all[size_t(k)]->draw();
				if (i >= 120)
					lost += k < 23 && !did, got += k > 24 && did;
			}
		}
		check(lost == 0 && got == 0, "48 characters and a frame of 0.26 s: the nearest lost their correction " + std::to_string(lost) + " times, the others got one " + std::to_string(got) + " times");
	}

	// Nearer characters coming into view: nobody's correction comes or goes in one frame, and never more than kMost at once
	void test_crowd()
	{
		const slope hill;
		const char *const what[4] = { "24 nearer ones at once", "one nearer every frame", "one nearer every second frame", "48 at first sight, the furthest drawn first" };
		for (int kind = 0; kind < 4; ++kind)
		{
			afresh(&hill);
			std::vector<std::unique_ptr<actor>> all;
			for (int k = 0; k < 48; ++k)
				all.push_back(std::make_unique<actor>());
			std::vector<std::vector<float>> was(48);
			double jump = 0;
			uint32_t most = 0;
			const int turn = kind == 3 ? 0 : 120;
			for (int i = 0; i < turn + 120; ++i)
			{
				frame();
				const int more = i < turn ? 0 : kind == 0 || kind == 3 ? 24 : std::min(24, (i - turn) / kind + 1);
				for (int k = 0; k < 24 + more; ++k)
				{
					const float x = kind == 3 ? 22.0f - float(k) * 0.35f : k < 24 ? 12.0f + float(k) * 0.3f : 5.0f + float(k - 24) * 0.25f;
					const float d[3] = { x - standing.step(0)[1], 0, 0 };
					actor &a = *all[size_t(k)];
					a.at(standing, uint32_t(i) * 2, d);
					a.draw();
					std::vector<float> off;
					for (size_t b = 0; b < a.out.size(); ++b)
						for (int c = 9; c < 12; ++c)
							off.push_back(b == 65 ? 0.0f : a.out[b].m[c] - a.pose[b].m[c]);
					for (size_t b = 0; !was[size_t(k)].empty() && b < off.size(); b += 3)
						jump = std::max<double>(jump, std::hypot(off[b] - was[size_t(k)][b], off[b + 1] - was[size_t(k)][b + 1], off[b + 2] - was[size_t(k)][b + 2]));
					was[size_t(k)] = std::move(off);
				}
				most = std::max(most, mf::test::get().adjusted);
			}
			int near_ones = 0, far_ones = 0;
			for (int k = 0; k < 48; ++k)
				((k >= 24) ? near_ones : far_ones) += all[size_t(k)]->foot() > 0.02;
			check(jump < 0.04, std::string(what[kind]) + ": a bone's correction changes by " + num(jump * 100, 1) + " cm in a frame at most");
			check(most <= mf::kMost && near_ones >= 18 && far_ones == 0, "  " + std::to_string(most) + " corrected at once at most, in the end " + std::to_string(near_ones) + " of the nearer and " + std::to_string(far_ones) + " of the others");
		}
	}

	// Everyone forgotten in one frame of three seconds: their places are free again
	void test_long_frame()
	{
		const slope hill;
		afresh(&hill);
		std::vector<std::unique_ptr<actor>> all;
		for (int k = 0; k < 48; ++k)
			all.push_back(std::make_unique<actor>());
		int did = 0;
		for (int i = 0; i < 61; ++i)
		{
			frame(i == 30 ? 3.0 : 1.0 / 60);
			for (int k = i < 30 ? 0 : 24; k < (i < 30 ? 24 : 48); ++k)
			{
				const float d[3] = { 5.0f + float(k % 24) * 0.5f - standing.step(0)[1], 0, 0 };
				all[size_t(k)]->at(standing, uint32_t(i) * 2, d);
				const bool done = all[size_t(k)]->draw();
				did += i == 60 && done;
			}
		}
		check(did == 24, "24 characters, a frame of three seconds, 24 others: " + std::to_string(did) + " of those corrected");
	}

	// Someone in full run who comes into view, or a long frame: no start from standing in it
	void test_seen_running()
	{
		uint32_t start = 1;
		while (start < walking.steps && !(runs(walking, start) && !runs(walking, start - 1)))
			start++;
		const uint32_t at = start + 81; // (in full run, straight on)
		const level_at flat(walking.step(0)[2]);
		for (const bool you : { true, false })
			for (const int how : { 0, 1, 2 }) // (undrawn for a third of a second; one long frame; never seen before)
			{
				std::vector<std::vector<mo::bone>> whole;
				double torso = 0, head = 0;
				for (const bool gap : { false, true })
				{
					actor a;
					afresh(&flat);
					if (you)
						mf::set_player(uintptr_t(a.a.data()));
					size_t n = 0;
					for (uint32_t i = 0; i < at + 60; i += 2, ++n)
					{
						for (int k = 0; k < 3; ++k)
							eye[k] = walking.step(i)[1 + k] - (k == 1 ? 2.0f : 0.0f);
						frame(gap && how == 1 && i / 2 == at / 2 ? 0.26 : 1.0 / 60);
						a.at(walking, i);
						moves_as(a, runs(walking, i));
						if (!gap || how == 1 || (how == 0 ? i + 40 < at || i >= at : i >= at))
							a.draw();
						if (!gap)
							whole.push_back(a.out);
						else if (i >= at)
						{
							torso = std::max<double>(torso, angle(a.out[mo::kTorso], whole[n][mo::kTorso]));
							head = std::max<double>(head, apart(a.out[mithra.b.head], whole[n][mithra.b.head]));
						}
					}
				}
				check(torso < 2 && head < 0.03, std::string(you ? "you" : "someone") + " in full run, " + (how == 0 ? "back in view" : how == 1 ? "after a frame of 0.26 s" : "first seen") + ": the torso " + num(torso, 1) + " degrees and the head " + num(head * 100, 1) + " cm from the run never interrupted");
			}
		eye[0] = 0, eye[1] = -2, eye[2] = 0;
	}

	// Someone else stopping: each foot goes to its place once. Their root stops at once, or glides out as the game eases
	// others' places (an eighth of what's left each tick; idle is picked under 0.01 yalms a frame)
	void test_others_stop()
	{
		static body_data bodies[7];
		for (const bool eased : { false, true })
		{
			int stops = 0, again = 0;
			double most = 0;
			std::string where;
			for (int w = 0; w < 7; ++w)
			{
				bodies[w].load(sk2(kBodies[w].rel));
				recording r;
				if (!r.load(kRecordings + "in_" + kBodies[w].name + "_run.bin"))
					continue;
				const level_at flat(r.step(0)[2]);
				for (uint32_t stop = 120; stop < r.steps; stop += 2)
				{
					if (!runs(r, stop - 2) || runs(r, stop))
						continue;
					const uint32_t end = std::min(r.steps, stop + 150);
					const float speed = std::hypot(r.step(stop - 2)[5], r.step(stop - 2)[7]), way = std::atan2(-r.step(stop - 2)[7], r.step(stop - 2)[5]);
					// (how far the eased root is from the recording's at each step: behind before the stop, on past it after)
					std::vector<float> off(r.steps + 2, 0.0f);
					if (eased)
					{
						float on = 0, behind = 0;
						for (uint32_t i = stop + 2; i < end; i += 2)
							off[i] = on += 0.01f * std::exp(-0.1335f * float(i - stop) / 2);
						for (uint32_t n = 1; stop >= 2 * n; ++n)
							off[stop - 2 * n] = behind += speed / 60 - std::min(speed / 60, 0.01f * std::exp(0.1335f * float(n - 1)));
					}
					actor a;
					a.body = &bodies[w];
					put(a.node.data(), 0xC, addr(&bodies[w].handle));
					afresh(&flat);
					std::vector<mo::bone> was;
					int still[2] = {};
					bool second[2] = {};
					double moved[2] = {};
					for (uint32_t i = 0; i < end; i += 2)
					{
						const float d[3] = { off[i] * std::cos(way), 0, -off[i] * std::sin(way) };
						for (int k = 0; k < 3; ++k)
							eye[k] = r.step(i)[1 + k] + d[k] - (k == 1 ? 2.0f : 0.0f);
						frame();
						a.at(r, i, d);
						moves_as(a, i < stop && runs(r, i));
						a.draw();
						for (int k = 0; k < 2 && i > stop; ++k)
						{
							const uint32_t b = bodies[w].b.legs[k].ankle;
							const double m = std::hypot(a.out[b].m[9] - was[b].m[9], a.out[b].m[11] - was[b].m[11]);
							// (rested: still, and its toe on the ground; in the air it may only be going as fast as the place glides)
							const bool down = r.step(i)[2] - a.out[bodies[w].b.legs[k].toe].m[10] < bodies[w].b.toe_height + 0.03f;
							if (m < 0.003 && down && !second[k])
								still[k]++;
							else if (second[k] || still[k] >= 3)
								second[k] = true, moved[k] += m;
							else
								still[k] = 0;
						}
						was = a.out;
					}
					const double m = std::max(moved[0], moved[1]);
					stops++, again += m > 0.05, most = std::max(most, m);
					if (m > 0.05)
						where += std::string(" ") + kBodies[w].name + " at " + num(stop / 120.0, 1) + " s: " + num(m * 100, 0) + " cm;";
				}
			}
			check(stops >= 14 && again == 0, std::string("someone else stopping, ") + (eased ? "their place easing out" : "at once") + ": " + std::to_string(again) + " of " + std::to_string(stops) + " stops with a foot moved again after it rested (" + num(most * 100, 1) + " cm at most)" + where);
		}
		eye[0] = 0, eye[1] = -2, eye[2] = 0;
	}

	// The weapon carried drawn out of a fight: only what's drawn, and only yours
	void test_weapon()
	{
		const slope hill;
		const uint32_t hand = uint32_t(mithra.sk.slot[0x7F]), other = uint32_t(mithra.sk.slot[0x7E]);
		const uint32_t blade = uint32_t(mithra.sk.slot[0x71]), shield = uint32_t(mithra.sk.slot[0x79]);
		actor a, o;
		const auto wield = [](actor &x) { x.a[0x87E] = 0x71, x.a[0x888] = 0x79, x.a[0x87B] = 0xFF; }; // (a weapon of no type: no stance)
		wield(a), wield(o);
		const uintptr_t me = uintptr_t(a.a.data());
		const auto hold = [&](actor &x) {
			x.out = x.pose;
			return mf::hold_weapon(uintptr_t(x.a.data()), uintptr_t(x.node.data()), mithra.at(), uintptr_t(x.matrix), x.out.data(), uint32_t(x.out.size()));
		};
		const auto in_hand = [&](const std::vector<mo::bone> &p, uint32_t b, uint32_t h) { return apart(p[b], p[h]) < 0.001f && angle(p[b], p[h]) < 0.2f; };
		afresh(&hill);
		mf::set_player(me);
		mf::set_weapon(false);
		a.at(standing, 0);
		check(!in_hand(a.pose, blade, hand) && !hold(a) && a.same() && !mf::weapon(), "the weapon, sheathed: the bones as they were");
		mf::set_weapon(true);
		const std::vector<uint8_t> memory = a.a, node = a.node, resource = mithra.resource;
		const std::vector<mo::bone> game = a.pose;
		bool held = hold(a) && in_hand(a.out, blade, hand) && in_hand(a.out, shield, other) && mf::weapon();
		size_t others = 0;
		for (uint32_t k = 0; k < a.out.size(); ++k)
			if (std::memcmp(&a.out[k], &a.pose[k], sizeof(mo::bone)) != 0)
				for (uint32_t p = k;; p = mithra.sk.parent[p])
				{
					if (p == blade || p == shield)
						break;
					if (p == 0)
					{
						others++;
						break;
					}
				}
		check(held && others == 0, "drawn: the weapon and the shield on their grips, nothing else moved (" + std::to_string(others) + " others)");
		bool running = true;
		a.family("run?");
		for (uint32_t i = 200; i < 500; i += 10)
		{
			a.at(walking, i);
			running = hold(a) && in_hand(a.out, blade, hand) && running;
		}
		check(running, "  in the hand through a run");
		// (what tells the game you're fighting is its own: its music and the lock of drawing go by it)
		a.family("idl?");
		check(a.a == memory && a.node == node && mithra.resource == resource, "  not a byte of the game's changed: no battle music, and engaging draws it with the game's own lock");
		bool drawing = true, left = true;
		for (const char *what : { "wlk?", "btl?", "ntob", "bton", "mvl?" })
			a.family(what), a.at(standing, 0), drawing = hold(a) && in_hand(a.out, blade, hand) && drawing;
		check(drawing, "  still there while the game draws and sheathes it, engaging and after");
		for (const char *what : { "si1 ", "ci1 ", "fh1 ", "rx1 ", "cor ", "    " })
			a.family(what), left = !hold(a) && a.same() && left;
		a.family("idl?");
		put(a.a.data(), 0x768, 0x12345678u);
		left = !hold(a) && a.same() && left;
		put(a.a.data(), 0x768, 0u);
		check(left, "  sitting, fishing, resting, dead, riding: as the game has it");
		a.a[0x87E] = 0xFF;
		const bool shield_only = hold(a) && !in_hand(a.out, blade, hand) && in_hand(a.out, shield, other);
		a.a[0x888] = 0xFF;
		check(shield_only && !hold(a) && a.same(), "  an empty hand stays empty");
		a.a[0x87E] = 0x12, a.a[0x888] = 0x7F;
		check(!hold(a) && a.same(), "  a number that's no weapon's: nothing");
		wield(a);
		a.a[0x83E] = 1;
		check(!hold(a) && a.same(), "  the game saying itself which hand is out: left to it");
		a.a[0x83E] = 0;
		o.at(standing, 0);
		check(!hold(o) && o.same(), "  someone else's: theirs");
		a.out = a.pose;
		check(!mf::hold_weapon(me, uintptr_t(a.node.data()), nowhere(), uintptr_t(a.matrix), a.out.data(), uint32_t(a.out.size())) && a.same(), "  a skeleton that can't be read: as it was");
		// with the motion's corrections, and without
		frame();
		a.at(standing, 0);
		hold(a);
		a.pose = a.out;
		a.draw();
		check(!a.same() && in_hand(a.out, blade, hand), "  and with the pose corrected it's in the corrected hand");
		mf::set_on(false);
		a.at(standing, 0);
		check(hold(a) && in_hand(a.out, blade, hand), "  with the character motion off too");
		mf::set_weapon(false);
		(void)game;
	}

	// The game's two functions for a weapon's sound, stood in for where they are in its code: called as they want to be
	struct
	{
		uintptr_t actor = 0;
		uint32_t type = 0, name = 0, number = 0;
		int32_t index = 0, pan = 0, volume = 0;
		int found = 0, played = 0;
	} asked;
	uint32_t sound_resource[16], sound_handle;
	uint32_t *__fastcall find_own(uintptr_t actor, uintptr_t, uint32_t *out, uint32_t type, uint32_t name, int32_t index, uint32_t, uint32_t)
	{
		asked.actor = actor, asked.type = type, asked.name = name, asked.index = index, asked.found++;
		*out = uint32_t(uintptr_t(&sound_handle));
		return out;
	}
	void __cdecl play_sound(const void *what, int32_t pan, int32_t volume)
	{
		asked.pan = pan, asked.volume = volume, asked.played++;
		std::memcpy(&asked.number, static_cast<const uint8_t *>(what) + 8, 4);
	}
	void test_sound()
	{
		const uintptr_t find_at = hifi::game::find("83EC24538BD955568B8BE407000057C744241400000000E8"), play_at = hifi::game::find("A1????????83EC1085C074528B44241885C07D0AC744241800000000EB0D");
		check(find_at != 0 && play_at != 0, "the game's own sound functions found");
		if (find_at == 0 || play_at == 0)
			return;
		uint8_t kept[2][5];
		const uintptr_t at[2] = { find_at, play_at }, to[2] = { uintptr_t(&find_own), uintptr_t(&play_sound) };
		DWORD was[2];
		for (int i = 0; i < 2; ++i)
		{
			VirtualProtect(reinterpret_cast<void *>(at[i]), 5, PAGE_EXECUTE_READWRITE, &was[i]);
			std::memcpy(kept[i], reinterpret_cast<void *>(at[i]), 5);
		}
		std::memset(sound_resource, 0, sizeof(sound_resource));
		std::memcpy(&sound_resource[12], "SeSep  ", 8);
		sound_resource[14] = 6066;
		sound_handle = uint32_t(uintptr_t(sound_resource));
		const float root[3] = { 0, 0, 0 };
		mf::test::play_sound(0x1234, "sinr", root); // (looked for before the code is changed)
		for (int i = 0; i < 2; ++i)
		{
			uint8_t jump[5] = { 0xE9 };
			const uint32_t rel = uint32_t(to[i] - at[i] - 5);
			std::memcpy(jump + 1, &rel, 4);
			std::memcpy(reinterpret_cast<void *>(at[i]), jump, 5);
		}
		asked = {};
		mf::test::play_sound(0x1234, "sotr", root);
		check(asked.found == 1 && asked.played == 1 && asked.actor == 0x1234 && asked.type == 0x3D && std::memcmp(&asked.name, "sotr", 4) == 0 && asked.index == -1 &&
				asked.number == 6066 && asked.pan == 64 && asked.volume == 127, "  the weapon's own sound asked for by name and played by its number");
		sound_handle = 0;
		mf::test::play_sound(0x1234, "sotr", root);
		sound_resource[12] = 0, sound_handle = uint32_t(uintptr_t(sound_resource));
		mf::test::play_sound(0x1234, "sotr", root);
		check(asked.found == 3 && asked.played == 1, "  none, or something else there: nothing played");
		for (int i = 0; i < 2; ++i)
		{
			std::memcpy(reinterpret_cast<void *>(at[i]), kept[i], 5);
			VirtualProtect(reinterpret_cast<void *>(at[i]), 5, was[i], &was[i]);
		}
	}

	// A bow or a crossbow nobody is using: the game leaves it at the feet, and in a Mithra's fighting motions (the Elvaan
	// woman's run, others' here and there) whole, where it showed (Alex, 2026-12-31). Gone there, for everyone, in a fight or
	// out of one; whole in the hands
	void test_ranged()
	{
		const uint32_t ranged[7] = { 89, 78, 72, 26, 45, 89, 102 };
		for (int w = 0; w < 7; ++w)
		{
			auto d = std::make_unique<body_data>();
			d->load(sk2(kBodies[w].rel));
			recording r;
			if (!r.load(kRecordings + "in_" + kBodies[w].name + "_run.bin"))
				continue;
			const auto size = [](const mo::bone &b) { return std::hypot(b.m[0], b.m[1], b.m[2]) + std::hypot(b.m[3], b.m[4], b.m[5]) + std::hypot(b.m[6], b.m[7], b.m[8]); };
			const uint32_t b = ranged[w], p = d->sk.parent[b];
			const slope hill;
			int shown[3] = {}, lost = 0, others = 0;
			for (int way = 0; way < 4; ++way) // (a fight, another's fight, carried drawn with /hifi weapon; in use)
			{
				actor a;
				a.body = d.get();
				put(a.node.data(), 0xC, addr(&d->handle));
				a.a[0x87E] = 0x70, a.a[0x888] = 0xFF, a.a[0x87B] = way == 2 ? 2 : 0xFF;
				if (way != 2)
					put(a.a.data(), 0x83C, uint16_t(0x0101));
				const uintptr_t me = uintptr_t(a.a.data());
				afresh(&hill);
				mf::set_player(way == 1 ? 0 : me);
				mf::set_weapon(way == 2);
				for (int i = 0; i < 40; ++i) // (the last one's stance faded out)
					frame(), a.at(r, 0), a.out = a.pose, mf::hold_weapon(me, uintptr_t(a.node.data()), d->at(), uintptr_t(a.matrix), a.out.data(), uint32_t(a.out.size()));
				for (uint32_t i = 0; i < 60; ++i)
				{
					frame();
					a.at(r, i);
					a.family("run?"), a.motions("run0", "run1");
					put(a.old0.element, 0x10, 1.0f), put(a.whole.element, 0x10, 1.0f);
					// as the files have it: at its rest place on its parent, or up at the hands
					for (uint32_t k = b; k < b + 5; ++k)
					{
						const uint32_t q = d->sk.parent[k];
						const float *const m = a.pose[q].m, *const t = d->sk.rest_t[k];
						a.pose[k] = a.pose[p];
						for (int c = 0; c < 3; ++c)
							a.pose[k].m[9 + c] = m[9 + c] + t[0] * m[c] + t[1] * m[3 + c] + t[2] * m[6 + c] - (k == b && way == 3 && c == 1 ? (w == 4 ? 0.37f : 0.85f) : 0.0f);
					}
					a.out = a.pose;
					mf::hold_weapon(me, uintptr_t(a.node.data()), d->at(), uintptr_t(a.matrix), a.out.data(), uint32_t(a.out.size()));
					if (i == 0 && way == 2)
						mf::test::settle_stance();
					mf::apply(me, uintptr_t(a.node.data()), d->at(), uintptr_t(a.matrix), a.out.data(), uint32_t(a.out.size()), seq);
					for (uint32_t k = 0; k < a.out.size(); ++k)
					{
						const bool its = k >= b && k < b + 5;
						if (its && way < 3)
							shown[way] += size(a.out[k]) > 1e-4f;
						else if (its)
							lost += size(a.out[k]) < 1.0f;
						else if (way != 2 && a.pose[k].m[10] - a.matrix[13] < 0.03f) // (drawn, the fight's motions put other things away)
							others += size(a.out[k]) < size(a.pose[k]) * 0.99f;
					}
				}
			}
			check(shown[0] + shown[1] + shown[2] == 0 && lost + others == 0, std::string(kBodies[w].name) + ": a crossbow nobody uses, at the feet: drawn " + std::to_string(shown[0]) + " times in a fight, " + std::to_string(shown[1]) + " in another's, " + std::to_string(shown[2]) +
					" carried drawn; in the hands it's gone " + std::to_string(lost) + " times, and " + std::to_string(others) + " others shrunk");
		}
		mf::set_weapon(false);
		mf::set_on(false);
	}

	// Carried drawn, she stands and walks as in a fight: the poses against the game's motions (build\motion\stance_mithra.bin,
	// tests\stance_oracle.py)
	void test_armed()
	{
		const std::vector<uint8_t> f = file(kRecordings + "stance_mithra.bin");
		if (f.size() < 8)
		{
			std::printf("ok    skipped: no stance_mithra.bin\n");
			return;
		}
		const size_t pose = size_t(mithra.bones) * sizeof(mo::bone), each = 12 + 2 * pose;
		const uint32_t hand = uint32_t(mithra.sk.slot[0x7F]), blade = uint32_t(mithra.sk.slot[0x70]);
		std::vector<mo::bone> want(mithra.bones);
		actor a;
		const uintptr_t me = uintptr_t(a.a.data());
		a.a[0x87E] = 0x70, a.a[0x888] = 0xFF, a.a[0x87B] = 1; // (a sword worn at 0x70: "in 0" and "out0" carry it themselves)
		// case (nine a weapon): 0-2 standing, 3-5 running, 6-8 walking; its phase in the queue's element
		const auto poses = [&](int k) {
			const uint8_t *p = f.data() + 8 + each * size_t(k);
			float phase;
			std::memcpy(&phase, p + 8, 4);
			a.pose.resize(mithra.bones);
			std::memcpy(a.pose.data(), p + 12, pose), std::memcpy(want.data(), p + 12 + pose, pose);
			const float one[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
			std::memcpy(a.matrix, one, 64);
			a.family(k % 9 < 3 ? "idl?" : k % 9 < 6 ? "run?" : "wlk?");
			a.motions(k % 9 < 3 ? "idl0" : k % 9 < 6 ? "run0" : "wlk0", "idl1");
			put(a.old0.element, 0x10, 1.0f), put(a.whole.element, 0x10, 1.0f), put(a.whole.element, 0x24, phase);
		};
		const auto draw = [&] {
			a.out = a.pose;
			return mf::hold_weapon(me, uintptr_t(a.node.data()), mithra.at(), uintptr_t(a.matrix), a.out.data(), uint32_t(a.out.size()));
		};
		const auto off = [&](const std::vector<mo::bone> &to) { // (what's carried goes to the hand: not its own bones)
			double most = 0;
			for (uint32_t k = 0; k < mithra.bones; ++k)
			{
				bool item = false;
				for (uint32_t p = k; p > 2; p = mithra.sk.parent[p])
					item = item || std::find(mithra.sk.slot + 0x70, mithra.sk.slot + 0x7E, int16_t(p)) != mithra.sk.slot + 0x7E;
				if (!item && std::fabs(to[k].m[9]) + std::fabs(to[k].m[10]) + std::fabs(to[k].m[11]) < 50)
					most = std::max<double>(most, apart(a.out[k], to[k]));
			}
			return most;
		};
		const auto run = [&](double seconds) { for (int i = 0; i < int(seconds * 60 + 0.5); ++i) frame(), draw(); };
		afresh(nullptr);
		mf::set_player(me);
		mf::set_weapon(false);
		poses(1);
		run(1.0);
		mf::set_weapon(true);
		frame(), draw();
		mf::test::settle_stance();
		const std::vector<uint8_t> memory = a.a, node = a.node;
		// drawn by the game's own motion ("in 0", 1.2 s): from the hip, into the hand on the way, never in a jump
		const auto change = [&](double seconds, double &jump, int &taken, bool &at_first, bool &at_last) {
			std::vector<mo::bone> last;
			jump = 0, taken = -1;
			for (int i = 0; i < int(seconds * 60 + 0.5); ++i)
			{
				frame(), draw();
				const bool in_hand = apart(a.out[blade], a.out[hand]) < 0.02f;
				if (i == 0)
					at_first = in_hand;
				else if (in_hand != at_first && taken < 0)
					taken = i;
				at_last = in_hand;
				if (!last.empty())
					for (const uint32_t k : { hand, blade, uint32_t(mithra.b.head) })
						jump = std::max<double>(jump, apart(a.out[k], last[k]));
				last = a.out;
			}
		};
		static std::vector<std::string> heard;
		heard.clear();
		mf::test::set_sound([](const char n[4], int volume) { heard.push_back(std::string(n, 4) + (volume > 0 && volume <= 127 ? "" : " at no volume")); });
		double jump = 0;
		int taken = 0;
		bool first = false, final = false;
		change(0.6, jump, taken, first, final);
		const double halfway = std::min(off(want), off(a.pose));
		double jump2 = 0;
		int taken2 = 0;
		bool first2 = false, last2 = false;
		change(0.8, jump2, taken2, first2, last2);
		check(!first && (taken > 6 || taken2 > 0) && last2 && halfway > 0.1 && std::max(jump, jump2) < 0.12 && off(want) < 0.001 && mf::test::stance() == 1.0f,
			"drawn: from the hip, in the hand after " + num(double(taken > 0 ? taken : 36 + taken2) / 60, 2) + " s, " + num(halfway * 100, 0) + " cm from either stance halfway, " + num(std::max(jump, jump2) * 100, 0) + " cm in a frame at most, then " + num(off(want) * 1000, 2) + " mm from the fight's stance");
		check(apart(a.out[blade], a.out[hand]) < 0.001f && a.a == memory && a.node == node, "  the weapon in the hand; not a byte of the game's changed");
		double most = 0;
		for (int k = 0; k < 9; ++k)
			poses(k), run(0.05), most = std::max(most, off(want));
		check(most < 0.001, "  standing, running, walking, wherever in the motion: " + num(most * 1000, 2) + " mm from the armed ones");
		// a run coming in over the stance, by the game's own weight
		poses(4);
		std::memcpy(a.old0.resource + 0x20, "idl0", 4);
		put(a.old0.element, 0x24, 3.25f), put(a.whole.element, 0x10, 0.5f);
		run(0.05);
		const std::vector<mo::bone> half = a.out;
		poses(4), run(0.05);
		const std::vector<mo::bone> whole = a.out;
		check(apart(half[hand], whole[hand]) > 0.02, "  halfway from standing to a run: between the two (" + num(apart(half[hand], whole[hand]) * 100, 0) + " cm of the hand)");
		// the game's own fight, an emote, sitting: hers to the game again
		const auto given_back = [&](const char *what) {
			run(0.5);
			check(mf::test::stance() == 0.0f && off(a.pose) < 0.001, std::string("  ") + what + ": the game's pose");
			poses(1);
			put(a.a.data(), 0x83C, uint16_t(0));
			run(0.5);
		};
		poses(1), put(a.a.data(), 0x83C, uint16_t(0x0101)), given_back("in a fight");
		check(off(want) < 0.001, "    and the stance again after it");
		poses(1), a.motions("bow0", "bow1"), given_back("an emote");
		poses(1), a.family("si1 "), a.motions("si10", "si11"), given_back("sitting");
		// another weapon: its own stance, read when the last one's has faded out
		const auto changed = [&] { run(0.3), mf::test::settle_stance(), run(0.6); };
		a.a[0x87B] = 5;
		poses(10), changed();
		check(off(want) < 0.001, "  a big weapon: its own stance (" + num(off(want) * 1000, 2) + " mm)");
		a.a[0x8B5] = 1, a.a[0x87B] = 0;
		poses(19), changed();
		check(off(want) < 0.001, "  two weapons: theirs (" + num(off(want) * 1000, 2) + " mm)");
		a.a[0x8B5] = 0, a.a[0x87B] = 40;
		run(0.6);
		check(off(a.pose) < 0.001, "  a type the game has no motions for: her own stance");
		a.a[0x87B] = 1;
		poses(1), changed();
		// put away
		mf::set_weapon(false);
		change(0.6, jump, taken, first, final);
		change(0.9, jump2, taken2, first2, last2);
		check(first && !last2 && std::max(jump, jump2) < 0.12 && !draw() && a.same(), "put away: from the hand, back at the hip after " + num(double(taken > 0 ? taken : 36 + taken2) / 60, 2) + " s, " + num(std::max(jump, jump2) * 100, 0) + " cm in a frame at most, then the bones as they were");
		check(heard == std::vector<std::string> { "sinr", "sotr" }, "  heard once each: " + (heard.empty() ? "nothing" : heard.front() + ", " + heard.back()) + " (" + std::to_string(heard.size()) + ")");
		// a weapon the motions don't carry (worn at 0x71, "in 1" and "out1"): into the hand and out of it where the game has it
		a.a[0x87E] = 0x71, a.a[0x87C] = 1;
		const uint32_t other = uint32_t(mithra.sk.slot[0x71]);
		mf::set_weapon(true);
		frame(), draw(), mf::test::settle_stance(), run(0.2);
		const bool worn = apart(a.out[other], a.out[hand]) > 0.1f;
		run(1.3);
		const bool in_hand = apart(a.out[other], a.out[hand]) < 0.001f;
		mf::set_weapon(false);
		run(1.6);
		check(worn && in_hand && !draw() && a.same(), "  one the motions don't carry: at the hip, in the hand, put away again");
		a.a[0x87E] = 0x70, a.a[0x87C] = 0;
		// and again at once, halfway: back the way it came
		mf::set_weapon(true);
		frame(), draw(), mf::test::settle_stance(), run(0.7);
		mf::set_weapon(false);
		change(0.9, jump, taken, first, final);
		check(!final && jump < 0.12 && !draw() && a.same(), "  turned round halfway: " + num(jump * 100, 0) + " cm in a frame at most, and put away");
		mf::set_weapon(true);
		frame(), draw(), mf::test::settle_stance(), run(1.6);
		mf::set_player(0);
		check(!draw() && a.same(), "  nobody's: nothing");
		mf::set_weapon(false);
		mf::set_on(false);
		mf::test::set_sound(nullptr);
	}

	// The hand's move, for the weapon trails: the game's hand moved by it is the drawn hand
	void test_hand()
	{
		bool all = true;
		for (const auto &b : kBodies)
		{
			body_data d;
			d.load(sk2(b.rel));
			all = all && d.sk.slot[0x7F] > 0 && uint32_t(d.sk.slot[0x7F]) < d.bones;
		}
		check(all, "every body has a main hand (slot 0x7F)");
		const slope hill;
		const uint32_t hand = uint32_t(mithra.sk.slot[0x7F]);
		float rows[12];
		// (a blade's end 80 cm from the hand along each of its axes too)
		const auto off = [&](const actor &a) {
			double most = 0;
			for (int axis = -1; axis < 3; ++axis)
			{
				float p[3], want[3];
				for (int c = 0; c < 3; ++c)
				{
					p[c] = a.pose[hand].m[9 + c] + (axis < 0 ? 0 : 0.8f * a.pose[hand].m[axis * 3 + c]);
					want[c] = a.out[hand].m[9 + c] + (axis < 0 ? 0 : 0.8f * a.out[hand].m[axis * 3 + c]);
				}
				for (int c = 0; c < 3; ++c)
					most = std::max<double>(most, std::fabs(p[0] * rows[c] + p[1] * rows[3 + c] + p[2] * rows[6 + c] + rows[9 + c] - want[c]));
			}
			return most;
		};
		actor a, o;
		const uintptr_t me = uintptr_t(a.a.data());
		mf::set_on(false);
		check(!mf::hand_move(me, rows), "the hand: off: no move");
		afresh(&hill);
		stand(a, 1);
		const bool did = mf::hand_move(me, rows);
		const double moved = apart(a.out[hand], a.pose[hand]);
		check(did && moved > 0.002 && off(a) < 1e-4, "the hand (moved " + num(moved * 100, 1) + " cm): the game's hand and blade moved by it are the drawn ones (" + num(off(a) * 1000, 3) + " mm off)");
		// far off, half corrected: as much as is drawn
		afresh(&hill);
		const float away[3] = { 30, 0, 0 };
		stand(a, 1, 0, away);
		check(mf::hand_move(me, rows) && off(a) < 1e-4 && apart(a.out[hand], a.pose[hand]) > 0.0005, "  30 yalms off, partly corrected: by as much as it's drawn (" + num(off(a) * 1000, 3) + " mm off)");
		check(!mf::hand_move(uintptr_t(o.a.data()), rows) && !mf::hand_move(0, rows), "  someone unknown: no move");
		frame();
		check(!mf::hand_move(me, rows), "  not drawn in this frame: no move");
		// a hand shrunk to nothing can't say where its blade is
		afresh(&hill);
		stand(a, 0.5);
		frame();
		a.at(standing, 62);
		std::memset(a.pose[hand].m, 0, 9 * sizeof(float));
		a.draw();
		check(!mf::hand_move(me, rows), "  a hand shrunk to nothing: no move");
	}
}

int main()
{
	uintptr_t base = 0;
	const size_t size = dump::map(dump::kDumps[0], base);
	if (size == 0)
	{
		std::printf("no FFXiMain dump\n");
		return 2;
	}
	hifi::game::set_image(base, size);
	mithra.load(sk2(kBodies[5].rel));
	orc.load(sk2("ROM\\148\\92.DAT"));
	if (mithra.b.chain_count == 0 || !standing.load(kRecordings + "in_mithra_look.bin") || !walking.load(kRecordings + "in_mithra_run.bin"))
	{
		std::printf("ok    skipped: no recordings (build\\motion)\n");
		return 0;
	}
	// (the "look" recording has a look target of its own in its numbers only: the stand-ins' actors say what's looked at)
	mf::test::set_clock(clock_now);
	test_basics();
	test_doing();
	test_walk();
	test_who();
	test_rider();
	test_mounting();
	test_crowd_long_frame();
	test_crowd();
	test_long_frame();
	test_seen_running();
	test_others_stop();
	test_states();
	test_weapon();
	test_sound();
	test_ranged();
	test_armed();
	test_hand();
	test_zones();
	test_time();
	mf::stop();
	std::printf("%d passed, %d failed\n", passes, failures);
	return failures != 0;
}
