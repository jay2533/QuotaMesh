// QuotaMesh gateway node.
//
//   ./gateway <config_file> <my_id> <mode> <limit>
//
// Listens on the port given for <my_id> in the config. Each client connection
// gets its own thread (same model as PA3). A client sends CheckRequest
// messages back-to-back on one connection and gets one CheckResponse each.
//
// Modes:
//   local   - each gateway enforces limit / N on its own (N = nodes in config)
//   central - (later step)
//   gossip  - (later step)

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "Config.h"
#include "LocalLimiter.h"
#include "Messages.h"
#include "ServerSocket.h"

static void ServeClient(std::unique_ptr<ServerSocket> sock, LocalLimiter *limiter) {
	CheckRequest req;
	CheckResponse resp;
	char in_buf[64];
	char out_buf[64];

	// Loop until the client closes the connection (Recv returns 0).
	while (sock->Recv(in_buf, req.Size())) {
		req.Unmarshal(in_buf);
		bool allowed = limiter->TryAcquire(req.GetUserId());
		resp.SetResponse(req.GetRequestId(), allowed ? 1 : 0);
		resp.Marshal(out_buf);
		if (!sock->Send(out_buf, resp.Size())) break;
	}
}

int main(int argc, char *argv[]) {
	if (argc != 5) {
		std::cerr << "usage: " << argv[0] << " <config_file> <my_id> <mode> <limit>" << std::endl;
		std::cerr << "  mode: local | central | gossip" << std::endl;
		return 1;
	}
	std::string config_file = argv[1];
	int my_id = atoi(argv[2]);
	std::string mode = argv[3];
	int limit = atoi(argv[4]);

	std::vector<NodeInfo> nodes;
	if (!LoadConfig(config_file, nodes)) return 1;
	int me = FindNode(nodes, my_id);
	if (me < 0) {
		std::cerr << "ERROR: id " << my_id << " not in " << config_file << std::endl;
		return 1;
	}
	if (limit <= 0) {
		std::cerr << "ERROR: limit must be > 0" << std::endl;
		return 1;
	}
	if (mode != "local") {
		std::cerr << "ERROR: mode '" << mode << "' not implemented yet (only 'local')" << std::endl;
		return 1;
	}

	// Local mode: split the global limit evenly. Integer division rounds down,
	// so the cluster never admits more than limit in total.
	int n = (int) nodes.size();
	int local_limit = limit / n;
	if (local_limit == 0) {
		std::cerr << "WARNING: limit " << limit << " < N " << n
			<< ", local mode will reject everything" << std::endl;
	}
	LocalLimiter limiter(local_limit);

	ServerSocket server;
	if (!server.Init(nodes[me].port)) return 1;
	// Turn off Nagle: our messages are tiny request/response pairs, and
	// Nagle + delayed ACK can add tens of ms per request. Accepted sockets
	// inherit this setting (see ServerSocket::Accept).
	server.NagleOn(false);

	std::cout << "gateway " << my_id << " listening on port " << nodes[me].port
		<< " mode=" << mode << " N=" << n << " limit=" << limit
		<< " local_limit=" << local_limit << std::endl;

	while (true) {
		std::unique_ptr<ServerSocket> client = server.Accept();
		if (!client) continue;
		std::thread t(ServeClient, std::move(client), &limiter);
		t.detach();	// the thread owns the socket and exits when the client leaves
	}
	return 0;
}
