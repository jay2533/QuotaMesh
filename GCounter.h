// Grow-only counter CRDT: one slot per gateway, merge = element-wise max.

#ifndef __GCOUNTER_H__
#define __GCOUNTER_H__

#include <stdint.h>
#include <vector>

// Grow-only counter CRDT.
//
// One slot per gateway (slot i = gateway index i, in config order). A gateway
// only ever increments its OWN slot, so slot i is "how many requests gateway i
// has admitted". Two copies are merged by taking the max of each slot.
//
// Why this converges: each slot only grows, and only its owner writes it, so
// the max of two copies of slot i is simply the newer of them. Max is
// commutative, associative and idempotent, so replicas that have seen the same
// updates end up identical no matter in what order (or how many times)
// gossip messages arrive.
//
// value() = sum of slots = total admitted across the cluster (as far as this
// replica knows; it may lag behind the true total until gossip catches up).
class GCounter {
private:
	std::vector<uint32_t> slots_;

public:
	GCounter() {}
	explicit GCounter(int n) : slots_(n, 0) {}

	void Increment(int my_index);
	void Merge(const GCounter &other);	// element-wise max
	uint64_t Value() const;				// sum of slots

	int Size() const { return (int) slots_.size(); }
	uint32_t Get(int i) const { return slots_[i]; }
	void Set(int i, uint32_t v) { slots_[i] = v; }	// for unmarshalling / tests

	bool operator==(const GCounter &o) const { return slots_ == o.slots_; }
};

#endif
