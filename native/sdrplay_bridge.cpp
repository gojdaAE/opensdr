// Cross-platform dynamic SDRplay API v3 bridge for OpenSDR (Windows & Linux).
// Zero link-time dependency: loads sdrplay_api.dll (Windows) or libsdrplay_api.so.3 (Linux) at runtime.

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
#include <strings.h>
#endif

#include "sdrplay_bridge.h"

#ifdef HAVE_SDRPLAY_API
#include "sdrplay_api.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

#ifndef HAVE_SDRPLAY_API

uint64_t sdrplay_bridge_usb_gaps() { return 0; }
bool sdrplay_bridge_start(const SdrplayConfig&, double*) { return false; }
void sdrplay_bridge_stop() {}
bool sdrplay_bridge_is_active() { return false; }
bool sdrplay_bridge_read(std::complex<float>*, int, int) { return false; }
void sdrplay_bridge_poll_events() {}
void sdrplay_bridge_set_attn(float) {}

#else

namespace {

inline int sp_stricmp(const char* a, const char* b) {
#ifdef _WIN32
    return _stricmp(a, b);
#else
    return strcasecmp(a, b);
#endif
}

// 2M complex float samples (~16 MB = 250 ms @ 8 MSPS, 1.0 s @ 2 MSPS)
constexpr size_t kRingPow2 = 21;
constexpr size_t kRingSize = (1ULL << kRingPow2);
constexpr size_t kRingMask = kRingSize - 1;

struct SdrplayApiFns {
#ifdef _WIN32
    HMODULE dll = nullptr;
#else
    void* dll = nullptr;
#endif
    sdrplay_api_Open_t Open = nullptr;
    sdrplay_api_Close_t Close = nullptr;
    sdrplay_api_ApiVersion_t ApiVersion = nullptr;
    sdrplay_api_LockDeviceApi_t LockDeviceApi = nullptr;
    sdrplay_api_UnlockDeviceApi_t UnlockDeviceApi = nullptr;
    sdrplay_api_GetDevices_t GetDevices = nullptr;
    sdrplay_api_SelectDevice_t SelectDevice = nullptr;
    sdrplay_api_ReleaseDevice_t ReleaseDevice = nullptr;
    sdrplay_api_GetErrorString_t GetErrorString = nullptr;
    sdrplay_api_GetDeviceParams_t GetDeviceParams = nullptr;
    sdrplay_api_Init_t Init = nullptr;
    sdrplay_api_Uninit_t Uninit = nullptr;
    sdrplay_api_Update_t Update = nullptr;

    void* sym(const char* name) {
        if (!dll) return nullptr;
#ifdef _WIN32
        return reinterpret_cast<void*>(GetProcAddress(dll, name));
#else
        return dlsym(dll, name);
#endif
    }

    void unload() {
        if (!dll) return;
#ifdef _WIN32
        FreeLibrary(dll);
#else
        dlclose(dll);
#endif
        dll = nullptr;
    }

