// QuotaMesh central counter server (the "central" baseline).
//
//   ./central <config_file> <limit> [log_csv]
//
// Listens on the port of the "central" entry in the config. Gateways in
// central mode forward every CheckRequest here over persistent connections;
// each connection gets its own thread (same model as PA3 and the gateway).
//
// The decision logic is exactly the gateway's LocalLimiter, but with the full
// global limit: since every request in the cluster passes through this one
// counter, the count is exact. That is the point of this baseline: perfect
// accuracy, at the cost of an extra network hop and a single point of failure.

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "Config.h"
#include "DecisionLog.h"
#include "LocalLimiter.h"
#include "Messages.h"
#include "ServerSocket.h"
#include "Shutdown.h"
#include "TimeUtil.h"

static std::atomic<long long> g_allowed(0);
static std::atomic<long long> g_rejected(0);

static void ServeGateway(std::unique_ptr<ServerSocket> sock, LocalLimiter *limiter,
		DecisionLog *log) {
	CheckRequest req;
	CheckResponse resp;
	char in_buf[64];
	char out_buf[64];

	while (sock->Recv(in_buf, req.Size())) {
		long long t0 = MonoUs();
		req.Unmarshal(in_buf);
		bool allowed = limiter->TryAcquire(req.GetUserId());
		resp.SetResponse(req.GetRequestId(), allowed ? 1 : 0);
		resp.Marshal(out_buf);
		bool ok = sock->Send(out_buf, resp.Size());
		if (allowed) g_allowed++; else g_rejected++;
		if (log) log->Add(WallMs(), req.GetUserId(), allowed ? 1 : 0, MonoUs() - t0);
		if (!ok) break;
	}
}

int main(int argc, char *argv[]) {
	if (argc != 3 && argc != 4) {
		std::cerr << "usage: " << argv[0] << " <config_file> <limit> [log_csv]" << std::endl;
		return 1;
	}
	std::string config_file = argv[1];
	int limit = atoi(argv[2]);
	std::string log_path = (argc == 4) ? argv[3] : "";

	std::vector<NodeInfo> nodes;
	if (!LoadConfig(config_file, nodes)) return 1;
	int me = FindCentral(nodes);
	if (me < 0) {
		std::cerr << "ERROR: no central entry in " << config_file << std::endl;
		return 1;
	}
	if (limit <= 0) {
		std::cerr << "ERROR: limit must be > 0" << std::endl;
		return 1;
	}

	LocalLimiter limiter(limit);
	DecisionLog *log = log_path.empty() ? NULL : new DecisionLog(nodes[me].id);

	// Before creating any thread (see Shutdown.h).
	InstallShutdownHandler([log, log_path]() {
		std::cout << "central: allowed " << g_allowed << ", rejected " << g_rejected << std::endl;
		if (log && log->WriteCsv(log_path)) {
			std::cout << "wrote " << log->Size() << " decisions to " << log_path << std::endl;
		}
	});

	ServerSocket server;
	if (!server.Init(nodes[me].port)) return 1;
	server.NagleOn(false);	// accepted sockets inherit this

	std::cout << "central " << nodes[me].id << " listening on port " << nodes[me].port
		<< " limit=" << limit << (log ? " logging to " + log_path : "") << std::endl;

	while (true) {
		std::unique_ptr<ServerSocket> client = server.Accept();
		if (!client) continue;
		std::thread t(ServeGateway, std::move(client), &limiter, log);
		t.detach();
	}
	return 0;
}
