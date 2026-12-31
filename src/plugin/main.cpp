/*
 * HiFi XI: Relli's graphics work in one Ashita v4 plugin (hifps, drawcull, World FX and its feeder), on the Direct3D 12
 * output of its own d3d8.dll (src/d3d8), without ReShade.
 *
 * - World FX (src/render/worldfx_core: grass, shading, shadows, water, weather, sky, lamps, glows) draws into the
 *   game's own frame at our d3d8.dll's marks (src/host/frameapi.hpp, src/backend). HiFi XI's starter
 *   (bootloader\dxgi.dll) starts it before the d3d8.dll makes its device (GPU crash reports, frame generation); without
 *   it, it starts here, late, without those.
 * - The game side (src/game): what World FX needs from the game each frame (feed: the zone, characters near, weapon
 *   skills, lamps, glows, the weather), and the game's own effects it replaces left out while World FX draws;
 *   hifps's frame step, limiter and speed-ups (hifps/); drawcull's view distance (drawcull).
 * - Each zone's files made on the player's PC from their own game files the first time it's entered (src/bake).
 * - Settings in config\hifixi\settings.ini, the menu (src/ui/menu) drawn through Ashita's ImGui.
 *
 *   /hifi          the menu (presets, settings by tab, status), or closes it
 *   /hifi status   what each part is doing (the frames since the start, or /hifi reset), written to
 *                  Ashita's logs\hifixi-status.txt; /hifi status <word> puts the lines with a word in the chat
 *   /hifi glows    the glows lighting the scene now
 *   /hifi gpu      World FX's GPU time by section, the costliest first
 *   /hifi gamedraw [zone|chars] [on|off]   the game's own zone or character drawing switched off (a debug toggle for
 *                  the native renderer to come: off at every start), or what's off
 *   /hifi zoneslot [on|off]   the zone pass's slot markers (src/game/zoneslot: on by default, [zone] slot in the
 *                  settings): where the game draws its zone, marked in its own Direct3D 8 stream for the Direct3D 12
 *                  side (World FX finds the world by them, the game's zone drawing on or off), or what they're doing
 *   HiFi XI always draws the zone and the characters itself (since 0.42: no switching back to the game's drawing;
 *   the game still draws whatever HiFi XI can't yet). What each part is doing:
 *   /hifi zonedata   the native zone renderer's data (src/zone/native): each zone's meshes, textures and normal maps
 *                  read from the game's DATs and put on the GPU as it's entered
 *   /hifi zoneslot   the zone pass's slot markers (src/game/zoneslot)
 *   /hifi nativezone [perpixel on|off]   HiFi XI drawing the zone in the game's place (src/game/zonedraw, src/zone;
 *                  [zone] perpixel its per-pixel lighting)
 *   /hifi charslot   the character passes' slot markers (src/game/charslot): the opaque actors' walk and each
 *                  see-through actor
 *   /hifi chardata   the native character renderer's data (src/game/charmodel, src/chars): each model the game draws
 *                  recorded at its draw (its palettes, lights, meshes), the meshes and textures put on the GPU as
 *                  they're first seen; /hifi gamedraw chars goes through its stub
 *   /hifi enspell [auto|off|fire|ice|wind|earth|thunder|water|light|dark]   the en-spell effect on your blades,
 *                  HiFi XI's own (src/chars chardraw; [chars] enspell): auto = the element of the en-spell on you
 *                  (Enfire .. Endark, the IIs too); off; or one element always (to look at it)
 *   /hifi nativechars [perpixel|detail|shine|motion [on|off]]   HiFi XI drawing the characters in the game's place (src/chars;
 *                  [chars] perpixel its per-pixel lighting, [chars] detail the detail maps); the game draws any model
 *                  whose data isn't up yet, and for good one with a texture that couldn't be read
 *   /hifi weapon [on|off]   your weapon carried drawn out of a fight, on your screen only (docs/character-motion.md)
 *   /hifi textures [status|on|off|compare|reload]   the texture pack (src/pack; docs/texture-pack-plan.md,
 *                  docs/texture-pack/zones.md, characters.md): scenery and characters (characters at once, scenery at the
 *                  next area); on or off ([textures] pack, saved; on also for a session after a GPU
 *                  stop), the game's own textures drawn to compare (not saved), the pack looked for and opened again;
 *                  status: what it found and streams, and the game's memory as the pack needs it (the address space and
 *                  its largest free block, video memory, each zone's lowest) and whether a texture bake is running
 *   /hifi upscale [on|off] [sharpen <0..1>] [framegen on|off]   the world upscaled to the screen with AMD FSR 1 when the background
 *                  resolution is below the screen's (src/upscale; [upscale] fsr, sharpen)
 *   /hifi weather [<name>|off|flash]   World FX's own weather forced to one of the game's weathers (fine, suny, clod,
 *                  mist, dryw, heat, rain, squl, dust, sand, wind, stom, snow, bliz, thdr, bolt, aura, ligt, fogd, dark),
 *                  cross-faded; off: back to the real one; flash: lightning now. Debug, not saved (off at every start);
 *                  only World FX's own drawing: the zone's light and fog still follow the real weather
 *   /hifi reset    starts the counts again
 *   /hifi off|on   HiFi XI's passes off (the game draws as without it), or on again
 */

#include "../../deps/ashita/plugins/sdk/Ashita.h"
#include "../backend/backend.hpp"
#include "../bake/runner.hpp"
#include "../game/drawcull.hpp"
#include "../game/feed.hpp"
#include "../game/fxdraw.hpp"
#include "../game/gamedraw.hpp"
#include "../game/glows.hpp"
#include "../game/hifps/exp.hpp"
#include "../game/hifps/step.hpp"
#include "../game/zonedraw.hpp"
#include "../game/zoneslot.hpp"
#include "../game/jitter.hpp"
#include "../game/charslot.hpp" // (native characters)
#include "../chars/marks.hpp"    // (native characters)
#include "../game/motionfeed.hpp"
#include "../game/charmodel.hpp"  // (native characters)
#include "../chars/cache.hpp"     // (native characters)
#include "../chars/charframe.hpp"     // (native characters)
#include "../chars/charinject.hpp"    // (native characters)
#include "../chars/chardraw.hpp"      // (native characters: their lamps)
#include "../chars/charoptions.hpp"   // (native characters)
#include "../zone/zoneoptions.hpp"
#include "../zone/draw.hpp"
#include "../zone/inject.hpp"
#include "../zone/light_split.hpp"
#include "../render/sun_shadows.hpp"
#include "../zone/native.hpp"
#include "../zone/actordata.hpp"
#include "../game/modelactor.hpp"
#include "../upscale/upscale.hpp"
#include "../upscale/masks.hpp"
#include "../framegen/framegen.hpp"
#include "../host/native_shaders.hpp"
#include "../host/passes.hpp"
#include "../host/retire.hpp"
#include "../render/worldfx_core.hpp"
#include "../render/gpu_crash.hpp"
#include "../render/surroundings.hpp"
#include "../ui/menu.hpp"
#include "../pack/memwatch.hpp"
#include "../pack/pack_module.hpp"
#include "pack_wiring.hpp"               // (the texture pack's consumers and the FSR bias: zones, then characters)
#include "hangwatch.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

namespace
{
	constexpr double kVersion = 0.70;
	// A present's steps on the game's thread, timed; the lot in the log when they took over kSlowPresentMs (at most
	// kSlowPresentLines a session: a zone change takes a second or two every time)
	struct slow_present
	{
		static constexpr double kSlowPresentMs = 200.0;
		static constexpr int kSlowPresentLines = 40;
		LARGE_INTEGER start {}, last {};
		const char *names[12] = {};
		double ms[12] = {};
		int count = 0;
		slow_present()
		{
			QueryPerformanceCounter(&start);
			last = start;
		}
		static double per_ms()
		{
			static const double f = [] { LARGE_INTEGER q; QueryPerformanceFrequency(&q); return double(q.QuadPart) / 1000.0; }();
			return f;
		}
		void step(const char *name)
		{
			LARGE_INTEGER t;
			QueryPerformanceCounter(&t);
			if (count < 12)
			{
				names[count] = name;
				ms[count++] = double(t.QuadPart - last.QuadPart) / per_ms();
			}
			last = t;
		}
		void log_if_slow() const
		{
			static int logged = 0;
			const double total = double(last.QuadPart - start.QuadPart) / per_ms();
			if (total < kSlowPresentMs || logged >= kSlowPresentLines)
				return;
			logged++;
			char text[600];
			int n = std::snprintf(text, sizeof(text), "HiFi XI: a slow present on the game's thread: %.0f ms (", total);
			for (int i = 0; i < count && n > 0 && n < int(sizeof(text)); ++i)
				n += std::snprintf(text + n, sizeof(text) - size_t(n), "%s%s %.0f", i == 0 ? "" : ", ", names[i], ms[i]);
			if (n > 0 && n < int(sizeof(text)) - 2)
				std::snprintf(text + n, sizeof(text) - size_t(n), ")");
			hifi::backend::log(1, text);
		}
	};

	constexpr size_t kStatusChatLines = 12; // (/hifi status <word>: at most this many lines in the chat)
	constexpr size_t kChatLine = 110;       // (one chat line's most characters: say() breaks longer text)

	IGuiManager *g_gui = nullptr;
	ILogManager *g_ashita_log = nullptr;
	IAshitaCore *g_core = nullptr;

	double now_seconds()
	{
		LARGE_INTEGER t, f;
		QueryPerformanceCounter(&t);
		QueryPerformanceFrequency(&f);
		return double(t.QuadPart) / double(f.QuadPart);
	}

	const char *format_name(uint32_t f)
	{
		switch (f)
		{
		case 28: return "R8G8B8A8_UNORM";
		case 27: return "R8G8B8A8_TYPELESS";
		case 87: return "B8G8R8A8_UNORM";
		case 88: return "B8G8R8X8_UNORM";
		case 45: return "D24_UNORM_S8_UINT";
		case 44: return "R24G8_TYPELESS";
		case 40: return "D32_FLOAT";
		case 39: return "R32_TYPELESS";
		case 0: return "none";
		default: return "other";
		}
	}

