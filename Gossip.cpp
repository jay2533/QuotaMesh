// Gossip agent (see Gossip.h): initiator loop, responder side, batch
// marshalling, failure classification, and status reporting.

#include <chrono>
#include <errno.h>
#include <iostream>
#include <random>
#include <sstream>
#include <thread>

#include "Gossip.h"
#include "TimeUtil.h"

// Timeout for connect / send / recv on our outgoing peer connections.
// Much larger than a LAN round trip, much smaller than a window.
static const int kPeerTimeoutMs = 500;
// After a failed exchange, leave that peer alone this long.
static const long long kReconnectBackoffUs = 1000000;
// Sanity cap on entries per batch (1000 users x 2 windows is 2000).
static const int kMaxBatchEntries = 1 << 20;
// Header count value meaning "I am dropping you: your batch was discarded".
static const int kDiscarded = -1;

GossipAgent::Peer::Peer()
	: drop(false), delay_ms(0), last_failure_us(-kReconnectBackoffUs), connected(false),
	  watermark(0), exchanges_ok(0), exchanges_failed(0), rounds_dropped(0),
	  batches_sent(0), entries_sent(0), bytes_sent(0),
	  entries_received(0), entries_changed(0) {
	for (int r = 0; r < kNumFailReasons; r++) failures[r] = 0;
}

const char *GossipAgent::FailReasonName(int r) {
	static const char *names[kNumFailReasons] = {
		"backoff", "connect_refused", "connect_timeout", "connect_other",
		"send_error", "recv_timeout", "recv_closed", "recv_error", "bad_batch"
	};
	return (r >= 0 && r < kNumFailReasons) ? names[r] : "?";
}

int GossipAgent::ClassifyConnect(const Socket &s) {
	int e = s.LastError();
	if (e == ECONNREFUSED) return kFailConnectRefused;
	// SO_SNDTIMEO expiring during connect() gives EINPROGRESS.
	if (e == EINPROGRESS || e == ETIMEDOUT || e == EAGAIN || e == EWOULDBLOCK) return kFailConnectTimeout;
	return kFailConnectOther;
}

int GossipAgent::ClassifyRecv(const Socket &s) {
	int e = s.LastError();
	if (e == 0) return kFailRecvClosed;
	if (e == EAGAIN || e == EWOULDBLOCK) return kFailRecvTimeout;	// SO_RCVTIMEO expired
	return kFailRecvError;
}

void GossipAgent::RecordFailure(Peer &p, int reason) {
	p.exchanges_failed++;
	p.failures[reason]++;
}

GossipAgent::GossipAgent(CrdtStore *store, const std::vector<NodeInfo> &gateways,
		int my_index, int gossip_ms)
	: store_(store), n_((int) gateways.size()), my_index_(my_index),
	  my_id_(gateways[my_index].id), gossip_ms_(gossip_ms) {
	for (int i = 0; i < n_; i++) {
		peers_.push_back(std::unique_ptr<Peer>(new Peer()));
		peers_[i]->info = gateways[i];
		peers_[i]->index = i;
	}
}

void GossipAgent::Start() {
	std::thread t(&GossipAgent::Run, this);
	t.detach();
}

int GossipAgent::IndexOf(int node_id) {
	for (int i = 0; i < n_; i++) {
		if (i != my_index_ && peers_[i]->info.id == node_id) return i;
	}
	return -1;
}

// ---------------------------------------------------------------------------
// Watermarks
// ---------------------------------------------------------------------------

uint64_t GossipAgent::GetWatermark(Peer &p) {
	std::lock_guard<std::mutex> lock(p.wm_mtx);
	return p.watermark;
}

void GossipAgent::AdvanceWatermark(Peer &p, uint64_t v) {
	std::lock_guard<std::mutex> lock(p.wm_mtx);
	if (v > p.watermark) p.watermark = v;	// never move backwards
}

void GossipAgent::ResetWatermark(Peer &p) {
	std::lock_guard<std::mutex> lock(p.wm_mtx);
	p.watermark = 0;	// next batch to p carries everything we have
}

// ---------------------------------------------------------------------------
// Batches
// ---------------------------------------------------------------------------

bool GossipAgent::SendDeltas(Socket *s, Peer &p, bool discarded, uint64_t *snapshot_version) {
	std::vector<CrdtStore::Delta> deltas;
	// for_index = p.index: skip counters whose only news came from p itself.
	uint64_t v = store_->ChangedSince(GetWatermark(p), CurrentWindow() - 1, deltas, p.index);
	if (discarded) deltas.clear();

	GossipHeader h;
	h.Set(my_id_, n_, discarded ? kDiscarded : (int) deltas.size());
	GossipMessage m(n_);
	int size = h.Size() + (int) deltas.size() * m.Size();
	std::vector<char> buf(size);
	h.Marshal(&buf[0]);
	for (size_t i = 0; i < deltas.size(); i++) {
		m.Set(deltas[i].window, deltas[i].user, deltas[i].counter);
		m.Marshal(&buf[h.Size() + i * m.Size()]);
	}

	int d = p.delay_ms;
	if (d > 0) std::this_thread::sleep_for(std::chrono::milliseconds(d));

	if (!s->Send(&buf[0], size)) return false;	// MSG_NOSIGNAL: no SIGPIPE
	p.batches_sent++;
	p.entries_sent += (long long) deltas.size();
	p.bytes_sent += size;
	*snapshot_version = v;
	return true;
}

