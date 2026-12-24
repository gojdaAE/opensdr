#pragma once

#ifndef PR_SET_PDEATHSIG
#define PR_SET_PDEATHSIG 1
#endif
#ifndef PR_SET_NAME
#define PR_SET_NAME 15
#endif

#ifdef __cplusplus
extern "C" {
#endif

static inline int prctl(int option, ...) {
    (void)option;
    return 0;
}

#ifdef __cplusplus
}
#endif