	// The game's entities for the game-side parts (src/game), through Ashita's
	class ashita_entities final : public hifi::game::entities
	{
		IEntity *e() const { return g_core != nullptr ? g_core->GetMemoryManager()->GetEntity() : nullptr; }

	public:
		const char *name(uint32_t i) const override { return e() != nullptr ? e()->GetName(i) : nullptr; }
		bool position(uint32_t i, float &x, float &y, float &z) const override
		{
			if (e() == nullptr)
				return false;
			x = e()->GetLocalPositionX(i);
			y = e()->GetLocalPositionY(i);
			z = e()->GetLocalPositionZ(i);
			return std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
		}
		bool shown(uint32_t i) const override { return e() != nullptr && (e()->GetRenderFlags0(i) & 0x200) != 0; }
		uint32_t server_id(uint32_t i) const override { return e() != nullptr ? e()->GetServerId(i) : 0; }
		uint32_t status(uint32_t i) const override { return e() != nullptr ? e()->GetStatus(i) : 0; }
		float model_size(uint32_t i) const override { return e() != nullptr ? e()->GetModelSize(i) : 0.0f; }
	};
	const ashita_entities g_entities;

	// You, as the party data has you
	hifi::game::feed::party party_now()
	{
		hifi::game::feed::party p;
		if (g_core == nullptr)
			return p;
		IParty *party = g_core->GetMemoryManager()->GetParty();
		IPlayer *player = g_core->GetMemoryManager()->GetPlayer();
		p.target_index = party->GetMemberTargetIndex(0);
		p.server_id = party->GetMemberServerId(0);
		p.zone = party->GetMemberZone(0);
		p.in_game = player->GetLoginStatus() == 2 && player->GetIsZoning() == 0;
		return p;
	}

	// The backend's log lines into Ashita's log too
	void ashita_log(int level, const char *text)
	{
		if (ILogManager *const l = g_ashita_log)
			l->Log(uint32_t(level == 2 ? Ashita::LogLevel::Error : level == 1 ? Ashita::LogLevel::Warn : Ashita::LogLevel::Info), "hifixi", text);
	}

	// The frame rate's state (hifps's frame step and speed-ups: on, the cap, which are on, the frame rate), made on the
	// game's thread every half second (follow_frame_rate) for the GPU crash and hang reports, which are written on threads
	// of their own: read under a lock the game's thread only holds to copy a string in, never waited on for long (the
	// game's thread may be stopped holding it)
	std::mutex g_rate_mutex;
	std::string g_rate_state;

	std::string rate_state()
	{
		for (int i = 0; i < 50; ++i)
		{
			if (g_rate_mutex.try_lock())
			{
				const std::string s = g_rate_state.empty() ? std::string("not known yet (HiFi XI's first half second)") : g_rate_state;
				g_rate_mutex.unlock();
				return s;
			}
			Sleep(1);
		}
		return "not read (being written as the report was)";
	}

	// The GPU crash report's section
	std::string rate_section()
	{
		return "The frame rate at that moment: " + rate_state() + "\n";
	}

	// The hang report's own lines (on its thread, the game's perhaps stuck holding HiFi XI's locks: only what reads
	// without one, or waits on one a moment at most)
	std::string hang_context()
	{
		std::string out;
		out += std::string("AMD's swap chain (frame generation) in: ") + (hifi::framegen::wanted() ? "yes" : "no") + "\n";
		out += std::string("FSR drawing (in the last quarter second): ") + (hifi::upscale::temporal_running() ? "yes" : "no") + "\n";
		out += "The frame rate (as of the last half second it ran): " + rate_state() + "\n";
		out += hifi::pack::crash_section(); // (atomics only: the game's memory, whether a bake runs)
		return out;
	}

	// HiFi XI's menu through Ashita's ImGui
	const hifi::ui::gui &ashita_gui()
	{
		static const hifi::ui::gui gui = [] {
			hifi::ui::gui x;
			x.begin = [](const char *title, bool *open, float width, float height) {
				g_gui->SetNextWindowSize(ImVec2(width, height), ImGuiCond_FirstUseEver);
				return g_gui->Begin(title, open, 0);
			};
			x.end = [] { g_gui->End(); };
			x.begin_child = [](const char *id, float width, float height, bool border) {
				return g_gui->BeginChild(id, ImVec2(width, height), border ? ImGuiChildFlags_Borders : 0, 0);
			};
			x.end_child = [] { g_gui->EndChild(); };
			x.same_line = [] { g_gui->SameLine(); };
			x.separator = [] { g_gui->Separator(); };
			x.spacing = [] { g_gui->Spacing(); };
			x.set_next_item_width = [](float width) { g_gui->SetNextItemWidth(width); };
			x.available_width = [] { return g_gui->GetContentRegionAvail().x; };
			x.push_id = [](const char *id) { g_gui->PushID(id); };
			x.pop_id = [] { g_gui->PopID(); };
			x.begin_disabled = [](bool disabled) { g_gui->BeginDisabled(disabled); };
			x.end_disabled = [] { g_gui->EndDisabled(); };
			x.text = [](const char *s) { g_gui->TextUnformatted(s); };
			x.text_colored = [](const float rgba[4], const char *s) { g_gui->TextColored(ImVec4(rgba[0], rgba[1], rgba[2], rgba[3]), "%s", s); };
			x.text_disabled = [](const char *s) {
				g_gui->PushTextWrapPos(0.0f);
				g_gui->TextDisabled("%s", s);
				g_gui->PopTextWrapPos();
			};
			x.text_wrapped = [](const char *s) { g_gui->TextWrapped("%s", s); };
			x.selectable = [](const char *label, bool selected) { return g_gui->Selectable(label, selected); };
			x.button = [](const char *label) { return g_gui->Button(label); };
			x.toggle_button = [](const char *label, bool selected) {
				// (the picked one in the accent colour, dark text on it)
				if (selected)
				{
					g_gui->PushStyleColor(ImGuiCol_Button, ImVec4(0.89f, 0.71f, 0.38f, 1.0f));
					g_gui->PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.94f, 0.78f, 0.47f, 1.0f));
					g_gui->PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.80f, 0.62f, 0.30f, 1.0f));
					g_gui->PushStyleColor(ImGuiCol_Text, ImVec4(0.10f, 0.09f, 0.07f, 1.0f));
				}
				const bool clicked = g_gui->Button(label);
				if (selected)
					g_gui->PopStyleColor(4);
				return clicked;
			};
			x.checkbox = [](const char *label, bool *v) { return g_gui->Checkbox(label, v); };
			x.slider_float = [](const char *label, float *v, float low, float high, const char *format) { return g_gui->SliderFloat(label, v, low, high, format); };
			x.slider_int = [](const char *label, int *v, int low, int high) { return g_gui->SliderInt(label, v, low, high); };
			x.color_edit3 = [](const char *label, float rgb[3]) { return g_gui->ColorEdit3(label, rgb, ImGuiColorEditFlags_NoInputs); };
			x.progress = [](float fraction, const char *words) { g_gui->ProgressBar(fraction, ImVec2(-1.0f, 0.0f), words); };
			x.input_text = [](const char *id, const char *hint, char *buffer, size_t size) { return g_gui->InputTextWithHint(id, hint, buffer, size); };
			x.begin_combo = [](const char *id, const char *preview) { return g_gui->BeginCombo(id, preview, 0); };
			x.end_combo = [] { g_gui->EndCombo(); };
			x.begin_context = [](const char *id) { return g_gui->BeginPopupContextItem(id, ImGuiPopupFlags_MouseButtonRight); };
			x.end_popup = [] { g_gui->EndPopup(); };
			x.tooltip = [](const char *text) {
				if (!g_gui->IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
					return;
				if (g_gui->BeginTooltip())
				{
					g_gui->PushTextWrapPos(420.0f);
					g_gui->TextUnformatted(text);
					g_gui->PopTextWrapPos();
					g_gui->EndTooltip();
				}
			};
			x.command = [](const char *text) {
				if (g_core != nullptr)
					g_core->GetChatManager()->QueueCommand(int32_t(Ashita::CommandMode::AshitaParse), text);
			};
			return x;
		}();
		return gui;
	}
}

class hifixi final : public IPlugin
{
	IAshitaCore *m_core = nullptr;
	ILogManager *m_log = nullptr;
	uint32_t m_id = 0;
	uint64_t m_presents = 0;
	bool m_gpu_lost = false; // (the player told the GPU stopped)
	std::vector<std::string> m_overlay; // (the debug overlay's lines, made again every half second; empty: off)
	std::string m_gpu_line;
	std::string m_rate_line; // (the last status's frame-rate line: /hifi status puts it in the chat)
	std::string m_rate_logged; // (the frame rate's state as hifixi.log last had it)
	double m_since = 0.0;
	bool m_menu = false;
	double m_next_update = 0.0;  // (the game-side parts follow their options every half second)
	uint32_t m_zone = 0;         // (the zone the zone files were last asked for)
	bool m_zoneslot_refused = false; // (the zone slot couldn't be marked: not tried again until its option goes off and on)
	bool m_native_refused = false;   // (likewise the native zone draw)
	bool m_upscale_refused = false;  // (likewise the upscale: the game's stretch stays)
	bool m_jitter_refused = false;   // (likewise the projection calls for FSR 2's jitter)
	// Whether the end markers sent are coming through to Direct3D 12 (the native draws are left to HiFi XI only then): over
	// the last kWindow presents, at least one ever seen and no more than 8 fewer seen than sent. (The totals since the start
	// were compared before: 97 markers lost once, at a zone change or a stall, left native drawing off for the rest of
	// the session, in game 2026-10-26.)
	struct marker_flow
	{
		static constexpr uint32_t kWindow = 32;
		uint64_t sent[kWindow] = {}, seen[kWindow] = {};
		uint32_t at = 0, filled = 0;
		bool update(uint64_t s, uint64_t e)
		{
			const uint32_t oldest = filled < kWindow ? 0 : at;
			const uint64_t s0 = filled != 0 ? sent[oldest] : s, e0 = filled != 0 ? seen[oldest] : e;
			sent[at] = s;
			seen[at] = e;
			at = (at + 1) % kWindow;
			filled = std::min(filled + 1, kWindow);
			const uint64_t ds = s - std::min(s, s0), de = e - std::min(e, e0);
			return s != 0 && e != 0 && de + 8 >= ds;
		}
	};
	marker_flow m_zone_flow, m_char_flow;
	bool m_casters_set = false;      // (the characters' sun shadows handed to World FX: worldfx::set_casters)
	bool m_zone_casters_set = false; // (the zone's sun shadow cascades handed to World FX: worldfx::set_zone_casters)
	bool m_charslot_refused = false; // (native characters: likewise the character slots)
	bool m_chardata_refused = false; // (native characters: likewise the model draw's stub)
	uint32_t m_late_pipelines = 0; // (note_late_pipelines: how many the log has)
	bool m_nativechars_refused = false; // (native characters: likewise their renderer)
	uint32_t m_textures_failed = 0; // (native characters: the textures that couldn't be read, as the log last said)
	double m_textures_failed_at = -1e9;
	bool m_char_flowing = false;     // (the characters' end markers coming through: m_char_flow's last word)
	bool m_modelactor_refused = false; // (likewise the model actors' call: the game draws them)
	ID3D12Device *m_pass_device = nullptr; // (the device the own-frame passes were last handed)

