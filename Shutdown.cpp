// Signal handling for clean shutdown (see Shutdown.h).

#include <iostream>
#include <thread>

#include <pthread.h>
#include <signal.h>
#include <unistd.h>

#include "Shutdown.h"

static void WaitForSignal(sigset_t set, std::function<void()> on_shutdown) {
	int sig = 0;
	sigwait(&set, &sig);
	std::cout << "\nreceived signal " << sig << ", shutting down" << std::endl;
	on_shutdown();
	std::cout.flush();
	// _exit, not exit: other threads are still running and may be using
	// objects that exit() would destroy.
	_exit(0);
}

void InstallShutdownHandler(std::function<void()> on_shutdown) {
	signal(SIGPIPE, SIG_IGN);

	sigset_t set;
	sigemptyset(&set);
	sigaddset(&set, SIGINT);
	sigaddset(&set, SIGTERM);
	pthread_sigmask(SIG_BLOCK, &set, NULL);

	std::thread t(WaitForSignal, set, on_shutdown);
	t.detach();
}