    bool load() {
        if (dll) return true;
#ifdef _WIN32
        const char* candidates[] = {
            "sdrplay_api.dll",
            "C:\\Program Files\\SDRplay\\API\\x64\\sdrplay_api.dll",
            "C:\\Program Files (x86)\\SDRplay\\API\\x64\\sdrplay_api.dll"
        };
        for (const char* path : candidates) {
            dll = LoadLibraryA(path);
            if (dll) {
                printf("sdrplay: loaded %s\n", path);
                break;
            }
        }
        if (!dll) {
            printf("sdrplay: sdrplay_api.dll not found\n");
            fflush(stdout);
            return false;
        }
#else
        const char* candidates[] = {
            "libsdrplay_api.so.3",
            "/usr/local/lib/libsdrplay_api.so.3",
            "/usr/lib/libsdrplay_api.so.3",
            "libsdrplay_api.so",
            "/usr/local/lib/libsdrplay_api.so"
        };
        for (const char* path : candidates) {
            dll = dlopen(path, RTLD_NOW);
            if (dll) {
                printf("sdrplay: loaded %s\n", path);
                break;
            }
        }
        if (!dll) {
            printf("sdrplay: libsdrplay_api.so.3 not found\n");
            fflush(stdout);
            return false;
        }
#endif

        Open            = reinterpret_cast<sdrplay_api_Open_t>(sym("sdrplay_api_Open"));
        Close           = reinterpret_cast<sdrplay_api_Close_t>(sym("sdrplay_api_Close"));
        ApiVersion      = reinterpret_cast<sdrplay_api_ApiVersion_t>(sym("sdrplay_api_ApiVersion"));
        LockDeviceApi   = reinterpret_cast<sdrplay_api_LockDeviceApi_t>(sym("sdrplay_api_LockDeviceApi"));
        UnlockDeviceApi = reinterpret_cast<sdrplay_api_UnlockDeviceApi_t>(sym("sdrplay_api_UnlockDeviceApi"));
        GetDevices      = reinterpret_cast<sdrplay_api_GetDevices_t>(sym("sdrplay_api_GetDevices"));
        SelectDevice    = reinterpret_cast<sdrplay_api_SelectDevice_t>(sym("sdrplay_api_SelectDevice"));
        ReleaseDevice   = reinterpret_cast<sdrplay_api_ReleaseDevice_t>(sym("sdrplay_api_ReleaseDevice"));
        GetErrorString  = reinterpret_cast<sdrplay_api_GetErrorString_t>(sym("sdrplay_api_GetErrorString"));
        GetDeviceParams = reinterpret_cast<sdrplay_api_GetDeviceParams_t>(sym("sdrplay_api_GetDeviceParams"));
        Init            = reinterpret_cast<sdrplay_api_Init_t>(sym("sdrplay_api_Init"));
        Uninit          = reinterpret_cast<sdrplay_api_Uninit_t>(sym("sdrplay_api_Uninit"));
        Update          = reinterpret_cast<sdrplay_api_Update_t>(sym("sdrplay_api_Update"));

        if (!Open || !Close || !ApiVersion || !LockDeviceApi || !UnlockDeviceApi ||
            !GetDevices || !SelectDevice || !ReleaseDevice || !GetErrorString ||
            !GetDeviceParams || !Init || !Uninit || !Update) {
            printf("sdrplay: missing required exports in SDRplay API library\n");
            fflush(stdout);
            unload();
            return false;
        }
        return true;
    }
};

struct SdrplayState {
    SdrplayApiFns api;
    std::mutex api_mtx;
    bool api_open = false;
    bool dev_selected = false;
    bool streaming = false;

    sdrplay_api_DeviceT dev{};
    sdrplay_api_DeviceParamsT* params = nullptr;
    int base_lna = 2;
    float gain_scale = 1.0f / 32768.0f;

    std::atomic<bool> active{false};
    std::atomic<bool> overload_ack_needed{false};
    std::atomic<uint64_t> cb_samples{0};
    std::atomic<uint64_t> ring_drops{0};
    std::atomic<uint64_t> usb_gap_samples{0};
    bool have_expected_sn = false;
    uint32_t expected_sn = 0;
    std::complex<float> last_sample{0.0f, 0.0f};

