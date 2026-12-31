#pragma once

// For the tests that time something: this process at full speed. Windows 11 saves power on programs that no window in front
// started (EcoQoS): the slow cores, 1.7 times the time for the same work, and coarse timers. The game is the window in
// front, so a check that measures what the game will wait for says no to it before main.
//
// And best_of: other programs on the same cores only ever add time, so what the code itself takes is the least of a few
// rounds. It stops at the first within the limit: a round too slow by the code's own doing is too slow every time.

#include <windows.h>
#undef near // (windows.h: words of 16-bit days, and names in the tests)
#undef far

namespace full_speed
{
	struct wanted
	{
		wanted()
		{
			PROCESS_POWER_THROTTLING_STATE s = {};
			s.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
			s.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
			if (!SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &s, sizeof(s)))
			{
				// (a Windows that doesn't know the timers' part yet)
				s.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
				SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &s, sizeof(s));
			}
		}
	};
	inline const wanted now;

	// round() is asked for its time till one is under the limit, five times at most: the least
	template <typename F>
	double best_of(double limit, F round)
	{
		double least = round();
		for (int k = 1; k < 5 && least >= limit; ++k)
			if (const double t = round(); t < least)
				least = t;
		return least;
	}
}