bool GossipAgent::RecvBatch(Socket *s, Peer &p, std::vector<GossipMessage> &out, bool *discarded,
		bool *bad) {
	out.clear();
	*discarded = false;
	*bad = false;
	GossipHeader h;
	char hbuf[64];
	if (!s->Recv(hbuf, h.Size())) return false;
	h.Unmarshal(hbuf);
	if (h.GetSenderId() != p.info.id || h.GetNumSlots() != n_) {
		std::cerr << "WARNING: bad gossip header from peer " << p.info.id << " (sender "
			<< h.GetSenderId() << ", N " << h.GetNumSlots() << "): configs differ?" << std::endl;
		*bad = true;
		return false;
	}
	if (h.GetCount() == kDiscarded) {
		*discarded = true;
		return true;
	}
	if (h.GetCount() < 0 || h.GetCount() > kMaxBatchEntries) {
		*bad = true;
		return false;
	}

	GossipMessage m(n_);
	std::vector<char> buf((size_t) h.GetCount() * m.Size() + 1);
	if (h.GetCount() > 0 && !s->Recv(&buf[0], h.GetCount() * m.Size())) return false;
	for (int i = 0; i < h.GetCount(); i++) {
		m.Unmarshal(&buf[(size_t) i * m.Size()]);
		out.push_back(m);
	}
	return true;
}

void GossipAgent::MergeBatch(Peer &p, const std::vector<GossipMessage> &batch) {
	long long oldest = CurrentWindow() - 1;
	long long changed = 0;
	for (size_t i = 0; i < batch.size(); i++) {
		// Older than the previous window: we no longer keep it, ignore.
		// (Newer windows are kept: the sender's clock may be slightly ahead.)
		if (batch[i].GetWindowId() < oldest) continue;
		if (store_->Merge(batch[i].GetUserId(), batch[i].GetWindowId(), batch[i].GetCounter(),
				p.index)) {
			changed++;
		}
	}
	p.entries_received += (long long) batch.size();
	p.entries_changed += changed;
}

// ---------------------------------------------------------------------------
// Initiator side (agent thread)
// ---------------------------------------------------------------------------

bool GossipAgent::Connect(Peer &p, int *reason) {
	std::unique_ptr<ClientSocket> s(new ClientSocket());
	if (!s->Init(p.info.ip, p.info.port, kPeerTimeoutMs)) {
		*reason = ClassifyConnect(*s);
		return false;
	}
	s->NagleOn(false);
	s->SetRecvTimeout(kPeerTimeoutMs);
	char buf[8];
	MarshalInt(buf, IDENTITY_PEER);
	MarshalInt(buf + IntSize(), my_id_);
	if (!s->Send(buf, 2 * IntSize())) {
		*reason = kFailSendError;
		return false;
	}
	p.sock = std::move(s);
	p.connected = true;
	ResetWatermark(p);	// new connection: assume the peer knows nothing
	return true;
}

void GossipAgent::ExchangeWith(Peer &p) {
	if (p.drop) {
		p.rounds_dropped++;
		return;
	}
	if (!p.sock) {
		if (MonoUs() - p.last_failure_us < kReconnectBackoffUs) {	// still backing off
			RecordFailure(p, kFailBackoff);
			return;
		}
		int reason = kFailConnectOther;
		if (!Connect(p, &reason)) {
			p.last_failure_us = MonoUs();
			RecordFailure(p, reason);
			return;
		}
	}

	uint64_t snapshot = 0;
	std::vector<GossipMessage> in;
	bool discarded = false, bad = false;
	int reason = kFailSendError;
	bool ok = SendDeltas(p.sock.get(), p, false, &snapshot);
	if (ok) {
		ok = RecvBatch(p.sock.get(), p, in, &discarded, &bad);
		if (!ok) reason = bad ? kFailBadBatch : ClassifyRecv(*p.sock);
	}
	if (ok) {
		if (discarded) {
			// The peer is dropping us: it threw our batch away, so don't
			// advance the watermark (we will resend after it undrops).
			p.rounds_dropped++;
		} else {
			MergeBatch(p, in);
			AdvanceWatermark(p, snapshot);
			p.exchanges_ok++;
		}
		return;
	}

	// Send or receive failed (peer dead, timeout, garbage): drop the
	// connection and back off. The watermark is left alone; Connect()
	// resets it anyway.
	p.sock.reset();
	p.connected = false;
	p.last_failure_us = MonoUs();
	RecordFailure(p, reason);
}

