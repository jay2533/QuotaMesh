#include <cstring>
#include <iostream>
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

CustomerRequest::CustomerRequest() : customer_id(-1), order_number(-1), request_type(-1) {}
void CustomerRequest::SetRequest(int id, int number, int type) {
	customer_id = id; order_number = number; request_type = type;
}
int CustomerRequest::GetCustomerId() { return customer_id; }
int CustomerRequest::GetOrderNumber() { return order_number; }
int CustomerRequest::GetRequestType() { return request_type; }
int CustomerRequest::Size() { return 3 * sizeof(int); }
void CustomerRequest::Marshal(char *buffer) {
	int v[3] = {customer_id, order_number, request_type};
	PutInts(buffer, v, 3);
}
void CustomerRequest::Unmarshal(char *buffer) {
	int v[3]; GetInts(buffer, v, 3);
	customer_id = v[0]; order_number = v[1]; request_type = v[2];
}
bool CustomerRequest::IsValid() { return customer_id != -1; }
void CustomerRequest::Print() {
	std::cout << "id " << customer_id << " num " << order_number
		<< " type " << request_type << std::endl;
}

RobotInfo::RobotInfo() : customer_id(-1), order_number(-1), request_type(-1),
	engineer_id(-1), admin_id(-1) {}
void RobotInfo::SetInfo(int id, int number, int type, int engid, int adminid) {
	customer_id = id; order_number = number; request_type = type;
	engineer_id = engid; admin_id = adminid;
}
void RobotInfo::CopyRequest(CustomerRequest req) {
	customer_id = req.GetCustomerId();
	order_number = req.GetOrderNumber();
	request_type = req.GetRequestType();
}
void RobotInfo::SetEngineerId(int id) { engineer_id = id; }
void RobotInfo::SetAdminId(int id) { admin_id = id; }
int RobotInfo::GetCustomerId() { return customer_id; }
int RobotInfo::GetOrderNumber() { return order_number; }
int RobotInfo::GetRequestType() { return request_type; }
int RobotInfo::GetEngineerId() { return engineer_id; }
int RobotInfo::GetAdminId() { return admin_id; }
int RobotInfo::Size() { return 5 * sizeof(int); }
void RobotInfo::Marshal(char *buffer) {
	int v[5] = {customer_id, order_number, request_type, engineer_id, admin_id};
	PutInts(buffer, v, 5);
}
void RobotInfo::Unmarshal(char *buffer) {
	int v[5]; GetInts(buffer, v, 5);
	customer_id = v[0]; order_number = v[1]; request_type = v[2];
	engineer_id = v[3]; admin_id = v[4];
}
bool RobotInfo::IsValid() { return customer_id != -1; }
void RobotInfo::Print() {
	std::cout << "id " << customer_id << " num " << order_number
		<< " type " << request_type << " engid " << engineer_id
		<< " adminid " << admin_id << std::endl;
}

CustomerRecord::CustomerRecord() : customer_id(-1), last_order(-1) {}
void CustomerRecord::SetRecord(int cid, int last) { customer_id = cid; last_order = last; }
int CustomerRecord::GetCustomerId() { return customer_id; }
int CustomerRecord::GetLastOrder() { return last_order; }
int CustomerRecord::Size() { return 2 * sizeof(int); }
void CustomerRecord::Marshal(char *buffer) {
	int v[2] = {customer_id, last_order};
	PutInts(buffer, v, 2);
}
void CustomerRecord::Unmarshal(char *buffer) {
	int v[2]; GetInts(buffer, v, 2);
	customer_id = v[0]; last_order = v[1];
}
bool CustomerRecord::IsValid() { return customer_id != -1; }
void CustomerRecord::Print() {
	std::cout << customer_id << "\t" << last_order << std::endl;
}

ReplicationRequest::ReplicationRequest() : factory_id(-1), committed_index(-1), last_index(-1) {
	op.opcode = -1; op.arg1 = -1; op.arg2 = -1;
}
void ReplicationRequest::SetRequest(int fid, int committed, int last, MapOp mop) {
	factory_id = fid; committed_index = committed; last_index = last; op = mop;
}
int ReplicationRequest::GetFactoryId() { return factory_id; }
int ReplicationRequest::GetCommittedIndex() { return committed_index; }
int ReplicationRequest::GetLastIndex() { return last_index; }
MapOp ReplicationRequest::GetOp() { return op; }
int ReplicationRequest::Size() { return 6 * sizeof(int); }
void ReplicationRequest::Marshal(char *buffer) {
	int v[6] = {factory_id, committed_index, last_index, op.opcode, op.arg1, op.arg2};
	PutInts(buffer, v, 6);
}
void ReplicationRequest::Unmarshal(char *buffer) {
	int v[6]; GetInts(buffer, v, 6);
	factory_id = v[0]; committed_index = v[1]; last_index = v[2];
	op.opcode = v[3]; op.arg1 = v[4]; op.arg2 = v[5];
}
bool ReplicationRequest::IsValid() { return factory_id != -1; }
// ---------------------------------------------------------------------------
// QuotaMesh messages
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
void CheckRequest::Print() {
	std::cout << "user " << user_id << " req " << request_id << std::endl;
}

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
bool CheckResponse::IsValid() { return request_id != -1; }
void CheckResponse::Print() {
	std::cout << "req " << request_id << " allowed " << allowed << std::endl;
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
