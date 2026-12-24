#pragma once
#include <sys/types.h>

struct passwd {
    char* pw_name;
    char* pw_passwd;
    int pw_uid;
    int pw_gid;
    char* pw_gecos;
    char* pw_dir;
    char* pw_shell;
};

#ifdef __cplusplus
extern "C" {
#endif

static inline struct passwd* getpwuid(int uid) { (void)uid; return NULL; }
static inline struct passwd* getpwnam(const char* name) { (void)name; return NULL; }

#ifdef __cplusplus
}
#endif
