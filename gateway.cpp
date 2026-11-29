// QuotaMesh gateway node.
//
//   ./gateway <config_file> <my_id> <mode> <limit> [log_csv]
//             [--gossip-ms T] [--trace-user U] [--trace-csv PATH]
//
// Modes:
//   local   - each gateway enforces limit / N on its own (N = gateways in config)
//   central - every check is forwarded to the central server, which decides
//   gossip  - each gateway decides from its own CRDT store (no network call on
//             the request path); a background agent gossips counters to peers
//             every T ms (default 50)
//
// Ports:
//   <port>        clients AND peer gateways. The first int on a connection
//                 says which: 1 = client (CheckRequests follow), 2 = peer
//                 gateway (gossip follows). Same idea as PA3's identity message.
//   <port> + 100  control port, one text command per connection:
//                   drop <peer_id> | undrop <peer_id> | delay <peer_id> <ms>
//                   status | time | reset-stats
//                 (use ./ctl, or e.g. `echo status | nc host port`)
//
// Logging (all buffered in memory, written on Ctrl-C / SIGTERM):
//   log_csv       one row per decision: timestamp_ms,node_id,user_id,allowed,latency_us
//   --trace-user  every 10 ms, this node's value() for that user in the current
//                 and previous window (two rows): timestamp_ms,node_id,window_id,value
//                 (file: --trace-csv, default trace_<my_id>.csv; gossip mode only)

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "ClientSocket.h"
#include "Config.h"
#include "CrdtStore.h"
#include "DecisionLog.h"
#include "Gossip.h"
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

static const int kControlPortOffset = 100;
static const int kTraceIntervalMs = 10;

// Settings and shared state for all threads. Set up in main, then read-only
// (the objects it points to do their own locking).
struct Gateway {
	int my_id;
	int my_index;			// position among gateways = my G-Counter slot
	std::string mode;
	int limit;
	LocalLimiter *limiter;	// local mode
	NodeInfo central;		// central mode
	CrdtStore *store;		// gossip mode
	GossipAgent *agent;		// gossip mode
	DecisionLog *log;		// NULL if not logging
};

static std::atomic<long long> g_allowed(0);
static std::atomic<long long> g_rejected(0);
static std::atomic<long long> g_errors(0);

// ---------------------------------------------------------------------------
// Central mode
// ---------------------------------------------------------------------------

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
		if (!s->Init(server_.ip, server_.port, kCentralTimeoutMs)) return false;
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

