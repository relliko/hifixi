#pragma once

// The seven player bodies (docs/character-motion.md; male and female Tarutaru share one): which bones are the legs, the
// spine, the loose parts, and how far the knees bend. Numbers from the game's own files:
// research/motion-demo/bodies.py. Every knee turns about its parent's z only, in every motion checked.

#include "skeleton.hpp"
#include "../chars/charframe.hpp"

namespace hifi::motion
{
	struct leg
	{
		uint8_t hip = 0, knee[2] = {}, knees = 0, ankle = 0, toe = 0; // knees: hinges, 2 or 1 (knee[0] alone then)
		float length = 0.0f;                                          // hip to ankle, straight, unscaled
		float reach = 0.0f;                                           // the most of its length we stretch it to (0: all of it, abruptly)
		float least[2] = {}, most[2] = {};                            // how far each knee may be bent by us: radians from the rest pose
	};

	enum class part : uint8_t { tail, cloth, hair };

	// A row of bones on springs. Each bone turns toward its spring's point: the next bone's place; the last one's is bone
	// `end`'s when it has one, else made up, tip yalms on: the way it comes from its parent, or straight down from it in
	// the rest pose (hang: a flap of one bone at the waist)
	struct chain
	{
		part kind = part::cloth;
		uint8_t bone[8] = {}, count = 0, end = 0;
		bool hang = false;
		float down[3] = {};                 // (hang: that way, in the bone's own axes)
		float tip = 0.0f, stiff = 0.0f, drag = 0.0f, gravity = 0.0f, radius = 0.0f, limit_deg = 0.0f, push = 0.0f;
		uint8_t beside[2] = {};             // the chains of the flaps to its sides, and how much of its swing it shares
		float share = 0.0f;                 // with them (the cloth between them is one piece)
		float fastest = 1e6f;               // yalms a second against the body, whatever pushes it (a leg, the ground)
	};

	struct body
	{
		const char *name = "";
		leg legs[2];                                     // attachment slots 9 and 8's
		float toe_height = 0.0f;                         // the toe bones above the ground, standing
		uint8_t chest = 0, neck = 0, head = 0;           // slots 7 and 3's, and the neck's child
		float face[3] = {};                              // the way the head looks, in its own axes
		chain chains[12];
		uint32_t chain_count = 0;
		uint8_t ranged = 0;                              // what a bow or a crossbow hangs from, and its moving parts from that
	};

	constexpr uint8_t kHips = 1, kTorso = 2; // (every body's: moved, and leant, with all that hangs from them)

	// False: not a player's body
	bool find_body(const skeleton &s, body &out);

	// A bow or a crossbow that isn't in use, shrunk to nothing. The game leaves it at its rest place, between the feet, and
	// most of its motions shrink it there; but many of a Mithra's fighting ones, the Elvaan woman's run and a few of the others'
	// don't, and it stuck out of the ground. In use it's 0.37 or more from there in every motion of every race's. False:
	// nothing to do
	bool put_ranged_away(const skeleton &s, const body &b, chars::bone *bones);
}
