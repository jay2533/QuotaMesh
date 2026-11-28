// QuotaMesh gateway node.
//
//   ./gateway <config_file> <my_id> <mode> <limit> [log_csv]
//
// Listens on the port given for <my_id> in the config. Each client connection
// gets its own thread (same model as PA3). A client sends CheckRequest
// messages back-to-back on one connection and gets one CheckResponse each.
//
// Modes:
//   local   - each gateway enforces limit / N on its own (N = gateways in config)
//   central - every check is forwarded to the central server, which decides
//   gossip  - (later step)
//
// If log_csv is given, every decision is buffered in memory and written to
// that file on Ctrl-C / SIGTERM.

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "ClientSocket.h"
#include "Config.h"
#include "DecisionLog.h"
#include "LocalLimiter.h"
#include "Messages.h"
#include "ServerSocket.h"
#include "Shutdown.h"
#include "TimeUtil.h"

// Decision codes (also the "allowed" column in the log).
static const int kAllowed = 1;
static const int kRejected = 0;
static const int kError = -1;	// rejected because the decision could not be made

// How long to wait for the central server's answer before giving up.
static const int kCentralTimeoutMs = 1000;
// After a failure, wait this long before trying to reconnect, so a dead
// server costs one fast rejection per request, not one connect() per request.
static const long long kReconnectBackoffUs = 1000000;

// Settings shared (read-only) by all connection threads.
struct Gateway {
	std::string mode;
	LocalLimiter *limiter;	// local mode
	NodeInfo central;		// central mode
	DecisionLog *log;		// NULL if not logging
};

static std::atomic<long long> g_allowed(0);
static std::atomic<long long> g_rejected(0);
static std::atomic<long long> g_errors(0);

// One persistent connection from one gateway thread to the central server.
// Each client-connection thread owns one, so no locking is needed and
// requests from different clients don't queue behind each other.
class CentralLink {
private:
	NodeInfo server_;
	std::unique_ptr<ClientSocket> sock_;	// NULL = not connected
	long long last_failure_us_;

	bool Connect() {
		std::unique_ptr<ClientSocket> s(new ClientSocket());
		if (!s->Init(server_.ip, server_.port)) return false;
		s->NagleOn(false);
		s->SetRecvTimeout(kCentralTimeoutMs);
		sock_ = std::move(s);
		return true;
	}

	int Fail() {
		sock_.reset();	// ~Socket closes the fd if still open
		last_failure_us_ = MonoUs();
		return kError;
	}

public:
	explicit CentralLink(const NodeInfo &server)
		: server_(server), last_failure_us_(-kReconnectBackoffUs) {}

	// Returns kAllowed, kRejected, or kError.
	int Check(int user_id, int request_id) {
		if (!sock_) {
			if (MonoUs() - last_failure_us_ < kReconnectBackoffUs) return kError;
			if (!Connect()) return Fail();
		}
		CheckRequest req;
		CheckResponse resp;
		char buf[64];
		req.SetRequest(user_id, request_id);
		req.Marshal(buf);
		// Send uses MSG_NOSIGNAL: writing to a dead server returns an error
		// instead of raising SIGPIPE and killing the gateway.
		if (!sock_->Send(buf, req.Size())) return Fail();
		if (!sock_->Recv(buf, resp.Size())) return Fail();	// closed or timed out
		resp.Unmarshal(buf);
		if (resp.GetRequestId() != request_id) return Fail();	// out of sync
		return resp.GetAllowed() ? kAllowed : kRejected;
	}
};

