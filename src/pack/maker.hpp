#pragma once

// The texture pack made, stopped and deleted from HiFi XI's menu. The making is hifixi-texpack.exe's (tools/texpack, "run":
// a 64-bit program of its own, shipped in bootloader\hifixi-texpack): it outlives the game, waits while the game runs unless
// it's told to work beside it, and goes on where it stopped. This side starts it, asks it to stop (the pack folder's stop
// file), reads how far it is (making.txt) and deletes a pack. All files and processes on a thread of its own: the game's
// thread and the menu only leave a wish and copy what's known.

#include <cstdint>
#include <string>

namespace hifi::pack::maker
{
	enum class state : uint8_t
	{
		no_tool,  // hifixi-texpack isn't in the bootloader folder: nothing to press
		idle,     // no pack being made, none half made
		starting, // asked for, not seen working yet
		making,
		waiting,  // for the game to close
		stopping,
		stopped,  // half made: Continue
		failed,
		done,     // made whole
		deleting
	};

	struct view
	{
		state s = state::no_tool;
		double percent = -1.0, eta_s = -1.0; // (-1: not known)
		std::string title, detail;           // (the tool's words)
		bool pack = false;                   // (a pack folder with something of a pack in it)
		uint64_t bytes = 0;                  // (its size)
		uint32_t finished = 0;               // (counts up each time a run seen working ends with the pack whole)
	};

	// The game's bootloader folder (with or without its slash): the thread begins. Once; stop_thread ends it (a run goes on)
	void begin(const std::wstring &bootloader);
	void stop_thread();

	void start(bool while_playing);
	void stop();
	// The pack deleted: only a pack's own files, by name; anything else in the folder stays. Call it with the pack turned
	// off (files still open are deleted once they're let go of). Not while one is being made
	void remove();
	view read();

	// What making.txt's text says; false when it isn't one
	bool parse(const std::string &text, view &out);
	// Whether a file in the pack folder is one of a pack's own (deleted with it)
	bool pack_file(const std::wstring &name);
}
