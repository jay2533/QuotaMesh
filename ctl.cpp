// Send one command to a gateway's control port and print the reply.
//
//   ./ctl <host> <control_port> <command...>
//
// control_port = gateway port + 100. Examples:
//   ./ctl linux-075.khoury.northeastern.edu 21400 drop 2
//   ./ctl linux-075.khoury.northeastern.edu 21400 delay 3 200
//   ./ctl linux-075.khoury.northeastern.edu 21400 status
//
// Exit status is 1 if the gateway answered "error: ..." or was unreachable.

#include <cstdlib>
#include <iostream>
#include <string>

#include "ClientSocket.h"
#include "Config.h"

int main(int argc, char *argv[]) {
	if (argc < 4) {
		std::cerr << "usage: " << argv[0] << " <host> <control_port> <command...>\n"
			"  commands: drop <peer_id> | undrop <peer_id> | delay <peer_id> <ms> | status | time | reset-stats"
			<< std::endl;
		return 1;
	}
	std::string host = argv[1];
	int port = atoi(argv[2]);
	std::string cmd = argv[3];
	for (int i = 4; i < argc; i++) cmd += std::string(" ") + argv[i];

	std::string ip;
	if (!ResolveIPv4(host, ip)) {
		std::cerr << "ERROR: cannot resolve " << host << std::endl;
		return 1;
	}
	ClientSocket sock;
	if (!sock.Init(ip, port, 2000)) {
		std::cerr << "ERROR: cannot connect to " << host << ":" << port << std::endl;
		return 1;
	}
	sock.SetRecvTimeout(2000);

	cmd += "\n";
	if (!sock.Send(&cmd[0], (int) cmd.size())) {
		std::cerr << "ERROR: send failed" << std::endl;
		return 1;
	}
	// The gateway sends its reply and closes: read until EOF.
	std::string reply;
	char ch;
	while (sock.Recv(&ch, 1)) reply += ch;
	std::cout << reply;
	return (reply.compare(0, 5, "error") == 0 || reply.empty()) ? 1 : 0;
}
