// Gossip agent: background push-pull anti-entropy between gateways, plus
// fault injection (drop / delay) and gossip statistics.

#ifndef __GOSSIP_H__
#define __GOSSIP_H__

#include <stdint.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "ClientSocket.h"
#include "Config.h"
#include "CrdtStore.h"
#include "Messages.h"
#include "ServerSocket.h"

// Anti-entropy gossip between gateways.
//
// Every gossip_ms, the agent thread picks one random peer and does a
// push-pull exchange over a persistent TCP connection:
//     me   -> peer : my counters changed since I last synced with that peer
//     peer -> me   : its counters changed since it last synced with me
// and each side merges what it receives (G-Counter merge = element-wise max).
// Only the current and previous window are sent.
//
// Delta tracking: per peer we keep a "watermark" = the CrdtStore version we
// had when we last completed an exchange with it. Only counters with a newer
// version are sent. The watermark only moves forward after a successful
// exchange, and is reset to 0 whenever a new connection to/from that peer is
// set up (the peer may have restarted with an empty store).
//
// The same peer can also be the initiator: it connects to our port, and
// ServePeer() handles that connection on its own thread.
//
// Failure handling: every peer socket has connect/send/recv timeouts, and a
// failed peer is not retried for kReconnectBackoffUs. The request path never
// waits on gossip, so a dead peer can only make counts staler, never block
// or crash the gateway.
//
// Fault injection (set through the control port):
//   drop  - we send nothing to that peer and discard everything from it
//           (we still answer its exchanges with an empty batch, so it is not
//           left waiting for a timeout)
//   delay - sleep that long before every batch we send to that peer
class GossipAgent {
public:
	GossipAgent(CrdtStore *store, const std::vector<NodeInfo> &gateways,
		int my_index, int gossip_ms);

	void Start();	// launches the background thread

	// Responder side: handle a connection from a peer that already sent
	// IDENTITY_PEER. Runs until the connection breaks.
	void ServePeer(std::unique_ptr<ServerSocket> sock);

	// Fault injection. peer_id is the node id from the config.
	// Return false if peer_id is not another gateway.
	bool SetDrop(int peer_id, bool drop);
	bool SetDelay(int peer_id, int ms);

	std::string Status();	// one line per peer, for the "status" command
	std::string Summary();	// totals, printed at shutdown
	void ResetStats();		// zero all counters (not watermarks or faults)

	// Why an exchange we started failed.
	enum FailReason {
		kFailBackoff = 0,		// skipped: peer failed < 1 s ago
		kFailConnectRefused,	// connect(): nothing listening (peer process dead)
		kFailConnectTimeout,	// connect(): no answer within the timeout (host down / partitioned)
		kFailConnectOther,		// connect(): other error (e.g. host unreachable)
		kFailSendError,			// send failed or timed out
		kFailRecvTimeout,		// no reply within the timeout
		kFailRecvClosed,		// peer closed the connection
		kFailRecvError,			// other recv error (e.g. connection reset)
		kFailBadBatch,			// reply was malformed (configs differ?)
		kNumFailReasons
	};
	static const char *FailReasonName(int r);

private:
	struct Peer {
		NodeInfo info;
		int index;			// gateway index = G-Counter slot
		std::atomic<bool> drop;
		std::atomic<int> delay_ms;

		// Outgoing connection: only touched by the agent thread.
		std::unique_ptr<ClientSocket> sock;
		long long last_failure_us;
		std::atomic<bool> connected;

		// Delta tracking (shared by the agent thread and ServePeer threads).
		std::mutex wm_mtx;
		uint64_t watermark;

		// Stats.
		std::atomic<long long> exchanges_ok, exchanges_failed, rounds_dropped;
		std::atomic<long long> batches_sent, entries_sent, bytes_sent;
		std::atomic<long long> entries_received, entries_changed;
		std::atomic<long long> failures[kNumFailReasons];

		Peer();
	};

	CrdtStore *store_;
	int n_;				// number of gateways (slots per counter)
	int my_index_;
	int my_id_;
	int gossip_ms_;
	std::vector<std::unique_ptr<Peer> > peers_;	// indexed by gateway index; [my_index_] unused

	int IndexOf(int node_id);
	uint64_t GetWatermark(Peer &p);
	void AdvanceWatermark(Peer &p, uint64_t v);
	void ResetWatermark(Peer &p);

	// Snapshot my deltas for p and send them as one batch. If discarded is
	// true, send no counters and tell p its batch was thrown away (drop).
	// Returns false on a send error. *snapshot_version is set on success.
	bool SendDeltas(Socket *s, Peer &p, bool discarded, uint64_t *snapshot_version);
	// Classify the error of a failed Init / Recv on s.
	static int ClassifyConnect(const Socket &s);
	static int ClassifyRecv(const Socket &s);
	// Receive one batch from p into out. *discarded = p told us it threw our
	// batch away. Returns false on error / bad batch.
	// *bad = the batch was malformed (vs. a socket error).
	bool RecvBatch(Socket *s, Peer &p, std::vector<GossipMessage> &out, bool *discarded,
		bool *bad);
	void MergeBatch(Peer &p, const std::vector<GossipMessage> &batch);

	void Run();
	void ExchangeWith(Peer &p);
	bool Connect(Peer &p, int *reason);
	void RecordFailure(Peer &p, int reason);
};

#endif