	// /hifi <module> [args] for the own-frame passes (src/host/passes.hpp); whether one took it
	bool pass_command(const std::string &arg)
	{
		std::vector<std::string> args;
		for (size_t at = 0; at < arg.size();)
		{
			const size_t end = arg.find(' ', at);
			const std::string word = arg.substr(at, end == std::string::npos ? std::string::npos : end - at);
			if (!word.empty())
				args.push_back(word);
			at = end == std::string::npos ? arg.size() : end + 1;
		}
		if (args.empty())
			return false;
		for (const hifi::passes::module &m : hifi::passes::modules())
		{
			if (m.command == nullptr || m.name == nullptr || args[0] != m.name)
				continue;
			std::vector<std::string> out;
			if (!m.command(args, out))
				continue;
			for (const std::string &line : out)
				say(line);
			return true;
		}
		return false;
	}

	void say(const std::string &text, bool error = false)
	{
		if (m_core == nullptr)
			return;
		// (in pieces of at most kChatLine characters, broken at a space: very long lines break the game's chat log
		// until the client restarts)
		size_t at = 0;
		while (at < text.size())
		{
			size_t end = text.size();
			if (end - at > kChatLine)
			{
				end = text.rfind(' ', at + kChatLine);
				if (end == std::string::npos || end <= at)
					end = at + kChatLine;
			}
			const std::string piece = (at == 0 ? std::string() : std::string("  ")) + text.substr(at, end - at);
			const std::string body = error ? Ashita::Chat::Error(piece) : Ashita::Chat::Message(piece);
			m_core->GetChatManager()->Writef(0, false, "%s%s", Ashita::Chat::Header("hifi").c_str(), body.c_str());
			at = end;
			while (at < text.size() && text[at] == ' ')
				++at;
		}
	}

	void start()
	{
		std::string why;
		// (loaded again after an unload: the DLL is pinned, so the backend is started, its passes off since the unload)
		if (hifi::backend::started() && !hifi::backend::running() && !hifi::backend::resume(why))
			say("HiFi XI's passes can't go in: " + why, true);
		else if (hifi::backend::started())
			say(hifi::backend::early() ? "Started before the game's Direct3D 12 device (the starter): World FX runs without ReShade. /hifi for the menu."
				: "Running (started late).");
		else if (hifi::backend::late_start(why))
			say("Started late: no starter (bootloader\\dxgi.dll), so no GPU crash reports and no frame generation this session.", true);
		else
			say("HiFi XI's passes can't go in: " + why, true);
		if (hifi::backend::safe_start())
			say("The GPU stopped last session (report: bootloader\\worldfx-gpu-crash.txt). Safe start: light in the air, ambient occlusion, "
				"water reflections, rain, snow, cloud quality and lamp shadows are off until the next start; /hifi turns them on again now.", true);
		m_presents = 0;
		m_since = now_seconds();
	}

	// Everything /hifi status knows, a line each; the frame-rate line also kept in m_rate_line (blank with the passes off)
	std::vector<std::string> status_lines()
	{
		std::vector<std::string> out;
		const auto say = [&out](const std::string &text) { out.push_back(text); };
		m_rate_line.clear();
		for (const std::string &line : hifi::backend::status())
			say(line);
		if (!worldfx::forced_weather().empty()) // (weather debug: /hifi weather)
			say(worldfx::forced_weather_text());
		for (const std::string &line : hifi::game::feed::status())
			say(line);
		for (const auto &lines : { hifi::game::hifps::status(), hifi::game::hifps::exp::status(),
				 hifi::game::drawcull::status(), hifi::bake::runner::status().lines })
			for (const std::string &line : lines)
				say(line);
		say(hifi::game::gamedraw::status());
		say(hifi::game::zoneslot::status());
		say(hifi::game::charslot::status()); // (native characters)
		say(hifi::game::charmodel::status());
		say(hifi::game::motionfeed::status());
		for (const std::string &line : hifi::chars::cache::status())
			say(line);
		for (const std::string &line : hifi::chars::inject::status())
			say(line);
		say(hifi::surroundings::status());
		for (const std::string &line : hifi::zone::native::status())
			say(line);
		say(hifi::game::zonedraw::status());
		say(hifi::game::modelactor::status());
		for (const std::string &line : hifi::zone::actordata::status())
			say(line);
		// (the own-frame passes, src/host/passes.hpp)
		for (const hifi::passes::module &m : hifi::passes::modules())
			if (m.status != nullptr)
				for (const std::string &line : m.status())
					say(line);
		for (const std::string &line : hifi::zone::inject::status())
			say(line);
		for (const std::string &line : hifi::upscale::status())
			say(line);
		say(hifi::game::jitter::status());
		for (const std::string &line : hifi::framegen::status())
			say(line);
		if (!hifi::backend::running())
		{
			say("HiFi XI's passes are off (/hifi on).");
			return out;
		}
		const double secs = now_seconds() - m_since;
		char line[160];
		std::snprintf(line, sizeof(line), "%.1f s, %llu frames (%.1f fps)", secs, static_cast<unsigned long long>(m_presents), secs > 0 ? m_presents / secs : 0.0);
		say(line);
		m_rate_line = line;
		return out;
	}

	// /hifi status [<word>]: the whole report to logs\hifixi-status.txt with two lines in the chat (it's a few hundred long
	// lines: the game's chat log broke on it); with a word, only the lines that have it (at most kStatusChatLines)
	void report(std::string rest)
	{
		while (!rest.empty() && rest.front() == ' ')
			rest.erase(rest.begin());
		const std::vector<std::string> lines = status_lines();
		if (!rest.empty())
		{
			const auto lower = [](std::string t) { for (char &c : t) c = char(std::tolower(static_cast<unsigned char>(c))); return t; };
			const std::string word = lower(rest);
			size_t found = 0;
			for (const std::string &line : lines)
				if (lower(line).find(word) != std::string::npos && ++found <= kStatusChatLines)
					say(line);
			if (found > kStatusChatLines)
				say(std::to_string(found - kStatusChatLines) + " more lines with \"" + rest + "\": all in the file (/hifi status).");
			else if (found == 0)
				say("No status line has \"" + rest + "\".");
			return;
		}
		std::string path = m_core != nullptr && m_core->GetInstallPath() != nullptr ? m_core->GetInstallPath() : "";
		if (!path.empty() && path.back() != '\\' && path.back() != '/')
			path += '\\';
		path += "logs\\hifixi-status.txt";
		char head[64];
		std::snprintf(head, sizeof(head), "HiFi XI %.2f", kVersion);
		bool written = false;
		if (FILE *f = std::fopen(path.c_str(), "w"))
		{
			std::fprintf(f, "%s\n", head);
			for (const std::string &line : lines)
				std::fprintf(f, "%s\n", line.c_str());
			written = std::fclose(f) == 0;
		}
		say(std::string(head) + (m_rate_line.empty() ? std::string(": HiFi XI's passes are off (/hifi on).") : ": " + m_rate_line));
		if (written)
			say("The whole status (" + std::to_string(lines.size()) + " lines) is in " + path + ". /hifi status <word> shows the lines with a word "
				"(fx, names, ui, failed...).");
		else
		{
			say("The status file couldn't be written (" + path + "); its lines with \"failed\" follow.", true);
			report("failed");
		}
	}

	// /hifi weather [<name>|off|flash]: World FX's own weather forced to a weather (debug, not saved: worldfx::force_weather),
	// back to the real one, or a flash of lightning now; without one, what's forced and the names
	void weather(std::string rest)
	{
		while (!rest.empty() && rest.front() == ' ')
			rest.erase(rest.begin());
		while (!rest.empty() && rest.back() == ' ')
			rest.pop_back();
		if (rest == "flash")
		{
			worldfx::flash_lightning();
			say("Lightning now (World FX's own, while it draws the zone's weather).");
			return;
		}
		const bool known = rest.empty() || worldfx::force_weather(rest.c_str());
		if (!known)
			say("/hifi weather: no weather \"" + rest + "\".", true);
		say(worldfx::forced_weather_text());
		if (rest.empty() || !known)
		{
			size_t n = 0;
			const worldfx::weather_choice *c = worldfx::weather_choices(n);
			std::string names = "/hifi weather <name>|off|flash:";
			for (size_t i = 0; i < n; ++i)
				names += std::string(" ") + c[i].name + " (" + c[i].label + ")" + (i + 1 < n ? "," : ".");
			say(names);
		}
	}

