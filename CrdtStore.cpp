#include <climits>

#include "CrdtStore.h"

CrdtStore::CrdtStore(int n) : n_(n) {}

GCounter &CrdtStore::GetOrCreate(const Key &k) {
	std::map<Key, GCounter>::iterator it = counters_.find(k);
	if (it == counters_.end()) {
		it = counters_.insert(std::make_pair(k, GCounter(n_))).first;
	}
	return it->second;
}

uint64_t CrdtStore::Increment(int user_id, long long window, int my_index) {
	std::lock_guard<std::mutex> lock(mtx_);
	GCounter &c = GetOrCreate(Key(window, user_id));
	c.Increment(my_index);
	return c.Value();
}

void CrdtStore::Merge(int user_id, long long window, const GCounter &remote) {
	std::lock_guard<std::mutex> lock(mtx_);
	GetOrCreate(Key(window, user_id)).Merge(remote);
}

uint64_t CrdtStore::Value(int user_id, long long window) {
	std::lock_guard<std::mutex> lock(mtx_);
	std::map<Key, GCounter>::iterator it = counters_.find(Key(window, user_id));
	return (it == counters_.end()) ? 0 : it->second.Value();
}

GCounter CrdtStore::Get(int user_id, long long window) {
	std::lock_guard<std::mutex> lock(mtx_);
	std::map<Key, GCounter>::iterator it = counters_.find(Key(window, user_id));
	return (it == counters_.end()) ? GCounter(n_) : it->second;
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

std::vector<CrdtStore::Key> CrdtStore::Keys() {
	std::lock_guard<std::mutex> lock(mtx_);
	std::vector<Key> keys;
	for (std::map<Key, GCounter>::iterator it = counters_.begin(); it != counters_.end(); ++it) {
		keys.push_back(it->first);
	}
	return keys;
}
