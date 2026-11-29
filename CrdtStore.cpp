#include <algorithm>
#include <climits>

#include "CrdtStore.h"

CrdtStore::CrdtStore(int n) : n_(n), version_(0) {}

CrdtStore::Entry &CrdtStore::GetOrCreate(const Key &k) {
	std::map<Key, Entry>::iterator it = counters_.find(k);
	if (it == counters_.end()) {
		Entry e;
		e.counter = GCounter(n_);
		e.changed_for.assign(n_, 0);	// all zeros: nothing worth sending yet
		it = counters_.insert(std::make_pair(k, e)).first;
	}
	return it->second;
}

void CrdtStore::MarkChanged(Entry &e, int from_index) {
	uint64_t v = ++version_;
	for (int p = 0; p < n_; p++) {
		if (p != from_index) e.changed_for[p] = v;	// from_index already has it
	}
}

bool CrdtStore::TryAcquire(int user_id, long long window, int my_index, uint64_t limit) {
	std::lock_guard<std::mutex> lock(mtx_);
	Entry &e = GetOrCreate(Key(window, user_id));
	if (e.counter.Value() >= limit) return false;
	e.counter.Increment(my_index);
	MarkChanged(e, -1);
	return true;
}

uint64_t CrdtStore::Increment(int user_id, long long window, int my_index) {
	std::lock_guard<std::mutex> lock(mtx_);
	Entry &e = GetOrCreate(Key(window, user_id));
	e.counter.Increment(my_index);
	MarkChanged(e, -1);
	return e.counter.Value();
}

bool CrdtStore::Merge(int user_id, long long window, const GCounter &remote, int from_index) {
	std::lock_guard<std::mutex> lock(mtx_);
	Entry &e = GetOrCreate(Key(window, user_id));
	GCounter before = e.counter;
	e.counter.Merge(remote);
	if (e.counter == before) return false;
	// Changed: news for every peer except the one it came from.
	MarkChanged(e, from_index);
	return true;
}

uint64_t CrdtStore::Value(int user_id, long long window) {
	std::lock_guard<std::mutex> lock(mtx_);
	std::map<Key, Entry>::iterator it = counters_.find(Key(window, user_id));
	return (it == counters_.end()) ? 0 : it->second.counter.Value();
}

GCounter CrdtStore::Get(int user_id, long long window) {
	std::lock_guard<std::mutex> lock(mtx_);
	std::map<Key, Entry>::iterator it = counters_.find(Key(window, user_id));
	return (it == counters_.end()) ? GCounter(n_) : it->second.counter;
}

uint64_t CrdtStore::ChangedSince(uint64_t since, long long min_window, std::vector<Delta> &out,
		int for_index) {
	std::lock_guard<std::mutex> lock(mtx_);
	out.clear();
	std::map<Key, Entry>::iterator it = counters_.lower_bound(Key(min_window, INT_MIN));
	for (; it != counters_.end(); ++it) {
		const std::vector<uint64_t> &cf = it->second.changed_for;
		uint64_t changed = 0;
		if (for_index >= 0) {
			changed = cf[for_index];
		} else {
			for (int p = 0; p < n_; p++) changed = std::max(changed, cf[p]);
		}
		if (changed > since) {
			Delta d;
			d.window = it->first.first;
			d.user = it->first.second;
			d.counter = it->second.counter;
			out.push_back(d);
		}
	}
	return version_;
}

void CrdtStore::GarbageCollect(long long current_window) {
	std::lock_guard<std::mutex> lock(mtx_);
	// First key that is NOT garbage: (current_window - 1, smallest user id).
	Key cutoff(current_window - 1, INT_MIN);
	counters_.erase(counters_.begin(), counters_.lower_bound(cutoff));
}

size_t CrdtStore::Size() {
	std::lock_guard<std::mutex> lock(mtx_);
	return counters_.size();
}

uint64_t CrdtStore::Version() {
	std::lock_guard<std::mutex> lock(mtx_);
	return version_;
}

std::vector<CrdtStore::Key> CrdtStore::Keys() {
	std::lock_guard<std::mutex> lock(mtx_);
	std::vector<Key> keys;
	for (std::map<Key, Entry>::iterator it = counters_.begin(); it != counters_.end(); ++it) {
		keys.push_back(it->first);
	}
	return keys;
}
