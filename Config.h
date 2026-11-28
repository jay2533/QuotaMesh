#ifndef __CONFIG_H__
#define __CONFIG_H__

#include <string>
#include <vector>

// One line of the config file: "<node_id> <host> <port>"
struct NodeInfo {
	int id;
	std::string host;	// as written in the file (hostname or IP)
	std::string ip;		// host resolved to a dotted IPv4 address
	int port;
};

// Reads the config file. Blank lines and lines starting with '#' are skipped.
// Hostnames are resolved to IPv4 here because ClientSocket::Init expects an IP.
// Returns false (and prints why) on any error.
bool LoadConfig(const std::string &path, std::vector<NodeInfo> &nodes);

// Returns the index of the node with this id in nodes, or -1.
int FindNode(const std::vector<NodeInfo> &nodes, int id);

#endif
