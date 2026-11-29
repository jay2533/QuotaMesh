// QuotaMesh load generator.
//
//   ./loadgen <config_file> <num_users> <rate_per_user> <duration_sec> <pattern> <out_csv> [limit]
//             [--workers W] [--no-csv] [--failover]
//
//   --no-csv:   don't write out_csv (throughput runs: millions of rows); the
//               summary still reports counts, rate and latency percentiles.
//   --failover: when a worker's connection to a gateway breaks, that gateway
//               is dead for that worker; requests that would have gone to it
//               (including the one that hit the break) go to the remaining
//               live gateways, round-robin, instead of becoming errors. The
//               CSV records the gateway that actually answered. Without it,
//               requests to a dead gateway are recorded as errors (-1).
//
// pattern:
//   uniform - every user sends rate_per_user req/s; each request goes to a
//             random gateway.
//   skewed  - user 0 sends 3 * limit req/s spread round-robin over all
//             gateways; every other user behaves as in "uniform".
//   hot     - user 0 sends 3 * limit req/s, all to the FIRST gateway in the
//             config; every other user behaves as in "uniform".
//   [limit] defaults to 100 and must match the gateways' limit.
//
// Design:
//   - A fixed pool of worker threads (at most W, default 32). Users are assigned
//     round-robin to workers; in skewed mode user 0 gets a worker of its own.
//   - Each worker opens one TCP connection to every gateway and sends its
//     requests evenly spaced in time, cycling through its users, so each user
//     gets exactly rate_per_user req/s.
//   - Requests are synchronous (send, wait for reply), so latency is simply
//     the time between the two. If replies are slower than the send interval
//     the worker falls behind; the summary reports achieved vs target rate.
//   - Results are buffered in memory and written once at the end, so file I/O
//     never adds to measured latency.

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "ClientSocket.h"
#include "Config.h"
#include "Messages.h"
#include "TimeUtil.h"

// Each worker is synchronous, so its max rate is 1 / latency. 32 workers at
// ~312 req/s each covers 10k req/s even if latency approaches 3 ms (central
// mode adds a second network hop). Throughput tests raise it with --workers.
static const int kDefaultWorkers = 32;

struct Record {
	long long timestamp_ms;	// wall clock when the request was sent
	int gateway_id;
	int user_id;
	int allowed;			// 1 allowed, 0 rejected, -1 error (connection lost)
	long long latency_us;
};

struct Worker {
	int index;
	std::vector<int> users;		// users this worker sends for
	double rate_per_user;		// req/s for each of those users
	bool round_robin;			// true: cycle gateways; false: random gateway
	int fixed_gateway;			// >= 0: always this gateway index (overrides the above)
	std::vector<Record> records;
	long long failed_over;		// answered by a different gateway than chosen (--failover)
};

// Next live gateway after *rr, round-robin; updates *rr. -1 if none is alive.
static int NextAlive(const std::vector<bool> &alive, int *rr) {
	int num_gw = (int) alive.size();
	for (int i = 1; i <= num_gw; i++) {
		int c = (*rr + i) % num_gw;
		if (alive[c]) {
			*rr = c;
			return c;
		}
	}
	return -1;
}