    std::vector<std::complex<float>> ring;
    std::atomic<uint64_t> wr_pos{0};
    std::atomic<uint64_t> rd_pos{0};
    std::mutex wait_mtx;
    std::condition_variable wait_cv;
};

SdrplayState g_sp;

const char* hw_ver_name(unsigned char hw) {
    switch (hw) {
        case SDRPLAY_RSP1_ID:    return "RSP1 / MSI.SDR";
        case SDRPLAY_RSP1A_ID:   return "RSP1A";
#ifdef SDRPLAY_RSP1B_ID
        case SDRPLAY_RSP1B_ID:   return "RSP1B";
#endif
        case SDRPLAY_RSP2_ID:    return "RSP2 / RSP2pro";
        case SDRPLAY_RSPduo_ID:  return "RSPduo";
        case SDRPLAY_RSPdx_ID:   return "RSPdx";
#ifdef SDRPLAY_RSPdxR2_ID
        case SDRPLAY_RSPdxR2_ID: return "RSPdx-R2";
#endif
        default:                 return "Unknown RSP";
    }
}

sdrplay_api_Bw_MHzT pick_bw(int req_bw_khz, double eff_sr_hz) {
    if (req_bw_khz > 0) {
        if (req_bw_khz <= 200)  return sdrplay_api_BW_0_200;
        if (req_bw_khz <= 300)  return sdrplay_api_BW_0_300;
        if (req_bw_khz <= 600)  return sdrplay_api_BW_0_600;
        if (req_bw_khz <= 1536) return sdrplay_api_BW_1_536;
        if (req_bw_khz <= 5000) return sdrplay_api_BW_5_000;
        if (req_bw_khz <= 6000) return sdrplay_api_BW_6_000;
        if (req_bw_khz <= 7000) return sdrplay_api_BW_7_000;
        return sdrplay_api_BW_8_000;
    }
    const double max_bw_khz = (eff_sr_hz * 0.90) / 1000.0;
    if (max_bw_khz >= 8000.0) return sdrplay_api_BW_8_000;
    if (max_bw_khz >= 7000.0) return sdrplay_api_BW_7_000;
    if (max_bw_khz >= 6000.0) return sdrplay_api_BW_6_000;
    if (max_bw_khz >= 5000.0) return sdrplay_api_BW_5_000;
    if (max_bw_khz >= 1536.0) return sdrplay_api_BW_1_536;
    if (max_bw_khz >= 600.0)  return sdrplay_api_BW_0_600;
    if (max_bw_khz >= 300.0)  return sdrplay_api_BW_0_300;
    return sdrplay_api_BW_0_200;
}

void pick_adc_fs_and_decim(double req_sr, double* out_fs, int* out_decim) {
    static const int kDecims[] = {1, 2, 4, 8, 16, 32};
    double clamped = std::max<double>(62500.0, std::min<double>(10000000.0, req_sr));
    for (int d : kDecims) {
        double fs = clamped * d;
        if (fs >= 2000000.0 && fs <= 10000000.0) {
            *out_fs = fs;
            *out_decim = d;
            return;
        }
    }
    *out_fs = 2000000.0;
    *out_decim = 1;
}

void stream_a_cb(short* xi, short* xq, sdrplay_api_StreamCbParamsT* params,
                 unsigned int numSamples, unsigned int reset, void* cbContext) {
    (void)cbContext;
    if (!g_sp.active.load(std::memory_order_relaxed) || numSamples == 0) return;

    const float sc = g_sp.gain_scale;
    uint64_t wp = g_sp.wr_pos.load(std::memory_order_relaxed);
    const uint64_t rp = g_sp.rd_pos.load(std::memory_order_acquire);

    uint32_t gap = 0;
    if (params) {
        if (reset || !g_sp.have_expected_sn) {
            g_sp.have_expected_sn = true;
            g_sp.expected_sn = params->firstSampleNum + numSamples;
        } else {
            uint32_t diff = params->firstSampleNum - g_sp.expected_sn;
            if (diff > 0 && diff <= 65536u) {
                gap = diff;
                g_sp.usb_gap_samples.fetch_add(gap, std::memory_order_relaxed);
            }
            g_sp.expected_sn = params->firstSampleNum + numSamples;
        }
    }

    const uint64_t total_write = static_cast<uint64_t>(gap) + numSamples;
    const uint64_t used = wp - rp;
    if (used + total_write > kRingSize) {
        g_sp.ring_drops.fetch_add(total_write, std::memory_order_relaxed);
        return;
    }

    if (gap > 0) {
        std::complex<float> fill = g_sp.last_sample;
        for (uint32_t i = 0; i < gap; i++) {
            fill *= 0.98f;
            g_sp.ring[(wp + i) & kRingMask] = fill;
        }
        wp += gap;
    }

    for (unsigned int i = 0; i < numSamples; i++) {
        g_sp.ring[(wp + i) & kRingMask] = std::complex<float>(xi[i] * sc, xq[i] * sc);
    }
    g_sp.last_sample = g_sp.ring[(wp + numSamples - 1) & kRingMask];
    g_sp.wr_pos.store(wp + numSamples, std::memory_order_release);
    g_sp.cb_samples.fetch_add(numSamples, std::memory_order_relaxed);
    g_sp.wait_cv.notify_one();
}

void stream_b_cb(short*, short*, sdrplay_api_StreamCbParamsT*, unsigned int, unsigned int, void*) {}

void event_cb(sdrplay_api_EventT eventId, sdrplay_api_TunerSelectT tuner,
              sdrplay_api_EventParamsT* params, void* cbContext) {
    (void)tuner;
    (void)cbContext;
    if (eventId == sdrplay_api_PowerOverloadChange) {
        if (params && params->powerOverloadParams.powerOverloadChangeType == sdrplay_api_Overload_Detected) {
            g_sp.overload_ack_needed.store(true, std::memory_order_release);
        }
    } else if (eventId == sdrplay_api_DeviceRemoved || eventId == sdrplay_api_DeviceFailure) {
        printf("sdrplay: device removed/failure event (%d)\n", static_cast<int>(eventId));
        fflush(stdout);
        g_sp.active.store(false, std::memory_order_release);
        g_sp.wait_cv.notify_all();
    }
}

} // namespace

