// hifixi-texpack's window (no command, or gui): one button that gets the upscaler (after a question), makes the pack,
// adds the scenery's heights and sets it up (setup.cpp), with a progress bar. Each step but the last is this exe run again as a
// child with no window, so what's made is exactly what the commands make; how far it is comes from the pack's
// progress.txt. The child and all it starts are in a job that ends with the window. Stop: the stop file, and the child
// ended if it hasn't stopped by itself soon after (a pack is safe to go on with either way: commits are whole).
//
// Tests: gui takes make's options and hands them on; --yes answers the questions, starts at once and closes when done,
// with the exit code of the last step.

#include "shared.hpp"
#include "setup.hpp"
#include "upscale.hpp"
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <atomic>
#include <mutex>
#include <thread>

namespace hifi::texpack
{
	namespace
	{
		constexpr int kFolder = 101, kBrowse = 102, kStart = 103, kStop = 104, kBar = 105;
		constexpr UINT kTimer = 1;
		constexpr DWORD kStopPatienceMs = 20000;

		enum class ending
		{
			none, // (still working, or never begun)
			done,
			stopped,
			failed
		};

		// What the worker says and the window shows
		struct status
		{
			std::wstring title, detail;
			double percent = -1; // (-1: not known, the bar moves on its own)
			double eta_s = -1;
			bool waiting = false; // (for the game to close)
			ending end = ending::none;
			int code = kDone;
		};

		std::mutex g_lock;
		status g_status;
		std::atomic<bool> g_stop { false };

		void show(const status &s)
		{
			std::lock_guard<std::mutex> hold(g_lock);
			g_status = s;
		}

		// ---- A step as a child

		// A command-line argument as CommandLineToArgvW reads it back
		std::wstring as_arg(const std::wstring &a)
		{
			std::wstring s = L"\"";
			size_t slashes = 0;
			for (wchar_t c : a)
			{
				if (c == L'\\')
				{
					slashes++;
					continue;
				}
				s.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
				slashes = 0;
				s += c;
			}
			s.append(slashes * 2, L'\\');
			return s + L"\"";
		}

		std::wstring number(double v)
		{
			wchar_t t[32];
			std::swprintf(t, 32, L"%g", v);
			return t;
		}

		// The options make and heights both take, as the window was given them
		std::wstring shared_options(const options &o, const setup::install &in, const std::string &kind)
		{
			std::wstring s = L" --ffxi " + as_arg(in.ffxi) + L" --ashita " + as_arg(in.ashita);
			s += L" --threads " + std::to_wstring(o.threads);
			// (room for the estimate, which is already the most it can be, and a little over)
			s += L" --reserve-gb " + number(std::min(o.reserve_gb, 2.0));
			s += L" --game-quiet-s " + number(o.game_quiet_s) + L" --game-poll-s " + number(o.game_poll_s);
			if (o.limit != 0)
				s += L" --limit " + std::to_wstring(o.limit);
			if (!kind.empty())
				s += L" --kind " + wide(kind);
			if (o.ignore_game)
				s += L" --ignore-game";
			if (!o.game_names.empty())
			{
				std::wstring names;
				for (const std::wstring &n : o.game_names)
					names += (names.empty() ? L"" : L",") + n;
				s += L" --game-names " + as_arg(names);
			}
			if (!o.only.empty())
			{
				s += L" --only";
				for (const std::string &rel : o.only)
					s += L" " + as_arg(wide(rel));
			}
			return s;
		}

		std::wstring upscaler_folder(const options &o) { return no_slash(o.upscaler.empty() ? exe_folder() + L"\\upscaler" : o.upscaler); }

		// The upscaler there, with either model (make puts HDCube beside the program when only that is missing)
		bool have_upscaler(const options &o)
		{
			const std::wstring f = upscaler_folder(o);
			return upscale::missing_files(f).empty() || upscale::missing_files(f, L"realesrgan-hdcube-x4").empty();
		}

		struct child_result
		{
			int code = kFailed;
			bool stopped = false;
			std::string last; // (its last line that says why it ended, else its last line)
		};

		// progress.txt's value for a key ("" when it has none)
		std::string value_of(const std::vector<std::string> &lines, const char *key)
		{
			const std::string head = std::string(key) + ": ";
			for (const std::string &l : lines)
				if (l.compare(0, head.size(), head) == 0)
				{
					std::string v = l.substr(head.size());
					while (!v.empty() && (v.back() == '\r' || v.back() == '\n'))
						v.pop_back();
					return v;
				}
			return {};
		}