	// /hifi gamedraw [zone|chars] [on|off]: one part of the game's own drawing switched (toggled without on|off), or
	// what's off now
	void gamedraw(std::string rest)
	{
		while (!rest.empty() && rest.front() == ' ')
			rest.erase(rest.begin());
		const size_t space = rest.find(' ');
		const std::string which = rest.substr(0, space), how = space == std::string::npos ? std::string() : rest.substr(space + 1);
		using hifi::game::gamedraw::part;
		if (which.empty())
		{
			say(hifi::game::gamedraw::status());
			return;
		}
		if ((which != "zone" && which != "chars") || (!how.empty() && how != "on" && how != "off"))
		{
			say("/hifi gamedraw zone|chars [on|off]: the game's own zone or character drawing on or off (toggled without on|off)");
			return;
		}
		const part p = which == "zone" ? part::zone : part::chars;
		// (native characters: while the model draw's stub is in, it's the one that leaves the draw)
		if (p == part::chars && hifi::game::charmodel::in())
		{
			const bool chars_off = how.empty() ? hifi::game::charmodel::game_draws() : how == "off";
			hifi::game::charmodel::set_game_draws(!chars_off);
			say(std::string("The game's own character drawing ") + (chars_off ? "OFF" : "on") + " (through the model draw's stub).");
			return;
		}
		const bool off = how.empty() ? !hifi::game::gamedraw::is_off(p) : how == "off";
		std::string why;
		if (!hifi::game::gamedraw::set(p, off, why))
			say("The game's " + std::string(p == part::zone ? "zone" : "character") + " drawing not switched: " + why, true);
		else
			say(hifi::game::gamedraw::status());
	}

	// The zone pass's slot markers in (once FFXiMain is there: the native zone draw needs them), and sent only while the
	// Direct3D 12 side is attached to see them
	void follow_zoneslot()
	{
		std::string why;
		if (!hifi::game::zoneslot::in() && !m_zoneslot_refused && hifi::game::image_known())
		{
			if (hifi::game::zoneslot::start(why))
				hifi::backend::log(0, "HiFi XI: the zone pass's slot marked (178CCE through our stub)");
			else
			{
				m_zoneslot_refused = true; // (not tried again: the game draws its zone itself)
				hifi::backend::log(1, ("HiFi XI: the zone pass's slot not marked: " + why).c_str());
			}
		}
		hifi::game::zoneslot::set_wanted(hifi::game::zoneslot::in() && hifi::backend::running() && worldfx::attached() != nullptr);
	}

	// (native characters) The character passes' slot markers in (the character data needs their frames), sent only while
	// the Direct3D 12 side is attached to see them
	void follow_charslot()
	{
		std::string why;
		if (!hifi::game::charslot::in() && !m_charslot_refused && hifi::game::image_known())
		{
			if (hifi::game::charslot::start(why))
				hifi::backend::log(0, "HiFi XI: the character passes' slots marked (0817E0 and 0C7E7C through our stubs)");
			else
			{
				m_charslot_refused = true; // (not tried again: the game draws its characters itself)
				hifi::backend::log(1, ("HiFi XI: the character passes' slots not marked: " + why).c_str());
			}
		}
		hifi::game::charslot::set_wanted(hifi::game::charslot::in() && hifi::backend::running() && worldfx::attached() != nullptr);
	}

	// (native characters) The model draw's stub in (after the character slots), taking over /hifi gamedraw chars's
	// state; the cache's device (while the Direct3D 12 side is attached) and its forgetting
	void follow_chardata(double now)
	{
		namespace cm = hifi::game::charmodel;
		using hifi::game::gamedraw::part;
		std::string why;
		if (!cm::in() && !m_chardata_refused && hifi::game::charslot::in())
		{
			const bool game_off = hifi::game::gamedraw::is_off(part::chars);
			if (game_off && !hifi::game::gamedraw::set(part::chars, false, why))
				m_chardata_refused = true;
			else if (cm::start(why))
			{
				cm::set_game_draws(!game_off);
				hifi::backend::log(0, "HiFi XI: the character models recorded (02B7E3 through our stub)");
			}
			else
			{
				m_chardata_refused = true;
				if (game_off)
				{
					std::string ignored;
					hifi::game::gamedraw::set(part::chars, true, ignored);
				}
			}
			if (m_chardata_refused)
				hifi::backend::log(1, ("HiFi XI: the character models not recorded: " + why).c_str());
		}
		if (cm::in())
		{
			hifi::chars::cache::frame_tick(hifi::backend::running() ? worldfx::attached() : nullptr, now);
			// (a texture that couldn't be read leaves the models using it to the game for good: said in the log as more
			// come, at most every 10 s)
			const hifi::chars::cache::counts c = hifi::chars::cache::get_counts();
			if (c.textures_failed > m_textures_failed && now - m_textures_failed_at >= 10.0)
			{
				m_textures_failed = c.textures_failed;
				m_textures_failed_at = now;
				hifi::backend::log(1, ("HiFi XI: " + std::to_string(c.textures_failed) + " character textures couldn't be read; models using them are left to the game: " +
					c.last_failure).c_str());
			}
			else if (c.textures_failed < m_textures_failed)
				m_textures_failed = c.textures_failed; // (let go: counted again from here)
		}
	}

	// (native characters) The en-spell elements' names for /hifi enspell, in charframe.hpp's kEn* order
	static constexpr const char *kEnspellNames[] = { "off", "fire", "ice", "wind", "earth", "thunder", "water", "light", "dark" };

	// The en-spell element of a status effect (Phoenix sql/spell_list.sql: Enfire .. Enwater 94-99, their IIs
	// 277-282, Enlight 274, Endark 288), kEnNone for any other
	static uint8_t enspell_of(int16_t effect)
	{
		if (effect >= 94 && effect <= 99)
			return uint8_t(hifi::chars::kEnFire + (effect - 94));
		if (effect >= 277 && effect <= 282)
			return uint8_t(hifi::chars::kEnFire + (effect - 277));
		return effect == 274 ? hifi::chars::kEnLight : effect == 288 ? hifi::chars::kEnDark : hifi::chars::kEnNone;
	}

	// (native characters) The en-spell effect on your own model's blades ([chars] enspell: auto = the element of the
	// en-spell on you, off, or an element's name = always that one), handed to the model recording as your actor
	void follow_enspell()
	{
		uint8_t element = hifi::chars::kEnNone;
		uintptr_t actor = 0;
		const std::string mode = hifi::game::option_text("chars", "enspell", "auto");
		if (g_core != nullptr && mode != "off")
		{
			IParty *const party = g_core->GetMemoryManager()->GetParty();
			IPlayer *const player = g_core->GetMemoryManager()->GetPlayer();
			IEntity *const entity = g_core->GetMemoryManager()->GetEntity();
			const uint32_t me = party->GetMemberTargetIndex(0);
			actor = me != 0 ? entity->GetActorPointer(me) : 0;
			for (uint8_t k = hifi::chars::kEnFire; k <= hifi::chars::kEnDark; ++k)
				if (mode == kEnspellNames[k] || (k == hifi::chars::kEnFire && mode == "on"))
					element = k;
			if (const int16_t *buffs = player->GetBuffs(); buffs != nullptr && element == hifi::chars::kEnNone && mode == "auto")
				for (int i = 0; i < 32 && element == hifi::chars::kEnNone; ++i)
					element = enspell_of(buffs[i]);
			if (actor == 0)
				element = hifi::chars::kEnNone;
		}
		hifi::game::charmodel::set_enspell(actor, element);
	}

	// (native characters) Your own actor, for the character motion: always adjusted ([chars] motion,
	// docs/character-motion.md), and the motion on or off as the option says
	void follow_motion()
	{
		uintptr_t actor = 0;
		if (g_core != nullptr)
			if (const uint32_t me = g_core->GetMemoryManager()->GetParty()->GetMemberTargetIndex(0); me != 0)
				actor = g_core->GetMemoryManager()->GetEntity()->GetActorPointer(me);
		hifi::game::motionfeed::set_player(actor);
		hifi::game::fxdraw::set_hand_move(hifi::game::motionfeed::hand_move); // (the weapon trails follow the corrected hand)
		hifi::game::motionfeed::set_on(hifi::game::charmodel::in() && hifi::game::option_on("chars", "motion", hifi::chars::options::kMotionByDefault));
	}

	// What the native renderers' pipelines are made ahead for: the world as our d3d8.dll makes it (one sample unless the
	// game's own settings ask for more; those are made at their first draw then), and a line in the log for each that was
	// made at a draw all the same
	static hifi::pipewarm::formats world_formats()
	{
		hifi::pipewarm::formats f;
		f.world = worldfx::float_world() ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
		return f;
	}
	void note_late_pipelines()
	{
		const uint32_t n = hifi::pipewarm::late().made.load(std::memory_order_relaxed);
		if (n == m_late_pipelines)
			return;
		m_late_pipelines = n;
		char line[160];
		std::snprintf(line, sizeof(line), "HiFi XI: %u pipelines made at a draw so far, not ahead (the longest %u ms)", n, hifi::pipewarm::late().longest_ms.load(std::memory_order_relaxed));
		hifi::backend::log(0, line);
	}

