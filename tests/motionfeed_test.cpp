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
			in.sk = &mithra.sk, in.b = &mithra.b, in.ground = &flat, in.stride = -1, in.dt = i == 0 ? 0 : 1.0 / 60;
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
		check(took[300] < 0.5, "40 characters, 24 of them adjusted: " + num(took[300], 3) + " ms a frame (1 in 100 over " + num(took[594], 3) + ")");
		check(mf::test::get().faults == 1, "no fault in all of this but the one without memory");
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
	test_states();
	test_zones();
	test_time();
	mf::stop();
	std::printf("%d passed, %d failed\n", passes, failures);
	return failures != 0;
}
