// In-memory decision log (see DecisionLog.h).

#include <fstream>
#include <iostream>

#include "DecisionLog.h"

DecisionLog::DecisionLog(int node_id) : node_id_(node_id) {
	entries_.reserve(1 << 20);	// avoid repeated reallocation during a run
}

void DecisionLog::Add(long long timestamp_ms, int user_id, int allowed, long long latency_us) {
	Entry e;
	e.timestamp_ms = timestamp_ms;
	e.user_id = user_id;
	e.allowed = allowed;
	e.latency_us = latency_us;
	std::lock_guard<std::mutex> lock(mtx_);
	entries_.push_back(e);
}

bool DecisionLog::WriteCsv(const std::string &path) {
	std::lock_guard<std::mutex> lock(mtx_);
	std::ofstream out(path.c_str());
	if (!out) {
		std::cerr << "ERROR: cannot write " << path << std::endl;
		return false;
	}
	out << "timestamp_ms,node_id,user_id,allowed,latency_us\n";
	for (size_t i = 0; i < entries_.size(); i++) {
		const Entry &e = entries_[i];
		out << e.timestamp_ms << ',' << node_id_ << ',' << e.user_id << ','
			<< e.allowed << ',' << e.latency_us << '\n';
	}
	return true;
}

size_t DecisionLog::Size() {
	std::lock_guard<std::mutex> lock(mtx_);
	return entries_.size();
}
