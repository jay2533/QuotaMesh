#ifndef __CRDTSTORE_H__
#define __CRDTSTORE_H__

#include <map>
#include <mutex>
#include <utility>
#include <vector>

#include "GCounter.h"

// All G-Counters held by one gateway: one per (window, user).
//
// Key order is (window_id, user_id), not (user_id, window_id), so that the
// map is sorted by window first and garbage collection is a single range
// erase of everything before the cutoff window.
//
// One mutex guards the whole map: simple, and every operation is short.
// (Not yet used by the gateway; gossip mode will be wired in a later step.)
class CrdtStore {
public:
	typedef std::pair<long long, int> Key;	// (window_id, user_id)

private:
	int n_;						// number of gateways = slots per counter
	std::map<Key, GCounter> counters_;
	std::mutex mtx_;

	GCounter &GetOrCreate(const Key &k);	// caller must hold mtx_

public:
	explicit CrdtStore(int n);

	// Add one to my_index's slot for (user, window). Returns the new value().
	uint64_t Increment(int user_id, long long window, int my_index);

	// Merge a counter received from a peer into ours.
	void Merge(int user_id, long long window, const GCounter &remote);

	// Current value() for (user, window); 0 if we have never seen it.
	uint64_t Value(int user_id, long long window);

	// Copy of one counter (all zeros if absent), e.g. to send to a peer.
	GCounter Get(int user_id, long long window);

	// Drop every window older than (current_window - 1). The previous window
	// is kept so late gossip for it can still be merged.
	void GarbageCollect(long long current_window);

	size_t Size();
	std::vector<Key> Keys();	// for tests / debugging
};

#endif
