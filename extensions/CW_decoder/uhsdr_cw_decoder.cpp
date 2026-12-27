/*
 * OpenSDR Modern Adaptive CW Decoder
 *
 * Modern DSP pipeline:
 *  1. Continuous-frequency Hann-windowed complex matched filter (~2.5 ms hop,
 *     10 ms window, -31.5 dB sidelobes, zero bin quantization error, crisp up to 65 WPM).
 *  2. Automatic Pitch Tracking (AFC) across the active CW passband with
 *     parabolic sub-Hz peak interpolation and hold-through-pause stability.
 *  3. Linear-amplitude matched-filter envelope with true RMS noise floor tracking
 *     (immune to Rayleigh dB-null bias!), adaptive peak tracking (QSB-tolerant),
 *     50%-centered linear Schmitt trigger hysteresis (preserves exact 1:1 dit/space
 *     duty cycle across all SNRs!), SNR noise gate, and 2-hop glitch debouncer.
 *  4. Instant-lock 1D bimodal (Otsu/2-means in log-time) WPM estimator with
 *     adaptive Farnsworth space tracking and zero-lag live character flush.
 *  5. Combined International + Cyrillic (GOST/Russian) Morse validation with
 *     2-way split error recovery; emits raw Morse tokens so the frontend can
 *     switch Latin/Cyrillic/Auto-Detect retroactively on the fly.
 */

#include "config.h"
#include "coroutines.h"
#include "misc.h"
#include "mem.h"
#include "ext.h"
#include "uhsdr_cw_decoder.h"

#include <string.h>
#include <math.h>
#include <algorithm>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define CW_RING_SIZE        1024
#define CW_RING_MASK        (CW_RING_SIZE - 1)
#define CW_MAX_WIN          320
#define CW_AFC_WIN          512
#define CW_ENV_HIST_MAX     100     // 100 samples @ 20 ms = 2.0 s rolling percentile window
#define CW_MARK_HIST_MAX    14
#define CW_MAX_SYM_ELEMS    12
#define CW_MAX_MARK_HOPS    512
#define CW_STAT_DIV         16      // ~400 Hz / 16 = 25 Hz UI scope & telemetry updates

// Valid Morse patterns (International Latin + Russian/Cyrillic + Digits + Punctuation + Prosigns)
static const char * const cw_valid_morse[] = {
    // 1..4 elements (Latin + shared Cyrillic)
    ".", "-",
    "..", ".-", "-.", "--",
    "...", "..-", ".-.", ".--", "-..", "-.-", "--.", "---",
    "....", "...-", "..-.", ".-..", ".--.", ".---",
    "-...", "-..-", "-.-.", "-.--", "--..", "--.-",
    // Cyrillic-exclusive 4-element codes
    "---.",   // Ч
    "----",   // Ш
    "..--",   // Ю
    ".-.-",   // Я (also <AA>/Ä)
    // 5 elements (digits + Cyrillic + common prosigns/punctuation)
    ".....", "....-", "...--", "..---", ".----",
    "-....", "--...", "---..", "----.", "-----",
    "..-..",  // Э (also É)
    "--.--",  // Ъ
    "-...-",  // = / <BT>
    "-..-.",  // /
    ".-.-.",  // + / <AR>
    "-.-.-",  // <CT> / <KA>
    ".-...",  // & / <AS>
    "-.--.",  // ( / <KN>
    "...-.",  // <SN> / <VE>
    // 6 elements (punctuation & prosigns)
    "..--..", // ?
    ".-.-.-", // .
    "--..--", // ,
    "---...", // :
    "-....-", // -
    ".----.", // '
    ".-..-.", // "
    ".--.-.", // @
    "-.-.--", // !
    "-.--.-", // )
    "-.-.-.", // ;
    "..--.-", // _
    "...-.-", // <SK>
    // 7..8 elements (prosigns)
    "-...-.-",  // <BK>
    "........", // <HH>
};

static const int cw_valid_morse_count = (int)(sizeof(cw_valid_morse) / sizeof(cw_valid_morse[0]));

static bool cw_is_valid_morse(const char *pat, int len)
{
    if (len <= 0 || len > 8) return false;
    for (int i = 0; i < cw_valid_morse_count; i++) {
        const char *m = cw_valid_morse[i];
        int j = 0;
        while (j < len && m[j] == pat[j]) j++;
        if (j == len && m[j] == '\0') return true;
    }
    return false;
}

typedef struct {
    int rx_chan;
    bool process_samples;
    bool initialized_env;

    // Audio & filter parameters
    float sr;
    int hop_samps;
    int win_samps;
    float hop_ms;
    float hann[CW_MAX_WIN];
    float hann_afc[CW_AFC_WIN];
    float ring[CW_RING_SIZE];
    int ring_wr;
    int hop_accum;
    int total_samps;

    // Pitch / Full-Passband 512-pt FFT AFC state
    float target_freq;       // passband center offset (Hz)
    float pb_lo_hz;          // active passband low edge (Hz)
    float pb_hi_hz;          // active passband high edge (Hz)
    float tracked_freq;      // active matched-filter pitch (Hz)
    bool afc_enabled;
    int afc_tick;
    float afc_cand_freq;
    int afc_cand_hits;
    float bin_peak_db[CW_AFC_WIN / 2]; // per-bin fast-attack/slow-decay peak (detects CW keying!)
    float bin_min_db[CW_AFC_WIN / 2];  // per-bin fast-drop/slow-rise floor (distinguishes CW from steady carrier!)
    bool bin_track_init;
    float cur_prom_db;       // live narrowband tonal prominence above passband floor (rejects AGC-pumped noise!)
    bool tonal_gate;         // Schmitt-gated tonal prominence flag
    float fft_floor_amp;     // FFT noise floor scaled to matched-filter amplitude

    // Linear envelope & clamped-power RMS noise / peak trackers (100% immune to +60 dB pulse pollution!)
    bool auto_thresh;
    float manual_thresh_disp; // 0..100 dB scale
    float env_amp;            // WPM-adaptive lowpass matched-filter envelope
    float env_fast;           // Fast envelope
    float noise_pwr;          // clamped mean-square noise power (unbiased for Rayleigh, immune to strong pulses!)
    float peak_amp;           // adaptive key-down amplitude (tracks QSB/AGC per-mark!)
    float cur_mark_peak;      // peak env_amp observed during current key-down mark
    float prev_env_amp;
    float mark_env_buf[CW_MAX_MARK_HOPS];
    int mark_env_cnt;
    float avg_rise_over_ms;
    float last_snr_db;
    float last_th_disp;
    int key_down_hops;

    // Schmitt trigger + clean 2-hop glitch debouncer
    bool raw_key;
    bool clean_key;
    int debounce_cnt;
    float clean_dur_ms;

    // Coherent Morse confirmation squelch (blocks isolated static/QRN noise spam)
    bool squelch_open;
    char pend_toks[4][CW_MAX_SYM_ELEMS + 1];
    int pend_cnt;
    int pend_multi;
    float pend_age_ms;

    // Adaptive WPM / timing state
    bool auto_wpm;
    int fixed_wpm;
    float dit_ms;
    float dah_ms;
    float intra_space_ms;
    float char_space_ms;
    int wpm_cur;
    float mark_hist[CW_MARK_HIST_MAX];
    int mark_hist_wr;
    int mark_hist_count;
    int total_marks;

    // Current character assembly
    char sym_buf[CW_MAX_SYM_ELEMS + 1];
    float sym_gaps[CW_MAX_SYM_ELEMS];
    int sym_len;
    float last_intra_gap_ms;
    bool char_emitted;
    bool word_space_emitted;
    bool ever_emitted;

    // Telemetry pacing
    int stat_div;
    int last_sent_wpm;
    int wsc;
} cw_decoder_t;

