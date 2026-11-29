// Unit tests for QuotaMesh. No framework: each CHECK prints on failure and
// the program exits non-zero if anything failed.
//
//   make tests && ./tests

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <arpa/inet.h>

#include "Config.h"
#include "CrdtStore.h"
#include "GCounter.h"
#include "LocalLimiter.h"
#include "Messages.h"

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { \
	std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << ": " #cond << std::endl; \
	failures++; } } while (0)

static void TestCheckRequestRoundTrip() {
	CheckRequest a, b;
	a.SetRequest(42, 7);
	char buf[64];
	CHECK(a.Size() == 8);
	a.Marshal(buf);
	b.Unmarshal(buf);
	CHECK(b.GetUserId() == 42);
	CHECK(b.GetRequestId() == 7);
	CHECK(b.IsValid());
}

static void TestCheckResponseRoundTrip() {
	CheckResponse a, b;
	a.SetResponse(123456, 1);
	char buf[64];
	CHECK(a.Size() == 8);
	a.Marshal(buf);
	b.Unmarshal(buf);
	CHECK(b.GetRequestId() == 123456);
	CHECK(b.GetAllowed() == 1);
}

static void TestNetworkByteOrder() {
	// user_id 1 must be sent big-endian: 00 00 00 01.
	CheckRequest a;
	a.SetRequest(1, 0x01020304);
	unsigned char buf[8];
	a.Marshal((char *) buf);
	CHECK(buf[0] == 0 && buf[1] == 0 && buf[2] == 0 && buf[3] == 1);
	CHECK(buf[4] == 1 && buf[5] == 2 && buf[6] == 3 && buf[7] == 4);
}

static void TestLimiterBasic() {
	LocalLimiter lim(3);
	CHECK(lim.TryAcquireAt(5, 100));
	CHECK(lim.TryAcquireAt(5, 100));
	CHECK(lim.TryAcquireAt(5, 100));
	CHECK(!lim.TryAcquireAt(5, 100));	// 4th in same window rejected
	CHECK(lim.TryAcquireAt(6, 100));	// other users unaffected
}

static void TestLimiterNewWindowResets() {
	LocalLimiter lim(2);
	CHECK(lim.TryAcquireAt(1, 10));
	CHECK(lim.TryAcquireAt(1, 10));
	CHECK(!lim.TryAcquireAt(1, 10));
	CHECK(lim.TryAcquireAt(1, 11));		// new window: quota is back
	CHECK(lim.TryAcquireAt(1, 11));
	CHECK(!lim.TryAcquireAt(1, 11));
	CHECK(!lim.TryAcquireAt(1, 10));	// stale window counts against current
}

static void TestLimiterRejectsDoNotConsume() {
	LocalLimiter lim(1);
	CHECK(lim.TryAcquireAt(1, 0));
	for (int i = 0; i < 10; i++) CHECK(!lim.TryAcquireAt(1, 0));
	CHECK(lim.TryAcquireAt(1, 1));
}

static void TestLimiterConcurrent() {
	// 8 threads hammer one user in one window: exactly limit must be allowed.
	const int limit = 1000;
	LocalLimiter lim(limit);
	std::vector<int> allowed(8, 0);
	std::vector<std::thread> ts;
	for (int t = 0; t < 8; t++) {
		ts.push_back(std::thread([&lim, &allowed, t]() {
			for (int i = 0; i < 500; i++) {
				if (lim.TryAcquireAt(0, 1)) allowed[t]++;
			}
		}));
	}
	int total = 0;
	for (int t = 0; t < 8; t++) { ts[t].join(); total += allowed[t]; }
	CHECK(total == limit);
}

// ---------------------------------------------------------------------------
// Config
// ---------------------------------------------------------------------------

static const char *kTmpConfig = "tests_tmp_config.txt";

static bool LoadFromString(const std::string &text, std::vector<NodeInfo> &nodes) {
	std::ofstream out(kTmpConfig);
	out << text;
	out.close();
	bool ok = LoadConfig(kTmpConfig, nodes);
	std::remove(kTmpConfig);
	return ok;
}

