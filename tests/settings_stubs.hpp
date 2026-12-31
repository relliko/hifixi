#pragma once

// The backend's settings, folder and log, which game.cpp and World FX's core refer to, for a test without the backend:
// nothing set, no folder, nothing logged. (Included by a test's own .cpp alone: these are the functions themselves.)
#include "../src/backend/backend.hpp"

namespace hifi::backend
{
	bool setting(const char *, std::string &) { return false; }
	bool read_setting(const char *, bool &) { return false; }
	bool read_setting(const char *, float &) { return false; }
	bool read_setting(const char *, int &) { return false; }
	void write_setting(const char *, bool) {}
	void write_setting(const char *, float) {}
	void write_setting(const char *, int) {}
	const std::wstring &folder()
	{
		static const std::wstring none;
		return none;
	}
	void log(int, const char *) {}
}