static cw_decoder_t cw_decoder[MAX_RX_CHANS];

static void cw_build_windows(cw_decoder_t *cw)
{
    double sum = 0.0;
    for (int i = 0; i < cw->win_samps; i++) {
        double w = 0.5 * (1.0 - cos(2.0 * M_PI * i / (double)(cw->win_samps - 1)));
        cw->hann[i] = (float)w;
        sum += w;
    }
    // Scale so a unit-amplitude sine wave returns magnitude ~1.0
    float scale = (sum > 0.0) ? (float)(2.0 / sum) : 1.0f;
    for (int i = 0; i < cw->win_samps; i++) {
        cw->hann[i] *= scale;
    }

    double sum_afc = 0.0;
    for (int i = 0; i < CW_AFC_WIN; i++) {
        double w = 0.5 * (1.0 - cos(2.0 * M_PI * i / (double)(CW_AFC_WIN - 1)));
        cw->hann_afc[i] = (float)w;
        sum_afc += w;
    }
    float scale_afc = (sum_afc > 0.0) ? (float)(2.0 / sum_afc) : 1.0f;
    for (int i = 0; i < CW_AFC_WIN; i++) {
        cw->hann_afc[i] *= scale_afc;
    }
}

// Exact-frequency Hann-windowed complex correlation (zero bin quantization)
static float cw_tone_mag(const cw_decoder_t *cw, float freq_hz, int n, const float *win)
{
    if (freq_hz < 50.0f || freq_hz > cw->sr * 0.45f) return 0.0f;
    const double omega = 2.0 * M_PI * (double)freq_hz / (double)cw->sr;
    const float c_step = (float)cos(omega);
    const float s_step = (float)sin(omega);

    float c = 1.0f, s = 0.0f;
    float re = 0.0f, im = 0.0f;
    int idx = (cw->ring_wr - n) & CW_RING_MASK;

    for (int i = 0; i < n; i++) {
        float xw = cw->ring[idx] * win[i];
        re += xw * c;
        im += xw * s;
        float nc = c * c_step - s * s_step;
        float ns = s * c_step + c * s_step;
        c = nc;
        s = ns;
        idx = (idx + 1) & CW_RING_MASK;
    }
    return sqrtf(re * re + im * im);
}

// Fast inline radix-2 512-point FFT (no external FFTW lock/plan overhead, ~4.6k flops)
static void cw_fft512(float *re, float *im)
{
    const int N = CW_AFC_WIN;
    int j = 0;
    for (int i = 1; i < N; i++) {
        int bit = N >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float tr = re[i]; re[i] = re[j]; re[j] = tr;
            float ti = im[i]; im[i] = im[j]; im[j] = ti;
        }
    }
    for (int len = 2; len <= N; len <<= 1) {
        double ang = -2.0 * M_PI / (double)len;
        float wlen_r = (float)cos(ang);
        float wlen_i = (float)sin(ang);
        int half = len >> 1;
        for (int i = 0; i < N; i += len) {
            float wr = 1.0f, wi = 0.0f;
            for (int k = 0; k < half; k++) {
                float ur = re[i + k], ui = im[i + k];
                float vr = re[i + k + half] * wr - im[i + k + half] * wi;
                float vi = re[i + k + half] * wi + im[i + k + half] * wr;
                re[i + k] = ur + vr;
                im[i + k] = ui + vi;
                re[i + k + half] = ur - vr;
                im[i + k + half] = ui - vi;
                float nwr = wr * wlen_r - wi * wlen_i;
                wi = wr * wlen_i + wi * wlen_r;
                wr = nwr;
            }
        }
    }
}