	// (native characters) HiFi XI's own character draw (its renderer made for the game's device first), its per-pixel
	// option; and whether models are left to it now: their data recorded, the renderer ready, and the characters' end
	// markers coming through (no more than 8 behind those sent)
	void follow_nativechars()
	{
		std::string why;
		const bool want = hifi::game::charmodel::in();
		ID3D12Device *const device = worldfx::attached();
		if (want && hifi::shaderwarm::ready() && !m_nativechars_refused && device != nullptr && !hifi::chars::inject::ready())
		{
			if (hifi::chars::inject::prepare_ahead(device, world_formats(), why) == hifi::pipewarm::state::failed)
			{
				m_nativechars_refused = true; // (not tried again: the game draws its characters itself)
				hifi::backend::log(1, ("HiFi XI: the native character renderer not made: " + why).c_str());
			}
		}
		hifi::chars::inject::set_options(hifi::game::option_on("chars", "perpixel", hifi::chars::options::kPerPixelByDefault),
			hifi::game::option_on("chars", "detail", hifi::chars::options::kDetailByDefault));
		// (and the cache makes detail maps only while they're on: for the textures decoded from then on)
		hifi::chars::cache::set_detail(hifi::game::option_on("chars", "detail", hifi::chars::options::kDetailByDefault));
		// (the zone's sun, for the light split's share of their light: the zone pass's of the last quarter second)
		{
			hifi::zone::inject::frame_camera c;
			const bool known = hifi::zone::inject::last_camera(c) && GetTickCount64() - c.at <= 250;
			hifi::chars::inject::set_sun(known ? c.sun_dir : nullptr, known ? c.sun_fade : 1.0f);
			// (and its lamps, when it drew the zone itself: the characters lit by the lamps the zone is lit by)
			static_assert(sizeof(hifi::zone::frame_lamp) == sizeof(hifi::chars::char_lamp) && hifi::zone::kMaxLamps == hifi::chars::kFrameLamps);
			hifi::zone::frame_lamp lamps[hifi::zone::kMaxLamps];
			const uint32_t lamp_count = known ? hifi::zone::inject::last_lamps(lamps) : 0;
			// (none handed over for now: with the zone lit by the game's own lamps again, the characters keep the game's lamp
			// slot too, 2026-10-29)
			(void)lamp_count;
			hifi::chars::inject::set_lamps(nullptr, 0);
		}
		follow_shine();
		follow_motion();
		// (their sun shadows from their meshes: World FX calls for them in its shading pass, once its renderer is up)
		if (!m_casters_set && hifi::chars::inject::ready())
		{
			worldfx::set_casters(all_casters, nullptr);
			m_casters_set = true;
		}
		const bool flowing = m_char_flow.update(hifi::game::charslot::get_counts().sent[3], hifi::chars::marks::get_counts().end);
		m_char_flowing = flowing;
		hifi::game::charmodel::set_native(want && flowing && hifi::chars::inject::ready());
	}

	// What the parts the game marks shiny mirror (docs/character-shine.md): the surroundings' cubes, taken at your chest
	// (the camera while you can't be found) as the last zone pass was lit, the game's sky behind them; a plain gradient of
	// the same light until there are any. [chars] shine, per-pixel light only: off, nothing is drawn for it.
	void follow_shine()
	{
		const bool on = hifi::shaderwarm::ready() && hifi::game::option_on("chars", "shine", hifi::chars::options::kShineByDefault) &&
			hifi::game::option_on("chars", "perpixel", hifi::chars::options::kPerPixelByDefault);
		hifi::zone::inject::environment e;
		const bool lit = hifi::zone::inject::last_environment(e);
		hifi::surroundings::place p;
		p.known = on && lit && GetTickCount64() - e.at <= 250;
		p.map = e.map;
		if (hifi::game::feed::own_position(p.at))
			p.at[1] -= 1.4f; // (y down)
		else
			std::memcpy(p.at, e.camera, sizeof(p.at));
		std::memcpy(p.sun_dir, e.sun_dir, sizeof(p.sun_dir));
		std::memcpy(p.sun, e.sun, sizeof(p.sun));
		std::memcpy(p.ambient, e.ambient, sizeof(p.ambient));
		hifi::surroundings::set_place(p);

		hifi::surroundings::air air;
		// (lit: a zone drawn in the last two seconds. At character select there is none, and the last zone's light isn't its)
		air.lit = lit && GetTickCount64() - e.at <= 2000;
		std::memcpy(air.fog, e.fog, sizeof(air.fog));
		std::memcpy(air.ambient, e.ambient, sizeof(air.ambient));
		if (grass::weather w; worldfx::weather_now(w) && w.record && w.sky_known)
		{
			air.sky = true;
			for (int k = 0; k < 3; ++k)
			{
				air.clear[k] = w.sky_clear[k] / 255.0f;
				for (int i = 0; i < 8; ++i)
					air.colors[i][k] = w.sky_colors[i][k] / 255.0f;
			}
			std::memcpy(air.heights, w.sky_heights, sizeof(air.heights));
			hifi::surroundings::set_sky(air.clear, air.colors, air.heights);
		}
		else
		{
			// (no sky to be had: a cave's, or before the first weather: the fog all round)
			float colors[8][3], heights[8];
			for (int i = 0; i < 8; ++i)
			{
				std::memcpy(colors[i], e.fog, sizeof(e.fog));
				heights[i] = i / 7.0f;
			}
			hifi::surroundings::set_sky(e.fog, colors, heights);
		}
		hifi::chars::shine_look look;
		look.on = on;
		hifi::surroundings::plain(look, air);
		ID3D12Resource *cubes[2] = {};
		hifi::chars::inject::set_surroundings(hifi::surroundings::cubes(cubes) ? cubes : nullptr);
		hifi::surroundings::look(look);
		hifi::chars::inject::set_shine(look);
	}

	// charslot's listener: the walk's begin and end to the character models' recording and the model actors'
	static void char_slot(uint32_t kind, uint32_t seq, uintptr_t actor)
	{
		// (the zone you're in at this frame's walk, for the ground under the characters' feet: none while zoning. Not the
		// party's, which lags)
		if (kind == 2)
			hifi::game::motionfeed::set_zone(hifi::game::feed::in() ? hifi::game::feed::zone() : 0);
		hifi::game::charmodel::on_slot(kind, seq, actor);
		hifi::game::modelactor::on_slot(kind, seq, actor);
	}

	// The native zone draw in (its renderer made for the game's device first), its per-pixel option; and each pass's
	// gate inputs: the zone's data, the Direct3D 12 side's readiness (its renderer, and the zone's end markers coming
	// through: no more than 8 behind the ones sent)
	void follow_native()
	{
		std::string why;
		// (the sun's shadow cascades from the zone this draws, once it draws one: World FX asks each frame it draws them)
		if (!m_zone_casters_set)
		{
			worldfx::set_zone_casters(hifi::zone::inject::zone_bounds_hook(), hifi::zone::inject::zone_draw_hook(), nullptr);
			worldfx::set_floor_source(hifi::zone::inject::floor_hook(), nullptr);
			hifi::surroundings::set_face_source(hifi::zone::inject::face_hook(), nullptr);
			worldfx::set_camera_source(frame_camera, nullptr);
			// (and the light split the zone and characters draw: World FX takes it in its shading pass)
			worldfx::set_light_source([](void *) { return hifi::light::take(); }, nullptr, [](void *) { return hifi::light::marks(); });
			m_zone_casters_set = true;
			// (and the zone's moving layer, with the characters, into World FX's casters' map each frame)
			if (!m_casters_set)
			{
				worldfx::set_casters(all_casters, nullptr);
				m_casters_set = true;
			}
		}
		ID3D12Device *const device = worldfx::attached();
		if (!hifi::game::zonedraw::in() && !m_native_refused && device != nullptr && hifi::game::zoneslot::in() && hifi::shaderwarm::ready())
		{
			const hifi::pipewarm::state made = hifi::zone::inject::prepare_ahead(device, world_formats(), why);
			const bool waiting = made == hifi::pipewarm::state::waiting; // (on its thread: the game draws its zone meanwhile)
			if (!waiting && (made == hifi::pipewarm::state::failed || !hifi::game::zonedraw::start(why)))
			{
				m_native_refused = true; // (not tried again: the game draws its zone itself)
				hifi::backend::log(1, ("HiFi XI: the native zone draw not started: " + why).c_str());
			}
			else if (!waiting)
				hifi::backend::log(0, "HiFi XI: the native zone draw in (17CBA8 through our stub; the renderer made)");
		}
		hifi::zone::inject::set_options(hifi::game::option_on("zone", "perpixel", hifi::zone::options::kPerPixelByDefault));
		// (the sun's shadows and the lamps' glow are the native passes' own, always: src/render/sun_shadows.hpp. The old
		// [zone] nativeshadows and nativelamps in a settings file are simply not read any more.)
	}
	// World FX's casters each frame (worldfx::set_casters): the characters and monsters from their meshes, then the zone's
	// moving layer (its swaying plants, doors and elevators) into the same map. Whether either drew.
	static bool all_casters(void *, ID3D12GraphicsCommandList *list, const float world_to_clip[16], D3D12_CPU_DESCRIPTOR_HANDLE dsv, UINT size)
	{
		const bool chars = hifi::chars::inject::record_casters(list, world_to_clip, dsv, size);
		const bool zone = hifi::zone::inject::record_zone_movers(list, world_to_clip, dsv, size);
		return chars || zone;
	}
	// The camera of the frame dgVoodoo is finishing, for World FX: the zone pass's (its frame record, with the jitter it
	// was drawn with) when one was recorded in the last quarter second
	static bool frame_camera(void *, float view[16], float proj[16])
	{
		hifi::zone::inject::frame_camera c;
		if (!hifi::zone::inject::last_camera(c) || GetTickCount64() - c.at > 250)
			return false;
		std::memcpy(view, c.view, 64);
		std::memcpy(proj, c.proj, 64);
		return true;
	}

	// The frame rate's state (hifps's frame step: on, the cap; its speed-ups: which are on, why one isn't) into hifixi.log
	// at start and whenever it changes, and kept with the frame rate now for the GPU crash and hang reports
	void follow_frame_rate()
	{
		const std::string state = "frame step " + hifi::game::hifps::state_line() + "; speed-ups " + hifi::game::hifps::exp::state_line();
		if (state != m_rate_logged)
		{
			m_rate_logged = state;
			hifi::backend::log(0, ("HiFi XI: frame rate: " + state).c_str());
		}
		char now[48];
		std::snprintf(now, sizeof(now), "; %.0f fps", hifi::game::hifps::fps());
		const std::lock_guard<std::mutex> lock(g_rate_mutex);
		g_rate_state = state + now;
	}