bool sdrplay_bridge_start(const SdrplayConfig& cfg, double* out_actual_sr_hz) {
    std::lock_guard<std::mutex> lk(g_sp.api_mtx);
    if (g_sp.active.load()) {
        if (out_actual_sr_hz) *out_actual_sr_hz = cfg.req_sr_hz;
        return true;
    }

    if (!g_sp.api.load()) return false;

    sdrplay_api_ErrT err = g_sp.api.Open();
    if (err != sdrplay_api_Success) {
        printf("sdrplay: sdrplay_api_Open failed: %s (check sdrplay service)\n", g_sp.api.GetErrorString(err));
        fflush(stdout);
        return false;
    }
    g_sp.api_open = true;

    float ver = 0.0f;
    err = g_sp.api.ApiVersion(&ver);
    if (err == sdrplay_api_Success) {
        printf("sdrplay: API v%.2f (header v%.2f)\n", ver, SDRPLAY_API_VERSION);
    }

    g_sp.api.LockDeviceApi();

    sdrplay_api_DeviceT devs[SDRPLAY_MAX_DEVICES];
    unsigned int ndevs = 0;
    err = g_sp.api.GetDevices(devs, &ndevs, SDRPLAY_MAX_DEVICES);
    if (err != sdrplay_api_Success || ndevs == 0) {
        printf("sdrplay: no RSP devices found (err=%s, count=%u)\n", g_sp.api.GetErrorString(err), ndevs);
        fflush(stdout);
        g_sp.api.UnlockDeviceApi();
        g_sp.api.Close();
        g_sp.api_open = false;
        return false;
    }

    int chosen = -1;
    for (unsigned int i = 0; i < ndevs; i++) {
        printf("sdrplay: found [%u] %s (hwVer=%u, ser=%s, valid=%u)\n",
               i, hw_ver_name(devs[i].hwVer), devs[i].hwVer, devs[i].SerNo, devs[i].valid);
        if (chosen < 0) {
            if (!cfg.serial || !cfg.serial[0] || strstr(devs[i].SerNo, cfg.serial) != nullptr) {
                chosen = static_cast<int>(i);
            }
        }
    }
    if (chosen < 0) {
        printf("sdrplay: no device matched serial '%s'\n", cfg.serial ? cfg.serial : "");
        fflush(stdout);
        g_sp.api.UnlockDeviceApi();
        g_sp.api.Close();
        g_sp.api_open = false;
        return false;
    }

    g_sp.dev = devs[chosen];
    if (g_sp.dev.hwVer == SDRPLAY_RSPduo_ID) {
        g_sp.dev.tuner = sdrplay_api_Tuner_A;
        g_sp.dev.rspDuoMode = sdrplay_api_RspDuoMode_Single_Tuner;
    } else {
        g_sp.dev.tuner = sdrplay_api_Tuner_A;
    }

    err = g_sp.api.SelectDevice(&g_sp.dev);
    g_sp.api.UnlockDeviceApi();
    if (err != sdrplay_api_Success) {
        printf("sdrplay: SelectDevice failed: %s\n", g_sp.api.GetErrorString(err));
        fflush(stdout);
        g_sp.api.Close();
        g_sp.api_open = false;
        return false;
    }
    g_sp.dev_selected = true;

    err = g_sp.api.GetDeviceParams(g_sp.dev.dev, &g_sp.params);
    if (err != sdrplay_api_Success || !g_sp.params || !g_sp.params->devParams || !g_sp.params->rxChannelA) {
        printf("sdrplay: GetDeviceParams failed: %s\n", g_sp.api.GetErrorString(err));
        fflush(stdout);
        g_sp.api.ReleaseDevice(&g_sp.dev);
        g_sp.dev_selected = false;
        g_sp.api.Close();
        g_sp.api_open = false;
        return false;
    }

    double adc_fs = 2000000.0;
    int decim = 1;
    pick_adc_fs_and_decim(cfg.req_sr_hz, &adc_fs, &decim);
    const double eff_sr = adc_fs / static_cast<double>(decim);
    const sdrplay_api_Bw_MHzT bw = pick_bw(cfg.bw_khz, eff_sr);

    auto* dp = g_sp.params->devParams;
    auto* ch = g_sp.params->rxChannelA;

    dp->fsFreq.fsHz = adc_fs;
    dp->ppm = cfg.ppm;
    dp->mode = cfg.use_bulk ? sdrplay_api_BULK : sdrplay_api_ISOCH;

    ch->tunerParams.rfFreq.rfHz = std::max<double>(1000.0, cfg.cf_hz);
    ch->tunerParams.bwType = bw;
    ch->tunerParams.ifType = sdrplay_api_IF_Zero;
    ch->tunerParams.loMode = sdrplay_api_LO_Auto;

    ch->tunerParams.gain.gRdB = std::max(20, std::min(59, cfg.if_gr_db));
    ch->tunerParams.gain.LNAstate = static_cast<unsigned char>(std::max(0, std::min(27, cfg.lna_state)));
    ch->tunerParams.gain.minGr = sdrplay_api_NORMAL_MIN_GR;
    g_sp.base_lna = ch->tunerParams.gain.LNAstate;

    ch->ctrlParams.dcOffset.DCenable = 1;
    ch->ctrlParams.dcOffset.IQenable = 1;

    if (decim > 1) {
        ch->ctrlParams.decimation.enable = 1;
        ch->ctrlParams.decimation.decimationFactor = static_cast<unsigned char>(decim);
        ch->ctrlParams.decimation.wideBandSignal = (bw >= sdrplay_api_BW_1_536) ? 1 : 0;
    } else {
        ch->ctrlParams.decimation.enable = 0;
        ch->ctrlParams.decimation.decimationFactor = 1;
    }

    if (cfg.agc_enable) {
        ch->ctrlParams.agc.enable = sdrplay_api_AGC_50HZ;
        ch->ctrlParams.agc.setPoint_dBfs = std::max(-72, std::min(0, cfg.agc_setpoint_dbfs));
    } else {
        ch->ctrlParams.agc.enable = sdrplay_api_AGC_DISABLE;
    }

    const char* ant = (cfg.antenna && cfg.antenna[0]) ? cfg.antenna : "A";
    if (g_sp.dev.hwVer == SDRPLAY_RSP1A_ID
#ifdef SDRPLAY_RSP1B_ID
        || g_sp.dev.hwVer == SDRPLAY_RSP1B_ID
#endif
    ) {
        dp->rsp1aParams.rfNotchEnable = cfg.rf_notch ? 1 : 0;
        dp->rsp1aParams.rfDabNotchEnable = cfg.dab_notch ? 1 : 0;
        ch->rsp1aTunerParams.biasTEnable = cfg.bias_t ? 1 : 0;
    } else if (g_sp.dev.hwVer == SDRPLAY_RSP2_ID) {
        ch->rsp2TunerParams.rfNotchEnable = cfg.rf_notch ? 1 : 0;
        ch->rsp2TunerParams.biasTEnable = cfg.bias_t ? 1 : 0;
        if (sp_stricmp(ant, "HIZ") == 0) {
            ch->rsp2TunerParams.amPortSel = sdrplay_api_Rsp2_AMPORT_1;
        } else {
            ch->rsp2TunerParams.amPortSel = sdrplay_api_Rsp2_AMPORT_2;
            ch->rsp2TunerParams.antennaSel = (sp_stricmp(ant, "B") == 0)
                ? sdrplay_api_Rsp2_ANTENNA_B : sdrplay_api_Rsp2_ANTENNA_A;
        }
    } else if (g_sp.dev.hwVer == SDRPLAY_RSPdx_ID
#ifdef SDRPLAY_RSPdxR2_ID
               || g_sp.dev.hwVer == SDRPLAY_RSPdxR2_ID
#endif
    ) {
        dp->rspDxParams.rfNotchEnable = cfg.rf_notch ? 1 : 0;
        dp->rspDxParams.rfDabNotchEnable = cfg.dab_notch ? 1 : 0;
        dp->rspDxParams.biasTEnable = cfg.bias_t ? 1 : 0;
        if (sp_stricmp(ant, "B") == 0) dp->rspDxParams.antennaSel = sdrplay_api_RspDx_ANTENNA_B;
        else if (sp_stricmp(ant, "C") == 0) dp->rspDxParams.antennaSel = sdrplay_api_RspDx_ANTENNA_C;
        else dp->rspDxParams.antennaSel = sdrplay_api_RspDx_ANTENNA_A;
    } else if (g_sp.dev.hwVer == SDRPLAY_RSPduo_ID) {
        ch->rspDuoTunerParams.rfNotchEnable = cfg.rf_notch ? 1 : 0;
        ch->rspDuoTunerParams.rfDabNotchEnable = cfg.dab_notch ? 1 : 0;
        ch->rspDuoTunerParams.biasTEnable = cfg.bias_t ? 1 : 0;
        ch->rspDuoTunerParams.tuner1AmPortSel = (sp_stricmp(ant, "HIZ") == 0)
            ? sdrplay_api_RspDuo_AMPORT_1 : sdrplay_api_RspDuo_AMPORT_2;
    }

    g_sp.ring.assign(kRingSize, std::complex<float>(0.0f, 0.0f));
    g_sp.wr_pos.store(0);
    g_sp.rd_pos.store(0);
    g_sp.cb_samples.store(0);
    g_sp.ring_drops.store(0);
    g_sp.usb_gap_samples.store(0);
    g_sp.have_expected_sn = false;
    g_sp.expected_sn = 0;
    g_sp.last_sample = std::complex<float>(0.0f, 0.0f);
    g_sp.overload_ack_needed.store(false);
    g_sp.gain_scale = cfg.gain_lin * (1.0f / 8192.0f);
    g_sp.active.store(true);

    sdrplay_api_CallbackFnsT cbs{};
    cbs.StreamACbFn = stream_a_cb;
    cbs.StreamBCbFn = stream_b_cb;
    cbs.EventCbFn = event_cb;

    err = g_sp.api.Init(g_sp.dev.dev, &cbs, nullptr);
    if (err != sdrplay_api_Success) {
        printf("sdrplay: sdrplay_api_Init failed: %s\n", g_sp.api.GetErrorString(err));
        fflush(stdout);
        g_sp.active.store(false);
        g_sp.api.ReleaseDevice(&g_sp.dev);
        g_sp.dev_selected = false;
        g_sp.api.Close();
        g_sp.api_open = false;
        return false;
    }

    g_sp.streaming = true;
    if (out_actual_sr_hz) *out_actual_sr_hz = eff_sr;
    printf("sdrplay: STREAMING %s (ser=%s) CF=%.3f kHz, ADC_FS=%.0f Hz, decim=%d -> SR=%.0f Hz, BW=%d kHz, USB=%s, LNA=%d, AGC=%d(sp=%d dBFS)/IFGR=%d dB, ant=%s\n",
           hw_ver_name(g_sp.dev.hwVer), g_sp.dev.SerNo,
           cfg.cf_hz / 1000.0, adc_fs, decim, eff_sr, static_cast<int>(bw),
           cfg.use_bulk ? "BULK" : "ISOCH",
           static_cast<int>(ch->tunerParams.gain.LNAstate),
           cfg.agc_enable ? 1 : 0, cfg.agc_setpoint_dbfs, cfg.if_gr_db, ant);
    fflush(stdout);
    return true;
}

