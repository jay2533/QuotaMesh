// Measure each gateway's clock offset from this machine, NTP-style.
//
//   ./skew <config_file> [samples]
//
// For each gateway, repeat `samples` times (default 20):
//     t0 = my wall clock (us)
//     ask the gateway's control port for "time" -> remote wall clock (us)
//     t1 = my wall clock (us)
// If the network delay is symmetric, the gateway read its clock at about
// (t0 + t1) / 2, i.e. RTT/2 after t0, so
//     offset = remote - (t0 + t1) / 2      (positive = gateway clock ahead)
// The error is at most RTT/2, so we keep the sample with the smallest RTT.
//
// Why it matters: windows are floor(wall_clock_seconds). If two gateways'
// clocks differ by d ms, they disagree on which window a request is in for d
// ms around every window boundary.

#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

#include "ClientSocket.h"
#include "Config.h"
#include "TimeUtil.h"

static const int kControlPortOffset = 100;

// One "time" request. Returns false on failure.
static bool Sample(const NodeInfo &n, long long *rtt_us, long long *offset_us) {
	ClientSocket sock;
	if (!sock.Init(n.ip, n.port + kControlPortOffset, 1000)) return false;
	sock.NagleOn(false);
	sock.SetRecvTimeout(1000);

	char cmd[] = "time\n";
	long long t0 = WallUs();
	if (!sock.Send(cmd, 5)) return false;
	std::string reply;
	char ch;
	while (sock.Recv(&ch, 1) && ch != '\n') reply += ch;
	long long t1 = WallUs();
	if (reply.empty()) return false;

	long long remote = atoll(reply.c_str());
	*rtt_us = t1 - t0;
	*offset_us = remote - (t0 + t1) / 2;
	return true;
}

int main(int argc, char *argv[]) {
	if (argc != 2 && argc != 3) {
		std::cerr << "usage: " << argv[0] << " <config_file> [samples]" << std::endl;
		return 1;
	}
	int samples = (argc == 3) ? atoi(argv[2]) : 20;
	if (samples <= 0) samples = 20;

	std::vector<NodeInfo> nodes;
	if (!LoadConfig(argv[1], nodes)) return 1;
	std::vector<NodeInfo> gateways = GatewayNodes(nodes);

	std::cout << std::left << std::setw(6) << "node" << std::setw(42) << "host"
		<< std::right << std::setw(10) << "rtt_us" << std::setw(14) << "offset_us"
		<< std::setw(12) << "offset_ms" << std::endl;

	bool have_any = false;
	long long min_off = 0, max_off = 0;
	for (size_t i = 0; i < gateways.size(); i++) {
		long long best_rtt = -1, best_off = 0;
		for (int s = 0; s < samples; s++) {
			long long rtt, off;
			if (Sample(gateways[i], &rtt, &off) && (best_rtt < 0 || rtt < best_rtt)) {
				best_rtt = rtt;
				best_off = off;
			}
		}
		std::cout << std::left << std::setw(6) << gateways[i].id << std::setw(42)
			<< (gateways[i].host + ":" + std::to_string(gateways[i].port + kControlPortOffset));
		if (best_rtt < 0) {
			std::cout << "  unreachable" << std::endl;
			continue;
		}
		std::cout << std::right << std::setw(10) << best_rtt << std::setw(14) << best_off
			<< std::setw(12) << std::fixed << std::setprecision(3) << best_off / 1000.0 << std::endl;
		if (!have_any || best_off < min_off) min_off = best_off;
		if (!have_any || best_off > max_off) max_off = best_off;
		have_any = true;
	}
	if (have_any) {
		std::cout << "max pairwise skew between gateways: " << (max_off - min_off) << " us ("
			<< std::fixed << std::setprecision(3) << (max_off - min_off) / 1000.0 << " ms)"
			<< std::endl;
	}
	return have_any ? 0 : 1;
}
