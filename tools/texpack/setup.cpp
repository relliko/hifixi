// hifixi-texpack setup: the pack in <Ashita>\bootloader\hifixi-pack put to use. HiFi XI reads it from there by itself: it
// isn't an XIPivot overlay and is never listed as one. What's changed: [textures] pack=1 and height=1 in HiFi XI's
// settings, and the old hifi-textures overlay (the big files the pack replaces) out of XIPivot's list. The game must be
// closed: HiFi XI and XIPivot read those files when it starts.

#include "setup.hpp"
#include "shared.hpp"
#include <algorithm>
#include <cstring>

namespace hifi::texpack
{
	namespace setup
	{
		namespace
		{
			const char *kOldOverlay = "hifi-textures";

			bool has_text(const std::vector<uint8_t> &bytes, const char *text)
			{
				return std::search(bytes.begin(), bytes.end(), text, text + std::strlen(text)) != bytes.end();
			}

			std::string trim(const std::string &s)
			{
				const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
				return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
			}

			bool same_text(const std::string &a, const std::string &b) { return _stricmp(a.c_str(), b.c_str()) == 0; }

			// A copy beside the file, named by the time
			bool back_up(const std::wstring &path, std::wstring &copy)
			{
				SYSTEMTIME t;
				GetLocalTime(&t);
				wchar_t tail[64];
				std::swprintf(tail, 64, L".before-texpack-%04u%02u%02u-%02u%02u%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
				copy = path + tail;
				return CopyFileW(path.c_str(), copy.c_str(), FALSE) != 0;
			}

			// Written beside the file, then moved over it
			bool replace_text(const std::wstring &path, const std::string &text)
			{
				const std::wstring part = path + L".texpack-new";
				if (!bk::write_file(part, text.data(), text.size()))
					return false;
				if (MoveFileExW(part.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
					return true;
				DeleteFileW(part.c_str());
				return false;
			}

			std::string setting(const std::wstring &ini, const wchar_t *section, const wchar_t *key)
			{
				wchar_t v[64] = L"";
				GetPrivateProfileStringW(section, key, L"", v, 64, ini.c_str());
				return trim(narrow(v));
			}
		}

		bool find(const std::wstring &given, install &out, std::string &why)
		{
			std::wstring root;
			for (std::wstring f = no_slash(given); !f.empty(); f = up(f))
				if (ffxi_like(f + L"\\SquareEnix\\FINAL FANTASY XI"))
				{
					root = f;
					break;
				}
			if (root.empty())
			{
				why = "This isn't Phoenix's folder. Choose the one with bootloader, plugins and SquareEnix in it.";
				return false;
			}
			out.ashita = root;
			out.ffxi = root + L"\\SquareEnix\\FINAL FANTASY XI";
			out.bootloader = root + L"\\bootloader";
			out.pack = out.bootloader + L"\\hifixi-pack";
			out.settings = root + L"\\config\\hifixi\\settings.ini";
			out.pivot_ini = root + L"\\config\\pivot\\pivot.ini";
			std::vector<uint8_t> dll;
			if (!is_folder(out.bootloader) || !bk::read_file(root + L"\\plugins\\hifixi.dll", dll))
			{
				why = "HiFi XI isn't installed in this folder. Install it first, then come back.";
				return false;
			}
			// (the DLL has no version number to read: the menu's name for the relief came with the heights, in 0.68)
			if (!has_text(dll, "Relief from the texture pack"))
			{
				why = "This HiFi XI is too old for the textures. Update it to 0.68 or newer first.";
				return false;
			}
			return true;
		}

		std::wstring guess()
		{
			std::wstring usual = L"C:\\Games\\PhoenixXI";
			for (std::wstring f = exe_folder(); !f.empty(); f = up(f))
				if (ffxi_like(f + L"\\SquareEnix\\FINAL FANTASY XI"))
					return f;
			return ffxi_like(usual + L"\\SquareEnix\\FINAL FANTASY XI") ? usual : std::wstring();
		}

		bool unlist_overlay(const std::string &ini, const std::string &overlay, std::string &out)
		{
			out.clear();
			bool in_list = false, found = false;
			uint32_t next = 0;
			for (size_t at = 0; at < ini.size();)
			{
				size_t end = ini.find('\n', at);
				end = end == std::string::npos ? ini.size() : end + 1;
				const std::string line = ini.substr(at, end - at), bare = trim(line);
				at = end;
				if (!bare.empty() && bare[0] == '[')
					in_list = same_text(bare, "[overlays]");
				const size_t eq = line.find('=');
				const std::string key = eq == std::string::npos ? std::string() : trim(line.substr(0, eq));
				if (!in_list || !all_digits(key))
				{
					out += line;
					continue;
				}
				if (same_text(trim(line.substr(eq + 1)), overlay))
				{
					found = true;
					continue;
				}
				out += found ? std::to_string(next) + line.substr(eq) : line;
				next++;
			}
			if (!found)
				out = ini;
			return found;
		}

		bool apply(const install &in, std::vector<std::string> &did, std::string &why)
		{
			if (!pk::load(with_slash(in.pack), nullptr, why))
			{
				why = "The pack in " + narrow(in.pack) + " can't be used: " + why;
				return false;
			}
			did.push_back("The pack is in " + narrow(in.pack) + ".");

			// HiFi XI's settings
			if (!is_file(in.settings))
			{
				// (HiFi XI makes the file the first time it starts, from the old World FX settings when there are any: one made
				// here would stop that, so only where there are none)
				wchar_t probe[8] = L"";
				if (GetPrivateProfileSectionW(L"FFXI_WORLDFX", probe, 8, (in.bootloader + L"\\ReShade.ini").c_str()) != 0)
				{
					why = "HiFi XI hasn't been started yet. Start the game once, close it, then press the button again.";
					return false;
				}
				CreateDirectoryW((in.ashita + L"\\config").c_str(), nullptr);
				CreateDirectoryW(up(in.settings).c_str(), nullptr);
				const std::string text = "; HiFi XI's settings.\r\n\r\n[hifixi]\r\npreset=custom\r\n\r\n[worldfx]\r\n\r\n[textures]\r\npack=1\r\nheight=1\r\n";
				if (!bk::write_file(in.settings, text.data(), text.size()))
				{
					why = "HiFi XI's settings can't be written (" + narrow(in.settings) + ").";
					return false;
				}
				did.push_back("The pack and its relief are turned on in HiFi XI.");
			}
			else if (setting(in.settings, L"textures", L"pack") != "1" || setting(in.settings, L"textures", L"height") != "1")
			{
				std::wstring copy;
				if (!back_up(in.settings, copy) || !WritePrivateProfileStringW(L"textures", L"pack", L"1", in.settings.c_str()) ||
					!WritePrivateProfileStringW(L"textures", L"height", L"1", in.settings.c_str()))
				{
					why = "HiFi XI's settings can't be changed (" + narrow(in.settings) + ").";
					return false;
				}
				did.push_back("The pack and its relief are turned on in HiFi XI (the settings before: " + narrow(copy) + ").");
			}
			else
				did.push_back("The pack and its relief were on in HiFi XI already.");

			// XIPivot's list
			std::vector<uint8_t> bytes;
			std::string changed;
			if (is_file(in.pivot_ini) && !bk::read_file(in.pivot_ini, bytes))
			{
				why = "XIPivot's list can't be read (" + narrow(in.pivot_ini) + ").";
				return false;
			}
			if (unlist_overlay(std::string(bytes.begin(), bytes.end()), kOldOverlay, changed))
			{
				std::wstring copy;
				if (!back_up(in.pivot_ini, copy) || !replace_text(in.pivot_ini, changed))
				{
					why = "XIPivot's list can't be changed (" + narrow(in.pivot_ini) + ").";
					return false;
				}
				did.push_back("The old hifi-textures overlay is out of XIPivot's list (the list before: " + narrow(copy) + "). Its files are still there.");
			}
			return true;
		}
	}

	int set_up(options &o)
	{
		setup::install in;
		std::string why;
		if (!setup::find(!o.ashita.empty() ? o.ashita : !o.ffxi.empty() ? o.ffxi : setup::guess(), in, why))
		{
			say("%s (--ashita gives the folder.)", why.c_str());
			return kFailed;
		}
		if (!o.ignore_game)
			if (const std::string g = game_running(L"", &o.game_names); !g.empty())
			{
				say("Not now: %s. Close the game first.", g.c_str());
				return kGameStarted;
			}
		std::vector<std::string> did;
		const bool ok = setup::apply(in, did, why);
		for (const std::string &line : did)
			say("%s", line.c_str());
		if (!ok)
			say("%s", why.c_str());
		return ok ? kDone : kFailed;
	}
}
