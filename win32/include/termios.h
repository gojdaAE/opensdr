#pragma once

struct termios {
    unsigned int c_iflag, c_oflag, c_cflag, c_lflag;
    unsigned char c_cc[32];
};

#define ECHO   0x0008
#define ECHONL 0x0040
#define TCSAFLUSH 2

#ifdef __cplusplus
extern "C" {
#endif

static inline int tcgetattr(int fd, struct termios* t) { (void)fd; (void)t; return -1; }
static inline int tcsetattr(int fd, int opt, const struct termios* t) { (void)fd; (void)opt; (void)t; return -1; }

#ifdef __cplusplus
}
#endif
