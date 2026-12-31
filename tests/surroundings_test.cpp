/*
 * The surroundings that shiny armour mirrors (src/render/surroundings, src/zone/zoneshadow's record_face;
 * docs/character-shine.md), on WARP with the debug layer (HIFIXI_GBV=1: GPU-based validation too; ZONE_GPU=1: the first
 * GPU):
 *   - the scheduler alone: which side when, moved, old, the light changed, a zone change, a side that couldn't be drawn;
 *   - a made-up room of six walls, a colour each, 10 yalms from the middle: each side of the cube shows its wall, and a
 *     lookup by direction finds it, also either side of an edge;
 *   - the light: the ambient alone, the sun on the wall that faces it; a blended piece left out, holes in a tested one;
 *   - the module: a set in six frames, blurrier level by level, the sky where there's no zone, three zone changes and a
 *     release with a list on the way, the debug layer silent.
 *
 *   build\surroundings_test.exe
 */

#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_4.h>
#include <DirectXPackedVector.h>
#include "../src/bake/zonemesh.hpp"
#include "../src/host/retire.hpp"
#include "../src/host/side_by_side.hpp"
#include "../src/render/sun_shadows.hpp"
#include "../src/render/surroundings.hpp"
#include "../src/zone/zone_gpu.hpp"
#include "../src/zone/zoneshadow.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

// (HiFi XI's options and World FX's settings: not looked at)
extern "C" int __cdecl hifixi_option(const char *, const char *, char *, uint32_t) { return 0; }
extern "C" void __cdecl hifixi_set_option(const char *, const char *, const char *) {}
extern "C" int __cdecl worldfx_setting(const char *, char *, uint32_t) { return 0; }
extern "C" const char *__cdecl worldfx_folder() { return ""; }

namespace
{
	namespace zm = hifi::bake::zonemesh;
	namespace sr = hifi::surroundings;

	int failures = 0, passes = 0;
	void check(bool ok, const std::string &what)
	{
		std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
		(ok ? passes : failures)++;
	}

	std::string first_message;
	uint32_t messages(ID3D12InfoQueue *info)
	{
		if (info == nullptr)
			return 0;
		uint32_t n = 0;
		for (UINT64 i = 0; i < info->GetNumStoredMessages(); ++i)
		{
			SIZE_T size = 0;
			info->GetMessage(i, nullptr, &size);
			std::vector<char> b(size);
			auto *m = reinterpret_cast<D3D12_MESSAGE *>(b.data());
			if (FAILED(info->GetMessage(i, m, &size)) || m->Severity > D3D12_MESSAGE_SEVERITY_WARNING || m->ID == D3D12_MESSAGE_ID_CLEARRENDERTARGETVIEW_MISMATCHINGCLEARVALUE)
				continue;
			if (n++ == 0)
				first_message = std::string(m->pDescription).substr(0, 300);
		}
		info->ClearStoredMessages();
		return n;
	}

	sr::place at(float x, uint32_t map = 1)
	{
		sr::place p;
		p.known = true;
		p.at[0] = x;
		p.map = map;
		p.sun_dir[1] = -1.0f;
		for (int k = 0; k < 3; ++k)
			p.sun[k] = 1.2f, p.ambient[k] = 0.7f;
		return p;
	}

