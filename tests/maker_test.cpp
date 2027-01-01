/*
 * src/pack/maker.cpp (the texture pack made from HiFi XI's menu) against a stand-in for hifixi-texpack.exe: this test's
 * own exe, copied to build\test\maker\bootloader\hifixi-texpack, which works for a moment as "run" does (the mutex,
 * making.txt, the stop file). Start, how far it is, stop, continue, waiting for the game, done once, a tool that fails,
 * one ended without a word, none there; delete: the pack's own files only.
 */
#include "../src/pack/maker.hpp"
#include <windows.h>
#include <cstdio>
#include <functional>
#include <string>

namespace mk = hifi::pack::maker;

namespace
{
	int failures = 0;
	void check(bool ok, const char *what)
	{
		std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
		failures += !ok;
	}
	bool there(const std::wstring &p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
	void put(const std::wstring &p, const std::string &text)
	{
		const HANDLE f = CreateFileW(p.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS, 0, nullptr);
		DWORD n = 0;
		WriteFile(f, text.data(), DWORD(text.size()), &n, nullptr);
		CloseHandle(f);
	}
	std::string get(const std::wstring &p)
	{
		char b[256] = "";
		DWORD n = 0;
		const HANDLE f = CreateFileW(p.c_str(), GENERIC_READ, 7, nullptr, OPEN_EXISTING, 0, nullptr);
		if (f == INVALID_HANDLE_VALUE)
			return {};
		ReadFile(f, b, 255, &n, nullptr);
		CloseHandle(f);
		return std::string(b, n);
	}
	bool until(const std::function<bool()> &f, int ms = 10000)
	{
		for (int t = 0; t < ms; t += 50, Sleep(50))
			if (f())
				return true;
		return f();
	}

	// The stand-in: goes on from its own count in pack.src; <tool folder>\mode.txt says how it behaves
	int fake_tool(const std::wstring &folder, const std::wstring &args)
	{
		const std::wstring pack = folder + L"\\..\\hifixi-pack";
		const std::string mode = get(folder + L"\\mode.txt");
		put(folder + L"\\args.txt", [&] { std::string t; for (wchar_t c : args) t += char(c); return t; }());
		wchar_t lock[128] = L"";
		GetEnvironmentVariableW(L"HIFIXI_TEXPACK_LOCK", lock, 128); // (the test's, handed down)
		const HANDLE m = CreateMutexW(nullptr, TRUE, lock);
		CreateDirectoryW(pack.c_str(), nullptr);
		auto say = [&](const char *state, int percent) {
			put(pack + L"\\making.txt", "state: " + std::string(state) + "\r\npercent: " + std::to_string(percent) + "\r\neta_s: 120\r\ntitle: Making\r\ndetail: d\r\n");
		};
		int at = std::atoi(get(pack + L"\\pack.src").c_str());
		if (mode == "fail")
		{
			Sleep(700);
			say("failed", 0);
			return 1;
		}
		for (; at < 100; at += 10)
		{
			say(mode == "wait" ? "waiting" : "making", at);
			put(pack + L"\\pack.src", std::to_string(at));
			if (mode == "die" && at >= 30)
				return 9;
			Sleep(mode == "slow" || mode == "wait" ? 400 : 150);
			if (there(pack + L"\\stop"))
			{
				DeleteFileW((pack + L"\\stop").c_str());
				say("stopped", at);
				return 3;
			}
		}
		put(pack + L"\\pack.src", "100");
		put(pack + L"\\pack.idx", "index");
		put(pack + L"\\pack-000.bin", "data");
		say("done", 100);
		CloseHandle(m);
		return 0;
	}
}

int wmain(int argc, wchar_t **argv)
{
	wchar_t exe[MAX_PATH];
	GetModuleFileNameW(nullptr, exe, MAX_PATH);
	const std::wstring self = exe, here = self.substr(0, self.find_last_of(L'\\'));
	if (argc > 1 && std::wstring(argv[1]) == L"run")
		return fake_tool(here, GetCommandLineW());
	SetEnvironmentVariableW(L"HIFIXI_TEXPACK_LOCK", (L"Local\\hifixi-maker-test-" + std::to_wstring(GetCurrentProcessId())).c_str());
	std::setvbuf(stdout, nullptr, _IONBF, 0);

	wchar_t temp[MAX_PATH];
	GetTempPathW(MAX_PATH, temp);
	const std::wstring root = std::wstring(temp) + L"hifixi maker test " + std::to_wstring(GetCurrentProcessId()), boot = root + L"\\bootloader", tool = boot + L"\\hifixi-texpack",
					   pack = boot + L"\\hifixi-pack";
	for (const std::wstring &d : { root, boot, tool })
		CreateDirectoryW(d.c_str(), nullptr);

	mk::view p;
	check(mk::parse("state: making\r\npercent: 52.25\r\neta_s: 1500\r\ntitle: Step 2 of 4: making\r\ndetail: \r\n", p) && p.s == mk::state::making && p.percent == 52.25 &&
			p.eta_s == 1500 && p.title == "Step 2 of 4: making" && p.detail.empty(), "making.txt read");
	p = {};
	check(!mk::parse("percent: 5\r\n", p) && !mk::parse("", p) && mk::parse("state: done\npercent: -1.00\neta_s: x\n", p) && p.percent == -1 && p.eta_s == -1, "a damaged one, and numbers not known");
	check(mk::pack_file(L"pack.idx") && mk::pack_file(L"PACK-012.BIN") && !mk::pack_file(L"pack-12.bin") && !mk::pack_file(L"pack-0a1.bin") && !mk::pack_file(L"notes.txt"), "a pack's own files by name");

	mk::begin(boot + L"\\");
	auto s = [] { return mk::read().s; };
	Sleep(300);
	check(s() == mk::state::no_tool, "no tool: nothing to press");
	CopyFileW(exe, (tool + L"\\hifixi-texpack.exe").c_str(), FALSE);
	check(until([&] { return s() == mk::state::idle; }), "the tool there, no pack: idle");

	put(tool + L"\\mode.txt", "slow");
	mk::start(false);
	check(until([&] { return s() == mk::state::making && mk::read().percent >= 10; }), "start: making, and how far it is");
	check(get(tool + L"\\args.txt").find("--ignore-game") == std::string::npos && get(tool + L"\\args.txt").find("hifixi maker test") != std::string::npos, "it waits for the game to close unless told otherwise; the folder with spaces handed on");
	mk::remove();
	Sleep(700);
	check(there(pack + L"\\pack.src"), "delete does nothing while one is being made");
	mk::stop();
	check(until([&] { return s() == mk::state::stopped; }) && !there(pack + L"\\stop") && mk::read().finished == 0, "stop: stopped, what's made kept");
	const int before = std::atoi(get(pack + L"\\pack.src").c_str());
	put(tool + L"\\mode.txt", "");
	mk::start(true);
	check(until([&] { return s() == mk::state::making; }) && std::atoi(get(pack + L"\\pack.src").c_str()) >= before, "continue: from where it stopped");
	check(get(tool + L"\\args.txt").find("--ignore-game") != std::string::npos, "while playing: told so");
	check(until([&] { return s() == mk::state::done; }) && mk::read().finished == 1 && mk::read().pack && mk::read().bytes > 0, "done, once");
	Sleep(700);
	check(mk::read().finished == 1, "and only once");
	{
		// (a run for another game folder: the same lock, nothing written here)
		wchar_t lock[128] = L"";
		GetEnvironmentVariableW(L"HIFIXI_TEXPACK_LOCK", lock, 128);
		const HANDLE other = CreateMutexW(nullptr, TRUE, lock);
		const bool seen = until([&] { return s() == mk::state::making; });
		CloseHandle(other);
		check(seen && until([&] { return s() == mk::state::done; }) && mk::read().finished == 1, "another folder's run comes and goes: this pack isn't called finished again");
	}

	// Deleted with a file of it still open, as HiFi XI may have it, and someone's own file beside it
	put(pack + L"\\notes.txt", "mine");
	CreateDirectoryW((pack + L"\\work").c_str(), nullptr);
	put(pack + L"\\work\\mine.txt", "mine");
	const HANDLE open = CreateFileW((pack + L"\\pack-000.bin").c_str(), GENERIC_READ, 7, nullptr, OPEN_EXISTING, 0, nullptr);
	mk::remove();
	check(until([&] { return s() == mk::state::idle && !mk::read().pack; }) && !there(pack + L"\\pack.idx") && !there(pack + L"\\pack.src"), "delete: the pack is gone, though one of its files was open");
	CloseHandle(open);
	check(there(pack + L"\\notes.txt") && there(pack + L"\\work\\mine.txt"), "files that aren't the pack's stay");
	DeleteFileW((pack + L"\\notes.txt").c_str());
	DeleteFileW((pack + L"\\work\\mine.txt").c_str());
	RemoveDirectoryW((pack + L"\\work").c_str());

	put(tool + L"\\mode.txt", "wait");
	mk::start(false);
	check(until([&] { return s() == mk::state::waiting; }), "waiting for the game to close");
	mk::stop();
	check(until([&] { return s() == mk::state::stopped; }), "stopped while waiting");
	put(tool + L"\\mode.txt", "die");
	mk::start(false);
	Sleep(300);
	check(until([&] { return s() == mk::state::stopped; }, 4000), "ended without a word: can be continued");
	put(tool + L"\\mode.txt", "fail");
	mk::start(false);
	check(until([&] { return s() == mk::state::failed; }), "a failure is said");
	mk::remove();
	check(until([&] { return s() == mk::state::idle; }) && !there(pack), "deleted: the empty folder too");

	// The plugin unloaded while it works, and loaded again: the run goes on and is found
	put(tool + L"\\mode.txt", "slow");
	mk::start(false);
	check(until([&] { return s() == mk::state::making; }), "started again");
	mk::stop_thread();
	mk::begin(boot);
	check(until([&] { return s() == mk::state::making; }), "unloaded and loaded again: the run found, still working");
	mk::stop();
	check(until([&] { return s() == mk::state::stopped; }), "and stopped");
	mk::remove();
	until([&] { return !there(pack); });
	mk::stop_thread();
	for (const wchar_t *f : { L"\\hifixi-texpack.exe", L"\\mode.txt", L"\\args.txt" })
		until([&] { return DeleteFileW((tool + f).c_str()) || !there(tool + f); }, 2000);
	for (const std::wstring &d : { tool, boot, root })
		RemoveDirectoryW(d.c_str());
	check(!there(root), "nothing left behind");
	std::printf("maker_test: %d failed\n", failures);
	return failures;
}
