/*
 * OpenSDR Multi-Channel Adaptive CW Skimmer
 * Replaces legacy Latin-only Bayes HSMM with up to 12 simultaneous real-time
 * Hann matched-filter + clamped-RMS Schmitt + bimodal WPM CW channels.
 * Emits raw Morse tokens (supporting full International Latin & Russian Cyrillic).
 */

#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <stdint.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef std::function<void(int freq_hz, const char* tok, int wpm)> SkimmerTokenCallback;

class CwSkimmer {
public:
    explicit CwSkimmer(int sampleRate) : sr((float)(sampleRate > 4000 ? sampleRate : 12000))
    {
        hop_samps = std::max(16, (int)lroundf(sr * 0.0025f));
        win_samps = std::max(64, std::min((int)MAX_WIN, (int)lroundf(sr * 0.011f)));
        hop_ms = 1000.0f * (float)hop_samps / sr;
        buildWindows();
        reset();
    }

    ~CwSkimmer() {}

    void reset()
    {
        ring_wr = 0;
        hop_accum = 0;
        total_samps = 0;
        scan_tick = 0;
        bin_init = false;
        std::memset(ring, 0, sizeof(ring));
        std::memset(bin_peak_db, 0, sizeof(bin_peak_db));
        std::memset(bin_min_db, 0, sizeof(bin_min_db));
        for (int i = 0; i < MAX_TRACKS; ++i) {
            tracks[i].active = false;
        }
    }

    void SetTokenCallback(SkimmerTokenCallback cb) { tok_cb = cb; }

    void AddSamples(const int16_t* samples, size_t count)
    {
        const float inv32k = 1.0f / 32768.0f;
        for (size_t i = 0; i < count; ++i) {
            ring[ring_wr] = (float)samples[i] * inv32k;
            ring_wr = (ring_wr + 1) & RING_MASK;
            if (total_samps < RING_SIZE) total_samps++;
            if (++hop_accum >= hop_samps) {
                hop_accum = 0;
                if (total_samps >= win_samps) stepHop();
            }
        }
    }

private:
    enum {
        RING_SIZE = 1024,
        RING_MASK = RING_SIZE - 1,
        MAX_WIN = 320,
        FFT_N = 512,
        MAX_TRACKS = 12,
        MARK_HIST_MAX = 14,
        MAX_MARK_HOPS = 512,
        MAX_SYM = 12
    };

    struct Track {
        bool active;
        float freq_hz;
        int idle_hops;
        int miss_scans;

        bool env_init;
        float init_floor_amp;
        float env_amp;
        float noise_pwr;
        float peak_amp;
        float cur_mark_peak;
        float prev_env_amp;
        float mark_env_buf[MAX_MARK_HOPS];
        int mark_env_cnt;
        float avg_rise_over_ms;
        int key_down_hops;

        bool raw_key;
        bool clean_key;
        int debounce_cnt;
        float clean_dur_ms;

        float dit_ms;
        float dah_ms;
        float intra_space_ms;
        float char_space_ms;
        int wpm;
        float mark_hist[MARK_HIST_MAX];
        int mark_wr;
        int mark_cnt;
        int total_marks;

        char sym_buf[MAX_SYM + 1];
        float sym_gaps[MAX_SYM];
        int sym_len;
        float last_intra_gap_ms;
        bool char_emitted;
        bool word_emitted;
        bool ever_emitted;

        bool confirmed;
        char pend_tok[4][MAX_SYM + 1];
        int pend_cnt;
        int pend_multi;
    };

    float sr;
    int hop_samps;
    int win_samps;
    float hop_ms;

    float hann[MAX_WIN];
    float hann_fft[FFT_N];
    float ring[RING_SIZE];
    int ring_wr;
    int hop_accum;
    int total_samps;
    int scan_tick;

    float bin_peak_db[FFT_N / 2];
    float bin_min_db[FFT_N / 2];
    bool bin_init;

