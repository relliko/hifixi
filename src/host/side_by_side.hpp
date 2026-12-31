#pragma once

// Pieces of work done side by side by this thread and a few more, joined before it returns. Every piece is tried once
// whatever happens: a thread that can't be started leaves its share to the others, and a piece that throws ends alone
// (fn marks what it finished: the caller looks). fn is called on several threads at once.

#include <atomic>
#include <cstddef>
#include <thread>
#include <vector>

namespace hifi
{
	// start: makes a thread running the work it's given (the tests give one that fails)
	template <typename Fn, typename Start>
	void side_by_side(size_t count, unsigned helpers, Fn &&fn, Start &&start)
	{
		std::atomic<size_t> next { 0 };
		const auto work = [&next, &fn, count] {
			for (size_t i; (i = next.fetch_add(1)) < count;)
				try
				{
					fn(i);
				}
				catch (...)
				{
				}
		};
		std::vector<std::thread> threads;
		try
		{
			threads.reserve(helpers);
			for (unsigned k = 0; k < helpers; ++k)
				threads.push_back(start(work));
		}
		catch (...)
		{
			// (no more threads to be had: those that started and this one do it all)
		}
		work();
		for (std::thread &t : threads)
			t.join();
	}
	template <typename Fn>
	void side_by_side(size_t count, unsigned helpers, Fn &&fn)
	{
		side_by_side(count, helpers, fn, [](const auto &work) { return std::thread(work); });
	}
}
