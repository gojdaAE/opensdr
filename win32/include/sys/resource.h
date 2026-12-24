#pragma once

#ifndef RLIM_INFINITY
#define RLIM_INFINITY (~0ULL)
#endif
#ifndef RLIMIT_CORE
#define RLIMIT_CORE 4
#endif

typedef unsigned long long rlim_t;
struct rlimit {
    rlim_t rlim_cur;
    rlim_t rlim_max;
};

#ifdef __cplusplus
extern "C" {
#endif

static inline int setrlimit(int resource, const struct rlimit* rlim) {
    (void)resource; (void)rlim;
    return 0;
}

static inline int getrlimit(int resource, struct rlimit* rlim) {
    (void)resource;
    if (rlim) { rlim->rlim_cur = RLIM_INFINITY; rlim->rlim_max = RLIM_INFINITY; }
    return 0;
}

#ifdef __cplusplus
}
#endif
