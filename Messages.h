// Wire messages for QuotaMesh, marshalled in network byte order (the PA3
// style: every field is a 32-bit int, converted with htonl/ntohl).
//
//   CheckRequest / CheckResponse   client <-> gateway, and gateway <-> central
//   identity int                   first int on every connection to a gateway
//   GossipHeader + GossipMessage   gateway <-> gateway anti-entropy batches

#ifndef __MESSAGES_H__
#define __MESSAGES_H__

#include "GCounter.h"

// Client -> gateway: "may user_id make one request now?"
// request_id is chosen by the client and echoed back in the response.
class CheckRequest {
private:
	int user_id;
	int request_id;
public:
	CheckRequest();
	void SetRequest(int uid, int rid);
	int GetUserId();
	int GetRequestId();
	int Size();
	void Marshal(char *buffer);
	void Unmarshal(char *buffer);
	bool IsValid();
};

// Gateway -> client: the decision for one CheckRequest.
class CheckResponse {
private:
	int request_id;
	int allowed;	// 1 = allowed, 0 = rejected
public:
	CheckResponse();
	void SetResponse(int rid, int allow);
	int GetRequestId();
	int GetAllowed();
	int Size();
	void Marshal(char *buffer);
	void Unmarshal(char *buffer);
};

// ---------------------------------------------------------------------------
// Connection identification (first int sent on a connection to a gateway)
// ---------------------------------------------------------------------------
#define IDENTITY_CLIENT	1	// load generator / client: CheckRequests follow
#define IDENTITY_PEER	2	// another gateway: its node id, then gossip batches

// One int in network byte order (identity, node id).
int IntSize();
void MarshalInt(char *buffer, int value);
int UnmarshalInt(const char *buffer);

// ---------------------------------------------------------------------------
// Gossip
//
// One gossip batch on the wire = GossipHeader + count x GossipMessage.
// ---------------------------------------------------------------------------
class GossipHeader {
private:
	int sender_id;	// node id of the gateway that sent this batch
	int num_slots;	// N; receiver rejects a batch whose N differs from its own
	int count;		// number of GossipMessages that follow
public:
	GossipHeader();
	void Set(int sender, int slots, int cnt);
	int GetSenderId();
	int GetNumSlots();
	int GetCount();
	int Size();
	void Marshal(char *buffer);
	void Unmarshal(char *buffer);
};

// One G-Counter: (window_id, user_id, N slot values).
// window_id is sent as 64 bits (two 32-bit halves): seconds since 1970
// stops fitting in a signed 32-bit int in 2038.
class GossipMessage {
private:
	long long window_id;
	int user_id;
	GCounter counter;
public:
	GossipMessage() : window_id(-1), user_id(-1) {}
	explicit GossipMessage(int n) : window_id(-1), user_id(-1), counter(n) {}
	void Set(long long window, int user, const GCounter &c);
	long long GetWindowId() const { return window_id; }
	int GetUserId() const { return user_id; }
	const GCounter &GetCounter() const { return counter; }
	int Size();							// 12 + 4 * N bytes
	void Marshal(char *buffer);
	void Unmarshal(char *buffer);		// counter must already have N slots
};

#endif
