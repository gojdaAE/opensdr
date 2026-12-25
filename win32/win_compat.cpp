#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <bcrypt.h>
#include <mmsystem.h>

#include "win32_posix.h"
#include <ifaddrs.h>
#include <dlfcn.h>
#include <regex.h>

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <regex>

static bool g_win32_inited = false;
static char g_dlerror_buf[256];
static void (*g_win32_stop_cb)(void) = NULL;
static volatile LONG g_win32_stopping = 0;

static BOOL WINAPI win32_console_ctrl_handler(DWORD ctrl_type) {
    if (ctrl_type == CTRL_C_EVENT || ctrl_type == CTRL_BREAK_EVENT || ctrl_type == CTRL_CLOSE_EVENT) {
        if (InterlockedExchange(&g_win32_stopping, 1) == 0) {
            printf("\nOpenSDR: stopping (releasing hardware)...\n");
            fflush(stdout);
            if (g_win32_stop_cb) g_win32_stop_cb();
        }
        _exit(0);
    }
    return FALSE;
}

extern "C" void win32_set_ctrl_handler(void (*on_stop)(void)) {
    g_win32_stop_cb = on_stop;
    SetConsoleCtrlHandler(win32_console_ctrl_handler, TRUE);
}

static void win32_load_conf_file(const char* path) {
    FILE* fp = fopen(path, "rb");
    if (!fp) return;
    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        char* s = line;
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
        if (*s == '\0' || *s == '#' || *s == ';') continue;
        // Strip UTF-8 BOM if present on first line
        if (static_cast<unsigned char>(s[0]) == 0xEF &&
            static_cast<unsigned char>(s[1]) == 0xBB &&
            static_cast<unsigned char>(s[2]) == 0xBF) {
            s += 3;
        }
        char* eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char* key = s;
        char* val = eq + 1;
        // Trim trailing whitespace on key
        char* ke = eq - 1;
        while (ke >= key && (*ke == ' ' || *ke == '\t')) *ke-- = '\0';
        // Trim leading/trailing whitespace and inline comments on val
        while (*val == ' ' || *val == '\t') val++;
        char* hash = strchr(val, '#');
        if (hash) *hash = '\0';
        size_t vlen = strlen(val);
        while (vlen > 0 && (val[vlen - 1] == ' ' || val[vlen - 1] == '\t' ||
                            val[vlen - 1] == '\r' || val[vlen - 1] == '\n')) {
            val[--vlen] = '\0';
        }
        if (key[0] && val[0]) {
            // Only fill unset env vars so caller / launcher overrides take precedence
            const char* existing = getenv(key);
            if (!existing || !existing[0]) {
                _putenv_s(key, val);
            }
        }
    }
    fclose(fp);
}

extern "C" void win32_init_runtime(void) {
    if (g_win32_inited) return;
    g_win32_inited = true;

    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);

    // Ensure all open()/fopen() without explicit text flag default to binary mode (no CRLF corruption)
    _set_fmode(_O_BINARY);

    // 1 ms Windows multimedia timer resolution for smooth audio & waterfall pacing
    timeBeginPeriod(1);

    // UTF-8 console output so Unicode branding renders cleanly in Windows Terminal / PowerShell
    SetConsoleOutputCP(CP_UTF8);

    // Load defaults from ./opensdr.conf (or legacy ./svo888.conf) without overriding explicit env vars
    win32_load_conf_file("opensdr.conf");
    win32_load_conf_file("svo888.conf");
}

extern "C" int win32_mkdir_p(const char* path) {
    if (!path || !path[0]) return -1;
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    while (len > 1 && (tmp[len - 1] == '/' || tmp[len - 1] == '\\')) {
        tmp[--len] = '\0';
    }
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/' || *p == '\\') {
            if (p == tmp + 2 && tmp[1] == ':') continue; // skip "C:\"
            char c = *p;
            *p = '\0';
            _mkdir(tmp);
            *p = c;
        }
    }
    if (_mkdir(tmp) != 0 && errno != EEXIST) {
        return -1;
    }
    return 0;
}

