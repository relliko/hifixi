#include "maker.hpp"
#include <windows.h>
#include <atomic>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>

namespace hifi::pack::maker
{
	namespace
	{
		constexpr const wchar_t *kRunning = L"Local\\hifixi-texpack-run"; // (tools/texpack/shared.hpp's)
		constexpr const wchar_t *kWorkMark = L"\\made-by-hifixi-texpack-make.txt"; // (tools/texpack/make.cpp's)
		constexpr ULONGLONG kStartPatienceMs = 15000;

		enum wish : uint32_t { kStart = 1, kStartBeside = 2, kStop = 4, kRemove = 8, kQuit = 16 };

		std::mutex g_lock; // (a leaf: g_view)
		view g_view;
		std::atomic<uint32_t> g_wishes { 0 };
		HANDLE g_wake = nullptr;
		std::thread g_thread;
		std::wstring g_boot, g_pack, g_tool; // (set before the thread begins)

		bool is_file(const std::wstring &p)
		{
			const DWORD a = GetFileAttributesW(p.c_str());
			return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0;
		}

		// (tests: HIFIXI_TEXPACK_LOCK names another, so a real run on the same PC isn't taken for theirs, nor theirs for one)
		std::wstring lock_name()
		{
			wchar_t name[128] = L"";
			const DWORD n = GetEnvironmentVariableW(L"HIFIXI_TEXPACK_LOCK", name, 128);
			return n > 0 && n < 128 ? name : kRunning;
		}

		bool running()
		{
			const HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, lock_name().c_str());
			if (m == nullptr)
				return false;
			CloseHandle(m);
			return true;
		}

		bool read_text(const std::wstring &path, std::string &out)
		{
			const HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
			if (f == INVALID_HANDLE_VALUE)
				return false;
			char buf[4096];
			DWORD got = 0;
			const bool ok = ReadFile(f, buf, sizeof(buf), &got, nullptr) != 0;
			CloseHandle(f);
			out.assign(buf, ok ? got : 0);
			return ok;
		}

