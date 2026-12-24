#pragma once

#include <stdint.h>

// Protect single-letter KiwiSDR macros (types.h / kiwi.h) from colliding with Windows SDK headers
#pragma push_macro("B")
#pragma push_macro("K")
#pragma push_macro("M")
#pragma push_macro("I")
#pragma push_macro("Q")
#undef B
#undef K
#undef M
#undef I
#undef Q

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#pragma pop_macro("Q")
#pragma pop_macro("I")
#pragma pop_macro("M")
#pragma pop_macro("K")
#pragma pop_macro("B")

#ifdef ERROR
#undef ERROR
#endif
#ifdef E_UNEXPECTED
#undef E_UNEXPECTED
#endif
#ifdef SM_DEBUG
#undef SM_DEBUG
#endif
#ifdef IN
#undef IN
#endif
#ifdef OUT
#undef OUT
#endif
#ifdef OPTIONAL
#undef OPTIONAL
#endif
#ifdef INTERFACE
#undef INTERFACE
#endif
#ifdef IGNORE
#undef IGNORE
#endif
#ifdef DELETE
#undef DELETE
#endif
#ifdef NEAR
#undef NEAR
#endif
#ifdef FAR
#undef FAR
#endif
#ifdef small
#undef small
#endif

typedef uint32_t in_addr_t;

#ifndef SHUT_RD
#define SHUT_RD SD_RECEIVE
#endif
#ifndef SHUT_WR
#define SHUT_WR SD_SEND
#endif
#ifndef SHUT_RDWR
#define SHUT_RDWR SD_BOTH
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#ifndef AF_LOCAL
#define AF_LOCAL AF_UNIX
#endif