    Track tracks[MAX_TRACKS];
    SkimmerTokenCallback tok_cb;

    static bool isValidMorse(const char* pat, int len)
    {
        static const char* const tbl[] = {
            ".", "-", "..", ".-", "-.", "--",
            "...", "..-", ".-.", ".--", "-..", "-.-", "--.", "---",
            "....", "...-", "..-.", ".-..", ".--.", ".---",
            "-...", "-..-", "-.-.", "-.--", "--..", "--.-",
            "---.", "----", "..--", ".-.-",         // Cyrillic Ч Ш Ю Я
            ".....", "....-", "...--", "..---", ".----",
            "-....", "--...", "---..", "----.", "-----",
            "..-..", "--.--",                       // Cyrillic Э Ъ
            "-...-", "-..-.", ".-.-.", "-.-.-", ".-...", "-.--.", "...-.",
            "..--..", ".-.-.-", "--..--", "---...", "-....-", ".----.",
            ".-..-.", ".--.-.", "-.-.--", "-.--.-", "-.-.-.", "..--.-", "...-.-",
            "-...-.-", "........"
        };
        if (len <= 0 || len > 8) return false;
        for (size_t i = 0; i < sizeof(tbl) / sizeof(tbl[0]); ++i) {
            const char* m = tbl[i];
            int j = 0;
            while (j < len && m[j] == pat[j]) j++;
            if (j == len && m[j] == '\0') return true;
        }
        return false;
    }

    static float clampf(float v, float lo, float hi)
    {
        return (v < lo) ? lo : ((v > hi) ? hi : v);
    }

    void buildWindows()
    {
        double sum = 0.0;
        for (int i = 0; i < win_samps; ++i) {
            double w = 0.5 * (1.0 - cos(2.0 * M_PI * i / (double)(win_samps - 1)));
            hann[i] = (float)w;
            sum += w;
        }
        float sc = (sum > 0.0) ? (float)(2.0 / sum) : 1.0f;
        for (int i = 0; i < win_samps; ++i) hann[i] *= sc;

        double sumf = 0.0;
        for (int i = 0; i < FFT_N; ++i) {
            double w = 0.5 * (1.0 - cos(2.0 * M_PI * i / (double)(FFT_N - 1)));
            hann_fft[i] = (float)w;
            sumf += w;
        }
        float scf = (sumf > 0.0) ? (float)(2.0 / sumf) : 1.0f;
        for (int i = 0; i < FFT_N; ++i) hann_fft[i] *= scf;
    }

