// Grow-only counter CRDT (see GCounter.h).

#include <algorithm>
#include <cassert>

#include "GCounter.h"

void GCounter::Increment(int my_index) {
	assert(my_index >= 0 && my_index < (int) slots_.size());
	slots_[my_index]++;
}

void GCounter::Merge(const GCounter &other) {
	// Static membership: every replica has the same N.
	assert(other.slots_.size() == slots_.size());
	for (size_t i = 0; i < slots_.size(); i++) {
		slots_[i] = std::max(slots_[i], other.slots_[i]);
	}
}

uint64_t GCounter::Value() const {
	uint64_t sum = 0;	// 64-bit: N slots of 32 bits can't overflow it
	for (size_t i = 0; i < slots_.size(); i++) sum += slots_[i];
	return sum;
}
