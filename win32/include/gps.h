#pragma once
#include <stdint.h>
#include <time.h>

// Minimal gpsd stub header for Windows builds (GPS is disabled under NATIVE_HARNESS)
#define WATCH_ENABLE  0x000001u
#define MODE_SET      (1ULL << 1)
#define TIME_SET      (1ULL << 2)
#define LATLON_SET    (1ULL << 4)
#define ALTITUDE_SET  (1ULL << 5)
#define SATELLITE_SET (1ULL << 16)
#define MODE_NO_FIX   1
#define MODE_2D       2
#define MODE_3D       3
#define MAXCHANNELS   128

struct satellite_t {
    short PRN;
    short gnssid;
    short svid;
    double elevation;
    double azimuth;
    double ss;
    int used;
};

struct gps_fix_t {
    int mode;
    struct timespec time;
    double latitude;
    double longitude;
    double altitude;
    double altHAE;
    double altMSL;
};

struct gps_data_t {
    uint64_t set;
    struct gps_fix_t fix;
    int leap_seconds;
    int satellites_visible;
    int satellites_used;
    struct satellite_t skyview[MAXCHANNELS];
};

#ifdef __cplusplus
extern "C" {
#endif

static inline int gps_open(const char* host, const char* port, struct gps_data_t* gpsdata) {
    (void)host; (void)port; (void)gpsdata;
    return -1;
}
static inline int gps_stream(struct gps_data_t* gpsdata, unsigned int flags, void* data) {
    (void)gpsdata; (void)flags; (void)data;
    return -1;
}
static inline int gps_mainloop(struct gps_data_t* gpsdata, int timeout, void (*hook)(struct gps_data_t*)) {
    (void)gpsdata; (void)timeout; (void)hook;
    return -1;
}
static inline int gps_close(struct gps_data_t* gpsdata) {
    (void)gpsdata;
    return 0;
}

#ifdef __cplusplus
}
#endif
