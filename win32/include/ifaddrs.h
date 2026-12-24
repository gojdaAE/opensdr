#pragma once
#include <sys/socket.h>

#ifndef IFF_UP
#define IFF_UP      0x1
#endif
#ifndef IFF_RUNNING
#define IFF_RUNNING 0x40
#endif

struct ifaddrs {
    struct ifaddrs* ifa_next;
    char* ifa_name;
    unsigned int ifa_flags;
    struct sockaddr* ifa_addr;
    struct sockaddr* ifa_netmask;
};

#ifdef __cplusplus
extern "C" {
#endif

int getifaddrs(struct ifaddrs** ifap);
void freeifaddrs(struct ifaddrs* ifa);

#ifdef __cplusplus
}
#endif
