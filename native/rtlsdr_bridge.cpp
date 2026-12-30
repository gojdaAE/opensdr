// Dynamic RTL-SDR (librtlsdr / rtlsdr.dll) IQ bridge for OpenSDR Soft-FPGA
// Zero link-time dependency: loads rtlsdr.dll (Windows) or librtlsdr.so (Linux) at runtime.

#include "rtlsdr_bridge.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

typedef void* rtlsdr_dev_t;
typedef void (*rtlsdr_read_async_cb_t)(unsigned char* buf, uint32_t len, void* ctx);

using fn_get_device_count_t       = uint32_t (*)(void);
using fn_get_device_name_t        = const char* (*)(uint32_t index);
using fn_get_device_usb_strings_t = int (*)(uint32_t index, char* manufact, char* product, char* serial);
using fn_get_index_by_serial_t    = int (*)(const char* serial);
using fn_open_t                   = int (*)(rtlsdr_dev_t* dev, uint32_t index);
using fn_close_t                  = int (*)(rtlsdr_dev_t dev);
using fn_set_center_freq_t        = int (*)(rtlsdr_dev_t dev, uint32_t freq);
using fn_get_center_freq_t        = uint32_t (*)(rtlsdr_dev_t dev);
using fn_set_freq_correction_t    = int (*)(rtlsdr_dev_t dev, int ppm);
using fn_set_sample_rate_t        = int (*)(rtlsdr_dev_t dev, uint32_t rate);
using fn_get_sample_rate_t        = uint32_t (*)(rtlsdr_dev_t dev);
using fn_get_tuner_gains_t        = int (*)(rtlsdr_dev_t dev, int* gains);
using fn_set_tuner_gain_mode_t    = int (*)(rtlsdr_dev_t dev, int manual);
using fn_set_tuner_gain_t         = int (*)(rtlsdr_dev_t dev, int gain);
using fn_set_agc_mode_t           = int (*)(rtlsdr_dev_t dev, int on);
using fn_set_direct_sampling_t    = int (*)(rtlsdr_dev_t dev, int on);
using fn_set_offset_tuning_t      = int (*)(rtlsdr_dev_t dev, int on);
using fn_set_bias_tee_t           = int (*)(rtlsdr_dev_t dev, int on);
using fn_reset_buffer_t           = int (*)(rtlsdr_dev_t dev);
using fn_read_async_t             = int (*)(rtlsdr_dev_t dev, rtlsdr_read_async_cb_t cb, void* ctx, uint32_t buf_num, uint32_t buf_len);
using fn_cancel_async_t           = int (*)(rtlsdr_dev_t dev);

struct RtlsdrApi {
#ifdef _WIN32
    HMODULE mod = nullptr;
#else
    void* mod = nullptr;
#endif
    fn_get_device_count_t       get_device_count = nullptr;
    fn_get_device_name_t        get_device_name = nullptr;
    fn_get_device_usb_strings_t get_device_usb_strings = nullptr;
    fn_get_index_by_serial_t    get_index_by_serial = nullptr;
    fn_open_t                   open = nullptr;
    fn_close_t                  close = nullptr;
    fn_set_center_freq_t        set_center_freq = nullptr;
    fn_get_center_freq_t        get_center_freq = nullptr;
    fn_set_freq_correction_t    set_freq_correction = nullptr;
    fn_set_sample_rate_t        set_sample_rate = nullptr;
    fn_get_sample_rate_t        get_sample_rate = nullptr;
    fn_get_tuner_gains_t        get_tuner_gains = nullptr;
    fn_set_tuner_gain_mode_t    set_tuner_gain_mode = nullptr;
    fn_set_tuner_gain_t         set_tuner_gain = nullptr;
    fn_set_agc_mode_t           set_agc_mode = nullptr;
    fn_set_direct_sampling_t    set_direct_sampling = nullptr;
    fn_set_offset_tuning_t      set_offset_tuning = nullptr;
    fn_set_bias_tee_t           set_bias_tee = nullptr;
    fn_reset_buffer_t           reset_buffer = nullptr;
    fn_read_async_t             read_async = nullptr;
    fn_cancel_async_t           cancel_async = nullptr;