	void scheduler_tests()
	{
		sr::scheduler s;
		double t = 100.0;
		// (n frames 0.01 s apart at p: the sides given, as digits, f for a blur)
		auto run = [&](const sr::place &p, int n) {
			std::string out;
			for (int i = 0; i < n; ++i, t += 0.01)
			{
				const sr::scheduler::step k = s.next(p, t);
				if (k.face >= 0)
					out += char('0' + k.face);
				if (k.filter)
					out += 'f';
			}
			return out;
		};
		const std::string five = run(at(0), 5);
		const uint32_t before = s.ready(t);
		const std::string sixth = run(at(0), 1);
		check(five == "01234" && before == 0 && sixth == "5f" && s.ready(t) == 1 && s.fade(t) == 1.0f, "a first set: sides 0 to 5 a frame each, blurred with the last, ready then, not before");
		const std::string still = run(at(0), 490), old = run(at(0), 30);
		check(still.empty() && old == "012345f", "standing still: nothing for 5 s, then a new set (" + still + "|" + old + ")");
		const uint32_t front = s.front();
		{
			// (how it fades: the moment it's done, 0; halfway; done)
			sr::scheduler f;
			double u = 10.0;
			for (int i = 0; i < 6; ++i)
				f.next(at(0), u);
			u += 6.0;
			for (int i = 0; i < 6; ++i)
				f.next(at(0), u);
			const bool ok = f.ready(u) == 2 && f.fade(u) == 0.0f && std::fabs(f.fade(u + 0.125) - 0.5f) < 1e-3f && f.ready(u + 0.2501) == 1 && f.fade(u + 0.26) == 1.0f;
			std::string during;
			for (int i = 0; i < 10; ++i)
				during += f.next(at(50), u + 0.02 * i).face >= 0 ? 'x' : '.';
			check(ok && during == "..........", "  it fades in over the last one in a quarter of a second; none starts meanwhile, however far you go");
		}
		t += 1.0;
		const std::string near_ = run(at(1.9f), 20), far_ = run(at(2.1f), 3);
		const float c = s.centre()[0];
		const std::string rest = run(at(9.0f), 3);
		check(near_.empty() && far_ == "012" && rest == "345f" && c == 2.1f && s.centre()[0] == 2.1f && s.front() != front, "1.9 yalms: nothing; 2.1: a set, all six sides from where it began, into the other cube");
		t += 1.0;
		run(at(2.1f), 3);
		auto lit = [&](float sun, float ambient, float turn) {
			sr::place p = at(2.1f);
			for (int k = 0; k < 3; ++k)
				p.sun[k] *= sun, p.ambient[k] *= ambient;
			p.sun_dir[0] = std::sin(turn * 0.0174533f);
			p.sun_dir[1] = -std::cos(turn * 0.0174533f);
			sr::scheduler copy = s;
			return copy.next(p, t).face == 0;
		};
		check(!lit(1, 1, 0) && !lit(1.04f, 1, 0) && lit(1.07f, 1, 0) && lit(1, 0.93f, 0) && !lit(1, 1, 2) && lit(1, 1, 4), "the light: 4% or 2 degrees nothing, 7% or 4 degrees a set");
		t += 6.0;
		const std::string part = run(at(2.1f), 4);
		const sr::scheduler::step other = s.next(at(-300.0f, 2), t);
		check(part == "0123" && s.ready(t) == 0 && other.face == 0 && s.centre()[0] == -300.0f, "another zone with a set half drawn: nothing ready at once, side 0 from the new place");
		run(at(-300.0f, 2), 5);
		t += 6.0;
		run(at(-300.0f, 2), 3);
		const bool ready_before = s.ready(t) == 1;
		s.failed();
		const bool kept = s.ready(t) == 1;
		check(ready_before && kept && run(at(-300.0f, 2), 6) == "012345f", "a side that couldn't be drawn: from side 0 again, what was ready still is");
		t += 6.0;
		run(at(-300.0f, 2), 5);
		const uint32_t f0 = s.front();
		s.next(at(-300.0f, 2), t);
		s.failed();
		check(s.front() == f0 && s.ready(t) == 1, "  the last side too: the front as it was");
		sr::place gone;
		const bool none = s.next(gone, t).face < 0 && s.ready(t) == 1;
		s.next(gone, t + 1.1);
		check(none && s.ready(t + 1.1) == 0, "the place not known: nothing drawn, the last set read a second more, then none");
		{
			// (a load, character select: no world drawn, so no step asked for; what's told the characters must not wait for one)
			sr::scheduler q;
			for (int i = 0; i < 6; ++i)
				q.next(at(0), 10.0);
			const bool before = q.ready(10.5) == 1, gone_ = q.ready(11.5) == 0;
			q.next(at(0), 12.0);
			check(before && gone_ && q.ready(12.0) == 1, "no world drawn for over a second (zoning, character select): not read, whatever is drawn next; the same zone again: read again");
		}
	}