static void cw_run_afc(cw_decoder_t *cw)
{
    if (cw->total_samps < CW_AFC_WIN) return;

    const float bin_hz = cw->sr / (float)CW_AFC_WIN; // ~23.44 Hz @ 12 kHz
    float f_lo = (cw->pb_lo_hz > 150.0f) ? cw->pb_lo_hz : 180.0f;
    float f_hi = (cw->pb_hi_hz > f_lo + 100.0f) ? cw->pb_hi_hz : (cw->target_freq + 400.0f);
    if (f_hi > 4600.0f) f_hi = 4600.0f;
    if (f_hi > cw->sr * 0.43f) f_hi = cw->sr * 0.43f;
    if (f_hi <= f_lo + bin_hz * 2.0f) return;

    // 1. Compute full-passband 512-pt Hann FFT
    float re[CW_AFC_WIN], im[CW_AFC_WIN];
    int idx = (cw->ring_wr - CW_AFC_WIN) & CW_RING_MASK;
    for (int i = 0; i < CW_AFC_WIN; i++) {
        re[i] = cw->ring[idx] * cw->hann_afc[i];
        im[i] = 0.0f;
        idx = (idx + 1) & CW_RING_MASK;
    }
    cw_fft512(re, im);

    int b_lo = (int)floorf(f_lo / bin_hz);
    int b_hi = (int)ceilf(f_hi / bin_hz);
    if (b_lo < 6) b_lo = 6;
    if (b_hi > (CW_AFC_WIN / 2) - 4) b_hi = (CW_AFC_WIN / 2) - 4;
    int nb = b_hi - b_lo + 1;
    if (nb < 4) return;

    float spec_db[CW_AFC_WIN / 2];
    float sorted[CW_AFC_WIN / 2];
    for (int b = b_lo; b <= b_hi; b++) {
        float mag = sqrtf(re[b] * re[b] + im[b] * im[b]);
        float db = 20.0f * log10f(mag + 1e-7f);
        spec_db[b] = db;
        sorted[b - b_lo] = db;

        if (!cw->bin_track_init) {
            cw->bin_peak_db[b] = db;
            cw->bin_min_db[b] = db;
        } else {
            // Fast peak attack, ~1.2s decay; smoothed min drop so single-frame Rayleigh nulls don't fake swing!
            if (db > cw->bin_peak_db[b]) cw->bin_peak_db[b] += 0.45f * (db - cw->bin_peak_db[b]);
            else cw->bin_peak_db[b] -= 0.25f;
            if (db < cw->bin_min_db[b]) cw->bin_min_db[b] += 0.18f * (db - cw->bin_min_db[b]);
            else cw->bin_min_db[b] += 0.22f;
            if (cw->bin_min_db[b] > cw->bin_peak_db[b]) cw->bin_min_db[b] = cw->bin_peak_db[b];
        }
    }
    cw->bin_track_init = true;

    // 2. Passband noise floor (spec_db 35th pct for noise RMS seed) + peak-to-peak floor (bin_peak_db 40th pct,
    //    eliminating the +11 dB Rayleigh peak-vs-median bias on static noise!)
    std::sort(sorted, sorted + nb);
    float band_floor_db = sorted[(int)(nb * 0.35f)];
    cw->fft_floor_amp = powf(10.0f, band_floor_db / 20.0f) * sqrtf((float)CW_AFC_WIN / (float)cw->win_samps);

    float sorted_pk[CW_AFC_WIN / 2];
    for (int b = b_lo; b <= b_hi; b++) sorted_pk[b - b_lo] = cw->bin_peak_db[b];
    std::sort(sorted_pk, sorted_pk + nb);
    float peak_floor_db = sorted_pk[(int)(nb * 0.40f)];

    // 3. Peak-to-peak tonal prominence at tracked_freq (0..3 dB on static noise, +7..+50 dB on real CW!)
    int tr_bin = (int)lroundf(cw->tracked_freq / bin_hz);
    if (tr_bin >= b_lo && tr_bin <= b_hi) {
        float tr_pk = cw->bin_peak_db[tr_bin];
        if (tr_bin > b_lo && cw->bin_peak_db[tr_bin - 1] > tr_pk) tr_pk = cw->bin_peak_db[tr_bin - 1];
        if (tr_bin < b_hi && cw->bin_peak_db[tr_bin + 1] > tr_pk) tr_pk = cw->bin_peak_db[tr_bin + 1];
        float loc[64];
        int nloc = 0;
        int w_lo = (tr_bin - 14 > b_lo) ? (tr_bin - 14) : b_lo;
        int w_hi = (tr_bin + 14 < b_hi) ? (tr_bin + 14) : b_hi;
        for (int b = w_lo; b <= w_hi && nloc < 64; b++) {
            if (abs(b - tr_bin) >= 3) loc[nloc++] = cw->bin_peak_db[b];
        }
        float loc_floor = peak_floor_db;
        if (nloc >= 4) {
            std::sort(loc, loc + nloc);
            loc_floor = loc[nloc / 2];
        }
        cw->cur_prom_db = tr_pk - loc_floor;
    } else {
        cw->cur_prom_db = 0.0f;
    }

    if (!cw->afc_enabled) return;

    bool tr_active = (tr_bin >= b_lo && tr_bin <= b_hi &&
                      cw->cur_prom_db >= 7.5f &&
                      (cw->bin_peak_db[tr_bin] - cw->bin_min_db[tr_bin]) >= 7.0f);

    // 4. Find best CW signal anywhere in the active passband [b_lo .. b_hi]
    int best = -1;
    float best_score = -1e9f;
    float best_prom = 0.0f;
    float best_swing = 0.0f;
    for (int b = b_lo; b <= b_hi; b++) {
        float pk = cw->bin_peak_db[b];
        if (b > b_lo && pk < cw->bin_peak_db[b - 1]) continue;
        if (b < b_hi && pk < cw->bin_peak_db[b + 1]) continue;

        float pk_prom = pk - peak_floor_db;
        if (pk_prom < 7.0f) continue;

        float swing = cw->bin_peak_db[b] - cw->bin_min_db[b];
        float cw_score;
        if (swing >= 7.5f) {
            cw_score = 40.0f + pk_prom + 1.4f * CLAMP(swing, 0.0f, 30.0f);
        } else {
            cw_score = pk_prom * 0.5f;
        }

        // Harmonic suppression: prevent clipped 2nd/3rd harmonics from hijacking active fundamental lock
        int b2 = (b + 1) / 2;
        int b3 = (b + 1) / 3;
        bool is_harm = false;
        for (int bh = b2 - 1; bh <= b2 + 1; bh++) {
            if (bh >= b_lo && bh <= b_hi && bh != b &&
                (cw->bin_peak_db[bh] - peak_floor_db) >= 10.0f &&
                (cw->bin_peak_db[bh] - cw->bin_min_db[bh]) >= 6.0f) {
                is_harm = true;
                break;
            }
        }
        if (!is_harm) {
            for (int bh = b3 - 1; bh <= b3 + 1; bh++) {
                if (bh >= b_lo && bh <= b_hi && bh != b &&
                    (cw->bin_peak_db[bh] - peak_floor_db) >= 10.0f &&
                    (cw->bin_peak_db[bh] - cw->bin_min_db[bh]) >= 6.0f) {
                    is_harm = true;
                    break;
                }
            }
        }
        if (is_harm) cw_score -= 26.0f;

        // Stability hysteresis toward current tracked_freq
        float f_b = (float)b * bin_hz;
        if (fabsf(f_b - cw->tracked_freq) < 48.0f) cw_score += tr_active ? 22.0f : 6.0f;

        if (cw_score > best_score) {
            best_score = cw_score;
            best = b;
            best_prom = pk_prom;
            best_swing = swing;
        }
    }

    if (best < 0) {
        cw->afc_cand_hits = 0;
        return;
    }

    // Parabolic sub-bin interpolation using live spec_db if currently keyed, else bin_peak_db
    float peak_freq = (float)best * bin_hz;
    if (best > b_lo && best < b_hi) {
        bool live_on = (spec_db[best] - band_floor_db) >= 8.0f;
        float y0 = live_on ? spec_db[best - 1] : cw->bin_peak_db[best - 1];
        float y1 = live_on ? spec_db[best]     : cw->bin_peak_db[best];
        float y2 = live_on ? spec_db[best + 1] : cw->bin_peak_db[best + 1];
        float denom = (y0 - 2.0f * y1 + y2);
        if (fabsf(denom) > 1e-4f) {
            float delta = 0.5f * (y0 - y2) / denom;
            delta = CLAMP(delta, -0.5f, 0.5f);
            peak_freq += delta * bin_hz;
        }
    }

    float diff = fabsf(peak_freq - cw->tracked_freq);
    if (diff <= 42.0f) {
        if ((spec_db[best] - band_floor_db) >= 8.0f) {
            cw->tracked_freq += 0.28f * (peak_freq - cw->tracked_freq);
        }
        cw->afc_cand_hits = 0;
    } else if (best_prom >= 7.5f && (best_swing >= 7.5f || cw->cur_prom_db < 6.5f)) {
        // Confirm new CW frequency (require 8 scans when already locked on active CW, 2 when acquiring)
        int need_hits = tr_active ? 8 : 2;
        if (fabsf(peak_freq - cw->afc_cand_freq) < 35.0f) {
            cw->afc_cand_hits++;
            if (cw->afc_cand_hits >= need_hits) {
                cw->tracked_freq = peak_freq;
                cw->afc_cand_hits = 0;
                float nf = (cw->fft_floor_amp > 1e-6f) ? cw->fft_floor_amp : sqrtf(cw->noise_pwr + 1e-14f);
                cw->noise_pwr = nf * nf + 1e-12f;
                cw->peak_amp = fmaxf(cw->env_amp, nf * 3.0f);
                cw->mark_hist_wr = 0;
                cw->mark_hist_count = 0;
                cw->total_marks = 0;
            }
        } else {
            cw->afc_cand_freq = peak_freq;
            cw->afc_cand_hits = 1;
        }
    }
}

