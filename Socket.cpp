// TCP socket base class from PA3: Send/Recv loop until the whole buffer is
// transferred, and close the socket on any failure (callers just check the
// return value; LastError() says why). Send uses MSG_NOSIGNAL so writing to
// a dead peer returns an error instead of killing the process with SIGPIPE.

#include "Socket.h"

#include <iostream>

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <sys/ioctl.h>
#include <sys/types.h>

Socket::Socket() : is_initialized_(false), last_errno_(0), nagle_(NAGLE_ON) { }

Socket::~Socket() {
	if (is_initialized_) {
		Close();
	}
}


int Socket::Send(char *buffer, int size, int flags) {
	int bytes_written = 0;
	int offset = 0;
	while (size > 0) {
		bytes_written = send(fd_, buffer + offset, size, flags | MSG_NOSIGNAL);
		if (bytes_written < 0) {
			last_errno_ = errno;	// save before Close() can overwrite it
			Close();
			return 0;
		}
		size -= bytes_written;
		offset += bytes_written;
		assert(size >= 0);
	}
	return 1;
}

int Socket::Recv(char *buffer, int size, int flags) {
	int bytes_read = 0;
	int offset = 0;
	while (size > 0) {
		bytes_read = recv(fd_, buffer + offset, size, flags);
		if (bytes_read <= 0) {
			last_errno_ = (bytes_read == 0) ? 0 : errno;	// 0 = orderly close
			Close();
			return 0;
		}
		assert(bytes_read != 0);

		size -= bytes_read;
		offset += bytes_read;
		assert(size >= 0);
	}
	return 1;
}

int Socket::NagleOn(bool on_off) {
	nagle_ = (on_off ? NAGLE_ON : NAGLE_OFF);
	int result = setsockopt(fd_, IPPROTO_TCP, TCP_NODELAY,
				(void *) &nagle_, sizeof(int));
	if (result < 0) {
		perror("ERROR: setsockopt failed");
		return 0;
	}
	return 1;
}

bool Socket::IsNagleOn() {
	return (nagle_ == NAGLE_ON) ? true : false;
}

int Socket::SetRecvTimeout(int ms) {
	struct timeval tv;
	tv.tv_sec = ms / 1000;
	tv.tv_usec = (ms % 1000) * 1000;
	if (setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) < 0) {
		perror("ERROR: setsockopt SO_RCVTIMEO failed");
		return 0;
	}
	return 1;
}

void Socket::Close() {
	shutdown(fd_, SHUT_RDWR);
	close(fd_);
	is_initialized_ = false;
}
