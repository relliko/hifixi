#pragma once

// The character motion in the game (docs/character-motion.md; the solver is src/motion): what each character is doing
// read from the game's memory, who is adjusted, their states kept from frame to frame, and the bones HiFi XI has copied
// for its own drawing (charmodel's) corrected in place. Nothing of the game's is written.
//
// What it reads (research/ffxi-re/notes-motion.md): the matrix a model is posed with (02B6E0's argument 2), the
// movement playing (actor +0x7D8), a linked actor (+0x768: riding), the look target (+0x848, valid at +0x854), and the
// newest motions of layers 0 and 1 (the player at instance node +0x24).
//
// The game's thread only.

#include "../chars/charframe.hpp"
#include <cstdint>
#include <string>

namespace hifi::motion
{
	struct surface;
}

namespace hifi::game::motionfeed
{
	// Off: every character forgotten, the ground let go, and apply() does nothing
	void set_on(bool on);
	bool on();
	// You: always adjusted, and at full strength
	void set_player(uintptr_t actor);
	// The zone the character is in, 0 while it isn't in one (never the party's zone: that lags)
	void set_zone(uint32_t zone);
	// At the walk's begin: the clock read, the characters of the last frame ranked. view_proj: the frame's camera (VIEW x
	// PROJECTION, row vectors); null when it isn't known, and nobody is adjusted
	void begin(uint32_t seq, const float *view_proj);
	// One model's first skeleton: its bones corrected in place (true), or left as they are, bit for bit. node: the
	// skeleton instance, sk2: the skeleton's resource, matrix: what the model was posed with (addresses in the game)
	bool apply(uintptr_t actor, uintptr_t node, uintptr_t sk2, uintptr_t matrix, chars::bone *bones, uint32_t count, uint32_t seq);
	// Your weapon drawn while you aren't fighting (/hifi weapon): in HiFi XI's own copy of your bones only, as the game does
	// it in a fight (what the main hand's and the off hand's items hang from, actor +0x87E and +0x888, put on the grips,
	// attachment slots 0x7F and 0x7E). The game isn't told: no battle music, and engaging draws it with its own lock
	void set_weapon(bool out);
	bool weapon();
	// Its stance and walk are a fight's too (motion/stance: the game's own motions, in step with the unarmed ones it plays).
	// Before apply(), whether that's on or not; the arguments as its. False: the bones as they were
	bool hold_weapon(uintptr_t actor, uintptr_t node, uintptr_t sk2, uintptr_t matrix, chars::bone *bones, uint32_t count);
	// How far this frame's correction took the actor's main hand (attachment slot 0x7F): from the game's place to the drawn
	// one, rows 0-3, x y z each, on row vectors in the world. False when the actor isn't corrected in this frame
	bool hand_move(uintptr_t actor, float rows[12]);
	std::string status();
	// All of it let go, the ground's thread ended (the plugin's unload)
	void stop();

	constexpr uint32_t kMost = 24;                  // characters adjusted in a frame
	constexpr float kNear = 25.0f, kFar = 35.0f;    // yalms from the camera: all of it within, none beyond

	namespace test
	{
		struct counts
		{
			uint32_t adjusted = 0, known = 0; // (this frame's so far; characters remembered)
			uint64_t unread = 0, faults = 0;  // (their memory couldn't be read; the solver failed)
		};
		counts get();
		void set_clock(double (*seconds)());
		void set_ground(const motion::surface *g); // in place of the zone's (null: the zone's again)
		// In place of apply() (null: the real one again)
		// The stance being read from the game's files on a thread of its own waited for
		void settle_stance();
		float stance(); // (0..1: how much of it is shown)
		float change_share(); // (the same of the drawing or putting away)
		float change_done();  // (0..1: how far along that is)
		// Called in place of the game for a sound drawing or putting away makes (its name, 0..127)
		using sound_fn = void (*)(const char name[4], int volume);
		void set_sound(sound_fn f);
		void play_sound(uintptr_t actor, const char *name, const float *root);
		using apply_fn = bool (*)(chars::bone *bones, uint32_t count);
		void set_apply(apply_fn f);
	}
}
