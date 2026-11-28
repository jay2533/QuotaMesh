#ifndef __MESSAGES_H__
#define __MESSAGES_H__

#include <string>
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