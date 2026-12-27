/*
--------------------------------------------------------------------------------
This library is free software; you can redistribute it and/or
modify it under the terms of the GNU Library General Public
License as published by the Free Software Foundation; either
version 2 of the License, or (at your option) any later version.
This library is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
Library General Public License for more details.
You should have received a copy of the GNU Library General Public
License along with this library; if not, write to the
Free Software Foundation, Inc., 51 Franklin St, Fifth Floor,
Boston, MA  02110-1301, USA.
--------------------------------------------------------------------------------
*/

// Copyright (c) 2015 John Seamons, ZL4VO/KF6VO

#include "types.h"
#include "config.h"
#include "kiwi.h"
#include "valgrind.h"
#include "rx.h"
#include "misc.h"
#include "timer.h"
#include "web.h"
#include "coroutines.h"
#include "debug.h"
#include "data_pump.h"
#include "peri.h"

#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <time.h>
#include <sched.h>
#include <math.h>

rx_dpump_t rx_dpump[MAX_RX_CHANS];
dpump_t dpump;

bool have_snd_users;
static rx_shmem_t rx_shmem;
rx_shmem_t* rx_shmem_p = &rx_shmem;

// rescale factor from hardware samples to what CuteSDR code is expecting
const TYPEREAL rescale = MPOW(2, -RXOUT_SCALE + CUTESDR_SCALE);
static u4_t last_run_us;

#ifdef SND_SEQ_CHECK
static bool initial_seq;
static u2_t snd_seq;
#endif

s4_t snd_data[MAX_RX_CHANS * 2 * MAX_NRX_SAMPS];

// Software RX_CICF 2-stage linear-phase FIR anti-aliasing decimator (48k->24k->12k or 24k->12k)
#define CICF_STG1_TAPS 31
#define CICF_STG1_HIST (CICF_STG1_TAPS - 1)
#define CICF_STG1_HALF 8
#define CICF_STG2_TAPS 127
#define CICF_STG2_HIST (CICF_STG2_TAPS - 1)
#define CICF_STG2_MID  (CICF_STG2_TAPS / 2)

static float cicf_h1_center;
static float cicf_h1_half[CICF_STG1_HALF];
static float cicf_h2[CICF_STG2_TAPS];

static float cicf_s1_re[MAX_RX_CHANS][CICF_STG1_HIST + MAX_NRX_SAMPS];
static float cicf_s1_im[MAX_RX_CHANS][CICF_STG1_HIST + MAX_NRX_SAMPS];
static float cicf_s2_re[MAX_RX_CHANS][CICF_STG2_HIST + MAX_NRX_SAMPS];
static float cicf_s2_im[MAX_RX_CHANS][CICF_STG2_HIST + MAX_NRX_SAMPS];
static bool cicf_ch_active[MAX_RX_CHANS];