    void* sym(const char* name) {
        if (!mod) return nullptr;
#ifdef _WIN32
        return reinterpret_cast<void*>(GetProcAddress(mod, name));
#else
        return dlsym(mod, name);
#endif
    }

    bool load() {
        if (mod) return true;
#ifdef _WIN32
        // First look right next to websdr.exe so portable folder always wins
        char exe_path[MAX_PATH] = {};
        DWORD len = GetModuleFileNameA(NULL, exe_path, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            std::string dir(exe_path, len);
            size_t slash = dir.find_last_of("\\/");
            if (slash != std::string::npos) {
                std::string p1 = dir.substr(0, slash + 1) + "rtlsdr.dll";
                mod = LoadLibraryA(p1.c_str());
                if (!mod) {
                    std::string p2 = dir.substr(0, slash + 1) + "librtlsdr.dll";
                    mod = LoadLibraryA(p2.c_str());
                }
            }
        }
        if (!mod) mod = LoadLibraryA("rtlsdr.dll");
        if (!mod) mod = LoadLibraryA("librtlsdr.dll");
#else
        mod = dlopen("librtlsdr.so.0", RTLD_NOW);
        if (!mod) mod = dlopen("librtlsdr.so", RTLD_NOW);
#endif
        if (!mod) return false;

        get_device_count       = reinterpret_cast<fn_get_device_count_t>(sym("rtlsdr_get_device_count"));
        get_device_name        = reinterpret_cast<fn_get_device_name_t>(sym("rtlsdr_get_device_name"));
        get_device_usb_strings = reinterpret_cast<fn_get_device_usb_strings_t>(sym("rtlsdr_get_device_usb_strings"));
        get_index_by_serial    = reinterpret_cast<fn_get_index_by_serial_t>(sym("rtlsdr_get_index_by_serial"));
        open                   = reinterpret_cast<fn_open_t>(sym("rtlsdr_open"));
        close                  = reinterpret_cast<fn_close_t>(sym("rtlsdr_close"));
        set_center_freq        = reinterpret_cast<fn_set_center_freq_t>(sym("rtlsdr_set_center_freq"));
        get_center_freq        = reinterpret_cast<fn_get_center_freq_t>(sym("rtlsdr_get_center_freq"));
        set_freq_correction    = reinterpret_cast<fn_set_freq_correction_t>(sym("rtlsdr_set_freq_correction"));
        set_sample_rate        = reinterpret_cast<fn_set_sample_rate_t>(sym("rtlsdr_set_sample_rate"));
        get_sample_rate        = reinterpret_cast<fn_get_sample_rate_t>(sym("rtlsdr_get_sample_rate"));
        get_tuner_gains        = reinterpret_cast<fn_get_tuner_gains_t>(sym("rtlsdr_get_tuner_gains"));
        set_tuner_gain_mode    = reinterpret_cast<fn_set_tuner_gain_mode_t>(sym("rtlsdr_set_tuner_gain_mode"));
        set_tuner_gain         = reinterpret_cast<fn_set_tuner_gain_t>(sym("rtlsdr_set_tuner_gain"));
        set_agc_mode           = reinterpret_cast<fn_set_agc_mode_t>(sym("rtlsdr_set_agc_mode"));
        set_direct_sampling    = reinterpret_cast<fn_set_direct_sampling_t>(sym("rtlsdr_set_direct_sampling"));
        set_offset_tuning      = reinterpret_cast<fn_set_offset_tuning_t>(sym("rtlsdr_set_offset_tuning"));
        set_bias_tee           = reinterpret_cast<fn_set_bias_tee_t>(sym("rtlsdr_set_bias_tee"));
        reset_buffer           = reinterpret_cast<fn_reset_buffer_t>(sym("rtlsdr_reset_buffer"));
        read_async             = reinterpret_cast<fn_read_async_t>(sym("rtlsdr_read_async"));
        cancel_async           = reinterpret_cast<fn_cancel_async_t>(sym("rtlsdr_cancel_async"));

        if (!get_device_count || !open || !close || !set_center_freq || !set_sample_rate ||
            !reset_buffer || !read_async || !cancel_async) {
            unload();
            return false;
        }
        return true;
    }