extern "C" int win32_urandom(void* buf, size_t len) {
    if (!buf || len == 0) return 0;
    NTSTATUS st = BCryptGenRandom(NULL, static_cast<PUCHAR>(buf), static_cast<ULONG>(len),
                                  BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (st == 0) return static_cast<int>(len);
    // Fallback
    unsigned char* p = static_cast<unsigned char*>(buf);
    for (size_t i = 0; i < len; i++) p[i] = static_cast<unsigned char>(rand() & 0xff);
    return static_cast<int>(len);
}

extern "C" int win32_set_socket_nonblock(intptr_t sock, int nonblock) {
    u_long mode = nonblock ? 1UL : 0UL;
    return ioctlsocket(static_cast<SOCKET>(sock), FIONBIO, &mode);
}

extern "C" char* strcasestr(const char* haystack, const char* needle) {
    if (!haystack || !needle) return NULL;
    if (!*needle) return const_cast<char*>(haystack);
    size_t nlen = strlen(needle);
    for (const char* p = haystack; *p; p++) {
        if (tolower(static_cast<unsigned char>(*p)) == tolower(static_cast<unsigned char>(*needle))) {
            if (_strnicmp(p, needle, nlen) == 0) {
                return const_cast<char*>(p);
            }
        }
    }
    return NULL;
}

extern "C" char* strsep(char** stringp, const char* delim) {
    if (!stringp || !*stringp) return NULL;
    char* start = *stringp;
    char* p = strpbrk(start, delim);
    if (p) {
        *p = '\0';
        *stringp = p + 1;
    } else {
        *stringp = NULL;
    }
    return start;
}

extern "C" char* stpcpy(char* dst, const char* src) {
    size_t len = strlen(src);
    memcpy(dst, src, len + 1);
    return dst + len;
}

struct QsortRThunk {
    int (*compar)(const void*, const void*, void*);
    void* arg;
};

static int __cdecl qsort_r_adapter(void* ctx, const void* a, const void* b) {
    QsortRThunk* t = static_cast<QsortRThunk*>(ctx);
    return t->compar(a, b, t->arg);
}

extern "C" void qsort_r(void* base, size_t nmemb, size_t size,
                        int (*compar)(const void*, const void*, void*), void* arg) {
    QsortRThunk thunk{compar, arg};
    qsort_s(base, nmemb, size, qsort_r_adapter, &thunk);
}

// Double-mapped virtual circular ringbuffer on Windows (equivalent to Linux mmap+mremap)
extern "C" void* win32_ringbuf_alloc(size_t req_bytes, size_t* out_bytes) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const size_t gran = static_cast<size_t>(si.dwAllocationGranularity);
    const size_t bytes = ((req_bytes + gran - 1) / gran) * gran;
    if (out_bytes) *out_bytes = bytes;

    HANDLE hMap = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE,
                                     static_cast<DWORD>(static_cast<uint64_t>(bytes) >> 32),
                                     static_cast<DWORD>(bytes & 0xFFFFFFFFULL), NULL);
    if (!hMap) return NULL;

    for (int tries = 0; tries < 16; tries++) {
        void* placeholder = VirtualAlloc(NULL, 2 * bytes, MEM_RESERVE, PAGE_NOACCESS);
        if (!placeholder) continue;
        VirtualFree(placeholder, 0, MEM_RELEASE);

        void* v1 = MapViewOfFileEx(hMap, FILE_MAP_ALL_ACCESS, 0, 0, bytes, placeholder);
        if (!v1) continue;
        void* v2 = MapViewOfFileEx(hMap, FILE_MAP_ALL_ACCESS, 0, 0, bytes,
                                   static_cast<unsigned char*>(placeholder) + bytes);
        if (!v2) {
            UnmapViewOfFile(v1);
            continue;
        }
        CloseHandle(hMap);
        return v1;
    }

    CloseHandle(hMap);
    return NULL;
}

extern "C" void win32_ringbuf_free(void* addr, size_t bytes) {
    if (!addr) return;
    unsigned char* p = static_cast<unsigned char*>(addr);
    UnmapViewOfFile(p);
    UnmapViewOfFile(p + bytes);
}