void sdrplay_bridge_stop() {
    std::lock_guard<std::mutex> lk(g_sp.api_mtx);
    g_sp.active.store(false);
    g_sp.wait_cv.notify_all();
    if (g_sp.streaming) {
        g_sp.api.Uninit(g_sp.dev.dev);
        g_sp.streaming = false;
    }
    if (g_sp.dev_selected) {
        g_sp.api.ReleaseDevice(&g_sp.dev);
        g_sp.dev_selected = false;
    }
    if (g_sp.api_open) {
        g_sp.api.Close();
        g_sp.api_open = false;
    }
}

bool sdrplay_bridge_is_active() {
    return g_sp.active.load(std::memory_order_acquire);
}

uint64_t sdrplay_bridge_usb_gaps() {
    return g_sp.usb_gap_samples.load(std::memory_order_relaxed);
}

bool sdrplay_bridge_read(std::complex<float>* dst, int count, int timeout_ms) {
    if (!g_sp.active.load(std::memory_order_acquire) || count <= 0) return false;

    uint64_t rp = g_sp.rd_pos.load(std::memory_order_relaxed);
    uint64_t wp = g_sp.wr_pos.load(std::memory_order_acquire);

    if (wp - rp < static_cast<uint64_t>(count)) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        std::unique_lock<std::mutex> lk(g_sp.wait_mtx);
        while (g_sp.active.load(std::memory_order_acquire)) {
            wp = g_sp.wr_pos.load(std::memory_order_acquire);
            if (wp - rp >= static_cast<uint64_t>(count)) break;
            if (std::chrono::steady_clock::now() >= deadline) return false;
            g_sp.wait_cv.wait_for(lk, std::chrono::milliseconds(2));
        }
        if (!g_sp.active.load(std::memory_order_acquire)) return false;
        wp = g_sp.wr_pos.load(std::memory_order_acquire);
        if (wp - rp < static_cast<uint64_t>(count)) return false;
    }

    const uint64_t avail = wp - rp;
    if (avail > static_cast<uint64_t>(count) * 40ULL && avail > (kRingSize / 2)) {
        rp = wp - static_cast<uint64_t>(count);
    }

    for (int i = 0; i < count; i++) {
        dst[i] = g_sp.ring[(rp + static_cast<uint64_t>(i)) & kRingMask];
    }
    g_sp.rd_pos.store(rp + static_cast<uint64_t>(count), std::memory_order_release);
    return true;
}