static void rx_cicf_init() {
    const double pi = 3.14159265358979323846;

    // Stage 1: 31-tap Blackman-Nuttall half-band FIR (fc = 0.25, 8 symmetric MACs)
    double t1[CICF_STG1_TAPS];
    double sum1 = 0.0;
    for (int i = 0; i < CICF_STG1_TAPS; i++) {
        double x = (double)i - 15.0;
        double sinc = (i == 15) ? 0.5 : sin(0.5 * pi * x) / (pi * x);
        double u = 2.0 * pi * (double)i / (double)(CICF_STG1_TAPS - 1);
        double w = 0.3635819 - 0.4891775 * cos(u) + 0.1365995 * cos(2.0 * u) - 0.0106411 * cos(3.0 * u);
        t1[i] = sinc * w;
        sum1 += t1[i];
    }
    for (int i = 0; i < CICF_STG1_TAPS; i++) t1[i] /= sum1;
    cicf_h1_center = (float)t1[15];
    for (int m = 0; m < CICF_STG1_HALF; m++) {
        cicf_h1_half[m] = (float)t1[15 - (2 * m + 1)];
    }

    // Stage 2: 127-tap Blackman-Nuttall anti-alias LPF (fc = 0.242 -> 5.808 kHz @ 24 kHz, >90 dB @ 6.5 kHz, >115 dB @ 7+ kHz)
    double t2[CICF_STG2_TAPS];
    double sum2 = 0.0;
    const double fc2 = 0.242;
    for (int i = 0; i < CICF_STG2_TAPS; i++) {
        double x = (double)i - (double)CICF_STG2_MID;
        double sinc = (i == CICF_STG2_MID) ? (2.0 * fc2) : sin(2.0 * pi * fc2 * x) / (pi * x);
        double u = 2.0 * pi * (double)i / (double)(CICF_STG2_TAPS - 1);
        double w = 0.3635819 - 0.4891775 * cos(u) + 0.1365995 * cos(2.0 * u) - 0.0106411 * cos(3.0 * u);
        t2[i] = sinc * w;
        sum2 += t2[i];
    }
    for (int i = 0; i < CICF_STG2_TAPS; i++) {
        cicf_h2[i] = (float)(t2[i] / sum2);
    }

    memset(cicf_s1_re, 0, sizeof(cicf_s1_re));
    memset(cicf_s1_im, 0, sizeof(cicf_s1_im));
    memset(cicf_s2_re, 0, sizeof(cicf_s2_re));
    memset(cicf_s2_im, 0, sizeof(cicf_s2_im));
    memset(cicf_ch_active, 0, sizeof(cicf_ch_active));
    lprintf("data_pump: software RX_CICF ready (rx_osr=%d, stg1=%d-tap HB, stg2=%d-tap LPF)\n",
            rx_osr, CICF_STG1_TAPS, CICF_STG2_TAPS);
}