	// The debug overlay's lines (Advanced: "Show what's drawing on screen"), made again every half second
	void follow_overlay()
	{
		m_overlay.clear();
		if (!hifi::game::option_on("debug", "overlay", false))
			return;
		char line[256];
		std::snprintf(line, sizeof(line), "HiFi XI %.2f: %s", kVersion, hifi::backend::own_d3d8() ? "Direct3D 8 -> Direct3D 12 through HiFi XI's d3d8.dll" :
			"another d3d8.dll is loaded (not HiFi XI's): HiFi XI's drawing is off");
		m_overlay.push_back(line);
		if (m_gpu_line.empty())
			if (ID3D12Device *const device = worldfx::attached())
				m_gpu_line = "GPU: " + gpu_crash::gpu_name(device);
		m_overlay.push_back(m_gpu_line.empty() ? std::string("GPU: not attached yet") : m_gpu_line);
		const std::vector<std::string> fg = hifi::framegen::status();
		m_overlay.push_back(hifi::framegen::wanted() ? "Present: AMD's swap chain (frame generation)" + (fg.size() > 1 ? ": " + fg[1].substr(18, 90) : std::string()) :
			"Present: DXGI's swap chain (no frame generation)");
		std::snprintf(line, sizeof(line), "FSR: %s; scenery per pixel: %s; the GPU: %s", hifi::upscale::temporal_running() ? "drawing" : "not drawing",
			hifi::game::option_on("zone", "perpixel", hifi::zone::options::kPerPixelByDefault) ? "on" : "off", gpu_crash::lost() ? "LOST" : "running");
		m_overlay.push_back(line);
		m_overlay.push_back("Frame rate: " + m_rate_logged);
		for (const std::string &l : worldfx::overlay_lines())
			m_overlay.push_back(l);
	}

	// The world upscaled to the screen (src/upscale): its options, and its passes made for the game's device (with what
	// dgVoodoo's thread has asked for since: the screen-size texture, a pipeline for the back buffer's format)
	void follow_upscale()
	{
		const bool fsr = hifi::game::option_on("upscale", "fsr", true);
		hifi::upscale::set_options(fsr && !m_upscale_refused, true /* (FSR 3.1 always; the FSR 2 switch is gone since 0.59) */, hifi::game::option_number("upscale", "sharpen", 0.4f),
			true /* (FSR 3.1, else FSR 2 when it can't be made; no switch since 0.59) */);
		hifi::framegen::set_on(fsr && hifi::game::option_on("upscale", "framegen", false));
		hifi::framegen::set_automatic(hifi::game::option_on("upscale", "framegen_auto", true));
		// (FSR's masks: the world copied at World FX's passes as well as at the characters' end)
		hifi::upscale::masks::set_on(hifi::game::option_on("upscale", "masks", true));
		// (the characters' own motion for FSR: drawn while it runs)
		hifi::upscale::set_chars_motion_source(&hifi::chars::inject::motion);
		ID3D12Device *const device = worldfx::attached();
		std::string why;
		if (fsr && !m_upscale_refused && device != nullptr && !hifi::upscale::prepare(device, why))
		{
			m_upscale_refused = true; // (not tried again: the game's stretch stays)
			hifi::backend::log(1, ("HiFi XI: the upscale passes not made: " + why).c_str());
		}
	}

	// The four projection calls through ours for FSR 2's jitter (src/game/jitter), once FFXiMain is there; offsets only
	// while FSR 2 draws (Direct3DPresent)
	void follow_jitter()
	{
		std::string why;
		if (!hifi::game::jitter::in() && !m_jitter_refused && hifi::game::image_known())
		{
			if (hifi::game::jitter::start(why))
				hifi::backend::log(0, "HiFi XI: the projection calls through ours (FSR 2's jitter)");
			else
			{
				m_jitter_refused = true;
				hifi::backend::log(1, ("HiFi XI: the projection calls not taken (no jitter for FSR 2): " + why).c_str());
			}
		}
	}

	// The model actors (ships, Mog House furniture, gardening plants) drawn by the zone renderer at the characters' end
	// marker (src/game/modelactor): the call through ours once the native zone draw and the character slots are in; their
	// DATs' data loaded as they're seen; left to HiFi XI while its renderer is up and the characters' end markers come
	// through (m_char_flow, kept by follow_nativechars)
	void follow_modelactor()
	{
		namespace ma = hifi::game::modelactor;
		std::string why;
		if (!ma::in() && !m_modelactor_refused && hifi::game::zonedraw::in() && hifi::game::charslot::in())
		{
			ma::set_data(hifi::zone::actordata::find);
			if (ma::start(why))
				hifi::backend::log(0, "HiFi XI: the model actors drawn natively (0C4CC8's call through ours)");
			else
			{
				m_modelactor_refused = true; // (not tried again: the game draws them itself)
				hifi::backend::log(1, ("HiFi XI: the model actors left to the game: " + why).c_str());
			}
		}
		ma::set_native(ma::in() && m_char_flowing && hifi::zone::inject::actors_ready());
	}

	// The shaders being compiled in the background (the first start after an install or an update): a bar
	// low in the middle of the screen, gone once they're done. It takes no clicks.
	static void draw_loading()
	{
		const hifi::shadermeter::look l = hifi::shadermeter::read();
		if (!l.shown)
			return;
		const ImVec2 screen = g_gui->GetIO().DisplaySize;
		const float width = std::clamp(screen.x * 0.28f, 260.0f, 620.0f);
		g_gui->SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y * 0.92f), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
		g_gui->SetNextWindowBgAlpha(0.75f);
		if (g_gui->Begin("##hifixi_loading", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
				ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav))
		{
			g_gui->Text(l.pipelines ? "HiFi XI is preparing its shaders for your graphics card: %u of %u" : "HiFi XI is preparing its shaders: %u of %u", l.done, l.total);
			char percent[16];
			std::snprintf(percent, sizeof(percent), "%d%%", int(l.fraction * 100.0f));
			g_gui->PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.89f, 0.71f, 0.38f, 1.0f)); // (the menu's accent)
			g_gui->ProgressBar(l.fraction, ImVec2(width, 0.0f), percent);
			g_gui->PopStyleColor(1);
			g_gui->TextDisabled("This happens once after an update. You can play meanwhile.");
		}
		g_gui->End();
	}

	void native_gate()
	{
		const bool want = hifi::game::zonedraw::in();
		const bool flowing = m_zone_flow.update(hifi::game::zoneslot::get_counts().sent[1], hifi::backend::zone_ends_seen());
		hifi::game::zonedraw::set_state(want, hifi::zone::native::ready_zone(0), hifi::zone::native::ready_zone(1), flowing && hifi::zone::inject::ready());
	}