void sdrplay_bridge_poll_events() {
    if (g_sp.overload_ack_needed.exchange(false, std::memory_order_acq_rel)) {
        std::lock_guard<std::mutex> lk(g_sp.api_mtx);
        if (g_sp.streaming) {
            g_sp.api.Update(g_sp.dev.dev, g_sp.dev.tuner,
                            sdrplay_api_Update_Ctrl_OverloadMsgAck,
                            sdrplay_api_Update_Ext1_None);
        }
    }
}

void sdrplay_bridge_set_attn(float attn_dB) {
    std::lock_guard<std::mutex> lk(g_sp.api_mtx);
    if (!g_sp.streaming || !g_sp.params || !g_sp.params->rxChannelA) return;
    int max_lna = 3;
    switch (g_sp.dev.hwVer) {
        case SDRPLAY_RSP1_ID:    max_lna = 3; break;
        case SDRPLAY_RSP1A_ID:
#ifdef SDRPLAY_RSP1B_ID
        case SDRPLAY_RSP1B_ID:
#endif
            max_lna = 9; break;
        case SDRPLAY_RSP2_ID:    max_lna = 8; break;
        case SDRPLAY_RSPduo_ID:  max_lna = 9; break;
        case SDRPLAY_RSPdx_ID:
#ifdef SDRPLAY_RSPdxR2_ID
        case SDRPLAY_RSPdxR2_ID:
#endif
            max_lna = 18; break;
        default:                 max_lna = 3; break;
    }
    int step = static_cast<int>(std::lround((std::max<double>(0.0, std::min<double>(31.5, attn_dB)) / 31.5) * max_lna));
    int new_lna = std::max(0, std::min(max_lna, g_sp.base_lna + step));
    auto* ch = g_sp.params->rxChannelA;
    if (ch->tunerParams.gain.LNAstate != static_cast<unsigned char>(new_lna)) {
        ch->tunerParams.gain.LNAstate = static_cast<unsigned char>(new_lna);
        g_sp.api.Update(g_sp.dev.dev, g_sp.dev.tuner,
                        sdrplay_api_Update_Tuner_Gr,
                        sdrplay_api_Update_Ext1_None);
    }
}

#endif // HAVE_SDRPLAY_API
