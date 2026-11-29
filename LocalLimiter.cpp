// Fixed-window per-user counter (see LocalLimiter.h).

#include "LocalLimiter.h"
#include "TimeUtil.h"

LocalLimiter::LocalLimiter(int limit) : limit_(limit), window_(-1) {}

bool LocalLimiter::TryAcquire(int user_id) {
	return TryAcquireAt(user_id, CurrentWindow());
}

bool LocalLimiter::TryAcquireAt(int user_id, long long window) {
	std::lock_guard<std::mutex> lock(mtx_);

	// A new window started: the old counts are irrelevant now.
	// (If window < window_, a thread read the clock just before another one
	// advanced the window; we simply count it against the current window.)
	if (window > window_) {
		counts_.clear();
		window_ = window;
	}

	int &count = counts_[user_id];
	if (count < limit_) {
		count++;
		return true;
	}
	return false;
}
