#pragma once
#include <sys/types.h>
#include <sys/ioctl.h>
#include <termios.h>

#ifdef __cplusplus
extern "C" {
#endif

static inline pid_t forkpty(int* amaster, char* name, const struct termios* termp, const struct winsize* winp) {
    (void)amaster; (void)name; (void)termp; (void)winp;
    return -1;
}

#ifdef __cplusplus
}
#endif
