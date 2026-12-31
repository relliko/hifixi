#pragma once

// hifixi-texpack setup: a finished pack put to use in the player's game (setup.cpp). The window's last step, and a command.

#include <string>
#include <vector>

namespace hifi::texpack::setup
{
	// The game's folders, all from Ashita's (C:\Games\PhoenixXI)
	struct install
	{
		std::wstring ashita, ffxi, bootloader, pack, settings, pivot_ini;
	};
	// From the folder the player gave: Ashita's, or any folder inside it. false (why, for the player) when it isn't one, or
	// HiFi XI isn't there or is too old to read heights
	bool find(const std::wstring &given, install &out, std::string &why);
	// Where the game probably is ("" when nowhere is likely): above this tool, or Phoenix's usual folder
	std::wstring guess();

	// XIPivot's list without one overlay: the others renumbered in order, everything else byte for byte. false when it isn't
	// listed (out is the text unchanged)
	bool unlist_overlay(const std::string &ini, const std::string &overlay, std::string &out);

	// The pack turned on, and the old hifi-textures overlay taken out of XIPivot's list; each file copied beside itself first.
	// Nothing is written when nothing needs changing. did: what was done, a line each
	bool apply(const install &in, std::vector<std::string> &did, std::string &why);
}
