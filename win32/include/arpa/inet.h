#pragma once
#include <sys/socket.h>

#ifdef __cplusplus
extern "C" {
#endif

static inline int inet_aton(const char* cp, struct in_addr* inp) {
    return inet_pton(AF_INET, cp, inp) == 1 ? 1 : 0;
}

#ifdef __cplusplus
}
#endif
