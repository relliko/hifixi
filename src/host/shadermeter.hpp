#pragma once

// How far the shaders being compiled in the background are, for the bar on the screen (src/plugin/main.cpp): World FX's
// (grass::compile_shaders) and the native renderers' (shaderwarm.hpp) in one count. Each shader is added with the
// seconds it's expected to take, so a long one counts for more, and one being compiled counts for a part of itself that
// grows: the last few take ten seconds and more each, and a bar of finished ones only would stand still for them.
// Free-threaded. (C++17: the render engine takes it too)

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <mutex>
#include <vector>

namespace hifi::shadermeter
{
	constexpr double kShowAfter = 0.7;  // (seconds: anything shorter is done before a bar could be read)
	constexpr double kFullFor = 1.0;    // (then it stays, full, this long)

	struct item
	{
		float expected = 1.0f;
		double started = 0.0, ended = 0.0;
		bool running = false, done = false;
	};
	struct look
	{
		bool shown = false;
		float fraction = 0.0f; // (0 to 1; never goes back while it's shown)
		unsigned done = 0, total = 0;
		bool pipelines = false; // (the driver's part, pipewarm.hpp; else shaders being compiled)
	};
	struct state
	{
		std::mutex mutex;
		std::vector<item> items;
		double since = 0.0, finished = 0.0;
		float highest = 0.0f;
		bool pipelines = false; // (what the lot began with)
	};
	inline state &get()
	{
		static state s;
		return s;
	}
	inline double clock()
	{
		LARGE_INTEGER f, c;
		QueryPerformanceFrequency(&f);
		QueryPerformanceCounter(&c);
		return double(c.QuadPart) / double(f.QuadPart);
	}

	// count more shaders to compile, seconds[i] (or a second each) expected: the first one's number, the others after it
	inline size_t add(size_t count, const float *seconds = nullptr, double now = clock(), bool pipelines = false)
	{
		state &s = get();
		std::lock_guard<std::mutex> lock(s.mutex);
		bool open = false;
		for (const item &i : s.items)
			open = open || !i.done;
		if (!open) // (a new lot: nothing of the last one is still to come)
		{
			s.items.clear();
			s.since = now;
			s.highest = 0.0f;
			s.pipelines = pipelines;
		}
		const size_t first = s.items.size();
		s.items.resize(first + count);
		for (size_t i = 0; i < count; ++i)
			s.items[first + i].expected = seconds != nullptr && seconds[i] > 0.05f ? seconds[i] : seconds != nullptr ? 0.05f : 1.0f;
		return first;
	}
	inline void start(size_t number, double now = clock())
	{
		state &s = get();
		std::lock_guard<std::mutex> lock(s.mutex);
		if (number >= s.items.size())
			return;
		s.items[number].running = true;
		s.items[number].started = now;
	}
	// (compiled, or failed: done with either way)
	inline void finish(size_t number, double now = clock())
	{
		state &s = get();
		std::lock_guard<std::mutex> lock(s.mutex);
		if (number >= s.items.size())
			return;
		s.items[number].done = true;
		s.items[number].ended = now;
		s.finished = now;
	}
	inline look read(double now = clock())
	{
		state &s = get();
		std::lock_guard<std::mutex> lock(s.mutex);
		look l;
		double all = 0.0, got = 0.0;
		for (const item &i : s.items)
		{
			all += i.expected;
			l.done += i.done;
			if (i.done)
				got += i.expected;
			else if (i.running)
				got += i.expected * 0.9 * (1.0 - std::exp(-1.5 * (now - i.started) / i.expected));
		}
		l.total = unsigned(s.items.size());
		l.pipelines = s.pipelines;
		if (l.total == 0)
			return l;
		const bool whole = l.done == l.total;
		s.highest = whole ? 1.0f : (std::max)(s.highest, float(got / all));
		l.fraction = s.highest;
		l.shown = whole ? s.finished - s.since >= kShowAfter && now - s.finished < kFullFor : now - s.since >= kShowAfter;
		return l;
	}
}