void GossipAgent::Run() {
	std::mt19937 rng((unsigned) (WallUs() + my_id_ * 7919));
	long long interval_us = (long long) gossip_ms_ * 1000;
	long long next = MonoUs();

	while (true) {
		// Fixed cadence; if we fell behind (slow exchange), don't burst.
		next += interval_us;
		long long now = MonoUs();
		if (next > now) {
			std::this_thread::sleep_for(std::chrono::microseconds(next - now));
		} else {
			next = now;
		}

		store_->GarbageCollect(CurrentWindow());
		if (n_ < 2) continue;	// single gateway: nobody to gossip with

		// Uniformly random peer other than myself.
		int k = (int) (rng() % (unsigned) (n_ - 1));
		int idx = (k >= my_index_) ? k + 1 : k;
		ExchangeWith(*peers_[idx]);
	}
}

// ---------------------------------------------------------------------------
// Responder side (one thread per incoming peer connection)
// ---------------------------------------------------------------------------

void GossipAgent::ServePeer(std::unique_ptr<ServerSocket> sock) {
	char buf[8];
	if (!sock->Recv(buf, IntSize())) return;
	int idx = IndexOf(UnmarshalInt(buf));
	if (idx < 0) {
		std::cerr << "WARNING: gossip connection from unknown node " << UnmarshalInt(buf) << std::endl;
		return;
	}
	Peer &p = *peers_[idx];
	ResetWatermark(p);	// new connection: the peer may have restarted

	std::vector<GossipMessage> in;
	bool discarded = false, bad = false;
	while (RecvBatch(sock.get(), p, in, &discarded, &bad)) {
		bool dropping = p.drop;
		if (!dropping && !discarded) MergeBatch(p, in);
		uint64_t snapshot = 0;
		if (!SendDeltas(sock.get(), p, dropping, &snapshot)) break;
		if (dropping) p.rounds_dropped++;
		else AdvanceWatermark(p, snapshot);
	}
	// Connection closed or broken; ~ServerSocket closes the fd.
}

// ---------------------------------------------------------------------------
// Fault injection and reporting
// ---------------------------------------------------------------------------

bool GossipAgent::SetDrop(int peer_id, bool drop) {
	int idx = IndexOf(peer_id);
	if (idx < 0) return false;
	peers_[idx]->drop = drop;
	return true;
}

bool GossipAgent::SetDelay(int peer_id, int ms) {
	int idx = IndexOf(peer_id);
	if (idx < 0 || ms < 0) return false;
	peers_[idx]->delay_ms = ms;
	return true;
}

std::string GossipAgent::Status() {
	std::ostringstream ss;
	ss << "gossip_ms=" << gossip_ms_ << " store_entries=" << store_->Size()
		<< " store_version=" << store_->Version() << "\n";
	for (int i = 0; i < n_; i++) {
		if (i == my_index_) continue;
		Peer &p = *peers_[i];
		ss << "peer " << p.info.id << " " << p.info.host << ":" << p.info.port
			<< " drop=" << (p.drop ? 1 : 0) << " delay_ms=" << p.delay_ms
			<< " connected=" << (p.connected ? 1 : 0)
			<< " ok=" << p.exchanges_ok << " failed=" << p.exchanges_failed
			<< " dropped=" << p.rounds_dropped
			<< " batches_sent=" << p.batches_sent << " entries_sent=" << p.entries_sent
			<< " bytes_sent=" << p.bytes_sent
			<< " entries_recv=" << p.entries_received << " entries_changed=" << p.entries_changed
			<< " watermark=" << GetWatermark(p);
		for (int r = 0; r < kNumFailReasons; r++) {
			if (p.failures[r] > 0) ss << " fail_" << FailReasonName(r) << "=" << p.failures[r];
		}
		ss << "\n";
	}
	return ss.str();
}

std::string GossipAgent::Summary() {
	long long ok = 0, failed = 0, dropped = 0, batches = 0, entries = 0, bytes = 0;
	long long reasons[kNumFailReasons] = {0};
	for (int i = 0; i < n_; i++) {
		if (i == my_index_) continue;
		Peer &p = *peers_[i];
		ok += p.exchanges_ok; failed += p.exchanges_failed; dropped += p.rounds_dropped;
		batches += p.batches_sent; entries += p.entries_sent; bytes += p.bytes_sent;
		for (int r = 0; r < kNumFailReasons; r++) reasons[r] += p.failures[r];
	}
	// Fixed formats: analyze.py parses these two lines.
	std::ostringstream ss;
	ss << "gossip: exchanges ok " << ok << ", failed " << failed << ", dropped " << dropped
		<< "; sent " << batches << " batches, " << entries << " counters, " << bytes << " bytes\n";
	ss << "gossip failures:";
	for (int r = 0; r < kNumFailReasons; r++) ss << " " << FailReasonName(r) << "=" << reasons[r];
	return ss.str();
}

void GossipAgent::ResetStats() {
	for (int i = 0; i < n_; i++) {
		Peer &p = *peers_[i];
		p.exchanges_ok = 0; p.exchanges_failed = 0; p.rounds_dropped = 0;
		p.batches_sent = 0; p.entries_sent = 0; p.bytes_sent = 0;
		p.entries_received = 0; p.entries_changed = 0;
		for (int r = 0; r < kNumFailReasons; r++) p.failures[r] = 0;
	}
}
