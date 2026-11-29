// Outgoing TCP connection (from PA3), with an optional connect/send timeout.

#ifndef __CLIENTSOCKET_H__
#define __CLIENTSOCKET_H__

#include <string>

#include "Socket.h"


class ClientSocket: public Socket {
public:
	ClientSocket() {}
	~ClientSocket() {}

	// timeout_ms > 0: give up on connect() after that long, and make later
	// Sends fail instead of blocking forever (SO_SNDTIMEO covers both on Linux).
	int Init(std::string ip, int port, int timeout_ms = 0);
};


#endif // end of #ifndef __CLIENTSOCKET_H__