	// What the characters are told while there's no cube: the plain gradient
	void plain_tests()
	{
		hifi::chars::shine_look l;
		sr::air a;
		l.on = true;
		sr::plain(l, a);
		check(!l.on, "no zone lit yet, or not for a while (character select): no shine at all, not a black one");
		a.lit = true;
		for (int k = 0; k < 3; ++k)
			a.fog[k] = 0.3f, a.ambient[k] = 0.5f;
		l.on = true;
		sr::plain(l, a);
		check(l.on && l.sky[0] == 0.3f && std::fabs(l.side[0] - 0.2f) < 1e-6f, "  a lit zone and no sky known: the fog's colour above, 0.4 of the ambient at the sides");
		a.sky = true;
		for (int i = 0; i < 8; ++i)
			for (int k = 0; k < 3; ++k)
				a.colors[i][k] = 0.1f * float(i);
		sr::plain(l, a);
		check(l.on && std::fabs(l.sky[0] - 0.175f) < 1e-6f, "  its sky known: halfway up it, calmed as the cube's");
		l.on = false;
		sr::plain(l, a);
		check(!l.on, "  turned off: stays off");
	}

	// Work spread over threads (host/side_by_side.hpp): done whole when some can't be started, or a piece throws
	void thread_tests()
	{
		std::vector<int> done(20);
		std::atomic<int> asked { 0 };
		hifi::side_by_side(done.size(), 3, [&](size_t i) { done[i]++; if (i == 5) throw std::bad_alloc(); },
			[&](auto &&work) {
				if (asked++ != 0)
					throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
				return std::thread(work);
			});
		bool once = true;
		for (int d : done)
			once = once && d == 1;
		check(once && asked >= 2, "side by side: every piece done once though two of three threads didn't start and a piece threw");
	}
}

