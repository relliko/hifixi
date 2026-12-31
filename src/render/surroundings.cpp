/*
 * The surroundings (surroundings.hpp). One root signature: 0 40 constants b0 (the sky's 8 colours and heights, the
 * colour below it, the side, its size), 1 table t0 (the unblurred cube); s0 linear, clamped. Two pipelines, a triangle
 * over the target each: the sky's gradient, the blur.
 */

#include <windows.h>
#include <d3dcompiler.h>
#include "surroundings.hpp"
#include "gpu_crash.hpp"
#include "../host/retire.hpp"
#include "../host/native_shaders.hpp"
#include "../zone/zoneshadow.hpp" // (cube_face)
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace hifi::surroundings
{
	namespace
	{
		float luma(const float c[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }

		bool changed(const float a[3], const float b[3])
		{
			const float x = luma(a), y = luma(b);
			return std::fabs(x - y) > kLight * std::max(std::max(x, y), 0.02f);
		}

		bool turned(const float a[3], const float b[3])
		{
			const float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
			const float l = std::sqrt((a[0] * a[0] + a[1] * a[1] + a[2] * a[2]) * (b[0] * b[0] + b[1] * b[1] + b[2] * b[2]));
			return l > 1e-6f && d < std::cos(kTurn * 0.0174533f) * l;
		}
	}

	scheduler::step scheduler::next(const place &p, double now)
	{
		_before = _s;
		step r;
		if (!p.known)
		{
			_s.drawing = -1;
			if (now - _s.known_at > kLost)
				_s.have = false;
			return r;
		}
		_s.known_at = now;
		if (p.map != _s.map)
		{
			_s.map = p.map;
			_s.have = false;
			_s.drawing = -1;
		}
		if (_s.drawing < 0)
		{
			if (_s.have)
			{
				if (now - _s.fade_from < kFade)
					return r;
				const float d[3] = { p.at[0] - _s.light.at[0], p.at[1] - _s.light.at[1], p.at[2] - _s.light.at[2] };
				const bool moved = d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > kMoved * kMoved;
				if (!moved && now - _s.taken_at < kOld && !changed(p.sun, _s.light.sun) && !changed(p.ambient, _s.light.ambient) && !turned(p.sun_dir, _s.light.sun_dir))
					return r;
			}
			_s.drawing = 0;
			_s.light = p;
			std::memcpy(_s.centre, p.at, sizeof(_s.centre));
		}
		r.face = _s.drawing++;
		if (_s.drawing == 6)
		{
			r.filter = true;
			_s.drawing = -1;
			_s.fade_from = _s.have ? now : -1e9; // (nothing to fade in over: there at once)
			_s.front ^= 1;
			_s.have = true;
			_s.taken_at = now;
			_sets++;
		}
		return r;
	}

	void scheduler::failed()
	{
		if (_s.taken_at != _before.taken_at)
			_sets--;
		_s = _before;
		_s.drawing = -1;
	}

	// (no step for a while: no world drawn, a load or character select; what comes next may be another zone)
	uint32_t scheduler::ready(double now) const { return !_s.have || now - _s.known_at > kLost ? 0 : now - _s.fade_from < kFade ? 2 : 1; }
	float scheduler::fade(double now) const { return float(std::clamp((now - _s.fade_from) / kFade, 0.0, 1.0)); }

	namespace
	{
		constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
		constexpr D3D12_RESOURCE_STATES kRest = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
		constexpr uint32_t kStampSlots = 8;

		const char *kShader = R"(
cbuffer constants : register(b0)
{
	float4 gradient[8]; // rgb, its height (0 the horizon .. 1 overhead)
	float4 below;       // rgb
	uint face;
	float size;         // of the side drawn into, in texels
	float2 pad;
};
TextureCube raw : register(t0);
SamplerState smooth_clamp : register(s0);

float4 vs(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3 : -1, id == 2 ? 3 : -1, 0, 1); }

// The way a texel of the side looks, as Direct3D lays a cube map's sides out (zoneshadow.cpp cube_face)
float3 way(float2 at)
{
	const float2 c = at / size * 2 - 1;
	return normalize(face == 0 ? float3(1, -c.y, -c.x) : face == 1 ? float3(-1, -c.y, c.x) : face == 2 ? float3(c.x, 1, c.y) :
		face == 3 ? float3(c.x, -1, -c.y) : face == 4 ? float3(c.x, -c.y, 1) : float3(-c.x, -c.y, -1));
}

// The game's sky (its dome's gradient): by the elevation over a quarter turn, the world's y down
float4 ps_sky(float4 at : SV_Position) : SV_Target
{
	const float up = asin(clamp(-way(at.xy).y, -1.0, 1.0)) / 1.5707963;
	if (up < 0)
		return float4(below.rgb, 1);
	float3 c = gradient[0].rgb;
	[unroll] for (uint i = 1; i < 8; ++i)
		c = lerp(c, gradient[i].rgb, saturate((up - gradient[i - 1].w) / max(gradient[i].w - gradient[i - 1].w, 1e-4)));
	return float4(c, 1);
}

// A level: a lobe a texel of it wide round the texel's way, by direction, so the sides' edges don't show
float4 ps_blur(float4 at : SV_Position) : SV_Target
{
	const float3 d = way(at.xy);
	const float3 a = normalize(cross(d, abs(d.y) < 0.9 ? float3(0, 1, 0) : float3(1, 0, 0))), b = cross(d, a);
	float3 sum = 0;
	float w = 0;
	[loop] for (int i = 0; i < 49; ++i)
	{
		const float2 o = float2(i % 7, i / 7) - 3.0;
		const float k = exp(-dot(o, o) / 5.0);
		sum += k * raw.SampleLevel(smooth_clamp, d + (a * o.x + b * o.y) / size, 0).rgb;
		w += k;
	}
	return float4(sum / w, 1);
}
)";

		struct constants
		{
			float gradient[8][4];
			float below[4];
			uint32_t face;
			float size, pad[2];
		};
		static_assert(sizeof(constants) == 40 * 4);

		struct state
		{
			std::mutex mutex;
			face_fn source = nullptr;
			void *context = nullptr;
			place where;
			constants sky = {};
			scheduler plan;
			double clock = -1.0;
			// The GPU's side, for one device
			ID3D12Device *device = nullptr;
			bool refused = false; // (couldn't be made: not tried again on it)
			std::string why;
			ID3D12Resource *raw = nullptr, *done[2] = {}, *depth = nullptr;
			bool raw_target = false; // (the unblurred cube is a target now, a set under way)
			ID3D12DescriptorHeap *rtvs = nullptr, *dsv = nullptr, *srv = nullptr;
			UINT rtv_step = 0;
			ID3D12RootSignature *root = nullptr;
			ID3D12PipelineState *sky_pso = nullptr, *blur_pso = nullptr;
			ID3D12QueryHeap *stamps = nullptr;
			ID3D12Resource *stamps_back = nullptr;
			struct { uint64_t frame = 0; bool blur = false, used = false; } stamp[kStampSlots];
			uint32_t stamp_at = 0;
			uint64_t frame = 0, faces = 0, fails = 0;
			float face_ms = 0.0f, blur_ms = 0.0f;
		};
		state g;

		double seconds()
		{
			if (g.clock >= 0.0)
				return g.clock;
			return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		void let_go()
		{
			retire::let_go(g.raw);
			retire::let_go(g.done[0]);
			retire::let_go(g.done[1]);
			retire::let_go(g.depth);
			retire::let_go(g.rtvs);
			retire::let_go(g.dsv);
			retire::let_go(g.srv);
			retire::let_go(g.root);
			retire::let_go(g.sky_pso);
			retire::let_go(g.blur_pso);
			retire::let_go(g.stamps);
			retire::let_go(g.stamps_back);
			for (auto &s : g.stamp)
				s = {};
			g.raw_target = false;
			g.plan = scheduler();
			g.device = nullptr;
		}

		D3D12_CPU_DESCRIPTOR_HANDLE rtv(uint32_t i)
		{
			D3D12_CPU_DESCRIPTOR_HANDLE h = g.rtvs->GetCPUDescriptorHandleForHeapStart();
			h.ptr += SIZE_T(i) * g.rtv_step;
			return h;
		}
		// (the unblurred cube's six, then each finished one's six a level)
		D3D12_CPU_DESCRIPTOR_HANDLE done_rtv(uint32_t cube, uint32_t level, uint32_t face) { return rtv(6 + (cube * kLevels + level) * 6 + face); }

		void barrier(ID3D12GraphicsCommandList *list, ID3D12Resource *r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
		{
			D3D12_RESOURCE_BARRIER b = {};
			b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			b.Transition.pResource = r;
			b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			b.Transition.StateBefore = from;
			b.Transition.StateAfter = to;
			list->ResourceBarrier(1, &b);
		}

		bool make_pipelines(ID3D12Device *device)
		{
			using compile_fn = decltype(&D3DCompile);
			HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
			const auto compile = compiler != nullptr ? reinterpret_cast<compile_fn>(GetProcAddress(compiler, "D3DCompile")) : nullptr;
			if (compile == nullptr)
				return false;
			D3D12_DESCRIPTOR_RANGE range = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0 };
			D3D12_ROOT_PARAMETER p[2] = {};
			p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
			p[0].Constants.Num32BitValues = sizeof(constants) / 4;
			p[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
			p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
			p[1].DescriptorTable.NumDescriptorRanges = 1;
			p[1].DescriptorTable.pDescriptorRanges = &range;
			p[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
			D3D12_STATIC_SAMPLER_DESC s = {};
			s.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
			s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
			s.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
			const D3D12_ROOT_SIGNATURE_DESC rd = { 2, p, 1, &s, D3D12_ROOT_SIGNATURE_FLAG_NONE };
			using serialize_fn = decltype(&D3D12SerializeRootSignature);
			const auto serialize = reinterpret_cast<serialize_fn>(GetProcAddress(GetModuleHandleW(L"d3d12.dll"), "D3D12SerializeRootSignature"));
			ID3DBlob *blob = nullptr, *errors = nullptr;
			bool ok = serialize != nullptr && SUCCEEDED(serialize(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) &&
				SUCCEEDED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&g.root)));
			if (blob != nullptr)
				blob->Release();
			if (errors != nullptr)
				errors->Release();
			ID3DBlob *code[3] = {};
			const std::vector<shaderwarm::job> jobs = shader_jobs(); // (vs, ps_sky, ps_blur)
			for (int i = 0; i < 3 && ok; ++i)
			{
				errors = nullptr;
				ok = SUCCEEDED(shaderwarm::compile(compile, jobs[i], &code[i], &errors));
				if (errors != nullptr)
					errors->Release();
			}
			if (ok)
			{
				D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {};
				d.pRootSignature = g.root;
				d.VS = { code[0]->GetBufferPointer(), code[0]->GetBufferSize() };
				d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
				d.NumRenderTargets = 1;
				d.RTVFormats[0] = kFormat;
				d.SampleDesc.Count = 1;
				d.SampleMask = UINT_MAX;
				d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
				d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
				d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
				d.PS = { code[1]->GetBufferPointer(), code[1]->GetBufferSize() };
				ok = SUCCEEDED(device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&g.sky_pso)));
				d.PS = { code[2]->GetBufferPointer(), code[2]->GetBufferSize() };
				ok = ok && SUCCEEDED(device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&g.blur_pso)));
			}
			for (ID3DBlob *c : code)
				if (c != nullptr)
					c->Release();
			return ok;
		}

		bool make(ID3D12Device *device)
		{
			let_go();
			g.device = device;
			D3D12_HEAP_PROPERTIES hp = { D3D12_HEAP_TYPE_DEFAULT };
			auto texture = [&](uint32_t slices, uint32_t levels, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES at, ID3D12Resource **out) {
				D3D12_RESOURCE_DESC d = {};
				d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
				d.Width = d.Height = kSize;
				d.DepthOrArraySize = UINT16(slices);
				d.MipLevels = UINT16(levels);
				d.Format = format;
				d.SampleDesc.Count = 1;
				d.Flags = flags;
				D3D12_CLEAR_VALUE cv = {};
				cv.Format = format;
				cv.DepthStencil.Depth = 1.0f;
				return SUCCEEDED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, at, format == DXGI_FORMAT_D32_FLOAT ? &cv : nullptr, IID_PPV_ARGS(out)));
			};
			bool ok = texture(6, 1, kFormat, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, kRest, &g.raw) &&
				texture(6, kLevels, kFormat, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, kRest, &g.done[0]) &&
				texture(6, kLevels, kFormat, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, kRest, &g.done[1]) &&
				texture(1, 1, DXGI_FORMAT_D32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE, &g.depth);
			D3D12_DESCRIPTOR_HEAP_DESC h = { D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 6 + 2 * kLevels * 6 };
			ok = ok && SUCCEEDED(device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&g.rtvs)));
			h = { D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1 };
			ok = ok && SUCCEEDED(device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&g.dsv)));
			h = { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE };
			ok = ok && SUCCEEDED(device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&g.srv)));
			if (ok)
			{
				g.rtv_step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
				D3D12_RENDER_TARGET_VIEW_DESC v = {};
				v.Format = kFormat;
				v.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
				v.Texture2DArray.ArraySize = 1;
				for (uint32_t f = 0; f < 6; ++f)
				{
					v.Texture2DArray.FirstArraySlice = f;
					v.Texture2DArray.MipSlice = 0;
					device->CreateRenderTargetView(g.raw, &v, rtv(f));
					for (uint32_t c = 0; c < 2; ++c)
						for (uint32_t l = 0; l < kLevels; ++l)
						{
							v.Texture2DArray.MipSlice = l;
							device->CreateRenderTargetView(g.done[c], &v, done_rtv(c, l, f));
						}
				}
				device->CreateDepthStencilView(g.depth, nullptr, g.dsv->GetCPUDescriptorHandleForHeapStart());
				D3D12_SHADER_RESOURCE_VIEW_DESC s = {};
				s.Format = kFormat;
				s.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
				s.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
				s.TextureCube.MipLevels = 1;
				device->CreateShaderResourceView(g.raw, &s, g.srv->GetCPUDescriptorHandleForHeapStart());
			}
			ok = ok && make_pipelines(device);
			// (the times: not there on every device, nothing lost without)
			if (ok)
			{
				D3D12_QUERY_HEAP_DESC q = { D3D12_QUERY_HEAP_TYPE_TIMESTAMP, kStampSlots * 2 };
				D3D12_HEAP_PROPERTIES rb = { D3D12_HEAP_TYPE_READBACK };
				D3D12_RESOURCE_DESC b = {};
				b.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
				b.Width = kStampSlots * 2 * 8;
				b.Height = b.DepthOrArraySize = b.MipLevels = 1;
				b.SampleDesc.Count = 1;
				b.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
				if (FAILED(device->CreateQueryHeap(&q, IID_PPV_ARGS(&g.stamps))) ||
					FAILED(device->CreateCommittedResource(&rb, D3D12_HEAP_FLAG_NONE, &b, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&g.stamps_back))))
					retire::let_go(g.stamps);
			}
			if (!ok)
			{
				let_go();
				g.device = device;
				g.refused = true;
				g.why = "its textures or pipelines couldn't be made";
			}
			return ok;
		}

		void full_screen(ID3D12GraphicsCommandList *list, ID3D12PipelineState *pso, D3D12_CPU_DESCRIPTOR_HANDLE to, uint32_t face, uint32_t size)
		{
			constants c = g.sky;
			c.face = face;
			c.size = float(size);
			list->OMSetRenderTargets(1, &to, FALSE, nullptr);
			const D3D12_VIEWPORT vp = { 0.0f, 0.0f, float(size), float(size), 0.0f, 1.0f };
			const D3D12_RECT sc = { 0, 0, LONG(size), LONG(size) };
			list->RSSetViewports(1, &vp);
			list->RSSetScissorRects(1, &sc);
			list->SetDescriptorHeaps(1, &g.srv);
			list->SetGraphicsRootSignature(g.root);
			list->SetPipelineState(pso);
			list->SetGraphicsRoot32BitConstants(0, sizeof(c) / 4, &c, 0);
			list->SetGraphicsRootDescriptorTable(1, g.srv->GetGPUDescriptorHandleForHeapStart());
			list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
			list->DrawInstanced(3, 1, 0, 0);
		}
	}

	void set_face_source(face_fn fn, void *context)
	{
		std::lock_guard<std::mutex> lock(g.mutex);
		g.source = fn;
		g.context = context;
	}

	void set_place(const place &p)
	{
		std::lock_guard<std::mutex> lock(g.mutex);
		g.where = p;
	}

	void set_sky(const float clear[3], const float colors[8][3], const float heights[8])
	{
		std::lock_guard<std::mutex> lock(g.mutex);
		for (int i = 0; i < 8; ++i)
		{
			for (int k = 0; k < 3; ++k)
				g.sky.gradient[i][k] = colors[i][k] + kSkyCalm * (colors[0][k] - colors[i][k]);
			g.sky.gradient[i][3] = heights[i];
		}
		std::memcpy(g.sky.below, clear, 12);
	}

	void set_clock(double seconds_)
	{
		std::lock_guard<std::mutex> lock(g.mutex);
		g.clock = seconds_;
	}

	void on_world_end(ID3D12Device *device, ID3D12GraphicsCommandList *list)
	{
		std::lock_guard<std::mutex> lock(g.mutex);
		if (device == nullptr || list == nullptr || g.source == nullptr || (g.device == device && g.refused))
			return;
		if (g.device != nullptr && g.device != device)
			let_go();
		const scheduler::step s = g.plan.next(g.where, seconds());
		if (s.face < 0)
			return;
		if (g.device != device)
		{
			const scheduler plan = g.plan;
			g.refused = false;
			if (!make(device))
				return;
			g.plan = plan; // (made for the step just planned)
		}
		gpu_crash::mark(list, L"surroundings");
		auto &stamp = g.stamp[g.stamp_at];
		const uint32_t at = g.stamp_at;
		const bool timed = g.stamps != nullptr && !stamp.used;
		if (timed)
			list->EndQuery(g.stamps, D3D12_QUERY_TYPE_TIMESTAMP, at * 2);
		if (!g.raw_target)
			barrier(list, g.raw, kRest, D3D12_RESOURCE_STATE_RENDER_TARGET);
		g.raw_target = true;
		full_screen(list, g.sky_pso, rtv(uint32_t(s.face)), uint32_t(s.face), kSize);
		const D3D12_CPU_DESCRIPTOR_HANDLE dsv = g.dsv->GetCPUDescriptorHandleForHeapStart();
		list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
		float m[16];
		zone::cube_face(uint32_t(s.face), g.plan.centre(), kNear, kFar, m);
		if (g.source(g.context, list, m, rtv(uint32_t(s.face)), dsv, kSize, g.plan.centre()) < 0)
		{
			g.fails++;
			g.plan.failed();
		}
		else
		{
			g.faces++;
			if (s.filter)
			{
				ID3D12Resource *const to = g.done[g.plan.front()];
				barrier(list, g.raw, D3D12_RESOURCE_STATE_RENDER_TARGET, kRest);
				g.raw_target = false;
				barrier(list, to, kRest, D3D12_RESOURCE_STATE_RENDER_TARGET);
				for (uint32_t l = 0; l < kLevels; ++l)
					for (uint32_t f = 0; f < 6; ++f)
						full_screen(list, g.blur_pso, done_rtv(g.plan.front(), l, f), f, kSize >> l);
				barrier(list, to, D3D12_RESOURCE_STATE_RENDER_TARGET, kRest);
			}
		}
		if (timed)
		{
			list->EndQuery(g.stamps, D3D12_QUERY_TYPE_TIMESTAMP, at * 2 + 1);
			list->ResolveQueryData(g.stamps, D3D12_QUERY_TYPE_TIMESTAMP, at * 2, 2, g.stamps_back, UINT64(at) * 16);
			stamp.used = true;
			stamp.blur = s.filter;
			stamp.frame = g.frame;
			g.stamp_at = (g.stamp_at + 1) % kStampSlots;
		}
	}

	void on_present(ID3D12CommandQueue *queue)
	{
		std::lock_guard<std::mutex> lock(g.mutex);
		g.frame++;
		UINT64 hz = 0;
		if (g.stamps_back == nullptr || g.stamps == nullptr || queue == nullptr || FAILED(queue->GetTimestampFrequency(&hz)) || hz == 0)
			return;
		for (uint32_t i = 0; i < kStampSlots; ++i)
			if (g.stamp[i].used && g.frame - g.stamp[i].frame > 3) // (three presents on, the GPU is past it)
			{
				g.stamp[i].used = false;
				UINT64 *v = nullptr;
				const D3D12_RANGE read = { i * 16, i * 16 + 16 }, none = { 0, 0 };
				if (FAILED(g.stamps_back->Map(0, &read, reinterpret_cast<void **>(&v))))
					continue;
				const float ms = v[i * 2 + 1] > v[i * 2] ? float(1000.0 * double(v[i * 2 + 1] - v[i * 2]) / double(hz)) : 0.0f;
				g.stamps_back->Unmap(0, &none);
				(g.stamp[i].blur ? g.blur_ms : g.face_ms) = ms;
			}
	}

	bool cubes(ID3D12Resource *out[2])
	{
		std::lock_guard<std::mutex> lock(g.mutex);
		out[0] = g.done[0];
		out[1] = g.done[1];
		return out[0] != nullptr && out[1] != nullptr;
	}

	void look(chars::shine_look &l)
	{
		std::lock_guard<std::mutex> lock(g.mutex);
		const double now = seconds();
		l.ready = g.done[0] != nullptr && g.done[1] != nullptr ? g.plan.ready(now) : 0;
		l.front = g.plan.front();
		l.fade = g.plan.fade(now);
	}

	void plain(chars::shine_look &l, const air &a)
	{
		l.on = l.on && a.lit;
		for (int k = 0; k < 3; ++k)
		{
			const float up = 0.5f * (a.colors[3][k] + a.colors[4][k]);
			l.sky[k] = a.sky ? up + kSkyCalm * (a.colors[0][k] - up) : a.fog[k];
			l.side[k] = chars::shine::kSideShare * a.ambient[k];
		}
	}

	void cost(float &face, float &blur)
	{
		std::lock_guard<std::mutex> lock(g.mutex);
		face = g.face_ms;
		blur = g.blur_ms;
	}

	std::string status()
	{
		std::lock_guard<std::mutex> lock(g.mutex);
		char line[320];
		const double now = seconds();
		if (g.refused)
			return "Surroundings for shine: none, " + g.why;
		if (g.plan.ready(now) == 0)
			std::snprintf(line, sizeof(line), "Surroundings for shine: not ready (%s), %u sets so far, %llu sides couldn't be drawn; a plain sky meanwhile", g.where.known ? "being drawn" : "the place isn't known",
				g.plan.sets(), static_cast<unsigned long long>(g.fails));
		else
			std::snprintf(line, sizeof(line), "Surroundings for shine: ready, taken %.1f s ago at %.1f %.1f %.1f, %u sets, %llu sides couldn't be drawn; a side %.2f ms, the last with the blur %.2f ms",
				now - g.plan.taken_at(), g.plan.centre()[0], g.plan.centre()[1], g.plan.centre()[2], g.plan.sets(), static_cast<unsigned long long>(g.fails), g.face_ms, g.blur_ms);
		return line;
	}

	void release()
	{
		std::lock_guard<std::mutex> lock(g.mutex);
		let_go();
		g.refused = false;
		g.where = place();
	}

	std::vector<shaderwarm::job> shader_jobs()
	{
		const auto text = std::make_shared<const std::string>(kShader);
		return { { text, "hifixi_surroundings", "vs", "vs_5_0" }, { text, "hifixi_surroundings", "ps_sky", "ps_5_0" }, { text, "hifixi_surroundings", "ps_blur", "ps_5_0" } };
	}
}
