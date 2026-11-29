// Config file parsing: one "<node_id> <role> <host> <port>" line per node,
// role = gateway | central.

#ifndef __CONFIG_H__
#define __CONFIG_H__

#include <string>
#include <vector>

// One line of the config file: "<node_id> <role> <host> <port>"
// role is "gateway" or "central".
struct NodeInfo {
	int id;
	std::string role;
	std::string host;	// as written in the file (hostname or IP)
	std::string ip;		// host resolved to a dotted IPv4 address
	int port;
};

// Reads the config file. Blank lines and lines starting with '#' are skipped.
// Hostnames are resolved to IPv4 here because ClientSocket::Init expects an IP.
// Rejects unknown roles, duplicate ids, and more than one central entry.
// Returns false (and prints why) on any error.
bool LoadConfig(const std::string &path, std::vector<NodeInfo> &nodes);

// Only the gateway entries, in file order. A gateway's position in this list
// is its index 0..N-1 (used later as its G-Counter slot).
std::vector<NodeInfo> GatewayNodes(const std::vector<NodeInfo> &nodes);

// Index into nodes of the central entry, or -1 if there is none.
int FindCentral(const std::vector<NodeInfo> &nodes);

// Resolve a hostname (or dotted IP) to a dotted IPv4 string.
bool ResolveIPv4(const std::string &host, std::string &ip);

// Returns the index of the node with this id in nodes, or -1.
int FindNode(const std::vector<NodeInfo> &nodes, int id);

#endif