static void ServeClient(std::unique_ptr<ServerSocket> sock, const Gateway *gw) {
	CheckRequest req;
	CheckResponse resp;
	char in_buf[64];
	char out_buf[64];

	std::unique_ptr<CentralLink> link;
	if (gw->mode == "central") link.reset(new CentralLink(gw->central));

	// Loop until the client closes the connection (Recv returns 0).
	while (sock->Recv(in_buf, req.Size())) {
		long long t0 = MonoUs();
		long long ts = WallMs();
		req.Unmarshal(in_buf);

		int decision;
		if (link) {
			decision = link->Check(req.GetUserId(), req.GetRequestId());
		} else {
			decision = gw->limiter->TryAcquire(req.GetUserId()) ? kAllowed : kRejected;
		}

		// The client only sees allow (1) / deny (0); errors are denials.
		resp.SetResponse(req.GetRequestId(), decision == kAllowed ? 1 : 0);
		resp.Marshal(out_buf);
		bool ok = sock->Send(out_buf, resp.Size());

		if (decision == kAllowed) g_allowed++;
		else if (decision == kRejected) g_rejected++;
		else g_errors++;
		if (gw->log) gw->log->Add(ts, req.GetUserId(), decision, MonoUs() - t0);
		if (!ok) break;
	}
}

int main(int argc, char *argv[]) {
	if (argc != 5 && argc != 6) {
		std::cerr << "usage: " << argv[0] << " <config_file> <my_id> <mode> <limit> [log_csv]" << std::endl;
		std::cerr << "  mode: local | central | gossip" << std::endl;
		return 1;
	}
	std::string config_file = argv[1];
	int my_id = atoi(argv[2]);
	std::string mode = argv[3];
	int limit = atoi(argv[4]);
	std::string log_path = (argc == 6) ? argv[5] : "";

	std::vector<NodeInfo> nodes;
	if (!LoadConfig(config_file, nodes)) return 1;
	int me = FindNode(nodes, my_id);
	if (me < 0 || nodes[me].role != "gateway") {
		std::cerr << "ERROR: id " << my_id << " is not a gateway in " << config_file << std::endl;
		return 1;
	}
	if (limit <= 0) {
		std::cerr << "ERROR: limit must be > 0" << std::endl;
		return 1;
	}

	int n = (int) GatewayNodes(nodes).size();
	Gateway gw;
	gw.mode = mode;
	gw.limiter = NULL;
	gw.log = log_path.empty() ? NULL : new DecisionLog(my_id);

	if (mode == "local") {
		// Split the global limit evenly. Integer division rounds down, so the
		// cluster never admits more than limit in total.
		int local_limit = limit / n;
		if (local_limit == 0) {
			std::cerr << "WARNING: limit " << limit << " < N " << n
				<< ", local mode will reject everything" << std::endl;
		}
		gw.limiter = new LocalLimiter(local_limit);
	} else if (mode == "central") {
		int c = FindCentral(nodes);
		if (c < 0) {
			std::cerr << "ERROR: central mode needs a central entry in " << config_file << std::endl;
			return 1;
		}
		gw.central = nodes[c];
		// The central server enforces the limit; ours is informational only.
	} else {
		std::cerr << "ERROR: mode '" << mode << "' not implemented yet" << std::endl;
		return 1;
	}

	// Before creating any thread (see Shutdown.h).
	DecisionLog *log = gw.log;
	InstallShutdownHandler([log, log_path, my_id]() {
		std::cout << "gateway " << my_id << ": allowed " << g_allowed << ", rejected "
			<< g_rejected << ", errors " << g_errors << std::endl;
		if (log && log->WriteCsv(log_path)) {
			std::cout << "wrote " << log->Size() << " decisions to " << log_path << std::endl;
		}
	});

	ServerSocket server;
	if (!server.Init(nodes[me].port)) return 1;
	// Turn off Nagle: our messages are tiny request/response pairs, and
	// Nagle + delayed ACK can add tens of ms per request. Accepted sockets
	// inherit this setting (see ServerSocket::Accept).
	server.NagleOn(false);

	std::cout << "gateway " << my_id << " listening on port " << nodes[me].port
		<< " mode=" << mode << " N=" << n << " limit=" << limit;
	if (gw.limiter) std::cout << " local_limit=" << gw.limiter->GetLimit();
	if (mode == "central") std::cout << " central=" << gw.central.host << ":" << gw.central.port;
	if (gw.log) std::cout << " log=" << log_path;
	std::cout << std::endl;

	while (true) {
		std::unique_ptr<ServerSocket> client = server.Accept();
		if (!client) continue;
		std::thread t(ServeClient, std::move(client), &gw);
		t.detach();	// the thread owns the socket and exits when the client leaves
	}
	return 0;
}