static void TestConfigFile() {
	std::vector<NodeInfo> nodes;
	CHECK(LoadConfig("configs/config_local4.txt", nodes));
	CHECK(nodes.size() == 5);
	std::vector<NodeInfo> gws = GatewayNodes(nodes);
	CHECK(gws.size() == 4);	// N counts gateways only
	if (gws.size() == 4) {
		CHECK(gws[0].id == 0 && gws[0].port == 21300 && gws[0].ip == "127.0.0.1");
		CHECK(gws[3].id == 3 && gws[3].port == 21303);
	}
	int c = FindCentral(nodes);
	CHECK(c >= 0 && nodes[c].role == "central" && nodes[c].port == 21310);
	CHECK(FindNode(nodes, 2) == 2);
	CHECK(FindNode(nodes, 99) == -1);
}

static void TestConfigRoles() {
	std::vector<NodeInfo> nodes;
	// Comments, blank lines, central listed first: gateways keep file order.
	CHECK(LoadFromString(
		"# comment\n"
		"\n"
		"7 central 127.0.0.1 5000\n"
		"2 gateway 127.0.0.1 5002\n"
		"1 gateway localhost 5001\n", nodes));
	CHECK(nodes.size() == 3);
	std::vector<NodeInfo> gws = GatewayNodes(nodes);
	CHECK(gws.size() == 2);
	if (gws.size() == 2) {
		CHECK(gws[0].id == 2 && gws[1].id == 1);
		CHECK(gws[1].ip == "127.0.0.1");	// "localhost" resolved
	}
	CHECK(FindCentral(nodes) == 0);

	// No central entry is fine (local mode).
	CHECK(LoadFromString("0 gateway 127.0.0.1 5000\n", nodes));
	CHECK(FindCentral(nodes) == -1);

	std::cerr << "(the next 4 ERROR lines are expected)" << std::endl;
	CHECK(!LoadFromString("0 router 127.0.0.1 5000\n", nodes));			// bad role
	CHECK(!LoadFromString("0 127.0.0.1 5000\n", nodes));					// old 3-column format
	CHECK(!LoadFromString("0 gateway 127.0.0.1 5000\n"
		"0 gateway 127.0.0.1 5001\n", nodes));								// duplicate id
	CHECK(!LoadFromString("8 central 127.0.0.1 5000\n"
		"9 central 127.0.0.1 5001\n", nodes));								// two centrals
}

// ---------------------------------------------------------------------------
// G-Counter
// ---------------------------------------------------------------------------

static GCounter Make(uint32_t a, uint32_t b, uint32_t c) {
	GCounter g(3);
	g.Set(0, a); g.Set(1, b); g.Set(2, c);
	return g;
}

static GCounter Merged(GCounter a, const GCounter &b) {	// a is a copy
	a.Merge(b);
	return a;
}

static void TestGCounterBasic() {
	GCounter g(4);
	CHECK(g.Value() == 0);
	g.Increment(2); g.Increment(2); g.Increment(0);
	CHECK(g.Get(2) == 2 && g.Get(0) == 1 && g.Value() == 3);

	GCounter a = Make(5, 0, 2), b = Make(1, 4, 2);
	CHECK(Merged(a, b) == Make(5, 4, 2));
	CHECK(Merged(a, b).Value() == 11);
}

static void TestGCounterCommutative() {
	GCounter a = Make(5, 0, 7), b = Make(1, 9, 7);
	CHECK(Merged(a, b) == Merged(b, a));
}

static void TestGCounterAssociative() {
	GCounter a = Make(5, 0, 1), b = Make(1, 9, 0), c = Make(3, 3, 8);
	CHECK(Merged(Merged(a, b), c) == Merged(a, Merged(b, c)));
}

static void TestGCounterIdempotent() {
	GCounter a = Make(5, 2, 1), b = Make(1, 9, 0);
	CHECK(Merged(a, a) == a);
	GCounter ab = Merged(a, b);
	CHECK(Merged(ab, b) == ab);		// receiving the same gossip twice changes nothing
}

static void TestGCounterRandomOrders() {
	// Simulate N gateways each incrementing its own slot, then deliver their
	// states to a replica in many random orders, with duplicates. Every
	// order must give the same counter, equal to the true total.
	const int n = 5;
	std::mt19937 rng(42);
	std::vector<GCounter> replicas(n, GCounter(n));
	uint64_t true_total = 0;
	for (int i = 0; i < n; i++) {
		int incs = rng() % 100;
		for (int k = 0; k < incs; k++) replicas[i].Increment(i);
		true_total += incs;
	}

	GCounter reference(n);
	for (int i = 0; i < n; i++) reference.Merge(replicas[i]);
	CHECK(reference.Value() == true_total);

	for (int trial = 0; trial < 200; trial++) {
		std::vector<int> order;
		for (int i = 0; i < n; i++) order.push_back(i);
		int dups = rng() % 5;
		for (int d = 0; d < dups; d++) order.push_back(rng() % n);
		std::shuffle(order.begin(), order.end(), rng);

		GCounter g(n);
		for (size_t j = 0; j < order.size(); j++) g.Merge(replicas[order[j]]);
		CHECK(g == reference);
		CHECK(g.Value() == true_total);
	}
}