static void snd_service() {
    u4_t diff, moved = 0;

    evLatency(EC_EVENT, EV_DPUMP, 0, "DATAPUMP", "snd_service() BEGIN");
    do {
        TYPECPX* i_samps[MAX_RX_CHANS];
        for (int ch = 0; ch < rx_chans; ch++) {
            rx_dpump_t* rx = &rx_dpump[ch];
            i_samps[ch] = rx->in_samps[rx->wr_pos];
        }

        if (rx_osr == 1) {
            fpga_read_rx(snd_data, sizeof(s4_t) * 2 * rx_chans * nrx_samps);

            int active_ch[MAX_RX_CHANS];
            int n_active = 0;
            for (int ch = 0; ch < rx_chans; ch++) {
                if (rx_channels[ch].data_enabled) active_ch[n_active++] = ch;
            }
            const int stride = 2 * rx_chans;
            for (int n = 0; n < nrx_samps; n++) {
                const s4_t* data = &snd_data[n * stride];
                for (int a = 0; a < n_active; a++) {
                    const int ch = active_ch[a];
                    const s4_t iv = data[ch * 2];
                    const s4_t qv = data[ch * 2 + 1];
                    i_samps[ch]->re = iv * rescale + DC_offset_I;
                    i_samps[ch]->im = qv * rescale + DC_offset_Q;
                    i_samps[ch]++;
                }
            }
            NextTaskFast("RX Read");
        } else {
            const int stride = 2 * rx_chans;
            for (int pass = 0; pass < rx_osr; pass++) {
                fpga_read_rx(snd_data, sizeof(s4_t) * stride * nrx_samps);

                for (int ch = 0; ch < rx_chans; ch++) {
                    if (!rx_channels[ch].data_enabled) {
                        cicf_ch_active[ch] = false;
                        continue;
                    }
                    if (!cicf_ch_active[ch]) {
                        memset(cicf_s1_re[ch], 0, CICF_STG1_HIST * sizeof(float));
                        memset(cicf_s1_im[ch], 0, CICF_STG1_HIST * sizeof(float));
                        memset(cicf_s2_re[ch], 0, CICF_STG2_HIST * sizeof(float));
                        memset(cicf_s2_im[ch], 0, CICF_STG2_HIST * sizeof(float));
                        cicf_ch_active[ch] = true;
                    }

                    int n_s2_in;
                    if (rx_osr == 4) {
                        float* s1r = cicf_s1_re[ch];
                        float* s1i = cicf_s1_im[ch];
                        for (int n = 0; n < nrx_samps; n++) {
                            const s4_t* p = &snd_data[n * stride + ch * 2];
                            s1r[CICF_STG1_HIST + n] = p[0] * rescale;
                            s1i[CICF_STG1_HIST + n] = p[1] * rescale;
                        }
                        n_s2_in = nrx_samps / 2;
                        float* s2r = cicf_s2_re[ch] + CICF_STG2_HIST;
                        float* s2i = cicf_s2_im[ch] + CICF_STG2_HIST;
                        for (int k = 0; k < n_s2_in; k++) {
                            const int c = 2 * k + 15;
                            float ar = cicf_h1_center * s1r[c];
                            float ai = cicf_h1_center * s1i[c];
                            for (int m = 0; m < CICF_STG1_HALF; m++) {
                                const int d = 2 * m + 1;
                                const float w = cicf_h1_half[m];
                                ar += w * (s1r[c - d] + s1r[c + d]);
                                ai += w * (s1i[c - d] + s1i[c + d]);
                            }
                            s2r[k] = ar;
                            s2i[k] = ai;
                        }
                        memmove(s1r, s1r + nrx_samps, CICF_STG1_HIST * sizeof(float));
                        memmove(s1i, s1i + nrx_samps, CICF_STG1_HIST * sizeof(float));
                    } else {
                        // rx_osr == 2
                        float* s2r = cicf_s2_re[ch] + CICF_STG2_HIST;
                        float* s2i = cicf_s2_im[ch] + CICF_STG2_HIST;
                        for (int n = 0; n < nrx_samps; n++) {
                            const s4_t* p = &snd_data[n * stride + ch * 2];
                            s2r[n] = p[0] * rescale;
                            s2i[n] = p[1] * rescale;
                        }
                        n_s2_in = nrx_samps;
                    }

                    // Stage 2: 2x decimation with 127-tap symmetric LPF
                    float* s2r = cicf_s2_re[ch];
                    float* s2i = cicf_s2_im[ch];
                    const int n_s2_out = n_s2_in / 2;
                    TYPECPX* out = i_samps[ch];
                    for (int k = 0; k < n_s2_out; k++) {
                        const int c = 2 * k + CICF_STG2_MID;
                        float ar = cicf_h2[CICF_STG2_MID] * s2r[c];
                        float ai = cicf_h2[CICF_STG2_MID] * s2i[c];
                        for (int d = 1; d <= CICF_STG2_MID; d++) {
                            const float w = cicf_h2[CICF_STG2_MID - d];
                            ar += w * (s2r[c - d] + s2r[c + d]);
                            ai += w * (s2i[c - d] + s2i[c + d]);
                        }
                        out[k].re = ar + DC_offset_I;
                        out[k].im = ai + DC_offset_Q;
                    }
                    i_samps[ch] += n_s2_out;
                    memmove(s2r, s2r + n_s2_in, CICF_STG2_HIST * sizeof(float));
                    memmove(s2i, s2i + n_s2_in, CICF_STG2_HIST * sizeof(float));
                }
                NextTaskFast("RX Read");
            }
        }

        // move wr_pos to inform reader to consume
        for (int ch = 0; ch < rx_chans; ch++) {
            if (rx_channels[ch].data_enabled) {
                rx_dpump_t* rx = &rx_dpump[ch];

                rx->ticks[rx->wr_pos] = 0;

#ifdef SND_SEQ_CHECK
                rx->in_seq[rx->wr_pos] = snd_seq;
#endif

                rx->wr_pos = (rx->wr_pos + 1) & (N_DPBUF - 1);

                diff = (rx->wr_pos >= rx->rd_pos) ? rx->wr_pos - rx->rd_pos : N_DPBUF - rx->rd_pos + rx->wr_pos;
                dpump.in_hist[diff]++;

// #define DATA_PUMP_DEBUG
#ifdef DATA_PUMP_DEBUG
                if (rx->wr_pos == rx->rd_pos) {
                    real_printf("#%d ", ch);
                    fflush(stdout);
                }
#endif
            }
        }

        diff = 0;

        evLatency(EC_EVENT, EV_DPUMP, 0, "DATAPUMP", evprintf("MOVED %d diff %d sto %d cur %d %.3f msec", moved, diff, stored, current, (timer_us() - last_run_us) / 1e3));

        if (dpump.force_reset) {
            if (!dpump.force_reset)
                dpump.resets++;
            dpump.force_reset = false;

// dump on excessive latency between runs
#ifdef EV_MEAS_DPUMP_LATENCY
            // if (ev_dump /*&& dpump.resets > 1*/) {
            u4_t last = timer_us() - last_run_us;
            if ((ev_dump || bg) && last_run_us != 0 && last >= 40000) {
                evLatency(EC_EVENT, EV_DPUMP, 0, "DATAPUMP", evprintf("latency %.3f msec", last / 1e3));
                evLatency(EC_DUMP, EV_DPUMP, ev_dump, "DATAPUMP", evprintf("DUMP in %.3f sec", ev_dump / 1000.0));
            }
#endif

#if 0
#ifndef USE_VALGRIND
                    lprintf("DATAPUMP RESET #%d %5d %5d %5d %.3f msec\n",
                        dpump.resets, diff, stored, current, (timer_us() - last_run_us)/1e3);
#endif
#endif

            memset(dpump.hist, 0, sizeof(dpump.hist));
            memset(dpump.in_hist, 0, sizeof(dpump.in_hist));
            diff = 0;
        }
        else {
            dpump.hist[diff]++;
#if 0
                if (ev_dump && p1 && p2 && dpump.hist[p1] > p2) {
                    printf("DATAPUMP DUMP %d %d %d\n", diff, stored, current);
                    evLatency(EC_DUMP, EV_DPUMP, ev_dump, ">diff",
                        evprintf("MOVED %d, diff %d sto %d cur %d, DUMP", moved, diff, stored, current));
                }
#endif
        }

        last_run_us = timer_us();

    } while (diff > 1);
    evLatency(EC_EVENT, EV_DPUMP, 0, "DATAPUMP", evprintf("MOVED %d", moved));
}

