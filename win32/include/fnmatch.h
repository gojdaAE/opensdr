#pragma once
#include <ctype.h>

#define FNM_NOMATCH  1
#define FNM_NOESCAPE (1 << 0)
#define FNM_PATHNAME (1 << 1)
#define FNM_PERIOD   (1 << 2)
#define FNM_CASEFOLD (1 << 4)

#ifdef __cplusplus
extern "C" {
#endif

static inline int fnmatch(const char* pattern, const char* string, int flags) {
    const char* p = pattern;
    const char* s = string;
    const char* star_p = NULL;
    const char* star_s = NULL;
    int icase = (flags & FNM_CASEFOLD) != 0;

    while (*s) {
        if (*p == '*') {
            star_p = p++;
            star_s = s;
        } else if (*p == '?' ||
                   (icase ? (tolower((unsigned char)*p) == tolower((unsigned char)*s)) : (*p == *s))) {
            p++;
            s++;
        } else if (star_p) {
            p = star_p + 1;
            s = ++star_s;
        } else {
            return FNM_NOMATCH;
        }
    }
    while (*p == '*') p++;
    return (*p == '\0') ? 0 : FNM_NOMATCH;
}

#ifdef __cplusplus
}
#endif
