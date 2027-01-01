#pragma once

// The armed stance: a body standing and moving out of a fight as the game has it in one (/hifi weapon;
// docs/character-motion.md). The game's own motions, from the player's own files: a race's sets for one weapon or two
// have a stance (btl0, btl1) and the upper body of every walk and run (run1, wlk1, ...), frame for frame beside the
// unarmed ones, whose legs they share. No game or graphics code but the bones.

#include "solver.hpp"
#include <memory>
#include <string>
#include <vector>

namespace hifi::motion
{
	// One motion (type 0x2B): each bone's turn, shift from its rest and scale, `frames` intervals long
	struct clip
	{
		uint32_t frames = 0;
		std::vector<uint8_t> bones;  // (from the root on)
		std::vector<float> values;   // 10 a frame, x y z w, x y z and x y z; a bone's frames together
		explicit operator bool() const { return !bones.empty(); }
	};
	bool read_clip(const uint8_t *data, size_t size, uint32_t skeleton_bones, clip &out);

	enum class gait : uint8_t { run, walk, left, right, back, count }; // (run, wlk, mvl, mvr, mvb)

	// The weapon drawn, or put away: the game's own motion, which carries it from the hip to the hand or back by itself
	struct change
	{
		clip legs, body;
		float seconds = 0.0f;
		float taken = 0.5f; // (how far along the hand takes the weapon, or lets go of it: where the game plays its sound)
		char sound[4] = {};  // (that sound, which the weapon's own file has: "sinr", "sotr"; 0: none)
		explicit operator bool() const { return bool(legs) && bool(body) && seconds > 0.0f; }
	};
	constexpr int kChanges = 3; // (which of them goes with the weapon: its item's info byte 4)

	struct armed_set
	{
		change draw[kChanges], sheathe[kChanges]; // (its schedulers "in N" and "outN": into the stance, out of it)
		clip legs, body;                      // standing: btl0, btl1
		clip going[size_t(gait::count)];      // run1, wlk1, mvl1, mvr1, mvb1
	};
	// The set out of a motion file's bytes. False: no stance in it
	bool read_armed(const std::vector<uint8_t> &dat, uint32_t skeleton_bones, armed_set &out);
	// The file of a body's set for a weapon's type (its item's info byte 3), with a second weapon or not; 0: none
	uint32_t armed_file(const body &b, int type, bool two);

	struct armed
	{
		float amount = 0.0f;                  // 0: the pose as it is; 1: all of the armed one
		float moving = 0.0f;                  // 0 stands, 1 goes
		gait how = gait::run;
		float stand_phase = 0.0f, going_phase = 0.0f; // frames into the unarmed motions playing
		const change *doing = nullptr;        // the weapon being drawn or put away over all that,
		float done = 0.0f, doing_share = 0.0f; // how far along (0..1) and how much of it
	};
	// The bones as the game posed them unarmed, armed. root: the matrix the body was posed with (rows x, y, z, place)
	void arm(const skeleton &sk, const armed_set &set, const armed &how, const float *root, bone *bones);

	// The bones the unarmed pose has put away: shrunk to nothing, or an item's (kItemFirst on) under the ground, but for what
	// the hands hold (slots; less than kItemFirst: nothing). A bow or a crossbow hangs from bones of its own (the Mithra's 89
	// to 93), none of those slots: the armed motions have it whole again at the ground, where it showed as she ran. hide
	// shrinks them after the armed motions
	struct away
	{
		bool bone[kMaxBones];
	};
	void put_away(const skeleton &sk, const bone *bones, float root_y, int main, int off, away &out);
	void hide(const skeleton &sk, const away &what, bone *bones);
}