public:
	const char *GetName() const override { return "hifixi"; }
	const char *GetAuthor() const override { return "Relli"; }
	const char *GetDescription() const override { return "HiFi XI: higher frame rates, longer view distance and a richer world, in one plugin."; }
	const char *GetLink() const override { return "https://github.com/relliko/hifixi"; }
	double GetVersion() const override { return kVersion; }
	double GetInterfaceVersion() const override { return ASHITA_INTERFACE_VERSION; }
	int32_t GetPriority() const override { return 0; }
	uint32_t GetFlags() const override
	{
		return uint32_t(Ashita::PluginFlags::UseCommands) | uint32_t(Ashita::PluginFlags::UseDirect3D) | uint32_t(Ashita::PluginFlags::UsePackets);
	}

	bool Initialize(IAshitaCore *core, ILogManager *logger, const uint32_t id) override
	{
		m_core = core;
		m_log = logger;
		m_id = id;
		g_core = core;
		g_gui = core->GetGuiManager();
		g_ashita_log = logger;
		// Pinned: our d3d8.dll calls into this DLL at its marks and AMD's threads into its frame generation, so it stays
		// loaded even after Ashita unloads the plugin
		HMODULE self = nullptr;
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&now_seconds), &self);
		hifi::backend::set_log_sink(ashita_log);
		hifi::game::hifps::exp::set_ashita(core);
		// (the characters' visibility test: answered by World FX's VisTest, occlusion tests every frame then)
		hifi::game::feed::set_actor_handoff(hifi::game::hifps::exp::set_actors_elsewhere);
		// (the zone pass's begin and end to the native zone draw)
		hifi::game::zoneslot::set_listener(hifi::game::zonedraw::on_slot);
		hifi::game::charslot::set_listener(char_slot); // (native characters, and the model actors in the same walk)
		start();
		// (the zone's and characters' shaders ahead, before their renderers are made: after an update the game's thread
		// waited 36 s for them. draw_loading's bar meanwhile)
		hifi::shaderwarm::start(hifi::native_shader_jobs(), [](size_t compiled, double seconds) {
			if (compiled == 0)
				return;
			char line[160];
			std::snprintf(line, sizeof(line), "HiFi XI: %zu of the zone's and characters' shaders compiled in the background in %.1f s (kept for the next start)", compiled, seconds);
			hifi::backend::log(0, line);
		});
		hifi::bake::runner::start(hifi::backend::folder());
		hifi::hangwatch::start(hifi::backend::folder(), hifi::backend::log, hang_context);
		gpu_crash::add_section(hifi::zone::breadcrumb_report); // (the native zone pass's breadcrumbs in a GPU crash report)
		gpu_crash::add_section(rate_section);                   // (and the frame rate's state: on, the cap, the speed-ups)
		gpu_crash::add_section(hifi::pack::crash_section);      // (and the game's memory, whether a bake runs: src/pack/memwatch)
		// (the texture pack's module calls the zones' and model actors' glue first (src/zone/zonepack: ordered by the last
		// zone pass's camera), then the characters' (src/chars/charpack: the models the game drew itself in its line); in
		// pack_wiring so packjoin_test makes the same calls)
		hifi::pack_wiring::wire(hifi::game::zonedraw::camera, hifi::backend::log, hifi::pack_wiring::game_drawn_models);
		return true;
	}

	void Release() override
	{
		// (the game's own drawing back first, while the log still takes the reason it can't be)
		std::string why;
		// (the own-frame passes first: the game draws each of them again)
		for (const hifi::passes::module &m : hifi::passes::modules())
		{
			if (m.stop != nullptr && !m.stop(why))
				ashita_log(1, (std::string(m.name) + " not put back: " + why).c_str());
			if (m.device != nullptr)
				m.device(nullptr);
		}
		if (!hifi::game::gamedraw::stop(why))
			ashita_log(1, ("the game's own drawing not put back: " + why).c_str());
		// (the game draws its zone again first; the renderer's objects are left: dgVoodoo's lists may still hold them)
		if (!hifi::game::zonedraw::stop(why))
			ashita_log(1, ("the native zone draw not taken out: " + why).c_str());
		hifi::game::zoneslot::set_listener(nullptr);
		// (the zone's data stays: the renderer may still be drawing with it on dgVoodoo's lists)
		hifi::game::zoneslot::set_wanted(false);
		if (!hifi::game::jitter::stop(why))
			ashita_log(1, ("the projection calls not put back: " + why).c_str());
		if (!hifi::game::zoneslot::stop(why))
			ashita_log(1, ("the zone pass's slot markers not taken out: " + why).c_str());
		// (the model actors: the game draws them again; their data stays, as the zone's)
		hifi::game::modelactor::set_native(false);
		if (!hifi::game::modelactor::stop(why))
			ashita_log(1, ("the model actors' call not put back: " + why).c_str());
		// (native characters: the game draws every model again, then the model draw's stub out, the game's own drawing back
		// with it; the renderer's objects are left: dgVoodoo's lists may still hold them)
		hifi::surroundings::set_face_source(nullptr, nullptr); // (no more sides drawn; its objects left, as the renderer's)
		hifi::game::charmodel::set_native(false);
		if (!hifi::game::charmodel::stop(why))
			ashita_log(1, ("the model draw's stub not taken out: " + why).c_str());
		hifi::game::fxdraw::set_hand_move(nullptr);
		hifi::game::motionfeed::stop(); // (its thread, which reads the zones' ground, ended)
		hifi::chars::clear_frames();
		hifi::chars::cache::stop();
		hifi::game::charslot::set_wanted(false);
		if (!hifi::game::charslot::stop(why))
			ashita_log(1, ("the character slot markers not taken out: " + why).c_str());
		hifi::hangwatch::stop();
		hifi::backend::set_log_sink(nullptr);
		g_ashita_log = nullptr;
		m_menu = false;
		hifi::bake::runner::stop();
		hifi::game::feed::stop();
		hifi::game::hifps::exp::stop();
		hifi::game::hifps::stop();
		hifi::game::drawcull::stop();
		hifi::game::hifps::exp::set_ashita(nullptr);
		g_core = nullptr;
		hifi::backend::stop();
		hifi::sun::release(); // (World FX's shadow map copy the native passes were handed: retire holds what lists used)
		hifi::retire::release_all(); // (nothing of ours is recorded after this: what the GPU has done with let go)
	}

	bool HandleCommand(int32_t mode, const char *command, bool injected) override
	{
		UNREFERENCED_PARAMETER(mode);
		UNREFERENCED_PARAMETER(injected);
		if (command == nullptr || _strnicmp(command, "/hifi", 5) != 0 || (command[5] != '\0' && command[5] != ' '))
			return false;
		std::string arg = command + 5;
		while (!arg.empty() && arg.front() == ' ')
			arg.erase(arg.begin());
		if (arg == "reset")
		{
			m_presents = 0;
			m_since = now_seconds();
			say("Counts started again.");
		}
		else if (arg == "status" || arg.rfind("status ", 0) == 0)
			report(arg.substr(6));
		else if (pass_command(arg))
		{
		}
		else if (arg == "gpu")
		{
			// (World FX's GPU time by section, the costliest first)
			for (const std::string &line : worldfx::gpu_times())
				say(line);
			float side = 0.0f, blur = 0.0f;
			hifi::surroundings::cost(side, blur);
			char line[160];
			std::snprintf(line, sizeof(line), "surroundings (for shine): a side %.3f ms, the last of a set with the blur %.3f ms; nothing between sets", side, blur);
			say(line);
		}
		else if (arg == "glows")
		{
			// (what lights the scene now: the glowing fixtures, then the effects, nearest first)
			say(hifi::game::glows::status());
			for (const std::string &line : hifi::game::glows::list(g_entities))
				say("  " + line);
		}
		else if (arg == "gamedraw" || arg.rfind("gamedraw ", 0) == 0)
			gamedraw(arg.substr(8));
		else if (arg == "nativezone" || arg.rfind("nativezone ", 0) == 0)
		{
			const std::string how = arg.size() > 11 ? arg.substr(11) : std::string();
			if (how == "perpixel on" || how == "perpixel off")
				hifi::game::set_option_on("zone", "perpixel", how == "perpixel on");
			else if (!how.empty())
				say("/hifi nativezone [perpixel on|off]: what HiFi XI's own zone drawing is doing (the game draws what it can't), with its per-pixel lighting or the game's");
			follow_native();
			say(hifi::game::zonedraw::status());
			for (const std::string &line : hifi::zone::inject::status())
				say(line);
		}
		else if (arg == "zonedata")
		{
			say("Native zone data: each zone's meshes, textures and normal maps go on the GPU as it's entered.");
			for (const std::string &line : hifi::zone::native::status())
				say(line);
		}
		else if (arg == "zoneslot")
		{
			say(hifi::game::zoneslot::status());
		}
		else if (arg == "charslot") // (native characters)
		{
			say(hifi::game::charslot::status());
			say(hifi::chars::marks::status());
		}
		else if (arg == "chardata") // (native characters)
		{
			say("Native character data: each model the game draws is recorded, its meshes and textures put on the GPU as they're first seen.");
			say(hifi::game::charmodel::status());
			for (const std::string &line : hifi::chars::cache::status())
				say(line);
		}
		else if (arg == "nativechars detail" || arg == "nativechars detail on" || arg == "nativechars detail off") // (native characters)
		{
			const bool on = arg == "nativechars detail" ? !hifi::game::option_on("chars", "detail", hifi::chars::options::kDetailByDefault) : arg == "nativechars detail on";
			hifi::game::set_option_on("chars", "detail", on);
			follow_nativechars();
			say(on ? (hifi::game::option_on("chars", "perpixel", hifi::chars::options::kPerPixelByDefault)
				? "Character detail maps on: relief, metal's shine and cavities guessed from each texture (the characters on screen are loaded again for them: the game draws them for a moment meanwhile)."
				: "Character detail maps on, but they need per-pixel lighting (/hifi nativechars perpixel on).")
				: "Character detail maps off.");
		}
		else if (arg == "nativechars shine" || arg == "nativechars shine on" || arg == "nativechars shine off") // (docs/character-shine.md)
		{
			const bool on = arg == "nativechars shine" ? !hifi::game::option_on("chars", "shine", hifi::chars::options::kShineByDefault) : arg == "nativechars shine on";
			hifi::game::set_option_on("chars", "shine", on);
			follow_nativechars();
			say(on ? (hifi::game::option_on("chars", "perpixel", hifi::chars::options::kPerPixelByDefault)
				? "Shine on: metal armour and weapons mirror what's around you and catch the light."
				: "Shine on, but it needs per-pixel lighting (/hifi nativechars perpixel on).")
				: "Shine off.");
			say(hifi::surroundings::status());
		}
		else if (arg == "weapon" || arg == "weapon on" || arg == "weapon off") // (docs/character-motion.md)
		{
			const bool out = arg == "weapon" ? !hifi::game::motionfeed::weapon() : arg == "weapon on";
			hifi::game::motionfeed::set_weapon(out);
			say(out ? "Weapon drawn, in its fighting stance: on your screen only, the game doesn't know (/hifi weapon puts it away)." : "Weapon put away.");
		}
		else if (arg == "nativechars motion" || arg == "nativechars motion on" || arg == "nativechars motion off") // (docs/character-motion.md)
		{
			const bool on = arg == "nativechars motion" ? !hifi::game::option_on("chars", "motion", hifi::chars::options::kMotionByDefault) : arg == "nativechars motion on";
			hifi::game::set_option_on("chars", "motion", on);
			follow_nativechars();
			say(on ? "Character motion on: feet on the ground, weight in the body, heads that lead." : "Character motion off: the game's own.");
			say(hifi::game::motionfeed::status());
		}
		else if (arg == "nativechars" || arg == "nativechars perpixel" || arg == "nativechars perpixel on" || arg == "nativechars perpixel off") // (native characters)
		{
			if (arg != "nativechars")
			{
				const bool on = arg == "nativechars perpixel" ? !hifi::game::option_on("chars", "perpixel", hifi::chars::options::kPerPixelByDefault) : arg == "nativechars perpixel on";
				hifi::game::set_option_on("chars", "perpixel", on);
				follow_nativechars();
			}
			say(std::string("Native characters: HiFi XI draws each model whose data is on the GPU, the game the rest") +
				(hifi::game::option_on("chars", "perpixel", hifi::chars::options::kPerPixelByDefault) ? "; lit per pixel." : "; lit as the game lights them."));
			say(hifi::game::charmodel::status());
			for (const std::string &line : hifi::chars::inject::status())
				say(line);
		}
		else if (arg == "enspell" || arg.rfind("enspell ", 0) == 0) // (native characters)
		{
			const std::string want = arg.size() > 8 ? arg.substr(8) : std::string();
			bool known = want.empty() || want == "auto";
			for (const char *name : kEnspellNames)
				known = known || want == name;
			if (!known)
				say("/hifi enspell auto|off|fire|ice|wind|earth|thunder|water|light|dark");
			else
			{
				if (!want.empty())
					hifixi_set_option("chars", "enspell", want.c_str());
				follow_enspell();
				const std::string chosen = hifi::game::option_text("chars", "enspell", "auto");
				say(chosen == "auto" ? "En-spell effect: on your blades while an en-spell is on you, in its element." :
					chosen == "off" ? "En-spell effect: off." : "En-spell effect: always " + chosen + " on your blades (/hifi enspell auto for the real one).");
			}
		}
		else if (arg == "upscale" || arg.rfind("upscale ", 0) == 0)
		{
			const std::string how = arg.size() > 8 ? arg.substr(8) : std::string();
			if (how == "on" || how == "off")
				hifi::game::set_option_on("upscale", "fsr", how == "on");
			else if (how.rfind("sharpen ", 0) == 0)
				hifixi_set_option("upscale", "sharpen", how.substr(8).c_str());
			else if (how == "framegen on" || how == "framegen off")
				hifi::game::set_option_on("upscale", "framegen", how == "framegen on");
			else if (!how.empty())
				say("/hifi upscale [on|off] [sharpen <0..1>] [framegen on|off]: the world upscaled to the screen with AMD FSR; frame generation (on from the next start)");
			follow_upscale();
			for (const std::string &line : hifi::upscale::status())
				say(line);
			for (const std::string &line : hifi::framegen::status())
				say(line);
		}
		else if (arg == "weather" || arg.rfind("weather ", 0) == 0)
			weather(arg.substr(7));
		else if (arg.empty() || arg == "menu")
			m_menu = !m_menu;
		else if (arg == "off")
		{
			hifi::backend::stop();
			say("HiFi XI's passes off: the game draws as without it (/hifi on puts them back).");
		}
		else if (arg == "on")
		{
			std::string why;
			if (!hifi::backend::started())
				start();
			else if (hifi::backend::resume(why))
				say("HiFi XI's passes on again.");
			else
				say("HiFi XI's passes can't go in: " + why, true);
		}
		else
			say("/hifi: the menu; /hifi status: what HiFi XI has seen; /hifi glows: the glows lighting the scene now; /hifi gpu: World FX's GPU time by section; /hifi gamedraw zone|chars [on|off]: the game's own drawing off (debug); /hifi zoneslot: the zone pass's markers; /hifi charslot: the character passes' markers; /hifi chardata: the characters' data on the GPU; /hifi nativechars [perpixel|detail|shine|motion [on|off]]: HiFi XI drawing the characters; /hifi weapon [on|off]: your weapon carried drawn, on your screen only; /hifi enspell [auto|off|<element>]: the en-spell effect on your blades; /hifi zonedata: each zone's data on the GPU; /hifi nativezone [perpixel on|off]: HiFi XI drawing the zone; /hifi weather <name>|off|flash: World FX's own weather forced (debug); /hifi textures [on|off|compare|reload|status]: the texture pack; /hifi reset: its counts again; /hifi off|on: its passes off or on again.");
		return true;
	}

	// The action packet (weapon skills cutting the grass) and the zone-in packet (a Mog House), read only
	bool HandleIncomingPacket(uint16_t id, uint32_t size, const uint8_t *data, uint8_t *modified, uint32_t size_chunk, const uint8_t *data_chunk, bool injected, bool blocked) override
	{
		UNREFERENCED_PARAMETER(modified);
		UNREFERENCED_PARAMETER(size_chunk);
		UNREFERENCED_PARAMETER(data_chunk);
		UNREFERENCED_PARAMETER(injected);
		if (!blocked && hifi::backend::running())
			hifi::game::feed::packet_in(id, data, size, g_entities);
		return false;
	}

	bool Direct3DInitialize(IDirect3DDevice8 *device) override
	{
		UNREFERENCED_PARAMETER(device);
		return true;
	}

	void Direct3DPresent(const RECT *, const RECT *, HWND, const RGNDATA *) override
	{
		m_presents++;
		hifi::hangwatch::present();
		const double now = now_seconds();
		// The frame rate first (the cap waits here, before the frame is shown), then the game-side parts: hifps's,
		// and drawcull's work, each following its options every half second
		hifi::game::hifps::present(now);
		// (each step's time from here, logged when the present took long: where a hitch on the game's thread went. A
		// blizzard forced on 2026-11-02 stalled it 1.3 s outside HiFi XI's passes, and nothing said where)
		slow_present slow;
		hifi::game::hifps::exp::present(now);
		hifi::game::drawcull::frame(now);
		// (the next frame's offset, before the camera tick builds its projection: only while FSR 2 draws to take it back out)
		hifi::game::jitter::set_on(hifi::upscale::temporal_running());
		hifi::chars::inject::set_motion_wanted(hifi::upscale::temporal_running()); // (the characters' own motion for FSR)
		worldfx::set_blade_motion(hifi::upscale::temporal_running()); // (the grass's own motion for FSR 2)
		hifi::game::jitter::set_phases(hifi::upscale::jitter_phases());
		hifi::game::jitter::next_frame();
		// (the tint this frame's resolve was drawn with: FSR's picture takes it too)
		hifi::upscale::set_tint(hifi::game::resolve_tint());
		// (the device removed: frame generation stopped before AMD's code is called again, and the player told once)
		if (gpu_crash::lost() && !m_gpu_lost)
		{
			m_gpu_lost = true;
			// (what FSR and frame generation were doing, in the log for the report)
			for (const std::string &line : hifi::framegen::status())
				hifi::backend::log(1, ("HiFi XI: at the GPU's stop, " + line).c_str());
			for (const std::string &line : hifi::upscale::status())
				hifi::backend::log(1, ("HiFi XI: at the GPU's stop, " + line).c_str());
			hifi::framegen::device_lost();
			say("The GPU stopped (Direct3D removed the device). HiFi XI has stopped drawing; restart the game. "
				"Report: bootloader\\worldfx-gpu-crash.txt", true);
		}
		hifi::framegen::present(); // (frame generation on or off as FSR 2 runs and the setting says)
		slow.step("frame rate, culling, frame generation");
		if (now >= m_next_update)
		{
			m_next_update = now + 0.5;
			hifi::game::hifps::update();
			hifi::game::hifps::exp::update();
			follow_frame_rate();
			hifi::game::drawcull::update();
			follow_zoneslot();
			follow_charslot(); // (native characters)
			follow_chardata(now);
			follow_nativechars();
			follow_enspell();
			follow_native();
			note_late_pipelines();
			follow_modelactor();
			follow_upscale();
			follow_jitter();
			for (const hifi::passes::module &m : hifi::passes::modules())
				if (m.update != nullptr)
					m.update(now);
			follow_overlay();
			slow.step("settings followed");
		}
		// (the game's parts while World FX runs here: the worldfx Ashita addon's work; the zone's files made the first
		// time it's entered)
		if (hifi::backend::running())
		{
			const hifi::game::feed::party p = party_now();
			hifi::game::feed::frame(g_entities, p, now);
			slow.step("the game's data for World FX");
			// (the native zone renderer's data for the zone and its second map)
			hifi::zone::native::frame(worldfx::attached(), p.in_game ? hifi::game::feed::zone() : 0, p.in_game ? hifi::game::zonedraw::second_map() : 0, true);
			native_gate();
			slow.step("the native zone's data");
			// (the model actors' DATs, as they're seen)
			hifi::zone::actordata::frame(worldfx::attached(), p.in_game && hifi::game::modelactor::in(), p.in_game ? hifi::game::feed::zone() : 0);
			slow.step("the model actors' data");
			// (the texture pack's textures sampled with more detail under FSR while the pack is in use, the zone's and the
			// characters': log2 of the world's width over the screen's, at least -1.0 more; none else)
			hifi::pack_wiring::follow_texture_bias();
			// (the own-frame passes, src/host/passes.hpp: the device as it's known, then each present)
			if (ID3D12Device *const device = worldfx::attached(); device != m_pass_device)
			{
				m_pass_device = device;
				for (const hifi::passes::module &m : hifi::passes::modules())
					if (m.device != nullptr)
						m.device(device);
			}
			for (const hifi::passes::module &m : hifi::passes::modules())
				if (m.present != nullptr)
					m.present(now, p.in_game);
			// (only while World FX draws into the game's world: on another output its files would go unused)
			if (const uint32_t zone = hifi::game::feed::zone(); zone != m_zone && worldfx::drawing() != 0)
			{
				m_zone = zone;
				hifi::bake::runner::zone_entered(zone);
			}
			slow.step("the own-frame passes");
		}
		hifi::backend::present();
		slow.step("World FX");
		slow.log_if_slow();
		if (g_gui != nullptr && hifi::game::option_on("hifps", "counter", true) && hifi::game::hifps::fps() > 0.0)
		{
			// (the frame rate, top left)
			g_gui->SetNextWindowPos(ImVec2(6.0f, 4.0f), ImGuiCond_Always);
			g_gui->SetNextWindowBgAlpha(0.0f);
			if (g_gui->Begin("##hifixi_fps", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
					ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav))
				g_gui->Text("%.0f", hifi::game::hifps::fps());
			g_gui->End();
		}
		if (g_gui != nullptr && !m_overlay.empty())
		{
			// (the debug overlay, under the frame rate)
			g_gui->SetNextWindowPos(ImVec2(6.0f, 26.0f), ImGuiCond_Always);
			g_gui->SetNextWindowBgAlpha(0.6f);
			if (g_gui->Begin("##hifixi_overlay", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
					ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav))
				for (const std::string &line : m_overlay)
					g_gui->Text("%s", line.c_str());
			g_gui->End();
		}
		if (g_gui != nullptr)
			draw_loading();
		if (m_menu && g_gui != nullptr)
			hifi::ui::draw_menu(ashita_gui(), &m_menu);
	}
};

extern "C" double __stdcall expGetInterfaceVersion(void)
{
	return ASHITA_INTERFACE_VERSION;
}

extern "C" IPlugin *__stdcall expCreatePlugin(const char *args)
{
	UNREFERENCED_PARAMETER(args);
	return new hifixi();
}

extern "C" void __stdcall expDestroyPlugin(IPlugin *instance)
{
	delete instance;
}