extern "C" int win32_get_proc_stat(char* buf, size_t buf_size) {
    if (!buf || buf_size < 32) return 0;
    FILETIME ftIdle, ftKernel, ftUser;
    if (!GetSystemTimes(&ftIdle, &ftKernel, &ftUser)) return 0;
    auto to_ticks100 = [](const FILETIME& ft) -> unsigned long long {
        ULARGE_INTEGER ul;
        ul.LowPart = ft.dwLowDateTime;
        ul.HighPart = ft.dwHighDateTime;
        return ul.QuadPart / 100000ULL; // 100-ns -> 10-ms Linux jiffies (100 Hz)
    };
    unsigned long long idle = to_ticks100(ftIdle);
    unsigned long long kernel = to_ticks100(ftKernel);
    unsigned long long user = to_ticks100(ftUser);
    unsigned long long sys = (kernel >= idle) ? (kernel - idle) : 0ULL;
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    unsigned int ncpu = si.dwNumberOfProcessors > 0 ? si.dwNumberOfProcessors : 1;
    // Divide by ncpu so per-core jiffies match /proc/stat cpu0 scale (0..100%)
    unsigned long long u0 = user / ncpu;
    unsigned long long s0 = sys / ncpu;
    unsigned long long i0 = idle / ncpu;
    return snprintf(buf, buf_size, "cpu0 %llu 0 %llu %llu\n", u0, s0, i0);
}

extern "C" time_t timegm(struct tm* tm) {
    return _mkgmtime(tm);
}

extern "C" int setenv(const char* name, const char* value, int overwrite) {
    if (!name || !name[0] || strchr(name, '=')) {
        errno = EINVAL;
        return -1;
    }
    if (!overwrite && getenv(name) != NULL) return 0;
    return _putenv_s(name, value ? value : "") == 0 ? 0 : -1;
}

extern "C" int unsetenv(const char* name) {
    if (!name || !name[0] || strchr(name, '=')) {
        errno = EINVAL;
        return -1;
    }
    return _putenv_s(name, "") == 0 ? 0 : -1;
}

extern "C" char* realpath(const char* path, char* resolved_path) {
    if (!path) {
        errno = EINVAL;
        return NULL;
    }
    char* dst = resolved_path ? resolved_path : static_cast<char*>(malloc(PATH_MAX));
    if (!dst) {
        errno = ENOMEM;
        return NULL;
    }
    if (_fullpath(dst, path, PATH_MAX) == NULL) {
        if (!resolved_path) free(dst);
        errno = ENOENT;
        return NULL;
    }
    return dst;
}

extern "C" long random(void) {
    return static_cast<long>((static_cast<unsigned long>(rand()) << 16) ^ static_cast<unsigned long>(rand())) & 0x7fffffffL;
}

extern "C" void srandom(unsigned int seed) {
    srand(seed);
}

extern "C" long sysconf(int name) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    if (name == _SC_PAGE_SIZE) return static_cast<long>(si.dwPageSize);
    if (name == _SC_NPROCESSORS_ONLN) return static_cast<long>(si.dwNumberOfProcessors);
    return -1;
}

extern "C" int fcntl(int fd, int cmd, ...) {
    va_list ap;
    va_start(ap, cmd);
    int arg = 0;
    if (cmd == F_SETFL) {
        arg = va_arg(ap, int);
    }
    va_end(ap);

    if (cmd == F_GETFL) {
        return 0;
    }
    if (cmd == F_SETFL) {
        // If fd is actually a Winsock SOCKET, apply FIONBIO; otherwise silently succeed
        u_long mode = (arg & O_NONBLOCK) ? 1UL : 0UL;
        ioctlsocket(static_cast<SOCKET>(fd), FIONBIO, &mode);
        return 0;
    }
    return 0;
}

extern "C" int kill(pid_t pid, int sig) {
    (void)pid;
    (void)sig;
    errno = ENOSYS;
    return -1;
}

extern "C" int fork(void) {
    errno = ENOSYS;
    return -1;
}

extern "C" int pipe(int pipefd[2]) {
    return _pipe(pipefd, 4096, _O_BINARY);
}

extern "C" int fsync(int fd) {
    return _commit(fd);
}

extern "C" int lstat(const char* path, struct stat* buf) {
    return stat(path, buf);
}

