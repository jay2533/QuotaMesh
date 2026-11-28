// Unit tests for QuotaMesh. No framework: each CHECK prints on failure and
// the program exits non-zero if anything failed.
//
//   make tests && ./tests

#include <cstring>
#include <iostream>
#include <thread>
#include <vector>

#include <arpa/inet.h>

#include "Config.h"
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

static void TestConfig() {
	std::vector<NodeInfo> nodes;
	CHECK(LoadConfig("config_local4.txt", nodes));
	CHECK(nodes.size() == 4);
	if (nodes.size() == 4) {
		CHECK(nodes[0].id == 0 && nodes[0].port == 21300 && nodes[0].ip == "127.0.0.1");
		CHECK(nodes[3].id == 3 && nodes[3].port == 21303);
	}
	CHECK(FindNode(nodes, 2) == 2);
	CHECK(FindNode(nodes, 99) == -1);
}

int main() {
	TestCheckRequestRoundTrip();
	TestCheckResponseRoundTrip();
	TestNetworkByteOrder();
	TestLimiterBasic();
	TestLimiterNewWindowResets();
	TestLimiterRejectsDoNotConsume();
	TestLimiterConcurrent();
	TestConfig();

	if (failures == 0) {
		std::cout << "ALL TESTS PASSED" << std::endl;
		return 0;
	}
	std::cout << failures << " CHECK(S) FAILED" << std::endl;
	return 1;
}