    void unload() {
        if (mod) {
#ifdef _WIN32
            FreeLibrary(mod);
#else
            dlclose(mod);
#endif
            mod = nullptr;
        }
    }
};

// 2M complex float ring buffer (~0.85 s @ 2.4 MSPS)
constexpr size_t kRingPow2 = 21;
constexpr size_t kRingSize = (1ULL << kRingPow2);
constexpr size_t kRingMask = kRingSize - 1;

struct RtlsdrState {
    RtlsdrApi api;
    std::mutex life_mtx;
    rtlsdr_dev_t dev = nullptr;
    std::atomic<bool> active{false};
    std::atomic<bool> stopping{false};
    std::thread reader_thread;

    // 8-bit unsigned IQ -> float LUT
    float lut[256] = {};

    // Available tuner gains in tenths of dB (for manual gain + RF attenuator slider)
    std::vector<int> gains_tenth_db;
    int base_gain_tenth_db = 0;
    bool manual_gain = false;
    int direct_sampling = 0;
    double freq_offset_hz = 0.0;

    // Producer-consumer ring buffer
    std::vector<std::complex<float>> ring;
    std::atomic<uint64_t> wr{0};
    std::atomic<uint64_t> rd{0};
    std::atomic<uint64_t> drops{0};
    std::mutex cv_mtx;
    std::condition_variable cv;
};

RtlsdrState g_rtl;

int pick_nearest_gain(const std::vector<int>& gains, int target_tenth_db) {
    if (gains.empty()) return target_tenth_db;
    int best = gains[0];
    int best_diff = std::abs(gains[0] - target_tenth_db);
    for (int g : gains) {
        int d = std::abs(g - target_tenth_db);
        if (d < best_diff) {
            best = g;
            best_diff = d;
        }
    }
    return best;
}

void rtl_async_cb(unsigned char* buf, uint32_t len, void* /*ctx*/) {
    if (!g_rtl.active.load(std::memory_order_relaxed) || !buf || len < 2) return;

    const uint32_t nsamps = len / 2;
    const uint64_t r = g_rtl.rd.load(std::memory_order_acquire);
    uint64_t w = g_rtl.wr.load(std::memory_order_relaxed);
    const uint64_t avail = w - r;
    if (avail + nsamps >= kRingSize - 1024) {
        g_rtl.drops.fetch_add(nsamps, std::memory_order_relaxed);
        return;
    }

    const float* lut = g_rtl.lut;
    std::complex<float>* ring = g_rtl.ring.data();
    for (uint32_t i = 0; i < nsamps; i++) {
        ring[(w + i) & kRingMask] = std::complex<float>(lut[buf[2 * i]], lut[buf[2 * i + 1]]);
    }
    g_rtl.wr.store(w + nsamps, std::memory_order_release);
    g_rtl.cv.notify_one();
}

} // namespace