static void RunWorker(Worker *w, const std::vector<NodeInfo> *gateways,
		long long start_us, long long end_us, int num_workers, bool failover) {
	const std::vector<NodeInfo> &gw = *gateways;
	int num_gw = (int) gw.size();

	// One connection per gateway, reused for all requests (no per-request
	// TCP handshake in the measured latency).
	std::vector<std::unique_ptr<ClientSocket> > socks(num_gw);
	for (int g = 0; g < num_gw; g++) {
		socks[g].reset(new ClientSocket());
		if (!socks[g]->Init(gw[g].ip, gw[g].port)) {
			std::cerr << "ERROR: worker " << w->index << " cannot connect to gateway "
				<< gw[g].id << " at " << gw[g].host << ":" << gw[g].port << std::endl;
			exit(1);
		}
		socks[g]->NagleOn(false);
		// Tell the gateway this is a client connection (peers send 2).
		char id_buf[8];
		MarshalInt(id_buf, IDENTITY_CLIENT);
		if (!socks[g]->Send(id_buf, IntSize())) {
			std::cerr << "ERROR: cannot talk to gateway " << gw[g].id << std::endl;
			exit(1);
		}
	}
	std::vector<bool> alive(num_gw, true);
	int rr = w->index % num_gw;	// failover round-robin position (spread workers out)

	std::mt19937 rng(12345 + w->index);	// fixed seed per worker: repeatable runs
	std::uniform_int_distribution<int> pick_gw(0, num_gw - 1);

	int k = (int) w->users.size();
	double interval_us = 1e6 / (k * w->rate_per_user);
	// Offset each worker a little so they don't all fire at the same instant.
	double offset_us = interval_us * w->index / num_workers;

	CheckRequest req;
	CheckResponse resp;
	char buf[64];

	for (long long n = 0; ; n++) {
		long long send_at = start_us + (long long) (offset_us + n * interval_us);
		if (send_at >= end_us) break;
		long long now = MonoUs();
		if (send_at > now) {
			std::this_thread::sleep_for(std::chrono::microseconds(send_at - now));
		}

		int user = w->users[n % k];
		int g;
		if (w->fixed_gateway >= 0) g = w->fixed_gateway;
		else if (w->round_robin) g = (int) (n % num_gw);
		else g = pick_gw(rng);

		Record r;
		r.timestamp_ms = WallMs();
		r.user_id = user;
		r.allowed = -1;

		long long t0 = MonoUs();
		bool moved = false;
		// At most one attempt per gateway: without --failover only the first.
		for (int attempt = 0; attempt < num_gw; attempt++) {
			if (!alive[g]) {
				if (!failover) break;
				int next = NextAlive(alive, &rr);
				if (next < 0) break;	// every gateway is dead: error
				g = next;
				moved = true;
			}
			req.SetRequest(user, (int) n);
			req.Marshal(buf);
			if (socks[g]->Send(buf, req.Size()) && socks[g]->Recv(buf, resp.Size())) {
				resp.Unmarshal(buf);
				if (resp.GetRequestId() == (int) n) r.allowed = resp.GetAllowed();
				break;
			}
			alive[g] = false;	// Socket closes itself on failure; stop using it
			std::cerr << "WARNING: lost connection to gateway " << gw[g].id << std::endl;
			if (!failover) break;
		}
		r.gateway_id = gw[g].id;	// the gateway that answered (or failed last)
		if (moved && r.allowed != -1) w->failed_over++;
		r.latency_us = MonoUs() - t0;
		w->records.push_back(r);
	}
}

static bool ByTime(const Record &a, const Record &b) {
	return a.timestamp_ms < b.timestamp_ms;
}

