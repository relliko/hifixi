#pragma once

// HiFi XI's options, which game.cpp refers to: stubbed
#include <cstdint>
#include <cstring>
#include "settings_stubs.hpp"

extern "C"
{
	int __cdecl hifixi_option(const char *, const char *, char *, uint32_t) { return 0; }
	void __cdecl hifixi_set_option(const char *, const char *, const char *) {}
}
