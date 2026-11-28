#ifndef __MESSAGES_H__
#define __MESSAGES_H__

#include <string>
#include "GCounter.h"
#define IDENTITY_CUSTOMER	1
#define IDENTITY_PFA		2

struct MapOp {
	int opcode;	
	int arg1;	// customer_id
	int arg2;	// order number
};

// request_type: 1 = robot order, 2 = record read
class CustomerRequest {
private:
	int customer_id;
	int order_number;
	int request_type;
public:
	CustomerRequest();
	void operator = (const CustomerRequest &req) {
		customer_id = req.customer_id;
		order_number = req.order_number;
		request_type = req.request_type;
	}
	void SetRequest(int cid, int order_num, int type);
	int GetCustomerId();
	int GetOrderNumber();
	int GetRequestType();
	int Size();
	void Marshal(char *buffer);
	void Unmarshal(char *buffer);
	bool IsValid();
	void Print();
};

class RobotInfo {
private:
	int customer_id;
	int order_number;
	int request_type;
	int engineer_id;
	int admin_id;
public:
	RobotInfo();
	void operator = (const RobotInfo &info) {
		customer_id = info.customer_id;
		order_number = info.order_number;
		request_type = info.request_type;
		engineer_id = info.engineer_id;
		admin_id = info.admin_id;
	}
	void SetInfo(int cid, int order_num, int type, int engid, int adminid);
	void CopyRequest(CustomerRequest req);
	void SetEngineerId(int id);
	void SetAdminId(int id);
	int GetCustomerId();
	int GetOrderNumber();
	int GetRequestType();
	int GetEngineerId();
	int GetAdminId();
	int Size();
	void Marshal(char *buffer);
	void Unmarshal(char *buffer);
	bool IsValid();
	void Print();
};

class CustomerRecord {
private:
	int customer_id;	// -1 if not found
	int last_order;		// -1 if not found
public:
	CustomerRecord();
	void operator = (const CustomerRecord &rec) {
		customer_id = rec.customer_id;
		last_order = rec.last_order;
	}
	void SetRecord(int cid, int last);
	int GetCustomerId();
	int GetLastOrder();
	int Size();
	void Marshal(char *buffer);
	void Unmarshal(char *buffer);
	bool IsValid();
	void Print();
};

class ReplicationRequest {
private:
	int factory_id;
	int committed_index;
	int last_index;
	MapOp op;
public:
	ReplicationRequest();
	void SetRequest(int fid, int committed, int last, MapOp mop);
	int GetFactoryId();
	int GetCommittedIndex();
	int GetLastIndex();
	MapOp GetOp();
	int Size();
	void Marshal(char *buffer);
	void Unmarshal(char *buffer);
	bool IsValid();
};

// ---------------------------------------------------------------------------
// QuotaMesh messages
// ---------------------------------------------------------------------------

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
	void Print();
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
	bool IsValid();
	void Print();
};

#endif