bool rtlsdr_bridge_start(const RtlsdrConfig& cfg, double* out_actual_sr_hz)
{
    std::lock_guard<std::mutex> lk(g_rtl.life_mtx);
    if (g_rtl.active.load()) return true;

    if (!g_rtl.api.load()) {
        printf("rtlsdr: rtlsdr.dll / librtlsdr not found (skipping RTL-SDR)\n");
        fflush(stdout);
        return false;
    }

    const uint32_t dev_count = g_rtl.api.get_device_count();
    if (dev_count == 0) {
        printf("rtlsdr: no RTL-SDR USB devices found\n");
        fflush(stdout);
        return false;
    }

    int dev_idx = std::max(0, cfg.dev_index);
    if (cfg.serial && cfg.serial[0] && g_rtl.api.get_index_by_serial) {
        int sidx = g_rtl.api.get_index_by_serial(cfg.serial);
        if (sidx >= 0) {
            dev_idx = sidx;
        } else {
            printf("rtlsdr: serial '%s' not found, using index %d\n", cfg.serial, dev_idx);
        }
    }
    if (static_cast<uint32_t>(dev_idx) >= dev_count) {
        dev_idx = 0;
    }

    char manuf[256] = {}, prod[256] = {}, ser[256] = {};
    if (g_rtl.api.get_device_usb_strings) {
        g_rtl.api.get_device_usb_strings(static_cast<uint32_t>(dev_idx), manuf, prod, ser);
    }

    rtlsdr_dev_t dev = nullptr;
    if (g_rtl.api.open(&dev, static_cast<uint32_t>(dev_idx)) != 0 || !dev) {
        printf("rtlsdr: failed to open device #%d (%s %s)\n", dev_idx, manuf, prod);
        fflush(stdout);
        return false;
    }

    // Clamp sample rate to RTL2832U valid range (225001 .. 3200000 Hz)
    double req_sr = cfg.req_sr_hz;
    if (req_sr > 3200000.0) {
        printf("rtlsdr: requested SR=%.0f Hz exceeds RTL-SDR max 3.2 MSPS -> using 2400000 Hz\n", req_sr);
        req_sr = 2400000.0;
    } else if (req_sr < 225001.0) {
        printf("rtlsdr: requested SR=%.0f Hz below RTL-SDR min -> using 1024000 Hz\n", req_sr);
        req_sr = 1024000.0;
    }

    double tuner_cf_hz = cfg.cf_hz - cfg.freq_offset_hz;
    if (tuner_cf_hz < 100000.0 || tuner_cf_hz > 2200000000.0) {
        printf("rtlsdr: ERROR invalid tuner freq %.3f MHz (RF CF=%.3f MHz, offset=%.3f MHz) — use negative offset for upconverter (e.g. -125000000)\n",
               tuner_cf_hz / 1e6, cfg.cf_hz / 1e6, cfg.freq_offset_hz / 1e6);
        fflush(stdout);
        g_rtl.api.close(dev);
        return false;
    }

    int eff_direct = cfg.direct_sampling;
    if (eff_direct > 0 && tuner_cf_hz >= 29000000.0) {
        printf("rtlsdr: tuner CF=%.3f MHz >= 29 MHz -> forcing Quadrature mode (direct_sampling=0)\n",
               tuner_cf_hz / 1e6);
        eff_direct = 0;
    }
    if (eff_direct > 0 && g_rtl.api.set_direct_sampling) {
        int ds = std::min(2, eff_direct);
        g_rtl.api.set_direct_sampling(dev, ds);
    } else if (g_rtl.api.set_direct_sampling) {
        g_rtl.api.set_direct_sampling(dev, 0);
    }

    if (g_rtl.api.set_sample_rate(dev, static_cast<uint32_t>(std::llround(req_sr))) != 0) {
        printf("rtlsdr: failed to set sample rate %.0f Hz\n", req_sr);
        g_rtl.api.close(dev);
        return false;
    }
    double actual_sr = g_rtl.api.get_sample_rate ? static_cast<double>(g_rtl.api.get_sample_rate(dev)) : req_sr;
    if (actual_sr <= 0.0) actual_sr = req_sr;

    if (cfg.ppm != 0 && g_rtl.api.set_freq_correction) {
        g_rtl.api.set_freq_correction(dev, cfg.ppm);
    }

    if (g_rtl.api.set_center_freq(dev, static_cast<uint32_t>(std::llround(tuner_cf_hz))) != 0) {
        printf("rtlsdr: warning: failed to tune tuner=%.0f Hz (RF CF=%.0f Hz, offset=%.0f Hz)\n",
               tuner_cf_hz, cfg.cf_hz, cfg.freq_offset_hz);
    }

    // Query supported tuner gains
    g_rtl.gains_tenth_db.clear();
    if (g_rtl.api.get_tuner_gains) {
        int n = g_rtl.api.get_tuner_gains(dev, nullptr);
        if (n > 0 && n < 256) {
            g_rtl.gains_tenth_db.resize(n);
            g_rtl.api.get_tuner_gains(dev, g_rtl.gains_tenth_db.data());
        }
    }

    g_rtl.manual_gain = !cfg.auto_gain;
    if (g_rtl.api.set_tuner_gain_mode) {
        g_rtl.api.set_tuner_gain_mode(dev, g_rtl.manual_gain ? 1 : 0);
    }
    if (g_rtl.manual_gain && g_rtl.api.set_tuner_gain) {
        int target = static_cast<int>(std::llround(cfg.gain_db * 10.0));
        g_rtl.base_gain_tenth_db = pick_nearest_gain(g_rtl.gains_tenth_db, target);
        g_rtl.api.set_tuner_gain(dev, g_rtl.base_gain_tenth_db);
    }

    if (g_rtl.api.set_agc_mode) {
        g_rtl.api.set_agc_mode(dev, cfg.rtl_agc ? 1 : 0);
    }
    if (g_rtl.api.set_bias_tee) {
        g_rtl.api.set_bias_tee(dev, cfg.bias_t ? 1 : 0);
    }

    // Build uint8 -> float LUT (scaled so full-scale 8-bit IQ matches Soft-FPGA float scale)
    const float sc = cfg.gain_lin * (1.0f / 128.0f);
    for (int i = 0; i < 256; i++) {
        g_rtl.lut[i] = (static_cast<float>(i) - 127.5f) * sc;
    }

    g_rtl.ring.assign(kRingSize, std::complex<float>(0.0f, 0.0f));
    g_rtl.wr.store(0);
    g_rtl.rd.store(0);
    g_rtl.drops.store(0);
    g_rtl.dev = dev;
    g_rtl.direct_sampling = eff_direct;
    g_rtl.freq_offset_hz = cfg.freq_offset_hz;
    g_rtl.stopping.store(false);
    g_rtl.active.store(true);

    g_rtl.api.reset_buffer(dev);

    g_rtl.reader_thread = std::thread([]() {
        // 16 buffers x 131072 bytes (65536 IQ samples ~= 27 ms @ 2.4 MSPS)
        int rc = g_rtl.api.read_async(g_rtl.dev, rtl_async_cb, nullptr, 16, 131072);
        if (!g_rtl.stopping.load()) {
            printf("rtlsdr: async stream ended unexpectedly (rc=%d)\n", rc);
            fflush(stdout);
        }
        g_rtl.active.store(false);
        g_rtl.cv.notify_all();
    });

    if (out_actual_sr_hz) *out_actual_sr_hz = actual_sr;

    const char* ds_name = (eff_direct == 1) ? "I-branch" : ((eff_direct == 2) ? "Q-branch" : "Quad");
    if (cfg.freq_offset_hz != 0.0) {
        printf("rtlsdr: streaming #%d '%s %s' (SN=%s) | RF=%.3f MHz (tuner=%.3f MHz, offset=%.3f MHz) | SR=%.0f Hz | gain=%s | AGC=%d | direct=%s | ppm=%d | biasT=%d\n",
               dev_idx, manuf, prod, ser[0] ? ser : "-",
               cfg.cf_hz / 1e6, tuner_cf_hz / 1e6, cfg.freq_offset_hz / 1e6, actual_sr,
               g_rtl.manual_gain ? (std::to_string(g_rtl.base_gain_tenth_db / 10.0).substr(0, 4) + " dB").c_str() : "AUTO",
               cfg.rtl_agc ? 1 : 0, ds_name, cfg.ppm, cfg.bias_t ? 1 : 0);
    } else {
        printf("rtlsdr: streaming #%d '%s %s' (SN=%s) | CF=%.3f MHz | SR=%.0f Hz | gain=%s | AGC=%d | direct=%s | ppm=%d | biasT=%d\n",
               dev_idx, manuf, prod, ser[0] ? ser : "-",
               cfg.cf_hz / 1e6, actual_sr,
               g_rtl.manual_gain ? (std::to_string(g_rtl.base_gain_tenth_db / 10.0).substr(0, 4) + " dB").c_str() : "AUTO",
               cfg.rtl_agc ? 1 : 0, ds_name, cfg.ppm, cfg.bias_t ? 1 : 0);
    }
    fflush(stdout);
    return true;
}