// ---------------------------------------------------------------------------
// Client connections
// ---------------------------------------------------------------------------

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
		if (gw->mode == "central") {
			decision = link->Check(req.GetUserId(), req.GetRequestId());
		} else if (gw->mode == "gossip") {
			// Purely local: my (possibly slightly stale) view of the cluster-
			// wide count. Gossip updates the view in the background.
			bool ok = gw->store->TryAcquire(req.GetUserId(), ts / 1000,
				gw->my_index, (uint64_t) gw->limit);
			decision = ok ? kAllowed : kRejected;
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

// Every connection starts with an identity int: client or peer gateway.
static void HandleConnection(std::unique_ptr<ServerSocket> sock, const Gateway *gw) {
	char buf[8];
	if (!sock->Recv(buf, IntSize())) return;
	int identity = UnmarshalInt(buf);
	if (identity == IDENTITY_CLIENT) {
		ServeClient(std::move(sock), gw);
	} else if (identity == IDENTITY_PEER && gw->agent) {
		gw->agent->ServePeer(std::move(sock));
	}
	// Anything else (or a peer while not in gossip mode): just close.
}

// ---------------------------------------------------------------------------
// Control port
// ---------------------------------------------------------------------------

static std::string HandleCommand(const std::string &line, const Gateway *gw) {
	std::istringstream ss(line);
	std::string cmd;
	ss >> cmd;

	if (cmd == "time") {
		std::ostringstream out;
		out << WallUs() << "\n";
		return out.str();
	}
	if (cmd == "status") {
		std::ostringstream out;
		out << "node " << gw->my_id << " mode=" << gw->mode << " limit=" << gw->limit
			<< " allowed=" << g_allowed << " rejected=" << g_rejected
			<< " errors=" << g_errors << "\n";
		if (gw->agent) out << gw->agent->Status();
		return out.str();
	}
	if (cmd == "reset-stats") {
		// Called by the experiment script right before the load starts, so
		// connection failures during startup don't count. Decisions already in
		// the CSV log are kept (they carry timestamps).
		g_allowed = 0;
		g_rejected = 0;
		g_errors = 0;
		if (gw->agent) gw->agent->ResetStats();
		std::cout << "control: reset-stats at " << WallMs() << std::endl;
		return "ok: stats reset\n";
	}
	if (cmd == "drop" || cmd == "undrop" || cmd == "delay") {
		if (!gw->agent) return "error: fault injection only applies to gossip mode\n";
		int peer = -1, ms = 0;
		if (!(ss >> peer)) return "error: usage: " + cmd + " <peer_id>" +
			(cmd == "delay" ? " <ms>" : "") + "\n";
		bool ok;
		std::ostringstream out;
		if (cmd == "delay") {
			if (!(ss >> ms)) return "error: usage: delay <peer_id> <ms>\n";
			ok = gw->agent->SetDelay(peer, ms);
			out << "ok: delay to peer " << peer << " = " << ms << " ms\n";
		} else {
			ok = gw->agent->SetDrop(peer, cmd == "drop");
			out << "ok: " << (cmd == "drop" ? "dropping" : "not dropping")
				<< " gossip to/from peer " << peer << "\n";
		}
		if (!ok) return "error: no such peer (or bad value)\n";
		std::cout << "control: " << line << std::endl;
		return out.str();
	}
	return "error: unknown command '" + line + "' (drop|undrop|delay|status|time|reset-stats)\n";
}

static void RunControlServer(ServerSocket *server, const Gateway *gw) {
	while (true) {
		std::unique_ptr<ServerSocket> c = server->Accept();
		if (!c) continue;
		// Commands are tiny; handle them inline. The timeout stops a silent
		// client from blocking the control port forever.
		c->SetRecvTimeout(1000);
		std::string line;
		char ch;
		while (line.size() < 256 && c->Recv(&ch, 1) && ch != '\n') {
			if (ch != '\r') line += ch;
		}
		std::string reply = HandleCommand(line, gw);
		c->Send(&reply[0], (int) reply.size());
		// ~ServerSocket closes the connection; the client reads until EOF.
	}
}

// ---------------------------------------------------------------------------
// Convergence trace
// ---------------------------------------------------------------------------

struct TraceEntry {
	long long timestamp_ms;
	long long window;
	uint64_t value;
};

static std::mutex g_trace_mtx;
static std::vector<TraceEntry> g_trace;

static void RunTrace(const Gateway *gw, int user) {
	long long next = MonoUs();
	while (true) {
		next += kTraceIntervalMs * 1000;
		long long now = MonoUs();
		if (next > now) std::this_thread::sleep_for(std::chrono::microseconds(next - now));
		// Log the current AND the previous window: gossip keeps converging on
		// the previous window after it ends, and that is what we measure.
		long long ts = WallMs();
		std::lock_guard<std::mutex> lock(g_trace_mtx);
		for (long long w = ts / 1000 - 1; w <= ts / 1000; w++) {
			TraceEntry e;
			e.timestamp_ms = ts;
			e.window = w;
			e.value = gw->store->Value(user, w);
			g_trace.push_back(e);
		}
	}
}

static void WriteTrace(const std::string &path, int node_id) {
	std::lock_guard<std::mutex> lock(g_trace_mtx);
	std::ofstream out(path.c_str());
	if (!out) {
		std::cerr << "ERROR: cannot write " << path << std::endl;
		return;
	}
	out << "timestamp_ms,node_id,window_id,value\n";
	for (size_t i = 0; i < g_trace.size(); i++) {
		out << g_trace[i].timestamp_ms << ',' << node_id << ','
			<< g_trace[i].window << ',' << g_trace[i].value << '\n';
	}
	std::cout << "wrote " << g_trace.size() << " trace rows to " << path << std::endl;
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

static void Usage(const char *prog) {
	std::cerr << "usage: " << prog << " <config_file> <my_id> <mode> <limit> [log_csv]\n"
		"         [--gossip-ms T] [--trace-user U] [--trace-csv PATH]\n"
		"  mode: local | central | gossip" << std::endl;
}

int main(int argc, char *argv[]) {
	if (argc < 5) { Usage(argv[0]); return 1; }
	std::string config_file = argv[1];
	int my_id = atoi(argv[2]);
	std::string mode = argv[3];
	int limit = atoi(argv[4]);
	std::string log_path;
	int gossip_ms = 50;
	int trace_user = -1;
	std::string trace_path;

	for (int i = 5; i < argc; i++) {
		std::string a = argv[i];
		if (a == "--gossip-ms" && i + 1 < argc) gossip_ms = atoi(argv[++i]);
		else if (a == "--trace-user" && i + 1 < argc) trace_user = atoi(argv[++i]);
		else if (a == "--trace-csv" && i + 1 < argc) trace_path = argv[++i];
		else if (a.compare(0, 2, "--") != 0 && log_path.empty()) log_path = a;
		else { std::cerr << "ERROR: bad argument '" << a << "'" << std::endl; Usage(argv[0]); return 1; }
	}

	std::vector<NodeInfo> nodes;
	if (!LoadConfig(config_file, nodes)) return 1;
	std::vector<NodeInfo> gateways = GatewayNodes(nodes);
	int me = FindNode(gateways, my_id);
	if (me < 0) {
		std::cerr << "ERROR: id " << my_id << " is not a gateway in " << config_file << std::endl;
		return 1;
	}
	if (limit <= 0 || gossip_ms <= 0) {
		std::cerr << "ERROR: limit and --gossip-ms must be > 0" << std::endl;
		return 1;
	}

	int n = (int) gateways.size();
	Gateway gw;
	gw.my_id = my_id;
	gw.my_index = me;
	gw.mode = mode;
	gw.limit = limit;
	gw.limiter = NULL;
	gw.store = NULL;
	gw.agent = NULL;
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
	} else if (mode == "gossip") {
		gw.store = new CrdtStore(n);
		gw.agent = new GossipAgent(gw.store, gateways, me, gossip_ms);
	} else {
		std::cerr << "ERROR: unknown mode '" << mode << "'" << std::endl;
		return 1;
	}
	if (trace_user >= 0 && mode != "gossip") {
		std::cerr << "WARNING: --trace-user only works in gossip mode; ignored" << std::endl;
		trace_user = -1;
	}
	if (trace_user >= 0 && trace_path.empty()) {
		std::ostringstream p;
		p << "trace_" << my_id << ".csv";
		trace_path = p.str();
	}

	// Before creating any thread (see Shutdown.h).
	Gateway *gwp = &gw;
	InstallShutdownHandler([gwp, log_path, trace_user, trace_path]() {
		std::cout << "gateway " << gwp->my_id << ": allowed " << g_allowed << ", rejected "
			<< g_rejected << ", errors " << g_errors << std::endl;
		if (gwp->agent) std::cout << gwp->agent->Summary() << std::endl;
		if (gwp->log && gwp->log->WriteCsv(log_path)) {
			std::cout << "wrote " << gwp->log->Size() << " decisions to " << log_path << std::endl;
		}
		if (trace_user >= 0) WriteTrace(trace_path, gwp->my_id);
	});

	ServerSocket server;
	if (!server.Init(gateways[me].port)) return 1;
	// Turn off Nagle: our messages are tiny request/response pairs, and
	// Nagle + delayed ACK can add tens of ms per request. Accepted sockets
	// inherit this setting (see ServerSocket::Accept).
	server.NagleOn(false);

	ServerSocket control;
	int control_port = gateways[me].port + kControlPortOffset;
	if (!control.Init(control_port)) return 1;
	std::thread(RunControlServer, &control, &gw).detach();

	if (gw.agent) gw.agent->Start();
	if (trace_user >= 0) std::thread(RunTrace, &gw, trace_user).detach();

	std::cout << "gateway " << my_id << " listening on port " << gateways[me].port
		<< " (control " << control_port << ") mode=" << mode << " N=" << n << " limit=" << limit;
	if (gw.limiter) std::cout << " local_limit=" << gw.limiter->GetLimit();
	if (mode == "central") std::cout << " central=" << gw.central.host << ":" << gw.central.port;
	if (mode == "gossip") std::cout << " gossip_ms=" << gossip_ms;
	if (gw.log) std::cout << " log=" << log_path;
	if (trace_user >= 0) std::cout << " trace_user=" << trace_user << " trace=" << trace_path;
	std::cout << std::endl;

	while (true) {
		std::unique_ptr<ServerSocket> client = server.Accept();
		if (!client) continue;
		std::thread t(HandleConnection, std::move(client), &gw);
		t.detach();	// the thread owns the socket and exits when the other side leaves
	}
	return 0;
}
