#pragma once
#include <sys/socket.h>

#ifndef poll
#define poll(fds, nfds, timeout) WSAPoll((fds), (ULONG)(nfds), (timeout))
#endif
