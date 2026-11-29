// Marshalling for the messages in Messages.h. Every field goes on the wire
// as a 32-bit int in network byte order (htonl / ntohl), as in PA3.

#include <cstring>
#include <stdint.h>
#include <vector>
#include <arpa/inet.h>
#include "Messages.h"

static void PutInts(char *buffer, const int *vals, int n) {
	for (int i = 0; i < n; i++) {
		int net = htonl(vals[i]);
		memcpy(buffer + i * sizeof(int), &net, sizeof(int));
	}
}
static void GetInts(const char *buffer, int *vals, int n) {
	for (int i = 0; i < n; i++) {
		int net;
		memcpy(&net, buffer + i * sizeof(int), sizeof(int));
		vals[i] = ntohl(net);
	}
}

// ---------------------------------------------------------------------------
// Client checks
// ---------------------------------------------------------------------------

CheckRequest::CheckRequest() : user_id(-1), request_id(-1) {}
void CheckRequest::SetRequest(int uid, int rid) { user_id = uid; request_id = rid; }
int CheckRequest::GetUserId() { return user_id; }
int CheckRequest::GetRequestId() { return request_id; }
int CheckRequest::Size() { return 2 * sizeof(int); }
void CheckRequest::Marshal(char *buffer) {
	int v[2] = {user_id, request_id};
	PutInts(buffer, v, 2);
}
void CheckRequest::Unmarshal(char *buffer) {
	int v[2]; GetInts(buffer, v, 2);
	user_id = v[0]; request_id = v[1];
}
bool CheckRequest::IsValid() { return user_id != -1; }

CheckResponse::CheckResponse() : request_id(-1), allowed(0) {}
void CheckResponse::SetResponse(int rid, int allow) { request_id = rid; allowed = allow; }
int CheckResponse::GetRequestId() { return request_id; }
int CheckResponse::GetAllowed() { return allowed; }
int CheckResponse::Size() { return 2 * sizeof(int); }
void CheckResponse::Marshal(char *buffer) {
	int v[2] = {request_id, allowed};
	PutInts(buffer, v, 2);
}
void CheckResponse::Unmarshal(char *buffer) {
	int v[2]; GetInts(buffer, v, 2);
	request_id = v[0]; allowed = v[1];
}

// ---------------------------------------------------------------------------
// Connection identification
// ---------------------------------------------------------------------------

int IntSize() { return sizeof(int); }
void MarshalInt(char *buffer, int value) { PutInts(buffer, &value, 1); }
int UnmarshalInt(const char *buffer) { int v; GetInts(buffer, &v, 1); return v; }

// ---------------------------------------------------------------------------
// Gossip
// ---------------------------------------------------------------------------

GossipHeader::GossipHeader() : sender_id(-1), num_slots(0), count(0) {}
void GossipHeader::Set(int sender, int slots, int cnt) {
	sender_id = sender; num_slots = slots; count = cnt;
}
int GossipHeader::GetSenderId() { return sender_id; }
int GossipHeader::GetNumSlots() { return num_slots; }
int GossipHeader::GetCount() { return count; }
int GossipHeader::Size() { return 3 * sizeof(int); }
void GossipHeader::Marshal(char *buffer) {
	int v[3] = {sender_id, num_slots, count};
	PutInts(buffer, v, 3);
}
void GossipHeader::Unmarshal(char *buffer) {
	int v[3]; GetInts(buffer, v, 3);
	sender_id = v[0]; num_slots = v[1]; count = v[2];
}

void GossipMessage::Set(long long window, int user, const GCounter &c) {
	window_id = window; user_id = user; counter = c;
}
int GossipMessage::Size() { return (3 + counter.Size()) * sizeof(int); }
void GossipMessage::Marshal(char *buffer) {
	int n = counter.Size();
	std::vector<int> v(3 + n);
	v[0] = (int) (uint32_t) ((unsigned long long) window_id >> 32);	// high half
	v[1] = (int) (uint32_t) ((unsigned long long) window_id & 0xffffffffULL);	// low half
	v[2] = user_id;
	for (int i = 0; i < n; i++) v[3 + i] = (int) counter.Get(i);
	PutInts(buffer, &v[0], 3 + n);
}
void GossipMessage::Unmarshal(char *buffer) {
	int n = counter.Size();
	std::vector<int> v(3 + n);
	GetInts(buffer, &v[0], 3 + n);
	window_id = (long long) (((unsigned long long) (uint32_t) v[0] << 32)
		| (unsigned long long) (uint32_t) v[1]);
	user_id = v[2];
	for (int i = 0; i < n; i++) counter.Set(i, (uint32_t) v[3 + i]);
}
