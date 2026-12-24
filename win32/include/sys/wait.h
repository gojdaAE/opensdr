#pragma once
#include <sys/types.h>

#ifndef WNOHANG
#define WNOHANG 1
#endif
#ifndef WIFEXITED
#define WIFEXITED(s)   (((s) & 0x7f) == 0)
#endif
#ifndef WEXITSTATUS
#define WEXITSTATUS(s) (((s) >> 8) & 0xff)
#endif
#ifndef WIFSIGNALED
#define WIFSIGNALED(s) (0)
#endif
#ifndef WTERMSIG
#define WTERMSIG(s)    (0)
#endif

#ifdef __cplusplus
extern "C" {
#endif

static inline pid_t waitpid(pid_t pid, int* status, int options) {
    (void)pid; (void)options;
    if (status) *status = 0;
    return -1;
}

#ifdef __cplusplus
}
#endif