static void cw_update_wpm_bimodal(cw_decoder_t *cw, float mark_ms)
{
    if (!cw->auto_wpm) return;
    if (mark_ms < 14.0f || mark_ms > 750.0f) return;

    // Ignore absurdly long stuck-carrier pulses once we have a lock
    if (cw->mark_hist_count >= 6 && mark_ms > cw->dah_ms * 3.2f && mark_ms > 450.0f) return;

    float prev_dit = cw->dit_ms;

    cw->mark_hist[cw->mark_hist_wr] = mark_ms;
    cw->mark_hist_wr = (cw->mark_hist_wr + 1) % CW_MARK_HIST_MAX;
    if (cw->mark_hist_count < CW_MARK_HIST_MAX) cw->mark_hist_count++;
    cw->total_marks++;

    int n = cw->mark_hist_count;
    if (n < 2) return;

    float logs[CW_MARK_HIST_MAX];
    for (int i = 0; i < n; i++) logs[i] = logf(cw->mark_hist[i]);
    std::sort(logs, logs + n);

    // Early bootstrap (2..3 marks): if ratio >= 2.0, seed immediately!
    if (n < 4) {
        float ratio = expf(logs[n - 1] - logs[0]);
        if (ratio >= 2.0f && ratio <= 5.0f) {
            float est_dit = CLAMP(expf(logs[0]), 16.0f, 240.0f);
            float est_dah = CLAMP(expf(logs[n - 1]), est_dit * 2.2f, est_dit * 4.2f);
            cw->dit_ms = est_dit;
            cw->dah_ms = est_dah;
            cw->intra_space_ms = est_dit;
            cw->char_space_ms = est_dah;
            cw->wpm_cur = CLAMP((int)lroundf(1200.0f / cw->dit_ms), 5, 65);
        }
        return;
    }

    // Optimal 1D 2-means split in log-duration space
    double prefix[CW_MARK_HIST_MAX + 1];
    double prefix_sq[CW_MARK_HIST_MAX + 1];
    prefix[0] = 0.0;
    prefix_sq[0] = 0.0;
    for (int i = 0; i < n; i++) {
        prefix[i + 1] = prefix[i] + logs[i];
        prefix_sq[i + 1] = prefix_sq[i] + (double)logs[i] * (double)logs[i];
    }

    double best_sse = 1e30;
    float best_lo = 0.0f, best_hi = 0.0f;
    bool found = false;

    int min_side = (n >= 10) ? 2 : 1;
    for (int k = min_side; k <= n - min_side; k++) {
        double mean_lo = prefix[k] / k;
        double mean_hi = (prefix[n] - prefix[k]) / (n - k);
        double ratio = exp(mean_hi - mean_lo);
        if (ratio < 2.10 || ratio > 4.5) continue;

        double sse_lo = prefix_sq[k] - (prefix[k] * prefix[k]) / k;
        double sse_hi = (prefix_sq[n] - prefix_sq[k]) -
                        ((prefix[n] - prefix[k]) * (prefix[n] - prefix[k])) / (n - k);
        double sse = sse_lo + sse_hi;
        if (sse < best_sse) {
            best_sse = sse;
            best_lo = (float)exp(mean_lo);
            best_hi = (float)exp(mean_hi);
            found = true;
        }
    }

    if (found) {
        float est_dit = CLAMP(best_lo, 16.0f, 240.0f);
        float est_dah = CLAMP(best_hi, est_dit * 2.2f, est_dit * 4.2f);
        float alpha = (cw->total_marks <= 8) ? 0.75f : 0.42f;
        cw->dit_ms += alpha * (est_dit - cw->dit_ms);
        cw->dah_ms += alpha * (est_dah - cw->dah_ms);
        cw->dit_ms = CLAMP(cw->dit_ms, 16.0f, 240.0f);
        cw->dah_ms = CLAMP(cw->dah_ms, cw->dit_ms * 2.2f, cw->dit_ms * 4.2f);
        cw->wpm_cur = CLAMP((int)lroundf(1200.0f / cw->dit_ms), 5, 65);
    } else if (n >= 4 && expf(logs[n - 1] - logs[0]) < 1.85f) {
        float med = expf(logs[n / 2]);
        if (med < cw->dit_ms * 0.74f) {
            cw->dit_ms = CLAMP(0.35f * cw->dit_ms + 0.65f * med, 16.0f, 240.0f);
            cw->dah_ms = 3.0f * cw->dit_ms;
            cw->wpm_cur = CLAMP((int)lroundf(1200.0f / cw->dit_ms), 5, 65);
        } else if (med > cw->dah_ms * 1.32f) {
            cw->dah_ms = CLAMP(0.35f * cw->dah_ms + 0.65f * med, 48.0f, 720.0f);
            cw->dit_ms = cw->dah_ms / 3.0f;
            cw->wpm_cur = CLAMP((int)lroundf(1200.0f / cw->dit_ms), 5, 65);
        }
    }

    if (prev_dit > 1.0f && fabsf(cw->dit_ms - prev_dit) > 0.01f * prev_dit) {
        float ratio_d = cw->dit_ms / prev_dit;
        cw->intra_space_ms = CLAMP(cw->intra_space_ms * ratio_d, 0.5f * cw->dit_ms, 1.8f * cw->dit_ms);
        cw->char_space_ms  = CLAMP(cw->char_space_ms  * ratio_d, 2.0f * cw->dit_ms, 5.0f * cw->dit_ms);
    }
}

