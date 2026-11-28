#ifndef __CRDTSTORE_H__
#define __CRDTSTORE_H__

#include <stdint.h>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

#include "GCounter.h"

// All G-Counters held by one gateway: one per (window, user).
//
// Key order is (window_id, user_id), not (user_id, window_id), so that the
// map is sorted by window first: garbage collection is a single range erase,
// and "all counters of the last two windows" is a single range scan.
//
// Delta tracking: the store has a version number that increases on every
// change, and each counter remembers the version of its last change. The
// gossip agent remembers, per peer, the store version it last sent to that
// peer, and asks for ChangedSince(that version). Unchanged users are never
// re-sent.
//
// One mutex guards everything: simple, and every operation is short.
class CrdtStore {
public:
	typedef std::pair<long long, int> Key;	// (window_id, user_id)

	struct Delta {
		long long window;
		int user;
		GCounter counter;
	};

private:
	struct Entry {
		GCounter counter;
		uint64_t version;	// store version when this counter last changed
	};

	int n_;						// number of gateways = slots per counter
	std::map<Key, Entry> counters_;
	uint64_t version_;			// bumped on every change
	std::mutex mtx_;

	Entry &GetOrCreate(const Key &k);	// caller must hold mtx_

public:
	explicit CrdtStore(int n);

	// The rate-limit decision, atomically: if value() < limit, add one to my
	// slot and return true; otherwise change nothing and return false.
	bool TryAcquire(int user_id, long long window, int my_index, uint64_t limit);

	// Add one to my_index's slot for (user, window). Returns the new value().
	uint64_t Increment(int user_id, long long window, int my_index);

	// Merge a counter received from a peer into ours. Only bumps the version
	// if the merge actually changed something (stale gossip is a no-op).
	// Returns true if it changed something.
	bool Merge(int user_id, long long window, const GCounter &remote);

	// Current value() for (user, window); 0 if we have never seen it.
	uint64_t Value(int user_id, long long window);

	// Copy of one counter (all zeros if absent), e.g. to send to a peer.
	GCounter Get(int user_id, long long window);

	// Every counter in windows >= min_window whose version is > since.
	// Returns the store version at the moment of the snapshot: once these
	// deltas are delivered, the receiver is up to date as of that version.
	uint64_t ChangedSince(uint64_t since, long long min_window, std::vector<Delta> &out);

	// Drop every window older than (current_window - 1). The previous window
	// is kept so late gossip for it can still be merged.
	void GarbageCollect(long long current_window);

	size_t Size();
	uint64_t Version();
	std::vector<Key> Keys();	// for tests / debugging
};

#endif
