/*
 * The native renderers' shaders compiled ahead (src/host/shaderwarm.hpp) and the bar's count (src/host/shadermeter.hpp):
 *   - the count on a clock of its own: hidden at first, never going back, full only when all are done, then gone, and a
 *     second lot started from nothing;
 *   - every native renderer's shaders compiled ahead into an empty folder, the count followed meanwhile from here;
 *   - then the renderers made on WARP: every shader read back, not one compiled (a list that misses one, or says it
 *     otherwise than its init asks for it, would freeze the game for it);
 *   - and a second start: nothing to do, ready, no bar;
 *   - the light split asked for still after a frame of a second and more (2026-12-30: it wasn't, and the zone's, the
 *     blades' and the characters' other pipelines were made in that frame, 4 s of the driver's), and let go once World FX
 *     stops taking it.
 * build\shaderwarm_test.exe (its folder: %TEMP%\hifixi_shaderwarm_test, emptied first)
 */

#include "../src/host/native_shaders.hpp"
#include "../src/chars/chardraw.hpp"
#include "../src/zone/draw.hpp"
#include "../src/zone/light_split.hpp"
#include "../src/zone/zoneshadow.hpp"
#include <d3d12.h>
#include <dxgi1_4.h>
#include <cstdio>
#include <filesystem>

// (HiFi XI's options and World FX's settings: not looked at)
extern "C" int __cdecl hifixi_option(const char *, const char *, char *, uint32_t) { return 0; }
extern "C" void __cdecl hifixi_set_option(const char *, const char *, const char *) {}
extern "C" int __cdecl worldfx_setting(const char *, char *, uint32_t) { return 0; }
extern "C" const char *__cdecl worldfx_folder() { return ""; }

static int failed = 0;
static void check(bool ok, const char *what)
{
	std::printf("%s %s\n", ok ? "ok   " : "FAIL ", what);
	failed += !ok;
}