// POSIX regex implementation via C++11 std::regex
extern "C" int regcomp(regex_t* preg, const char* pattern, int cflags) {
    if (!preg || !pattern) return REG_BADPAT;
    preg->impl = nullptr;
    preg->re_nsub = 0;
    preg->cflags = cflags;
    try {
        std::regex_constants::syntax_option_type flags =
            (cflags & REG_EXTENDED) ? std::regex_constants::extended : std::regex_constants::basic;
        if (cflags & REG_ICASE) flags |= std::regex_constants::icase;
        if (cflags & REG_NOSUB) flags |= std::regex_constants::nosubs;
        auto* re = new std::regex(pattern, flags);
        preg->impl = re;
        preg->re_nsub = re->mark_count();
        return REG_OK;
    } catch (...) {
        return REG_BADPAT;
    }
}

extern "C" int regexec(const regex_t* preg, const char* string, size_t nmatch, regmatch_t pmatch[], int eflags) {
    (void)eflags;
    if (!preg || !preg->impl || !string) return REG_NOMATCH;
    auto* re = static_cast<std::regex*>(preg->impl);
    std::cmatch m;
    if (!std::regex_search(string, m, *re)) {
        return REG_NOMATCH;
    }
    if (pmatch && nmatch > 0 && !(preg->cflags & REG_NOSUB)) {
        for (size_t i = 0; i < nmatch; i++) {
            if (i < m.size() && m[i].matched) {
                pmatch[i].rm_so = static_cast<regoff_t>(m.position(i));
                pmatch[i].rm_eo = static_cast<regoff_t>(m.position(i) + m.length(i));
            } else {
                pmatch[i].rm_so = -1;
                pmatch[i].rm_eo = -1;
            }
        }
    }
    return REG_OK;
}

extern "C" size_t regerror(int errcode, const regex_t* preg, char* errbuf, size_t errbuf_size) {
    (void)preg;
    const char* msg = (errcode == REG_OK) ? "Success" :
                      (errcode == REG_NOMATCH) ? "No match" : "Invalid regular expression";
    size_t len = strlen(msg) + 1;
    if (errbuf && errbuf_size > 0) {
        snprintf(errbuf, errbuf_size, "%s", msg);
    }
    return len;
}

extern "C" void regfree(regex_t* preg) {
    if (!preg) return;
    if (preg->impl) {
        delete static_cast<std::regex*>(preg->impl);
        preg->impl = nullptr;
    }
}

// Dynamic loading shims
extern "C" void* dlopen(const char* filename, int flags) {
    (void)flags;
    HMODULE h = filename ? LoadLibraryA(filename) : GetModuleHandleA(NULL);
    if (!h) {
        snprintf(g_dlerror_buf, sizeof(g_dlerror_buf), "LoadLibraryA failed (%lu)", GetLastError());
    }
    return reinterpret_cast<void*>(h);
}

extern "C" void* dlsym(void* handle, const char* symbol) {
    FARPROC p = GetProcAddress(reinterpret_cast<HMODULE>(handle), symbol);
    if (!p) {
        snprintf(g_dlerror_buf, sizeof(g_dlerror_buf), "GetProcAddress(%s) failed (%lu)", symbol, GetLastError());
    }
    return reinterpret_cast<void*>(p);
}

extern "C" int dlclose(void* handle) {
    if (!handle) return 0;
    return FreeLibrary(reinterpret_cast<HMODULE>(handle)) ? 0 : -1;
}

extern "C" char* dlerror(void) {
    return g_dlerror_buf[0] ? g_dlerror_buf : NULL;
}