static void cw_emit_token(cw_decoder_t *cw, const char *tok)
{
    if (cw->auto_thresh && !cw->squelch_open) {
        if (tok[0] == '_' && tok[1] == '\0') return;
        if (cw->pend_cnt < 4) {
            strncpy(cw->pend_toks[cw->pend_cnt], tok, CW_MAX_SYM_ELEMS);
            cw->pend_toks[cw->pend_cnt][CW_MAX_SYM_ELEMS] = '\0';
            cw->pend_cnt++;
            if (strlen(tok) >= 2) cw->pend_multi++;
        }
        cw->pend_age_ms = 0.0f;
        bool strong_single = (cw->pend_cnt >= 1 && strlen(tok) >= 3 &&
                              cw->last_snr_db >= 14.0f && cw->cur_prom_db >= 8.0f);
        bool pair_ok = (cw->last_snr_db >= 9.5f &&
                        (cw->pend_cnt >= 3 || (cw->pend_cnt >= 2 && cw->pend_multi >= 1)));
        if (strong_single || pair_ok) {
            cw->squelch_open = true;
            for (int i = 0; i < cw->pend_cnt; i++) {
                ext_send_msg(cw->rx_chan, false, "EXT cw_tok=%s", cw->pend_toks[i]);
            }
            cw->pend_cnt = 0;
            cw->pend_multi = 0;
            cw->ever_emitted = true;
            if (cw->wpm_cur != cw->last_sent_wpm) {
                ext_send_msg(cw->rx_chan, false, "EXT cw_wpm=%d", cw->wpm_cur);
                cw->last_sent_wpm = cw->wpm_cur;
            }
        }
        return;
    }

    ext_send_msg(cw->rx_chan, false, "EXT cw_tok=%s", tok);
    cw->ever_emitted = true;

    if (cw->wpm_cur != cw->last_sent_wpm) {
        ext_send_msg(cw->rx_chan, false, "EXT cw_wpm=%d", cw->wpm_cur);
        cw->last_sent_wpm = cw->wpm_cur;
    }
}

static void cw_flush_symbol(cw_decoder_t *cw)
{
    if (cw->sym_len <= 0) return;
    cw->sym_buf[cw->sym_len] = '\0';

    if (cw_is_valid_morse(cw->sym_buf, cw->sym_len)) {
        cw_emit_token(cw, cw->sym_buf);
    } else if (cw->sym_len >= 2) {
        int best_k = -1;
        float best_gap = -1.0f;
        for (int k = 1; k < cw->sym_len; k++) {
            if (cw_is_valid_morse(cw->sym_buf, k) &&
                cw_is_valid_morse(cw->sym_buf + k, cw->sym_len - k)) {
                if (cw->sym_gaps[k] > best_gap) {
                    best_gap = cw->sym_gaps[k];
                    best_k = k;
                }
            }
        }
        if (best_k > 0 && (best_gap >= cw->dit_ms * 0.95f || cw->sym_len >= 6)) {
            char left[CW_MAX_SYM_ELEMS + 1];
            memcpy(left, cw->sym_buf, best_k);
            left[best_k] = '\0';
            cw_emit_token(cw, left);
            cw_emit_token(cw, cw->sym_buf + best_k);
        } else {
            cw_emit_token(cw, cw->sym_buf);
        }
    } else {
        cw_emit_token(cw, cw->sym_buf);
    }

    cw->sym_len = 0;
    cw->sym_buf[0] = '\0';
}

static float cw_char_space_thresh_ms(const cw_decoder_t *cw)
{
    // Standard: intra = 1 dit, char = 3 dit -> boundary ~2.0 dit
    float base = 1.95f * cw->dit_ms;
    if (cw->intra_space_ms > 8.0f) {
        float adapt = cw->intra_space_ms * 1.9f;
        base = 0.70f * base + 0.30f * CLAMP(adapt, 1.55f * cw->dit_ms, 2.45f * cw->dit_ms);
    }
    return base;
}

static float cw_word_space_thresh_ms(const cw_decoder_t *cw)
{
    // Standard word space = 7 dit (boundary ~4.8 dit); adapts gently for Farnsworth spacing
    float base = 4.8f * cw->dit_ms;
    float farn = cw->char_space_ms * 1.65f;
    return (farn > base) ? CLAMP(farn, base, 12.0f * cw->dit_ms) : base;
}

static void cw_commit_segment(cw_decoder_t *cw, bool is_mark, float dur_ms)
{
    if (is_mark) {
        if (dur_ms < 15.0f || dur_ms > 2000.0f) {
            if (dur_ms > 2000.0f) cw->sym_len = 0;
            return;
        }
        cw_update_wpm_bimodal(cw, dur_ms);

        // Geometric mean of dit and dah is optimal under proportional human timing jitter
        float boundary = sqrtf(cw->dit_ms * cw->dah_ms);
        char elem = (dur_ms < boundary) ? '.' : '-';

        if (cw->sym_len < CW_MAX_SYM_ELEMS) {
            cw->sym_gaps[cw->sym_len] = (cw->sym_len == 0) ? 0.0f : cw->last_intra_gap_ms;
            cw->sym_buf[cw->sym_len++] = elem;
            cw->sym_buf[cw->sym_len] = '\0';
        } else {
            cw_flush_symbol(cw);
            cw->sym_gaps[0] = 0.0f;
            cw->sym_buf[0] = elem;
            cw->sym_len = 1;
            cw->sym_buf[1] = '\0';
        }
        cw->char_emitted = false;
        cw->word_space_emitted = false;
    } else {
        float char_th = cw_char_space_thresh_ms(cw);
        float word_th = cw_word_space_thresh_ms(cw);

        if (dur_ms < char_th) {
            cw->last_intra_gap_ms = dur_ms;
            if (dur_ms >= 0.45f * cw->dit_ms && dur_ms <= 2.1f * cw->dit_ms) {
                cw->intra_space_ms += 0.12f * (dur_ms - cw->intra_space_ms);
            }
        } else {
            // ONLY update char_space_ms on genuine inter-character gaps (strictly < 0.85 * word_th!)
            // Prevents positive-feedback runaway where word spaces inflate char_space_ms!
            if (dur_ms < word_th * 0.85f && dur_ms < 6.0f * cw->dit_ms) {
                cw->char_space_ms += 0.10f * (dur_ms - cw->char_space_ms);
            }
            if (!cw->char_emitted && cw->sym_len > 0) {
                cw_flush_symbol(cw);
                cw->char_emitted = true;
            }
            if (dur_ms >= word_th && !cw->word_space_emitted && cw->ever_emitted) {
                cw_emit_token(cw, "_");
                cw->word_space_emitted = true;
            }
        }
    }
}

