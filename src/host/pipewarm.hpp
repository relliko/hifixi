#pragma once

// The native renderers made on a thread of their own with every pipeline they draw with, before they're handed a frame.
// Compiled shaders (shaderwarm.hpp) aren't enough: the driver turns them into the card's own code when a pipeline is
// made, seconds for the zone's and characters' big pixel shaders the first time (its own cache keeps them after). Made
// at the draw that first needed one, that froze the game in play (2026-12-30, 4 s, in a frame that needed the zone's and
// the characters' pipelines without the light split). The game draws its own zone and characters meanwhile.
//
//   ahead<T>    T made by a function on a thread; poll() on the game's thread until it's up or failed
//   make_all    a renderer's pipelines: a group per pixel shader, the groups side by side, a group's own one after
//               another (the first makes the driver compile the shader, the rest find it done), counted on the bar
//   late        those made at a draw all the same (a target of a kind not expected): how many, the longest, for the log
//
// The threads call the device (free-threaded) and nothing of ours but the shader cache's, the meter's and the zone
// breadcrumbs' leaf locks. The plugin's DLL is pinned: they may outlive the plugin; what they made is then let go there,
// never having been drawn with.

#include "shadermeter.hpp"
#include "side_by_side.hpp"
#include <d3d12.h>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <semaphore>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace hifi::pipewarm
{
	// The world's target as the pipelines are made for
	struct formats
	{
		DXGI_FORMAT world = DXGI_FORMAT_R16G16B16A16_FLOAT; // (our d3d8.dll's world with FloatWorld; else R8G8B8A8_UNORM)
		DXGI_FORMAT depth = DXGI_FORMAT_D24_UNORM_S8_UINT;  // (the game's D24S8)
		UINT samples = 1;
	};

	constexpr unsigned kThreads = 4; // (all renderers' together: the driver's compiler takes memory, and the game is 32-bit)
	inline std::counting_semaphore<kThreads> &slots()
	{
		static std::counting_semaphore<kThreads> s { kThreads };
		return s;
	}

	using pipelines = std::unordered_map<uint64_t, ID3D12PipelineState *>;
	struct wanted
	{
		uint64_t key;
		D3D12_GRAPHICS_PIPELINE_STATE_DESC desc; // (its shaders and root signature kept by the renderer meanwhile)
	};
	struct group // (the pipelines of one pixel shader)
	{
		std::vector<wanted> all;
		float seconds = 0.1f; // (about what the first takes with the driver's cache empty: the bar's)
	};

	// Something else made ahead that takes the driver a while, counted on the bar from now till it's run (or let go)
	class piece
	{
	public:
		explicit piece(float seconds) : _number(shadermeter::add(1, &seconds, shadermeter::clock(), true)) {}
		piece(const piece &) = delete;
		piece &operator=(const piece &) = delete;
		~piece() { shadermeter::finish(_number); }
		template <typename Fn>
		void run(Fn &&fn)
		{
			struct turn
			{
				turn() { slots().acquire(); }
				~turn() { slots().release(); }
			} const t;
			shadermeter::start(_number);
			fn();
		}

	private:
		size_t _number;
	};

	// Every pipeline of groups made into `into` (one that fails isn't put there: the draw tries it again)
	inline void make_all(ID3D12Device *device, const std::vector<group> &groups, pipelines &into)
	{
		std::vector<float> seconds;
		for (const group &g : groups)
			seconds.push_back(g.seconds);
		const size_t first = shadermeter::add(groups.size(), seconds.data(), shadermeter::clock(), true);
		std::mutex mutex;
		const int priority = GetThreadPriority(GetCurrentThread());
		side_by_side(groups.size(), kThreads - 1, [&](size_t i) {
			SetThreadPriority(GetCurrentThread(), priority);
			struct turn
			{
				size_t number;
				explicit turn(size_t n) : number(n)
				{
					slots().acquire();
					shadermeter::start(n);
				}
				~turn()
				{
					shadermeter::finish(number);
					slots().release();
				}
			} const t(first + i);
			for (const wanted &w : groups[i].all)
			{
				ID3D12PipelineState *pso = nullptr;
				if (FAILED(device->CreateGraphicsPipelineState(&w.desc, IID_PPV_ARGS(&pso))) || pso == nullptr)
					continue;
				std::lock_guard<std::mutex> lock(mutex);
				if (!into.emplace(w.key, pso).second)
					pso->Release();
			}
		});
	}

	struct late_counts
	{
		std::atomic<uint32_t> made { 0 }, longest_ms { 0 };
	};
	inline late_counts &late()
	{
		static late_counts c;
		return c;
	}
	// One pipeline made at the draw that needs it (nullptr when it can't be)
	inline ID3D12PipelineState *make_late(ID3D12Device *device, const D3D12_GRAPHICS_PIPELINE_STATE_DESC &desc)
	{
		const double began = shadermeter::clock();
		ID3D12PipelineState *pso = nullptr;
		if (FAILED(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pso))))
			pso = nullptr;
		const uint32_t ms = uint32_t((shadermeter::clock() - began) * 1000.0);
		if (ms > late().longest_ms.load(std::memory_order_relaxed))
			late().longest_ms.store(ms, std::memory_order_relaxed);
		late().made.fetch_add(1, std::memory_order_relaxed);
		return pso;
	}

	enum class state
	{
		waiting,
		up,
		failed,
	};

	template <typename T>
	class ahead // (the game's thread's)
	{
	public:
		// The first call for a device starts make(device, made, why) on a thread; later ones say how it stands. Up: made
		// and why are the caller's, once. Failed: why; the next call starts again.
		template <typename Make>
		state poll(ID3D12Device *device, Make make, std::unique_ptr<T> &made, std::string &why)
		{
			if (_job != nullptr && _job->device != device)
				_job.reset();
			if (_job == nullptr)
			{
				_job = std::make_shared<job>();
				_job->device = device;
				device->AddRef();
				const auto work = [j = _job, make] {
					try
					{
						auto t = std::make_unique<T>();
						const bool ok = make(j->device, *t, j->why);
						if (ok)
							j->made = std::move(t);
					}
					catch (...) // (an exception leaving a thread ends the game)
					{
						j->why = "out of memory";
					}
					j->done.store(true, std::memory_order_release);
				};
				try
				{
					std::thread([work] {
						SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
						work();
					}).detach();
				}
				catch (...)
				{
					work(); // (no thread to be had: here, as it was)
				}
			}
			if (!_job->done.load(std::memory_order_acquire))
				return state::waiting;
			const std::shared_ptr<job> j = std::move(_job);
			_job = nullptr;
			made = std::move(j->made);
			why = std::move(j->why);
			return made != nullptr ? state::up : state::failed;
		}
		void forget() { _job.reset(); }

	private:
		struct job
		{
			ID3D12Device *device = nullptr;
			std::unique_ptr<T> made;
			std::string why;
			std::atomic<bool> done { false };
			~job()
			{
				made.reset();
				if (device != nullptr)
					device->Release();
			}
		};
		std::shared_ptr<job> _job;
	};
}