void rtlsdr_bridge_stop()
{
    std::lock_guard<std::mutex> lk(g_rtl.life_mtx);
    if (!g_rtl.dev && !g_rtl.reader_thread.joinable()) return;

    g_rtl.stopping.store(true);
    g_rtl.active.store(false);
    g_rtl.cv.notify_all();

    if (g_rtl.dev && g_rtl.api.cancel_async) {
        g_rtl.api.cancel_async(g_rtl.dev);
    }
    if (g_rtl.reader_thread.joinable()) {
        try { g_rtl.reader_thread.join(); } catch (...) {}
    }
    if (g_rtl.dev && g_rtl.api.close) {
        g_rtl.api.close(g_rtl.dev);
    }
    g_rtl.dev = nullptr;
}

bool rtlsdr_bridge_is_active()
{
    return g_rtl.active.load(std::memory_order_acquire);
}

uint64_t rtlsdr_bridge_drops()
{
    return g_rtl.drops.load(std::memory_order_relaxed);
}

bool rtlsdr_bridge_read(std::complex<float>* dst, int count, int timeout_ms)
{
    if (!dst || count <= 0) return false;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    int copied = 0;

    while (copied < count) {
        const uint64_t w = g_rtl.wr.load(std::memory_order_acquire);
        uint64_t r = g_rtl.rd.load(std::memory_order_relaxed);
        const uint64_t avail = w - r;
        if (avail > 0) {
            const int take = std::min<int>(count - copied, static_cast<int>(avail));
            const std::complex<float>* ring = g_rtl.ring.data();
            for (int i = 0; i < take; i++) {
                dst[copied + i] = ring[(r + static_cast<uint64_t>(i)) & kRingMask];
            }
            g_rtl.rd.store(r + static_cast<uint64_t>(take), std::memory_order_release);
            copied += take;
            continue;
        }

        if (!g_rtl.active.load(std::memory_order_acquire)) return false;

        std::unique_lock<std::mutex> lk(g_rtl.cv_mtx);
        if (g_rtl.cv.wait_until(lk, deadline) == std::cv_status::timeout) {
            if (g_rtl.wr.load(std::memory_order_acquire) == g_rtl.rd.load(std::memory_order_relaxed)) {
                return false;
            }
        }
    }
    return true;
}

