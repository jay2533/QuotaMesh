// Config file parsing and hostname resolution (see Config.h).

#include <fstream>
#include <iostream>
#include <sstream>

#include <string.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <sys/socket.h>

#include "Config.h"

bool ResolveIPv4(const std::string &host, std::string &ip) {
	struct addrinfo hints, *res = NULL;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host.c_str(), NULL, &hints, &res) != 0 || res == NULL) {
		return false;
	}
	char buf[INET_ADDRSTRLEN];
	struct sockaddr_in *addr = (struct sockaddr_in *) res->ai_addr;
	inet_ntop(AF_INET, &addr->sin_addr, buf, sizeof(buf));
	ip = buf;
	freeaddrinfo(res);
	return true;
}

bool LoadConfig(const std::string &path, std::vector<NodeInfo> &nodes) {
	std::ifstream in(path.c_str());
	if (!in) {
		std::cerr << "ERROR: cannot open config " << path << std::endl;
		return false;
	}
	nodes.clear();
	std::string line;
	int line_no = 0;
	while (std::getline(in, line)) {
		line_no++;
		if (line.empty() || line[0] == '#') continue;
		std::istringstream ss(line);
		NodeInfo n;
		if (!(ss >> n.id >> n.role >> n.host >> n.port)) {
			if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
			std::cerr << "ERROR: bad config line " << line_no
				<< " (want: id role host port): " << line << std::endl;
			return false;
		}
		if (n.role != "gateway" && n.role != "central") {
			std::cerr << "ERROR: unknown role '" << n.role << "' on line " << line_no << std::endl;
			return false;
		}
		if (n.role == "central" && FindCentral(nodes) != -1) {
			std::cerr << "ERROR: more than one central entry" << std::endl;
			return false;
		}
		if (FindNode(nodes, n.id) != -1) {
			std::cerr << "ERROR: duplicate node id " << n.id << std::endl;
			return false;
		}
		if (!ResolveIPv4(n.host, n.ip)) {
			std::cerr << "ERROR: cannot resolve host " << n.host << std::endl;
			return false;
		}
		nodes.push_back(n);
	}
	if (nodes.empty()) {
		std::cerr << "ERROR: config " << path << " has no nodes" << std::endl;
		return false;
	}
	return true;
}

std::vector<NodeInfo> GatewayNodes(const std::vector<NodeInfo> &nodes) {
	std::vector<NodeInfo> out;
	for (size_t i = 0; i < nodes.size(); i++) {
		if (nodes[i].role == "gateway") out.push_back(nodes[i]);
	}
	return out;
}

int FindCentral(const std::vector<NodeInfo> &nodes) {
	for (size_t i = 0; i < nodes.size(); i++) {
		if (nodes[i].role == "central") return (int) i;
	}
	return -1;
}

int FindNode(const std::vector<NodeInfo> &nodes, int id) {
	for (size_t i = 0; i < nodes.size(); i++) {
		if (nodes[i].id == id) return (int) i;
	}
	return -1;
}
