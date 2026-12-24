#pragma once
#include <stddef.h>
#include <stdlib.h>
#include <io.h>
#include <unistd.h>

#ifndef PROT_NONE
#define PROT_NONE  0x0
#define PROT_READ  0x1
#define PROT_WRITE 0x2
#define PROT_EXEC  0x4
#endif

#ifndef MAP_SHARED
#define MAP_SHARED    0x01
#define MAP_PRIVATE   0x02
#define MAP_ANONYMOUS 0x20
#define MAP_ANON      MAP_ANONYMOUS
#define MAP_FAILED    ((void*)-1)
#endif

#ifdef __cplusplus
extern "C" {
#endif

static inline void* mmap(void* addr, size_t length, int prot, int flags, int fd, long long offset) {
    (void)addr; (void)prot; (void)flags;
    size_t sz = length ? length : 1;
    unsigned char* p = (unsigned char*)calloc(1, sz);
    if (!p) return MAP_FAILED;
    if (fd >= 0 && !(flags & MAP_ANONYMOUS)) {
        long long saved = _lseeki64(fd, 0, SEEK_CUR);
        _lseeki64(fd, offset, SEEK_SET);
        size_t got = 0;
        while (got < length) {
            int r = _read(fd, p + got, (unsigned int)((length - got) > 0x10000000u ? 0x10000000u : (length - got)));
            if (r <= 0) break;
            got += (size_t)r;
        }
        if (saved >= 0) _lseeki64(fd, saved, SEEK_SET);
    }
    return p;
}

static inline int munmap(void* addr, size_t length) {
    (void)length;
    free(addr);
    return 0;
}

static inline int mlock(const void* addr, size_t len) {
    (void)addr; (void)len;
    return 0;
}

#ifdef __cplusplus
}
#endif