		// When a file was last written (0: not there)
		uint64_t written(const std::wstring &path)
		{
			WIN32_FILE_ATTRIBUTE_DATA a;
			return GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) ? (uint64_t(a.ftLastWriteTime.dwHighDateTime) << 32) | a.ftLastWriteTime.dwLowDateTime : 0;
		}

		void measure(view &v)
		{
			v.pack = false;
			v.bytes = 0;
			WIN32_FIND_DATAW d;
			const HANDLE h = FindFirstFileW((g_pack + L"\\*").c_str(), &d);
			if (h == INVALID_HANDLE_VALUE)
				return;
			do
				if ((d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 && pack_file(d.cFileName))
				{
					v.bytes += (uint64_t(d.nFileSizeHigh) << 32) | d.nFileSizeLow;
					v.pack |= _wcsnicmp(d.cFileName, L"pack", 4) == 0;
				}
			while (FindNextFileW(h, &d));
			FindClose(h);
		}

		// The tool as a program of its own: no window, not ended with the game (out of the launcher's job where that's allowed)
		bool launch(bool beside, HANDLE &process, std::string &why)
		{
			DeleteFileW((g_pack + L"\\stop").c_str());
			DeleteFileW((g_pack + L"\\making.txt").c_str());
			std::wstring root = g_boot.substr(0, g_boot.find_last_of(L"\\/"));
			std::wstring cmd = L"\"" + g_tool + L"\" run --ashita \"" + root + L"\"" + (beside ? L" --ignore-game" : L"");
			STARTUPINFOW si = { sizeof(si) };
			PROCESS_INFORMATION pi = {};
			const std::wstring folder = g_tool.substr(0, g_tool.find_last_of(L'\\'));
			for (const DWORD more : { DWORD(CREATE_BREAKAWAY_FROM_JOB), DWORD(0) })
			{
				std::wstring line = cmd;
				if (CreateProcessW(g_tool.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS | more, nullptr,
						folder.c_str(), &si, &pi))
				{
					CloseHandle(pi.hThread);
					process = pi.hProcess;
					return true;
				}
			}
			why = "Windows couldn't start hifixi-texpack.exe (error " + std::to_string(GetLastError()) + ").";
			return false;
		}

		bool ask_to_stop()
		{
			const HANDLE f = CreateFileW((g_pack + L"\\stop").c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS, 0, nullptr);
			if (f == INVALID_HANDLE_VALUE)
				return false;
			CloseHandle(f);
			return true;
		}

		// A folder and what's in it; a link in it only unlinked, never followed
		void delete_tree(const std::wstring &folder)
		{
			WIN32_FIND_DATAW d;
			const HANDLE h = FindFirstFileW((folder + L"\\*").c_str(), &d);
			if (h != INVALID_HANDLE_VALUE)
			{
				do
				{
					const std::wstring name = d.cFileName, path = folder + L"\\" + name;
					if (name == L"." || name == L"..")
						continue;
					if ((d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
						DeleteFileW(path.c_str());
					else if (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
						RemoveDirectoryW(path.c_str());
					else
						delete_tree(path);
				} while (FindNextFileW(h, &d));
				FindClose(h);
			}
			RemoveDirectoryW(folder.c_str());
		}

		// (what couldn't be deleted: 0 all gone. pack.idx first: without it nothing reads the rest as a pack)
		uint32_t delete_pack()
		{
			uint32_t left = 0;
			const std::wstring idx = g_pack + L"\\pack.idx";
			if (is_file(idx) && !DeleteFileW(idx.c_str()))
				return 1;
			std::vector<std::wstring> names;
			WIN32_FIND_DATAW d;
			HANDLE h = FindFirstFileW((g_pack + L"\\*").c_str(), &d);
			if (h != INVALID_HANDLE_VALUE)
			{
				do
					if ((d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 && pack_file(d.cFileName))
						names.push_back(d.cFileName);
				while (FindNextFileW(h, &d));
				FindClose(h);
			}
			for (const std::wstring &n : names)
				left += DeleteFileW((g_pack + L"\\" + n).c_str()) == 0;
			// (a batch's pictures left by a run that was cut off: make's own folder, by the mark it puts in it)
			const std::wstring batch = g_pack + L"\\work";
			const DWORD a = GetFileAttributesW(batch.c_str());
			if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT) == 0 && is_file(batch + kWorkMark))
				delete_tree(batch);
			// (only when nothing else is in it)
			RemoveDirectoryW(g_pack.c_str());
			return left;
		}

		void work()
		{
			view v;
			bool seen = false;            // (a run seen working, its end not dealt with yet)
			bool stopping = false;
			uint64_t quiet_stamp = written(g_pack + L"\\making.txt"); // (making.txt as it was while nothing worked)
			ULONGLONG started = 0;        // (asked for at, not seen yet)
			HANDLE process = nullptr;     // (the run this side started, while started != 0: its end is seen at once)
			std::string refused;          // (why the last wish came to nothing)
			for (;;)
			{
				const uint32_t w = g_wishes.exchange(0);
				if (w & kQuit)
				{
					if (process != nullptr)
						CloseHandle(process);
					return;
				}
				const bool tool = is_file(g_tool);
				// (ended first, then the mutex: a run that ends in between is seen as ended the next time round)
				const bool ended = process != nullptr && WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
				const bool on = running();
				if ((w & kRemove) && !on && started == 0)
				{
					v.s = state::deleting;
					{
						std::lock_guard<std::mutex> hold(g_lock);
						g_view = v;
					}
					refused = delete_pack() == 0 ? "" : "Some of the pack's files couldn't be deleted. Close the game and delete the hifixi-pack folder.";
				}
				if ((w & (kStart | kStartBeside)) && tool && !on && started == 0)
				{
					refused.clear();
					stopping = false;
					if (launch((w & kStartBeside) != 0, process, refused))
						started = GetTickCount64();
				}
				if ((w & kStop) && (on || started != 0))
					stopping = ask_to_stop();
				if (on)
				{
					seen = true;
					started = 0;
				}

				std::string text;
				view said;
				const bool has = read_text(g_pack + L"\\making.txt", text) && parse(text, said);
				if (started != 0 && !on && (ended || GetTickCount64() - started > kStartPatienceMs))
				{
					// (over before it was seen working, or it never began)
					if (!has)
						refused = "The texture tool didn't start. Install HiFi XI's whole zip again.";
					seen = has;
					started = 0;
				}
				if (started == 0 && process != nullptr)
				{
					CloseHandle(process);
					process = nullptr;
				}
				measure(v);
				v.percent = has ? said.percent : -1.0;
				v.eta_s = has ? said.eta_s : -1.0;
				v.title = has ? said.title : std::string();
				v.detail = has ? said.detail : std::string();
				if (on)
					v.s = stopping ? state::stopping : has && said.s == state::waiting ? state::waiting : state::making;
				else if (started != 0)
					v.s = stopping ? state::stopping : state::starting;
				else
				{
					stopping = false;
					// (making or waiting with nothing running: it was ended, by a shutdown say; what's made is kept)
					v.s = has ? (said.s == state::making || said.s == state::waiting ? state::stopped : said.s) : state::idle;
					// (finished only when this pack's making.txt was written meanwhile: a run for another folder holds the same
					// lock, and this one's file still says done from last time)
					const uint64_t stamp = written(g_pack + L"\\making.txt");
					if (seen && v.s == state::done && stamp != quiet_stamp)
						v.finished++;
					seen = false;
					quiet_stamp = stamp;
				}
				if (v.s == state::done && !v.pack)
					v.s = state::idle; // (its folder deleted by hand)
				if (!refused.empty() && !on && started == 0)
				{
					v.s = state::failed;
					v.title = "That didn't work";
					v.detail = refused;
				}
				if (!tool && !on)
					v.s = state::no_tool;
				{
					std::lock_guard<std::mutex> hold(g_lock);
					g_view = v;
				}
				WaitForSingleObject(g_wake, on || started != 0 ? 500 : 3000);
			}
		}

		void ask(uint32_t w)
		{
			g_wishes.fetch_or(w);
			if (g_wake != nullptr)
				SetEvent(g_wake);
		}
	}

	void begin(const std::wstring &bootloader)
	{
		if (g_thread.joinable())
			return;
		g_boot = bootloader;
		while (!g_boot.empty() && (g_boot.back() == L'\\' || g_boot.back() == L'/'))
			g_boot.pop_back();
		g_pack = g_boot + L"\\hifixi-pack";
		g_tool = g_boot + L"\\hifixi-texpack\\hifixi-texpack.exe";
		g_wishes = 0;
		if (g_wake == nullptr)
			g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		g_thread = std::thread(work);
		SetThreadPriority(g_thread.native_handle(), THREAD_PRIORITY_BELOW_NORMAL);
	}

	void stop_thread()
	{
		if (!g_thread.joinable())
			return;
		ask(kQuit);
		g_thread.join();
		CloseHandle(g_wake);
		g_wake = nullptr;
		std::lock_guard<std::mutex> hold(g_lock);
		g_view = view {};
	}

	void start(bool while_playing) { ask(while_playing ? kStartBeside : kStart); }
	void stop() { ask(kStop); }
	void remove() { ask(kRemove); }

	view read()
	{
		std::lock_guard<std::mutex> hold(g_lock);
		return g_view;
	}

	bool parse(const std::string &text, view &out)
	{
		bool has_state = false;
		for (size_t at = 0; at < text.size();)
		{
			size_t end = text.find('\n', at);
			if (end == std::string::npos)
				end = text.size();
			std::string line = text.substr(at, end - at);
			at = end + 1;
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			const size_t colon = line.find(": ");
			if (colon == std::string::npos)
				continue;
			const std::string key = line.substr(0, colon), value = line.substr(colon + 2);
			if (key == "state")
			{
				static const struct
				{
					const char *name;
					state s;
				} kStates[] = { { "making", state::making }, { "waiting", state::waiting }, { "stopped", state::stopped }, { "failed", state::failed }, { "done", state::done } };
				for (const auto &k : kStates)
					if (value == k.name)
						out.s = k.s, has_state = true;
			}
			else if (key == "percent" || key == "eta_s")
			{
				char *stop = nullptr;
				const double d = std::strtod(value.c_str(), &stop);
				const bool good = stop != value.c_str() && *stop == 0 && d >= 0.0 && d < 1e9;
				if (key == "percent")
					out.percent = good ? (d > 100.0 ? 100.0 : d) : -1.0;
				else
					out.eta_s = good ? d : -1.0;
			}
			else if (key == "title")
				out.title = value;
			else if (key == "detail")
				out.detail = value;
		}
		return has_state;
	}

	bool pack_file(const std::wstring &name)
	{
		for (const wchar_t *own : { L"pack.idx", L"pack.src", L"pack.lock", L"dats.tsv", L"progress.txt", L"texpack.log", L"making.txt", L"making.new", L"stop" })
			if (_wcsicmp(name.c_str(), own) == 0)
				return true;
		// (pack-000.bin)
		if (name.size() != 12 || _wcsnicmp(name.c_str(), L"pack-", 5) != 0 || _wcsicmp(name.c_str() + 8, L".bin") != 0)
			return false;
		for (size_t i = 5; i < 8; ++i)
			if (name[i] < L'0' || name[i] > L'9')
				return false;
		return true;
	}
}