// ---------------------------------------------------------------------------
// CRDT store
// ---------------------------------------------------------------------------

static void TestStoreIncrementAndMerge() {
	CrdtStore s(3);
	CHECK(s.Value(7, 100) == 0);
	CHECK(s.Increment(7, 100, 0) == 1);
	CHECK(s.Increment(7, 100, 0) == 2);
	CHECK(s.Increment(8, 100, 0) == 1);		// different user: separate counter
	CHECK(s.Increment(7, 101, 0) == 1);		// different window: separate counter

	s.Merge(7, 100, Make(0, 5, 1));			// peers' counts arrive
	CHECK(s.Value(7, 100) == 2 + 5 + 1);
	CHECK(s.Get(7, 100) == Make(2, 5, 1));
	s.Merge(7, 100, Make(1, 3, 0));			// stale gossip: no effect
	CHECK(s.Value(7, 100) == 8);
	CHECK(s.Get(99, 100) == GCounter(3));	// absent -> zeros
}

static void TestStoreGarbageCollect() {
	CrdtStore s(2);
	for (long long w = 8; w <= 11; w++) {
		s.Increment(1, w, 0);
		s.Increment(2, w, 1);
	}
	CHECK(s.Size() == 8);

	s.GarbageCollect(10);		// keep windows 9 (previous) and 10, 11
	CHECK(s.Size() == 6);
	CHECK(s.Value(1, 8) == 0 && s.Value(2, 8) == 0);
	CHECK(s.Value(1, 9) == 1 && s.Value(2, 9) == 1);
	CHECK(s.Value(1, 11) == 1);

	s.GarbageCollect(10);		// idempotent
	CHECK(s.Size() == 6);

	s.GarbageCollect(20);		// everything is old
	CHECK(s.Size() == 0);
}

// ---------------------------------------------------------------------------
// Gossip messages and delta tracking
// ---------------------------------------------------------------------------

static void TestIdentityInt() {
	char buf[4];
	MarshalInt(buf, IDENTITY_PEER);
	CHECK(buf[0] == 0 && buf[1] == 0 && buf[2] == 0 && buf[3] == 2);	// big-endian
	CHECK(UnmarshalInt(buf) == IDENTITY_PEER);
}

static void TestGossipHeaderRoundTrip() {
	GossipHeader a, b;
	a.Set(3, 4, -1);
	char buf[64];
	CHECK(a.Size() == 12);
	a.Marshal(buf);
	b.Unmarshal(buf);
	CHECK(b.GetSenderId() == 3 && b.GetNumSlots() == 4 && b.GetCount() == -1);
}

static void TestGossipMessageRoundTrip() {
	// Window beyond 2^32 checks the 64-bit split; a slot >= 2^31 checks
	// that uint32 values survive the trip through signed ints.
	long long window = (5LL << 32) + 1795894921LL;
	GCounter c(4);
	c.Set(0, 7); c.Set(1, 0); c.Set(2, 4000000000u); c.Set(3, 1);
	GossipMessage a(4), b(4);
	a.Set(window, 999, c);
	CHECK(a.Size() == 12 + 4 * 4);
	std::vector<char> buf(a.Size());
	a.Marshal(&buf[0]);
	CHECK(buf[0] == 0 && buf[3] == 5);	// high half of window first, big-endian
	b.Unmarshal(&buf[0]);
	CHECK(b.GetWindowId() == window);
	CHECK(b.GetUserId() == 999);
	CHECK(b.GetCounter() == c);
	CHECK(b.GetCounter().Get(2) == 4000000000u);
}

