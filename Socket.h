// TCP socket base class (from PA3): whole-buffer Send/Recv, Nagle on/off,
// receive timeout, and the errno of the last failure.

#ifndef __SOCKET_H__
#define __SOCKET_H__

#include <string>

#include <sys/poll.h>
#include <sys/select.h>

#define NAGLE_ON	0
#define NAGLE_OFF	1

class Socket {
protected:
	int fd_;
	bool is_initialized_;
	int last_errno_;	// errno of the last failure (0 = peer closed the connection)

private:
	int nagle_;

public:
	Socket();
	virtual ~Socket();

	int Send(char *buffer, int size, int flags = 0);
	int Recv(char *buffer, int size, int flags = 0);

	int NagleOn(bool on_off);
	bool IsNagleOn();

	// Make Recv fail (and close the socket) if no data arrives within ms.
	// 0 = wait forever (the default).
	int SetRecvTimeout(int ms);

	// Why the last Send/Recv/Init failed: an errno value (EAGAIN = timed out,
	// ECONNREFUSED, ...), or 0 if the other side closed the connection.
	int LastError() const { return last_errno_; }

	void Close();
};


#endif // end of #ifndef __SOCKET_H__
