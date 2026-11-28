#include <climits>

#include "CrdtStore.h"

CrdtStore::CrdtStore(int n) : n_(n), version_(0) {}

CrdtStore::Entry &CrdtStore::GetOrCreate(const Key &k) {
	std::map<Key, Entry>::iterator it = counters_.find(k);
	if (it == counters_.end()) {
		Entry e;
		e.counter = GCounter(n_);
		e.version = 0;	// all zeros: nothing worth sending yet
		it = counters_.insert(std::make_pair(k, e)).first;
	}
	return it->second;
}

bool CrdtStore::TryAcquire(int user_id, long long window, int my_index, uint64_t limit) {
	std::lock_guard<std::mutex> lock(mtx_);
	Entry &e = GetOrCreate(Key(window, user_id));
	if (e.counter.Value() >= limit) return false;
	e.counter.Increment(my_index);
	e.version = ++version_;
	return true;
}

uint64_t CrdtStore::Increment(int user_id, long long window, int my_index) {
	std::lock_guard<std::mutex> lock(mtx_);
	Entry &e = GetOrCreate(Key(window, user_id));
	e.counter.Increment(my_index);
	e.version = ++version_;
	return e.counter.Value();
}

bool CrdtStore::Merge(int user_id, long long window, const GCounter &remote) {
	std::lock_guard<std::mutex> lock(mtx_);
	Entry &e = GetOrCreate(Key(window, user_id));
	GCounter before = e.counter;
	e.counter.Merge(remote);
	if (e.counter == before) return false;
	// Changed: mark it so we forward the new knowledge to our other peers.
	e.version = ++version_;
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

uint64_t CrdtStore::ChangedSince(uint64_t since, long long min_window, std::vector<Delta> &out) {
	std::lock_guard<std::mutex> lock(mtx_);
	out.clear();
	std::map<Key, Entry>::iterator it = counters_.lower_bound(Key(min_window, INT_MIN));
	for (; it != counters_.end(); ++it) {
		if (it->second.version > since) {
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
