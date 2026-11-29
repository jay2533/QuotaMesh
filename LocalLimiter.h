// Exact fixed-window per-user counter for one process. Used by gateways in
// local mode (limit / N) and by the central server (full limit).

#ifndef __LOCALLIMITER_H__
#define __LOCALLIMITER_H__

#include <mutex>
#include <unordered_map>

// Fixed-window counter for a single node ("local" mode).
//
// Keeps one count per user for the current 1-second window only. When a
// request arrives for a newer window, all counts are cleared, so memory is
// bounded by the number of users active in one window.
//
// Only allowed requests are counted: a rejected request does not consume quota.
class LocalLimiter {
private:
	int limit_;					// max allowed per user per window on this node
	long long window_;			// window the counts belong to (-1 = none yet)
	std::unordered_map<int, int> counts_;	// user_id -> allowed count in window_
	std::mutex mtx_;			// one lock: simple, and the critical section is tiny

public:
	explicit LocalLimiter(int limit);

	// Decide for user_id in the current wall-clock window. true = allowed.
	bool TryAcquire(int user_id);

	// Same, but with an explicit window (used by TryAcquire and by tests).
	bool TryAcquireAt(int user_id, long long window);

	int GetLimit() const { return limit_; }
};

#endif