int main()
{
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	scheduler_tests();
	plain_tests();
	thread_tests();

	ID3D12Debug *debug = nullptr;
	if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
	{
		debug->EnableDebugLayer();
		ID3D12Debug1 *debug1 = nullptr;
		if (GetEnvironmentVariableA("HIFIXI_GBV", nullptr, 0) != 0 && SUCCEEDED(debug->QueryInterface(IID_PPV_ARGS(&debug1))))
			debug1->SetEnableGPUBasedValidation(TRUE);
	}
	IDXGIFactory4 *factory = nullptr;
	CreateDXGIFactory1(IID_PPV_ARGS(&factory));
	IDXGIAdapter *warp = nullptr;
	factory->EnumWarpAdapter(IID_PPV_ARGS(&warp));
	ID3D12Device *device = nullptr;
	if (FAILED(D3D12CreateDevice(GetEnvironmentVariableA("ZONE_GPU", nullptr, 0) != 0 ? nullptr : warp, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))))
	{
		check(false, "a device");
		return 1;
	}
	ID3D12InfoQueue *info = nullptr;
	device->QueryInterface(IID_PPV_ARGS(&info));
	ID3D12CommandQueue *direct = nullptr, *copy = nullptr;
	D3D12_COMMAND_QUEUE_DESC qd = { D3D12_COMMAND_LIST_TYPE_DIRECT };
	device->CreateCommandQueue(&qd, IID_PPV_ARGS(&direct));
	qd.Type = D3D12_COMMAND_LIST_TYPE_COPY;
	device->CreateCommandQueue(&qd, IID_PPV_ARGS(&copy));
	ID3D12CommandAllocator *alloc[2] = {};
	ID3D12GraphicsCommandList *list = nullptr;
	for (auto &a : alloc)
		device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a));
	device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc[0], nullptr, IID_PPV_ARGS(&list));
	ID3D12Fence *fence = nullptr;
	device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
	HANDLE e = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	UINT64 fv = 0;
	auto submit = [&](bool wait) {
		list->Close();
		ID3D12CommandList *one[] = { list };
		direct->ExecuteCommandLists(1, one);
		direct->Signal(fence, ++fv);
		if (wait)
		{
			fence->SetEventOnCompletion(fv, e);
			WaitForSingleObject(e, 60000);
		}
	};
	auto finish = [&] {
		submit(true);
		alloc[0]->Reset();
		list->Reset(alloc[0], nullptr);
	};

	// The room: a wall a model, 20 yalms square, its normal inward, red +x green -x blue +y yellow -y cyan +z magenta -z;
	// `extra`: a blended sheet and one placed with alpha testing (its vertex alpha 0: all holes), 5 yalms toward +x
	auto room = [&](bool extra) {
		zm::zone z;
		z.map = 9100;
		const uint32_t colour[6] = { 0x80800000u, 0x80008000u, 0x80000080u, 0x80808000u, 0x80008080u, 0x80800080u };
		auto wall = [&](int axis, float d, float inward, uint32_t c, uint32_t bits, uint32_t flags) {
			zm::model m;
			std::snprintf(m.name, sizeof(m.name), "wall%zu", z.models.size());
			m.first_piece = uint32_t(z.pieces.size());
			m.pieces = 1;
			m.first_vertex = uint32_t(z.vertices.size());
			m.vertices = 4;
			for (int i = 0; i < 4; ++i)
			{
				zm::vertex v = {};
				v.pos[axis] = d;
				v.pos[(axis + 1) % 3] = i & 1 ? 10.0f : -10.0f;
				v.pos[(axis + 2) % 3] = i & 2 ? 10.0f : -10.0f;
				v.normal[axis] = inward;
				v.colour = c;
				z.vertices.push_back(v);
			}
			zm::piece p;
			p.first_index = uint32_t(z.indices.size());
			p.triangles = 2;
			p.bits = bits;
			for (uint32_t i : { 0u, 1u, 2u, 2u, 1u, 3u })
				z.indices.push_back(m.first_vertex + i);
			z.pieces.push_back(p);
			for (int k = 0; k < 3; ++k)
				m.lo[k] = k == axis ? d - 0.01f : -10.0f, m.hi[k] = k == axis ? d + 0.01f : 10.0f;
			z.models.push_back(m);
			zm::placement q;
			q.model = uint32_t(z.models.size() - 1);
			q.flags = flags;
			q.m[0] = q.m[4] = q.m[8] = 1.0f;
			z.placements.push_back(q);
		};
		for (int k = 0; k < 6; ++k)
			wall(k / 2, k & 1 ? -10.0f : 10.0f, k & 1 ? 1.0f : -1.0f, colour[k], 0, 0);
		if (extra)
		{
			wall(0, 5.0f, -1.0f, 0x80808080u, zm::kBlended, 0);
			wall(0, 4.0f, -1.0f, 0x00808080u, 0, zm::kAlphaTested);
		}
		return z;
	};
	std::string why;
	hifi::zone::gpu_zone plain, more;
	hifi::zone::zone_shadow shadow, shadow_more;
	const bool up = plain.upload(device, copy, room(false), why) && more.upload(device, copy, room(true), why) && plain.wait(10000) && more.wait(10000);
	check(up, "the made-up rooms on the GPU" + why);
	const bool made = shadow.init(device, why) && shadow_more.init(device, why);
	check(made, "the zone's passes made" + why);

	// One cube of our own, 32 texels a side, drawn by record_face and read back
	constexpr UINT N = 32;
	D3D12_HEAP_PROPERTIES def = { D3D12_HEAP_TYPE_DEFAULT }, rb = { D3D12_HEAP_TYPE_READBACK };
	D3D12_RESOURCE_DESC td = {};
	td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	td.Width = td.Height = N;
	td.DepthOrArraySize = 6;
	td.MipLevels = 1;
	td.SampleDesc.Count = 1;
	td.Format = hifi::zone::zone_shadow::kGroundFormat;
	td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
	ID3D12Resource *cube = nullptr, *depth = nullptr;
	device->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&cube));
	td.DepthOrArraySize = 1;
	td.Format = DXGI_FORMAT_D32_FLOAT;
	td.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
	D3D12_CLEAR_VALUE one_deep = {};
	one_deep.Format = DXGI_FORMAT_D32_FLOAT;
	one_deep.DepthStencil.Depth = 1.0f;
	device->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_DEPTH_WRITE, &one_deep, IID_PPV_ARGS(&depth));
	ID3D12DescriptorHeap *rtvs = nullptr, *dsvs = nullptr;
	D3D12_DESCRIPTOR_HEAP_DESC hd = { D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 6 };
	device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvs));
	hd = { D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1 };
	device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&dsvs));
	const D3D12_CPU_DESCRIPTOR_HANDLE dsv = dsvs->GetCPUDescriptorHandleForHeapStart();
	device->CreateDepthStencilView(depth, nullptr, dsv);
	auto rtv = [&](UINT f) {
		D3D12_CPU_DESCRIPTOR_HANDLE h = rtvs->GetCPUDescriptorHandleForHeapStart();
		h.ptr += SIZE_T(f) * device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
		return h;
	};
	for (UINT f = 0; f < 6; ++f)
	{
		D3D12_RENDER_TARGET_VIEW_DESC v = {};
		v.Format = hifi::zone::zone_shadow::kGroundFormat;
		v.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
		v.Texture2DArray.FirstArraySlice = f;
		v.Texture2DArray.ArraySize = 1;
		device->CreateRenderTargetView(cube, &v, rtv(f));
	}
	struct sides
	{
		UINT n = 0;
		std::vector<float> px[6]; // rgba
		// (the texel a direction finds, as the hardware picks the side)
		const float *look(float x, float y, float z) const
		{
			const float ax = std::fabs(x), ay = std::fabs(y), az = std::fabs(z);
			int f;
			float u, v, m;
			if (ax >= ay && ax >= az)
				f = x > 0 ? 0 : 1, m = ax, u = x > 0 ? -z : z, v = -y;
			else if (ay >= az)
				f = y > 0 ? 2 : 3, m = ay, u = x, v = y > 0 ? z : -z;
			else
				f = z > 0 ? 4 : 5, m = az, u = z > 0 ? x : -x, v = -y;
			const UINT tx = std::min(UINT((u / m * 0.5f + 0.5f) * n), n - 1), ty = std::min(UINT((v / m * 0.5f + 0.5f) * n), n - 1);
			return &px[f][(size_t(ty) * n + tx) * 4];
		}
	};
	auto read = [&](ID3D12Resource *r, UINT level, UINT levels, D3D12_RESOURCE_STATES state) {
		sides s;
		s.n = UINT(r->GetDesc().Width) >> level;
		const UINT pitch = (s.n * 8 + 255) & ~255u;
		D3D12_RESOURCE_DESC bd = {};
		bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		bd.Width = UINT64(pitch) * s.n * 6;
		bd.Height = bd.DepthOrArraySize = bd.MipLevels = 1;
		bd.SampleDesc.Count = 1;
		bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		ID3D12Resource *back = nullptr;
		device->CreateCommittedResource(&rb, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&back));
		D3D12_RESOURCE_BARRIER b = {};
		b.Transition = { r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, state, D3D12_RESOURCE_STATE_COPY_SOURCE };
		list->ResourceBarrier(1, &b);
		for (UINT f = 0; f < 6; ++f)
		{
			D3D12_TEXTURE_COPY_LOCATION to = {}, from = {};
			to.pResource = back;
			to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
			to.PlacedFootprint = { UINT64(pitch) * s.n * f, { DXGI_FORMAT_R16G16B16A16_FLOAT, s.n, s.n, 1, pitch } };
			if ((to.PlacedFootprint.Offset & 511) != 0) // (the smallest levels: a side at a time would do; not read here)
				continue;
			from.pResource = r;
			from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
			from.SubresourceIndex = level + f * levels;
			list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
		}
		std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
		list->ResourceBarrier(1, &b);
		finish();
		uint8_t *p = nullptr;
		back->Map(0, nullptr, reinterpret_cast<void **>(&p));
		for (UINT f = 0; f < 6; ++f)
		{
			s.px[f].resize(size_t(s.n) * s.n * 4);
			for (UINT y = 0; y < s.n; ++y)
				for (UINT x = 0; x < s.n * 4; ++x)
					s.px[f][size_t(y) * s.n * 4 + x] = DirectX::PackedVector::XMConvertHalfToFloat(reinterpret_cast<const uint16_t *>(p + UINT64(pitch) * (UINT64(s.n) * f + y))[x]);
		}
		back->Unmap(0, nullptr);
		back->Release();
		return s;
	};
	auto draw = [&](hifi::zone::zone_shadow &by, hifi::zone::gpu_zone &z, const hifi::zone::face_light &l) {
		uint32_t triangles = 0;
		for (UINT f = 0; f < 6; ++f)
		{
			const float none[4] = {};
			list->ClearRenderTargetView(rtv(f), none, 0, nullptr);
			list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
			float m[16];
			hifi::zone::cube_face(f, l.centre, 0.3f, 400.0f, m);
			triangles += by.record_face(list, z, m, rtv(f), dsv, N, l);
		}
		std::printf("      (%u triangles)\n", triangles);
		return read(cube, 0, 1, D3D12_RESOURCE_STATE_RENDER_TARGET);
	};
	hifi::sun::publish_none();
	hifi::zone::face_light l = {};
	for (int k = 0; k < 3; ++k)
		l.ambient[k] = 0.6f;
	l.fog_start = 500.0f;
	l.fog_end = 1000.0f;
	// (which wall a colour is: 0 +x red, 1 -x green, 2 +y blue, 3 -y yellow, 4 +z cyan, 5 -z magenta; -1 none)
	auto wall_of = [](const float *c) {
		const float m = std::max({ c[0], c[1], c[2] });
		if (m < 0.02f)
			return -1;
		const int bits = (c[0] > 0.6f * m ? 1 : 0) | (c[1] > 0.6f * m ? 2 : 0) | (c[2] > 0.6f * m ? 4 : 0);
		return bits == 1 ? 0 : bits == 2 ? 1 : bits == 4 ? 2 : bits == 3 ? 3 : bits == 6 ? 4 : bits == 5 ? 5 : -1;
	};
	const sides s = draw(shadow, plain, l);
	{
		std::string got;
		for (int f = 0; f < 6; ++f)
			got += std::to_string(wall_of(&s.px[f][(N / 2 * N + N / 2) * 4])) + " ";
		check(got == "0 1 2 3 4 5 ", "each side's middle shows its own wall: " + got);
		uint32_t wrong = 0, black = 0, edges = 0;
		for (int i = 0; i < 6; ++i)
			for (int j = 0; j < 6; ++j)
				if (i / 2 != j / 2)
				{
					float d[3] = {};
					d[i / 2] = i & 1 ? -1.03f : 1.03f; // (about a degree and more to wall i's side of the edge with j)
					d[j / 2] = j & 1 ? -1.0f : 1.0f;
					wrong += wall_of(s.look(d[0], d[1], d[2])) != i;
					edges++;
				}
		for (const auto &p : s.px)
			for (size_t i = 0; i < p.size(); i += 4)
				black += std::max({ p[i], p[i + 1], p[i + 2] }) < 0.05f;
		check(wrong == 0 && black == 0, "either side of each edge the right wall (" + std::to_string(edges - wrong) + " of " + std::to_string(edges) + "), nothing black by the ambient alone (" + std::to_string(black) + ")");
	}
	{
		hifi::zone::face_light lit = l;
		lit.sun_dir[0] = -1.0f; // (toward the sun: -x, so the +x wall faces it)
		for (int k = 0; k < 3; ++k)
			lit.sun[k] = 0.4f;
		const sides q = draw(shadow, plain, lit);
		int brightest = -1;
		float most = 0.0f, others = 0.0f;
		for (int f = 0; f < 6; ++f)
		{
			const float *a = &q.px[f][(N / 2 * N + N / 2) * 4], *b = &s.px[f][(N / 2 * N + N / 2) * 4];
			const float gain = std::max({ a[0], a[1], a[2] }) - std::max({ b[0], b[1], b[2] });
			if (gain > most)
				most = gain, brightest = f;
			if (f != 0)
				others = std::max(others, std::fabs(gain));
		}
		check(brightest == 0 && most > 0.2f && others < 0.1f, "the sun lights the wall that faces it (by " + std::to_string(most) + ", the others by " + std::to_string(others) + " at most)");
		const sides m = draw(shadow_more, more, l);
		check(wall_of(&m.px[0][(N / 2 * N + N / 2) * 4]) == 0, "a blended sheet and one all holes in front of a wall: the wall");
		hifi::zone::face_light foggy = l;
		foggy.fog_start = 0.0f;
		foggy.fog_end = 5.0f;
		foggy.fog[1] = 0.5f;
		const sides g = draw(shadow, plain, foggy);
		check(std::fabs(g.px[0][1] - 0.5f) < 0.01f && g.px[0][0] < 0.01f, "past the fog's end, the fog");
		// (30 of the game's weather records, all zone 32's, have a fog that ends before it starts: none, to the zone pass)
		foggy.fog_start = 207.8f;
		foggy.fog_end = 0.0f;
		const sides h = draw(shadow, plain, foggy);
		check(wall_of(&h.px[0][(N / 2 * N + N / 2) * 4]) == 0, "a fog that ends before it starts is none: the wall");
	}
	uint32_t n = messages(info);
	check(n == 0, "the debug layer: nothing (" + std::to_string(n) + (n != 0 ? ": " + first_message : std::string()) + ")");

	// The module, its sides from the room (or, with none, nothing)
	struct context
	{
		hifi::zone::zone_shadow *by;
		hifi::zone::gpu_zone *z;
		hifi::zone::face_light light;
	} c = { &shadow, &plain, l };
	sr::set_face_source(
		[](void *p, ID3D12GraphicsCommandList *to, const float m[16], D3D12_CPU_DESCRIPTOR_HANDLE rt, D3D12_CPU_DESCRIPTOR_HANDLE ds, UINT size, const float centre[3]) {
			context &x = *static_cast<context *>(p);
			std::memcpy(x.light.centre, centre, 12);
			return x.z == nullptr ? 0 : int32_t(x.by->record_face(to, *x.z, m, rt, ds, size, x.light));
		},
		&c);
	float grad[8][3], heights[8];
	for (int i = 0; i < 8; ++i)
	{
		heights[i] = i / 7.0f;
		grad[i][0] = 0.1f;
		grad[i][1] = 0.2f;
		grad[i][2] = 0.3f + 0.1f * i;
	}
	const float below[3] = { 0.9f, 0.1f, 0.1f };
	sr::set_sky(below, grad, heights);
	double clock = 1.0;
	auto frames = [&](const sr::place &p, int count) {
		for (int i = 0; i < count; ++i)
		{
			sr::set_clock(clock += 0.01);
			sr::set_place(p);
			sr::on_world_end(device, list);
			finish();
			hifi::retire::on_present(direct);
			sr::on_present(direct);
		}
	};
	frames(at(0), 5);
	hifi::chars::shine_look look;
	sr::look(look);
	const uint32_t early = look.ready;
	frames(at(0), 2);
	sr::look(look);
	ID3D12Resource *done[2] = {};
	const bool have = sr::cubes(done);
	check(early == 0 && have && look.ready == 1, "the module: nothing ready after five frames, a set after six: " + sr::status());
	if (!have)
		return 1;
	{
		const sides sharp = read(done[look.front], 0, sr::kLevels, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE), soft = read(done[look.front], 3, sr::kLevels, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		std::string got;
		for (int f = 0; f < 6; ++f)
			got += std::to_string(wall_of(&sharp.px[f][(size_t(sharp.n) / 2 * sharp.n + sharp.n / 2) * 4])) + " ";
		// (across the edge between +x and +z: how much of the change from wall to wall falls within some 10 degrees)
		auto step = [](const sides &q) {
			const float *a = q.look(1.0f, 0.0f, 0.83f), *b = q.look(0.83f, 0.0f, 1.0f), *p = q.look(1, 0, 0), *r = q.look(0, 0, 1);
			return std::fabs(a[0] - b[0]) / std::max(std::fabs(p[0] - r[0]), 1e-3f);
		};
		check(got == "0 1 2 3 4 5 " && step(sharp) > 0.95f && step(soft) < 0.8f, "  its sides the walls (" + got + "), sharp at level 0 (" + std::to_string(step(sharp)) + "), soft at 3 (" + std::to_string(step(soft)) + ")");
	}
	c.z = nullptr;
	frames(at(0, 2), 7);
	sr::look(look);
	{
		const sides q = read(done[look.front], 0, sr::kLevels, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		const float *top = q.look(0, -1, 0), *low = q.look(1, -0.12f, 0), *down = q.look(0.2f, 1, 0);
		check(look.ready == 1 && std::fabs(top[2] - 0.65f) < 0.02f && low[2] < 0.36f && low[2] > 0.3f && std::fabs(down[0] - 0.9f) < 0.02f,
			"  no zone in it: the sky, calmed halfway to its horizon's blue (0.3 to 1), " + std::to_string(top[2]) + " blue overhead, " + std::to_string(low[2]) + " low down, the colour below the horizon under it");
	}
	c.z = &plain;
	for (uint32_t z = 3; z < 6; ++z)
		frames(at(0, z), 9);
	float face_ms = 0, blur_ms = 0;
	frames(at(0, 6), 14);
	sr::cost(face_ms, blur_ms);
	check(face_ms > 0.0f && blur_ms > 0.0f, "  its times read back: a side " + std::to_string(face_ms) + " ms, the last with the blur " + std::to_string(blur_ms));
	// (released with a list on the way)
	sr::set_place(at(500, 7));
	sr::set_clock(clock += 0.01);
	sr::on_world_end(device, list);
	list->Close();
	ID3D12CommandList *one[] = { list };
	direct->ExecuteCommandLists(1, one);
	sr::release();
	hifi::retire::on_present(direct);
	direct->Signal(fence, ++fv);
	fence->SetEventOnCompletion(fv, e);
	WaitForSingleObject(e, 60000);
	n = messages(info);
	check(n == 0 && device->GetDeviceRemovedReason() == S_OK, "three zone changes, a release with a list on the way: the debug layer nothing (" + std::to_string(n) + (n != 0 ? ": " + first_message : std::string()) + ")");
	hifi::sun::release();
	hifi::retire::release_all();
	std::printf(failures == 0 ? "\nall passed (%d)\n" : "\n%d passed", passes);
	if (failures != 0)
		std::printf(", %d failed\n", failures);
	return failures;
}
