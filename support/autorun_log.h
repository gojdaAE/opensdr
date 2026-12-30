#pragma once

#include "types.h"
#include <stdint.h>

void autorun_log_init();

void autorun_log_bot_status_update(
    int rx_chan,
    bool active,
    const char* proto,
    const char* name,
    const char* band,
    double dial_khz,
    bool preemptible,
    u4_t decoded,
    u4_t uploaded);

void autorun_log_bot_inc(int rx_chan, bool uploaded);

void autorun_log_spot(
    const char* proto,
    int rx_chan,
    const char* band,
    double dial_khz,
    double freq_khz,
    const char* call,
    const char* call_to,
    const char* grid,
    float snr,
    float dt,
    int km,
    int pwr,
    bool uploaded,
    const char* msg);

void autorun_log_event(
    const char* kind,
    const char* proto,
    int rx_chan,
    const char* band,
    double dial_khz,
    const char* msg);

void autorun_log_clear();

// Caller must free() returned heap strings (or wrap with kstr_wrap()).
char* autorun_log_alloc_json(const char* query_string);
char* autorun_log_alloc_csv();