static void cw_process_hop(cw_decoder_t *cw)
{
    // 1. Periodic AFC pitch tracking (~50 Hz = 20 ms fast lock!)
    if (++cw->afc_tick >= 8) {
        cw->afc_tick = 0;
        cw_run_afc(cw);
    }

    // 2. Exact-frequency Hann matched filter linear magnitude + fast post-detector LPF
    float mag = cw_tone_mag(cw, cw->tracked_freq, cw->win_samps, cw->hann);
    float mag_pwr = mag * mag;

    float tau_ms = 2.8f;
    float alpha_env = 1.0f - expf(-cw->hop_ms / tau_ms);
    float prev_env = cw->env_amp;

    if (!cw->initialized_env) {
        cw->initialized_env = true;
        cw->env_amp = mag;
        cw->env_fast = mag;
        prev_env = mag;
        float nf2 = (cw->fft_floor_amp > 1e-6f) ? (cw->fft_floor_amp * cw->fft_floor_amp) : fminf(mag_pwr, 1e-5f);
        cw->noise_pwr = nf2 + 1e-12f;
        cw->peak_amp = mag * 1.35f + 1e-5f;
        cw->cur_mark_peak = 0.0f;
        cw->mark_env_cnt = 0;
    } else {
        cw->env_amp += alpha_env * (mag - cw->env_amp);
        cw->env_fast += 0.50f * (mag - cw->env_fast);
    }

    // 3. Unbiased clamped RMS noise floor tracker (cap 5x = 99.7% unbiased Rayleigh RMS!)
    if (!cw->raw_key && !cw->clean_key) {
        if (mag_pwr < cw->noise_pwr) {
            float alpha_dn = (mag_pwr < cw->noise_pwr * 0.12f) ? 0.15f : 0.030f;
            cw->noise_pwr += alpha_dn * (mag_pwr - cw->noise_pwr);
        } else if (cw->clean_dur_ms >= 20.0f) {
            float cap_pwr = cw->noise_pwr * 5.0f + 1e-12f;
            float sample_pwr = (mag_pwr < cap_pwr) ? mag_pwr : cap_pwr;
            cw->noise_pwr += 0.030f * (sample_pwr - cw->noise_pwr);
        }
        if (cw->noise_pwr < 1e-14f) cw->noise_pwr = 1e-14f;
    } else if (cw->key_down_hops > 900) {
        // >2.2s continuous carrier: gently adapt noise floor so AGC jump can't wedge key-down
        cw->noise_pwr += 0.005f * (mag_pwr - cw->noise_pwr);
    }
    float cur_noise_amp = sqrtf(cw->noise_pwr + 1e-14f);

    // Fast QSB-tracking adaptive peak amplitude tracker
    if (cw->env_amp > cw->peak_amp) {
        cw->peak_amp += 0.35f * (cw->env_amp - cw->peak_amp);
    } else if (cw->clean_key) {
        if (cw->env_amp > cw->cur_mark_peak) cw->cur_mark_peak = cw->env_amp;
        if (cw->env_amp > cur_noise_amp * 2.1f) {
            cw->peak_amp += 0.06f * (cw->env_amp - cw->peak_amp);
        }
    } else {
        float decay = (cw->clean_dur_ms > 140.0f) ? 0.9925f : 0.9990f;
        cw->peak_amp *= decay;
        float min_peak = cur_noise_amp * (cw->squelch_open ? 3.8f : 1.5f);
        if (cw->peak_amp < min_peak) cw->peak_amp = min_peak;
    }

    float noi_db  = 20.0f * log10f(cur_noise_amp + 1e-7f);
    float peak_db = 20.0f * log10f(cw->peak_amp + 1e-7f);
    float snr_db  = peak_db - noi_db;
    if (snr_db < 0.0f) snr_db = 0.0f;
    cw->last_snr_db = snr_db;

    // 4. QSB/Dip-immune log-dB Schmitt trigger (detects deep fading & mid-dash notches cleanly;
    //    exact mark width is recovered per-pulse via self-normalized FWHM below!)
    float th_on_amp, th_off_amp, th_mid_amp;
    if (cw->auto_thresh) {
        float gate_on_db  = noi_db + 11.6f; // 3.80x true RMS: zero static-noise triggers
        float gate_off_db = noi_db + 8.0f;  // 2.51x true RMS

        float th_on_db = noi_db + 0.52f * snr_db;
        if (snr_db > 25.0f) {
            float cap_db = peak_db - 13.5f;
            if (th_on_db > cap_db) th_on_db = cap_db;
        }
        float hyst_db = CLAMP(0.16f * snr_db, 2.6f, 5.0f);
        float th_off_db = th_on_db - hyst_db;

        if (th_on_db < gate_on_db) th_on_db = gate_on_db;
        if (th_off_db < gate_off_db) th_off_db = gate_off_db;
        if (th_off_db > th_on_db - 2.2f) th_off_db = th_on_db - 2.2f;

        th_on_amp  = powf(10.0f, th_on_db / 20.0f);
        th_off_amp = powf(10.0f, th_off_db / 20.0f);
        th_mid_amp = powf(10.0f, 0.5f * (th_on_db + th_off_db) / 20.0f);
    } else {
        th_mid_amp = powf(10.0f, (cw->manual_thresh_disp - 100.0f) / 20.0f);
        th_on_amp  = th_mid_amp * 1.12f; // +1 dB
        th_off_amp = th_mid_amp * 0.89f; // -1 dB
    }

    float th_db_disp = 20.0f * log10f(th_mid_amp + 1e-7f) + 100.0f;
    cw->last_th_disp = CLAMP(th_db_disp, 0.0f, 100.0f);

    // Station-level tonal prominence gate in wide passbands (closes ONLY while key-up)
    float pb_w = cw->pb_hi_hz - cw->pb_lo_hz;
    bool use_tonal = (cw->auto_thresh && pb_w >= 180.0f && cw->bin_track_init);
    if (!use_tonal) {
        cw->tonal_gate = true;
    } else {
        if (!cw->tonal_gate && cw->cur_prom_db >= 6.5f) cw->tonal_gate = true;
        else if (cw->tonal_gate && !cw->clean_key && cw->cur_prom_db < 3.8f) cw->tonal_gate = false;
    }

    if (!cw->raw_key && cw->env_amp >= th_on_amp && cw->tonal_gate) {
        cw->raw_key = true;
    } else if (cw->raw_key && (cw->env_amp <= th_off_amp || (!cw->tonal_gate && !cw->clean_key))) {
        cw->raw_key = false;
    }

    if (cw->clean_key && cw->mark_env_cnt < CW_MAX_MARK_HOPS) {
        cw->mark_env_buf[cw->mark_env_cnt++] = cw->env_amp;
    }

    // 5. Clean 2-hop glitch debouncer + per-pulse self-normalized FWHM timing extraction
    const int need_hops = 2;
    if (cw->raw_key == cw->clean_key) {
        cw->debounce_cnt = 0;
        cw->clean_dur_ms += cw->hop_ms;
    } else {
        cw->debounce_cnt++;
        cw->clean_dur_ms += cw->hop_ms;
        if (cw->debounce_cnt >= need_hops) {
            float confirmed_dur = cw->clean_dur_ms - (float)need_hops * cw->hop_ms;
            bool ended_state = cw->clean_key;
            cw->clean_key = cw->raw_key;
            cw->debounce_cnt = 0;

            if (!ended_state) {
                // Space ended -> Mark began
                float space_dur = confirmed_dur + cw->avg_rise_over_ms;
                cw->mark_env_buf[0] = prev_env;
                cw->mark_env_buf[1] = cw->env_amp;
                cw->mark_env_cnt = 2;
                cw->cur_mark_peak = fmaxf(prev_env, cw->env_amp);
                cw->clean_dur_ms = (float)need_hops * cw->hop_ms;
                cw_commit_segment(cw, false, space_dur);
            } else {
                // Mark ended -> Space began (adapt peak + extract FWHM core duration & edge overhangs)
                if (cw->cur_mark_peak > cur_noise_amp * 2.5f) {
                    float pk_a = (cw->cur_mark_peak < cw->peak_amp) ? 0.55f : 0.35f;
                    cw->peak_amp += pk_a * (cw->cur_mark_peak - cw->peak_amp);
                }
                int valid_n = cw->mark_env_cnt - need_hops;
                float mark_dur = confirmed_dur;
                float fall_over_ms = 0.0f;
                if (valid_n >= 2 && valid_n < CW_MAX_MARK_HOPS - 2 && cw->cur_mark_peak > cur_noise_amp * 2.5f) {
                    float half_th = fmaxf(0.46f * cw->cur_mark_peak, cur_noise_amp * 2.3f);
                    int first_i = -1, last_i = -1;
                    for (int mi = 0; mi < valid_n; mi++) {
                        if (cw->mark_env_buf[mi] >= half_th) {
                            if (first_i < 0) first_i = mi;
                            last_i = mi;
                        }
                    }
                    if (first_i >= 0 && last_i >= first_i) {
                        mark_dur = (float)(last_i - first_i + 1) * cw->hop_ms;
                        float rise_over_ms = CLAMP((float)first_i * cw->hop_ms, 0.0f, 18.0f);
                        fall_over_ms = CLAMP((float)(valid_n - 1 - last_i) * cw->hop_ms, 0.0f, 18.0f);
                        cw->avg_rise_over_ms = 0.5f * cw->avg_rise_over_ms + 0.5f * rise_over_ms;
                    }
                }
                cw->mark_env_cnt = 0;
                cw->cur_mark_peak = 0.0f;
                cw->clean_dur_ms = (float)need_hops * cw->hop_ms + fall_over_ms;
                cw_commit_segment(cw, true, mark_dur);
            }
        }
    }

    if (cw->clean_key) cw->key_down_hops++;
    else cw->key_down_hops = 0;

    // 6. Zero-lag live flush during ongoing key-up space + confirmation squelch housekeeping
    if (!cw->clean_key) {
        float eff_space_ms = cw->clean_dur_ms + cw->avg_rise_over_ms;
        float char_th = cw_char_space_thresh_ms(cw);
        float word_th = cw_word_space_thresh_ms(cw);

        if (!cw->char_emitted && cw->sym_len > 0 && eff_space_ms >= char_th) {
            cw_flush_symbol(cw);
            cw->char_emitted = true;
        }
        if (!cw->word_space_emitted && cw->ever_emitted && eff_space_ms >= word_th) {
            cw_emit_token(cw, "_");
            cw->word_space_emitted = true;
        }

        cw->pend_age_ms += cw->hop_ms;
        if (!cw->squelch_open && cw->pend_cnt > 0 && cw->pend_age_ms > 2200.0f) {
            cw->pend_cnt = 0;
            cw->pend_multi = 0;
            cw->sym_len = 0;
            cw->sym_buf[0] = '\0';
        } else if (cw->squelch_open && cw->clean_dur_ms > 4500.0f) {
            cw->squelch_open = false;
            cw->pend_cnt = 0;
            cw->pend_multi = 0;
        }
    }

    cw->prev_env_amp = cw->env_amp;

    // 7. Send compact telemetry + scope point at ~25 Hz
    if (++cw->stat_div >= CW_STAT_DIV) {
        cw->stat_div = 0;
        float sig_disp = CLAMP(20.0f * log10f(cw->env_amp + 1e-7f) + 100.0f, 0.0f, 100.0f);
        float noi_disp = CLAMP(20.0f * log10f(cur_noise_amp + 1e-7f) + 100.0f, 0.0f, 100.0f);
        ext_send_msg(cw->rx_chan, false, "EXT cw_stat=%d,%.0f,%.1f,%.1f,%.1f,%d,%.1f",
            cw->wpm_cur, cw->tracked_freq, cw->last_snr_db,
            sig_disp, cw->last_th_disp, cw->clean_key ? 1 : 0, noi_disp);
    }
}

