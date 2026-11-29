// Outgoing TCP connection (from PA3). Init() connects to ip:port; with
// timeout_ms > 0 a dead host fails fast instead of blocking for minutes.

#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <sys/time.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <sys/types.h>

#include "ClientSocket.h"

int ClientSocket::Init(std::string ip, int port, int timeout_ms) {
	if (is_initialized_) {
		return 0;
	}
	struct sockaddr_in addr;
	fd_ = socket(AF_INET, SOCK_STREAM, 0);
	if (fd_ < 0) {
		last_errno_ = errno;
		perror("ERROR: failed to create a socket");
		return 0;
	}

	if (timeout_ms > 0) {
		// On Linux, SO_SNDTIMEO also bounds connect(): it fails with
		// EINPROGRESS instead of waiting ~2 minutes for SYN retries.
		struct timeval tv;
		tv.tv_sec = timeout_ms / 1000;
		tv.tv_usec = (timeout_ms % 1000) * 1000;
		setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	}

	memset(&addr, '\0', sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = inet_addr(ip.c_str());
	addr.sin_port = htons(port);

	if ((connect(fd_, (struct sockaddr *) &addr, sizeof(addr))) < 0) {
		last_errno_ = errno;	// ECONNREFUSED, or EINPROGRESS if the timeout hit
		close(fd_);
		return 0;
	}

	struct sockaddr_in local, peer;
	socklen_t len = sizeof(local);
	getsockname(fd_, (struct sockaddr *) &local, &len);
	len = sizeof(peer);
	getpeername(fd_, (struct sockaddr *) &peer, &len);
	if (local.sin_port == peer.sin_port &&
			local.sin_addr.s_addr == peer.sin_addr.s_addr) {
		close(fd_);
		return 0;
	}

	is_initialized_ = true;
	return 1;
}

