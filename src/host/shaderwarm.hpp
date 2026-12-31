#pragma once

// The native renderers' shaders compiled ahead on threads of their own, into the shader cache (shadercache.hpp), before
// the renderers are made: a new build has none there, and made on the game's thread they froze the game for 36 seconds
// at its first start (2026-12-30), where no progress could be drawn either. The game runs on meanwhile and draws its
// own zone and characters; once ready(), the renderers are made on the game's thread as before, their shaders read
// back from the cache. Each renderer lists its shaders in one place (shader_jobs), which its init compiles from too, so
// what's compiled ahead is what init asks for (tests/shaderwarm_test.cpp: nothing left to compile).
//
// The threads make no Direct3D 12 call and take no lock of ours but the cache folder's and the meter's. The plugin's DLL
// is pinned: they may outlive the plugin. One that fails is left to init, which compiles it again and says why.

#include "shadercache.hpp"
#include "shadermeter.hpp"
#include "side_by_side.hpp"
#include <algorithm>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace hifi::shaderwarm
{
	struct job
	{
		std::shared_ptr<const std::string> source;
		const char *name, *entry, *target;
		float seconds = 0.1f; // (about what it takes alone: the longest go first, and count for as much on the bar)
	};
	constexpr unsigned kThreads = 4; // (more at once and the 32-bit game's memory gets tight: World FX's compile as well)

	inline HRESULT compile(shadercache::compile_fn fn, const job &j, ID3DBlob **code, ID3DBlob **errors)
	{
		return shadercache::compile(fn, j.source->data(), j.source->size(), j.name, nullptr, nullptr, j.entry, j.target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code, errors);
	}
	inline bool kept(const job &j)
	{
		return shadercache::kept(j.source->data(), j.source->size(), nullptr, j.entry, j.target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0);
	}

	inline std::atomic<bool> &ready_ref()
	{
		static std::atomic<bool> r { true };
		return r;
	}
	// Whether the renderers can be made without a wait (true too when nothing was started)
	inline bool ready() { return ready_ref().load(std::memory_order_acquire); }

	// Those of jobs not in the cache compiled, the longest first, on this thread and kThreads - 1 more; how many
	inline size_t run(std::vector<job> jobs)
	{
		jobs.erase(std::remove_if(jobs.begin(), jobs.end(), [](const job &j) { return kept(j); }), jobs.end());
		if (jobs.empty())
			return 0;
		HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
		const auto fn = compiler != nullptr ? reinterpret_cast<shadercache::compile_fn>(GetProcAddress(compiler, "D3DCompile")) : nullptr;
		if (fn == nullptr)
			return 0;
		std::stable_sort(jobs.begin(), jobs.end(), [](const job &a, const job &b) { return a.seconds > b.seconds; });
		std::vector<float> seconds;
		for (const job &j : jobs)
			seconds.push_back(j.seconds);
		const size_t first = shadermeter::add(jobs.size(), seconds.data());
		const int priority = GetThreadPriority(GetCurrentThread());
		side_by_side(jobs.size(), kThreads - 1, [&](size_t i) {
			SetThreadPriority(GetCurrentThread(), priority);
			struct counted
			{
				size_t number;
				explicit counted(size_t n) : number(n) { shadermeter::start(n); }
				~counted() { shadermeter::finish(number); }
			} const c(first + i);
			ID3DBlob *code = nullptr, *errors = nullptr;
			compile(fn, jobs[i], &code, &errors);
			if (code != nullptr)
				code->Release();
			if (errors != nullptr)
				errors->Release();
		});
		return jobs.size();
	}

	// run() on a thread of its own, below normal (the game's frames first); then done(how many, seconds) there, and
	// ready(). No thread to be had: ready at once, and init compiles as it did.
	template <typename Done>
	void start(std::vector<job> jobs, Done done)
	{
		ready_ref().store(false, std::memory_order_release);
		try
		{
			std::thread([jobs = std::move(jobs), done] {
				SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
				try
				{
					const double began = shadermeter::clock();
					const size_t n = run(jobs);
					done(n, shadermeter::clock() - began);
				}
				catch (...) // (an exception leaving a thread ends the game)
				{
				}
				ready_ref().store(true, std::memory_order_release);
			}).detach();
		}
		catch (...)
		{
			ready_ref().store(true, std::memory_order_release);
		}
	}
}
