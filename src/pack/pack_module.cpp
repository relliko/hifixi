/*
 * The texture pack as an own-frame module (src/host/passes.hpp), "textures" (pack_module.hpp; the design:
 * docs/texture-pack/zones.md "The module's lifecycle"). All of it runs on the game's thread: update every half second,
 * present each present, device on a change, the commands, stop first in the plugin's Release.
 *
 *   - [textures] pack (off by default) and a pack folder (<bootloader>\hifixi-pack, pack.idx in it) turn it on: the
 *     streamer (src/pack/stream) started once a session with the game's device, the pack opened on its worker (never
 *     read here), owners told the epoch they ask in once it's open. Turned off: every owner dropped first, the loaders
 *     out of pack mode, the pack closed on the worker (its files let go: the folder can be deleted), the streamer
 *     paused (kOff) but kept (its ring's address space isn't given back: streamer.md "As built").
 *   - The order at every close, open (on, reload) and stop is the consumers' clear_all first (the zones', then the
 *     characters'), in the same call (zones.md decision 2): no owner holds a ticket of the epoch the call ends.
 *   - States: off, opening, on, failed (the open refused the pack: why in the status), lost (the device removed: nothing
 *     more for the session). After a GPU stop (backend::safe_start) the pack stays off for the session unless /hifi
 *     textures on says otherwise.
 *   - Each update: the streamer's limits (video memory from gpu_crash::video_memory, [textures] budget_mb, the address
 *     space from memwatch, [textures] per_present_mb), its log lines into hifixi.log, the status and menu strings
 *     (status() and menu_lines() only hand them out). Each present: stream::on_present, the quiet window (kQuiet), then
 *     the consumers' frames, in the order they were added.
 *   - The log (M6): what the first look found (none, a folder without pack.idx, found but off), a safe start's pause,
 *     the open (or why the pack can't be used: another HiFi XI's version, damaged, copied only in part), the game's
 *     files against the pack's (index::client_differs), the pack as each zone left had it, the streamer's lines at most
 *     kLogLinesAnOpen an open, and once when the data files look damaged (kBadAtLeast, kBadPercent; the menu says it
 *     too). A pack copied from another PC is never read partly: refused whole with a reason, or used with misses.
 *   - As in M1, the game's memory measured and reported: the address space and its largest free block (memwatch, on its
 *     own thread), the video memory, the characters' and the zone's bytes on the GPU, each zone's lowest free memory
 *     (logged once as the next zone comes), and whether a texture bake runs.
 *   - M7: a pack being made in the pack folder (hifixi-enhanced-textures). memwatch's thread reads its progress.txt and
 *     whether pack.lock is there every 3 s (set_pack_folder at each look); each update turns that text into a line
 *     (build_line: nothing for a damaged file or a finished pack), for the menu, the status and, as it appears, the log.
 *     The menu's section is shown with no pack too: then it says how to get one (no button that starts a build).
 */

