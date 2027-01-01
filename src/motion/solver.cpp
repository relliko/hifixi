#include "solver.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace hifi::motion
{
	namespace
	{
		constexpr float kPi = 3.14159265358979f, kDeg = kPi / 180.0f;
		constexpr float kSubstep = 1.0f / 120.0f; // (what the springs are stepped by at most: the demo's step)
		constexpr double kLongGap = 0.25;          // seconds unseen, or yalms in one frame, after which all begins again
		constexpr float kJump = 3.0f;
		constexpr float kMithraLeg = 0.833885f;    // (the demo's distances are hers)
		constexpr float kTurnEase = 11.0f, kLeanMost = 15.0f * kDeg, kLeanStop = 0.4f;
		constexpr float kHoldLoose = 0.26f, kStopStay = 0.2f;
		constexpr float kHipsDown = -0.42f, kHipsUp = 0.14f;
		constexpr float kAnkleFlat = 24.0f * kDeg, kAnkleUneven = 15.0f * kDeg, kHipSwing = 38.0f * kDeg;
		constexpr float kGroundApart = 0.35f, kFeetFade = 0.2f;
		constexpr float kTread = 0.1f; // (seconds of a run without getting anywhere, against a wall, before the feet go with it)
		constexpr float kSteep = 25.0f * kDeg, kSteepest = 32.0f * kDeg; // (where the hips go down further for the feet)
		constexpr float kStepEdge = 0.06f, kStepSlide = 0.15f; // (a foot across a stair's edge: moved along itself to one step)
		// Steps: the game puts a character on each at once, a jump of 25 cm at Lower Jeuno's; the body goes up along them
		// instead, over so much of the way to either side of each edge (a step's depth there: the edges' shares then add up
		// to an even climb)
		constexpr float kRideReach = 0.5f, kRideStep = 0.06f, kRideMost = 0.5f, kRideFloor = 0.004f, kRideAfter = 0.05f;
		constexpr float kStepRate = 3.999f;         // (a small step to its new place: a quarter second, 31 of the demo's frames)
		constexpr float kStrideMost = 0.5f;
		// The body's weight: it follows the actor's place on a spring, a little behind it at speed (kBehind of the full lag a
		// spring has), so that a dead stop finds it still coming: it loses its speed over some tenths, at rest where the actor
		// stands and not past it
		constexpr float kBrake = 0.35f;  // (how much of the lean is left when it's against the way: the weight itself does the rest)
		constexpr float kOwnStep = 0.36f; // (how far along itself a foot is moved to stand on the step the actor is on)
		constexpr float kOnto = 0.45f;   // (how far the whole stance is, when one foot can't get there so)
		constexpr float kShort = 0.02f;  // (yalms from its place at which a step is over)
		constexpr float kRunPace = 5.0f; // (the game's run, yalms a second: someone first seen in one, till their own is known)
		constexpr float kFollow = 14.0f, kBehind = 0.4f, kDriftMost = 0.5f;
		// Standing, a foot steps round after the body once the turn is over and it was put down more than kTurnedRest ago,
		// in a long turn every kTurnedMost; one that's hardly out of its place doesn't
		constexpr float kTurnedRest = 20.0f * kDeg, kTurnedMost = 50.0f * kDeg, kTurnedOff = 0.04f;
		constexpr float kNewStance = 0.1f; // (yalms the pose moves a foot by before it steps after it, while the pose is still changing)
		constexpr float kArrived = 0.1f; // (yalms a second toward its place: slower, and a step has come to rest)
		constexpr float kTap = 0.6f; // (seconds: moved for less it was a step or two, after which the feet close up under the body)
		constexpr float kPutAway = 0.04f, kPutAwayAll = 0.1f; // (yalms under the ground: what the game has put there begins to shrink, is gone)
		constexpr float kTurning = 30.0f * kDeg, kTurnOver = 0.1f; // (a second; seconds slower than that: it's over)

		struct v3
		{
			float x = 0, y = 0, z = 0;
			v3() = default;
			v3(float a, float b, float c) : x(a), y(b), z(c) {}
			explicit v3(const float *p) : x(p[0]), y(p[1]), z(p[2]) {}
			void to(float *p) const { p[0] = x, p[1] = y, p[2] = z; }
			v3 operator+(const v3 &o) const { return { x + o.x, y + o.y, z + o.z }; }
			v3 operator-(const v3 &o) const { return { x - o.x, y - o.y, z - o.z }; }
			v3 operator*(float k) const { return { x * k, y * k, z * k }; }
		};
		float dot(const v3 &a, const v3 &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
		v3 cross(const v3 &a, const v3 &b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
		float len(const v3 &a) { return std::sqrt(dot(a, a)); }
		v3 unit(const v3 &a) { const float l = len(a); return l > 1e-9f ? a * (1.0f / l) : a; }
		v3 mix(const v3 &a, const v3 &b, float t) { return a + (b - a) * t; }
		constexpr float kUpY = -1.0f;
		const v3 kUp(0, kUpY, 0), kY(0, 1, 0);

		struct quat
		{
			float x = 0, y = 0, z = 0, w = 1;
		};
		quat operator*(const quat &a, const quat &b)
		{
			return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
				a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
		}
		quat inverse(const quat &q) { return { -q.x, -q.y, -q.z, q.w }; }
		quat unit(const quat &q)
		{
			const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
			return l > 1e-9f ? quat { q.x / l, q.y / l, q.z / l, q.w / l } : quat();
		}
		v3 turned(const v3 &p, const quat &q)
		{
			const v3 u(q.x, q.y, q.z), t = cross(u, p) * 2.0f;
			return p + t * q.w + cross(u, t);
		}
		quat axis(const v3 &a, float r) { const float s = std::sin(r * 0.5f); return { a.x * s, a.y * s, a.z * s, std::cos(r * 0.5f) }; }
		float angle_between(const quat &a, const quat &b)
		{
			return 2.0f * std::acos(std::clamp(std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w), 0.0f, 1.0f));
		}
		quat slerp(const quat &a, quat b, float t)
		{
			float c = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
			if (c < 0)
				c = -c, b = { -b.x, -b.y, -b.z, -b.w };
			float ka = 1.0f - t, kb = t;
			if (c < 0.9995f)
			{
				const float w = std::acos(c), s = std::sin(w);
				ka = std::sin(ka * w) / s, kb = std::sin(kb * w) / s;
			}
			return unit(quat { a.x * ka + b.x * kb, a.y * ka + b.y * kb, a.z * ka + b.z * kb, a.w * ka + b.w * kb });
		}
		// The shortest turn from one direction to another
		quat arc(const v3 &from, const v3 &to)
		{
			const v3 a = unit(from), b = unit(to);
			const float r = dot(a, b) + 1.0f;
			if (r < 1e-6f)
				return std::fabs(a.x) > std::fabs(a.z) ? unit(quat { -a.y, a.x, 0, 0 }) : unit(quat { 0, -a.z, a.y, 0 });
			const v3 c = cross(a, b);
			return unit(quat { c.x, c.y, c.z, r });
		}
		quat from_rows(const float *m) // (rows x, y, z of length 1: where the axes go)
		{
			const float a = m[0], b = m[4], c = m[8], t = a + b + c;
			quat q;
			if (t > 0)
			{
				const float s = std::sqrt(t + 1.0f) * 2.0f;
				q = { (m[5] - m[7]) / s, (m[6] - m[2]) / s, (m[1] - m[3]) / s, 0.25f * s };
			}
			else if (a > b && a > c)
			{
				const float s = std::sqrt(1.0f + a - b - c) * 2.0f;
				q = { 0.25f * s, (m[3] + m[1]) / s, (m[6] + m[2]) / s, (m[5] - m[7]) / s };
			}
			else if (b > c)
			{
				const float s = std::sqrt(1.0f + b - a - c) * 2.0f;
				q = { (m[3] + m[1]) / s, 0.25f * s, (m[7] + m[5]) / s, (m[6] - m[2]) / s };
			}
			else
			{
				const float s = std::sqrt(1.0f + c - a - b) * 2.0f;
				q = { (m[6] + m[2]) / s, (m[7] + m[5]) / s, 0.25f * s, (m[1] - m[3]) / s };
			}
			return unit(q);
		}
		float wrap(float a) { return std::remainder(a, 2.0f * kPi); }
		float smooth(float a, float b, float x) { x = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return x * x * (3 - 2 * x); }

		// Time in steps the springs are happy with
		struct steps
		{
			int n = 0;
			float h = 0;
			explicit steps(float dt)
			{
				if (dt > 1e-6f)
				{
					n = std::max(1, int(std::ceil(dt / kSubstep - 1e-3f)));
					h = dt / float(n);
				}
			}
		};
		float pull(spring &s, float goal, float w, const steps &t)
		{
			for (int i = 0; i < t.n; ++i)
			{
				s.v += (w * w * (goal - s.x) - 2 * w * s.v) * t.h;
				s.x += s.v * t.h;
			}
			return s.x;
		}

		struct rig
		{
			const skeleton &sk;
			const body &b;
			uint32_t n;
			quat R[kMaxBones];
			v3 P[kMaxBones];
			float scale[kMaxBones][3];
			uint8_t last[kMaxBones]; // (the furthest bone hanging from each: a turn's loop ends there)

			rig(const skeleton &s, const body &bd) : sk(s), b(bd), n(s.bones) {}

			bool under(uint32_t i, uint32_t top) const
			{
				while (i > top)
					i = sk.parent[i];
				return i == top;
			}
			void turn(uint32_t top, const quat &q)
			{
				const v3 o = P[top];
				R[top] = q * R[top];
				bool in[kMaxBones];
				in[top] = true;
				for (uint32_t i = top + 1; i <= last[top]; ++i)
				{
					const uint32_t p = sk.parent[i];
					in[i] = p >= top && in[p];
					if (in[i])
					{
						R[i] = q * R[i];
						P[i] = o + turned(P[i] - o, q);
					}
				}
			}
			void move(uint32_t top, const v3 &d)
			{
				bool in[kMaxBones];
				in[top] = true;
				P[top] = P[top] + d;
				for (uint32_t i = top + 1; i <= last[top]; ++i)
				{
					const uint32_t p = sk.parent[i];
					in[i] = p >= top && in[p];
					if (in[i])
						P[i] = P[i] + d;
				}
			}
			void set_local(uint32_t i, const quat &q) { turn(i, unit(R[sk.parent[i]] * q * inverse(R[i]))); }
			quat rest(uint32_t i) const { return unit(quat { sk.rest_q[i][0], sk.rest_q[i][1], sk.rest_q[i][2], sk.rest_q[i][3] }); }
			// How far a knee's hinge is bent from the rest pose (about its parent's -z), and that much bent
			float flex(uint32_t i) const
			{
				const quat q = inverse(R[sk.parent[i]]) * R[i] * inverse(rest(i));
				return 2.0f * std::atan2(q.w < 0 ? q.z : -q.z, std::fabs(q.w));
			}
			quat bent(uint32_t i, float f) const { return axis(v3(0, 0, -1), f) * rest(i); }
		};

		bool floor_at(const surface *g, const v3 &p, float &up, v3 &normal)
		{
			float at[3], y = 0, n[3] = { 0, -1, 0 };
			p.to(at);
			if (g == nullptr || !g->at(at, y, n) || !std::isfinite(y) || !std::isfinite(n[0] + n[1] + n[2]) || n[1] > -0.1f)
				return false;
			up = -y;
			normal = unit(v3(n));
			return true;
		}

		// How far the game stands the root over the floor under it. It moves a character as a ball of half a yalm: up a stair
		// the ball is on the next step as soon as it touches its edge, up to 43 cm before the root is over it, where steps
		// are narrow on the one after that; between two edges it falls a little. All of that stops with the movement, so she
		// stands at any height between the floor under her and the highest step beside her (docs/character-motion.md,
		// "Stairs"). Drawn there she hovered, or bounced up and sank as the feet went to the floor. 0 when nothing beside it
		// is as high as the root: on a lift, in the air
		constexpr float kPerchMost = 0.85f, kPerchReach = 0.5f;
		float perch_of(const input &in, bool was)
		{
			float up = 0, other = 0;
			v3 n, m;
			const v3 root(in.root);
			if (in.ground == nullptr || !floor_at(in.ground, root, up, n))
				return 0;
			const float over = -root.y - up;
			if (std::fabs(over) < kRideFloor || over > kPerchMost || over < -0.3f) // (under it: one gliding up a ramp along the steps)
				return 0;
			if (was)
				return over; // (coming down off it: between the two)
			for (int ring = 1; ring <= 5; ++ring)
				for (int k = 0; k < 16; ++k)
				{
					const float a = float(k) * (kPi / 8.0f), d = kPerchReach * float(ring) / 5.0f;
					const v3 aside(std::cos(a) * d, 0, std::sin(a) * d);
					if (!floor_at(in.ground, root + aside, other, m) || m.y > -0.7f)
						continue;
					// (a step: off the plane of the floor under it, which may be a stair's sloping side)
					const float plane = up + (n.x * aside.x + n.z * aside.z) / n.y;
					if (over > 0.0f ? other > plane + kRideStep && other > -root.y - 0.05f && other < up + kPerchMost : other < plane - kRideStep && other < -root.y + 0.05f)
						return over;
				}
			return 0;
		}

		// Where the body belongs against the root's own height: each stair edge near the root, ahead or behind along the way
		// it goes, takes it half a step towards the other side at the edge itself and nothing at kRideReach, so what the
		// root jumps there the body doesn't. Smooth ground gives nothing, whatever its slope
		// (one way from the root: false when it runs off the steps, over an edge with nothing past it or against a wall)
		bool ride_along(const input &in, const v3 &root, float was, v3 n, const v3 &way, float &sum)
		{
			sum = 0;
			float y = 0;
			v3 m;
			constexpr int kParts = 4;
			for (int k = 1; k <= kParts; ++k)
			{
				const float a = kRideReach * float(k - 1) / kParts, b = kRideReach * float(k) / kParts;
				const auto at = [&](float d, float &up, v3 &normal) {
					v3 p = root + way * d;
					p.y = -was;
					return floor_at(in.ground, p, up, normal);
				};
				if (!at(b, y, m))
					return false;
				// (what the ground's own slope makes of it, at the steeper end)
				const auto steep = [](const v3 &v) { return std::sqrt(std::max(0.0f, 1.0f - v.y * v.y)) / std::max(0.5f, std::fabs(v.y)); };
				const float slope = std::max(steep(n), steep(m)) * (b - a);
				const float jump = y - was;
				if (std::fabs(jump) > kRideMost)
					return false; // (a ledge or a wall: nothing it walks up)
				if (std::fabs(jump) > slope + kRideStep)
				{
					float lo = a, hi = b, mid_y;
					v3 unused;
					for (int c = 0; c < 5; ++c)
					{
						const float mid = (lo + hi) * 0.5f;
						if (at(mid, mid_y, unused) && std::fabs(mid_y - was) > std::fabs(jump) * 0.5f)
							hi = mid;
						else
							lo = mid;
					}
					const float left = 1.0f - (lo + hi) * 0.5f / kRideReach;
					sum += jump * left * left * 0.5f;
				}
				was = y, n = m;
			}
			return true;
		}
		float ride_of(const input &in, const v3 &way)
		{
			const v3 root(in.root);
			float was = 0, sum = 0;
			v3 n;
			if (!floor_at(in.ground, root, was, n))
				return 0;
			// (on a curved stair straight ahead soon runs off its side, and the body dropped for a frame: then a little to
			// either side, as far along the way, so a step's edge across it is as near in all of them)
			for (const float turn : { 1.0f, -1.0f })
			{
				float one = 0, all = 0;
				if (ride_along(in, root, was, n, way * turn, one))
				{
					sum += one;
					continue;
				}
				const float off = one;
				int on = 0;
				for (const float aside : { 0.35f, -0.35f, 0.8f, -0.8f })
					if (on == 0 || std::fabs(aside) < 0.5f)
						if (ride_along(in, root, was, n, v3(way.x + way.z * aside, 0, way.z - way.x * aside) * turn, one))
							all += one, on++;
				sum += on > 0 ? all / float(on) : off;
			}
			return sum;
		}

		struct solve
		{
			state &s;
			const input &in;
			const options &o;
			rig &r;
			float dt, z;       // z: the body's size over the Mithra's
			steps t;
			v3 ahead;          // from the body to where it'll come to rest: the actor's place
			bool resting = false; // it's coming to rest (or there): the feet go where they'll stand
			bool has_own = false; // the actor stands on a level floor, own high
			float own = 0;
			float yaw;         // as eased
			v3 root, vel, fwd, side, push;
			quat tilt;
			bool tilted = false;
			float floor[2] = {}; // (each foot's, up)
			bool has_floor = false;

			solve(state &st, const input &i, const options &op, rig &rg, float size)
				: s(st), in(i), o(op), r(rg), dt(float(i.dt)), z(size), t(float(i.dt)), yaw(i.yaw), root(i.root), vel(i.velocity) {}

			void ease_turn()
			{
				s.yaw += wrap(in.yaw - s.yaw) * (1.0f - std::exp(-dt * kTurnEase));
				if (o.body)
				{
					const float d = wrap(s.yaw - in.yaw) * std::clamp(in.body, 0.0f, 1.0f);
					const quat q = axis(kY, d);
					for (uint32_t i = 0; i < r.n; ++i)
					{
						r.R[i] = q * r.R[i];
						r.P[i] = root + turned(r.P[i] - root, q);
					}
					yaw = in.yaw + d;
				}
				const quat q = axis(kY, yaw);
				fwd = turned(v3(1, 0, 0), q);
				side = turned(v3(0, 0, 1), q);
			}

			void lean()
			{
				const bool going = dot(vel, vel) > 0.0025f;
				v3 trail(s.speed);
				trail = trail + (vel - trail) * (1.0f - std::exp(-dt * 6.5f));
				trail.to(s.speed);
				const v3 raw = (vel - trail) * 0.2f;
				s.calm += ((going ? 1.0f : kLeanStop) - s.calm) * (1.0f - std::exp(-dt * 20.0f));
				push = v3(pull(s.lean[0], raw.x, 15.0f, t), 0, pull(s.lean[1], raw.z, 15.0f, t)) * (1.15f * s.calm);
				const bool braking = o.weight && dot(push, trail) < 0.0f;
				const float m = std::min(1.0f, len(push)) * std::clamp(in.body, 0.0f, 1.0f) * (braking ? kBrake : 1.0f);
				if (!o.body || m <= 1e-3f)
					return;
				const v3 dir = unit(push);
				tilt = axis(unit(cross(kUp, dir)), m * kLeanMost);
				tilted = true;
				r.turn(kTorso, tilt);
				// (braking, the hips only sink: pushed forward under a chest that leans back they thrust)
				r.move(kHips, (dir * (braking ? 0.0f : -1.0f) + kUp * -1.0f) * (0.05f * m * z));
			}

			// Whether the floor there is another step than the actor's: flat both, and not as high
			bool astray(v3 p) const
			{
				float up = 0;
				v3 n;
				p.y = -own;
				return has_own && floor_at(in.ground, p, up, n) && n.y < -0.9994f && std::fabs(up - own) > kStepEdge * z;
			}

			// Whether a foot stands whole on the actor's step there; barely: its ankle and toes do, a big foot on a narrow step
			bool fits(const v3 &at, const v3 &toe, bool barely = false) const
			{
				const float flat = std::hypot(toe.x, toe.z), reach = std::max(flat, len(toe) * 0.93f); // (as long as it'll be, flat)
				const v3 way = flat > 1e-4f ? v3(toe.x / flat, 0, toe.z / flat) : v3();
				return !astray(at) && !astray(at + way * (barely ? 0.0f : -0.05f * z)) && !astray(at + way * std::max(0.05f * z, reach * (barely ? 1.0f : 1.3f)));
			}

			// A foot moved along itself onto the actor's step, as little as it takes: false when no way there leads onto it
			bool slide(v3 &at, const v3 &toe) const
			{
				const float flat = std::hypot(toe.x, toe.z);
				const v3 way = flat > 1e-4f ? v3(toe.x / flat, 0, toe.z / flat) : v3();
				for (const bool barely : { false, true })
					for (int k = 0; k <= 18; ++k)
						for (const float d : { float(k) / 18.0f * kOwnStep * z, float(-k) / 18.0f * kOwnStep * z })
							if (fits(at + way * d, toe, barely))
							{
								at = at + way * d;
								return true;
							}
				return false;
			}

			// Coming to rest close to a stair's edge, and not square to it, one foot may be out over it where no way along itself
			// leads onto the actor's step: it went to the one below, and the body sank after it. The whole stance moves onto the
			// step then, the shortest way both feet fit, the body with them; a stance wider than the step is drawn in a little.
			// Worked out once for where the actor stands: how far each foot goes
			void onto_own(const quat &to_yaw, v3 out[2])
			{
				out[0] = out[1] = v3();
				if (!resting || !has_own || !s.foot[0].has_home || !s.foot[1].has_home)
				{
					s.onto_known = false;
					return;
				}
				const v3 place = root + ahead;
				if (!s.onto_known || std::hypot(place.x - s.onto_at[0], place.z - s.onto_at[1]) > 0.01f || std::fabs(wrap(in.yaw - s.onto_at[2])) > 0.02f)
				{
					v3 at[2], toe[2], best[2];
					for (int i = 0; i < 2; ++i)
						at[i] = place + turned(v3(s.foot[i].home), to_yaw), toe[i] = turned(v3(s.foot[i].stood), to_yaw);
					const v3 half = (at[1] - at[0]) * 0.5f, middle = (at[0] + at[1]) * 0.5f;
					// (each along itself will do, where that leaves them apart)
					v3 to[2] = { at[0], at[1] };
					bool found = slide(to[0], toe[0]) && slide(to[1], toe[1]) && std::hypot(to[1].x - to[0].x, to[1].z - to[0].z) > 1.4f * std::hypot(half.x, half.z);
					for (const float wide : { 1.0f, 0.8f, 0.6f, 0.45f })
						for (const bool barely : { false, true })
							for (int ring = 0; ring <= 15 && !found; ++ring)
								for (int k = 0; k < (ring == 0 ? 1 : 24) && !found; ++k)
								{
									const float a = float(k) * (kPi / 12.0f), r_ = float(ring) / 15.0f * kOnto * z;
									const v3 c = middle + v3(std::cos(a) * r_, 0, std::sin(a) * r_), p = c - half * wide, q = c + half * wide;
									if (fits(p, toe[0], barely) && fits(q, toe[1], barely))
										best[0] = p - at[0], best[1] = q - at[1], found = true;
								}
					for (int i = 0; i < 2; ++i)
						s.onto[i][0] = best[i].x, s.onto[i][1] = best[i].z;
					s.onto_at[0] = place.x, s.onto_at[1] = place.z, s.onto_at[2] = in.yaw;
					s.onto_known = true;
				}
				for (int i = 0; i < 2; ++i)
					out[i] = v3(s.onto[i][0], 0, s.onto[i][1]);
			}

			// A foot placed across a stair's edge: moved along itself to where heel and toe are on one step
			void one_step(v3 &at, const v3 &toe) const
			{
				const float reach = std::hypot(toe.x, toe.z);
				if (in.ground == nullptr || reach < 1e-4f)
					return;
				const v3 way(toe.x / reach, 0, toe.z / reach);
				const float back = -0.05f * z, front = std::max(0.05f * z, reach * 1.3f);
				const auto even = [&](float d) {
					float a = 0, b = 0;
					v3 na, nb, h = at + way * (d + back), f = at + way * (d + front);
					h.y = f.y = root.y;
					return floor_at(in.ground, h, a, na) && floor_at(in.ground, f, b, nb) && (std::fabs(a - b) < kStepEdge * z || na.y > -0.9994f || nb.y > -0.9994f);
				};
				// (coming to rest: the step the actor itself stands on, when a foot fits there. The nearest may be the one below, and
				// the whole body would sink after it)
				if (resting && has_own)
				{
					// (moved there with the whole stance: as it is)
					if (std::fabs(s.onto[0][0]) + std::fabs(s.onto[0][1]) + std::fabs(s.onto[1][0]) + std::fabs(s.onto[1][1]) > 0.0f && fits(at, toe, true))
						return;
					if (slide(at, toe))
						return;
				}
				if (even(0))
					return;
				for (int k = 1; k <= 15; ++k)
					for (const float d : { float(k) / 15.0f * kStepSlide * z, float(-k) / 15.0f * kStepSlide * z })
						if (even(d))
						{
							at = at + way * d;
							return;
						}
			}

			void feet()
			{
				const float moving = std::clamp(in.moving, 0.0f, 1.0f);
				const bool going = dot(vel, vel) > 0.0025f;
				if (going)
					unit(vel).to(s.way), s.has_way = true;
				const v3 way = s.has_way ? v3(s.way) : fwd;
				bool wanted = o.feet && in.feet && in.ground != nullptr;
				struct goal
				{
					v3 at, toe, ankle0, normal;
					quat keep, own;
					float lift = 0, uneven = 0, under = 0; // (under: the floor below it)
				} g[2];
				float hs[2] = {};
				for (int i = 0; i < 2; ++i)
				{
					const leg &l = r.b.legs[i];
					g[i].ankle0 = want_ankle[i];
					g[i].toe = want_toe[i] - want_ankle[i];
					g[i].keep = want_turn[i];
					g[i].own = own_ankle[i];
					(void)l;
				}
				// the floor under each foot first: one without a floor near it leaves both feet to the game
				// (near: to the slope it stands on. In a fight's wide stance on a steep hill a foot is further than that from
				// where level ground would be; off the floor, in the air or on a lift, it's the level that counts)
				if (wanted)
				{
					float under = 0, slope[2] = {};
					v3 m;
					if (floor_at(in.ground, root, under, m) && std::fabs(under + root.y) < kGroundApart)
						slope[0] = -m.x / m.y, slope[1] = -m.z / m.y; // (how much further down, y, a yalm along x and z is)
					for (int i = 0; i < 2; ++i)
					{
						float up;
						v3 n, p = g[i].ankle0;
						const float down = slope[0] * (p.x - root.x) + slope[1] * (p.z - root.z);
						p.y = root.y + down;
						if (!floor_at(in.ground, p, up, n) || std::fabs(up + root.y + down) > kGroundApart * std::max(1.0f, z))
							wanted = false;
						else
							g[i].under = up + root.y;
					}
				}
				// (at the start the feet are where they're going to be: nothing to fade from)
				if (s.feet_share < 0.0f)
					s.feet_share = wanted ? 1.0f : 0.0f, s.went = moving > 0.0f ? kTap : 0.0f; // (seen first on its way: no telling since when)
				s.feet_share = std::clamp(s.feet_share + (wanted ? dt : -dt) / kFeetFade, 0.0f, 1.0f);
				if (s.feet_share <= 0.0f)
				{
					for (state::planted_foot &f : s.foot)
						f = state::planted_foot(), f.stay = -1;
					s.hips = spring();
					return;
				}
				const float share = smooth(0, 1, s.feet_share);
				const float legs = std::max(moving, std::clamp(in.swing_legs, 0.0f, 1.0f));
				// (a stop's run fades away; one that doesn't is a run against a wall, whose feet are the animation's)
				s.tread = !going && moving > 1e-3f && moving >= s.moved ? s.tread + dt : 0.0f;
				s.moved = moving;
				// (by the movement where it's known: the game lets others glide on for a while after they've stopped walking)
				const bool treading = s.tread > kTread, stopping = in.paced && (in.walks == 0 || !going) && moving > 1e-3f && !treading;
				const quat from_yaw = axis(kY, -s.yaw), to_yaw = axis(kY, in.yaw);
				const float rootH = -root.y;
				const float toe_down = r.b.toe_height * r.scale[r.b.legs[0].hip][0] + 0.012f * z; // (a toe no higher than this is down)

				// how much longer the steps must be: the speed over how fast the animation's own foot goes back while down
				if (in.stride >= 0.0f)
					s.stride = in.stride;
				for (int i = 0; i < 2; ++i)
				{
					state::planted_foot &f = s.foot[i];
					const float reach = dot(g[i].ankle0 - root, way);
					const float lift = (root.y - want_toe[i].y - toe_down) / (0.06f * z);
					if (in.stride < 0.0f && f.has_reach && lift < 0.2f && moving > 0.95f && going && dt > 1e-6f)
					{
						const float back = (f.reach - reach) / dt, speed = len(vel);
						if (back > 0.3f * speed)
							s.stride += (std::clamp(speed / back - 1.0f, 0.0f, kStrideMost) - s.stride) * (1.0f - std::exp(-dt * 7.0f));
					}
					f.reach = reach;
					f.has_reach = true;
				}

				if (moving <= 1e-3f)
					s.went = 0.0f;
				else if (stopping)
					s.tap = s.went < kTap;
				else
					s.went += dt, s.tap = false;
				// turned on the spot: left where they were put down the feet would end up crossed under the body, so they step
				// round after it, the one further out first and never both at once. After a step or two they close up the same way
				// (after a run they stay: stay, below)
				const bool standing = !going && !stopping && moving <= 1e-3f && in.swing_legs <= 0.0f;
				if (dt > 1e-6f)
				{
					s.settled = standing && std::fabs(wrap(in.yaw - s.faced)) < kTurning * dt ? s.settled + dt : 0.0f;
					s.faced = in.yaw;
				}
				{
					// (whether the pose's own feet are still)
					float shift = 0.0f;
					for (int i = 0; i < 2; ++i)
					{
						const v3 h = turned(g[i].ankle0 - root, axis(kY, -s.yaw));
						shift = std::max(shift, std::hypot(h.x - s.foot[i].home[0], h.z - s.foot[i].home[2]));
					}
					if (dt > 1e-6f)
						s.posed = shift < kArrived * z * dt;
				}
				v3 onto[2];
				onto_own(to_yaw, onto);
				const bool shifted = std::fabs(onto[0].x) + std::fabs(onto[0].z) + std::fabs(onto[1].x) + std::fabs(onto[1].z) > 0.0f;
				if ((standing || (stopping && s.tap)) && s.foot[0].planted && s.foot[1].planted && s.foot[0].step <= 0.0f && s.foot[1].step <= 0.0f)
				{
					state::planted_foot *next = nullptr;
					float most = 0.0f;
					for (state::planted_foot &f : s.foot)
					{
						const float out = std::hypot(f.off[0], f.off[2]), round = std::fabs(wrap(in.yaw - f.yaw));
						// (the pose itself has taken another stance, a fight's say: into it, once it's nearly there)
						const float other = std::hypot(f.home[0] - f.put[0], f.home[2] - f.put[2]);
						const bool taken = f.has_home && other > (s.posed ? kTurnedOff : kNewStance) * z;
						const bool steps = out > kHoldLoose * std::max(z, 0.6f) || (out > kTurnedOff * z && (s.tap || taken || shifted || round > (s.settled >= kTurnOver ? kTurnedRest : kTurnedMost)));
						// (one still gliding in from its last step has yet to arrive)
						if (steps && out > most && f.off[0] * f.off_v[0] + f.off[2] * f.off_v[2] > -kArrived * z * out)
							next = &f, most = out;
					}
					if (next != nullptr)
						next->step = 1.0f, next->hop = std::min(0.05f * z, most * 0.3f);
				}

				for (int i = 0; i < 2; ++i)
				{
					state::planted_foot &f = s.foot[i];
					goal &w = g[i];
					// (the foot as it'll stand, not as the run still has it)
					const v3 foot = resting && f.has_home ? turned(v3(f.stood), to_yaw) : w.toe;
					w.lift = std::clamp((root.y - want_toe[i].y - toe_down) / (0.06f * z), 0.0f, 1.0f) * legs;
					w.at = w.ankle0 + way * (dot(w.ankle0 - root, way) * s.stride * moving);
					if (moving <= 1e-3f && in.swing <= 0.0f)
						turned(w.ankle0 - root, from_yaw).to(f.home), turned(w.toe, from_yaw).to(f.stood), f.has_home = true;
					bool planted = w.lift < 0.5f;
					v3 off(f.off), off_v(f.off_v), lock(f.lock);
					// (the body still coming, the feet land where it'll stand, and it comes over them)
					if (resting)
						w.at = w.at + ahead;
					if (resting != s.resting && !f.planted)
						off = off - ahead * (resting ? 1.0f : -1.0f);
					if (!stopping)
						f.stay = -1;
					else if (f.stay < 0)
					{
						// a stop: each foot decides once. Down and near its place, it stays; else straight there
						float far = 9.0f;
						if (f.planted && f.has_home)
						{
							v3 d = lock - (turned(v3(f.home), to_yaw) + root + ahead + onto[i]);
							d.y = 0;
							far = len(d);
						}
						// (the stance moved onto the step: near its new place only, or the other would come down on it)
						f.stay = f.planted && far < (shifted ? 0.4f : 1.0f) * kStopStay * z && !(resting && !fits(lock, foot, true)) ? 1 : 0;
						if (f.planted && f.stay == 0)
							f.step = 1.0f, f.hop = std::min(0.05f * z, far * 0.15f);
					}
					if (stopping)
						planted = f.stay == 1;
					else if (treading)
						planted = false;
					// (onto one step of a stair: over a few frames, never in one)
					v3 slip(f.slip), aim;
					if (moving < 1.0f)
					{
						v3 on = w.at + onto[i];
						one_step(on, foot);
						aim = (on - w.at) * (resting ? 1.0f : smooth(0, 1, 1.0f - moving));
					}
					slip = slip + (aim - slip) * (1.0f - std::exp(-dt * 12.0f));
					slip.to(f.slip);
					w.at = w.at + slip;
					v3 give = v3(f.give) * std::exp(-dt * 14.0f);
					if (planted && !f.planted)
					{
						lock = w.at + off;
						lock.y = 0;
						const v3 here = lock;
						one_step(lock, foot);
						give = here - lock;
					}
					const v3 was = off;
					const auto ease = [&] { // (lets go with the speed it has, and settles)
						for (int k = 0; k < t.n; ++k)
						{
							off_v = (off_v + off * (-324.0f * t.h)) * std::exp(-36.0f * t.h);
							off = off + off_v * t.h;
						}
					};
					if (planted && f.step <= 0.0f)
					{
						off = v3(lock.x + give.x - w.at.x, 0, lock.z + give.z - w.at.z);
						if (!stopping && !standing && len(off) > kHoldLoose * std::max(z, 0.6f)) // (a small body covers as much ground a step)
							f.step = 1.0f, f.hop = 0.05f * z;
					}
					else
						ease();
					if (f.step > 0.0f)
					{
						f.step = std::max(0.0f, f.step - dt * kStepRate);
						// (a long one goes on till it's there: a foot left short would have to step again)
						if (f.step <= 0.0f && (standing || (resting && s.tap)) && len(off) > kShort * z)
							f.step = 1e-3f;
						lock = w.at + off;
						// (landed: onto one step of a stair for good, eased over the next frames)
						if (f.step <= 0.0f && resting)
						{
							const v3 here = lock;
							one_step(lock, foot);
							give = give + here - lock;
						}
					}
					if (planted && f.step <= 0.0f && dt > 1e-6f)
					{
						off_v = (off - was) * (1.0f / dt);
						const float v = len(off_v);
						if (v > 5.0f)
							off_v = off_v * (5.0f / v);
					}
					give.to(f.give);
					if (!planted || !f.planted || f.step > 0.0f)
						f.yaw = in.yaw, std::memcpy(f.put, f.home, sizeof(f.put));
					f.planted = planted;
					w.at.x += off.x;
					w.at.z += off.z;
					// the ground under it: on a slope at its middle, on steps the higher of heel and toe (and of what comes)
					const auto up_at = [&](float d, float &up, v3 &n) {
						v3 p = w.at + w.toe * d;
						p.y = root.y;
						// (a top beside it, or a drop, that it doesn't stand on: the floor its ankle is over)
						if (!floor_at(in.ground, p, up, n))
							up = rootH, n = kUp;
						else if (std::fabs(up - rootH - w.under) > kGroundApart * std::max(1.0f, z))
							up = rootH + w.under, n = kUp;
					};
					float a, c, m;
					v3 n, unused;
					up_at(0, a, n);
					const float lean_of = std::acos(std::clamp(-n.y, 0.0f, 1.0f)) / kDeg;
					// (a level spot among rocks is still rough ground: soon noticed, slowly forgotten)
					const float rough = std::clamp(lean_of * 2.0f - 1.0f, 0.0f, 1.0f);
					f.uneven = f.has_ground ? f.uneven + (rough - f.uneven) * (1.0f - std::exp(-dt * (rough > f.uneven ? 45.0f : 0.5f))) : rough;
					w.uneven = f.uneven;
					up_at(1.2f, c, unused);
					up_at(0.5f, m, unused);
					float h = std::max(a, c) + (m - std::max(a, c)) * w.uneven;
					if (!planted && going)
					{
						up_at(1.8f + (1.2f - 1.8f) * w.uneven, c, unused);
						h = std::max(h, c);
					}
					if (!f.has_ground)
						f.ground = h, f.has_ground = true, kUp.to(f.normal);
					f.ground += (h - f.ground) * (1.0f - std::exp(-dt * (planted && std::fabs(h - f.ground) < 0.07f * z ? 45.0f : 22.0f)));
					v3 normal(f.normal);
					normal = unit(normal + (n - normal) * (1.0f - std::exp(-dt * 18.0f)));
					normal.to(f.normal);
					w.normal = normal;
					// (a step begun in the middle of another goes on from the height it has)
					float hop = f.step > 0.0f ? std::sin(kPi * f.step) * f.hop : 0.0f;
					if (hop < f.height)
						hop = std::max(hop, f.height - 0.6f * z * dt);
					f.height = hop;
					w.at.y = -(f.ground + root.y - w.ankle0.y + hop);
					hs[i] = f.ground - rootH;
					// (coming to rest with the foot bound for the actor's step: the body goes to that height at once)
					if (resting && has_own && !astray(w.ankle0 + ahead + aim))
						hs[i] = own - rootH;
					floor[i] = f.ground;
					off.to(f.off), off_v.to(f.off_v), lock.to(f.lock);
				}
				has_floor = true;
				s.resting = resting;

				// the hips down so that both feet reach
				const float lo = std::min(hs[0], hs[1]), hi = std::max(hs[0], hs[1]);
				float hips = lo + (hi - lo) * 0.5f * std::max(moving, in.fighting ? 0.9f : 0.0f);
				// (steep ground, past what the demo had: further down for a planted foot its leg can't reach, by what the
				// ground adds only, as at the end of a step on level ground the leg is stretched too)
				float quick = 9.0f; // (standing, the hips are down by when a small step lands)
				for (int i = 0; i < 2; ++i)
				{
					const leg &l = r.b.legs[i];
					const float steep = smooth(kSteep, kSteepest, std::acos(std::clamp(-g[i].normal.y, 0.0f, 1.0f)));
					if (!s.foot[i].planted || steep <= 0.0f)
						continue;
					if (!going)
						quick = std::max(quick, 9.0f + 11.0f * steep);
					const v3 to = g[i].at - r.P[l.hip];
					const float has = l.reach > 0.0f ? l.reach * l.length * r.scale[l.hip][0] : len(g[i].ankle0 - r.P[l.hip]);
					const float down = std::sqrt(std::max(0.0f, has * has - to.x * to.x - to.z * to.z));
					const float drop = std::max(0.0f, to.y - down) - std::max(0.0f, to.y + hs[i] - down);
					// (going uphill the foot left behind lifts its heel instead: lower hips would cramp the leg in front)
					const float front = 1.0f - moving * (1.0f - smooth(-0.1f * z, 0.1f * z, dot(g[i].at - root, way)));
					if (drop > 0.0f)
						hips = std::min(hips, hips + (std::max(lo, -drop) - hips) * (1.0f - g[i].lift) * steep * front);
				}
				if (resting)
					quick = std::max(quick, 16.0f);
				const float dy = pull(s.hips, std::clamp(hips, kHipsDown * z, kHipsUp * z), quick, t);
				r.move(kHips, kUp * (dy * share));
				// (the feet moved onto its step, the body stands over them)
				if (resting)
					r.move(kHips, (v3(s.foot[0].slip) + v3(s.foot[1].slip)) * (0.5f * share));

				for (int i = 0; i < 2; ++i)
				{
					const leg &l = r.b.legs[i];
					const goal &w = g[i];
					const v3 at = share < 1.0f ? mix(r.P[l.ankle], w.at, share) : w.at;
					// the leg: each hinge's own bend, and as much more in both as the reach needs
					float own[2] = {};
					v3 arm[3];
					quat rest[2];
					for (int k = 0; k <= l.knees; ++k)
					{
						const uint32_t b = k < l.knees ? l.knee[k] : l.ankle;
						arm[k] = turned(r.P[b] - r.P[r.sk.parent[b]], inverse(r.R[r.sk.parent[b]]));
						if (k < l.knees)
							own[k] = r.flex(b), rest[k] = r.rest(b);
					}
					// (never quite straight, never past what the race's own motions do; the game's own bend where the feet are let go)
					const auto bend = [&](int k, float more) {
						const float lo = std::min(l.least[k], own[k]), hi = std::max(l.most[k], own[k]);
						return std::clamp(own[k] + more, lo + (l.least[k] - lo) * share, hi + (l.most[k] - hi) * share);
					};
					const auto size = [&](float more) {
						quat q;
						v3 p;
						for (int k = 0; k < l.knees; ++k)
						{
							p = p + turned(arm[k], q);
							q = q * axis(v3(0, 0, -1), bend(k, more)) * rest[k];
						}
						return len(p + turned(arm[l.knees], q));
					};
					const v3 hip = r.P[l.hip], to = at - hip;
					// (by halving: near straight the length has its peak just inside the knees' limit, and a quicker search
					// falls to the wrong side of it)
					float far_to = len(to);
					if (l.reach > 0.0f)
					{
						// past what the pose itself reaches the leg gives way softly: pulled straight at once, its knee
						// locks for some frames and then snaps back, which shakes (long legs most)
						const float has = len(r.P[l.ankle] - hip), end = std::max(l.reach * l.length * r.scale[l.hip][0], has + 0.004f * z);
						if (far_to > has)
							far_to = has + (end - has) * (1.0f - std::exp(-(far_to - has) / (end - has)));
					}
					float a = -3.0f, c = 3.0f, at_a = size(a), at_c = size(c);
					const float d = std::clamp(far_to, at_c, at_a);
					for (int k = 0; k < 9; ++k)
					{
						const float m = (a + c) * 0.5f, at_m = size(m);
						if (at_m > d)
							a = m, at_a = at_m;
						else
							c = m, at_c = at_m;
					}
					// (the last two thirds of a degree as a straight line)
					const float more = at_a - at_c > 1e-7f ? a + (c - a) * std::clamp((at_a - d) / (at_a - at_c), 0.0f, 1.0f) : (a + c) * 0.5f;
					for (int k = 0; k < l.knees; ++k)
						r.set_local(l.knee[k], r.bent(l.knee[k], bend(k, more)));
					const quat swing = arc(r.P[l.ankle] - hip, to);
					const float far = angle_between(swing, quat());
					r.turn(l.hip, far > kHipSwing ? slerp(quat(), swing, kHipSwing / far) : swing);
					// the foot flat on the ground, as far as the ankle goes from the game's own
					const quat flat = slerp(quat(), arc(kUp, w.normal), 0.65f * (1.0f - w.lift)) * w.keep;
					const quat local = unit(inverse(r.R[r.sk.parent[l.ankle]]) * flat);
					const float off = angle_between(w.own, local), most = kAnkleFlat + (kAnkleUneven - kAnkleFlat) * smooth(0, 0.85f, w.uneven);
					quat q = off > most ? slerp(w.own, local, most / off) : local;
					if (share < 1.0f)
						q = slerp(w.own, q, share);
					r.set_local(l.ankle, q);
				}
			}

			// The swing goes where what's fought stands, and the eyes stay on it; walking, the eyes lead
			void look()
			{
				const quat lean_back = tilted ? slerp(quat(), inverse(tilt), 0.6f) : quat();
				const uint32_t chest = r.b.chest, neck = r.b.neck, head = r.b.head;
				const v3 target(in.target);
				const bool fight = in.fighting && in.look;
				if (fight && o.body && in.swing > 0.0f)
				{
					// its middle against the height a swing comes in at
					const float up = root.y - target.y - 0.75f - 1.05f * z;
					const float pitch = std::clamp(std::atan2(up, 1.4f), -0.35f, 0.35f);
					r.turn(chest, axis(side, -pitch * 0.75f * std::min(1.0f, in.swing) * std::clamp(in.body, 0.0f, 1.0f)));
				}
				float ya = 0, pi = 0;
				const auto yaw_of = [](const v3 &d) { return std::atan2(-d.z, d.x); };
				const auto up_of = [](const v3 &d) { return std::atan2(-d.y, std::hypot(d.x, d.z)); };
				if (o.head && in.look)
				{
					// (from where the pose looks already: the game's own look is in it)
					const v3 now = turned(v3(r.b.face), r.R[head]), to = unit(target - r.P[head]);
					ya = wrap(yaw_of(to) - yaw_of(now));
					pi = up_of(to) - up_of(now);
					// what goes round behind is followed on the side the head is on already
					if (std::fabs(ya) > 120.0f * kDeg && std::fabs(s.head_yaw.x) > 0.2f && ya * s.head_yaw.x < 0)
						ya = -ya;
					if (fight)
						ya = std::clamp(ya, -0.95f, 0.95f) * 0.85f, pi = std::clamp(pi, -0.5f, 0.5f) * 0.7f;
				}
				else if (o.head)
					ya = wrap(in.yaw - yaw);
				if (!fight)
					ya = std::clamp(ya, -88.0f * kDeg, 88.0f * kDeg), pi = std::clamp(pi, -32.0f * kDeg, 38.0f * kDeg);
				ya = pull(s.head_yaw, ya, 9.0f, t);
				pi = pull(s.head_pitch, pi, 9.0f, t);
				if (!o.head)
					return;
				const auto part = [&](uint32_t b, float share, float before) {
					const v3 about = before > 0.0f ? turned(side, axis(kY, ya * before)) : side;
					r.turn(b, axis(about, -pi * share) * axis(kY, ya * share));
				};
				if (fight)
				{
					part(neck, 0.4f, 0.0f);
					part(head, 0.6f, 0.0f);
					return;
				}
				part(chest, 0.22f, 0.22f);
				part(neck, 0.33f, 0.55f);
				part(head, 0.45f, 1.0f);
				if (tilted)
					r.turn(head, lean_back); // (the head stays level)
			}

			// The tail, the flaps, the hair: carried along with the body, they feel its pushes and turns and settle
			void loose()
			{
				if (!o.loose)
				{
					s.has_tips = false;
					return;
				}
				const v3 now = r.P[0];
				const bool first = !s.has_tips;
				if (!first)
				{
					const v3 was(s.was);
					const quat ride = axis(kY, wrap(s.yaw - s.was_yaw) * 0.72f);
					for (uint32_t c = 0; c < r.b.chain_count; ++c)
						for (uint32_t j = 0; j < r.b.chains[c].count; ++j)
						{
							state::tip &tip = s.tips[c][j];
							(turned(v3(tip.p) - was, ride) + now).to(tip.p);
							turned(v3(tip.v), ride).to(tip.v);
						}
				}
				now.to(s.was);
				s.was_yaw = s.yaw;
				s.has_tips = true;
				struct capsule
				{
					v3 a, b;
					float radius;
				} legs[4];
				for (int i = 0; i < 2; ++i)
				{
					const leg &l = r.b.legs[i];
					const uint32_t knee = l.knee[l.knees - 1];
					legs[i * 2] = { r.P[l.hip], r.P[knee], 0.085f * z };
					legs[i * 2 + 1] = { r.P[knee], r.P[l.ankle], 0.06f * z };
				}
				v3 before[kMaxBones]; // (where every joint is before any of this)
				std::copy(r.P, r.P + r.n, before);
				const auto clear = [&](v3 p, float radius) { // (out of the legs)
					for (const capsule &l : legs)
					{
						const v3 way = l.b - l.a, q = l.a + way * std::clamp(dot(p - l.a, way) / std::max(1e-6f, dot(way, way)), 0.0f, 1.0f);
						const float d = len(p - q), least = l.radius + radius;
						if (d < least && d > 1e-5f)
							p = q + (p - q) * (least / d);
					}
					return p;
				};
				// one bone's spring: which way it was (rest) and is to point
				const auto swing = [&](uint32_t c, uint32_t j, v3 &from, v3 &to) {
					const chain &k = r.b.chains[c];
					const uint32_t b = k.bone[j], next = j + 1u < k.count ? k.bone[j + 1] : j + 1u == k.count && k.end != 0 ? k.end : 0;
					const v3 at = r.P[b];
					v3 goal = next != 0 ? r.P[next] : k.hang ? at + turned(v3(k.down), r.R[b]) * (k.tip * z) : at + unit(at - r.P[r.sk.parent[b]]) * (k.tip * z);
					const float length = len(goal - at);
					if (length < 1e-4f)
						return false;
					const v3 rest = goal - at;
					// a tail's bone keeps half its own way, and half follows the one before: a whip, but one that settles
					if (k.kind == part::tail && next != 0 && j + 1u < k.count)
						goal = at + unit(mix(rest, before[next] - before[b], 0.7f)) * length;
					state::tip &tip = s.tips[c][j];
					v3 p(tip.p), v(tip.v);
					if (first || len(p - goal) > 1.2f * z)
						p = goal, v = v3();
					const bool low = in.ground != nullptr && root.y - at.y < 0.6f * z + length;
					for (int n = 0; n < t.n; ++n)
					{
						const v3 old = p;
						v3 pulled = (goal - p) * k.stiff;
						pulled.y += k.gravity * (k.kind == part::cloth ? 0.35f : 1.0f);
						v = (v + pulled * t.h - push * (t.h * k.push)) * std::exp(-t.h * k.drag);
						p = p + v * t.h;
						for (int turn = 0; turn < 2; ++turn)
						{
							if (k.kind == part::cloth || (k.kind == part::tail && j > 3))
								p = clear(p, k.radius * z);
							float up;
							v3 normal;
							if (low && floor_at(in.ground, p, up, normal))
								p.y = std::min(p.y, -up - k.radius * z);
							p = at + unit(p - at) * length;
						}
						const quat q = arc(rest, p - at);
						const float far = angle_between(q, quat()), most = k.limit_deg * kDeg;
						if (far > most)
							p = at + turned(rest, slerp(quat(), q, most / far));
						const v3 gone = p - old;
						if (len(gone) > k.fastest * z * t.h)
							p = at + unit(old + unit(gone) * (k.fastest * z * t.h) - at) * length;
						v = (p - old) * (1.0f / t.h);
						const float speed = len(v);
						if (speed > 5.0f)
							v = v * (5.0f / speed);
					}
					p.to(tip.p), v.to(tip.v);
					from = rest, to = p - at;
					return !first;
				};
				// a skirt's flaps first, together: each shares its swing with those beside it
				v3 from[12], to[12], apart[12];
				bool swung[12] = {};
				for (uint32_t c = 0; c < r.b.chain_count; ++c)
					if (r.b.chains[c].share > 0.0f && swing(c, 0, from[c], to[c]))
						swung[c] = true, apart[c] = unit(to[c]) - unit(from[c]);
				for (uint32_t c = 0; c < r.b.chain_count; ++c)
				{
					const chain &k = r.b.chains[c];
					if (swung[c])
					{
						const v3 at = r.P[k.bone[0]];
						const float length = len(from[c]);
						v3 way = unit(from[c]) + mix(apart[c], (apart[k.beside[0]] + apart[k.beside[1]]) * 0.5f, k.share);
						for (int n = 0; n < 2; ++n)
							way = clear(at + unit(way) * length, k.radius * z) - at;
						r.turn(k.bone[0], arc(from[c], way));
					}
					for (uint32_t j = k.share > 0.0f ? 1 : 0; j < k.count; ++j)
						if (swing(c, j, from[c], to[c]))
							r.turn(k.bone[j], arc(from[c], to[c]));
				}
			}

			// The animation's own feet, before anything but the turn is changed
			v3 want_ankle[2], want_toe[2];
			quat want_turn[2], own_ankle[2];
			void keep_feet()
			{
				for (int i = 0; i < 2; ++i)
				{
					const leg &l = r.b.legs[i];
					want_ankle[i] = r.P[l.ankle];
					want_toe[i] = r.P[l.toe];
					want_turn[i] = r.R[l.ankle];
					own_ankle[i] = unit(inverse(r.R[r.sk.parent[l.ankle]]) * r.R[l.ankle]);
				}
			}
		};

		bool sound(const input &in)
		{
			float sum = in.yaw + in.moving + in.swing + in.swing_legs + in.stride + in.body + in.weight + float(in.dt);
			for (int i = 0; i < 3; ++i)
				sum += in.root[i] + in.velocity[i] + (in.look ? in.target[i] : 0.0f);
			for (uint32_t i = 0; i < in.sk->bones; ++i)
				for (int k = 0; k < 12; ++k)
					sum += in.pose[i].m[k] * 1e-6f;
			return std::isfinite(sum);
		}
	}

	bool carry(const skeleton &sk, bone *bones, uint32_t top, const bone &to)
	{
		const bone from = bones[top];
		float size[3], other[3];
		for (int r = 0; r < 3; ++r)
		{
			size[r] = len(v3(&from.m[r * 3])), other[r] = len(v3(&to.m[r * 3]));
			if (!(size[r] > 1e-5f) || !(other[r] > 1e-5f))
				return false;
		}
		// (its axes are square to each other: a point's place along them, then along the new ones)
		bone now = to;
		for (int k = 0; k < 9; ++k)
			now.m[k] *= size[k / 3] / other[k / 3];
		const auto along = [&](const float *p, float *q) {
			float a[3];
			for (int r = 0; r < 3; ++r)
				a[r] = (p[0] * from.m[r * 3] + p[1] * from.m[r * 3 + 1] + p[2] * from.m[r * 3 + 2]) / (size[r] * size[r]);
			for (int c = 0; c < 3; ++c)
				q[c] = a[0] * now.m[c] + a[1] * now.m[3 + c] + a[2] * now.m[6 + c];
		};
		bool with[kMaxBones] = {};
		with[top] = true;
		for (uint32_t i = top + 1; i < sk.bones; ++i)
			if (with[i] = sk.parent[i] >= top && with[sk.parent[i]]; with[i])
			{
				bone &b = bones[i];
				for (int r = 0; r < 3; ++r)
				{
					const float row[3] = { b.m[r * 3], b.m[r * 3 + 1], b.m[r * 3 + 2] };
					along(row, &b.m[r * 3]);
				}
				const float d[3] = { b.m[9] - from.m[9], b.m[10] - from.m[10], b.m[11] - from.m[11] };
				along(d, &b.m[9]);
				for (int c = 0; c < 3; ++c)
					b.m[9 + c] += now.m[9 + c];
			}
		bones[top] = now;
		return true;
	}

	bool adjust(state &s, const input &given, const options &o, bone *out)
	{
		const uint32_t n = given.sk->bones;
		std::memcpy(out, given.pose, n * sizeof(bone));
		if (given.weight <= 0.0f || n == 0 || n > kMaxBones || given.dt < 0.0 || !sound(given))
		{
			s.started = false;
			return false;
		}
		// (stood at the height of the next step already: all of it worked out from the one under it)
		input in = given;
		const float perch = o.feet && in.feet ? perch_of(in, s.started && s.perch != 0.0f && in.dt <= kLongGap) : 0.0f;
		in.root[1] += perch;
		rig r(*in.sk, *in.b);
		for (uint32_t i = 0; i < n; ++i)
		{
			float rows[9];
			bool none = false;
			for (int k = 0; k < 3; ++k)
			{
				const float *m = &in.pose[i].m[k * 3];
				const float l = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
				none = none || l < 1e-5f;
				r.scale[i][k] = l < 1e-5f ? 0.0f : l;
				for (int c = 0; c < 3; ++c)
					rows[k * 3 + c] = l < 1e-5f ? 0.0f : m[c] / l;
			}
			// (a bone the game has shrunk to nothing, as hair and ears under a hat: it has no turn of its own and goes with
			// its parent. A whole body shrunk is left alone)
			if (none && i <= kTorso)
			{
				s.started = false;
				return false;
			}
			r.R[i] = none ? r.R[r.sk.parent[i]] : from_rows(rows);
			r.P[i] = v3(&in.pose[i].m[9]);
			r.P[i].y += perch;
			r.last[i] = uint8_t(i);
		}
		for (uint32_t i = n - 1; i > 0; --i)
			r.last[r.sk.parent[i]] = std::max(r.last[r.sk.parent[i]], r.last[i]);

		const bool begun = !s.started || in.dt > kLongGap || std::hypot(in.root[0] - s.root[0], in.root[1] - s.root[1], in.root[2] - s.root[2]) > kJump;
		if (begun)
		{
			s = state();
			s.started = true;
			s.yaw = in.yaw;
			s.calm = 1.0f;
			s.stride = 0.25f;
			s.feet_share = -1.0f;
			for (state::planted_foot &f : s.foot)
				f.stay = -1;
		}
		const bool was_paced = s.paced;
		// (its speed when that's first known is no change of speed to lean into)
		if (begun || (in.paced && !s.paced))
			std::memcpy(s.speed, in.velocity, sizeof(s.speed));
		s.paced = in.paced;
		const float root_was = s.root[1], place_was[2] = { s.root[0], s.root[2] };
		v3 to_rest;
		const bool resting = o.weight && (in.walks == 0 || (in.walks < 0 && std::hypot(in.velocity[0], in.velocity[2]) < 0.05f));
		std::memcpy(s.root, in.root, sizeof(s.root));

		// (legs shrunk to nothing have no feet to plant; the body's size from the torso then)
		bool legs = true;
		for (const leg &l : in.b->legs)
			for (uint32_t i = l.toe; i > kTorso; i = in.sk->parent[i])
				legs = legs && r.scale[i][0] > 0.0f && r.scale[i][1] > 0.0f && r.scale[i][2] > 0.0f;
		const float z = in.b->legs[0].length * r.scale[legs ? in.b->legs[0].hip : kTorso][0] / kMithraLeg;
		input lifted = in;
		lifted.feet = in.feet && legs;
		{
			const float speed = std::hypot(in.velocity[0], in.velocity[2]), dt = float(in.dt);
			if (speed > 0.05f)
				v3(in.velocity[0] / speed, 0, in.velocity[2] / speed).to(s.way), s.has_way = true;
			float floor_y = 0, to = 0;
			v3 normal;
			const bool on = o.feet && lifted.feet && in.ground != nullptr && floor_at(in.ground, v3(in.root), floor_y, normal) && std::fabs(floor_y + in.root[1]) < kRideFloor;
			s.on_floor = on ? s.on_floor + dt : 0.0f;
			if (on && (begun || s.on_floor > kRideAfter))
				to = resting || (in.paced && speed < 0.05f) ? 0.0f : ride_of(in, s.has_way ? v3(s.way) : turned(v3(1, 0, 0), axis(kY, in.yaw)));
			// (the body goes up and down with its height along the steps, as fast as a stair at that speed takes it; whatever that
			// height jumps by beyond it, the way turning, a narrow step, a stop, it makes up over the next tenths instead. Off the
			// floor, on a lift or in the air, it goes with the root)
			const float height = to - in.root[1];
			if (on && !begun)
			{
				const float went = height - s.rode, most = (speed * 0.7f + 0.1f) * dt;
				s.give_up = std::fabs(went) < kPerchMost + kRideMost ? (s.give_up - (went - std::clamp(went, -most, most))) * std::exp(-dt * 11.0f) : 0.0f;
				to += s.give_up;
			}
			else if (!begun)
			{
				const float from = s.ride + perch - s.perch; // (where it was, whichever step it's reckoned from)
				to = from + (to - from) * (1.0f - std::exp(-dt * 12.0f));
				s.give_up = to;
			}
			else
				s.give_up = 0.0f;
			s.rode = height;
			s.perch = perch;
			s.ride = to;
			lifted.root[1] -= s.ride;
			for (uint32_t i = 0; i < n; ++i)
				r.P[i].y -= s.ride;

			// The body's own weight
			if (begun || (in.paced && !was_paced)) // (seen first on its way: at its speed already, and as far behind)
			{
				const bool guess = !in.paced && in.walks == 1;
				s.pace[0] = guess ? kRunPace * std::cos(in.yaw) : in.velocity[0];
				s.pace[1] = guess ? -kRunPace * std::sin(in.yaw) : in.velocity[2];
				for (int c = 0; c < 2; ++c)
					s.drift[c] = -2.0f * kBehind / kFollow * s.pace[c];
			}
			const steps t(dt);
			if (o.weight && !begun && t.n > 0)
				for (int c = 0; c < 2; ++c)
				{
					const float goes = (in.root[c * 2] - place_was[c]) / dt; // (the actor's own, this frame)
					for (int k = 0; k < t.n; ++k)
					{
						s.pace[c] += (-kFollow * kFollow * s.drift[c] + 2.0f * kFollow * ((1.0f - kBehind) * goes - s.pace[c])) * t.h;
						s.drift[c] += (s.pace[c] - goes) * t.h;
					}
				}
			const float far = std::hypot(s.drift[0], s.drift[1]), share = o.weight ? std::clamp(in.body, 0.0f, 1.0f) * (far > kDriftMost ? kDriftMost / far : 1.0f) : 0.0f;
			v3 off(s.drift[0] * share, 0, s.drift[1] * share);
			// (on a slope, as high as the ground is there)
			float y = 0, hill[2] = {};
			v3 m;
			if (o.weight && in.ground != nullptr && lifted.feet && floor_at(in.ground, v3(in.root), y, m) && std::fabs(y + in.root[1]) < kGroundApart)
				hill[0] = -m.x / m.y, hill[1] = -m.z / m.y;
			for (int c = 0; c < 2; ++c)
				s.hill[c] = begun ? hill[c] : s.hill[c] + (hill[c] - s.hill[c]) * (1.0f - std::exp(-dt * 12.0f));
			off.y = s.hill[0] * off.x + s.hill[1] * off.z;
			if (o.weight)
			{
				for (uint32_t i = 0; i < n; ++i)
					r.P[i] = r.P[i] + off;
				for (int c = 0; c < 3; ++c)
					lifted.root[c] += c == 0 ? off.x : c == 1 ? off.y : off.z;
				lifted.velocity[0] = in.velocity[0] + (s.pace[0] - in.velocity[0]) * std::clamp(in.body, 0.0f, 1.0f);
				lifted.velocity[2] = in.velocity[2] + (s.pace[1] - in.velocity[2]) * std::clamp(in.body, 0.0f, 1.0f);
			}
			to_rest = off * -1.0f;
		}

		solve w(s, lifted, o, r, z);
		w.ahead = v3(to_rest.x, 0, to_rest.z);
		w.resting = resting;
		if (resting && in.ground != nullptr)
		{
			v3 m;
			w.has_own = floor_at(in.ground, v3(in.root), w.own, m) && m.y < -0.9994f && std::fabs(w.own + in.root[1]) < kGroundApart;
		}
		w.ease_turn();
		w.keep_feet();
		w.lean();
		w.feet();
		w.look();
		w.loose();

		// What isn't in use, a gun in a sword fight, the game puts away a little under the ground, on bones of its own
		// that hang from the torso: on a hillside it would show, so it's shrunk to nothing there
		float whole[kMaxBones];
		bool body[kMaxBones] = {}, item[kMaxBones] = {};
		for (uint32_t k = kItemFirst; k <= kItemLast; ++k)
			if (in.sk->slot[k] > 0)
				item[in.sk->slot[k]] = true;
		for (const leg &l : in.b->legs)
			body[l.hip] = true;
		body[in.b->chest] = true;
		for (uint32_t k = 0; k < in.b->chain_count; ++k)
			body[in.b->chains[k].bone[0]] = true;
		for (uint32_t i = 0; i < n; ++i)
		{
			const uint32_t p = in.sk->parent[i];
			item[i] = item[i] || (i > kTorso && item[p]); // (the Elvaan man's hang from the hips)
			body[i] = !item[i] && (body[i] || i <= kTorso || (p > kTorso && body[p]) || !r.under(i, kTorso));
			whole[i] = body[i] ? 1.0f : 1.0f - smooth(kPutAway, kPutAwayAll, in.pose[i].m[10] - given.root[1]);
		}

		const float weight = std::min(1.0f, in.weight);
		bone made[kMaxBones];
		float sum = 0;
		for (uint32_t i = 0; i < n; ++i)
		{
			const quat q = r.R[i];
			const float rows[9] = { 1 - 2 * (q.y * q.y + q.z * q.z), 2 * (q.x * q.y + q.z * q.w), 2 * (q.x * q.z - q.y * q.w),
				2 * (q.x * q.y - q.z * q.w), 1 - 2 * (q.x * q.x + q.z * q.z), 2 * (q.y * q.z + q.x * q.w),
				2 * (q.x * q.z + q.y * q.w), 2 * (q.y * q.z - q.x * q.w), 1 - 2 * (q.x * q.x + q.y * q.y) };
			for (int k = 0; k < 9; ++k)
				made[i].m[k] = rows[k] * r.scale[i][k / 3] * whole[i];
			r.P[i].to(&made[i].m[9]);
			if (weight < 1.0f)
				for (int k = 0; k < 12; ++k)
					made[i].m[k] = in.pose[i].m[k] + (made[i].m[k] - in.pose[i].m[k]) * weight;
			for (int k = 0; k < 12; ++k)
				sum += made[i].m[k] * 1e-6f;
		}
		if (!std::isfinite(sum))
		{
			s.started = false;
			return false;
		}
		// What the hands hold stays in them: it hangs from the torso, and the game has put it on the hand's place
		for (const uint32_t g : { kMainGrip, kOffGrip })
			for (uint32_t k = kItemFirst; k <= kItemLast; ++k)
			{
				const int16_t grip = in.sk->slot[g], what = in.sk->slot[k];
				if (grip <= 0 || what <= 0)
					continue;
				const bone &a = in.pose[grip], &b = in.pose[what];
				bool held = std::fabs(a.m[9] - b.m[9]) + std::fabs(a.m[10] - b.m[10]) + std::fabs(a.m[11] - b.m[11]) < 0.002f;
				for (int c = 0; c < 3 && held; ++c)
				{
					const v3 x(&a.m[c * 3]), y(&b.m[c * 3]);
					held = dot(x, y) > 0.9999f * len(x) * len(y);
				}
				if (held)
					carry(*in.sk, made, uint32_t(what), made[grip]);
			}
		std::memcpy(out, made, n * sizeof(bone));
		return true;
	}
}
