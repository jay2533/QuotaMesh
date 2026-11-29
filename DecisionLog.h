// In-memory log of rate-limit decisions, written to CSV at shutdown.

#ifndef __DECISIONLOG_H__
#define __DECISIONLOG_H__

#include <mutex>
#include <string>
#include <vector>

// In-memory log of rate-limit decisions, written to CSV once at shutdown.
// Buffering keeps file I/O off the request path, so it never shows up in
// measured latency. (~32 bytes per entry: 1M decisions is ~32 MB.)
//
// CSV columns: timestamp_ms,node_id,user_id,allowed,latency_us
//   allowed: 1 = allowed, 0 = rejected, -1 = rejected because of an error
//            (e.g. central server unreachable)
class DecisionLog {
private:
	struct Entry {
		long long timestamp_ms;
		int user_id;
		int allowed;
		long long latency_us;
	};
	int node_id_;
	std::vector<Entry> entries_;
	std::mutex mtx_;

public:
	explicit DecisionLog(int node_id);
	void Add(long long timestamp_ms, int user_id, int allowed, long long latency_us);
	bool WriteCsv(const std::string &path);
	size_t Size();
};

#endif
