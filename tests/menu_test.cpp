/*
 * HiFi XI's menu (src/ui/menu) drawn with a fake GUI that records what's drawn and clicks one widget when asked, on
 * its own settings in a folder of its own (made, as in the game, from a ReShade.ini there):
 *   - the settings file made from ReShade.ini's [FFXI_WORLDFX] ([worldfx], preset custom), ReShade.ini untouched; a
 *     file HiFi XI 0.10 left (its [mine] copy, the preset Mine) tidied: the copy out, the preset custom;
 *   - every tab drawn, every ImGui begin and push matched by its end and pop (ImGui stops the game otherwise);
 *   - each tab's own settings on it; a setting that needs another greyed out while that's off;
 *   - a preset picked: its values saved and it shown picked; above 60 fps on in every preset; the six speed-ups
 *     off and out of the menu (turned off in a file that had them on, again in 0.66);
 *   - a slider moved: saved, and the preset Custom; the search finding settings by name and description;
 *   - your own presets: saved by name from the dropdown's row (a file in presets\), in the dropdown, picked back,
 *     updated under the same name, deleted; names that can't be one refused;
 *   - the Upscaling tab with what FSR and frame generation are doing; a line under each section's heading; the
 *     weather debug on Advanced; settings waiting for the next start said under the presets; right-click "Reset to
 *     default"; Custom saying the preset it was changed from, what's changed, and "Back to" it;
 *   - the texture pack's setting (src/pack/pack_module): hidden without a pack folder, in the Game tab and in a search,
 *     its section there with the steps to get a pack (M7); a pack being made (progress.txt, pack.lock): its line in the
 *     section and in /hifi textures status, a damaged progress.txt ignored, build_line's other states;
 *     shown once the module has found one, with its lines under it and the Files line, its help naming scenery and
 *     characters; the Off preset sets it 0, the
 *     others leave it; a click saves it and makes the preset Custom; drawing the menu makes no file, DXGI or streamer
 *     call of the module's.
 *
 *   build\menu_test.exe     (from this folder: it works in build\test\menu)
 */

#include "../src/ui/menu.hpp"
#include "../src/backend/backend.hpp"
#include "../src/game/game.hpp"
#include "../src/host/passes.hpp"
#include "../src/pack/maker.hpp"
#include "../src/pack/memwatch.hpp"
#include "../src/pack/pack_module.hpp"
#include "../src/render/worldfx_core.hpp"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern "C" int __cdecl worldfx_setting(const char *key, char *out, uint32_t size);
extern "C" void __cdecl worldfx_weather(const uint32_t *words, uint32_t count);

namespace
{
	int failures = 0;
	void check(bool ok, const char *what)
	{
		std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
		if (!ok)
			failures++;
	}

	// The fake GUI: what's drawn, in order (texts, and widgets as "[label]", a picked one "[label]*", a greyed one
	// "~label"), one widget to click or slider to move, and how deep each begin/push is
	namespace fake
	{
		std::vector<std::string> drawn;
		std::string click, slide;
		float slide_to = 0.0f;
		int windows = 0, children = 0, ids = 0, disabled = 0, greyed_depth = 0, combos = 0;
		std::string type_into, type_text; // (an input box, by its hint, given this text once)
		std::string last_label, open_context; // (the last widget drawn; the one whose right-click menu opens once)
		int popups = 0;
		std::vector<std::string> tips; // (the tooltips given, apart: they aren't drawn until hovered)
		bool unbalanced = false;
		std::vector<std::string> commands;

		void widget(const char *label, bool selected = false)
		{
			last_label = label;
			drawn.push_back(std::string(greyed_depth > 0 ? "~" : "[") + label + (greyed_depth > 0 ? "" : "]") + (selected ? "*" : ""));
		}
		bool clicked(const char *label)
		{
			if (!click.empty() && click == label)
			{
				click.clear();
				return true;
			}
			return false;
		}
		void reset()
		{
			drawn.clear();
			commands.clear();
			tips.clear();
		}
		bool has(const char *text)
		{
			for (const std::string &s : drawn)
				if (s.find(text) != std::string::npos)
					return true;
			return false;
		}
	}

	hifi::ui::gui make_gui()
	{
		hifi::ui::gui g;
		g.begin = [](const char *title, bool *, float, float) { fake::windows++; fake::drawn.push_back(std::string("window ") + title); return true; };
		g.end = [] { fake::unbalanced |= --fake::windows < 0; };
		g.begin_child = [](const char *, float, float, bool) { fake::children++; return true; };
		g.end_child = [] { fake::unbalanced |= --fake::children < 0; };
		g.same_line = [] {};
		g.separator = [] {};
		g.spacing = [] {};
		g.set_next_item_width = [](float) {};
		g.available_width = [] { return 500.0f; };
		g.push_id = [](const char *) { fake::ids++; };
		g.pop_id = [] { fake::unbalanced |= --fake::ids < 0; };
		g.begin_disabled = [](bool d) { fake::disabled++; if (d) fake::greyed_depth++; };
		g.end_disabled = [] { fake::unbalanced |= --fake::disabled < 0; if (fake::greyed_depth > fake::disabled) fake::greyed_depth = fake::disabled; };
		g.text = [](const char *s) { fake::drawn.push_back(s); };
		g.text_colored = [](const float *, const char *s) { fake::drawn.push_back(s); };
		g.text_disabled = [](const char *s) { fake::drawn.push_back(s); };
		g.text_wrapped = [](const char *s) { fake::drawn.push_back(s); };
		g.selectable = [](const char *label, bool selected) { fake::widget(label, selected); return fake::clicked(label); };
		g.button = [](const char *label) { fake::widget(label); return fake::clicked(label); };
		g.toggle_button = [](const char *label, bool selected) { fake::widget(label, selected); return fake::clicked(label); };
		g.checkbox = [](const char *label, bool *v) {
			fake::widget(label, *v);
			if (!fake::clicked(label))
				return false;
			*v = !*v;
			return true;
		};
		g.slider_float = [](const char *label, float *v, float, float, const char *) {
			fake::widget(label);
			if (fake::slide.empty() || fake::slide != label)
				return false;
			fake::slide.clear();
			*v = fake::slide_to;
			return true;
		};
		g.slider_int = [](const char *label, int *, int, int) { fake::widget(label); return false; };
		g.color_edit3 = [](const char *label, float *) { fake::widget(label); return false; };
		g.progress = [](float, const char *words) { fake::widget(words); };
		g.input_text = [](const char *, const char *hint, char *buffer, size_t size) {
			fake::drawn.push_back(std::string("input ") + hint);
			if (fake::type_into.empty() || fake::type_into != hint)
				return false;
			fake::type_into.clear();
			std::snprintf(buffer, size, "%s", fake::type_text.c_str());
			return true;
		};
		g.begin_combo = [](const char *, const char *preview) { fake::combos++; fake::drawn.push_back(std::string("combo ") + preview); return true; };
		g.end_combo = [] { fake::unbalanced |= --fake::combos < 0; };
		g.tooltip = [](const char *text) { fake::tips.push_back(text); };
		g.begin_context = [](const char *) {
			if (fake::open_context.empty() || fake::open_context != fake::last_label)
				return false;
			fake::open_context.clear();
			fake::popups++;
			return true;
		};
		g.end_popup = [] { fake::unbalanced |= --fake::popups < 0; };
		g.command = [](const char *text) { fake::commands.push_back(text); };
		return g;
	}