    static void fft512(float* re, float* im)
    {
        const int N = FFT_N;
        int j = 0;
        for (int i = 1; i < N; ++i) {
            int bit = N >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) {
                std::swap(re[i], re[j]);
                std::swap(im[i], im[j]);
            }
        }
        for (int len = 2; len <= N; len <<= 1) {
            double ang = -2.0 * M_PI / (double)len;
            float wlen_r = (float)cos(ang), wlen_i = (float)sin(ang);
            int half = len >> 1;
            for (int i = 0; i < N; i += len) {
                float wr = 1.0f, wi = 0.0f;
                for (int k = 0; k < half; ++k) {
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

    float toneMag(float freq_hz) const
    {
        if (freq_hz < 120.0f || freq_hz > sr * 0.44f) return 0.0f;
        const double omega = 2.0 * M_PI * (double)freq_hz / (double)sr;
        const float cs = (float)cos(omega), ss = (float)sin(omega);
        float c = 1.0f, s = 0.0f, re = 0.0f, im = 0.0f;
        int idx = (ring_wr - win_samps) & RING_MASK;
        for (int i = 0; i < win_samps; ++i) {
            float xw = ring[idx] * hann[i];
            re += xw * c;
            im += xw * s;
            float nc = c * cs - s * ss;
            float ns = s * cs + c * ss;
            c = nc; s = ns;
            idx = (idx + 1) & RING_MASK;
        }
        return sqrtf(re * re + im * im);
    }

    void initTrack(Track& t, float freq_hz, float floor_amp)
    {
        std::memset(&t, 0, sizeof(Track));
        t.active = true;
        t.freq_hz = freq_hz;
        t.init_floor_amp = std::max(floor_amp, 1e-6f);
        t.dit_ms = 60.0f;
        t.dah_ms = 180.0f;
        t.intra_space_ms = 60.0f;
        t.char_space_ms = 180.0f;
        t.wpm = 20;
        t.word_emitted = true;
    }

    void scanSpectrum()
    {
        if (total_samps < FFT_N) return;
        float re[FFT_N], im[FFT_N];
        int idx = (ring_wr - FFT_N) & RING_MASK;
        for (int i = 0; i < FFT_N; ++i) {
            re[i] = ring[idx] * hann_fft[i];
            im[i] = 0.0f;
            idx = (idx + 1) & RING_MASK;
        }
        fft512(re, im);

        const float bin_hz = sr / (float)FFT_N;
        int b_lo = std::max(8, (int)floorf(200.0f / bin_hz));
        int b_hi = std::min((FFT_N / 2) - 4, (int)ceilf(std::min(4400.0f, sr * 0.42f) / bin_hz));
        int nb = b_hi - b_lo + 1;
        if (nb < 6) return;

        float spec_db[FFT_N / 2];
        float sorted[FFT_N / 2];
        for (int b = b_lo; b <= b_hi; ++b) {
            float db = 20.0f * log10f(sqrtf(re[b] * re[b] + im[b] * im[b]) + 1e-7f);
            spec_db[b] = db;
            sorted[b - b_lo] = db;
            if (!bin_init) {
                bin_peak_db[b] = db;
                bin_min_db[b] = db;
            } else {
                if (db > bin_peak_db[b]) bin_peak_db[b] += 0.45f * (db - bin_peak_db[b]);
                else bin_peak_db[b] -= 0.22f;
                if (db < bin_min_db[b]) bin_min_db[b] += 0.18f * (db - bin_min_db[b]);
                else bin_min_db[b] += 0.22f;
                if (bin_min_db[b] > bin_peak_db[b]) bin_min_db[b] = bin_peak_db[b];
            }
        }
        bin_init = true;

        std::sort(sorted, sorted + nb);
        float floor_db = sorted[(int)(nb * 0.35f)];
        float floor_amp = powf(10.0f, floor_db / 20.0f) * sqrtf((float)FFT_N / (float)win_samps);

        float sorted_pk[FFT_N / 2];
        for (int b = b_lo; b <= b_hi; ++b) sorted_pk[b - b_lo] = bin_peak_db[b];
        std::sort(sorted_pk, sorted_pk + nb);
        float peak_floor_db = sorted_pk[(int)(nb * 0.40f)];

        struct Cand { int bin; float freq; float prom; float score; };
        Cand cands[64];
        int nc = 0;

        for (int b = b_lo + 1; b < b_hi && nc < 64; ++b) {
            float pk = bin_peak_db[b];
            if (pk < bin_peak_db[b - 1] || pk < bin_peak_db[b + 1]) continue;
            float prom = pk - peak_floor_db;
            float swing = bin_peak_db[b] - bin_min_db[b];
            // Must be prominent above peak floor AND actually keyed (rejects static noise & steady carriers)
            if (prom < 8.5f || swing < 8.5f) continue;

            // Local narrowband prominence check: rejects wideband QRM / voice / RTTY / FT8 plateaus
            float loc[20];
            int nl = 0;
            for (int d = -10; d <= 10; ++d) {
                if (d >= -2 && d <= 2) continue;
                int bi = b + d;
                if (bi >= b_lo && bi <= b_hi) loc[nl++] = bin_peak_db[bi];
            }
            if (nl >= 6) {
                std::sort(loc, loc + nl);
                float loc_floor = loc[(int)(nl * 0.40f)];
                if ((pk - loc_floor) < 9.5f) continue;
            }

            float pf = (float)b * bin_hz;
            bool live_on = (spec_db[b] - floor_db) >= 10.0f;
            float y0 = live_on ? spec_db[b - 1] : bin_peak_db[b - 1];
            float y1 = live_on ? spec_db[b]     : bin_peak_db[b];
            float y2 = live_on ? spec_db[b + 1] : bin_peak_db[b + 1];
            float denom = y0 - 2.0f * y1 + y2;
            if (fabsf(denom) > 1e-4f) pf += clampf(0.5f * (y0 - y2) / denom, -0.5f, 0.5f) * bin_hz;

            cands[nc++] = { b, pf, prom, prom + 1.2f * clampf(swing, 0.0f, 30.0f) };
        }

        std::sort(cands, cands + nc, [](const Cand& a, const Cand& b) { return a.score > b.score; });

        bool seen[MAX_TRACKS] = {};
        float chosen_f[MAX_TRACKS];
        float chosen_p[MAX_TRACKS];
        int nchosen = 0;

        for (int i = 0; i < nc && nchosen < MAX_TRACKS; ++i) {
            bool too_close = false;
            for (int j = 0; j < nchosen; ++j) {
                float df = fabsf(cands[i].freq - chosen_f[j]);
                float min_sep = (chosen_p[j] - cands[i].prom >= 12.0f) ? 185.0f : 90.0f;
                if (df < min_sep) { too_close = true; break; }
            }
            if (too_close) continue;

            // Match existing track within +/- 55 Hz
            int match = -1;
            for (int t = 0; t < MAX_TRACKS; ++t) {
                if (tracks[t].active && !seen[t] && fabsf(tracks[t].freq_hz - cands[i].freq) < 55.0f) {
                    match = t;
                    break;
                }
            }
            if (match >= 0) {
                if ((spec_db[cands[i].bin] - floor_db) >= 10.0f) {
                    tracks[match].freq_hz += 0.22f * (cands[i].freq - tracks[match].freq_hz);
                }
                tracks[match].miss_scans = 0;
                seen[match] = true;
                chosen_f[nchosen] = tracks[match].freq_hz;
                chosen_p[nchosen] = cands[i].prom;
                nchosen++;
            } else {
                // Allocate free track slot
                int slot = -1;
                for (int t = 0; t < MAX_TRACKS; ++t) {
                    if (!tracks[t].active) { slot = t; break; }
                }
                if (slot >= 0) {
                    initTrack(tracks[slot], cands[i].freq, floor_amp);
                    seen[slot] = true;
                    chosen_f[nchosen] = cands[i].freq;
                    chosen_p[nchosen] = cands[i].prom;
                    nchosen++;
                }
            }
        }

        for (int t = 0; t < MAX_TRACKS; ++t) {
            if (!tracks[t].active || seen[t]) continue;
            if (++tracks[t].miss_scans >= 75) { // ~1.5s gone -> retire track
                tracks[t].active = false;
            }
        }
    }

    void updateWpm(Track& t, float mark_ms)
    {
        if (mark_ms < 14.0f || mark_ms > 700.0f) return;
        if (t.mark_cnt >= 6 && mark_ms > t.dah_ms * 3.2f && mark_ms > 450.0f) return;

        float prev_dit = t.dit_ms;

        t.mark_hist[t.mark_wr] = mark_ms;
        t.mark_wr = (t.mark_wr + 1) % MARK_HIST_MAX;
        if (t.mark_cnt < MARK_HIST_MAX) t.mark_cnt++;
        t.total_marks++;

        int n = t.mark_cnt;
        if (n < 2) return;
        float logs[MARK_HIST_MAX];
        for (int i = 0; i < n; ++i) logs[i] = logf(t.mark_hist[i]);
        std::sort(logs, logs + n);

        if (n < 4) {
            float r = expf(logs[n - 1] - logs[0]);
            if (r >= 2.0f && r <= 5.0f) {
                t.dit_ms = clampf(expf(logs[0]), 16.0f, 240.0f);
                t.dah_ms = clampf(expf(logs[n - 1]), t.dit_ms * 2.2f, t.dit_ms * 4.2f);
                t.intra_space_ms = t.dit_ms;
                t.char_space_ms = t.dah_ms;
                t.wpm = (int)clampf(lroundf(1200.0f / t.dit_ms), 5.0f, 65.0f);
            }
            return;
        }

        double pref[MARK_HIST_MAX + 1] = {0}, pref2[MARK_HIST_MAX + 1] = {0};
        for (int i = 0; i < n; ++i) {
            pref[i + 1] = pref[i] + logs[i];
            pref2[i + 1] = pref2[i] + (double)logs[i] * logs[i];
        }
        double best_sse = 1e30;
        float blo = 0, bhi = 0;
        bool found = false;
        int ms = (n >= 10) ? 2 : 1;
        for (int k = ms; k <= n - ms; ++k) {
            double mlo = pref[k] / k, mhi = (pref[n] - pref[k]) / (n - k);
            double r = exp(mhi - mlo);
            if (r < 2.10 || r > 4.5) continue;
            double sse = (pref2[k] - pref[k] * pref[k] / k) +
                         ((pref2[n] - pref2[k]) - (pref[n] - pref[k]) * (pref[n] - pref[k]) / (n - k));
            if (sse < best_sse) { best_sse = sse; blo = (float)exp(mlo); bhi = (float)exp(mhi); found = true; }
        }
        if (found) {
            float ed = clampf(blo, 16.0f, 240.0f);
            float eh = clampf(bhi, ed * 2.2f, ed * 4.2f);
            float a = (t.total_marks <= 8) ? 0.75f : 0.42f;
            t.dit_ms = clampf(t.dit_ms + a * (ed - t.dit_ms), 16.0f, 240.0f);
            t.dah_ms = clampf(t.dah_ms + a * (eh - t.dah_ms), t.dit_ms * 2.2f, t.dit_ms * 4.2f);
            t.wpm = (int)clampf(lroundf(1200.0f / t.dit_ms), 5.0f, 65.0f);
        } else if (n >= 4 && expf(logs[n - 1] - logs[0]) < 1.85f) {
            float med = expf(logs[n / 2]);
            if (med < t.dit_ms * 0.74f) {
                t.dit_ms = clampf(0.35f * t.dit_ms + 0.65f * med, 16.0f, 240.0f);
                t.dah_ms = 3.0f * t.dit_ms;
                t.wpm = (int)clampf(lroundf(1200.0f / t.dit_ms), 5.0f, 65.0f);
            } else if (med > t.dah_ms * 1.32f) {
                t.dah_ms = clampf(0.35f * t.dah_ms + 0.65f * med, 48.0f, 720.0f);
                t.dit_ms = t.dah_ms / 3.0f;
                t.wpm = (int)clampf(lroundf(1200.0f / t.dit_ms), 5.0f, 65.0f);
            }
        }

        if (prev_dit > 1.0f && fabsf(t.dit_ms - prev_dit) > 0.01f * prev_dit) {
            float rd = t.dit_ms / prev_dit;
            t.intra_space_ms = clampf(t.intra_space_ms * rd, 0.5f * t.dit_ms, 1.8f * t.dit_ms);
            t.char_space_ms  = clampf(t.char_space_ms  * rd, 2.0f * t.dit_ms, 5.0f * t.dit_ms);
        }
    }

    void emitTok(Track& t, const char* tok)
    {
        if (!t.confirmed) {
            if (tok[0] == '_' && tok[1] == '\0') return;
            if (t.pend_cnt < 4) {
                std::strncpy(t.pend_tok[t.pend_cnt], tok, MAX_SYM);
                t.pend_tok[t.pend_cnt][MAX_SYM] = '\0';
                t.pend_cnt++;
                if (std::strlen(tok) >= 2) t.pend_multi++;
            }
            float noi = sqrtf(t.noise_pwr + 1e-14f);
            bool snr_ok = (t.peak_amp >= noi * 3.1f);
            if (snr_ok && (t.pend_cnt >= 3 || (t.pend_cnt >= 2 && t.pend_multi >= 1))) {
                t.confirmed = true;
                for (int i = 0; i < t.pend_cnt; ++i) {
                    if (tok_cb) tok_cb((int)lroundf(t.freq_hz), t.pend_tok[i], t.wpm);
                }
                t.pend_cnt = 0;
                t.ever_emitted = true;
            }
            return;
        }
        if (tok_cb) tok_cb((int)lroundf(t.freq_hz), tok, t.wpm);
        t.ever_emitted = true;
    }

    void flushSym(Track& t)
    {
        if (t.sym_len <= 0) return;
        t.sym_buf[t.sym_len] = '\0';
        if (isValidMorse(t.sym_buf, t.sym_len)) {
            emitTok(t, t.sym_buf);
        } else if (t.sym_len >= 2) {
            int bk = -1; float bg = -1.0f;
            for (int k = 1; k < t.sym_len; ++k) {
                if (isValidMorse(t.sym_buf, k) && isValidMorse(t.sym_buf + k, t.sym_len - k)) {
                    if (t.sym_gaps[k] > bg) { bg = t.sym_gaps[k]; bk = k; }
                }
            }
            if (bk > 0 && (bg >= t.dit_ms * 0.95f || t.sym_len >= 6)) {
                char left[MAX_SYM + 1];
                std::memcpy(left, t.sym_buf, bk); left[bk] = '\0';
                emitTok(t, left);
                emitTok(t, t.sym_buf + bk);
            }
        }
        t.sym_len = 0;
        t.sym_buf[0] = '\0';
    }

    float charTh(const Track& t) const
    {
        float base = 1.95f * t.dit_ms;
        if (t.intra_space_ms > 8.0f) {
            base = 0.70f * base + 0.30f * clampf(t.intra_space_ms * 1.9f, 1.55f * t.dit_ms, 2.45f * t.dit_ms);
        }
        return base;
    }

    float wordTh(const Track& t) const
    {
        float base = 4.8f * t.dit_ms;
        float farn = t.char_space_ms * 1.65f;
        return (farn > base) ? clampf(farn, base, 12.0f * t.dit_ms) : base;
    }

    void commitSeg(Track& t, bool is_mark, float dur_ms)
    {
        if (is_mark) {
            if (dur_ms < 15.0f || dur_ms > 1800.0f) {
                if (dur_ms > 1800.0f) t.sym_len = 0;
                return;
            }
            updateWpm(t, dur_ms);
            char el = (dur_ms < sqrtf(t.dit_ms * t.dah_ms)) ? '.' : '-';
            if (t.sym_len < MAX_SYM) {
                t.sym_gaps[t.sym_len] = (t.sym_len == 0) ? 0.0f : t.last_intra_gap_ms;
                t.sym_buf[t.sym_len++] = el;
                t.sym_buf[t.sym_len] = '\0';
            } else {
                flushSym(t);
                t.sym_gaps[0] = 0.0f;
                t.sym_buf[0] = el; t.sym_len = 1; t.sym_buf[1] = '\0';
            }
            t.char_emitted = false;
            t.word_emitted = false;
        } else {
            float ct = charTh(t), wt = wordTh(t);
            if (dur_ms < ct) {
                t.last_intra_gap_ms = dur_ms;
                if (dur_ms >= 0.45f * t.dit_ms && dur_ms <= 2.1f * t.dit_ms)
                    t.intra_space_ms += 0.12f * (dur_ms - t.intra_space_ms);
            } else {
                if (dur_ms < wt * 0.85f && dur_ms < 6.0f * t.dit_ms)
                    t.char_space_ms += 0.10f * (dur_ms - t.char_space_ms);
                if (!t.char_emitted && t.sym_len > 0) { flushSym(t); t.char_emitted = true; }
                if (dur_ms >= wt && !t.word_emitted && t.ever_emitted) { emitTok(t, "_"); t.word_emitted = true; }
            }
        }
    }

    void stepTrack(Track& t)
    {
        float mag = toneMag(t.freq_hz);
        float mag_pwr = mag * mag;
        float tau_ms = 2.8f;
        float a_env = 1.0f - expf(-hop_ms / tau_ms);
        float prev_env = t.env_amp;

        if (!t.env_init) {
            t.env_init = true;
            t.env_amp = mag;
            prev_env = mag;
            float nf = std::min(t.init_floor_amp, mag * 0.5f + 1e-6f);
            t.noise_pwr = nf * nf + 1e-12f;
            t.peak_amp = std::max(mag, nf * 2.5f) + 1e-5f;
            t.cur_mark_peak = 0.0f;
            t.mark_env_cnt = 0;
            if (mag >= nf * 3.80f) {
                t.raw_key = true;
                t.clean_key = true;
                t.mark_env_buf[0] = mag;
                t.mark_env_buf[1] = mag;
                t.mark_env_cnt = 2;
                t.cur_mark_peak = mag;
            }
        } else {
            t.env_amp += a_env * (mag - t.env_amp);
        }

        if (!t.raw_key && !t.clean_key) {
            if (mag_pwr < t.noise_pwr) {
                float an = (mag_pwr < t.noise_pwr * 0.12f) ? 0.15f : 0.030f;
                t.noise_pwr += an * (mag_pwr - t.noise_pwr);
            } else if (t.clean_dur_ms >= 20.0f) {
                float cap_pwr = t.noise_pwr * 5.0f + 1e-12f;
                float sp = (mag_pwr < cap_pwr) ? mag_pwr : cap_pwr;
                t.noise_pwr += 0.030f * (sp - t.noise_pwr);
            }
            if (t.noise_pwr < 1e-14f) t.noise_pwr = 1e-14f;
        } else if (t.key_down_hops > 900) {
            t.noise_pwr += 0.005f * (mag_pwr - t.noise_pwr);
        }
        float noi = sqrtf(t.noise_pwr + 1e-14f);

        if (t.env_amp > t.peak_amp) t.peak_amp += 0.35f * (t.env_amp - t.peak_amp);
        else if (t.clean_key) {
            if (t.env_amp > t.cur_mark_peak) t.cur_mark_peak = t.env_amp;
            if (t.env_amp > noi * 2.1f) t.peak_amp += 0.06f * (t.env_amp - t.peak_amp);
        } else {
            float decay = (t.clean_dur_ms > 140.0f) ? 0.9925f : 0.9990f;
            t.peak_amp *= decay;
            float min_pk = noi * (t.confirmed ? 3.8f : 1.5f);
            if (t.peak_amp < min_pk) t.peak_amp = min_pk;
        }

        float noi_db  = 20.0f * log10f(noi + 1e-7f);
        float peak_db = 20.0f * log10f(t.peak_amp + 1e-7f);
        float snr_db  = std::max(0.0f, peak_db - noi_db);
        float gate_on_db  = noi_db + 11.6f;
        float gate_off_db = noi_db + 8.0f;
        float th_on_db = noi_db + 0.52f * snr_db;
        if (snr_db > 25.0f) th_on_db = std::min(th_on_db, peak_db - 13.5f);
        float hyst_db = clampf(0.16f * snr_db, 2.6f, 5.0f);
        float th_off_db = th_on_db - hyst_db;
        if (th_on_db < gate_on_db) th_on_db = gate_on_db;
        if (th_off_db < gate_off_db) th_off_db = gate_off_db;
        if (th_off_db > th_on_db - 2.2f) th_off_db = th_on_db - 2.2f;
        float th_on  = powf(10.0f, th_on_db / 20.0f);
        float th_off = powf(10.0f, th_off_db / 20.0f);

        if (!t.raw_key && t.env_amp >= th_on) t.raw_key = true;
        else if (t.raw_key && t.env_amp <= th_off) t.raw_key = false;

        if (t.clean_key && t.mark_env_cnt < MAX_MARK_HOPS) {
            t.mark_env_buf[t.mark_env_cnt++] = t.env_amp;
        }

        const int need_hops = 2;
        if (t.raw_key == t.clean_key) {
            t.debounce_cnt = 0;
            t.clean_dur_ms += hop_ms;
        } else {
            t.debounce_cnt++;
            t.clean_dur_ms += hop_ms;
            if (t.debounce_cnt >= need_hops) {
                float dur = t.clean_dur_ms - (float)need_hops * hop_ms;
                bool ended = t.clean_key;
                t.clean_key = t.raw_key;
                t.debounce_cnt = 0;

                if (!ended) {
                    float sp_dur = dur + t.avg_rise_over_ms;
                    t.mark_env_buf[0] = prev_env;
                    t.mark_env_buf[1] = t.env_amp;
                    t.mark_env_cnt = 2;
                    t.cur_mark_peak = std::max(prev_env, t.env_amp);
                    t.clean_dur_ms = (float)need_hops * hop_ms;
                    commitSeg(t, false, sp_dur);
                } else {
                    if (t.cur_mark_peak > noi * 2.5f) {
                        float pk_alpha = (t.cur_mark_peak < t.peak_amp) ? 0.55f : 0.35f;
                        t.peak_amp += pk_alpha * (t.cur_mark_peak - t.peak_amp);
                    }
                    int valid_n = t.mark_env_cnt - need_hops;
                    float m_dur = dur;
                    float fall_over_ms = 0.0f;
                    if (valid_n >= 2 && valid_n < MAX_MARK_HOPS - 2 && t.cur_mark_peak > noi * 2.5f) {
                        float half_th = std::max(0.46f * t.cur_mark_peak, noi * 2.3f);
                        int first_i = -1, last_i = -1;
                        for (int mi = 0; mi < valid_n; ++mi) {
                            if (t.mark_env_buf[mi] >= half_th) {
                                if (first_i < 0) first_i = mi;
                                last_i = mi;
                            }
                        }
                        if (first_i >= 0 && last_i >= first_i) {
                            m_dur = (float)(last_i - first_i + 1) * hop_ms;
                            float rise_over_ms = clampf((float)first_i * hop_ms, 0.0f, 18.0f);
                            fall_over_ms = clampf((float)(valid_n - 1 - last_i) * hop_ms, 0.0f, 18.0f);
                            t.avg_rise_over_ms = 0.5f * t.avg_rise_over_ms + 0.5f * rise_over_ms;
                        }
                    }
                    t.mark_env_cnt = 0;
                    t.cur_mark_peak = 0.0f;
                    t.clean_dur_ms = (float)need_hops * hop_ms + fall_over_ms;
                    commitSeg(t, true, m_dur);
                }
            }
        }

        if (t.clean_key) t.key_down_hops++;
        else {
            t.key_down_hops = 0;
            float eff_sp = t.clean_dur_ms + t.avg_rise_over_ms;
            if (!t.char_emitted && t.sym_len > 0 && eff_sp >= charTh(t)) {
                flushSym(t); t.char_emitted = true;
            }
            if (!t.word_emitted && t.ever_emitted && eff_sp >= wordTh(t)) {
                emitTok(t, "_"); t.word_emitted = true;
            }
        }
        t.prev_env_amp = t.env_amp;
    }

    void stepHop()
    {
        if (++scan_tick >= 8) {
            scan_tick = 0;
            scanSpectrum();
        }
        for (int i = 0; i < MAX_TRACKS; ++i) {
            if (tracks[i].active) stepTrack(tracks[i]);
        }
    }
};