static void TestStoreTryAcquire() {
	CrdtStore s(2);
	for (int i = 0; i < 5; i++) CHECK(s.TryAcquire(1, 50, 0, 5));
	CHECK(!s.TryAcquire(1, 50, 0, 5));		// at limit
	CHECK(s.Get(1, 50).Get(0) == 5 && s.Get(1, 50).Get(1) == 0);	// rejects don't count

	// A peer admitted 3: our view of the cluster-wide count is now 8.
	GCounter remote(2); remote.Set(1, 3);
	s.Merge(1, 50, remote);
	CHECK(s.Value(1, 50) == 8);
	CHECK(!s.TryAcquire(1, 50, 0, 8));		// 8 >= 8: rejected
	CHECK(s.TryAcquire(1, 50, 0, 10));		// 8 < 10: allowed
	CHECK(s.Value(1, 50) == 9);
	CHECK(s.TryAcquire(1, 51, 0, 1));		// new window starts from 0
}

// Gateway A's store -> GossipMessages on the wire -> merged into B's store.
static void TestMergeReceivedIntoStore() {
	const int n = 3;
	CrdtStore a(n), b(n);
	for (int i = 0; i < 4; i++) a.Increment(10, 100, 0);	// A admitted 4 for user 10
	a.Increment(11, 100, 0);
	for (int i = 0; i < 2; i++) b.Increment(10, 100, 1);	// B admitted 2 for user 10

	std::vector<CrdtStore::Delta> deltas;
	a.ChangedSince(0, 99, deltas);
	CHECK(deltas.size() == 2);

	// Marshal into one buffer, as SendDeltas does, then unmarshal.
	GossipMessage m(n);
	std::vector<char> wire(deltas.size() * m.Size());
	for (size_t i = 0; i < deltas.size(); i++) {
		m.Set(deltas[i].window, deltas[i].user, deltas[i].counter);
		m.Marshal(&wire[i * m.Size()]);
	}
	int changed = 0;
	for (size_t i = 0; i < deltas.size(); i++) {
		GossipMessage r(n);
		r.Unmarshal(&wire[i * r.Size()]);
		if (b.Merge(r.GetUserId(), r.GetWindowId(), r.GetCounter())) changed++;
	}
	CHECK(changed == 2);
	CHECK(b.Value(10, 100) == 6);			// 4 from A + 2 of its own
	CHECK(b.Get(10, 100).Get(0) == 4 && b.Get(10, 100).Get(1) == 2);
	CHECK(b.Value(11, 100) == 1);

	// Delivering the same batch again changes nothing (idempotent).
	uint64_t v = b.Version();
	for (size_t i = 0; i < deltas.size(); i++) {
		GossipMessage r(n);
		r.Unmarshal(&wire[i * r.Size()]);
		CHECK(!b.Merge(r.GetUserId(), r.GetWindowId(), r.GetCounter()));
	}
	CHECK(b.Version() == v);
}

static void TestDeltaOnlyChangedUsers() {
	CrdtStore s(2);
	for (int u = 1; u <= 3; u++) s.Increment(u, 100, 0);

	std::vector<CrdtStore::Delta> d;
	uint64_t wm = s.ChangedSince(0, 99, d);	// first exchange: everything
	CHECK(d.size() == 3);

	CHECK(s.ChangedSince(wm, 99, d) == wm);	// nothing changed: empty delta
	CHECK(d.empty());

	s.Increment(2, 100, 0);					// only user 2 changes
	wm = s.ChangedSince(wm, 99, d);
	CHECK(d.size() == 1);
	if (d.size() == 1) {
		CHECK(d[0].user == 2 && d[0].window == 100 && d[0].counter.Get(0) == 2);
	}

	// A merge that adds nothing new is not a change...
	GCounter stale(2); stale.Set(0, 1);
	CHECK(!s.Merge(3, 100, stale));
	s.ChangedSince(wm, 99, d);
	CHECK(d.empty());
	// ...but one that does is, so it gets forwarded to other peers.
	GCounter fresh(2); fresh.Set(1, 5);
	CHECK(s.Merge(3, 100, fresh));
	wm = s.ChangedSince(wm, 99, d);
	CHECK(d.size() == 1 && d[0].user == 3 && d[0].counter.Value() == 6);

	// Only the requested windows are sent.
	s.Increment(1, 98, 0);					// old window
	s.Increment(1, 101, 0);					// newer window
	s.ChangedSince(wm, 100, d);
	CHECK(d.size() == 1 && d[0].window == 101);
}