void rtlsdr_bridge_set_attn(float attn_dB)
{
    std::lock_guard<std::mutex> lk(g_rtl.life_mtx);
    if (!g_rtl.active.load() || !g_rtl.dev || !g_rtl.manual_gain || !g_rtl.api.set_tuner_gain) return;
    int target = g_rtl.base_gain_tenth_db - static_cast<int>(std::llround(attn_dB * 10.0f));
    int g = pick_nearest_gain(g_rtl.gains_tenth_db, target);
    g_rtl.api.set_tuner_gain(g_rtl.dev, g);
}

bool rtlsdr_bridge_set_cf(double cf_hz)
{
    std::lock_guard<std::mutex> lk(g_rtl.life_mtx);
    if (!g_rtl.active.load() || !g_rtl.dev || !g_rtl.api.set_center_freq) return false;
    const double tuner_cf = cf_hz - g_rtl.freq_offset_hz;
    const double min_tuner = (g_rtl.direct_sampling > 0) ? 100000.0 : 24000000.0;
    if (tuner_cf < min_tuner || tuner_cf > 2200000000.0) {
        printf("rtlsdr: rejected live CF %.3f kHz (tuner=%.3f kHz outside %.0f..2200000 kHz, direct=%d)\n",
               cf_hz / 1000.0, tuner_cf / 1000.0, min_tuner / 1000.0, g_rtl.direct_sampling);
        fflush(stdout);
        return false;
    }
    if (g_rtl.api.set_center_freq(g_rtl.dev, static_cast<uint32_t>(std::llround(tuner_cf))) != 0) {
        return false;
    }
    printf("rtlsdr: live retuned RF CF -> %.3f kHz (tuner=%.3f kHz)\n", cf_hz / 1000.0, tuner_cf / 1000.0);
    fflush(stdout);
    return true;
}