#include <windows.h>
#include "pack_module.hpp"
#include "maker.hpp"
#include "memwatch.hpp"
#include "pack.hpp"
#include "packoptions.hpp"
#include "stream.hpp"
#include "../backend/backend.hpp"
#include "../bake/dat.hpp"
#include "../chars/cache.hpp"
#include "../game/feed.hpp"
#include "../game/game.hpp"
#include "../host/passes.hpp"
#include "../render/gpu_crash.hpp"
#include "../zone/native.hpp"
#include "../zone/zone_gpu.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace hifi::pack
{
	namespace
	{
		namespace mw = memwatch;
		namespace opt = options;

		// A pack whose data files look damaged (copied only in part, or bytes changed since): at least kBadAtLeast textures
		// that couldn't be read since it opened, kBadPercent of those tried. One damaged record (a bad sector) says nothing
		// in the menu; a data file cut short or overwritten says it at once
		constexpr uint64_t kBadAtLeast = 8, kBadPercent = 5;
		// The streamer's lines (a texture it couldn't make, each once) logged at most this many times an open: a damaged
		// pack would otherwise write one for every texture an area asks for, session long
		constexpr uint32_t kLogLinesAnOpen = 100;

		enum class mode : uint8_t
		{
			off,
			opening,
			on,
			failed,
			lost,
		};

		struct state
		{
			ID3D12Device *device = nullptr;
			bool started = false;         // (memwatch's thread, from the first update on)
			bool looked = false;          // (the folder looked for: at the first update)
			std::wstring folder;          // (with its slash)
			uint64_t folder_bytes = 0;    // (the files in it, at the last look)
			bool folder_only = false;     // (the folder there but no pack.idx in it, at the last look)
			bool folder_only_logged = false; // (that in the log, once until a look finds otherwise)
			fingerprint client;           // (the game's VTABLE.DAT and FTABLE.DAT, at the last look; zeros: not found)
			bool start_logged = false;    // (what the first look found, in the log once a session)
			bool safe_logged = false;     // (a safe start holding the pack off, in the log once a session)
			bool overlay_listed = false;  // (pivot.ini lists hifi-textures, at the last look)
			bool stream_started = false;  // (once a session: kept till stop)
			mode m = mode::off;
			uint64_t asked = 0;           // (opening: the open's number, stream::open's; done once posts_done reaches it)
			uint32_t epoch = 0;           // (on: the epoch owners ask in)
			std::string why;              // (failed: what the open said)
			uint8_t client_differs = kSameClient; // (on: the game's files against the pack's, index::client_differs)
			std::string client_status;    // (on: index::status)
			// (on: the textures that couldn't be read since the open (a CRC mismatch, a read failed or cut short), the
			// streamer's counts at the open, the lines of them logged since and whether the damage was said)
			uint64_t bad_base = 0, tries_base = 0;
			uint32_t bad_lines = 0;
			bool bad_said = false;
			bool session_on = false;      // (/hifi textures on: a safe start doesn't keep it off this session)
			bool lost_seen = false;
			modes mode;                   // (the consumers' modes as last set)
			// (on: the index's summary)
			uint64_t entries = 0, scenery = 0, pack_bytes = 0;
			uint64_t heights = 0; // (M9: entries with a height record)
			// (the quiet window: the zone it's for, when the character came in, native's slot 0 and how long it's been ready)
			uint32_t q_zone = UINT32_MAX;
			double q_in_since = -1.0;
			const void *q_ready = nullptr;
			uint32_t q_presents = 0;
			bool quiet_set = false;       // (kQuiet as the streamer has it from us)
			double delay = opt::kZoneDelayS;
			uint64_t vram = 0, budget = 0; // (the last update's)
			// (M1's reports)
			uint32_t zone = 0;
			uint64_t vram_peak = 0;        // (this zone's most video memory used, for its log line)
			uint8_t bake_logged = mw::kBakeNotChecked;
			// (M7: a pack being made here, build_line of memwatch's last read; "" none. Logged as it appears)
			std::string build;
			// (the menu's making and deleting: maker.hpp)
			uint32_t made_seen = 0;        // (maker's finished, as last dealt with)
			bool removing = false;         // (a delete asked of maker, the folder not looked for again yet)
		};
		state g;

		// What owners and the menu read, any time (the game's thread; atomics so a mark moved to another thread stays right).
		// g_folder_exists: the pack folder there, whether or not pack.idx is (a copy cut off before pack.idx, which sorts
		// after the data files, still shows the setting and the menu's line saying what's missing)
		std::atomic<bool> g_folder_exists { false }, g_in_use { false }, g_compare { false }, g_quiet { false }, g_fsr { false },
			g_heights_in_use { false };
		std::atomic<float> g_parallax { 0.0f };
		std::atomic<uint32_t> g_epoch { 0 }, g_starts { 0 };
		std::atomic<uint64_t> g_io { 0 };
		std::atomic<int> g_force_quiet { -1 };
		std::atomic<bool> g_overlay_listed { false }, g_ask_delete { false };
		std::atomic<ID3D12Device *> g_device_in_use { nullptr };
		// (constant-initialized: add_consumer may run in another file's static init)
		consumer g_consumers[kMaxConsumers];
		uint32_t g_consumer_count = 0;
		// The strings status() and menu_lines() hand out, made in update (a leaf: held only to copy them)
		std::mutex g_text_mutex;
		std::vector<std::string> g_status, g_menu;
		std::string g_folder_text;

		// (each file, DXGI and streamer call: the tests' check that the menu makes none)
		void io() { g_io.fetch_add(1, std::memory_order_relaxed); }

		unsigned long long megabytes(uint64_t bytes)
		{
			return static_cast<unsigned long long>((bytes + 524288) / 1048576);
		}

		double gigabytes(uint64_t bytes)
		{
			return double(bytes) / 1073741824.0;
		}

		// 23617 as "23,617"
		std::string thousands(uint64_t n)
		{
			std::string s = std::to_string(n);
			for (int at = int(s.size()) - 3; at > 0; at -= 3)
				s.insert(size_t(at), ",");
			return s;
		}

		std::string narrow(const std::wstring &w)
		{
			std::string s;
			for (wchar_t c : w)
				s += c < 128 ? char(c) : '?';
			return s;
		}

		void log(int level, const std::string &line)
		{
			backend::log(level, ("HiFi XI: " + line).c_str());
		}

		// The consumers' calls, each in the order they were added (none set: nothing to call)
		void clear_all()
		{
			for (uint32_t i = 0; i < g_consumer_count; ++i)
				if (g_consumers[i].clear_all != nullptr)
					g_consumers[i].clear_all();
		}

		void set_mode(const modes &m)
		{
			g.mode = m;
			for (uint32_t i = 0; i < g_consumer_count; ++i)
				if (g_consumers[i].set_mode != nullptr)
					g_consumers[i].set_mode(m);
		}

		void set_compare(bool on)
		{
			g_compare.store(on);
			for (uint32_t i = 0; i < g_consumer_count; ++i)
				if (g_consumers[i].set_compare != nullptr)
					g_consumers[i].set_compare(on);
		}

		void publish()
		{
			g_epoch.store(g.m == mode::on ? g.epoch : 0);
			g_in_use.store(g.m == mode::on);
			g_device_in_use.store(g.m == mode::on ? g.device : nullptr);
			if (g.m != mode::on)
			{
				g_fsr.store(false);
				g_heights_in_use.store(false);
				g_parallax.store(0.0f);
			}
		}

		// Textures the streamer couldn't read from the pack: a CRC mismatch, a read failed or cut short (a damaged or
		// partly copied data file), counted for every ticket that asked
		uint64_t bad_reads(const stream::counts &c)
		{
			return c.refused[size_t(stream::miss::crc)] + c.refused[size_t(stream::miss::read)];
		}

		// The tickets those were among, counted the same way (per ticket): the textures made, the requests that joined one
		// ready or on its way, and the bad reads. Counting made textures only would leave out every ticket that shared one,
		// and one bad record asked by many owners would weigh more than it is
		uint64_t tries_of(const stream::counts &c)
		{
			return bad_reads(c) + c.made + c.shared;
		}

		// The folder looked for (pack.idx in it), the bytes of its files, and whether pivot.ini still lists the
		// hifi-textures overlay: at the first update, /hifi textures on and reload; never per frame
		void look()
		{
			io();
			g.folder = folder_in(backend::folder());
			const bool exists = GetFileAttributesW((g.folder + L"pack.idx").c_str()) != INVALID_FILE_ATTRIBUTES;
			g.folder_bytes = 0;
			g.folder_only = !exists && GetFileAttributesW(g.folder.substr(0, g.folder.size() - 1).c_str()) != INVALID_FILE_ATTRIBUTES;
			// (two files' sizes and times: compared on the worker with the ones the pack was made from)
			g.client = exists ? client_fingerprint(bake::ffxi_folder()) : fingerprint {};
			if (exists || g.folder_only)
			{
				WIN32_FIND_DATAW f;
				const HANDLE h = FindFirstFileW((g.folder + L"*").c_str(), &f);
				if (h != INVALID_HANDLE_VALUE)
				{
					do
						if ((f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
							g.folder_bytes += (uint64_t(f.nFileSizeHigh) << 32) | f.nFileSizeLow;
					while (FindNextFileW(h, &f));
					FindClose(h);
				}
			}
			g.overlay_listed = false;
			for (const std::wstring &name : bake::overlays())
				g.overlay_listed |= CompareStringOrdinal(name.c_str(), -1, L"hifi-textures", -1, TRUE) == CSTR_EQUAL;
			g_overlay_listed.store(g.overlay_listed);
			g_folder_exists.store(exists || g.folder_only);
			mw::set_pack_folder(g.folder);
			std::lock_guard<std::mutex> lock(g_text_mutex);
			g_folder_text = narrow(g.folder);
		}

		bool pack_option() { return game::option_on("textures", "pack", opt::kPackByDefault); }
		bool safe_held() { return backend::safe_start() && !g.session_on; }
		// (pack.idx in the folder, at the last look)
		bool pack_there() { return g_folder_exists.load() && !g.folder_only; }

		// The folder there without pack.idx, for the status, the menu and the commands' replies
		std::string no_index_line()
		{
			return narrow(g.folder) + " has no pack.idx (copied only in part?): nothing of it is used. Copy the hifixi-pack folder again, then /hifi textures reload.";
		}

		// Whether the pack should be in use now, and if not why (for the log)
		bool want(const char *&why)
		{
			why = !pack_option() ? "turned off" : !g_folder_exists.load() ? "no pack folder" : g.folder_only ? "no pack.idx in the pack folder" :
				safe_held() ? "the graphics card stopped last session" :
				g.device == nullptr ? "no graphics device" : gpu_crash::lost() ? "the graphics card stopped" : nullptr;
			return why == nullptr;
		}

		// What the first look found, once a session (a pack in use logs its open instead), a folder without pack.idx each
		// time a look finds it so (the first, or a reload's after a copy), and a safe start holding it off
		void log_found()
		{
			if (g.folder_only && !g.folder_only_logged)
				log(1, "texture pack: " + narrow(g.folder) + " has no pack.idx: not a whole texture pack (copied only in part?), nothing of it used");
			g.folder_only_logged = g.folder_only;
			if (!g.start_logged)
			{
				g.start_logged = true;
				if (!g_folder_exists.load())
					log(0, "texture pack: none on this PC (" + narrow(g.folder) + ")");
				else if (!g.folder_only && !pack_option()) // (a folder without pack.idx: said above)
				{
					char line[300];
					std::snprintf(line, sizeof(line), " (%.1f GB); off ([textures] pack=0: the menu's Game tab or /hifi textures on)", gigabytes(g.folder_bytes));
					log(0, "texture pack: found " + narrow(g.folder) + line);
				}
			}
			if (!g.safe_logged && pack_option() && pack_there() && safe_held())
			{
				g.safe_logged = true;
				log(1, "texture pack: paused for this session, the graphics card stopped last session (/hifi textures on uses it anyway)");
			}
		}

		// The consumers' modes from the hidden keys (while in use)
		void follow_mode()
		{
			modes m;
			m.zones = game::option_on("textures", "zone", opt::kZoneByDefault);
			m.actors = game::option_on("textures", "actors", opt::kActorsByDefault);
			m.chars = game::option_on("textures", "chars", opt::kCharsByDefault);
			m.heights = game::option_on("textures", "height", opt::kHeightByDefault);
			if (m.zones != g.mode.zones || m.actors != g.mode.actors || m.chars != g.mode.chars || m.heights != g.mode.heights)
				set_mode(m);
		}

		// off -> opening: the streamer started (once a session), the pack posted to its worker
		void begin_open()
		{
			if (!g.stream_started)
			{
				const uint32_t ring = uint32_t(std::clamp(game::option_number("textures", "ring_mb", opt::kRingMb), float(stream::kRingMinMb), float(stream::kRingMaxMb)));
				io();
				if (!stream::start(g.device, ring))
				{
					// (already running: a start this module didn't make; kept, on this device)
					io();
					stream::set_device(g.device);
				}
				g.stream_started = true;
				g.quiet_set = false; // (a start clears the pause bits)
				g_starts.fetch_add(1);
				log(0, "texture pack: the streamer started (upload ring " + std::to_string(ring) + " MB, kept for the session)");
			}
			// (nothing should hold a ticket here; after a failure or a device change, belt and braces)
			clear_all();
			set_mode(modes {});
			io();
			g.asked = stream::open(g.folder, &g.client);
			g.bad_lines = 0;
			io();
			stream::resume(stream::kOff);
			if (g_quiet.load() && !g.quiet_set)
			{
				io();
				stream::pause(stream::kQuiet);
				g.quiet_set = true;
			}
			g.m = mode::opening;
			publish();
		}

		// on, opening or failed -> off: every owner dropped, the loaders out of pack mode, the pack closed, the streamer
		// paused and kept
		void turn_off(const char *why)
		{
			const mode was = g.m;
			clear_all();
			set_mode(modes {});
			set_compare(false);
			if (g.stream_started)
			{
				io();
				stream::close();
				io();
				stream::pause(stream::kOff);
			}
			g.m = mode::off;
			publish();
			if (was != mode::failed)
				log(0, std::string("texture pack: off (") + why + ")");
		}

		// opening -> on or failed, once the worker has done this open: its own post, not any epoch raised (an open still
		// loading when another was asked, by a reload or off and on, raises the epoch first; on in that epoch, every
		// request after the newer open's read gone)
		void check_open()
		{
			io();
			if (stream::posts_done() < g.asked)
				return;
			io();
			const uint32_t e = stream::epoch();
			io();
			const std::shared_ptr<const index> idx = stream::current();
			if (!idx)
			{
				io();
				g.why = stream::open_status();
				const std::string prefix = "pack can't be used: ";
				if (g.why.rfind(prefix, 0) == 0)
					g.why = g.why.substr(prefix.size());
				if (g.why.empty())
					g.why = "it didn't open";
				g.m = mode::failed;
				io();
				stream::pause(stream::kOff);
				set_mode(modes {});
				publish();
				log(1, "texture pack: " + narrow(g.folder) + " can't be used: " + g.why);
				return;
			}
			g.epoch = e;
			g.client_differs = idx->client_differs;
			g.client_status = idx->status;
			{
				io();
				const stream::counts c = stream::get_counts();
				g.bad_base = bad_reads(c);
				g.tries_base = tries_of(c);
				g.bad_lines = 0;
				g.bad_said = false;
			}
			g.entries = idx->entries.size();
			g.scenery = idx->by_source[kSourceZone];
			// (M9: the entries with a height record, for the status and the menu)
			g.heights = 0;
			for (const entry &en : idx->entries)
				g.heights += en.map(kHeight) != nullptr;
			g.pack_bytes = 0;
			for (uint64_t b : idx->file_bytes)
				g.pack_bytes += b;
			g.m = mode::on;
			follow_mode();
			set_compare(g_compare.load());
			publish();
			char line[400];
			std::snprintf(line, sizeof(line), "texture pack: %s: %s textures (scenery %s, the rest %s), %.1f GB, opened (epoch %u; zones %s, model actors %s, characters %s)",
				narrow(g.folder).c_str(), thousands(g.entries).c_str(), thousands(g.scenery).c_str(), thousands(g.entries - g.scenery).c_str(),
				gigabytes(g.pack_bytes), g.epoch, g.mode.zones ? "on" : "off", g.mode.actors ? "on" : "off", g.mode.chars ? "on" : "off");
			log(0, line);
			if (g.heights != 0)
				log(0, "texture pack: " + thousands(g.heights) + " textures with heights (relief " + (g.mode.heights ? "on" : "off: [textures] height") + ")");
			if (!idx->status.empty())
				log(1, "texture pack: " + idx->status);
		}

		// The states moved as the option, the folder, safe start and the device say
		void step()
		{
			const char *why = nullptr;
			const bool w = want(why);
			switch (g.m)
			{
			case mode::off:
				if (w)
					begin_open();
				break;
			case mode::opening:
				if (!w)
					turn_off(why);
				else
					check_open();
				break;
			case mode::on:
				if (!w)
					turn_off(why);
				else
					follow_mode();
				break;
			case mode::failed:
				if (!w)
					turn_off(why); // (its files closed; turned on again, it's opened again)
				break;
			case mode::lost:
				break;
			}
		}

		// /hifi textures reload: the folder looked for again, every owner dropped, the pack opened anew (the zone in view
		// keeps its game textures, its slots spent, until the next zone)
		void reload()
		{
			look();
			if (!g.stream_started || g.m == mode::lost || g.m == mode::off)
			{
				step();
				return;
			}
			const char *why = nullptr;
			if (!want(why))
			{
				turn_off(why);
				return;
			}
			log(0, "texture pack: reloaded");
			begin_open();
		}

		// The device removed (present): the streamer told, every owner dropped; nothing more this session
		void follow_lost()
		{
			if (g.lost_seen || !gpu_crash::lost())
				return;
			g.lost_seen = true;
			if (g.stream_started)
			{
				io();
				stream::device_lost();
			}
			clear_all();
			set_mode(modes {});
			set_compare(false);
			const bool was_off = g.m == mode::off;
			g.m = mode::lost;
			publish();
			if (!was_off || g.stream_started)
				log(1, "texture pack: stopped, the graphics card stopped (device removed)");
		}

		// The quiet window's inputs this present, kQuiet as it says (only when it changes)
		void follow_quiet(double now)
		{
			const uint32_t zone = game::feed::zone();
			if (zone != g.q_zone)
			{
				g.q_zone = zone;
				g.q_in_since = -1.0;
				g.q_ready = nullptr;
				g.q_presents = 0;
			}
			if (!game::feed::in())
				g.q_in_since = -1.0;
			else if (g.q_in_since < 0.0)
				g.q_in_since = now;
			const void *const ready = zone::native::ready_zone(0);
			if (ready == nullptr || ready != g.q_ready)
			{
				g.q_ready = ready;
				g.q_presents = ready != nullptr ? 1 : 0;
			}
			else if (g.q_presents < 1000000)
				g.q_presents++;
			quiet_inputs q;
			q.now = now;
			q.in_since = g.q_in_since;
			q.delay = g.delay;
			q.ready_presents = g.q_presents;
			q.zone_wanted = zone != 0;
			q.vram_usage = g.vram;
			q.vram_budget = g.budget;
			const int forced = g_force_quiet.load();
			const bool quiet = forced >= 0 ? forced != 0 : quiet_window(q);
			g_quiet.store(quiet);
			if (g.stream_started && quiet != g.quiet_set)
			{
				io();
				if (quiet)
					stream::pause(stream::kQuiet);
				else
					stream::resume(stream::kQuiet);
				g.quiet_set = quiet;
			}
		}

		// The pack as the zone just left had it, once as the next comes (the zone's own scenery line comes from zonepack
		// as its textures settle): the characters' textures, the pack's video memory and what couldn't be read
		void log_zone_left()
		{
			io();
			const stream::counts c = stream::get_counts();
			char line[400];
			std::string chars_part;
			if (g.mode.chars)
			{
				const chars::cache::counts k = chars::cache::get_counts();
				std::snprintf(line, sizeof(line), "characters %u of %u textures from the pack (%u not in it, %u failed, %u back to the game's while the "
					"graphics card was nearly full); ", k.pack_ready, k.textures_ready, k.pack_not_in, k.pack_failed, k.pack_evicted);
				chars_part = line;
			}
			else
				chars_part = "characters off; ";
			std::snprintf(line, sizeof(line), "texture pack in zone %u as it was left: %s%llu MB of the pack on the graphics card (at most %llu textures at once); "
				"%llu textures couldn't be read since it opened", g.zone, chars_part.c_str(), megabytes(c.resident_bytes),
				static_cast<unsigned long long>(c.resident_peak), static_cast<unsigned long long>(bad_reads(c) - std::min(bad_reads(c), g.bad_base)));
			log(0, line);
		}

		void present(double now, bool)
		{
			// A zone change: the last zone's lowest free memory into the log, once, then the marks started again
			if (const uint32_t zone = game::feed::zone(); zone != g.zone)
			{
				const mw::values v = mw::read();
				if (g.zone != 0 && v.status_at != 0)
				{
					char line[300];
					std::snprintf(line, sizeof(line), "HiFi XI: memory in zone %u: at the lowest %llu MB of address space free, largest free block %llu MB; video memory up to %llu MB of %llu MB",
						g.zone, megabytes(v.low_avail_virtual), megabytes(v.low_largest_free), megabytes(g.vram_peak), megabytes(v.vram_budget));
					backend::log(0, line);
				}
				if (g.zone != 0 && g.m == mode::on)
					log_zone_left();
				g.zone = zone;
				g.vram_peak = 0;
				mw::reset_low_water();
			}
			follow_lost();
			if (g.m == mode::lost)
				return;
			follow_quiet(now);
			if (!g.stream_started)
				return;
			// (a new present's bytes for the streamer's pacing, then the owners: requests, ready tickets read, views written)
			io();
			stream::on_present();
			if (g.m == mode::on)
				for (uint32_t i = 0; i < g_consumer_count; ++i)
					if (g_consumers[i].frame != nullptr)
						g_consumers[i].frame(now, g.epoch);
		}

		// The status and the menu's lines, from what the module knows now (the streamer's counts asked once)
		void make_lines(const mw::values &v, uint64_t chars, uint64_t zone0, uint64_t zone1)
		{
			std::vector<std::string> status, menu, area;
			if (g.m == mode::on)
				for (uint32_t i = 0; i < g_consumer_count; ++i)
					if (g_consumers[i].lines != nullptr)
						g_consumers[i].lines(area);
			stream::counts c;
			if (g.stream_started)
			{
				io();
				c = stream::get_counts();
			}
			char line[500];
			// (what it is doing)
			const std::string folder = narrow(g.folder);
			std::string found;
			if (g.m == mode::on)
			{
				std::snprintf(line, sizeof(line), "Found: %s textures (scenery %s, the rest %s), %.1f GB", thousands(g.entries).c_str(),
					thousands(g.scenery).c_str(), thousands(g.entries - g.scenery).c_str(), gigabytes(g.pack_bytes));
				found = line;
			}
			switch (g.m)
			{
			case mode::on:
				if (!c.failure.empty())
				{
					// (the streamer's own GPU parts couldn't be made at its start, once a session: every request misses, so
					// "Found" would be untrue. A restart starts it again)
					status.push_back("textures: " + folder + " can't be used: " + c.failure + ". Restart the game to try again.");
					menu.push_back("Texture pack can't be used: " + c.failure + ". Restart the game to try again.");
					break;
				}
				status.push_back("textures: on, " + folder + ": " + found.substr(7) + " (epoch " + std::to_string(g.epoch) + "; zones " +
					(g.mode.zones ? "on" : "off") + ", model actors " + (g.mode.actors ? "on" : "off") + ", characters " + (g.mode.chars ? "on" : "off") +
					"; relief " + (g.mode.heights ? "on" : "off") + ", " + thousands(g.heights) + " textures with heights)");
				menu.push_back(found);
				// (M9: the relief line once the pack has heights)
				if (g.heights != 0)
					menu.push_back("Relief: " + thousands(g.heights) + " textures have heights" + (g.mode.heights ? "." : " (off)."));
				break;
			case mode::opening:
				status.push_back("textures: opening " + folder + "...");
				menu.push_back("Opening the texture pack...");
				break;
			case mode::failed:
				status.push_back("textures: " + folder + " can't be used: " + g.why + " (/hifi textures reload once it's put right)");
				menu.push_back("Texture pack can't be used: " + g.why);
				break;
			case mode::lost:
				status.push_back("textures: stopped, the graphics card stopped (restart the game)");
				menu.push_back("Stopped: the graphics card stopped. Restart the game to use it again.");
				break;
			case mode::off:
				if (!g_folder_exists.load())
				{
					status.push_back("textures: no texture pack on this PC (" + folder + ")");
					// (a pack being made says so below instead)
					// (with the texture tool in HiFi XI's folder the menu has its own buttons)
					if (g.build.empty() && maker::read().s == maker::state::no_tool)
						menu.push_back("No texture pack yet. You can use a pack you already have (put it in bootloader\\hifixi-pack) or make one on this PC "
							"with hifixi-enhanced-textures: github.com/relliko/hifixi-enhanced-textures");
					break;
				}
				if (g.folder_only && !g.build.empty())
				{
					// (a pack being made has no pack.idx until its first batch is in: not one copied only in part)
					status.push_back("textures: " + folder + " has no pack.idx yet: nothing of it is used until the pack being made there has its first textures (/hifi textures reload)");
					break;
				}
				if (g.folder_only)
				{
					status.push_back("textures: " + no_index_line());
					menu.push_back("The texture pack folder has no pack.idx (copied only in part?): nothing of it is used. Copy the hifixi-pack folder again, "
						"then /hifi textures reload.");
					break;
				}
				if (!pack_option())
				{
					status.push_back("textures: off (" + folder + "; /hifi textures on)");
					menu.push_back("Off: turn it on above.");
				}
				else if (safe_held())
				{
					status.push_back("textures: paused after a graphics-card stop (/hifi textures on to use it this session)");
					menu.push_back("Paused after a graphics-card stop: /hifi textures on uses it this session.");
				}
				else
				{
					status.push_back("textures: on, waiting for the game's graphics device");
					menu.push_back("Waiting for the game's graphics device.");
				}
				break;
			}
			// (M7: a pack being made in the folder, right under what the module is doing)
			if (!g.build.empty())
			{
				status.push_back("textures: " + g.build);
				// (made from this menu: its bar says it)
				if (maker::read().s == maker::state::no_tool)
					menu.push_back(g.build);
			}
			if (g.m == mode::on)
			{
				for (const std::string &l : area)
				{
					status.push_back("textures: " + l);
					menu.push_back(l);
				}
				if (g.client_differs == kClientSizes)
					menu.push_back("Made from another version of the game's files: textures the game changed since are drawn as the game's own.");
				if (!g.client_status.empty())
					status.push_back("textures: " + g.client_status);
				if (c.failure.empty())
				{
					const uint64_t bad = bad_reads(c) - std::min(bad_reads(c), g.bad_base), tries = tries_of(c) - std::min(tries_of(c), g.tries_base);
					if (bad >= kBadAtLeast && bad * 100 >= tries * kBadPercent)
					{
						std::snprintf(line, sizeof(line), "%llu textures couldn't be read from the pack (its files damaged, or copied only in part?): they're drawn as "
							"the game's own. Copy the hifixi-pack folder again, then /hifi textures reload.", static_cast<unsigned long long>(bad));
						menu.push_back(line);
						status.push_back(std::string("textures: ") + line);
						if (!g.bad_said)
						{
							g.bad_said = true;
							log(1, std::string("texture pack: ") + line);
						}
					}
				}
				if (g_compare.load())
				{
					status.push_back("textures: comparing: the game's own textures drawn (/hifi textures compare again)");
					menu.push_back("Comparing: the game's own textures are drawn (/hifi textures compare again).");
				}
				if (c.pause & stream::kVideoMemory)
					menu.push_back("Paused: the graphics card is nearly full.");
				if (c.pause & stream::kAddressSpace)
					menu.push_back("Paused: the game is low on memory.");
				if (g_quiet.load())
					menu.push_back("Waiting for the area to settle.");
				std::snprintf(line, sizeof(line), "On the graphics card: %llu MB for the pack", megabytes(c.resident_bytes));
				std::string card = line;
				if (c.held != 0)
				{
					// (textures gone tickets still hold since a reload: a drop forgotten costs video memory, never a crash)
					std::snprintf(line, sizeof(line), " (and %llu MB kept for areas that haven't let go of them)", megabytes(c.held_bytes));
					card += line;
				}
				if (g.budget != 0)
				{
					std::snprintf(line, sizeof(line), "; %s of %s MB in use", thousands(megabytes(g.vram)).c_str(), thousands(megabytes(g.budget)).c_str());
					card += line;
				}
				menu.push_back(card + ".");
			}
			if (g.stream_started)
			{
				io();
				for (const std::string &l : stream::status())
					status.push_back("textures: " + l);
			}
			// (with no pack folder the menu's section has only how to get one, or the pack being made)
			const bool folder_there = g_folder_exists.load();
			if (v.status_at != 0 && folder_there)
			{
				std::snprintf(line, sizeof(line), "Game memory: %.1f of %.1f GB in use", gigabytes(v.total_virtual - std::min(v.total_virtual, v.avail_virtual)),
					gigabytes(v.total_virtual));
				std::string game_memory = line;
				if (v.walk_at != 0)
				{
					std::snprintf(line, sizeof(line), " (largest free block %llu MB)", megabytes(v.largest_free));
					game_memory += line;
				}
				menu.push_back(game_memory + ".");
			}
			if (g.overlay_listed)
				menu.push_back("The hifi-textures XIPivot overlay is still installed, so the game also loads its bigger files. Remove it to save the "
					"game's memory.");
			if (folder_there)
			{
				std::snprintf(line, sizeof(line), "To remove the texture pack: turn it off, then delete the hifixi-pack folder (%.1f GB).", gigabytes(g.folder_bytes));
				if (maker::read().s == maker::state::no_tool)
					menu.push_back(line);
			}
			// (M1's: the game's memory as the pack needs it)
			if (v.status_at != 0)
			{
				std::snprintf(line, sizeof(line), "textures: address space %llu MB of %llu MB free, largest free block %llu MB (walked in %.1f ms); this zone's lowest %llu MB free, %llu MB block",
					megabytes(v.avail_virtual), megabytes(v.total_virtual), megabytes(v.largest_free), v.walk_ms, megabytes(v.low_avail_virtual), megabytes(v.low_largest_free));
				status.push_back(line);
			}
			std::snprintf(line, sizeof(line), "textures: video memory %llu MB of %llu MB (this zone up to %llu MB); characters %llu MB, this zone %llu MB",
				megabytes(g.vram), megabytes(g.budget), megabytes(g.vram_peak), megabytes(chars), megabytes(zone0));
			status.push_back(line);
			if (zone1 != 0)
				status.back() += " and its second map " + std::to_string(megabytes(zone1)) + " MB";
			status.push_back(std::string("textures: a texture bake running (bakeall.py, realesrgan-ncnn-vulkan): ") +
				(v.bake == mw::kBakeYes ? "yes" : v.bake == mw::kBakeNo ? "no" : v.bake == mw::kBakeUnknown ? "can't tell" : "not checked yet"));
			std::lock_guard<std::mutex> lock(g_text_mutex);
			g_status = std::move(status);
			g_menu = std::move(menu);
		}

		// The pack made or deleted from the menu: once made whole it's turned on and opened, without a restart; before a
		// delete it's turned off, so its files are let go of
		void follow_maker()
		{
			if (g_ask_delete.exchange(false))
			{
				game::set_option_on("textures", "pack", false);
				step();
				maker::remove();
				g.removing = true;
				log(0, "texture pack: turned off, to be deleted");
				return; // (maker's answer is of before: looked at from the next update on)
			}
			const maker::view m = maker::read();
			if (g.removing && m.s != maker::state::deleting && (!m.pack || m.s == maker::state::failed))
			{
				g.removing = false;
				look();
				log(m.pack ? 1 : 0, m.pack ? "texture pack: not all of it could be deleted" : "texture pack: deleted");
			}
			if (m.finished != g.made_seen)
			{
				g.made_seen = m.finished;
				game::set_option_on("textures", "pack", true);
				game::set_option_on("textures", "height", true);
				log(0, "texture pack: made whole: turned on");
				reload();
			}
		}

		void update(double)
		{
			// (the probes on their own thread from the first update on: nothing of them on the game's)
			if (!g.started)
			{
				mw::start();
				g.started = true;
			}
			if (!g.looked)
			{
				look();
				g.looked = true;
				maker::begin(backend::folder());
			}
			follow_maker();
			io();
			gpu_crash::video_memory(g.device, g.vram, g.budget); // (its adapter kept: cheap every half second)
			g.vram_peak = std::max(g.vram_peak, g.vram);
			const uint64_t chars = chars::cache::get_counts().gpu_bytes;
			const zone::gpu_zone *const z0 = zone::native::ready_zone(0), *const z1 = zone::native::ready_zone(1);
			const uint64_t zone0 = z0 != nullptr ? z0->bytes() : 0, zone1 = z1 != nullptr ? z1->bytes() : 0;
			mw::set_gpu(g.vram, g.budget, chars, zone0 + zone1);
			const mw::values v = mw::read();
			// (the bake's state in the log as it changes)
			if (v.bake != g.bake_logged && v.bake != mw::kBakeNotChecked)
			{
				if (v.bake == mw::kBakeYes)
					backend::log(1, "HiFi XI: a texture bake is running (bakeall.py or realesrgan-ncnn-vulkan): crash and hang reports say so");
				else if (v.bake == mw::kBakeNo && g.bake_logged != mw::kBakeNotChecked)
					backend::log(0, "HiFi XI: the texture bake has ended");
				else if (v.bake == mw::kBakeUnknown)
					backend::log(0, "HiFi XI: whether a texture bake is running can't be told (a python.exe's command line couldn't be read)");
				g.bake_logged = v.bake;
			}
			g.delay = std::max(0.0, double(game::option_number("textures", "zone_delay_s", opt::kZoneDelayS)));
			step();
			log_found();
			if (g.stream_started && g.m != mode::lost)
			{
				// (the streamer's limits: one input, made here; the worker never asks DXGI or memwatch itself)
				stream::limits l;
				l.vram_usage = g.vram;
				l.vram_budget = g.budget;
				l.budget_cap = uint64_t(std::max(0.0f, game::option_number("textures", "budget_mb", opt::kBudgetMb))) << 20;
				l.avail_virtual = v.status_at != 0 ? v.avail_virtual : 0;
				l.largest_free = v.walk_at != 0 ? v.largest_free : 0;
				l.per_present = uint64_t(std::max(0.0f, game::option_number("textures", "per_present_mb", opt::kPerPresentMb))) << 20;
				io();
				stream::set_limits(l);
				// (what the worker couldn't make, each once: the streamer logs nothing itself)
				std::vector<std::string> lines;
				io();
				stream::take_log(lines);
				for (const std::string &line : lines)
				{
					if (g.bad_lines > kLogLinesAnOpen)
						break;
					if (++g.bad_lines > kLogLinesAnOpen)
						log(1, "texture pack: more lines like these left out of the log until the pack is opened again (/hifi textures status counts them)");
					else
						log(1, line);
				}
			}
			g_fsr.store(g.m == mode::on && game::option_on("textures", "fsr_bias", opt::kFsrBiasByDefault));
			g_heights_in_use.store(g.m == mode::on && g.mode.heights && g.heights != 0);
			g_parallax.store(g.m == mode::on && g.mode.heights && g.heights != 0 && game::option_on("textures", "parallax", opt::kParallaxByDefault) ?
				std::clamp(game::option_number("textures", "parallax_depth", opt::kParallaxDepth), 0.0f, 4.0f) : 0.0f);
			{
				// (M7: memwatch's last read of progress.txt; a copy, no file read here)
				const mw::build_file b = mw::read_build();
				std::string build = b.there ? build_line(b.text, b.locked) : std::string();
				if (!build.empty() && g.build.empty())
					log(0, "texture pack: " + build);
				g.build = std::move(build);
			}
			make_lines(v, chars, zone0, zone1);
		}

		std::vector<std::string> status()
		{
			std::lock_guard<std::mutex> lock(g_text_mutex);
			return g_status;
		}

		bool stop(std::string &)
		{
			// (every owner dropped before the streamer goes: then stop() joins its worker, under 100 ms, the resident textures
			// to the retire list, which the plugin's retire::release_all deals with last)
			clear_all();
			set_mode(modes {});
			set_compare(false);
			if (g.stream_started)
			{
				io();
				stream::stop();
			}
			mw::stop();
			mw::set_pack_folder(L"");
			maker::stop_thread(); // (a pack being made goes on)
			g_ask_delete.store(false);
			// (the plugin loaded again finds the DLL as it left it: everything from the start, the streamer started again at
			// the next enable, one more ring's address space, once)
			g = state {};
			publish();
			g_quiet.store(false);
			g_folder_exists.store(false);
			g_overlay_listed.store(false);
			{
				std::lock_guard<std::mutex> lock(g_text_mutex);
				g_status.clear();
				g_menu.clear();
				g_folder_text.clear();
			}
			return true;
		}

		bool command(const std::vector<std::string> &args, std::vector<std::string> &out)
		{
			const std::string what = args.size() >= 2 ? args[1] : "status";
			if (what == "on")
			{
				game::set_option_on("textures", "pack", true);
				const bool lifted = safe_held();
				g.session_on = true; // (a safe start doesn't keep it off this session)
				look();
				step();
				if (!g_folder_exists.load())
					out.push_back("textures: no texture pack on this PC (" + narrow(g.folder) + ")");
				else if (g.folder_only)
					out.push_back("textures: on (saved), but " + no_index_line());
				else
				{
					out.push_back(std::string("textures: on (saved)") + (lifted ? "; used this session despite the graphics card's stop last session" : "") +
						": characters switch now; scenery, ships and furniture at the next area you enter");
					if (lifted)
						log(0, "texture pack: on for this session despite last session's GPU stop (/hifi textures on)");
				}
				return true;
			}
			if (what == "off")
			{
				game::set_option_on("textures", "pack", false);
				step();
				out.push_back("textures: off (saved): the game's own textures are drawn again");
				return true;
			}
			if (what == "compare")
			{
				set_compare(!g_compare.load());
				out.push_back(g_compare.load() ? "textures: comparing: the game's own textures are drawn where the pack's are ready (/hifi textures compare again)" :
					"textures: the pack's textures drawn again");
				return true;
			}
			if (what == "reload")
			{
				reload();
				out.push_back(g.m == mode::opening ? "textures: opening the pack again (the area in view keeps the game's own textures until the next)" :
					g.folder_only ? "textures: " + no_index_line() :
					g_folder_exists.load() ? "textures: looked for again (off: nothing opened)" : "textures: no texture pack on this PC (" + narrow(g.folder) + ")");
				return true;
			}
			if (what == "make" || what == "stop" || what == "delete")
			{
				const maker::view m = maker::read();
				if (m.s == maker::state::no_tool)
					out.push_back("textures: the texture tool isn't in HiFi XI's folder (bootloader\\hifixi-texpack): install HiFi XI's whole zip again");
				else if (what == "make")
				{
					const bool beside = game::option_on("textures", "make_beside", opt::kMakeBesideByDefault);
					maker::start(beside);
					out.push_back(beside ? "textures: making them now, while you play" : "textures: they're made once you close the game (leave the PC on)");
				}
				else if (what == "stop")
				{
					maker::stop();
					out.push_back("textures: stopping; what's made is kept");
				}
				else if (args.size() >= 3 && args[2] == "yes")
				{
					ask_delete();
					out.push_back("textures: turned off, and deleted");
				}
				else
					out.push_back("textures: this deletes the texture pack; making it again takes as long as the first time. /hifi textures delete yes does it");
				return true;
			}
			if (what != "status")
			{
				out.push_back("textures: /hifi textures [status|on|off|compare|reload|make|stop|delete]");
				return true;
			}
			out = status();
			if (out.empty())
				out.push_back("textures: not looked at yet");
			return true;
		}

		void device(ID3D12Device *device)
		{
			if (device == g.device)
				return;
			g.device = device;
			// (native and actordata let go of the old device's zones in their frame, before this: their owners dropped by
			// the hook. Then whatever's left dropped, and the streamer moved: its epoch raised at once)
			if (!g.stream_started || g.m == mode::lost)
				return;
			clear_all();
			io();
			stream::set_device(device);
			// (opening: nothing asked again. The open posted is done before or after the change, and check_open reads the
			// epoch once it is, past the one the change raised)
			if (g.m == mode::on)
			{
				io();
				g.epoch = stream::epoch();
				publish();
			}
		}

		const passes::registrar module_entry(passes::module { "textures", &present, &update, &status, &stop, &command, &device });
	}

	bool folder_exists()
	{
		return g_folder_exists.load();
	}

	std::vector<std::string> menu_lines()
	{
		std::lock_guard<std::mutex> lock(g_text_mutex);
		return g_menu;
	}

	void ask_delete() { g_ask_delete.store(true); }

	std::string folder_text()
	{
		std::lock_guard<std::mutex> lock(g_text_mutex);
		return g_folder_text;
	}

	bool in_use() { return g_in_use.load(); }
	uint32_t epoch_in_use() { return g_epoch.load(); }
	bool comparing() { return g_compare.load(); }
	bool quiet() { return g_quiet.load(); }
	bool fsr_bias_on() { return g_fsr.load(); }
	bool heights_in_use() { return g_heights_in_use.load(); }
	float parallax_depth() { return g_parallax.load(); }

	float fsr_bias(float ratio)
	{
		if (!(ratio > 0.0f) || ratio >= 1.0f)
			return 0.0f;
		return std::clamp(std::log2(ratio), -1.0f, 0.0f);
	}

	ID3D12Device *device_in_use() { return g_device_in_use.load(); }
	bool overlay_listed() { return g_overlay_listed.load(); }

	void add_consumer(const consumer &c)
	{
		for (uint32_t i = 0; i < g_consumer_count; ++i)
			if (c.clear_all != nullptr && g_consumers[i].clear_all == c.clear_all)
				return; // (wired twice: once)
		if (g_consumer_count < kMaxConsumers)
			g_consumers[g_consumer_count++] = c;
	}

	bool quiet_window(const quiet_inputs &q)
	{
		if (q.in_since < 0.0 || q.now - q.in_since < q.delay)
			return true;
		if (!q.zone_wanted || q.ready_presents >= kQuietPresents)
			return false;
		return q.vram_budget != 0 && q.vram_usage * 100 >= q.vram_budget * kQuietPercent;
	}

	std::string duration_text(double seconds)
	{
		const uint64_t minutes = seconds > 0.0 && seconds < 1e9 ? uint64_t(seconds / 60.0 + 0.5) : 0;
		if (minutes == 0)
			return "under a minute";
		if (minutes < 60)
			return std::to_string(minutes) + " min";
		const uint64_t rest = minutes % 60;
		return std::to_string(minutes / 60) + " h" + (rest != 0 ? " " + std::to_string(rest) + " min" : "");
	}

	std::string build_line(const std::string &text, bool locked)
	{
		// (make's first line; convert's progress.txt, a developer's, says "texpack convert")
		static const std::string kHead = "texpack make (maker version ";
		if (text.compare(0, kHead.size(), kHead) != 0)
			return "";
		// (a count: digits only, at most 9 of them)
		auto count = [](const std::string &s, uint64_t &out) {
			if (s.empty() || s.size() > 9)
				return false;
			out = 0;
			for (char c : s)
			{
				if (c < '0' || c > '9')
					return false;
				out = out * 10 + uint64_t(c - '0');
			}
			return true;
		};
		std::string state, paused;
		uint64_t done = 0, total = 0;
		bool has_done = false, has_total = false;
		double eta = -1.0;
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
				state = value;
			else if (key == "paused")
				paused = value == "-" ? "" : value;
			else if (key == "dats_done")
			{
				if (!(has_done = count(value, done)))
					return "";
			}
			else if (key == "dats_total")
			{
				if (!(has_total = count(value, total)))
					return "";
			}
			else if (key == "eta_s")
			{
				char *stop = nullptr;
				const double s = std::strtod(value.c_str(), &stop);
				eta = stop != value.c_str() && *stop == 0 && s >= 0.0 && s < 1e9 ? s : -1.0;
			}
		}
		if (state.empty() || !has_done || !has_total || done > total)
			return "";
		const std::string where = thousands(done) + " of " + thousands(total) + " areas and models";
		const bool going = state == "running" || state == "paused";
		if (going && locked)
		{
			std::string line = "Making the texture pack: ";
			if (total == 0)
				line += "looking through the game's files";
			else
			{
				line += where;
				if (eta >= 0.0 && done < total)
					line += ", about " + duration_text(eta) + " left";
			}
			if (state == "paused" || !paused.empty())
				line += " (paused: " + (paused.empty() || paused.rfind("game running", 0) == 0 ? std::string("the game is running") : paused) + ")";
			return line + ".";
		}
		if (state == "failed")
			return "Making the texture pack failed at " + where + ": texpack.log in the pack folder says why.";
		if (going || state.rfind("stopped", 0) == 0)
			return total == 0 ? std::string("Making the texture pack stopped before it began: run hifixi-enhanced-textures again.") :
				"Making the texture pack stopped at " + where + ": run hifixi-enhanced-textures again and it goes on where it stopped.";
		return ""; // (finished, or a state this HiFi XI doesn't know)
	}

	namespace test
	{
		uint64_t io_calls() { return g_io.load(); }
		uint32_t stream_starts() { return g_starts.load(); }
		void force_quiet(int v) { g_force_quiet.store(v); }
		void clear_consumers()
		{
			for (consumer &c : g_consumers)
				c = consumer {};
			g_consumer_count = 0;
		}
		std::vector<consumer> consumers()
		{
			return std::vector<consumer>(g_consumers, g_consumers + g_consumer_count);
		}
	}
}