static void TestNoEcho() {
	// I am gateway 0 of 3. Peer 1 sends me a counter.
	CrdtStore s(3);
	GCounter from1(3); from1.Set(1, 5);
	CHECK(s.Merge(7, 100, from1, 1));

	std::vector<CrdtStore::Delta> d;
	s.ChangedSince(0, 99, d, 1);
	CHECK(d.empty());						// not echoed back to peer 1...
	s.ChangedSince(0, 99, d, 2);
	CHECK(d.size() == 1 && d[0].counter.Get(1) == 5);	// ...but forwarded to peer 2
	s.ChangedSince(0, 99, d);
	CHECK(d.size() == 1);					// for_index -1: any change

	// A local increment is news to everyone, including peer 1.
	uint64_t wm1 = s.Version();				// pretend peer 1 is up to date now
	s.Increment(7, 100, 0);
	s.ChangedSince(wm1, 99, d, 1);
	CHECK(d.size() == 1 && d[0].counter.Get(0) == 1 && d[0].counter.Get(1) == 5);
}

static void TestNoEchoKeepsUnsentLocalChange() {
	// The case a single "last changed by" field would get wrong: my local
	// increment has not been sent to peer 1 yet when peer 1's update arrives.
	// The counter must still go to peer 1, or peer 1 never learns my +1.
	CrdtStore s(3);
	uint64_t wm1 = s.Version();				// last exchange with peer 1
	s.Increment(7, 100, 0);					// local, unsent
	GCounter from1(3); from1.Set(1, 5);
	CHECK(s.Merge(7, 100, from1, 1));		// merge from peer 1 on top

	std::vector<CrdtStore::Delta> d;
	s.ChangedSince(wm1, 99, d, 1);
	CHECK(d.size() == 1);
	if (d.size() == 1) CHECK(d[0].counter.Get(0) == 1 && d[0].counter.Get(1) == 5);
}

static void TestNoEchoTwoGateways() {
	// Full push-pull between A (index 0) and B (index 1), as the agent does it.
	CrdtStore a(2), b(2);
	uint64_t a_wm_b = 0, b_wm_a = 0;		// watermarks
	for (int i = 0; i < 3; i++) a.Increment(1, 100, 0);
	b.Increment(2, 100, 1);

	std::vector<CrdtStore::Delta> d;
	// Round 1: A -> B, then B -> A.
	uint64_t snap = a.ChangedSince(a_wm_b, 99, d, 1);
	CHECK(d.size() == 1);
	for (size_t i = 0; i < d.size(); i++) b.Merge(d[i].user, d[i].window, d[i].counter, 0);
	a_wm_b = snap;
	snap = b.ChangedSince(b_wm_a, 99, d, 0);
	CHECK(d.size() == 1 && d[0].user == 2);	// only B's own news, not A's user 1
	for (size_t i = 0; i < d.size(); i++) a.Merge(d[i].user, d[i].window, d[i].counter, 1);
	b_wm_a = snap;

	// Round 2, nothing changed locally: both deltas are empty (no echo).
	a.ChangedSince(a_wm_b, 99, d, 1);
	CHECK(d.empty());
	b.ChangedSince(b_wm_a, 99, d, 0);
	CHECK(d.empty());
	CHECK(a.Value(1, 100) == 3 && b.Value(1, 100) == 3);
	CHECK(a.Value(2, 100) == 1 && b.Value(2, 100) == 1);
}

int main() {
	TestCheckRequestRoundTrip();
	TestCheckResponseRoundTrip();
	TestNetworkByteOrder();
	TestLimiterBasic();
	TestLimiterNewWindowResets();
	TestLimiterRejectsDoNotConsume();
	TestLimiterConcurrent();
	TestConfigFile();
	TestConfigRoles();
	TestGCounterBasic();
	TestGCounterCommutative();
	TestGCounterAssociative();
	TestGCounterIdempotent();
	TestGCounterRandomOrders();
	TestStoreIncrementAndMerge();
	TestStoreGarbageCollect();
	TestIdentityInt();
	TestGossipHeaderRoundTrip();
	TestGossipMessageRoundTrip();
	TestStoreTryAcquire();
	TestMergeReceivedIntoStore();
	TestDeltaOnlyChangedUsers();
	TestNoEcho();
	TestNoEchoKeepsUnsentLocalChange();
	TestNoEchoTwoGateways();

	if (failures == 0) {
		std::cout << "ALL TESTS PASSED" << std::endl;
		return 0;
	}
	std::cout << failures << " CHECK(S) FAILED" << std::endl;
	return 1;
}