		// This exe run with args to its end; look is called about twice a second
		template <class F> child_result run_child(const std::wstring &args, const std::wstring &pack, F look)
		{
			child_result r;
			SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };
			HANDLE read_end = nullptr, write_end = nullptr;
			if (!CreatePipe(&read_end, &write_end, &sa, 0))
			{
				r.last = "no pipe";
				return r;
			}
			SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
			HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
			HANDLE job = CreateJobObjectW(nullptr, nullptr);
			JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
			limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
			SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));

			wchar_t exe[MAX_PATH * 4] = L"";
			GetModuleFileNameW(nullptr, exe, MAX_PATH * 4);
			std::wstring cmd = as_arg(exe) + L" " + args;
			STARTUPINFOW si = { sizeof(si) };
			si.dwFlags = STARTF_USESTDHANDLES;
			si.hStdInput = nul;
			si.hStdOutput = si.hStdError = write_end;
			PROCESS_INFORMATION pi = {};
			const BOOL began = CreateProcessW(exe, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi);
			const DWORD error = began ? 0 : GetLastError();
			CloseHandle(write_end);
			CloseHandle(nul);
			if (!began)
			{
				r.last = "Windows couldn't start the tool (error " + std::to_string(error) + ")";
				CloseHandle(read_end);
				CloseHandle(job);
				return r;
			}
			AssignProcessToJobObject(job, pi.hProcess);
			ResumeThread(pi.hThread);
			CloseHandle(pi.hThread);

			std::string said;
			std::thread reader([&] {
				char buf[4096];
				DWORD got = 0;
				while (ReadFile(read_end, buf, sizeof(buf), &got, nullptr) && got > 0)
				{
					said.append(buf, got);
					if (said.size() > 65536)
						said.erase(0, said.size() - 32768);
				}
			});
			ULONGLONG asked = 0;
			while (WaitForSingleObject(pi.hProcess, 400) == WAIT_TIMEOUT)
			{
				if (g_stop && asked == 0)
				{
					asked = GetTickCount64();
					if (pack.empty() || !bk::write_file(pack + L"\\stop", "", 0))
						asked -= std::min<ULONGLONG>(asked, kStopPatienceMs); // (nothing to ask with: ended at once)
				}
				if (asked != 0 && GetTickCount64() - asked >= kStopPatienceMs)
					TerminateJobObject(job, UINT(kStopped));
				look();
			}
			DWORD code = 1;
			GetExitCodeProcess(pi.hProcess, &code);
			CloseHandle(pi.hProcess);
			CloseHandle(job); // (anything it left running ends here, and with it the pipe's other end)
			reader.join();
			CloseHandle(read_end);
			r.code = int(code);
			r.stopped = g_stop;
			for (std::string line : split(said, '\n'))
			{
				while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
					line.pop_back();
				if (!line.empty())
					r.last = line;
			}
			return r;
		}

		// ---- The four steps (on the worker's thread)

		void work(options o, setup::install in)
		{
			auto finish = [&](ending e, int code, const std::wstring &title, const std::wstring &detail) {
				status s;
				s.title = title, s.detail = detail, s.end = e, s.code = code;
				s.percent = e == ending::done ? 100 : 0;
				show(s);
			};
			auto stopped = [&] {
				finish(ending::stopped, kStopped, L"Stopped", L"What's finished is kept. Press Continue to go on from here.");
			};
			const std::wstring stop_file = in.pack + L"\\stop";
			DeleteFileW(stop_file.c_str());

			// 1: the upscaler
			const std::wstring upscaler = upscaler_folder(o);
			if (o.headless && !have_upscaler(o))
				return finish(ending::failed, kFailed, L"Part of the texture tool is missing", L"Install HiFi XI's whole zip again.");
			if (!have_upscaler(o))
			{
				status s;
				s.title = L"Step 1 of 4: downloading the upscaler";
				s.detail = L"43 MB from its authors' page on GitHub";
				show(s);
				const child_result r = run_child(L"get-upscaler --yes --dir " + as_arg(upscaler) + (o.url.empty() ? L"" : L" --url " + as_arg(o.url)), L"", [] {});
				if (r.stopped)
					return stopped();
				if (r.code != kDone)
					return finish(ending::failed, r.code, L"The upscaler couldn't be downloaded", wide(r.last));
			}

			// 2 and 3: the textures, and the scenery's heights (not the characters': the relief is tuned for scenery)
			std::wstring make_args = L"make --out " + as_arg(in.pack) + L" --upscaler " + as_arg(upscaler) + L" --upscaler-model " + wide(o.upscaler_model) + L" --colour " + wide(o.colour);
			make_args += L" --batch-mtexels " + number(o.batch_mtexels);
			if (!o.texconv.empty())
				make_args += L" --texconv " + as_arg(o.texconv);
			if (!o.ffximain.empty())
				make_args += L" --ffximain " + as_arg(o.ffximain);
			const struct
			{
				std::wstring args;
				const wchar_t *title;
				const char *head; // (progress.txt's first line while it's this step's)
			} steps[] = {
				{ make_args + shared_options(o, in, o.kind), L"Step 2 of 4: making the textures", "texpack make" },
				{ L"heights --pack " + as_arg(in.pack) + shared_options(o, in, "zone"), L"Step 3 of 4: adding relief", "texpack heights" },
			};
			for (const auto &step : steps)
			{
				DeleteFileW((in.pack + L"\\progress.txt").c_str()); // (an earlier run's)
				status s;
				s.title = step.title;
				s.detail = L"Looking through the game's files";
				show(s);
				const child_result r = run_child(step.args, in.pack, [&] {
					bool ok = false;
					const std::vector<std::string> p = lines_of(in.pack + L"\\progress.txt", ok);
					status now = s;
					if (g_stop)
						now.detail = L"Stopping...";
					else if (ok && !p.empty() && p[0].compare(0, std::strlen(step.head), step.head) == 0)
					{
						const std::string paused = value_of(p, "paused"), percent = value_of(p, "percent");
						const double done = std::atof(value_of(p, "dats_done").c_str()), total = std::atof(value_of(p, "dats_total").c_str());
						if (total > 0)
							now.percent = percent.empty() ? 100.0 * done / total : std::atof(percent.c_str());
						const std::string eta = value_of(p, "eta_s");
						now.eta_s = eta.empty() ? -1 : std::atof(eta.c_str());
						now.waiting = !paused.empty() && paused != "-";
						if (now.waiting)
							now.detail = L"Waiting: the game is running. It goes on a minute after you close it.";
						else if (total > 0)
							now.detail = now.eta_s >= 0 ? L"" : L"Working out how long it takes";
					}
					show(now);
				});
				DeleteFileW(stop_file.c_str());
				if (r.stopped || r.code == kStopped)
					return stopped();
				if (r.code != kDone)
				{
					const bool full = r.last.rfind("Refused: the disk", 0) == 0;
					return finish(ending::failed, r.code, full ? L"There isn't enough free disk space" : L"It couldn't be finished",
						full ? L"It needs about 17 GB free while it works; the finished pack is about 7 GB." : wide(r.last));
				}
			}

			// (run: made while the game runs, HiFi XI turns the pack on itself, without a restart)
			if (o.headless && o.ignore_game && !game_running(L"", &o.game_names).empty())
				return finish(ending::done, kDone, L"Done", L"The new textures are made.");

			// 4: set up, the game closed (HiFi XI and XIPivot read their files when it starts)
			status s;
			s.title = L"Step 4 of 4: setting up";
			while (!o.ignore_game && !game_running(L"", &o.game_names).empty())
			{
				s.detail = L"Waiting: close the game to finish.";
				s.waiting = true;
				show(s);
				if (g_stop)
					return stopped();
				Sleep(500);
			}
			s.detail.clear();
			show(s);
			std::vector<std::string> did;
			std::string why;
			const bool ok = setup::apply(in, did, why);
			for (const std::string &line : did)
				say("%s", line.c_str());
			if (!ok)
			{
				say("%s", why.c_str());
				return finish(ending::failed, kFailed, L"The textures are made, but not set up", wide(why));
			}
			finish(ending::done, kDone, L"Done", L"Start the game: the new textures are on. Ground and walls sharpen a few seconds after you enter an area.");
		}

		// ---- The window

		struct window
		{
			options o;
			HWND hwnd = nullptr, label = nullptr, folder = nullptr, browse = nullptr, found = nullptr, title = nullptr, bar = nullptr, detail = nullptr, start = nullptr, stop = nullptr;
			HFONT font = nullptr, big = nullptr;
			std::thread worker;
			bool working = false, closing = false, marquee = false;
			int code = kDone;
			// (the bar between two reports: moved on by the time left, never past the next few percent or backwards)
			double reported = -1, shown = 0;
			ULONGLONG reported_at = 0;
		};
		window *g_window = nullptr;

		std::wstring text_of(HWND h)
		{
			std::wstring s(size_t(GetWindowTextLengthW(h)) + 1, 0);
			s.resize(size_t(GetWindowTextW(h, s.data(), int(s.size()))));
			return s;
		}

		// (only when it changes: no flicker)
		void set_text(HWND h, const std::wstring &s)
		{
			if (text_of(h) != s)
				SetWindowTextW(h, s.c_str());
		}

		void lay_out(window &w)
		{
			const UINT dpi = GetDpiForWindow(w.hwnd);
			auto px = [&](int v) { return MulDiv(v, int(dpi), 96); };
			if (w.font != nullptr)
				DeleteObject(w.font), DeleteObject(w.big);
			w.font = CreateFontW(-px(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
			w.big = CreateFontW(-px(18), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
			RECT c;
			GetClientRect(w.hwnd, &c);
			const int m = px(20), width = c.right - 2 * m, button = px(96), high = px(28);
			MoveWindow(w.label, m, px(16), width, px(20), TRUE);
			MoveWindow(w.folder, m, px(40), width - button - px(8), high, TRUE);
			MoveWindow(w.browse, m + width - button, px(40), button, high, TRUE);
			MoveWindow(w.found, m, px(76), width, px(40), TRUE);
			MoveWindow(w.title, m, px(130), width, px(26), TRUE);
			MoveWindow(w.bar, m, px(162), width, px(20), TRUE);
			MoveWindow(w.detail, m, px(190), width, px(60), TRUE);
			MoveWindow(w.start, m, px(262), px(180), px(34), TRUE);
			MoveWindow(w.stop, m + width - button, px(262), button, px(34), TRUE);
			for (HWND h : { w.label, w.folder, w.browse, w.found, w.bar, w.detail, w.start, w.stop })
				SendMessageW(h, WM_SETFONT, WPARAM(w.font), TRUE);
			SendMessageW(w.title, WM_SETFONT, WPARAM(w.big), TRUE);
		}

		void set_marquee(window &w, bool on)
		{
			if (w.marquee == on)
				return;
			w.marquee = on;
			const LONG_PTR style = GetWindowLongPtrW(w.bar, GWL_STYLE);
			SetWindowLongPtrW(w.bar, GWL_STYLE, on ? style | PBS_MARQUEE : style & ~LONG_PTR(PBS_MARQUEE));
			SendMessageW(w.bar, PBM_SETMARQUEE, on, 30);
		}

		// What the folder is, and whether the button can be pressed
		bool look_at_folder(window &w, setup::install &in)
		{
			const std::wstring given = text_of(w.folder);
			std::string why;
			bool ok = false;
			std::wstring line, button = L"Make and set up";
			if (given.empty())
				line = L"Choose the folder Phoenix is installed in.";
			else if (!setup::find(given, in, why))
				line = wide(why);
			else if (!is_folder(exe_folder() + L"\\models-hdcube") && !upscale::missing_files(upscaler_folder(w.o), L"realesrgan-hdcube-x4").empty())
				line = L"Part of this tool is missing. Unzip the whole zip into a folder and run it from there.";
			else
			{
				ok = true;
				ULARGE_INTEGER free_bytes = {};
				GetDiskFreeSpaceExW(in.bootloader.c_str(), &free_bytes, nullptr, nullptr);
				line = L"HiFi XI found. " + std::to_wstring(free_bytes.QuadPart >> 30) + L" GB free; the pack is about 7 GB, and making it needs about 17 GB free.";
				if (is_file(in.pack + L"\\pack.idx"))
				{
					bool read = false;
					const std::vector<std::string> p = lines_of(in.pack + L"\\progress.txt", read);
					const bool whole = read && !p.empty() && p[0].rfind("texpack heights", 0) == 0 && value_of(p, "state") == "finished";
					button = whole ? L"Update" : L"Continue";
				}
			}
			set_text(w.found, line);
			set_text(w.start, button);
			EnableWindow(w.start, ok && !w.working);
			return ok;
		}

		void begin(window &w)
		{
			setup::install in;
			if (w.working || !look_at_folder(w, in))
				return;
			if (!w.o.yes && !have_upscaler(w.o) &&
				MessageBoxW(w.hwnd,
					L"The textures are made bigger by Real-ESRGAN, a free program that isn't included here.\n\n"
					L"Download it now from its authors' page on GitHub (43 MB)? The file is checked before it's used.\n\n"
					L"Licences: BSD-3-Clause and MIT.\ngithub.com/xinntao/Real-ESRGAN",
					L"HiFi XI Texture Pack", MB_YESNO | MB_ICONQUESTION) != IDYES)
				return;
			if (w.worker.joinable())
				w.worker.join();
			g_stop = false;
			show(status());
			w.working = true;
			w.reported = -1, w.shown = 0;
			EnableWindow(w.start, FALSE);
			EnableWindow(w.folder, FALSE);
			EnableWindow(w.browse, FALSE);
			EnableWindow(w.stop, TRUE);
			SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED); // (the PC stays awake while it works)
			w.worker = std::thread(work, w.o, in);
		}

		std::wstring time_left(double s)
		{
			const long minutes = std::lround(s / 60);
			if (minutes < 1)
				return L"Less than a minute left";
			if (minutes < 90)
				return L"About " + std::to_wstring(minutes) + (minutes == 1 ? L" minute left" : L" minutes left");
			return L"About " + std::to_wstring(minutes / 60) + L" h " + std::to_wstring(minutes % 60) + L" min left";
		}

		void tick(window &w)
		{
			if (!w.working)
				return;
			status s;
			{
				std::lock_guard<std::mutex> hold(g_lock);
				s = g_status;
			}
			set_text(w.title, s.title);
			if (s.end == ending::none)
			{
				const ULONGLONG now = GetTickCount64();
				if (s.percent != w.reported)
				{
					// (a step's first report starts the bar again)
					if (w.reported < 0 || s.percent < w.reported)
						w.shown = std::max(0.0, s.percent);
					w.reported = s.percent, w.reported_at = now;
				}
				set_marquee(w, s.percent < 0 && !s.waiting);
				double left = s.eta_s;
				if (s.percent >= 0)
				{
					double at = s.percent;
					if (s.eta_s > 0 && !s.waiting)
					{
						const double since = double(now - w.reported_at) / 1000;
						left = std::max(0.0, s.eta_s - since);
						at = std::min({ at + (100 - at) * since / s.eta_s, at + 4, 99.0 });
					}
					w.shown = std::max(w.shown, at);
					SendMessageW(w.bar, PBM_SETPOS, WPARAM(std::lround(w.shown * 10)), 0);
				}
				std::wstring line = s.detail;
				if (s.percent >= 0)
					line = std::to_wstring(int(w.shown)) + L"%" + (line.empty() ? L"" : L"   " + line);
				if (left >= 0 && !s.waiting && s.detail.empty())
					line += L"   " + time_left(left);
				set_text(w.detail, line);
				return;
			}
			w.worker.join();
			w.working = false;
			w.code = s.code;
			SetThreadExecutionState(ES_CONTINUOUS);
			set_marquee(w, false);
			SendMessageW(w.bar, PBM_SETPOS, s.end == ending::done ? 1000 : WPARAM(std::lround(w.shown * 10)), 0);
			set_text(w.detail, s.detail);
			EnableWindow(w.folder, TRUE);
			EnableWindow(w.browse, TRUE);
			EnableWindow(w.stop, FALSE);
			setup::install in;
			look_at_folder(w, in);
			if (w.closing || w.o.yes)
				DestroyWindow(w.hwnd);
			else if (s.end != ending::stopped)
			{
				FLASHWINFO f = { sizeof(f), w.hwnd, FLASHW_TRAY | FLASHW_TIMERNOFG, 3, 0 };
				FlashWindowEx(&f);
			}
		}

		void pick_folder(window &w)
		{
			IFileOpenDialog *d = nullptr;
			if (FAILED(CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d))))
				return;
			d->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
			d->SetTitle(L"The folder Phoenix is installed in");
			IShellItem *item = nullptr;
			if (SUCCEEDED(d->Show(w.hwnd)) && SUCCEEDED(d->GetResult(&item)))
			{
				wchar_t *path = nullptr;
				if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
				{
					SetWindowTextW(w.folder, path);
					CoTaskMemFree(path);
				}
				item->Release();
			}
			d->Release();
		}

		LRESULT CALLBACK on_message(HWND h, UINT m, WPARAM a, LPARAM b)
		{
			window &w = *g_window;
			switch (m)
			{
			case WM_COMMAND:
				if (LOWORD(a) == kBrowse)
					pick_folder(w);
				else if (LOWORD(a) == kStart)
					begin(w);
				else if (LOWORD(a) == kStop)
				{
					g_stop = true;
					EnableWindow(w.stop, FALSE);
				}
				else if (LOWORD(a) == kFolder && HIWORD(a) == EN_CHANGE && w.start != nullptr)
				{
					setup::install in;
					look_at_folder(w, in);
				}
				return 0;
			case WM_TIMER:
				tick(w);
				return 0;
			case WM_CTLCOLORSTATIC:
				SetBkMode(HDC(a), TRANSPARENT);
				return LRESULT(GetSysColorBrush(COLOR_WINDOW));
			case WM_DPICHANGED:
			{
				const RECT *r = reinterpret_cast<const RECT *>(b);
				SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
				lay_out(w);
				return 0;
			}
			case WM_CLOSE:
				if (!w.working)
					DestroyWindow(h);
				else if (!w.closing && MessageBoxW(h, L"Stop making the textures and close?\n\nWhat's finished is kept, and you can go on later.", L"HiFi XI Texture Pack",
											   MB_YESNO | MB_ICONQUESTION) == IDYES)
				{
					w.closing = true;
					g_stop = true;
					EnableWindow(w.stop, FALSE);
				}
				return 0;
			case WM_QUERYENDSESSION:
				g_stop = true;
				return TRUE;
			case WM_DESTROY:
				PostQuitMessage(0);
				return 0;
			}
			return DefWindowProcW(h, m, a, b);
		}
	}

	// ---- run: the same steps with no window, for HiFi XI's menu (src\pack\maker.cpp). While it works it holds the mutex
	// kRunning, and it says how far it is in the pack folder's making.txt; the stop file stops it. It outlives the game.
	// (written beside it, then moved over it: a reader never sees half of it)
	static bool replace_making(const std::wstring &pack, const std::string &text)
	{
		const std::wstring part = pack + L"\\making.new";
		return bk::write_file(part, text.data(), text.size()) && MoveFileExW(part.c_str(), (pack + L"\\making.txt").c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
	}

	int run_all(options &o)
	{
		setup::install in;
		std::string why;
		if (!setup::find(!o.ashita.empty() ? o.ashita : setup::guess(), in, why))
		{
			say("%s", why.c_str());
			return kFailed;
		}
		// (tests: another name, as maker.cpp's lock_name)
		wchar_t lock[128] = L"";
		const DWORD n = GetEnvironmentVariableW(L"HIFIXI_TEXPACK_LOCK", lock, 128);
		HANDLE only_one = CreateMutexW(nullptr, TRUE, n > 0 && n < 128 ? lock : kRunning);
		if (only_one == nullptr || GetLastError() == ERROR_ALREADY_EXISTS)
		{
			say("The textures are being made already.");
			return kFailed;
		}
		o.headless = true;
		CreateDirectoryW(in.pack.c_str(), nullptr);
		auto write = [&](const status &s) {
			const char *state = s.end == ending::done ? "done" : s.end == ending::stopped ? "stopped" : s.end == ending::failed ? "failed" : s.waiting ? "waiting" : "making";
			char head[96];
			std::snprintf(head, sizeof(head), "state: %s\r\npercent: %.2f\r\neta_s: %.0f\r\n", state, s.percent, s.eta_s);
			const std::string text = head + ("title: " + narrow(s.title)) + "\r\ndetail: " + narrow(s.detail) + "\r\n";
			static std::string last;
			if (text != last && replace_making(in.pack, text))
				last = text;
		};
		status first;
		first.title = L"Starting";
		show(first);
		write(first);
		const std::wstring stop_file = in.pack + L"\\stop";
		std::thread worker(work, o, in);
		status s;
		for (;;)
		{
			{
				std::lock_guard<std::mutex> hold(g_lock);
				s = g_status;
			}
			if (s.end != ending::none)
				break;
			write(s);
			if (is_file(stop_file))
				g_stop = true;
			Sleep(300);
		}
		worker.join();
		DeleteFileW(stop_file.c_str());
		write(s);
		say("%s: %s", narrow(s.title).c_str(), narrow(s.detail).c_str());
		CloseHandle(only_one);
		return s.code;
	}

	int gui(options &o)
	{
		// (double-clicked where Windows gives a console program its own console: gone, it's only ours)
		DWORD ids[2];
		if (GetConsoleWindow() != nullptr && GetConsoleProcessList(ids, 2) == 1)
			FreeConsole();
		if (o.threads == 0)
			o.threads = std::thread::hardware_concurrency() > 2 ? std::thread::hardware_concurrency() - 2 : 1;
		if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
			return kFailed;
		INITCOMMONCONTROLSEX cc = { sizeof(cc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES };
		InitCommonControlsEx(&cc);
		static window w;
		w.o = o;
		g_window = &w;
		HINSTANCE self = GetModuleHandleW(nullptr);
		WNDCLASSEXW wc = { sizeof(wc) };
		wc.lpfnWndProc = on_message;
		wc.hInstance = self;
		wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
		wc.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
		wc.hbrBackground = HBRUSH(COLOR_WINDOW + 1);
		wc.lpszClassName = L"hifixi-texpack";
		RegisterClassExW(&wc);
		const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
		w.hwnd = CreateWindowExW(0, wc.lpszClassName, L"HiFi XI Texture Pack", style, CW_USEDEFAULT, CW_USEDEFAULT, 100, 100, nullptr, nullptr, self, nullptr);
		if (w.hwnd == nullptr)
			return kFailed;
		const UINT dpi = GetDpiForWindow(w.hwnd);
		RECT r = { 0, 0, MulDiv(560, int(dpi), 96), MulDiv(316, int(dpi), 96) };
		AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
		SetWindowPos(w.hwnd, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
		auto add = [&](const wchar_t *cls, const wchar_t *text, DWORD s, int id, DWORD ex = 0) {
			return CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | s, 0, 0, 10, 10, w.hwnd, HMENU(INT_PTR(id)), self, nullptr);
		};
		std::wstring at = no_slash(!o.ashita.empty() ? o.ashita : o.ffxi);
		if (at.empty())
			at = setup::guess();
		w.label = add(L"STATIC", L"Phoenix's folder", 0, 0);
		w.folder = add(L"EDIT", at.c_str(), WS_TABSTOP | ES_AUTOHSCROLL, kFolder, WS_EX_CLIENTEDGE);
		w.browse = add(L"BUTTON", L"Browse...", WS_TABSTOP, kBrowse);
		w.found = add(L"STATIC", L"", SS_NOPREFIX, 0);
		w.title = add(L"STATIC", L"Sharper textures, made from your own game files", SS_NOPREFIX, 0);
		w.bar = add(PROGRESS_CLASSW, L"", 0, kBar);
		w.detail = add(L"STATIC", L"It takes about 45 minutes on a fast graphics card, longer on a slower one. Close the game first.", SS_NOPREFIX, 0);
		w.start = add(L"BUTTON", L"Make and set up", WS_TABSTOP | BS_DEFPUSHBUTTON, kStart);
		w.stop = add(L"BUTTON", L"Stop", WS_TABSTOP | WS_DISABLED, kStop);
		SendMessageW(w.bar, PBM_SETRANGE32, 0, 1000);
		lay_out(w);
		setup::install in;
		const bool ready = look_at_folder(w, in);
		// (a test, told by its own lock's name, shows no window at all: one on the taskbar looked like a pack being made again)
		const bool test = GetEnvironmentVariableW(L"HIFIXI_TEXPACK_LOCK", nullptr, 0) != 0;
		ShowWindow(w.hwnd, test ? SW_HIDE : o.yes ? SW_SHOWMINNOACTIVE : SW_SHOWNORMAL);
		SetTimer(w.hwnd, kTimer, 250, nullptr);
		if (o.yes)
		{
			if (!ready)
			{
				say("%s", narrow(text_of(w.found)).c_str());
				w.code = kFailed;
				DestroyWindow(w.hwnd);
			}
			else
				begin(w);
		}
		MSG msg;
		while (GetMessageW(&msg, nullptr, 0, 0) > 0)
			if (!IsDialogMessageW(w.hwnd, &msg))
			{
				TranslateMessage(&msg);
				DispatchMessageW(&msg);
			}
		if (w.worker.joinable())
		{
			g_stop = true;
			w.worker.join();
		}
		if (o.yes)
		{
			std::lock_guard<std::mutex> hold(g_lock);
			say("%s: %s", narrow(g_status.title).c_str(), narrow(g_status.detail).c_str());
		}
		CoUninitialize();
		return w.code;
	}
}
