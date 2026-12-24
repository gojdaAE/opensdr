#pragma once

#ifdef _WIN32

#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <io.h>
#include <direct.h>
#include <process.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>

#ifndef O_NONBLOCK
#define O_NONBLOCK 0x0004
#endif
#ifndef F_GETFL
#define F_GETFL 3
#endif
#ifndef F_SETFL
#define F_SETFL 4
#endif

#ifndef _SC_PAGE_SIZE
#define _SC_PAGE_SIZE 30
#endif
#ifndef _SC_PAGESIZE
#define _SC_PAGESIZE _SC_PAGE_SIZE
#endif
#ifndef _SC_NPROCESSORS_ONLN
#define _SC_NPROCESSORS_ONLN 84
#endif

#ifndef S_ISLNK
#define S_ISLNK(m) (0)
#endif

#ifndef SIGUSR1
#define SIGUSR1 10
#endif
#ifndef SIGUSR2
#define SIGUSR2 12
#endif
#ifndef SIGKILL
#define SIGKILL 9
#endif
#ifndef SIGHUP
#define SIGHUP 1
#endif
#ifndef SIGPIPE
#define SIGPIPE 13
#endif
#ifndef SIGCHLD
#define SIGCHLD 17
#endif
#ifndef SIGALRM
#define SIGALRM 14
#endif

#ifndef SCHED_RR
#define SCHED_RR 2
#endif
#ifndef SCHED_BATCH
#define SCHED_BATCH 3
#endif

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#ifndef caddr_t
typedef char* caddr_t;
#endif

#ifndef u_char
typedef unsigned char u_char;
#endif
#ifndef u_short
typedef unsigned short u_short;
#endif
#ifndef u_int
typedef unsigned int u_int;
#endif
#ifndef u_long
typedef unsigned long u_long;
#endif

#ifdef __cplusplus
extern "C" {
#endif

void win32_init_runtime(void);
void win32_set_ctrl_handler(void (*on_stop)(void));
int win32_mkdir_p(const char* path);
int win32_urandom(void* buf, size_t len);
int win32_set_socket_nonblock(intptr_t sock, int nonblock);
void* win32_ringbuf_alloc(size_t bytes, size_t* out_bytes);
void win32_ringbuf_free(void* addr, size_t bytes);
int win32_get_proc_stat(char* buf, size_t buf_size);

char* strcasestr(const char* haystack, const char* needle);
char* strsep(char** stringp, const char* delim);
char* stpcpy(char* dst, const char* src);
void qsort_r(void* base, size_t nmemb, size_t size,
             int (*compar)(const void*, const void*, void*), void* arg);
time_t timegm(struct tm* tm);
int setenv(const char* name, const char* value, int overwrite);
int unsetenv(const char* name);
char* realpath(const char* path, char* resolved_path);
long random(void);
void srandom(unsigned int seed);
long sysconf(int name);
int fcntl(int fd, int cmd, ...);
int kill(pid_t pid, int sig);
int fork(void);
int pipe(int pipefd[2]);
int fsync(int fd);
int lstat(const char* path, struct stat* buf);

static inline struct tm* gmtime_r(const time_t* timer, struct tm* buf) {
    return (gmtime_s(buf, timer) == 0) ? buf : NULL;
}
static inline struct tm* localtime_r(const time_t* timer, struct tm* buf) {
    return (localtime_s(buf, timer) == 0) ? buf : NULL;
}
static inline char* asctime_r(const struct tm* tm, char* buf) {
    return (asctime_s(buf, 26, tm) == 0) ? buf : NULL;
}
static inline char* ctime_r(const time_t* timer, char* buf) {
    return (ctime_s(buf, 26, timer) == 0) ? buf : NULL;
}
static inline void bzero(void* s, size_t n) {
    memset(s, 0, n);
}
static inline char* index(const char* s, int c) {
    return (char*)strchr(s, c);
}

#ifdef __cplusplus
}
#endif

// POSIX mkdir takes 2 arguments; Windows _mkdir takes 1.
static inline int win32_mkdir_compat(const char* path, int mode) {
    (void)mode;
    return _mkdir(path);
}

#endif // _WIN32