int main(int argc, char *argv[]) {
	if (argc < 7) {
		std::cerr << "usage: " << argv[0] << " <config_file> <num_users> <rate_per_user>"
			" <duration_sec> <pattern> <out_csv> [limit] [--workers W] [--no-csv] [--failover]" << std::endl;
		std::cerr << "  pattern: uniform | skewed | hot   (limit used by skewed/hot, default 100)" << std::endl;
		return 1;
	}
	std::string config_file = argv[1];
	int num_users = atoi(argv[2]);
	double rate = atof(argv[3]);
	int duration = atoi(argv[4]);
	std::string pattern = argv[5];
	std::string out_csv = argv[6];
	int limit = 100;
	int max_workers = kDefaultWorkers;
	bool write_csv = true;
	bool failover = false;
	for (int i = 7; i < argc; i++) {
		std::string a = argv[i];
		if (a == "--workers" && i + 1 < argc) max_workers = atoi(argv[++i]);
		else if (a == "--no-csv") write_csv = false;
		else if (a == "--failover") failover = true;
		else if (a.compare(0, 2, "--") != 0 && i == 7) limit = atoi(argv[i]);
		else { std::cerr << "ERROR: bad argument '" << a << "'" << std::endl; return 1; }
	}
	if (max_workers <= 0) {
		std::cerr << "ERROR: --workers must be > 0" << std::endl;
		return 1;
	}

	if (num_users <= 0 || rate <= 0 || duration <= 0 || limit <= 0) {
		std::cerr << "ERROR: num_users, rate_per_user, duration_sec, limit must be > 0" << std::endl;
		return 1;
	}
	if (pattern != "uniform" && pattern != "skewed" && pattern != "hot") {
		std::cerr << "ERROR: unknown pattern '" << pattern << "'" << std::endl;
		return 1;
	}

	std::vector<NodeInfo> nodes;
	if (!LoadConfig(config_file, nodes)) return 1;
	std::vector<NodeInfo> gateways = GatewayNodes(nodes);	// never the central entry
	if (gateways.empty()) {
		std::cerr << "ERROR: no gateway entries in " << config_file << std::endl;
		return 1;
	}

	// Build the workers.
	std::vector<Worker> workers;
	int first_normal_user = 0;
	bool has_hot_user = (pattern == "skewed" || pattern == "hot");
	if (has_hot_user) {
		Worker hot;
		hot.users.push_back(0);
		hot.rate_per_user = 3.0 * limit;
		hot.round_robin = true;		// skewed: spread across all gateways
		hot.fixed_gateway = (pattern == "hot") ? 0 : -1;	// hot: first gateway only
		workers.push_back(hot);
		first_normal_user = 1;
	}
	int num_normal = num_users - first_normal_user;
	int normal_workers = std::min(max_workers, num_normal);
	for (int i = 0; i < normal_workers; i++) {
		Worker w;
		w.rate_per_user = rate;
		w.round_robin = false;
		w.fixed_gateway = -1;
		workers.push_back(w);
	}
	for (int u = first_normal_user; u < num_users; u++) {
		int slot = (has_hot_user ? 1 : 0) + (u - first_normal_user) % normal_workers;
		workers[slot].users.push_back(u);
	}
	for (size_t i = 0; i < workers.size(); i++) {
		workers[i].index = (int) i;
		workers[i].failed_over = 0;
		workers[i].records.reserve((size_t) (workers[i].users.size() *
			workers[i].rate_per_user * duration) + 16);
	}

	std::cout << "loadgen: " << gateways.size() << " gateways, " << num_users << " users, "
		<< rate << " req/s/user, " << duration << " s, pattern=" << pattern
		<< ", " << workers.size() << " worker threads" << (failover ? ", failover on" : "") << std::endl;

	// Start a little in the future so all workers finish connecting first.
	long long start_us = MonoUs() + 200000;
	long long end_us = start_us + (long long) duration * 1000000;
	std::vector<std::thread> threads;
	for (size_t i = 0; i < workers.size(); i++) {
		threads.push_back(std::thread(RunWorker, &workers[i], &gateways,
			start_us, end_us, (int) workers.size(), failover));
	}
	for (size_t i = 0; i < threads.size(); i++) threads[i].join();

	// Merge, sort by time, write CSV.
	std::vector<Record> all;
	for (size_t i = 0; i < workers.size(); i++) {
		all.insert(all.end(), workers[i].records.begin(), workers[i].records.end());
	}
	std::sort(all.begin(), all.end(), ByTime);

	long long allowed = 0, rejected = 0, errors = 0, failed_over = 0;
	for (size_t i = 0; i < workers.size(); i++) failed_over += workers[i].failed_over;
	std::vector<long long> latencies;	// of answered requests only
	latencies.reserve(all.size());
	for (size_t i = 0; i < all.size(); i++) {
		const Record &r = all[i];
		if (r.allowed == 1) allowed++;
		else if (r.allowed == 0) rejected++;
		else errors++;
		if (r.allowed != -1) latencies.push_back(r.latency_us);
	}
	std::sort(latencies.begin(), latencies.end());

	if (write_csv) {
		std::ofstream out(out_csv.c_str());
		if (!out) {
			std::cerr << "ERROR: cannot write " << out_csv << std::endl;
			return 1;
		}
		out << "timestamp_ms,gateway_id,user_id,allowed,latency_us\n";
		for (size_t i = 0; i < all.size(); i++) {
			const Record &r = all[i];
			out << r.timestamp_ms << ',' << r.gateway_id << ',' << r.user_id << ','
				<< r.allowed << ',' << r.latency_us << '\n';
		}
	}

	double target = rate * num_normal + (has_hot_user ? 3.0 * limit : 0.0);
	std::cout << "sent " << all.size() << " requests (" << all.size() / (double) duration
		<< " req/s, target " << target << ")" << std::endl;
	std::cout << "allowed " << allowed << ", rejected " << rejected
		<< ", errors " << errors << std::endl;
	if (failover) {
		std::cout << "failed_over " << failed_over
			<< " (answered by another gateway after the chosen one died)" << std::endl;
	}
	if (!latencies.empty()) {
		std::cout << "latency_us p50 " << latencies[latencies.size() / 2]
			<< " p99 " << latencies[(size_t) (latencies.size() * 0.99)]
			<< " max " << latencies.back() << std::endl;
	}
	// Printed last: the experiment scripts wait for this line.
	std::cout << "wrote " << (write_csv ? out_csv : std::string("(no csv)")) << std::endl;
	return 0;
}
