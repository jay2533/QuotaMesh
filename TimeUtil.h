// Clock helpers: wall clock for rate-limit windows and timestamps,
// monotonic clock for latency measurements.

#ifndef __TIMEUTIL_H__
#define __TIMEUTIL_H__

#include <chrono>

// Wall-clock time. Used for rate-limit windows and CSV timestamps, because
// windows must line up across machines (assumes clocks are NTP-synced).
inline long long WallMs() {
	return std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::system_clock::now().time_since_epoch()).count();
}

inline long long WallUs() {
	return std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::system_clock::now().time_since_epoch()).count();
}

// The fixed 1-second window that "now" falls in: floor(wall seconds).
inline long long CurrentWindow() {
	return WallMs() / 1000;
}

// Monotonic time. Used only for measuring latency, because wall-clock time
// can jump (NTP adjustments) and would corrupt latency measurements.
inline long long MonoUs() {
	return std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
}

#endif