	std::string read_all(const std::wstring &path)
	{
		std::string s;
		if (FILE *f = nullptr; _wfopen_s(&f, path.c_str(), L"rb") == 0 && f != nullptr)
		{
			char buffer[4096];
			size_t n;
			while ((n = fread(buffer, 1, sizeof(buffer), f)) != 0)
				s.append(buffer, n);
			fclose(f);
		}
		return s;
	}

	float value(const char *key)
	{
		float v[3] = {};
		worldfx::get_setting(key, v);
		return v[0];
	}

	std::string saved(const char *key)
	{
		char out[64] = "";
		return worldfx_setting(key, out, sizeof(out)) == 1 ? std::string(out) : std::string("(none)");
	}
}

int main()
{
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	// A folder of its own, with the old setup's ReShade.ini (some of Alex's settings, others left to their defaults)
	wchar_t here[MAX_PATH] = L"";
	GetFullPathNameW(L"build\\test\\menu", MAX_PATH, here, nullptr);
	CreateDirectoryW(L"build\\test", nullptr);
	CreateDirectoryW(here, nullptr);
	const std::wstring folder = std::wstring(here) + L"\\", settings_file = folder + L"config\\hifixi\\settings.ini", reshade_ini = folder + L"ReShade.ini";
	DeleteFileW(settings_file.c_str());
	const std::string old_ini = "[FFXI_WORLDFX]\r\nAOStrength=0\r\nGrass=1\r\nGrassDistance=80\r\nGrassHueR=0.3259837\r\nGrassHueG=0.42704624\r\n"
		"GrassHueB=0.23555931\r\nGrassTuft=12\r\nSunShadows=0.5\r\nSky=1\r\n\r\n[GENERAL]\r\nPerformanceMode=1\r\n";
	if (FILE *f = nullptr; _wfopen_s(&f, reshade_ini.c_str(), L"wb") == 0 && f != nullptr)
	{
		fwrite(old_ini.data(), 1, old_ini.size(), f);
		fclose(f);
	}
	// The addons HiFi XI took over, their settings as they keep them (Ashita's folder: this one's parent): hifps's,
	// drawcull's for two characters (the one saved last is taken)
	const std::wstring root = std::wstring(here).substr(0, std::wstring(here).find_last_of(L'\\') + 1);
	auto write_text = [](const std::wstring &path, const std::string &text) {
		for (size_t at = path.find(L'\\', 3); at != std::wstring::npos; at = path.find(L'\\', at + 1))
			CreateDirectoryW(path.substr(0, at).c_str(), nullptr);
		if (FILE *f = nullptr; _wfopen_s(&f, path.c_str(), L"wb") == 0 && f != nullptr)
		{
			fwrite(text.data(), 1, text.size(), f);
			fclose(f);
		}
	};
	write_text(root + L"config\\addons\\hifps\\settings.lua", "-- hifps settings\nreturn {\n    enabled      = true,     -- run above 60fps\n"
		"    limit        = 0,      -- frame cap\n    counter      = false,\n    exp = {\n        ashita    = true,\n        walls     = true,\n"
		"        glows     = false,\n        sse       = false,\n    },\n    gfx = {\n        lamps = 1.25,\n        moon  = 1.00,\n    },\n};\n");
	write_text(root + L"config\\addons\\drawcull\\Other_1\\settings.lua", "require('common');\nlocal settings = T{ };\nsettings[\"world\"] = 1;\nreturn settings;\n");
	Sleep(50);
	write_text(root + L"config\\addons\\drawcull\\Relli_1542\\settings.lua", "require('common');\n\nlocal settings = T{ };\nsettings[\"lod\"] = 10;\n"
		"settings[\"frustum\"] = true;\nsettings[\"entity\"] = 10;\nsettings[\"world\"] = 5;\nsettings[\"square\"] = true;\nsettings[\"vis\"] = true;\n\nreturn settings;\n");
	// 0. A settings file as HiFi XI 0.10 left it (a copy of the old setup's, [mine], and the preset Mine): tidied
	{
		CreateDirectoryW((folder + L"config").c_str(), nullptr);
		CreateDirectoryW((folder + L"config\\hifixi").c_str(), nullptr);
		const std::string v010 = "; HiFi XI's settings.\n\n[hifixi]\npreset=mine\naddons=1\n\n[worldfx]\nAOStrength=0\nGrass=1\nGrassDistance=80\n"
			"SunShadows=0.5\nSky=1\n\n[mine]\nAOStrength=0\nGrass=1\nGrassDistance=80\nSunShadows=0.5\nSky=1\nhifps.limit=0\n";
		if (FILE *f = nullptr; _wfopen_s(&f, settings_file.c_str(), L"wb") == 0 && f != nullptr)
		{
			fwrite(v010.data(), 1, v010.size(), f);
			fclose(f);
		}
		check(hifi::backend::start_settings_only(settings_file.c_str(), folder.c_str()), "the settings alone started on a file HiFi XI 0.10 left");
		const std::string s = read_all(settings_file);
		check(hifi::backend::preset() == "custom" && s.find("[mine]") == std::string::npos && s.find("SunShadows=0.5") != std::string::npos,
			"tidied: its [mine] copy taken out, the preset custom, [worldfx] as it was");
		check(read_all(reshade_ini) == old_ini, "ReShade.ini as it was");
		DeleteFileW(settings_file.c_str());
	}

	check(hifi::backend::start_settings_only(settings_file.c_str(), folder.c_str()), "the settings alone started (no hooks)");

	// 1. Made from ReShade.ini
	{
		const std::string s = read_all(settings_file);
		check(s.find("[worldfx]") != std::string::npos && s.find("[mine]") == std::string::npos && s.find("preset=custom") != std::string::npos,
			"its settings file made from ReShade.ini: [worldfx], preset custom");
		check(value("GrassDistance") == 80.0f && value("SunShadows") == 0.5f && value("AOStrength") == 0.0f && value("Sky") == 1.0f,
			"the old setup's values in use");
		check(read_all(reshade_ini) == old_ini, "ReShade.ini as it was");
		check(saved("GrassTuft") == "12" && saved("LampGlow") == "(none)", "worldfx_setting: what's set, and nothing for what isn't");
	}
	// HiFi XI's own options (what hifps and drawcull did): taken from the addons' settings once, in their own sections
	{
		auto option = [](const char *section, const char *key) {
			std::string v;
			return hifi::backend::option(section, key, v) ? v : std::string("(none)");
		};
		check(option("hifps", "enabled") == "1" && option("hifps", "limit") == "0" && option("hifps", "counter") == "0" && option("hifps", "exp_walls") == "0" &&
			option("hifps", "exp_ashita") == "0" && option("hifps", "exp_sse") == "0" && option("hifps", "gfx_lamps") == "(none)" && option("hifps", "exp_glows") == "(none)",
			"hifps's settings taken ([hifps]: its exp table as exp_; its gfx table, the game's own lights, and glows toggle left out)");
		check(option("hifixi", "speedups_off") == "2", "  then the speed-ups it had on (ashita, walls) turned off: out of the menu since 0.66");
		check(option("drawcull", "world") == "5" && option("drawcull", "entity") == "10" && option("drawcull", "square") == "1",
			"drawcull's taken from the character whose settings were saved last");
		check(option("display", "aspect") == "(none)" && option("display", "mipmap") == "(none)", "nothing of aspect's or mipmap's (not HiFi XI's)");
		check(read_all(settings_file).find("[mine]") == std::string::npos, "and no copy of them kept elsewhere ([mine])");
	}

	const hifi::ui::gui g = make_gui();
	bool open = true;
	auto draw = [&] {
		fake::reset();
		hifi::ui::draw_menu(g, &open);
		return !fake::unbalanced && fake::windows == 0 && fake::children == 0 && fake::ids == 0 && fake::disabled == 0 && fake::combos == 0 && fake::popups == 0;
	};

	// 2. Every tab, balanced, with its own settings on it
	struct tab_check { hifi::settings::tab t; const char *expect; };
	const tab_check tabs[] = {
		{ hifi::settings::tab::overview, "At a glance" }, { hifi::settings::tab::frame_rate, "[Answer glow, lamp, lens flare, door and character tests without waiting]" },
		{ hifi::settings::tab::distance, "[Characters and monsters]" }, { hifi::settings::tab::lighting, "[Sun shadows]" },
		{ hifi::settings::tab::world, "[Rings from moving]" }, { hifi::settings::tab::upscaling, "[Upscale the world with AMD FSR]" },
		{ hifi::settings::tab::performance, "World FX" },
		{ hifi::settings::tab::advanced, "[Direct3D 12 debug layer]" },
	};
	bool all_balanced = true, all_found = true;
	for (const tab_check &t : tabs)
	{
		hifi::ui::show_tab(t.t);
		all_balanced &= draw();
		all_found &= fake::has(t.expect);
		if (!fake::has(t.expect))
			std::printf("  (%s: no \"%s\")\n", hifi::settings::tab_name(t.t), t.expect);
	}
	check(all_balanced, "every tab drawn with its begins and pushes matched");
	check(all_found, "each tab with its own settings and text");
	hifi::ui::show_tab(hifi::settings::tab::overview);
	draw();
	check(fake::has("[Off]") && fake::has("[Balanced]") && fake::has("[High]") && fake::has("[Ultra]") && !fake::has("[Ultra]*") && !fake::has("[Mine]") &&
		fake::has("combo Custom"), "the presets in the dropdown (Off, Balanced, High, Ultra), none picked: Custom shown");
	check(fake::has("Not started"), "the overview says HiFi XI's hooks aren't in (here, none)");

	// 3. A preset picked: its values in use and saved, it picked
	fake::click = "Ultra";
	draw();
	draw();
	check(value("GrassDistance") == 140.0f && value("LampShadows") == 0.6f && value("SunCharacters") == 1.0f, "Ultra: its values in use");
	check(saved("GrassDistance") == "140" && saved("LampShadows") == "0.6" && hifi::backend::preset() == "ultra" && fake::has("[Ultra]*"),
		"Ultra's values saved, and it shown picked");
	fake::click = "Off";
	draw();
	check(value("Grass") == 0.0f && value("Water") == 0.0f && value("SunShadows") == 0.0f && value("GrassDistance") == 140.0f,
		"Off: everything off, what it leaves (the grass's distance) left");
	check(value("VisTest") == 1.0f && !hifi::game::option_on("hifps", "exp_occlusion", false) && !hifi::game::option_on("hifps", "exp_dedupe", false) &&
		hifi::game::option_on("hifps", "enabled", false), "Off: above 60 fps and the no-wait tests still on, the speed-ups still off");
	fake::click = "Balanced";
	draw();
	check(value("Grass") == 1.0f && value("Water") == 1.0f && value("SunShadows") == 0.5f && hifi::backend::preset() == "balanced",
		"Balanced: its values in use");

	// 4. A slider moved: saved, Custom
	hifi::ui::show_tab(hifi::settings::tab::world);
	fake::slide = "Distance";
	fake::slide_to = 120.0f;
	draw();
	draw();
	check(value("GrassDistance") == 120.0f && saved("GrassDistance") == "120" && hifi::backend::preset() == "custom" && fake::has("Custom"),
		"a slider moved: saved, and the preset Custom");

	// 5. Greyed out while what it needs is off
	draw();
	const bool distance_live = fake::has("[Distance]");
	fake::click = "Grass";
	draw();
	draw();
	check(distance_live && value("Grass") == 0.0f && fake::has("~Distance") && !fake::has("[Distance]"), "the grass's distance greyed out while the grass is off");
	fake::click = "Grass";
	draw();

	// 6. The search
	hifi::ui::set_search("rain");
	draw();
	check(fake::has("[Rain]") && fake::has("[How hard it rains]") && fake::has("[Wet paths and stone in rain]") && !fake::has("[Sun shadows]"),
		"the search: rain finds the rain's settings (and the wet ground's, by its name), not the sun's");
	hifi::ui::set_search("indirect light");
	draw();
	check(fake::has("[Ambient occlusion]"), "the search finds by description too");
	hifi::ui::set_search("zzzz");
	draw();
	check(fake::has("No setting has that"), "nothing found: said so");
	hifi::ui::set_search("");

	// 7. HiFi XI's own options (what hifps and drawcull did) in the menu
	hifi::ui::show_tab(hifi::settings::tab::frame_rate);
	draw();
	check(fake::has("[Run above 60 fps]") && fake::has("[Frame cap]") && !fake::has("Batch text and interface quads") &&
		!fake::has("Skip Ashita's per-draw dispatch") && !fake::has("Check what uses Ashita's per-draw events"),
		"the frame rate tab: hifps's settings, without the speed-ups (out of the menu since 0.66)");
	fake::click = "Run above 60 fps";
	draw();
	draw();
	check(fake::has("~Frame cap") && !fake::has("[Frame cap]") && hifi::game::option_on("hifps", "enabled", true) == false,
		"turned off: saved, and its cap greyed out");
	fake::click = "Run above 60 fps";
	draw();
	hifi::ui::show_tab(hifi::settings::tab::distance);
	fake::slide = "World";
	fake::slide_to = 7.0f;
	draw();
	draw();
	check(hifi::game::option_number("drawcull", "world", 0.0f) == 7.0f && hifi::backend::preset() == "custom", "a view distance slider moved: saved, Custom");
	fake::click = "Ultra";
	draw();
	check(hifi::game::option_number("drawcull", "world", 0.0f) == 7.0f, "Ultra leaves the view distance as it is");

	// 8. Weather (debug): the World tab's buttons force World FX's own weather; the look follows it, off restores the real one
	{
		uint32_t words[grass::kWeatherWords] = {};
		words[1] = grass::weather_name("fine");
		words[3] = 0x3F800000u; // (change 1.0)
		words[7] = 4;           // (the weather object read)
		worldfx_weather(words, grass::kWeatherWords);
		grass::look::weather_fx real, x;
		grass::weather w;
		worldfx::weather_look_now(real, &w);
		hifi::ui::show_tab(hifi::settings::tab::world);
		draw();
		check(!fake::has("Weather (debug)"), "the World tab without the weather debug (on Advanced now)");
		hifi::ui::show_tab(hifi::settings::tab::advanced);
		const bool balanced = draw();
		check(balanced && fake::has("Weather (debug)") && fake::has("[Off: the real weather]*") && fake::has("[Thunderstorm]") && fake::has("[Flash lightning now]") &&
			fake::has("light and fog still follow the real weather"), "the Advanced tab: Weather (debug), Off picked, a button each, the lightning, light and fog said to stay real");
		fake::click = "Thunderstorm";
		draw();
		draw();
		worldfx::weather_look_now(x, &w);
		check(worldfx::forced_weather() == "bolt" && fake::has("[Thunderstorm]*") && !fake::has("[Off: the real weather]*") && fake::has("forced to bolt"),
			"Thunderstorm clicked: forced, shown picked and said");
		check(w.name == grass::weather_name("bolt") && w.before == grass::weather_name("fine") && w.change < 0.5f, "it fades over from the real weather (fine)");
		worldfx::force_weather("off", 0.0f);
		worldfx::force_weather("bolt", 0.0f);
		worldfx::weather_look_now(x, &w);
		check(w.name == grass::weather_name("bolt") && w.change == 1.0f && x.cloud_cover == 1.0f && real.cloud_cover < 0.5f && x.sky_dark > real.sky_dark,
			"forced: weather_look gives the thunderstorm's clouds, not the real weather's");
		fake::click = "Off: the real weather";
		draw();
		worldfx::weather_look_now(x, &w);
		check(worldfx::forced_weather().empty() && w.name == grass::weather_name("fine") && w.before == grass::weather_name("bolt") && w.change < 0.5f,
			"Off clicked: fading back to the real weather");
		worldfx::force_weather("bolt", 0.0f);
		worldfx::force_weather("off", 0.0f);
		worldfx::weather_look_now(x, &w);
		check(w.name == grass::weather_name("fine") && w.before == 0 && x.cloud_cover == real.cloud_cover && x.sky_dark == real.sky_dark &&
			x.wind_strength == real.wind_strength, "off: weather_look the real weather's again");
		check(!worldfx::force_weather("nope") && worldfx::forced_weather().empty() && worldfx::force_weather("Gales") && worldfx::forced_weather() == "stom",
			"a name it doesn't know refused; a label works as a name");
		worldfx::force_weather("off", 0.0f);
		fake::click = "Flash lightning now";
		check(draw() && fake::click.empty(), "Flash lightning now clicked");
	}

	// 9. En-spell effects: the Game tab's buttons set [chars] enspell, the one picked shown so
	{
		hifi::ui::show_tab(hifi::settings::tab::game);
		const bool balanced = draw();
		check(balanced && fake::has("En-spell effects") && fake::has("[While one is on you]*") && fake::has("[Enfire]") && fake::has("[Endark]"),
			"the Game tab: En-spell effects, following the en-spell on you, a button for each");
		fake::click = "Enthunder";
		draw();
		draw();
		check(hifi::game::option_text("chars", "enspell", "") == "thunder" && fake::has("[Enthunder]*") && !fake::has("[While one is on you]*"), "Enthunder clicked: saved, shown picked");
		fake::click = "While one is on you";
		draw();
		check(hifi::game::option_text("chars", "enspell", "") == "auto", "back to following the en-spell on you");
	}

	// 10. Your own presets: saved, in the dropdown, picked back, updated, deleted
	{
		const std::wstring presets = folder + L"config\\hifixi\\presets\\";
		DeleteFileW((presets + L"My look.ini").c_str());
		hifi::ui::show_tab(hifi::settings::tab::world);
		fake::slide = "Distance";
		fake::slide_to = 90.0f;
		draw();
		fake::type_into = "Name to save as";
		fake::type_text = "My look";
		draw();
		fake::click = "Save";
		draw();
		draw();
		const std::string file = read_all(presets + L"My look.ini");
		check(file.find("GrassDistance=90") != std::string::npos && file.find("hifps.limit=") != std::string::npos && hifi::backend::preset() == "saved:My look" &&
			fake::has("combo My look") && fake::has("My look saved."), "saved as My look: its file (World FX's and HiFi XI's own settings), it picked and said so");
		const std::vector<std::string> names = hifi::ui::saved_presets();
		check(names.size() == 1 && names[0] == "My look" && fake::has("[My look]*"), "My look in the dropdown, picked");
		fake::slide = "Distance";
		fake::slide_to = 60.0f;
		draw();
		draw();
		check(value("GrassDistance") == 60.0f && hifi::backend::preset() == "custom" && fake::has("combo Custom"), "a slider moved after: Custom");
		fake::click = "My look";
		draw();
		draw();
		check(value("GrassDistance") == 90.0f && hifi::backend::preset() == "saved:My look" && fake::has("combo My look"), "My look picked again: its values back");
		fake::slide = "Distance";
		fake::slide_to = 100.0f;
		draw();
		fake::click = "Save"; // (the name box still has My look)
		draw();
		draw();
		check(read_all(presets + L"My look.ini").find("GrassDistance=100") != std::string::npos && hifi::ui::saved_presets().size() == 1,
			"saved again under the same name: updated, still one");
		std::string why;
		check(!hifi::ui::save_preset("Ultra", why) && !hifi::ui::save_preset("../evil", why) && !hifi::ui::save_preset("   ", why) &&
			!hifi::ui::save_preset("a name that is far too long to be a preset's name", why) && hifi::ui::saved_presets().size() == 1,
			"names refused: a built-in preset's, with a path in it, empty, too long");
		fake::click = "Delete";
		draw();
		draw();
		check(hifi::ui::saved_presets().empty() && GetFileAttributesW((presets + L"My look.ini").c_str()) == INVALID_FILE_ATTRIBUTES &&
			hifi::backend::preset() == "custom" && value("GrassDistance") == 100.0f && fake::has("My look deleted"),
			"Delete: its file gone, the settings left as they were, Custom");
		const bool balanced = draw();
		check(balanced, "the menu's begins, pushes and dropdowns matched throughout");
	}

	// 11. The menu's helps: the Upscaling tab, section lines, restart notices, reset, Custom's base
	{
		hifi::ui::show_tab(hifi::settings::tab::upscaling);
		bool balanced = draw();
		check(balanced && fake::has("[Upscale the world with AMD FSR]") && fake::has("[Frame generation (AMD FSR 3)]") && fake::has("What it's doing") &&
			fake::has("upscale") && fake::has("frame generation: off"), "the Upscaling tab: FSR's and frame generation's settings, then what they're doing");
		check(fake::has("AMD FidelityFX Super Resolution: sharper"), "a line under each section's heading (AMD FSR's)");
		hifi::ui::show_tab(hifi::settings::tab::game);
		draw();
		check(!fake::has("[Upscale the world with AMD FSR]"), "and FSR no longer on the Game tab");

		// (waiting for the next start: the debug layer changed, frame generation turned on without AMD's swap chain)
		hifi::ui::show_tab(hifi::settings::tab::advanced);
		draw();
		check(!fake::has("Waiting for the game's next start"), "nothing waiting for the next start at first");
		fake::click = "Direct3D 12 debug layer";
		draw();
		draw();
		check(fake::has("Waiting for the game's next start: Direct3D 12 debug layer."), "the debug layer changed: said to wait for the next start");
		fake::click = "Direct3D 12 debug layer";
		draw();
		draw();
		check(!fake::has("Waiting for the game's next start"), "changed back: nothing waiting");
		hifi::ui::show_tab(hifi::settings::tab::upscaling);
		fake::click = "Frame generation (AMD FSR 3)";
		draw();
		draw();
		check(fake::has("Waiting for the game's next start: Frame generation (AMD FSR 3).") && hifi::game::option_on("upscale", "framegen", false),
			"frame generation turned on: saved, and said to wait for the next start (AMD's swap chain isn't in)");
		fake::click = "Upscale the world with AMD FSR";
		draw();
		draw();
		check(!fake::has("Frame generation (AMD FSR 3).") && !hifi::game::option_on("upscale", "fsr", true) && hifi::game::option_on("upscale", "framegen", false),
			"FSR off with frame generation still ticked: nothing waiting (AMD's swap chain stays out at the next start too)");
		fake::click = "Upscale the world with AMD FSR";
		draw();
		draw();
		fake::click = "Frame generation (AMD FSR 3)";
		draw();
		bool tip = false;
		hifi::ui::show_tab(hifi::settings::tab::advanced);
		draw();
		for (const std::string &t : fake::tips)
			tip |= t.find("GPU crash reports") == std::string::npos && t.find("Takes effect the next time the game starts.") != std::string::npos;
		check(tip, "a next-start setting's tooltip says so");

		// (right-click: back to its default)
		hifi::ui::show_tab(hifi::settings::tab::world);
		fake::slide = "Distance";
		fake::slide_to = 50.0f;
		draw();
		draw();
		const float default_distance = worldfx::find_setting("GrassDistance")->fallback[0];
		fake::open_context = "Distance";
		fake::click = "Reset to default";
		balanced = draw();
		draw();
		check(balanced && value("GrassDistance") == default_distance && default_distance != 50.0f && hifi::backend::preset() == "custom",
			"right-click Reset to default: the grass's distance back to its default, Custom");
		check(fake::has("HiFi XI's own grass over the ground"), "the Grass section's line under its heading");

		// (Custom from Ultra: said, what's changed in its tooltip, Back to Ultra)
		fake::click = "Ultra";
		draw();
		fake::slide = "Distance";
		fake::slide_to = 33.0f;
		draw();
		draw();
		bool changed = false;
		for (const std::string &t : fake::tips)
			changed |= t.find("Changed from Ultra: ") != std::string::npos && t.find("Distance") != std::string::npos;
		check(fake::has("combo Custom (from Ultra)") && fake::has("[Back to Ultra]") && changed,
			"a setting changed after Ultra: Custom (from Ultra), the change named, Back to Ultra in the dropdown");
		fake::click = "Back to Ultra";
		draw();
		draw();
		check(value("GrassDistance") == 140.0f && hifi::backend::preset() == "ultra" && fake::has("combo Ultra"), "Back to Ultra: its values again, Ultra picked");
		fake::type_into = "Name to save as";
		fake::type_text = "Mine too";
		draw();
		fake::click = "Save";
		draw();
		fake::slide = "Distance";
		fake::slide_to = 77.0f;
		draw();
		draw();
		check(fake::has("combo Custom (from Mine too)") && fake::has("[Back to Mine too]"), "and from one of yours: Custom (from Mine too)");
		fake::click = "Back to Mine too";
		draw();
		draw();
		check(value("GrassDistance") == 140.0f && hifi::backend::preset() == "saved:Mine too", "Back to Mine too: its values again");
		std::string why;
		hifi::ui::delete_preset("Mine too", why);
	}

	// 12. The texture pack: its setting shown only while a pack folder is on this PC (the module's answer, cached at its
	// first update and a reload), in the Game tab and in a search; its section and lines to everyone (M7); the Off preset sets it 0, the others leave it; a click
	// saves it, the preset Custom; drawing the menu makes no file, DXGI or streamer call of the module's (its I/O counter)
	{
		const hifi::passes::module *textures = nullptr;
		for (const hifi::passes::module &m : hifi::passes::modules())
			if (m.name != nullptr && std::strcmp(m.name, "textures") == 0)
				textures = &m;
		check(textures != nullptr && textures->update != nullptr && textures->command != nullptr && textures->stop != nullptr, "the texture pack's module registered");
		const std::wstring pack = folder + L"hifixi-pack\\";
		DeleteFileW((pack + L"pack.idx").c_str());
		SetEnvironmentVariableW(L"HIFIXI_PACK", pack.c_str());
		SetEnvironmentVariableW(L"HIFIXI_PIVOT_INI", (folder + L"no-pivot.ini").c_str());
		auto option = [] {
			std::string v;
			return hifi::backend::option("textures", "pack", v) ? v : std::string("(none)");
		};
		auto command = [&](const char *what) {
			std::vector<std::string> args { "textures", what }, out;
			textures->command(args, out);
			return out;
		};
		textures->update(1.0); // (its first: the folder looked for; no device, nothing started)
		hifi::ui::show_tab(hifi::settings::tab::game);
		bool balanced = draw();
		const char *const steps = "No texture pack yet. You can use a pack you already have (put it in bootloader\\hifixi-pack) or make one on this PC with "
			"hifixi-enhanced-textures: github.com/relliko/hifixi-enhanced-textures";
		check(balanced && !hifi::pack::folder_exists() && fake::has("En-spell effects") && fake::has("Texture pack") && fake::has(steps) &&
			!fake::has("Use the texture pack") && !fake::has("Off: turn it on above.") && !fake::has("To remove the texture pack") && !fake::has("Game memory") &&
			!fake::has("Making the texture pack"), "no pack folder: the Game tab's Texture pack section with the steps to get one, no setting, no pack's lines");
		hifi::ui::set_search("texture");
		draw();
		check(!fake::has("[Use the texture pack]"), "and a search for \"texture\" doesn't find it");
		hifi::ui::set_search("");

		// (M7: a pack being made in the folder, its progress.txt as texpack make writes it, read on memwatch's thread;
		// sample_now reads it here at once. The folder isn't looked for again, so folder_exists stays false)
		CreateDirectoryW(pack.c_str(), nullptr);
		auto progress = [](const char *state, const char *done, const char *total, const char *eta, const char *paused) {
			return std::string("texpack make (maker version 2): ") + state + "\r\nsummary: " + done + " of " + total + " DATs done\r\nstate: " + state +
				"\r\nphase: batch 3: upscaling 40 textures (900 k texels)\r\npaused: " + paused + "\r\ndats_done: " + done + "\r\ndats_total: " + total +
				"\r\ndats_done_before: 0\r\neta_s: " + eta + "\r\ntextures_made: 100\r\nlast: ROM\\1\\66.DAT\r\n";
		};
		auto make_seen = [&](const std::string &text, bool locked) {
			write_text(pack + L"progress.txt", text);
			if (locked)
				write_text(pack + L"pack.lock", "");
			else
				DeleteFileW((pack + L"pack.lock").c_str());
			hifi::pack::memwatch::sample_now();
			textures->update(1.2);
			return draw();
		};
		const char *const paused_line = "Making the texture pack: 812 of 2,140 areas and models, about 1 h 10 min left (paused: the game is running).";
		balanced = make_seen(progress("paused", "812", "2140", "4200", "game running (pol.exe is running)"), true);
		bool said = false;
		for (const std::string &l : command("status"))
			said |= l == std::string("textures: ") + paused_line;
		check(balanced && !hifi::pack::folder_exists() && fake::has("Texture pack") && fake::has(paused_line) && !fake::has(steps) && said,
			"progress.txt of a pack being made (pack.lock held, the game running): its line in the Game tab in the steps' place, and in /hifi textures status");
		make_seen(progress("running", "812", "2140", "65", "-"), true);
		check(fake::has("Making the texture pack: 812 of 2,140 areas and models, about 1 min left.") && !fake::has("(paused:"), "  running: how far and how long, not paused");
		make_seen(progress("running", "812", "2140", "65", "-"), false);
		check(fake::has("Making the texture pack stopped at 812 of 2,140 areas and models: run hifixi-enhanced-textures again and it goes on where it stopped."),
			"  running but no pack.lock (the builder ended without saying): where it stopped, run it again");
		balanced = make_seen(progress("running", "8x2", "2140", "65", "-"), true);
		bool damaged_quiet = balanced && fake::has(steps) && !fake::has("Making the texture pack");
		make_seen(std::string("texpack make (maker ver"), true);
		damaged_quiet &= fake::has(steps) && !fake::has("Making the texture pack");
		make_seen(progress("running", "3000", "2140", "65", "-"), true);
		damaged_quiet &= fake::has(steps) && !fake::has("Making the texture pack");
		check(damaged_quiet, "a damaged progress.txt (a count that isn't one, cut short, more done than there are): ignored, the steps shown");
		{
			// (build_line itself: the other states and files)
			namespace pk = hifi::pack;
			const bool ok = pk::build_line(progress("finished", "2140", "2140", "0", "-"), false).empty() &&
				pk::build_line("texpack convert (maker version 2): running\r\nstate: running\r\ndats_done: 1\r\ndats_total: 2\r\n", true).empty() &&
				pk::build_line(progress("failed", "5", "10", "-1", "-"), false) == "Making the texture pack failed at 5 of 10 areas and models: texpack.log in the pack folder says why." &&
				pk::build_line(progress("stopped (the game)", "5", "10", "-1", "-"), false).find("stopped at 5 of 10") != std::string::npos &&
				pk::build_line(progress("running", "0", "0", "-1", "-"), true) == "Making the texture pack: looking through the game's files." &&
				pk::build_line(progress("running", "5", "10", "-1", "-"), true) == "Making the texture pack: 5 of 10 areas and models." &&
				pk::duration_text(20) == "under a minute" && pk::duration_text(25 * 60) == "25 min" && pk::duration_text(3 * 3600) == "3 h" &&
				pk::duration_text(4200) == "1 h 10 min";
			check(ok, "  build_line: finished and convert's file say nothing; failed, stopped, the listing, no time yet; duration_text");
		}
		DeleteFileW((pack + L"progress.txt").c_str());
		DeleteFileW((pack + L"pack.lock").c_str());
		hifi::pack::memwatch::sample_now();
		textures->update(1.3);
		draw();
		check(fake::has(steps) && !fake::has("Making the texture pack"), "progress.txt gone: the steps again");

		// (the texture tool in HiFi XI's folder: the menu's own buttons. The tool here is a file that can't run: what it does
		// is maker_test's)
		{
			namespace mk = hifi::pack::maker;
			const std::wstring tool = folder + L"hifixi-texpack";
			CreateDirectoryW(tool.c_str(), nullptr);
			write_text(tool + L"\\hifixi-texpack.exe", "not a program");
			auto until = [&](auto f) {
				for (int i = 0; i < 100 && !f(); ++i)
					Sleep(50);
				return f();
			};
			until([] { return mk::read().s == mk::state::idle && !mk::read().pack; });
			textures->update(1.32);
			bool ok = draw();
			check(ok && fake::has("Make the textures") && fake::has("Keep making them while I play") && !fake::has(steps) && !fake::has("Delete the textures"),
				"the texture tool there, no pack: a button to make them, in the steps' place; nothing to delete");
			fake::click = "Make the textures";
			draw();
			fake::click = "";
			until([] { return mk::read().s == mk::state::failed; });
			draw();
			check(fake::has("That didn't work: Windows couldn't start hifixi-texpack.exe"), "  a tool that can't start: said");
			write_text(pack + L"pack.idx", "not read: pack=0");
			write_text(pack + L"making.txt", "state: stopped\r\npercent: 40\r\neta_s: -1\r\ntitle: Stopped\r\ndetail: \r\n");
			write_text(folder + L"hifixi-pack\\mine.txt", "mine");
			mk::stop_thread();
			mk::begin(folder);
			until([] { return mk::read().s == mk::state::stopped; });
			draw();
			check(fake::has("The textures are partly made.") && fake::has("Continue") && fake::has("Delete the textures"), "  half made: Continue and Delete");
			hifi::backend::set_option("textures", "pack", "1");
			fake::click = "Delete the textures";
			draw();
			fake::click = "";
			draw();
			const bool asks = fake::has("Yes, delete 0.0 GB") && fake::has("Keep them");
			textures->update(1.33);
			check(asks && GetFileAttributesW((pack + L"pack.idx").c_str()) != INVALID_FILE_ATTRIBUTES, "  Delete asks first: nothing deleted yet");
			fake::click = "Keep them";
			draw();
			fake::click = "";
			draw();
			check(fake::has("Delete the textures") && !fake::has("Keep them"), "  Keep them: back as it was");
			fake::click = "Delete the textures";
			draw();
			fake::click = "Yes, delete 0.0 GB";
			draw();
			fake::click = "";
			textures->update(1.34);
			until([] { return mk::read().s == mk::state::idle && !mk::read().pack; });
			textures->update(1.35);
			draw();
			check(GetFileAttributesW((pack + L"pack.idx").c_str()) == INVALID_FILE_ATTRIBUTES && GetFileAttributesW((pack + L"mine.txt").c_str()) != INVALID_FILE_ATTRIBUTES &&
					option() == "0" && fake::has("Make the textures"), "  Yes: turned off and deleted, a file that isn't the pack's kept");
			DeleteFileW((pack + L"mine.txt").c_str());
			DeleteFileW((tool + L"\\hifixi-texpack.exe").c_str());
			RemoveDirectoryW(tool.c_str());
			until([] { return mk::read().s == mk::state::no_tool; });
			textures->update(1.36);
			command("reload");
		}

		CreateDirectoryW(pack.c_str(), nullptr);
		write_text(pack + L"pack.idx", "not read: pack=0"); // (only looked for: with pack=0 nothing opens it)
		hifi::backend::set_option("textures", "pack", "0");
		command("reload");
		textures->update(1.5);
		balanced = draw();
		check(balanced && hifi::pack::folder_exists() && fake::has("Texture pack") && fake::has("[Use the texture pack]") && fake::has("Off: turn it on above.") &&
			fake::has("To remove the texture pack: turn it off, then delete the hifixi-pack folder") && fake::has("Higher-resolution textures kept on the graphics card"),
			"a pack folder found by /hifi textures reload: the Game tab's Texture pack section, its line, the setting off, the module's lines under it");
		{
			// (its help: scenery and characters, the game's memory kept small, characters at once and scenery at the next area)
			bool help = false;
			for (const std::string &t : fake::tips)
				help |= t.find("Sharper scenery and characters") != std::string::npos && t.find("the game's own memory stays small") != std::string::npos &&
					t.find("Characters switch at once; scenery switches at the next area you enter.") != std::string::npos;
			check(help, "  its help says scenery and characters, the game's memory kept small, characters at once and scenery at the next area");
		}
		hifi::ui::set_search("texture");
		draw();
		check(fake::has("[Use the texture pack]") && fake::has("The game's own / Texture pack"), "a search for \"texture\" finds it, under the Game tab");
		hifi::ui::set_search("");
		hifi::ui::show_tab(hifi::settings::tab::advanced);
		draw();
		check(fake::has("Texture pack: ") && fake::has("hifixi-pack\\"), "Advanced's Files: the texture pack's folder");

		hifi::backend::set_option("textures", "pack", "1");
		fake::click = "Off";
		draw();
		const std::string after_off = option();
		bool left = true;
		for (const char *p : { "Balanced", "High", "Ultra" })
		{
			hifi::backend::set_option("textures", "pack", "1");
			fake::click = p;
			draw();
			left &= option() == "1";
		}
		check(after_off == "0" && left, ("the Off preset sets [textures] pack=0 (\"" + after_off + "\"); Balanced, High and Ultra leave it as it is").c_str());

		hifi::backend::set_option("textures", "pack", "0");
		fake::click = "Balanced";
		draw();
		hifi::ui::show_tab(hifi::settings::tab::game);
		fake::click = "Use the texture pack";
		draw();
		draw();
		check(option() == "1" && hifi::backend::preset() == "custom" && fake::has("[Use the texture pack]*"), "clicked: [textures] pack=1 saved, the preset Custom, shown ticked");

		const uint64_t io0 = hifi::pack::test::io_calls();
		for (hifi::settings::tab t : { hifi::settings::tab::game, hifi::settings::tab::advanced, hifi::settings::tab::overview })
		{
			hifi::ui::show_tab(t);
			draw();
		}
		hifi::ui::set_search("texture");
		draw();
		hifi::ui::set_search("");
		check(io0 > 0 && hifi::pack::test::io_calls() == io0, ("drawing the menu (the Game and Advanced tabs, a search) made no file, DXGI or streamer call of the module's (" +
			std::to_string(io0) + " in its update and reload)").c_str());
		hifi::backend::set_option("textures", "pack", "0");
		std::string why;
		textures->stop(why);
		DeleteFileW((pack + L"pack.idx").c_str());
		RemoveDirectoryW(pack.substr(0, pack.size() - 1).c_str());
	}

	// A safe start: the GPU stopped last session (the core's GpuStopped=1), so this one reads World FX's costliest parts
	// as off; the file keeps them, and the start after is as before
	{
		write_text(settings_file, "[hifixi]\r\npreset=custom\r\naddons=1\r\n\r\n[worldfx]\r\nGpuStopped=1\r\nVolLight=1.5\r\nAOStrength=0.8\r\nSunShadows=0.5\r\n");
		check(hifi::backend::start_settings_only(settings_file.c_str(), folder.c_str()), "the settings started after the GPU stopped");
		const std::string s = read_all(settings_file);
		check(hifi::backend::safe_start() && value("VolLight") == 0.0f && value("AOStrength") == 0.0f && value("SunShadows") == 0.5f,
			"a safe start: light in the air and ambient occlusion off, the rest as set");
		check(s.find("VolLight=1.5") != std::string::npos && s.find("AOStrength=0.8") != std::string::npos && s.find("GpuStopped") == std::string::npos,
			"the file keeps their values; GpuStopped taken out (one safe start)");
		check(hifi::backend::start_settings_only(settings_file.c_str(), folder.c_str()) && !hifi::backend::safe_start() && value("VolLight") == 1.5f &&
			value("AOStrength") == 0.8f, "the start after: as set again");
	}

	check(read_all(reshade_ini) == old_ini, "ReShade.ini as it was, at the end");
	std::printf(failures == 0 ? "\nall passed\n" : "\n%d failed\n", failures);
	return failures == 0 ? 0 : 1;
}