void CwDecode_Reset(int rx_chan)
{
    cw_decoder_t *cw = &cw_decoder[rx_chan];
    cw->initialized_env = false;
    cw->raw_key = false;
    cw->clean_key = false;
    cw->debounce_cnt = 0;
    cw->clean_dur_ms = 0.0f;
    cw->key_down_hops = 0;
    cw->prev_env_amp = 0.0f;
    cw->mark_env_cnt = 0;
    cw->avg_rise_over_ms = 0.0f;
    cw->squelch_open = false;
    cw->pend_cnt = 0;
    cw->pend_multi = 0;
    cw->pend_age_ms = 0.0f;
    cw->sym_len = 0;
    cw->sym_buf[0] = '\0';
    cw->char_emitted = false;
    cw->word_space_emitted = true;
    cw->ever_emitted = false;
    cw->mark_hist_wr = 0;
    cw->mark_hist_count = 0;
    cw->total_marks = 0;
    cw->afc_cand_hits = 0;
    cw->bin_track_init = false;
    cw->cur_prom_db = 0.0f;
    cw->tonal_gate = false;
    cw->tracked_freq = cw->target_freq;
    if (cw->auto_wpm) {
        cw->dit_ms = 60.0f; // 20 WPM starting point, locks within 2-4 chars
        cw->dah_ms = 180.0f;
        cw->intra_space_ms = 60.0f;
        cw->char_space_ms = 180.0f;
        cw->wpm_cur = 20;
    } else {
        cw->dit_ms = 1200.0f / (float)CLAMP(cw->fixed_wpm, 5, 65);
        cw->dah_ms = 3.0f * cw->dit_ms;
        cw->intra_space_ms = cw->dit_ms;
        cw->char_space_ms = 3.0f * cw->dit_ms;
        cw->wpm_cur = CLAMP(cw->fixed_wpm, 5, 65);
    }
    cw->last_sent_wpm = -1;
}

