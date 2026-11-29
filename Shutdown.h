// Clean shutdown on SIGINT / SIGTERM: a dedicated thread waits for the
// signal and runs a callback (e.g. write the CSV logs) before exiting.

#ifndef __SHUTDOWN_H__
#define __SHUTDOWN_H__

#include <functional>

// Runs on_shutdown() when the process gets SIGINT (Ctrl-C) or SIGTERM,
// then exits.
//
// How: the signals are blocked in every thread, and one dedicated thread
// waits for them with sigwait(). That thread then runs on_shutdown() as
// ordinary code. (A classic signal handler may only call async-signal-safe
// functions, so it could not safely write a CSV file.)
//
// MUST be called in main() before any other thread is created, because
// threads inherit the signal mask of the thread that creates them.
//
// Also ignores SIGPIPE, as a backstop to MSG_NOSIGNAL in Socket::Send.
void InstallShutdownHandler(std::function<void()> on_shutdown);

#endif
