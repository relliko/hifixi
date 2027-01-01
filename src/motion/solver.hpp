#pragma once

// The character motion solver (docs/character-motion.md): takes a player body's bones as the game posed them and gives
// them back with the feet planted, the body leaning into its changes of speed, the head and chest turned to what it
// looks at, and the tail, flaps and hair on springs. No game or graphics code: HiFi XI calls it with its own copy of the
// bones (src/game/motionfeed), the tests with recorded poses (tests/motion_test.cpp). The rules and numbers are the
// approved demo's (research/motion-demo/index.html, Actor), distances scaled by the leg's length over the Mithra's.
//
// World space as the game's: x east, y down, z north; a bone is its rows x, y, z and its place (charframe.hpp bone). A
// body at yaw 0 looks along +x; yaw turns it about +y.

#include "../chars/charframe.hpp"
#include "bodies.hpp"

namespace hifi::motion
{
	using bone = chars::bone;

	struct surface
	{
		virtual ~surface() = default;
		// The floor at p's x and z nearest p's height: its y, and its normal (up: y negative). False: none there
		virtual bool at(const float p[3], float &y, float normal[3]) const = 0;
	};

	struct input
	{
		const skeleton *sk = nullptr;
		const body *b = nullptr;
		const bone *pose = nullptr;      // sk->bones of them, as the game posed them
		float root[3] = {};              // where the actor stands
		float yaw = 0.0f;                // which way the game turned it
		float velocity[3] = {};          // yalms a second; 0 when it stands
		bool paced = true;               // the velocity is known; false: just seen, it may be in full run (velocity 0 then)
		int walks = -1;                  // the movement playing: 1 a walk or a run, 0 a standing one; -1: by the velocity
		float moving = 0.0f;             // 0..1: how much of the pose is a walk or a run
		float swing = 0.0f;              // 0..1: how much a swing is playing
		float swing_legs = 0.0f;         // 0..1: and has the legs too
		float stride = -1.0f;            // how much longer its steps get to match its speed; below 0: measured
		bool fighting = false;
		bool feet = true;                // the feet may be planted (faded to the game's when not)
		bool look = false;               // target is what it looks at
		float target[3] = {};
		const surface *ground = nullptr; // null: the feet are the game's
		float body = 1.0f;               // 0..1: how much of the body's own turn and lean it has (none on a mount)
		float weight = 1.0f;             // 0: the game's pose; 1: all of it
		double dt = 0.0;                 // seconds since this character's last call
	};

	struct options
	{
		bool body = true, feet = true, head = true, loose = true;
		bool weight = true; // (the body carried on when the actor stops dead, and slow to start: the demo had none)
	};

	struct spring
	{
		float x = 0.0f, v = 0.0f;
	};

	// What's kept of a character between frames (all of it begins again when `started` is cleared)
	struct state
	{
		bool started = false;
		bool paced; // (input::paced, the call before)
		float root[3], yaw;
		// the body
		float speed[3], calm;
		spring lean[2], hips, head_yaw, head_pitch;
		// the feet
		struct planted_foot
		{
			float off[3], off_v[3], lock[3], home[3], normal[3];
			float ground, step, hop, reach, uneven;
			float slip[3], give[3], height; // (eased: moved onto one stair step, before and after landing; how high a step has it)
			bool planted, has_home, has_ground, has_reach;
			int8_t stay; // -1: not stopping; else whether it stays where it is
			float yaw;   // which way the body faced when it was put down
			float put[3]; // home, then
			float stood[3]; // its toe from its ankle, standing (as home: the body facing along x)
		} foot[2];
		float onto[2][2], onto_at[3]; // stopped by a stair's edge: how far each foot goes with the stance onto the actor's step (x, z); for which place and yaw
		bool onto_known;
		float feet_share, stride; // (feet_share below 0: not begun)
		float moved, tread;       // (moving, the frame before; how long it has run without getting anywhere)
		float faced, settled;     // (which way it faced, the frame before; how long it has stood without turning)
		float went;               // (how long it has been moving)
		bool posed;               // (the pose's own feet are where they were the frame before)
		bool tap;                 // (its last stop was from a step or two)
		float perch; // (stood by the game at the height of a step beside it: how far over the one under it, where it's drawn)
		float rode, give_up; // (its height along the steps, the frame before; what the body still has to make up of a jump in it)
		float ride, on_floor; // (the body off the game's height, on steps; how long the root has stood on the floor)
		float drift[2], pace[2], hill[2]; // (the body drawn off the actor's place, x and z, and its own speed; the slope it stands on)
		bool resting;                     // (coming to rest, the frame before)
		float way[3];
		bool has_way;
		// the loose parts
		struct tip
		{
			float p[3], v[3];
		} tips[12][8];
		bool has_tips;
		float was[3], was_yaw;
	};

	// Attachment slots: the grips of the main hand and the off hand, and what items hang from (kItemFirst..kItemLast)
	constexpr uint32_t kMainGrip = 0x7F, kOffGrip = 0x7E, kItemFirst = 0x70, kItemLast = 0x7D;
	// Bone `top` put where `to` is and turned as it is, its own size kept, and all that hangs from it brought along. False:
	// either is shrunk to nothing, and it's left
	bool carry(const skeleton &sk, bone *bones, uint32_t top, const bone &to);

	// in.pose corrected into out (in.sk->bones of them; not the same array). False: out is the pose as it was, bit for bit
	// (nothing to correct, a number that isn't one)
	bool adjust(state &s, const input &in, const options &o, bone *out);
}