// Native Windows getifaddrs() / freeifaddrs() via GetAdaptersAddresses()
extern "C" int getifaddrs(struct ifaddrs** ifap) {
    if (!ifap) return -1;
    *ifap = NULL;

    ULONG bufLen = 32768;
    PIP_ADAPTER_ADDRESSES addrs = NULL;
    ULONG ret = ERROR_BUFFER_OVERFLOW;
    for (int tries = 0; tries < 4 && ret == ERROR_BUFFER_OVERFLOW; tries++) {
        free(addrs);
        addrs = static_cast<PIP_ADAPTER_ADDRESSES>(malloc(bufLen));
        if (!addrs) return -1;
        ret = GetAdaptersAddresses(AF_UNSPEC,
                                   GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_INCLUDE_GATEWAYS,
                                   NULL, addrs, &bufLen);
    }
    if (ret != NO_ERROR) {
        free(addrs);
        return -1;
    }

    struct ifaddrs* head = NULL;
    struct ifaddrs** tail = &head;

    // Two passes: first emit adapters with a default gateway (real LAN/Wi-Fi),
    // then remaining adapters (VMware/WSL/virtual NICs) so find_local_IPs() picks real LAN first.
    for (int pass = 0; pass < 2; pass++) {
        for (PIP_ADAPTER_ADDRESSES aa = addrs; aa != NULL; aa = aa->Next) {
            if (aa->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            bool has_gw = (aa->FirstGatewayAddress != NULL);
            if ((pass == 0) != has_gw) continue;

            unsigned int flags = 0;
            if (aa->OperStatus == IfOperStatusUp) {
                flags |= IFF_UP | IFF_RUNNING;
            }

            char ifname[128];
            if (aa->FriendlyName && aa->FriendlyName[0]) {
                WideCharToMultiByte(CP_UTF8, 0, aa->FriendlyName, -1, ifname, sizeof(ifname), NULL, NULL);
            } else if (aa->AdapterName) {
                snprintf(ifname, sizeof(ifname), "%s", aa->AdapterName);
            } else {
                snprintf(ifname, sizeof(ifname), "eth0");
            }

            for (PIP_ADAPTER_UNICAST_ADDRESS ua = aa->FirstUnicastAddress; ua != NULL; ua = ua->Next) {
                if (!ua->Address.lpSockaddr) continue;
                int fam = ua->Address.lpSockaddr->sa_family;
                if (fam != AF_INET && fam != AF_INET6) continue;
                // Never emit a /0 prefix mask (would match all Internet addresses as local!)
                if (ua->OnLinkPrefixLength == 0) continue;

                struct ifaddrs* node = static_cast<struct ifaddrs*>(calloc(1, sizeof(struct ifaddrs)));
                if (!node) continue;

                node->ifa_name = strdup(ifname);
                node->ifa_flags = flags;

                if (fam == AF_INET) {
                    struct sockaddr_in* sa = static_cast<struct sockaddr_in*>(calloc(1, sizeof(struct sockaddr_in)));
                    struct sockaddr_in* nm = static_cast<struct sockaddr_in*>(calloc(1, sizeof(struct sockaddr_in)));
                    *sa = *reinterpret_cast<struct sockaddr_in*>(ua->Address.lpSockaddr);
                    nm->sin_family = AF_INET;
                    ULONG mask = 0xFFFFFFFFUL;
                    if (ua->OnLinkPrefixLength < 32) {
                        mask = htonl(0xFFFFFFFFUL << (32 - ua->OnLinkPrefixLength));
                    }
                    nm->sin_addr.s_addr = mask;
                    node->ifa_addr = reinterpret_cast<struct sockaddr*>(sa);
                    node->ifa_netmask = reinterpret_cast<struct sockaddr*>(nm);
                } else {
                    struct sockaddr_in6* sa6 = static_cast<struct sockaddr_in6*>(calloc(1, sizeof(struct sockaddr_in6)));
                    struct sockaddr_in6* nm6 = static_cast<struct sockaddr_in6*>(calloc(1, sizeof(struct sockaddr_in6)));
                    *sa6 = *reinterpret_cast<struct sockaddr_in6*>(ua->Address.lpSockaddr);
                    nm6->sin6_family = AF_INET6;
                    int bits = ua->OnLinkPrefixLength;
                    for (int i = 0; i < 16; i++) {
                        if (bits >= 8) { nm6->sin6_addr.s6_addr[i] = 0xff; bits -= 8; }
                        else if (bits > 0) { nm6->sin6_addr.s6_addr[i] = static_cast<uint8_t>(0xff << (8 - bits)); bits = 0; }
                        else { nm6->sin6_addr.s6_addr[i] = 0; }
                    }
                    node->ifa_addr = reinterpret_cast<struct sockaddr*>(sa6);
                    node->ifa_netmask = reinterpret_cast<struct sockaddr*>(nm6);
                }

                *tail = node;
                tail = &node->ifa_next;
            }
        }
    }

    free(addrs);
    *ifap = head;
    return 0;
}

extern "C" void freeifaddrs(struct ifaddrs* ifa) {
    while (ifa) {
        struct ifaddrs* next = ifa->ifa_next;
        free(ifa->ifa_name);
        free(ifa->ifa_addr);
        free(ifa->ifa_netmask);
        free(ifa);
        ifa = next;
    }
}

#endif // _WIN32