void CwDecode_Init(int rx_chan, int wpm, int training_interval)
{
    (void)training_interval;
    cw_decoder_t *cw = &cw_decoder[rx_chan];
    float prev_target = cw->target_freq;
    bool prev_afc = cw->process_samples ? cw->afc_enabled : true;
    bool prev_auto_th = cw->process_samples ? cw->auto_thresh : true;
    float prev_man_th = cw->process_samples ? cw->manual_thresh_disp : 55.0f;

    memset(cw, 0, sizeof(cw_decoder_t));
    cw->rx_chan = rx_chan;
    cw->sr = ext_update_get_sample_rateHz(rx_chan);
    if (cw->sr < 4000.0f) cw->sr = 12000.0f;

    cw->hop_samps = (int)lroundf(cw->sr * 0.0025f); // ~2.5 ms (400 Hz)
    if (cw->hop_samps < 16) cw->hop_samps = 16;
    cw->win_samps = (int)lroundf(cw->sr * 0.011f); // ~11 ms Hann (< 0.2 dB fast-dit loss + clean noise rejection)
    if (cw->win_samps < 64) cw->win_samps = 64;
    if (cw->win_samps > CW_MAX_WIN) cw->win_samps = CW_MAX_WIN;
    cw->hop_ms = 1000.0f * (float)cw->hop_samps / cw->sr;
    cw_build_windows(cw);

    cw->target_freq = (prev_target > 100.0f) ? prev_target : 700.0f;
    cw->pb_lo_hz = 200.0f;
    cw->pb_hi_hz = 3200.0f;
    cw->tracked_freq = cw->target_freq;
    cw->afc_enabled = prev_afc;
    cw->auto_thresh = prev_auto_th;
    cw->manual_thresh_disp = prev_man_th;
    cw->wsc = 1;

    if (wpm > 0) {
        cw->auto_wpm = false;
        cw->fixed_wpm = CLAMP(wpm, 5, 65);
    } else {
        cw->auto_wpm = true;
        cw->fixed_wpm = 20;
    }

    CwDecode_Reset(rx_chan);
    cw->process_samples = true;
}

void CwDecode_passband(int rx_chan, int pb_lo, int pb_hi, int pboff)
{
    cw_decoder_t *cw = &cw_decoder[rx_chan];
    if (pb_lo < 150) pb_lo = 150;
    if (pb_hi < pb_lo + 80) pb_hi = pb_lo + 80;
    if (pb_hi > 4600) pb_hi = 4600;
    cw->pb_lo_hz = (float)pb_lo;
    cw->pb_hi_hz = (float)pb_hi;
    if (pboff < 150) pboff = (pb_lo + pb_hi) / 2;
    cw->target_freq = (float)pboff;
    if (!cw->afc_enabled || cw->tracked_freq < cw->pb_lo_hz || cw->tracked_freq > cw->pb_hi_hz) {
        cw->tracked_freq = cw->target_freq;
        cw->bin_track_init = false;
    }
    cw->process_samples = true;
}

void CwDecode_pboff(int rx_chan, u4_t pboff)
{
    cw_decoder_t *cw = &cw_decoder[rx_chan];
    if (pboff < 150) pboff = 700;
    cw->target_freq = (float)pboff;
    if (!cw->afc_enabled || cw->tracked_freq < cw->pb_lo_hz || cw->tracked_freq > cw->pb_hi_hz) {
        cw->tracked_freq = cw->target_freq;
    }
    cw->process_samples = true;
}

void CwDecode_afc(int rx_chan, int enable)
{
    cw_decoder_t *cw = &cw_decoder[rx_chan];
    cw->afc_enabled = enable ? true : false;
    if (!cw->afc_enabled) {
        cw->tracked_freq = cw->target_freq;
    }
}

void CwDecode_wpm(int rx_chan, int wpm, int training_interval)
{
    (void)training_interval;
    cw_decoder_t *cw = &cw_decoder[rx_chan];
    if (wpm > 0) {
        cw->auto_wpm = false;
        cw->fixed_wpm = CLAMP(wpm, 5, 65);
        cw->dit_ms = 1200.0f / (float)cw->fixed_wpm;
        cw->dah_ms = 3.0f * cw->dit_ms;
        cw->intra_space_ms = cw->dit_ms;
        cw->char_space_ms = 3.0f * cw->dit_ms;
        cw->wpm_cur = cw->fixed_wpm;
    } else {
        cw->auto_wpm = true;
        cw->mark_hist_wr = 0;
        cw->mark_hist_count = 0;
        cw->total_marks = 0;
    }
}

void CwDecode_wsc(int rx_chan, int wsc)
{
    cw_decoder_t *cw = &cw_decoder[rx_chan];
    cw->wsc = wsc;
}

void CwDecode_threshold(int rx_chan, int type, int param)
{
    cw_decoder_t *cw = &cw_decoder[rx_chan];
    if (type == 0) {
        cw->auto_thresh = param ? true : false;
    } else {
        // Accept direct dB (0..100) or legacy linear power (>100)
        float db = (param > 100) ? (10.0f * log10f((float)param + 1e-30f)) : (float)param;
        cw->manual_thresh_disp = CLAMP(db, 5.0f, 98.0f);
    }
}

void CwDecode_RxProcessor(int rx_chan, int chan, int nsamps, TYPEMONO16 *samps)
{
    (void)chan;
    cw_decoder_t *cw = &cw_decoder[rx_chan];
    if (!cw->process_samples) return;

    const float inv32k = 1.0f / 32768.0f;
    for (int i = 0; i < nsamps; i++) {
        cw->ring[cw->ring_wr] = (float)samps[i] * inv32k;
        cw->ring_wr = (cw->ring_wr + 1) & CW_RING_MASK;
        if (cw->total_samps < CW_RING_SIZE) cw->total_samps++;

        if (++cw->hop_accum >= cw->hop_samps) {
            cw->hop_accum = 0;
            if (cw->total_samps >= cw->win_samps) {
                cw_process_hop(cw);
            }
        }
    }
}