int main()
{
	namespace meter = hifi::shadermeter;
	namespace warm = hifi::shaderwarm;
	namespace cache = hifi::shadercache;
	{
		const float seconds[3] = { 10.0f, 1.0f, 1.0f };
		const size_t first = meter::add(3, seconds, 100.0);
		check(!meter::read(100.5).shown && meter::read(100.8).shown, "the bar: only once it's taken 0.7 s");
		meter::start(first, 100.0);
		meter::start(first + 1, 100.0);
		meter::finish(first + 1, 101.0);
		bool grows = true, short_of_full = true;
		float last = 0.0f;
		for (double t = 101.0; t < 130.0; t += 0.5)
		{
			const meter::look l = meter::read(t);
			grows = grows && l.fraction >= last && (t > 112.0 || l.fraction > last);
			short_of_full = short_of_full && l.fraction < 0.95f && l.done == 1 && l.total == 3;
			last = l.fraction;
		}
		check(grows, "it keeps moving while one long shader compiles, and never goes back");
		check(short_of_full, "and isn't full before they're done, however long the last takes");
		meter::add(2, nullptr, 130.0);
		check(meter::read(130.0).fraction >= last, "more added meanwhile: it doesn't go back");
		for (size_t i = 0; i < 5; ++i)
			meter::finish(first + i, 131.0);
		const meter::look full = meter::read(131.5);
		check(full.shown && full.fraction == 1.0f && full.done == 5 && !meter::read(132.1).shown, "all done: full for a second, then gone");
		const size_t again = meter::add(1, nullptr, 200.0);
		check(again == 0 && meter::read(200.8).total == 1 && meter::read(200.8).fraction == 0.0f, "the next lot starts from nothing");
		meter::finish(again, 200.9);
	}

	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "hifixi_shaderwarm_test";
	std::filesystem::remove_all(folder);
	cache::set_folder(folder.wstring() + L"\\");
	const std::vector<warm::job> jobs = hifi::native_shader_jobs();
	std::atomic<size_t> compiled { 0 };
	std::atomic<float> seconds { 0.0f };
	const auto done = [&](size_t n, double s) { compiled = n; seconds = float(s); };
	warm::start(jobs, done);
	check(!warm::ready(), "started: the renderers wait");
	float last = 0.0f, biggest_step = 0.0f, shown_at = 0.0f;
	bool back = false, shown = false;
	const double began = meter::clock();
	double last_moved = began, longest_still = 0.0;
	while (!warm::ready() && meter::clock() - began < 300.0)
	{
		const meter::look l = meter::read();
		if (l.total == jobs.size()) // (not the checks' lot above)
		{
			back = back || l.fraction < last;
			biggest_step = (std::max)(biggest_step, l.fraction - last);
			if (int(l.fraction * 100.0f) != int(last * 100.0f))
				last_moved = meter::clock();
			longest_still = (std::max)(longest_still, meter::clock() - last_moved);
			last = l.fraction;
			if (l.shown && !shown)
				shown_at = float(meter::clock() - began);
			shown = shown || l.shown;
		}
		Sleep(16);
	}
	std::printf("  %zu shaders of %zu in %.1f s on %u threads; the bar from %.1f s, its longest stand at one percent %.1f s, its biggest step %.0f%%\n",
		compiled.load(), jobs.size(), seconds.load(), warm::kThreads, shown_at, longest_still, biggest_step * 100.0f);
	{
		// (how long each took, in the order they were compiled: the lists' expected seconds should be about these)
		std::lock_guard<std::mutex> lock(meter::get().mutex);
		std::vector<warm::job> order = jobs;
		std::stable_sort(order.begin(), order.end(), [](const warm::job &a, const warm::job &b) { return a.seconds > b.seconds; });
		for (size_t i = 0; i < order.size() && i < meter::get().items.size(); ++i)
			std::printf("    %s %s: %.2f s (expected %.1f)\n", order[i].name, order[i].entry, meter::get().items[i].ended - meter::get().items[i].started, order[i].seconds);
		std::printf("  cache: %s\n", cache::status().c_str());
	}
	check(warm::ready() && compiled == jobs.size() && cache::stats().failed == 0, "every shader listed compiled");
	check(shown && !back, "the bar shown meanwhile, never going back");

	IDXGIFactory4 *factory = nullptr;
	IDXGIAdapter *adapter = nullptr;
	ID3D12Device *device = nullptr;
	CreateDXGIFactory1(IID_PPV_ARGS(&factory));
	factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter));
	D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
	const uint32_t before = cache::stats().compiled, read_before = cache::stats().read;
	std::string why;
	hifi::zone::zone_renderer zone;
	hifi::zone::zone_shadow shadow;
	hifi::chars::char_renderer chars;
	hifi::chars::aura_ring aura;
	const double t = meter::clock();
	const bool made = zone.init(device, why) && shadow.init(device, why) && chars.init(device, why) && aura.init(device, why);
	std::printf("  the renderers made in %.0f ms: %u shaders read back, %u compiled%s%s\n", (meter::clock() - t) * 1000.0, cache::stats().read - read_before,
		cache::stats().compiled - before, why.empty() ? "" : "; ", why.c_str());
	check(made, "the renderers made");
	// (surroundings makes its pipelines at its first frame: surroundings_test; its three come from the same list)
	check(cache::stats().compiled == before && cache::stats().read - read_before + 3 == jobs.size(), "from the folder alone: nothing compiled on this thread");

	warm::start(jobs, done);
	while (!warm::ready())
		Sleep(1);
	check(compiled == 0 && !meter::read(meter::clock() + 5.0).shown, "the next start: nothing to compile, no bar");

	{
		namespace light = hifi::light;
		ID3D12CommandAllocator *allocator = nullptr;
		ID3D12GraphicsCommandList *list = nullptr;
		device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
		device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, nullptr, IID_PPV_ARGS(&list));
		D3D12_RESOURCE_DESC d = {};
		d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		d.Width = d.Height = 64;
		d.DepthOrArraySize = d.MipLevels = 1;
		d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
		d.SampleDesc.Count = 1;
		d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
		const D3D12_HEAP_PROPERTIES hp = { D3D12_HEAP_TYPE_DEFAULT };
		ID3D12Resource *world = nullptr;
		device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&world));
		D3D12_CPU_DESCRIPTOR_HANDLE rtv = {};
		const auto pass = [&] {
			const bool lit = light::begin(list, device, world, rtv);
			if (lit)
				light::end(list);
			return lit;
		};
		const auto later = [] { light::detail::g.asked_at -= 2 * light::kWantedMs; }; // (two seconds go by)
		check(!pass(), "the light split: not drawn before World FX asks for it");
		light::take();
		check(pass() && pass() && light::take() != nullptr, "drawn by the zone's and the characters' passes, and taken");
		later();
		const bool zone_lit = pass(), chars_lit = pass();
		check(zone_lit && chars_lit && light::take() != nullptr, "after a frame of two seconds: both passes draw it all the same");
		pass();
		later();
		check(!pass(), "World FX stopped taking it: no longer drawn");
		light::take();
		check(pass(), "and drawn again once it asks");
		light::release();
		list->Close();
		list->Release();
		allocator->Release();
		world->Release();
	}

	zone.release();
	shadow.release();
	chars.release();
	aura.release();
	std::printf(failed == 0 ? "\nall passed\n" : "\n%d failed\n", failed);
	return failed;
}