static void data_pump(void* param) {
    while (1) {

//#define MEAS_DATA_PUMP
#ifdef MEAS_DATA_PUMP
        u4_t quanta = FROM_VOID_PARAM(TaskSleepReason("wait for interrupt"));
        static u4_t last, cps, max_quanta, sum_quanta;
        u4_t now = timer_sec();
        if (last != now) {
            for (; last < now; last++) {
                if (last < (now - 1))
                    real_printf("d- ");
                else
                    real_printf("d%d|%d/%d ", cps, sum_quanta / (cps ? cps : 1), max_quanta);
                fflush(stdout);
            }
            max_quanta = sum_quanta = 0;
            cps = 0;
        }
        else {
            if (quanta > max_quanta) max_quanta = quanta;
            sum_quanta += quanta;
            cps++;
        }
#endif

        snd_service();

        for (int ch = 0; ch < rx_chans; ch++) {
            rx_chan_t* rx = &rx_channels[ch];
            if (!rx->chan_enabled) continue;
            conn_t* c = rx->conn;
            assert(c != NULL);
            assert(c->type == STREAM_SOUND);
            if (c->task) {
                TaskWakeup(c->task);
            }
        }
    }
}

void data_pump_start_stop() {
    bool no_users = true;
    for (int i = 0; i < rx_chans; i++) {
        rx_chan_t* rx = &rx_channels[i];
        if (rx->chan_enabled) {
            no_users = false;
            break;
        }
    }

    have_snd_users = !no_users;
}

void data_pump_init() {
    // printf("data pump: rescale=%.6g\n", rescale);
    rx_cicf_init();
    fpga_start_rx();
    CreateTaskF(data_pump, 0, DATAPUMP_PRIORITY, 0);
}
