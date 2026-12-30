// Soft-FPGA v3 backend for RaspSDR / Web-888 native harness
// Fixes all waterfall & streaming artifacts (especially at 48 kSPS .. 8 MSPS):
//   1. Wide zoom (Fs_wf > 4 * Fs_in): Blackman-Harris windowed 8192-pt FFT directly from iq_ring
//      + independent random phase per output bin -> uniform RMS across 0..8191, -92 dB sidelobes,
//      zero 50-Hz staircases, zero Blackman-Harris edge collapse.
//   2. Medium & deep zoom (Fs_wf <= 4 * Fs_in, including 48k -> 60k/120k/30k/15k):
//      phase-continuous fractional Blackman-windowed-sinc resampler with double-precision read_pos_f.
//      - When Fs_wf > Fs_in (upsampling): LPF-upsamples at baseband first, then mixes at Fs_wf
//        (zero modulo-Fs_in wrapping, 100% seamless across rx_waterfall overlapped_sampling chunks).
//      - When Fs_wf <= Fs_in (downsampling): mixes at Fs_in first, then anti-alias filters.
//   3. Overlap-Save FFTW3 multi-channel Soft-DDC + 60 ms RX jitter pre-buffer + 2s TCP telemetry.
//
// Environment variables:
//   SOFT_IQ_PORT       TCP listen port (default: 5000, set 0 to disable TCP)
//   SOFT_IQ_SR         External IQ sample rate in Hz (default: 192000; MUST match GNU Radio samp_rate!)
//   SOFT_IQ_CF         External IQ center frequency in Hz (default: 7100000; e.g. 4000000 for 0..8 MHz)
//   SOFT_IQ_FMT        "cf32" (default, GNU Radio complex float) or "cs16" (int16 I,Q)
//   SOFT_IQ_DCBLOCK    "1" (default, removes zero-IF LO spike) or "0"
//   SOFT_IQ_GAIN_DB    Software gain trim in dB (default: 0.0)
//   SOFT_IQ_RX_CHANS   Number of virtual RX channels (default: 4, max: 14)
//   SOFT_IQ_WF_CHANS   Number of virtual WF channels (default: 4, max: MAX_WF_CHANS)
//   SOFT_IQ_PREBUF_MS  RX jitter buffer target in ms (default: 60, range 10..250)
//   SOFT_WF_DECIM_DIV  Divisor for fpga_wf_param decimate (match CIC1_DECIM in rx_waterfall, default: 1)

#include "types.h"
#include "config.h"
#include "rx.h"
#include "clk.h"
#include "peri.h"
#include "rtlsdr_bridge.h"
#include "rx888_bridge.h"
#include "sdrplay_bridge.h"

extern double freq_offset_kHz;

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <fftw3.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
using soft_sock_t = SOCKET;
static constexpr soft_sock_t kInvalidSock = INVALID_SOCKET;
static inline void soft_close_sock(soft_sock_t s) {
    if (s != INVALID_SOCKET) closesocket(s);
}
static inline bool soft_sock_is_valid(soft_sock_t s) { return s != INVALID_SOCKET; }
#else
using soft_sock_t = int;
static constexpr soft_sock_t kInvalidSock = -1;
static inline void soft_close_sock(soft_sock_t s) {
    if (s >= 0) close(s);
}
static inline bool soft_sock_is_valid(soft_sock_t s) { return s >= 0; }
#endif

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kPow2_48 = 281474976710656.0;
constexpr int kMaxSoftRx = MAX_RX_CHANS;
constexpr int kWfNfft = 8192;

// Power-of-2 ring buffer for time-domain IQ (8M samples = 64 MB = 1.05 s @ 8 MSPS)
constexpr size_t kIqRingPow2 = 23;
constexpr size_t kIqRingSize = (1ULL << kIqRingPow2);
constexpr size_t kIqRingMask = kIqRingSize - 1;

// Power-of-2 ring buffer for real direct-sampling ADC (RX-888 MkII: 16M floats = 64 MB, allocated lazily)
constexpr size_t kRealRingPow2 = 24;
constexpr size_t kRealRingSize = (1ULL << kRealRingPow2);
constexpr size_t kRealRingMask = kRealRingSize - 1;

// Per-channel RX output FIFO (32768 frames: ~2.7s @ 12 kHz, ~0.91s @ 36 kHz)
constexpr size_t kRxFifoFrames = 32768;
constexpr size_t kRxFifoMask = kRxFifoFrames - 1;

struct SoftConfig {
    int tcp_port = 5000;
    double ext_sr = 192000.0;
    double ext_cf = 7100000.0;
    bool fmt_cs16 = false;
    bool dc_block = true;
    float gain_lin = 1.0f;
    int num_rx = 4;
    int num_wf = 4;
    int prebuf_ms = 80;
    int wf_decim_div = 1;
    bool wf_pyramid = true;
    int wf_fft_threads = 3;
    int wf_win_mode = 2; // 2=exact Blackman (default, -68 dB, narrow lobe), 3=4-term Blackman-Harris (-92 dB), 1=hann
};

struct WfChannelState {
    std::atomic<int> owner{0};
    std::atomic<int> decim{1};
    std::atomic<uint64_t> i_offset{0};
    std::atomic<double> fs_wf_override{0.0};
    std::atomic<bool> reset_req{true};

    std::mutex mtx;
    double read_pos_f = 0.0; // exact fractional cursor in iq_ring sample units
    double out_sample_idx = 0.0;

    // Reusable work buffers for time-domain fallback (zero per-frame heap allocs)
    std::vector<float> s1_win;
    std::vector<float> mix_r;
    std::vector<float> mix_i;
    std::vector<float> mid_r;
    std::vector<float> mid_i;

    // Wide-zoom FFT/IFFT plans (both length kWfNfft = 8192)
    fftwf_complex* fwd_in = nullptr;
    fftwf_complex* fwd_out = nullptr;
    fftwf_plan fwd_plan = nullptr;
    fftwf_complex* ifft_in = nullptr;
    fftwf_complex* ifft_out = nullptr;
    fftwf_plan ifft_plan = nullptr;
    std::vector<float> bh_win;
    uint32_t rng_state = 0x12345678u;
};

// Exact per-zoom shared-FFT waterfall engine (z0..z13) with Welch power averaging:
// Every zoom z gets its OWN dedicated shared FFT of 5-smooth size N_z ~= Fs_in / df_px(z)
// matching 1:1 display pixel RBW AND exact -3.01 dB/zoom noise scaling (matching zoomCorrection()).
// Low/medium zooms average K (2..8) 50%-overlapped Blackman-Harris blocks inside one frame,
// slashing Rayleigh noise speckle from 5.6 dB down to ~1.5 dB with zero MAX noise-floor inflation.
// Deep zooms (z10..z12) apply light 2-frame linear-power Welch blending at zero extra FFT cost.
// Lazy: only zooms with active readers (within 1.5s) are allocated & computed.
constexpr int kWfPyrLevels = 15; // indexed directly by zoom 0..14

struct WfPyramidFrame {
    int n_fft = 0;
    int n_bins = 0;               // complex: n_fft (-sr/2..+sr/2); real: n_fft/2 (0..+sr/2)
    bool is_real = false;
    double sr = 0.0;
    double cf = 0.0;
    uint64_t ts_ns = 0;
    uint64_t wp = 0;
    std::vector<float> pwr;
};

struct WfPyramidLevel {
    int n_fft = 0;
    bool is_real = false;
    float win_cg = 0.5f;
    fftwf_complex* in_buf = nullptr;
    float* r_in_buf = nullptr;
    fftwf_complex* out_buf = nullptr;
    fftwf_plan plan = nullptr;
    std::vector<float> bh_win;

    // 2-frame sliding Welch state for deep zooms (K == 1): zero extra FFTs, cuts speckle nearly in half
    std::vector<float> prev_raw_pwr;
    uint64_t prev_raw_wp = 0;
    double prev_raw_sr = 0.0;
    bool has_prev_raw = false;

    // 3-slot reusable frame pool (zero steady-state allocs, lock-free reads)
    std::shared_ptr<WfPyramidFrame> pool[3];
    int pool_idx = 0;

    std::mutex pub_mtx;
    std::shared_ptr<const WfPyramidFrame> published;
    uint64_t last_wp = 0;

    std::atomic<uint64_t> last_used_ns{0};
    std::atomic<int> req_n_fft{0};
    std::atomic<int> active_n_fft{0};
};

struct WfPyramid {
    WfPyramidLevel levels[kWfPyrLevels];
    std::mutex cv_mtx;
    std::condition_variable wake_cv;
    std::condition_variable ready_cv;
    std::atomic<int> max_req_fps{35};
    std::atomic<uint64_t> max_req_fps_ts_ns{0};
    std::atomic<uint64_t> stat_fft_ns{0};
    std::atomic<uint32_t> stat_active_mask{0};
};

// Narrow zoom-DDC streams for deep waterfall zooms (z9..z14): extracted directly from the shared
// overlap-save DDC spectrum (ddc.spec_buf) every DSP block, so z9..z14 never need multi-million-point FFTs.
constexpr int kZoomTiers = 4;
constexpr double kZoomTierFs[kZoomTiers] = { 12000.0, 24000.0, 48000.0, 96000.0 };
constexpr size_t kZoomRingSize = 32768;
constexpr size_t kZoomRingMask = kZoomRingSize - 1;

struct WfZoomSlot {
    std::mutex mtx;                 // protects config + ring (DSP writer vs. WF reader)
    int tier = -1;
    uint32_t epoch = 0;
    double cf_hz = 0.0;
    double fine_phase = 0.0;
    std::vector<std::complex<float>> ring;
    std::atomic<uint64_t> wr{0};
    std::atomic<uint64_t> last_used_ns{0};

    // reader-only state (one WF task per slot)
    uint64_t last_read_wr = 0;
    int n_fft = 0;
    fftwf_complex* in = nullptr;
    fftwf_complex* out = nullptr;
    fftwf_plan plan = nullptr;
    int win_len = 0;
    int win_mode = -1;
    float win_cg = 0.42f;
    std::vector<float> win;
    std::vector<float> pwr;
};

struct SnrPoint {
    int64_t ts = 0;
    float snr_db = 0.0f;
    float sig_db = -120.0f;
    float noise_db = -120.0f;
};

struct SnrLoggerState {
    std::mutex mtx;
    std::atomic<bool> enabled{false};
    std::atomic<double> freq_khz{4625.0};
    std::atomic<int> bw_hz{3000};
    std::atomic<int> interval_sec{60};
    std::atomic<int> keep_days{7};
    std::atomic<bool> force_sample{false};
    std::atomic<bool> reset_accum{false};
    std::string label = "UVB-76";
    std::string location;
    double lat = 999.0; // 999 = unset (fallback to RX_GPS / RX_QRA)
    double lon = 999.0;

    std::atomic<bool> in_band{false};
    std::atomic<float> cur_snr_db{0.0f};
    std::atomic<float> cur_sig_db{-120.0f};
    std::atomic<float> cur_noise_db{-120.0f};

    std::vector<SnrPoint> points;
    int64_t last_compact_ts = 0;
};

struct SoftFpga {
    SoftConfig cfg;
    SnrLoggerState snr_log;
    std::atomic<bool> initialized{false};
    std::atomic<bool> running{false};
    std::atomic<bool> rx_started{false};

    std::atomic<double> rx_freq_hz[kMaxSoftRx];

    std::atomic<bool> tcp_connected{false};
    std::atomic<bool> sdrplay_enabled{false};
    std::atomic<double> sdrplay_sr{2000000.0};
    std::atomic<bool> rtlsdr_enabled{false};
    std::atomic<double> rtlsdr_sr{2400000.0};
    std::atomic<bool> rx888_enabled{false};
    std::atomic<double> rx888_sr{64000000.0};
    std::atomic<bool> active_is_real{false};
    std::atomic<double> active_sr{192000.0};
    std::atomic<double> active_cf{7100000.0};
    std::atomic<uint32_t> cf_seq{1};

    std::vector<std::complex<float>> iq_ring;
    std::atomic<uint64_t> iq_write_pos{0};
    std::vector<float> real_ring;
    std::atomic<uint64_t> real_write_pos{0};

    // Interleaved RX output FIFO: [frame][ch * 2 + (I/Q)]
    std::mutex rx_mtx;
    std::condition_variable rx_cv;
    std::vector<s4_t> rx_fifo;
    uint64_t rx_wr = 0;
    uint64_t rx_rd = 0;
    double rx_rd_f = 0.0;
    double rx_rate_smooth = 1.0;
    uint64_t rx_pace_t0_ns = 0;
    uint64_t rx_paced_frames = 0;
    int rx_stride = 8;
    bool rx_primed = false;

    WfChannelState wf[MAX_WF_CHANS];
    WfPyramid wf_pyr;

    WfZoomSlot zslots[MAX_WF_CHANS];
    std::atomic<double> zoom_tier_fs[kZoomTiers];
    std::atomic<uint32_t> zoom_epoch{1};
    std::mutex zoom_cv_mtx;
    std::condition_variable zoom_cv;

    std::atomic<soft_sock_t> listen_fd{kInvalidSock};
    std::atomic<soft_sock_t> client_fd{kInvalidSock};
    std::mutex tcp_mtx;

    std::thread tcp_thread;
    std::thread dsp_thread;
    std::thread wf_pyr_thread;

    std::mutex fftw_mtx;

    ~SoftFpga() {
        running.store(false);
        rx_cv.notify_all();
        wf_pyr.wake_cv.notify_all();
        wf_pyr.ready_cv.notify_all();
        try { sdrplay_bridge_stop(); } catch (...) {}
        try { rx888_bridge_stop(); } catch (...) {}
        try { rtlsdr_bridge_stop(); } catch (...) {}
        soft_sock_t lfd = listen_fd.exchange(kInvalidSock);
        if (soft_sock_is_valid(lfd)) { shutdown(lfd, SHUT_RDWR); soft_close_sock(lfd); }
        soft_sock_t cfd = client_fd.exchange(kInvalidSock);
        if (soft_sock_is_valid(cfd)) { shutdown(cfd, SHUT_RDWR); soft_close_sock(cfd); }
        try { if (tcp_thread.joinable()) tcp_thread.detach(); } catch (...) {}
        try { if (dsp_thread.joinable()) dsp_thread.detach(); } catch (...) {}
        try { if (wf_pyr_thread.joinable()) wf_pyr_thread.detach(); } catch (...) {}
    }
};

SoftFpga g_fpga;

double env_double(const char* name, double def_val)
{
    const char* s = getenv(name);
    if (!s || !s[0]) return def_val;
    char* end = nullptr;
    double v = strtod(s, &end);
    return (end != s && std::isfinite(v)) ? v : def_val;
}

int env_int(const char* name, int def_val)
{
    const char* s = getenv(name);
    if (!s || !s[0]) return def_val;
    return atoi(s);
}

uint64_t monotonic_ns()
{
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

inline float fast_uniform(uint32_t& state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return static_cast<float>(state & 0x00FFFFFFu) * (1.0f / 16777216.0f);
}

inline float fast_gauss(uint32_t& state)
{
    float s = fast_uniform(state) + fast_uniform(state)
            + fast_uniform(state) + fast_uniform(state) - 2.0f;
    return s * 1.7320508f;
}

bool recv_exact(soft_sock_t fd, void* dst, size_t nbytes)
{
    uint8_t* p = static_cast<uint8_t*>(dst);
    size_t got = 0;
    while (got < nbytes && g_fpga.running.load()) {
#ifdef _WIN32
        int r = recv(fd, reinterpret_cast<char*>(p + got), static_cast<int>(nbytes - got), 0);
        if (r > 0) {
            got += static_cast<size_t>(r);
        } else if (r == 0) {
            return false;
        } else {
            int err = WSAGetLastError();
            if (err == WSAEINTR || err == WSAETIMEDOUT || err == WSAEWOULDBLOCK) continue;
            return false;
        }
#else
        ssize_t r = recv(fd, p + got, nbytes - got, 0);
        if (r > 0) {
            got += static_cast<size_t>(r);
        } else if (r == 0) {
            return false;
        } else {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return false;
        }
#endif
    }
    return got == nbytes;
}

void tcp_accept_loop()
{
    if (g_fpga.cfg.tcp_port <= 0) return;

    soft_sock_t lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (!soft_sock_is_valid(lfd)) {
        perror("opensdr: socket");
        return;
    }
    int opt = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

    struct sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(static_cast<uint16_t>(g_fpga.cfg.tcp_port));

    if (bind(lfd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        perror("opensdr: bind");
        soft_close_sock(lfd);
        return;
    }
    if (listen(lfd, 2) < 0) {
        perror("opensdr: listen");
        soft_close_sock(lfd);
        return;
    }
    g_fpga.listen_fd.store(lfd);
    printf("opensdr: listening for %s IQ on TCP port %d (SR=%.0f Hz, CF=%.3f kHz, prebuf=%d ms)\n",
           g_fpga.cfg.fmt_cs16 ? "cs16" : "cf32",
           g_fpga.cfg.tcp_port,
           g_fpga.cfg.ext_sr,
           g_fpga.cfg.ext_cf / 1000.0,
           g_fpga.cfg.prebuf_ms);
    fflush(stdout);

    while (g_fpga.running.load()) {
        struct sockaddr_in cli;
        socklen_t clen = sizeof(cli);
        soft_sock_t cfd = accept(lfd, reinterpret_cast<struct sockaddr*>(&cli), &clen);
        if (!soft_sock_is_valid(cfd)) {
            if (!g_fpga.running.load()) break;
#ifndef _WIN32
            if (errno == EINTR) continue;
#endif
            usleep(20000);
            continue;
        }

        int rcvbuf = 4 * 1024 * 1024;
        setsockopt(cfd, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcvbuf), sizeof(rcvbuf));
        int nodelay = 1;
        setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
#ifdef TCP_QUICKACK
        int quickack = 1;
        setsockopt(cfd, IPPROTO_TCP, TCP_QUICKACK, reinterpret_cast<const char*>(&quickack), sizeof(quickack));
#endif
#ifdef _WIN32
        DWORD rcv_ms = 200;
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&rcv_ms), sizeof(rcv_ms));
#else
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 200000;
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif

        {
            std::lock_guard<std::mutex> lk(g_fpga.tcp_mtx);
            soft_sock_t old_fd = g_fpga.client_fd.exchange(cfd);
            if (soft_sock_is_valid(old_fd)) {
                shutdown(old_fd, SHUT_RDWR);
                soft_close_sock(old_fd);
            }
            g_fpga.tcp_connected.store(true);
        }

        char ipbuf[64] = {};
        inet_ntop(AF_INET, &cli.sin_addr, ipbuf, sizeof(ipbuf));
        printf("opensdr: IQ client connected from %s:%u\n", ipbuf, ntohs(cli.sin_port));
        fflush(stdout);
    }

    soft_close_sock(lfd);
    g_fpga.listen_fd.store(kInvalidSock);
}

void generate_synthetic_iq(std::complex<float>* dst, int count, uint64_t start_n,
                           double sr_hz, uint32_t& rng)
{
    const double inv_sr = 1.0 / sr_hz;
    for (int i = 0; i < count; i++) {
        const double t = static_cast<double>(start_n + static_cast<uint64_t>(i)) * inv_sr;

        float re = fast_gauss(rng) * 0.0012f;
        float im = fast_gauss(rng) * 0.0012f;

        const double uvb_phase = std::fmod(t, 2.5);
        if (uvb_phase >= 0.5 && uvb_phase < 1.5) {
            for (int h = 1; h <= 6; h++) {
                const float amp = 0.010f / std::sqrt(static_cast<float>(h));
                const double ph = kTwoPi * (120.0 * h) * t;
                re += amp * static_cast<float>(std::cos(ph));
                im += amp * static_cast<float>(std::sin(ph));
            }
        }

        if (std::sin(kTwoPi * 0.45 * t) > -0.1) {
            const float env = 0.6f + 0.4f * static_cast<float>(std::sin(kTwoPi * 3.1 * t));
            const double ph1 = kTwoPi * (15550.0 * t - (180.0 / (kTwoPi * 1.7)) * std::cos(kTwoPi * 1.7 * t));
            const double ph2 = kTwoPi * 16150.0 * t;
            const double ph3 = kTwoPi * 16850.0 * t;
            re += env * (0.008f * static_cast<float>(std::cos(ph1))
                       + 0.005f * static_cast<float>(std::cos(ph2))
                       + 0.003f * static_cast<float>(std::cos(ph3)));
            im += env * (0.008f * static_cast<float>(std::sin(ph1))
                       + 0.005f * static_cast<float>(std::sin(ph2))
                       + 0.003f * static_cast<float>(std::sin(ph3)));
        }
        if (std::fmod(t, 4.0) < 0.016) {
            const float qr = fast_gauss(rng) * 0.10f;
            const float qi = fast_gauss(rng) * 0.10f;
            const double phq = kTwoPi * 15000.0 * t;
            const float cq = static_cast<float>(std::cos(phq));
            const float sq = static_cast<float>(std::sin(phq));
            re += qr * cq - qi * sq;
            im += qr * sq + qi * cq;
        }

        if (std::fmod(t, 1.2) < 0.6) {
            const double phc = kTwoPi * 30700.0 * t;
            re += 0.0028f * static_cast<float>(std::cos(phc));
            im += 0.0028f * static_cast<float>(std::sin(phc));
        }
        {
            const double phs = kTwoPi * 35000.0 * t;
            re += 0.055f * static_cast<float>(std::cos(phs));
            im += 0.055f * static_cast<float>(std::sin(phs));
        }
        {
            const float am_env = 0.020f * (1.0f + 0.7f * static_cast<float>(std::sin(kTwoPi * 1000.0 * t)));
            const double pha = kTwoPi * (-20000.0) * t;
            re += am_env * static_cast<float>(std::cos(pha));
            im += am_env * static_cast<float>(std::sin(pha));
        }

        dst[i] = std::complex<float>(re, im);
    }
}

constexpr int kMaxDspWorkers = 1;

// Blackman-windowed sinc low-pass (L taps, cutoff fc in cycles/sample) as an n_dft-point frequency response
std::vector<std::complex<float>> design_fastconv_lp(int L, int n_dft, double fc, double norm)
{
    std::vector<double> h_fir(L, 0.0);
    double sum = 0.0;
    for (int n = 0; n < L; n++) {
        const double x = static_cast<double>(n) - 0.5 * (L - 1);
        const double sinc_v = (std::abs(x) < 1e-12) ? 1.0 : std::sin(kTwoPi * fc * x) / (kTwoPi * fc * x);
        const double w = 0.42 - 0.5 * std::cos(kTwoPi * n / (L - 1)) + 0.08 * std::cos(2.0 * kTwoPi * n / (L - 1));
        h_fir[n] = 2.0 * fc * sinc_v * w;
        sum += h_fir[n];
    }
    for (int n = 0; n < L; n++) h_fir[n] /= sum;

    std::vector<std::complex<float>> H(n_dft, std::complex<float>(0.0f, 0.0f));
    for (int k = 0; k < n_dft; k++) {
        const double step = -kTwoPi * static_cast<double>(k) / static_cast<double>(n_dft);
        const double cs = std::cos(step), ss = std::sin(step);
        double cr = 1.0, ci = 0.0, re = 0.0, im = 0.0;
        for (int n = 0; n < L; n++) {
            re += h_fir[n] * cr;
            im += h_fir[n] * ci;
            const double nr = cr * cs - ci * ss;
            ci = cr * ss + ci * cs;
            cr = nr;
        }
        H[k] = std::complex<float>(static_cast<float>(re * norm), static_cast<float>(im * norm));
    }
    return H;
}

struct DdcPlans {
    double sr_in = 0.0;
    double sr_out = 0.0;
    bool is_real = false;
    int n_in = 0;
    int h_in = 0;
    int n_out = 0;
    int h_out = 0;

    fftwf_complex* in_buf = nullptr;
    float* real_in_buf = nullptr;
    fftwf_complex* spec_buf = nullptr;
    fftwf_complex* ch_spec[kMaxDspWorkers] = {};
    fftwf_complex* ch_time[kMaxDspWorkers] = {};
    fftwf_plan fwd_plan = nullptr;
    fftwf_plan inv_plan = nullptr;

    std::vector<std::complex<float>> h_lp;

    // Zoom-DDC tiers (decimated narrow IQ for z9..z14)
    int z_h[kZoomTiers] = {};
    int z_n[kZoomTiers] = {};
    double z_fs[kZoomTiers] = {};
    fftwf_complex* z_spec[kZoomTiers] = {};
    fftwf_complex* z_time[kZoomTiers] = {};
    fftwf_plan z_plan[kZoomTiers] = {};
    std::vector<std::complex<float>> z_hlp[kZoomTiers];

    void destroy()
    {
        std::lock_guard<std::mutex> lk(g_fpga.fftw_mtx);
        for (int t = 0; t < kZoomTiers; t++) {
            if (z_plan[t]) { fftwf_destroy_plan(z_plan[t]); z_plan[t] = nullptr; }
            if (z_spec[t]) { fftwf_free(z_spec[t]); z_spec[t] = nullptr; }
            if (z_time[t]) { fftwf_free(z_time[t]); z_time[t] = nullptr; }
            z_hlp[t].clear();
            z_h[t] = z_n[t] = 0;
            z_fs[t] = 0.0;
        }
        if (fwd_plan) { fftwf_destroy_plan(fwd_plan); fwd_plan = nullptr; }
        if (inv_plan) { fftwf_destroy_plan(inv_plan); inv_plan = nullptr; }
        if (in_buf) { fftwf_free(in_buf); in_buf = nullptr; }
        if (real_in_buf) { fftwf_free(real_in_buf); real_in_buf = nullptr; }
        if (spec_buf) { fftwf_free(spec_buf); spec_buf = nullptr; }
        for (int w = 0; w < kMaxDspWorkers; w++) {
            if (ch_spec[w]) { fftwf_free(ch_spec[w]); ch_spec[w] = nullptr; }
            if (ch_time[w]) { fftwf_free(ch_time[w]); ch_time[w] = nullptr; }
        }
    }

    void init(double sr_in_hz, double sr_out_hz, bool real_input = false)
    {
        destroy();
        if (sr_in_hz < sr_out_hz) sr_in_hz = sr_out_hz;
        sr_in = sr_in_hz;
        sr_out = sr_out_hz;
        is_real = real_input;

        const int sr_i = static_cast<int>(std::llround(sr_in_hz));
        const int sr_o = static_cast<int>(std::llround(sr_out_hz));
        const int max_hop_in = is_real ? 360000 : 81920;
        int hop_hz = 0;
        if ((sr_i % 200 == 0) && (sr_o % 200 == 0) && (sr_i / 200 <= max_hop_in)) {
            hop_hz = 200;
        } else if ((sr_i % 250 == 0) && (sr_o % 250 == 0) && (sr_i / 250 <= max_hop_in)) {
            hop_hz = 250;
        } else if ((sr_i % 100 == 0) && (sr_o % 100 == 0) && (sr_i / 100 <= max_hop_in)) {
            hop_hz = 100;
        } else if ((sr_i % 50 == 0) && (sr_o % 50 == 0) && (sr_i / 50 <= max_hop_in)) {
            hop_hz = 50;
        }

        if (hop_hz > 0) {
            h_in = sr_i / hop_hz;
            h_out = sr_o / hop_hz;
        } else {
            h_out = 120;
            h_in = std::max(h_out, static_cast<int>(std::llround(h_out * sr_in_hz / sr_out_hz)));
        }
        if (h_in < h_out) h_in = h_out;
        n_in = 2 * h_in;
        n_out = 2 * h_out;

        {
            std::lock_guard<std::mutex> lk(g_fpga.fftw_mtx);
            for (int w = 0; w < kMaxDspWorkers; w++) {
                ch_spec[w] = fftwf_alloc_complex(n_out);
                ch_time[w] = fftwf_alloc_complex(n_out);
            }
            if (is_real) {
                real_in_buf = fftwf_alloc_real(n_in);
                spec_buf = fftwf_alloc_complex(n_in / 2 + 1);
                int nthr = (n_in >= 250000) ? 2 : 1;
                if (nthr > 1) fftwf_plan_with_nthreads(nthr);
                fwd_plan = fftwf_plan_dft_r2c_1d(n_in, real_in_buf, spec_buf, FFTW_ESTIMATE);
                if (nthr > 1) fftwf_plan_with_nthreads(1);
            } else {
                in_buf = fftwf_alloc_complex(n_in);
                spec_buf = fftwf_alloc_complex(n_in);
                fwd_plan = fftwf_plan_dft_1d(n_in, in_buf, spec_buf, FFTW_FORWARD, FFTW_ESTIMATE);
            }
            inv_plan = fftwf_plan_dft_1d(n_out, ch_spec[0], ch_time[0], FFTW_BACKWARD, FFTW_MEASURE);
        }

        const int L = h_out + 1;
        const double fc = 0.42;
        std::vector<double> h_fir(L, 0.0);
        double sum = 0.0;
        for (int n = 0; n < L; n++) {
            const double x = static_cast<double>(n) - 0.5 * (L - 1);
            const double sinc_v = (std::abs(x) < 1e-12) ? 1.0 : std::sin(kTwoPi * fc * x) / (kTwoPi * fc * x);
            const double w = 0.42 - 0.5 * std::cos(kTwoPi * n / (L - 1))
                                  + 0.08 * std::cos(2.0 * kTwoPi * n / (L - 1));
            h_fir[n] = 2.0 * fc * sinc_v * w;
            sum += h_fir[n];
        }
        for (int n = 0; n < L; n++) h_fir[n] /= sum;

        h_lp.assign(n_out, std::complex<float>(0.0f, 0.0f));
        // Real ADC positive-sideband extraction needs 2x analytic signal gain
        const double norm = (is_real ? 2.0 : 1.0) / static_cast<double>(n_in);
        for (int k = 0; k < n_out; k++) {
            double re = 0.0, im = 0.0;
            for (int n = 0; n < L; n++) {
                const double ang = -kTwoPi * k * n / n_out;
                re += h_fir[n] * std::cos(ang);
                im += h_fir[n] * std::sin(ang);
            }
            h_lp[k] = std::complex<float>(static_cast<float>(re * norm), static_cast<float>(im * norm));
        }

        // Narrow zoom-DDC tiers: same overlap-save block grid, decimated to ~12/24/48/96 kHz
        {
            const double block_rate = sr_in / static_cast<double>(h_in);
            for (int t = 0; t < kZoomTiers; t++) {
                const int hz = std::max(32, static_cast<int>(std::llround(kZoomTierFs[t] / block_rate)));
                const int nz = 2 * hz;
                const double fsz = static_cast<double>(hz) * block_rate;
                if (fsz > sr_in * 0.95 || nz > (is_real ? (n_in / 2) : n_in)) continue;
                {
                    std::lock_guard<std::mutex> lk(g_fpga.fftw_mtx);
                    z_spec[t] = fftwf_alloc_complex(nz);
                    z_time[t] = fftwf_alloc_complex(nz);
                    z_plan[t] = fftwf_plan_dft_1d(nz, z_spec[t], z_time[t], FFTW_BACKWARD, FFTW_ESTIMATE);
                }
                z_hlp[t] = design_fastconv_lp(hz + 1, nz, 0.42, norm);
                z_h[t] = hz;
                z_n[t] = nz;
                z_fs[t] = fsz;
            }
        }

        printf("opensdr: DDC ready (%s) sr_in=%.0f Hz -> sr_out=%.0f Hz (N_in=%d, N_out=%d, hop=%.2f ms)\n",
               is_real ? "REAL r2c" : "IQ c2c", sr_in, sr_out, n_in, n_out, 1000.0 * h_out / sr_out);
        fflush(stdout);
    }
};

void dsp_worker_loop()
{
    while (g_fpga.running.load() && (snd_rate <= 0 || rx_chans <= 0)) {
        usleep(5000);
    }
    if (!g_fpga.running.load()) return;

    const int n_ch = std::min(rx_chans, kMaxSoftRx);
    {
        std::lock_guard<std::mutex> lk(g_fpga.rx_mtx);
        g_fpga.rx_stride = 2 * rx_chans;
        g_fpga.rx_fifo.assign(kRxFifoFrames * g_fpga.rx_stride, 0);
        g_fpga.rx_wr = 0;
        g_fpga.rx_rd = 0;
        g_fpga.rx_rd_f = 0.0;
        g_fpga.rx_rate_smooth = 1.0;
        g_fpga.rx_pace_t0_ns = 0;
        g_fpga.rx_paced_frames = 0;
        g_fpga.rx_primed = false;
    }

    DdcPlans ddc;
    enum SrcMode { SRC_SYNTH = 0, SRC_TCP = 1, SRC_SDRPLAY = 2, SRC_RTLSDR = 3, SRC_RX888 = 4 };
    SrcMode prev_mode = SRC_SYNTH;
    bool first_init = true;
    double cur_sr = g_fpga.active_sr.load(std::memory_order_relaxed);
    if (cur_sr <= 0.0) cur_sr = 192000.0;
    double cur_cf = g_fpga.active_cf.load(std::memory_order_relaxed);
    bool cur_is_real = g_fpga.active_is_real.load(std::memory_order_relaxed);

    std::vector<std::complex<float>> overlap;
    std::vector<std::complex<float>> hop_buf;
    std::vector<float> real_overlap;
    std::vector<float> real_hop_buf;
    std::vector<uint8_t> raw_bytes;
    std::vector<s4_t> out_block;

    double ch_fine_phase[kMaxSoftRx] = {};
    uint64_t blk_idx = 0;
    uint64_t synth_sample = 0;
    uint32_t synth_rng = 0x51A09E3Bu;
    std::complex<float> dc_avg(0.0f, 0.0f);
    float real_dc_avg = 0.0f;
    uint64_t synth_t0_ns = monotonic_ns();
    uint64_t synth_paced_samples = 0;

    uint64_t stat_t0_ns = monotonic_ns();
    uint64_t stat_in_samples = 0;
    uint64_t stat_dsp_ns = 0;
    uint64_t stat_overruns = 0;

    while (g_fpga.running.load()) {
        soft_sock_t cfd = g_fpga.client_fd.load();
        bool use_tcp = soft_sock_is_valid(cfd);
        bool use_sdrplay = !use_tcp && sdrplay_bridge_is_active();
        bool use_rx888  = !use_tcp && !use_sdrplay && rx888_bridge_is_active();
        bool use_rtlsdr = !use_tcp && !use_sdrplay && !use_rx888 && rtlsdr_bridge_is_active();
        SrcMode mode = use_tcp ? SRC_TCP
                     : (use_sdrplay ? SRC_SDRPLAY
                     : (use_rx888 ? SRC_RX888
                     : (use_rtlsdr ? SRC_RTLSDR : SRC_SYNTH)));

        if (first_init || mode != prev_mode) {
            first_init = false;
            prev_mode = mode;
            const double bench_sr = env_double("SOFT_SYNTH_SR", 0.0);
            const bool bench_real = (env_int("SOFT_SYNTH_REAL", 0) != 0);
            cur_is_real = (mode == SRC_RX888) || (mode == SRC_SYNTH && bench_sr > 0.0 && bench_real);
            if (mode == SRC_TCP) {
                cur_sr = g_fpga.cfg.ext_sr;
                cur_cf = g_fpga.cfg.ext_cf;
            } else if (mode == SRC_SDRPLAY) {
                cur_sr = g_fpga.sdrplay_sr.load();
                cur_cf = g_fpga.cfg.ext_cf;
            } else if (mode == SRC_RX888) {
                cur_sr = g_fpga.rx888_sr.load();
                cur_cf = 0.0; // real baseband ADC: 0 .. Fs/2
            } else if (mode == SRC_RTLSDR) {
                cur_sr = g_fpga.rtlsdr_sr.load();
                cur_cf = g_fpga.cfg.ext_cf;
            } else if (bench_sr > 0.0) {
                cur_sr = bench_sr;
                cur_cf = bench_real ? 0.0 : g_fpga.cfg.ext_cf;
            } else {
                cur_sr = 192000.0;
                cur_cf = g_fpga.cfg.ext_cf;
            }
            g_fpga.active_is_real.store(cur_is_real);
            g_fpga.active_sr.store(cur_sr);
            g_fpga.active_cf.store(cur_cf);
            ddc.init(cur_sr, static_cast<double>(snd_rate), cur_is_real);
            for (int t = 0; t < kZoomTiers; t++) g_fpga.zoom_tier_fs[t].store(ddc.z_fs[t], std::memory_order_relaxed);
            g_fpga.zoom_epoch.fetch_add(1, std::memory_order_acq_rel);
            g_fpga.zoom_cv.notify_all();
            for (int lv_i = 0; lv_i < kWfPyrLevels; lv_i++) {
                std::lock_guard<std::mutex> lk(g_fpga.wf_pyr.levels[lv_i].pub_mtx);
                g_fpga.wf_pyr.levels[lv_i].published.reset();
            }
            g_fpga.wf_pyr.wake_cv.notify_all();
            if (cur_is_real) {
                if (g_fpga.real_ring.empty()) g_fpga.real_ring.assign(kRealRingSize, 0.0f);
                real_overlap.assign(ddc.h_in, 0.0f);
                real_hop_buf.resize(ddc.h_in);
            } else {
                overlap.assign(ddc.h_in, std::complex<float>(0.0f, 0.0f));
                hop_buf.resize(ddc.h_in);
            }
            blk_idx = 0;
            dc_avg = std::complex<float>(0.0f, 0.0f);
            real_dc_avg = 0.0f;
            synth_t0_ns = monotonic_ns();
            synth_paced_samples = 0;
            stat_t0_ns = monotonic_ns();
            stat_in_samples = 0;
            stat_dsp_ns = 0;
            stat_overruns = 0;
            {
                std::lock_guard<std::mutex> lk(g_fpga.rx_mtx);
                g_fpga.rx_rd = g_fpga.rx_wr;
                g_fpga.rx_rd_f = static_cast<double>(g_fpga.rx_wr);
                g_fpga.rx_rate_smooth = 1.0;
                g_fpga.rx_pace_t0_ns = 0;
                g_fpga.rx_paced_frames = 0;
                g_fpga.rx_primed = false;
            }
            for (int w = 0; w < MAX_WF_CHANS; w++) g_fpga.wf[w].reset_req.store(true);
        }

        const int h_in = ddc.h_in;
        const int n_in = ddc.n_in;
        const int h_out = ddc.h_out;
        const int n_out = ddc.n_out;

        if (mode == SRC_TCP) {
            const size_t sample_bytes = g_fpga.cfg.fmt_cs16 ? 4 : 8;
            const size_t need_bytes = static_cast<size_t>(h_in) * sample_bytes;
            if (raw_bytes.size() < need_bytes) raw_bytes.resize(need_bytes);

            if (!recv_exact(cfd, raw_bytes.data(), need_bytes)) {
                {
                    std::lock_guard<std::mutex> lk(g_fpga.tcp_mtx);
                    if (g_fpga.client_fd.load() == cfd) {
                        soft_close_sock(cfd);
                        g_fpga.client_fd.store(kInvalidSock);
                        g_fpga.tcp_connected.store(false);
                    }
                }
                printf("opensdr: IQ client disconnected -> fallback to synthetic RF sandbox\n");
                fflush(stdout);
                continue;
            }

            const float gain = g_fpga.cfg.gain_lin;
            if (g_fpga.cfg.fmt_cs16) {
                const int16_t* s = reinterpret_cast<const int16_t*>(raw_bytes.data());
                const float sc = gain * (1.0f / 32768.0f);
                for (int i = 0; i < h_in; i++) {
                    hop_buf[i] = std::complex<float>(s[2 * i] * sc, s[2 * i + 1] * sc);
                }
            } else {
                const float* f = reinterpret_cast<const float*>(raw_bytes.data());
                for (int i = 0; i < h_in; i++) {
                    float re = f[2 * i] * gain;
                    float im = f[2 * i + 1] * gain;
                    if (!std::isfinite(re)) re = 0.0f;
                    if (!std::isfinite(im)) im = 0.0f;
                    hop_buf[i] = std::complex<float>(re, im);
                }
            }

            if (g_fpga.cfg.dc_block) {
                std::complex<float> blk_mean(0.0f, 0.0f);
                for (int i = 0; i < h_in; i++) blk_mean += hop_buf[i];
                blk_mean /= static_cast<float>(h_in);
                dc_avg = dc_avg * 0.92f + blk_mean * 0.08f;
                for (int i = 0; i < h_in; i++) hop_buf[i] -= dc_avg;
            }
        } else if (mode == SRC_SDRPLAY) {
            sdrplay_bridge_poll_events();
            if (!sdrplay_bridge_read(hop_buf.data(), h_in, 500)) {
                continue;
            }
            if (g_fpga.cfg.dc_block) {
                std::complex<float> blk_mean(0.0f, 0.0f);
                for (int i = 0; i < h_in; i++) blk_mean += hop_buf[i];
                blk_mean /= static_cast<float>(h_in);
                dc_avg = dc_avg * 0.92f + blk_mean * 0.08f;
                for (int i = 0; i < h_in; i++) hop_buf[i] -= dc_avg;
            }
        } else if (mode == SRC_RX888) {
            if (!rx888_bridge_read_real(real_hop_buf.data(), h_in, 500)) {
                continue;
            }
            if (g_fpga.cfg.dc_block) {
                float blk_mean = 0.0f;
                for (int i = 0; i < h_in; i++) blk_mean += real_hop_buf[i];
                blk_mean /= static_cast<float>(h_in);
                real_dc_avg = real_dc_avg * 0.92f + blk_mean * 0.08f;
                for (int i = 0; i < h_in; i++) real_hop_buf[i] -= real_dc_avg;
            }
        } else if (mode == SRC_RTLSDR) {
            if (!rtlsdr_bridge_read(hop_buf.data(), h_in, 500)) {
                continue;
            }
            if (g_fpga.cfg.dc_block) {
                std::complex<float> blk_mean(0.0f, 0.0f);
                for (int i = 0; i < h_in; i++) blk_mean += hop_buf[i];
                blk_mean /= static_cast<float>(h_in);
                dc_avg = dc_avg * 0.92f + blk_mean * 0.08f;
                for (int i = 0; i < h_in; i++) hop_buf[i] -= dc_avg;
            }
        } else {
            static std::vector<std::complex<float>> bench_iq_tpl;
            static std::vector<float> bench_real_tpl;
            if (cur_sr > 1000000.0) {
                if (cur_is_real) {
                    if (static_cast<int>(bench_real_tpl.size()) != h_in) {
                        bench_real_tpl.resize(h_in);
                        for (int i = 0; i < h_in; i++) {
                            bench_real_tpl[i] = 0.015f * std::sin(kTwoPi * 7050000.0 * static_cast<double>(i) / cur_sr);
                        }
                    }
                    std::memcpy(real_hop_buf.data(), bench_real_tpl.data(), static_cast<size_t>(h_in) * sizeof(float));
                    for (int i = 0; i < h_in; i++) real_hop_buf[i] += (fast_uniform(synth_rng) - 0.5f) * 0.00693f;
                } else {
                    if (static_cast<int>(bench_iq_tpl.size()) != h_in) {
                        bench_iq_tpl.resize(h_in);
                        for (int i = 0; i < h_in; i++) {
                            double ph = kTwoPi * 150000.0 * static_cast<double>(i) / cur_sr;
                            bench_iq_tpl[i] = std::complex<float>(
                                0.015f * static_cast<float>(std::cos(ph)),
                                0.015f * static_cast<float>(std::sin(ph)));
                        }
                    }
                    std::memcpy(hop_buf.data(), bench_iq_tpl.data(), static_cast<size_t>(h_in) * sizeof(std::complex<float>));
                    for (int i = 0; i < h_in; i++) {
                        hop_buf[i] += std::complex<float>((fast_uniform(synth_rng) - 0.5f) * 0.00693f,
                                                          (fast_uniform(synth_rng) - 0.5f) * 0.00693f);
                    }
                }
            } else {
                generate_synthetic_iq(hop_buf.data(), h_in, synth_sample, cur_sr, synth_rng);
            }
            synth_sample += static_cast<uint64_t>(h_in);
            synth_paced_samples += static_cast<uint64_t>(h_in);

            const uint64_t target_ns = synth_t0_ns
                + static_cast<uint64_t>((static_cast<double>(synth_paced_samples) / cur_sr) * 1e9);
            const uint64_t now_ns = monotonic_ns();
            if (target_ns > now_ns + 500000ULL) {
                usleep(static_cast<useconds_t>((target_ns - now_ns) / 1000ULL));
            }
        }

        const uint64_t dsp_t0 = monotonic_ns();
        if (!cur_is_real) {
            cur_cf = g_fpga.active_cf.load(std::memory_order_relaxed);
        }

        if (cur_is_real) {
            // 1. Push real_hop_buf into real_ring (source for ALL RX-888 waterfall zooms)
            {
                uint64_t wp = g_fpga.real_write_pos.load(std::memory_order_relaxed);
                float* rring = g_fpga.real_ring.data();
                const size_t s0 = static_cast<size_t>(wp & kRealRingMask);
                const size_t first_n = std::min<size_t>(static_cast<size_t>(h_in), kRealRingSize - s0);
                std::memcpy(rring + s0, real_hop_buf.data(), first_n * sizeof(float));
                if (first_n < static_cast<size_t>(h_in)) {
                    std::memcpy(rring, real_hop_buf.data() + first_n, (static_cast<size_t>(h_in) - first_n) * sizeof(float));
                }
                g_fpga.real_write_pos.store(wp + static_cast<uint64_t>(h_in), std::memory_order_release);
            }

            // 2. Overlap-Save Real-to-Complex Forward FFT for all RX channels (0 .. Fs/2)
            std::memcpy(ddc.real_in_buf, real_overlap.data(), static_cast<size_t>(h_in) * sizeof(float));
            std::memcpy(ddc.real_in_buf + h_in, real_hop_buf.data(), static_cast<size_t>(h_in) * sizeof(float));
            std::memcpy(real_overlap.data(), real_hop_buf.data(), static_cast<size_t>(h_in) * sizeof(float));
            fftwf_execute(ddc.fwd_plan);
        } else {
            // 1. Push hop_buf into time-domain IQ ring buffer (2-chunk memcpy, zero per-sample modulo)
            {
                uint64_t wp = g_fpga.iq_write_pos.load(std::memory_order_relaxed);
                std::complex<float>* iring = g_fpga.iq_ring.data();
                const size_t s0 = static_cast<size_t>(wp & kIqRingMask);
                const size_t first_n = std::min<size_t>(static_cast<size_t>(h_in), kIqRingSize - s0);
                std::memcpy(iring + s0, hop_buf.data(), first_n * sizeof(std::complex<float>));
                if (first_n < static_cast<size_t>(h_in)) {
                    std::memcpy(iring, hop_buf.data() + first_n, (static_cast<size_t>(h_in) - first_n) * sizeof(std::complex<float>));
                }
                g_fpga.iq_write_pos.store(wp + static_cast<uint64_t>(h_in), std::memory_order_release);
            }

            // 2. Overlap-Save Forward FFT for RX channels (ABI-identical float[2] memcpy)
            std::memcpy(ddc.in_buf, overlap.data(), static_cast<size_t>(h_in) * sizeof(std::complex<float>));
            std::memcpy(ddc.in_buf + h_in, hop_buf.data(), static_cast<size_t>(h_in) * sizeof(std::complex<float>));
            std::memcpy(overlap.data(), hop_buf.data(), static_cast<size_t>(h_in) * sizeof(std::complex<float>));
            fftwf_execute(ddc.fwd_plan);
        }

        // 2b. Background 24/7 Admin SNR Logger (zero extra FFT; 8-block linear-power Welch avg -> 0.0 dB on pure noise, exact S-meter dBm)
        {
            static uint64_t snr_last_sub_ns = 0;
            static double snr_acc_snr = 0.0, snr_acc_sig = 0.0, snr_acc_noise = 0.0;
            static int snr_acc_cnt = 0;
            static int64_t snr_last_bucket = -1;
            static std::vector<float> snr_bin_acc;
            static int snr_bin_k = 0;
            static int snr_bin_b0 = 0;
            static int snr_bin_n = 0;
            static double snr_bin_df = 0.0;
            static std::vector<float> snr_noise_buf;

            if (g_fpga.snr_log.reset_accum.exchange(false, std::memory_order_relaxed)) {
                snr_acc_snr = snr_acc_sig = snr_acc_noise = 0.0;
                snr_acc_cnt = 0;
                snr_last_bucket = -1;
                snr_bin_k = 0;
                snr_bin_n = 0;
            }

            const bool log_on = g_fpga.snr_log.enabled.load(std::memory_order_relaxed);
            const bool force_now = g_fpga.snr_log.force_sample.load(std::memory_order_relaxed);
            // Sample 8 sub-blocks spaced 60 ms apart (~480 ms per probe -> collapses Rayleigh noise variance by 8x)
            if ((log_on || force_now) && (force_now || dsp_t0 >= snr_last_sub_ns + 60000000ULL)) {
                snr_last_sub_ns = dsp_t0;
                const double tgt_hz = g_fpga.snr_log.freq_khz.load(std::memory_order_relaxed) * 1000.0;
                const double bw_hz = static_cast<double>(std::max(200, std::min(20000, g_fpga.snr_log.bw_hz.load(std::memory_order_relaxed))));
                const double df = cur_sr / static_cast<double>(n_in);
                const double lo_hz = cur_is_real ? 3000.0 : (cur_cf - 0.485 * cur_sr);
                const double hi_hz = cur_is_real ? (0.485 * cur_sr) : (cur_cf + 0.485 * cur_sr);

                if (tgt_hz >= lo_hz && tgt_hz <= hi_hz && df > 0.1 && n_in >= 64) {
                    const fftwf_complex* sb = ddc.spec_buf;
                    constexpr float a0 = 0.35875f;
                    constexpr float a1 = 0.244145f;
                    constexpr float a2 = 0.07064f;
                    constexpr float a3 = 0.00584f;
                    constexpr float kBhEnbw = 2.00435f;
                    // True full-scale^2 linear power per bin (unit complex tone A=1.0 -> p=1.0)
                    const float inv_n = (cur_is_real ? 2.0f : 1.0f) / (static_cast<float>(n_in) * a0);
                    const float sc = inv_n * inv_n;

                    auto eval_bh_pwr = [&](int b_signed) -> float {
                        int k;
                        if (cur_is_real) {
                            if (b_signed < 3 || b_signed >= (n_in >> 1) - 3) return -1.0f;
                            k = b_signed;
                            const float re = a0 * sb[k][0] - a1 * (sb[k - 1][0] + sb[k + 1][0])
                                           + a2 * (sb[k - 2][0] + sb[k + 2][0]) - a3 * (sb[k - 3][0] + sb[k + 3][0]);
                            const float im = a0 * sb[k][1] - a1 * (sb[k - 1][1] + sb[k + 1][1])
                                           + a2 * (sb[k - 2][1] + sb[k + 2][1]) - a3 * (sb[k - 3][1] + sb[k + 3][1]);
                            return (re * re + im * im) * sc;
                        } else {
                            int half = n_in >> 1;
                            if (b_signed <= -half + 3 || b_signed >= half - 3) return -1.0f;
                            k = (b_signed >= 0) ? b_signed : (n_in + b_signed);
                            auto wrap = [&](int idx) -> int {
                                if (idx < 0) return idx + n_in;
                                if (idx >= n_in) return idx - n_in;
                                return idx;
                            };
                            const int km1 = wrap(k - 1), kp1 = wrap(k + 1);
                            const int km2 = wrap(k - 2), kp2 = wrap(k + 2);
                            const int km3 = wrap(k - 3), kp3 = wrap(k + 3);
                            const float re = a0 * sb[k][0] - a1 * (sb[km1][0] + sb[kp1][0])
                                           + a2 * (sb[km2][0] + sb[kp2][0]) - a3 * (sb[km3][0] + sb[kp3][0]);
                            const float im = a0 * sb[k][1] - a1 * (sb[km1][1] + sb[kp1][1])
                                           + a2 * (sb[km2][1] + sb[kp2][1]) - a3 * (sb[km3][1] + sb[kp3][1]);
                            return (re * re + im * im) * sc;
                        }
                    };

                    const double rel_hz = cur_is_real ? tgt_hz : (tgt_hz - cur_cf);
                    const int b_c = static_cast<int>(std::llround(rel_hz / df));
                    const int b_half = std::max(2, static_cast<int>(std::ceil((0.5 * bw_hz) / df)));
                    const int b_guard = b_half + std::max(2, b_half / 2);
                    const int wing_bins = std::max(20, std::min(b_half * 4, static_cast<int>(std::ceil(30000.0 / df))));
                    const int b_outer = b_guard + wing_bins;
                    const int span_b0 = b_c - b_outer;
                    const int span_n = 2 * b_outer + 1;

                    if (snr_bin_n != span_n || snr_bin_b0 != span_b0 || std::abs(snr_bin_df - df) > 0.01) {
                        snr_bin_acc.assign(static_cast<size_t>(span_n), 0.0f);
                        snr_bin_k = 0;
                        snr_bin_b0 = span_b0;
                        snr_bin_n = span_n;
                        snr_bin_df = df;
                    }

                    for (int i = 0; i < span_n; i++) {
                        const float p = eval_bh_pwr(span_b0 + i);
                        if (p >= 0.0f) snr_bin_acc[static_cast<size_t>(i)] += p;
                    }
                    snr_bin_k++;

                    if (snr_bin_k >= 8 || force_now) {
                        const float inv_k = 1.0f / static_cast<float>(snr_bin_k);
                        double pb_sum = 0.0;
                        float pb_peak = 0.0f;
                        int pb_cnt = 0;
                        for (int b = b_c - b_half; b <= b_c + b_half; b++) {
                            const int idx = b - span_b0;
                            if (idx >= 0 && idx < span_n) {
                                const float p = snr_bin_acc[static_cast<size_t>(idx)] * inv_k;
                                if (p > 0.0f) {
                                    pb_sum += static_cast<double>(p);
                                    if (p > pb_peak) pb_peak = p;
                                    pb_cnt++;
                                }
                            }
                        }

                        snr_noise_buf.clear();
                        for (int b = b_c - b_outer; b <= b_c - b_guard; b++) {
                            const int idx = b - span_b0;
                            if (idx >= 0 && idx < span_n) {
                                const float p = snr_bin_acc[static_cast<size_t>(idx)] * inv_k;
                                if (p > 0.0f) snr_noise_buf.push_back(p);
                            }
                        }
                        for (int b = b_c + b_guard; b <= b_c + b_outer; b++) {
                            const int idx = b - span_b0;
                            if (idx >= 0 && idx < span_n) {
                                const float p = snr_bin_acc[static_cast<size_t>(idx)] * inv_k;
                                if (p > 0.0f) snr_noise_buf.push_back(p);
                            }
                        }

                        if (pb_cnt > 0 && snr_noise_buf.size() >= 6) {
                            std::sort(snr_noise_buf.begin(), snr_noise_buf.end());
                            float p_noise_bin = 1e-30f;
                            if (snr_bin_k >= 4) {
                                // Trimmed mean [20%..65%] rejects adjacent stations while tracking true mean noise PSD
                                const size_t i0 = (snr_noise_buf.size() * 20) / 100;
                                const size_t i1 = std::max(i0 + 1, (snr_noise_buf.size() * 65) / 100);
                                double s = 0.0;
                                for (size_t i = i0; i < i1; i++) s += static_cast<double>(snr_noise_buf[i]);
                                // Small bias correction for [20..65]% trimmed Gamma(k=8) mean (~0.925x of true mean)
                                p_noise_bin = std::max(static_cast<float>((s / static_cast<double>(i1 - i0)) / 0.925), 1e-30f);
                            } else {
                                // Unbiased median-to-mean for single exponential block: mean = median / ln(2)
                                const float med = snr_noise_buf[snr_noise_buf.size() / 2];
                                p_noise_bin = std::max(med / 0.693147f, 1e-30f);
                            }

                            const float p_pb_mean = static_cast<float>(pb_sum / static_cast<double>(pb_cnt));
                            // Exact total in-band power (matching S-meter integration over passband BW!)
                            const float p_inband = std::max(static_cast<float>(pb_sum) / kBhEnbw, 1e-30f);
                            const float p_noise_inband = std::max((p_noise_bin * static_cast<float>(pb_cnt)) / kBhEnbw, 1e-30f);

                            // Integrated passband SNR: 0.0 dB on pure noise!
                            const float ratio_int = p_pb_mean / p_noise_bin;
                            float snr_db = (ratio_int > 1.05f) ? (10.0f * std::log10(ratio_int)) : 0.0f;
                            // Detect genuine narrowband carriers inside a wider BW without false triggering on pure noise
                            const float peak_thresh = (snr_bin_k >= 6) ? 3.2f : 7.5f;
                            if (pb_peak > p_noise_bin * peak_thresh) {
                                const float snr_narrow = 10.0f * std::log10(pb_peak / p_noise_bin);
                                if (snr_narrow > snr_db) snr_db = snr_narrow;
                            }
                            snr_db = std::max(0.0f, std::min(90.0f, snr_db));

                            // Exact S-meter-matched dBm calibration (+6.02 dB + S_meter_cal)
                            const float sm_off = 6.0206f + static_cast<float>(S_meter_cal);
                            const float sig_db = 10.0f * std::log10(p_inband) + sm_off;
                            const float noise_db = 10.0f * std::log10(p_noise_inband) + sm_off;

                            g_fpga.snr_log.in_band.store(true, std::memory_order_relaxed);
                            g_fpga.snr_log.cur_snr_db.store(snr_db, std::memory_order_relaxed);
                            g_fpga.snr_log.cur_sig_db.store(sig_db, std::memory_order_relaxed);
                            g_fpga.snr_log.cur_noise_db.store(noise_db, std::memory_order_relaxed);

                            snr_acc_snr += static_cast<double>(snr_db);
                            snr_acc_sig += static_cast<double>(sig_db);
                            snr_acc_noise += static_cast<double>(noise_db);
                            snr_acc_cnt++;

                            const int iv = std::max(10, std::min(900, g_fpga.snr_log.interval_sec.load(std::memory_order_relaxed)));
                            const int64_t wall_now = static_cast<int64_t>(std::time(nullptr));
                            const int64_t cur_bucket = wall_now / iv;
                            if (snr_last_bucket < 0) snr_last_bucket = cur_bucket;

                            const bool do_flush = (force_now && g_fpga.snr_log.force_sample.exchange(false, std::memory_order_relaxed))
                                               || (log_on && cur_bucket > snr_last_bucket && snr_acc_cnt > 0);
                            if (do_flush && snr_acc_cnt > 0) {
                                SnrPoint pt;
                                pt.ts = force_now ? wall_now : (cur_bucket * iv);
                                pt.snr_db = static_cast<float>(snr_acc_snr / snr_acc_cnt);
                                pt.sig_db = static_cast<float>(snr_acc_sig / snr_acc_cnt);
                                pt.noise_db = static_cast<float>(snr_acc_noise / snr_acc_cnt);

                                snr_acc_snr = snr_acc_sig = snr_acc_noise = 0.0;
                                snr_acc_cnt = 0;
                                snr_last_bucket = cur_bucket;

                                const int keep_d = std::max(1, std::min(30, g_fpga.snr_log.keep_days.load(std::memory_order_relaxed)));
                                const int64_t cutoff = pt.ts - static_cast<int64_t>(keep_d) * 86400LL;
                                bool need_compact = false;
                                {
                                    std::lock_guard<std::mutex> lk(g_fpga.snr_log.mtx);
                                    g_fpga.snr_log.points.push_back(pt);
                                    size_t drop = 0;
                                    while (drop < g_fpga.snr_log.points.size() && g_fpga.snr_log.points[drop].ts < cutoff) drop++;
                                    if (drop > 0) {
                                        g_fpga.snr_log.points.erase(g_fpga.snr_log.points.begin(),
                                                                    g_fpga.snr_log.points.begin() + static_cast<ptrdiff_t>(drop));
                                    }
                                    if (g_fpga.snr_log.last_compact_ts == 0) g_fpga.snr_log.last_compact_ts = pt.ts;
                                    if (pt.ts - g_fpga.snr_log.last_compact_ts >= 21600LL) {
                                        g_fpga.snr_log.last_compact_ts = pt.ts;
                                        need_compact = true;
                                    }
                                }

                                const std::string csv_path = std::string(DIR_CFG) + "/snr_logger.csv";
                                if (need_compact) {
                                    std::vector<SnrPoint> snap;
                                    {
                                        std::lock_guard<std::mutex> lk(g_fpga.snr_log.mtx);
                                        snap = g_fpga.snr_log.points;
                                    }
                                    const std::string tmp_p = csv_path + ".tmp";
                                    FILE* fp = fopen(tmp_p.c_str(), "wb");
                                    if (fp) {
                                        fprintf(fp, "epoch_sec,snr_db,sig_db,noise_db\n");
                                        for (const auto& q : snap) {
                                            fprintf(fp, "%lld,%.2f,%.2f,%.2f\n",
                                                    static_cast<long long>(q.ts), q.snr_db, q.sig_db, q.noise_db);
                                        }
                                        fclose(fp);
#ifdef _WIN32
                                        MoveFileExA(tmp_p.c_str(), csv_path.c_str(), MOVEFILE_REPLACE_EXISTING);
#else
                                        rename(tmp_p.c_str(), csv_path.c_str());
#endif
                                    }
                                } else {
                                    FILE* fp = fopen(csv_path.c_str(), "ab");
                                    if (fp) {
                                        fprintf(fp, "%lld,%.2f,%.2f,%.2f\n",
                                                static_cast<long long>(pt.ts), pt.snr_db, pt.sig_db, pt.noise_db);
                                        fclose(fp);
                                    }
                                }
                            }
                        }

                        std::fill(snr_bin_acc.begin(), snr_bin_acc.end(), 0.0f);
                        snr_bin_k = 0;
                    }
                } else {
                    g_fpga.snr_log.in_band.store(false, std::memory_order_relaxed);
                    if (force_now) g_fpga.snr_log.force_sample.store(false, std::memory_order_relaxed);
                }
            }
        }

        // 3. Channelize all active RX channels from shared FFT (clean single-thread AVX2, zero wakeup overhead)
        const int stride = 2 * rx_chans;
        const size_t need_out = static_cast<size_t>(h_out) * stride;
        if (out_block.size() != need_out) out_block.assign(need_out, 0);

        int active_list[kMaxSoftRx];
        int n_active = 0;
        for (int ch = 0; ch < n_ch; ch++) {
            if (rx_channels[ch].busy) active_list[n_active++] = ch;
        }

        const double df_bin = cur_sr / static_cast<double>(n_in);
        const double inv_df_bin = 1.0 / df_bin;
        const double half_bw = 0.49 * cur_sr;
        const float out_scale = 1073741824.0f;
        const int half_out = n_out / 2;
        const int64_t half_in = n_in / 2;
        const std::complex<float>* h_lp = ddc.h_lp.data();
        const fftwf_complex* spec_buf = ddc.spec_buf;
        s4_t* out_ptr = out_block.data();

        auto process_channels = [&](int slot, int a, int b) {
            fftwf_complex* w_spec = ddc.ch_spec[slot];
            fftwf_complex* w_time = ddc.ch_time[slot];
            for (int idx = a; idx < b; idx++) {
                const int ch = active_list[idx];
                const double f_tune = g_fpga.rx_freq_hz[ch].load(std::memory_order_relaxed);
                bool in_band = cur_is_real ? (f_tune >= 0.0 && f_tune <= half_bw)
                                           : (std::abs(f_tune - cur_cf) <= half_bw);
                if (!in_band) {
                    for (int s = 0; s < h_out; s++) {
                        out_ptr[static_cast<size_t>(s) * stride + ch * 2] = 0;
                        out_ptr[static_cast<size_t>(s) * stride + ch * 2 + 1] = 0;
                    }
                    continue;
                }

                const double df_tune = cur_is_real ? f_tune : (f_tune - cur_cf);
                const int64_t k0 = static_cast<int64_t>(std::llround(df_tune * inv_df_bin));
                const double f_rem = df_tune - static_cast<double>(k0) * df_bin;

                if (cur_is_real) {
                    for (int m = 0; m < n_out; m++) {
                        const int signed_m = (m <= half_out) ? m : (m - n_out);
                        const int64_t sb = k0 + signed_m;
                        float sr_v = 0.0f, si_v = 0.0f;
                        if (sb >= 0 && sb <= half_in) {
                            sr_v = spec_buf[sb][0];
                            si_v = spec_buf[sb][1];
                        } else if (sb < 0 && -sb <= half_in) {
                            sr_v = spec_buf[-sb][0];
                            si_v = -spec_buf[-sb][1];
                        }
                        const float hr = h_lp[m].real();
                        const float hi = h_lp[m].imag();
                        w_spec[m][0] = sr_v * hr - si_v * hi;
                        w_spec[m][1] = sr_v * hi + si_v * hr;
                    }
                } else {
                    int64_t k0_mod = k0 % n_in;
                    if (k0_mod < 0) k0_mod += n_in;
                    for (int m = 0; m < n_out; m++) {
                        const int signed_m = (m <= half_out) ? m : (m - n_out);
                        int64_t sb = k0_mod + signed_m;
                        if (sb < 0) sb += n_in;
                        else if (sb >= n_in) sb -= n_in;
                        const float sr_v = spec_buf[sb][0];
                        const float si_v = spec_buf[sb][1];
                        const float hr = h_lp[m].real();
                        const float hi = h_lp[m].imag();
                        w_spec[m][0] = sr_v * hr - si_v * hi;
                        w_spec[m][1] = sr_v * hi + si_v * hr;
                    }
                }

                fftwf_execute_dft(ddc.inv_plan, w_spec, w_time);

                const float sign_scale = (((k0 & 1LL) && (blk_idx & 1ULL)) ? -1.0f : 1.0f) * out_scale;
                const double dph = -kTwoPi * f_rem / ddc.sr_out;
                const float c_step = static_cast<float>(std::cos(dph));
                const float s_step = static_cast<float>(std::sin(dph));
                float cp = static_cast<float>(std::cos(ch_fine_phase[ch]));
                float sp = static_cast<float>(std::sin(ch_fine_phase[ch]));

                for (int s = 0; s < h_out; s++) {
                    const float yr = w_time[h_out + s][0] * sign_scale;
                    const float yi = w_time[h_out + s][1] * sign_scale;
                    float or_v = yr * cp - yi * sp;
                    float oi_v = yr * sp + yi * cp;
                    if (or_v > 2147483520.0f) or_v = 2147483520.0f;
                    else if (or_v < -2147483520.0f) or_v = -2147483520.0f;
                    if (oi_v > 2147483520.0f) oi_v = 2147483520.0f;
                    else if (oi_v < -2147483520.0f) oi_v = -2147483520.0f;

                    out_ptr[static_cast<size_t>(s) * stride + ch * 2] = static_cast<s4_t>(or_v);
                    out_ptr[static_cast<size_t>(s) * stride + ch * 2 + 1] = static_cast<s4_t>(oi_v);

                    const float ncp = cp * c_step - sp * s_step;
                    const float nsp = sp * c_step + cp * s_step;
                    cp = ncp;
                    sp = nsp;
                }

                ch_fine_phase[ch] = std::fmod(ch_fine_phase[ch] + dph * static_cast<double>(h_out), kTwoPi);
            }
        };

        process_channels(0, 0, n_active);

        // 3b. Narrow zoom-DDC streams for deep waterfall zooms (z9..z14), unit float scale
        {
            const uint32_t zep = g_fpga.zoom_epoch.load(std::memory_order_acquire);
            bool zany = false;
            for (int s = 0; s < MAX_WF_CHANS; s++) {
                WfZoomSlot& zs = g_fpga.zslots[s];
                const uint64_t lu = zs.last_used_ns.load(std::memory_order_relaxed);
                if (lu == 0 || dsp_t0 > lu + 1500000000ULL) continue;
                std::lock_guard<std::mutex> zlk(zs.mtx);
                const int t = zs.tier;
                if (t < 0 || t >= kZoomTiers || zs.epoch != zep || !ddc.z_plan[t] || zs.ring.size() != kZoomRingSize) continue;
                const int hz = ddc.z_h[t];
                const int nz = ddc.z_n[t];
                const int half_z = nz / 2;
                const std::complex<float>* zh = ddc.z_hlp[t].data();
                fftwf_complex* zsp = ddc.z_spec[t];
                const fftwf_complex* ztm = ddc.z_time[t];
                const double df_tune = cur_is_real ? zs.cf_hz : (zs.cf_hz - cur_cf);
                const int64_t k0 = static_cast<int64_t>(std::llround(df_tune * inv_df_bin));
                const double f_rem = df_tune - static_cast<double>(k0) * df_bin;

                for (int m = 0; m < nz; m++) {
                    const int signed_m = (m <= half_z) ? m : (m - nz);
                    const int64_t sb = k0 + signed_m;
                    float sr_v = 0.0f, si_v = 0.0f;
                    if (cur_is_real) {
                        if (sb >= 0 && sb <= half_in) {
                            sr_v = spec_buf[sb][0];
                            si_v = spec_buf[sb][1];
                        } else if (sb < 0 && -sb <= half_in) {
                            sr_v = spec_buf[-sb][0];
                            si_v = -spec_buf[-sb][1];
                        }
                    } else if (sb > -half_in && sb < half_in) {
                        const int64_t idx = (sb >= 0) ? sb : (sb + n_in);
                        sr_v = spec_buf[idx][0];
                        si_v = spec_buf[idx][1];
                    }
                    const float hr = zh[m].real();
                    const float hi = zh[m].imag();
                    zsp[m][0] = sr_v * hr - si_v * hi;
                    zsp[m][1] = sr_v * hi + si_v * hr;
                }

                fftwf_execute(ddc.z_plan[t]);

                const float sgn = ((k0 & 1LL) && (blk_idx & 1ULL)) ? -1.0f : 1.0f;
                const double dph = -kTwoPi * f_rem / ddc.z_fs[t];
                const float c_step = static_cast<float>(std::cos(dph));
                const float s_step = static_cast<float>(std::sin(dph));
                float cp = static_cast<float>(std::cos(zs.fine_phase));
                float sp = static_cast<float>(std::sin(zs.fine_phase));
                const uint64_t zwr = zs.wr.load(std::memory_order_relaxed);
                std::complex<float>* zring = zs.ring.data();
                for (int q = 0; q < hz; q++) {
                    const float yr = ztm[hz + q][0] * sgn;
                    const float yi = ztm[hz + q][1] * sgn;
                    zring[(zwr + static_cast<uint64_t>(q)) & kZoomRingMask] =
                        std::complex<float>(yr * cp - yi * sp, yr * sp + yi * cp);
                    const float ncp = cp * c_step - sp * s_step;
                    const float nsp = sp * c_step + cp * s_step;
                    cp = ncp;
                    sp = nsp;
                }
                zs.fine_phase = std::fmod(zs.fine_phase + dph * static_cast<double>(hz), kTwoPi);
                zs.wr.store(zwr + static_cast<uint64_t>(hz), std::memory_order_release);
                zany = true;
            }
            if (zany) {
                { std::lock_guard<std::mutex> lk(g_fpga.zoom_cv_mtx); }
                g_fpga.zoom_cv.notify_all();
            }
        }

        // 4. Push RX frames to jitter-buffered FIFO
        uint64_t fifo_level = 0;
        if (g_fpga.rx_started.load(std::memory_order_relaxed)) {
            std::lock_guard<std::mutex> lk(g_fpga.rx_mtx);
            const uint64_t max_buf = std::max<uint64_t>(
                static_cast<uint64_t>(snd_rate * (g_fpga.cfg.prebuf_ms * 4) / 1000),
                2048ULL);
            const uint64_t cap = std::min<uint64_t>(max_buf, kRxFifoFrames);
            const uint64_t avail = g_fpga.rx_wr - g_fpga.rx_rd;
            if (avail + static_cast<uint64_t>(h_out) > cap) {
                g_fpga.rx_rd = g_fpga.rx_wr + static_cast<uint64_t>(h_out) - cap;
                if (g_fpga.rx_rd_f < static_cast<double>(g_fpga.rx_rd)) {
                    g_fpga.rx_rd_f = static_cast<double>(g_fpga.rx_rd);
                }
                stat_overruns++;
            }
            for (int s = 0; s < h_out; s++) {
                const size_t idx = static_cast<size_t>((g_fpga.rx_wr + static_cast<uint64_t>(s)) & kRxFifoMask);
                std::memcpy(&g_fpga.rx_fifo[idx * stride],
                            &out_block[static_cast<size_t>(s) * stride],
                            static_cast<size_t>(stride) * sizeof(s4_t));
            }
            g_fpga.rx_wr += static_cast<uint64_t>(h_out);
            fifo_level = g_fpga.rx_wr - g_fpga.rx_rd;
            const uint64_t prime_target = static_cast<uint64_t>(snd_rate * g_fpga.cfg.prebuf_ms / 1000);
            if (!g_fpga.rx_primed && fifo_level >= prime_target) {
                g_fpga.rx_primed = true;
            }
            if (g_fpga.rx_primed) {
                g_fpga.rx_cv.notify_all();
            }
        }

        const uint64_t dsp_t1 = monotonic_ns();
        stat_dsp_ns += (dsp_t1 - dsp_t0);
        stat_in_samples += static_cast<uint64_t>(h_in);

        if ((mode != SRC_SYNTH || cur_sr > 1000000.0) && (dsp_t1 - stat_t0_ns >= 2000000000ULL)) {
            const double dt_s = static_cast<double>(dsp_t1 - stat_t0_ns) * 1e-9;
            const double actual_sr = static_cast<double>(stat_in_samples) / dt_s;
            const double ratio = actual_sr / cur_sr;
            const double cpu_pct = (static_cast<double>(stat_dsp_ns) * 1e-9 / dt_s) * 100.0;
            const double buf_ms = (snd_rate > 0) ? (1000.0 * static_cast<double>(fifo_level) / snd_rate) : 0.0;
            static uint64_t prev_usb_gaps = 0;
            const uint64_t cur_usb_gaps = (mode == SRC_SDRPLAY) ? sdrplay_bridge_usb_gaps()
                                        : ((mode == SRC_RX888) ? rx888_bridge_drops()
                                        : ((mode == SRC_RTLSDR) ? rtlsdr_bridge_drops() : 0));
            const uint64_t d_gaps = cur_usb_gaps - prev_usb_gaps;
            prev_usb_gaps = cur_usb_gaps;
            const uint64_t pyr_ns = g_fpga.wf_pyr.stat_fft_ns.exchange(0, std::memory_order_relaxed);
            const double pyr_cpu = (static_cast<double>(pyr_ns) * 1e-9 / dt_s) * 100.0;
            const uint32_t pyr_mask = g_fpga.wf_pyr.stat_active_mask.load(std::memory_order_relaxed);
            char zbuf[32];
            int zpos = 0;
            for (int z = 0; z < kWfPyrLevels; z++) {
                if (pyr_mask & (1u << z)) {
                    zpos += snprintf(zbuf + zpos, sizeof(zbuf) - zpos, "%s%d", zpos ? "," : "", z);
                }
            }
            if (zpos == 0) snprintf(zbuf, sizeof(zbuf), "-");
            const char* src_label = (mode == SRC_SDRPLAY) ? "SDRplay"
                                  : ((mode == SRC_RX888) ? "RX-888 MkII"
                                  : ((mode == SRC_RTLSDR) ? "RTL-SDR" : "TCP"));
            printf("opensdr: %s actual=%.0f sps (SR=%.0f, %.2fx) | dsp=%.1f%% | wf_pyr=%.1f%%(z:%s) | rx_buf=%.0f ms | drops=%llu | usb_fill=%llu%s\n",
                   src_label,
                   actual_sr, cur_sr, ratio, cpu_pct, pyr_cpu, zbuf,
                   buf_ms,
                   static_cast<unsigned long long>(stat_overruns),
                   static_cast<unsigned long long>(d_gaps),
                   (ratio < 0.95) ? "  <-- TOO SLOW"
                   : (ratio > 1.05 ? "  <-- TOO FAST" : ""));
            fflush(stdout);
            stat_t0_ns = dsp_t1;
            stat_in_samples = 0;
            stat_dsp_ns = 0;
            stat_overruns = 0;
        }

        blk_idx++;
    }

    ddc.destroy();
}

void ensure_wf_plans(WfChannelState& w)
{
    if (w.ifft_plan) return;
    std::lock_guard<std::mutex> lk(g_fpga.fftw_mtx);
    if (w.ifft_plan) return;
    w.fwd_in = fftwf_alloc_complex(kWfNfft);
    w.fwd_out = fftwf_alloc_complex(kWfNfft);
    w.fwd_plan = fftwf_plan_dft_1d(kWfNfft, w.fwd_in, w.fwd_out, FFTW_FORWARD, FFTW_ESTIMATE);
    w.ifft_in = fftwf_alloc_complex(kWfNfft);
    w.ifft_out = fftwf_alloc_complex(kWfNfft);
    w.ifft_plan = fftwf_plan_dft_1d(kWfNfft, w.ifft_in, w.ifft_out, FFTW_BACKWARD, FFTW_ESTIMATE);
    w.bh_win.resize(kWfNfft);
    for (int i = 0; i < kWfNfft; i++) {
        const double u = kTwoPi * static_cast<double>(i) / static_cast<double>(kWfNfft - 1);
        w.bh_win[i] = static_cast<float>(0.35875 - 0.48829 * std::cos(u)
                                       + 0.14128 * std::cos(2.0 * u)
                                       - 0.01168 * std::cos(3.0 * u));
    }
}

// Wide-zoom waterfall (Fs_wf > 4 * Fs_in):
// Runs a Blackman-Harris windowed 8192-pt FFT directly on iq_ring (sharp resolution, -92 dB
// sidelobes), maps magnitudes into w.ifft_in[0..4095] with independent random phase per bin
// (guarantees uniform stationary RMS across 0..8191 with zero Blackman-Harris edge collapse).
void wf_fill_spectral(WfChannelState& w, s2_t* dst, int nsamps,
                      double f_off, double fs_wf, double fs_in, double cf_in)
{
    ensure_wf_plans(w);

    const uint64_t wp = g_fpga.iq_write_pos.load(std::memory_order_acquire);
    const uint64_t start = (wp >= static_cast<uint64_t>(kWfNfft)) ? (wp - kWfNfft) : 0;

    for (int i = 0; i < kWfNfft; i++) {
        const std::complex<float> x = g_fpga.iq_ring[(start + static_cast<uint64_t>(i)) & kIqRingMask];
        const float win = w.bh_win[i];
        w.fwd_in[i][0] = x.real() * win;
        w.fwd_in[i][1] = x.imag() * win;
    }
    fftwf_execute(w.fwd_plan);

    for (int k = 0; k < kWfNfft; k++) {
        w.ifft_in[k][0] = 0.0f;
        w.ifft_in[k][1] = 0.0f;
    }

    const double df_wf = fs_wf / static_cast<double>(kWfNfft);
    const double df_in = fs_in / static_cast<double>(kWfNfft);
    const double f_min = cf_in - 0.48 * fs_in;
    const double f_max = cf_in + 0.48 * fs_in;
    const int half_n = kWfNfft / 2;
    // Compensate Blackman-Harris coherent gain (0.35875) & FFT length so 1.0 tone -> ~16000
    const float mag_scale = 16000.0f / (static_cast<float>(kWfNfft) * 0.35875f);

    for (int k = 0; k < half_n; k++) {
        const double fk = f_off + static_cast<double>(k) * df_wf;
        float mag = 0.0f;
        if (fk < f_min || fk > f_max) {
            mag = 0.6f; // clean subtle out-of-band floor
        } else {
            const double f_lo = fk - 0.5 * df_wf;
            const double f_hi = fk + 0.5 * df_wf;
            int b0 = static_cast<int>(std::floor((f_lo - cf_in) / df_in));
            int b1 = static_cast<int>(std::ceil((f_hi - cf_in) / df_in));
            if (b1 < b0) b1 = b0;

            float max_p = 0.0f;
            for (int b = b0; b <= b1; b++) {
                int idx = b & (kWfNfft - 1);
                const float r = w.fwd_out[idx][0];
                const float im = w.fwd_out[idx][1];
                const float p = r * r + im * im;
                if (p > max_p) max_p = p;
            }
            mag = std::sqrt(max_p) * mag_scale;
        }

        // Independent random phase per bin -> uniform RMS across all 8192 time samples
        const float ph = fast_uniform(w.rng_state) * static_cast<float>(kTwoPi);
        w.ifft_in[k][0] = mag * std::cos(ph);
        w.ifft_in[k][1] = mag * std::sin(ph);
    }

    fftwf_execute(w.ifft_plan);

    const int ncopy = std::min(nsamps, kWfNfft);
    for (int i = 0; i < ncopy; i++) {
        float vr = w.ifft_out[i][0];
        float vi = w.ifft_out[i][1];
        if (vr > 32767.0f) vr = 32767.0f;
        else if (vr < -32768.0f) vr = -32768.0f;
        if (vi > 32767.0f) vi = 32767.0f;
        else if (vi < -32768.0f) vi = -32768.0f;
        dst[2 * i] = static_cast<s2_t>(vr);
        dst[2 * i + 1] = static_cast<s2_t>(vi);
    }
}

// Phase-continuous anti-aliased fractional Blackman-windowed-sinc resampler for medium & deep zooms
// - Upsampling (ratio < 1.0): exact fractional Blackman-sinc interpolation at baseband, then mix at Fs_wf.
// - Downsampling (ratio >= 1.0): mixes EVERY input sample at Fs_in (zero sample-skipping!), applies
//   Stage-1 Blackman anti-alias decimation (D1 = floor(ratio/3), >75 dB alias rejection) when ratio >= 6,
//   then Stage-2 exact fractional Blackman-sinc resampler with step == 1 to target Fs_wf.
void wf_fill_timedomain(WfChannelState& w, s2_t* dst, int nsamps,
                        double f_off, double fs_wf, double fs_in, double cf_in)
{
    const double ratio = fs_in / fs_wf; // input samples per 1 waterfall output sample
    const bool upsampling = (ratio < 1.0);

    // Stage-1 integer decimation factor D1 so Stage-2 sees ratio_rem <= ~5.9 with step == 1 (ZERO aliasing!)
    const int d1 = (!upsampling && ratio >= 6.0) ? std::max(1, static_cast<int>(std::floor(ratio / 3.0))) : 1;
    const double ratio_s2 = ratio / static_cast<double>(d1);
    const double fc_s2 = upsampling ? 0.46 : (0.45 / ratio_s2);
    const int n_half_s2 = upsampling ? 8 : std::max(6, static_cast<int>(std::ceil(4.0 * ratio_s2)));
    const double inv_half_s2 = 1.0 / static_cast<double>(n_half_s2);

    // Stage-1 Blackman kernel half-width (in input samples): 1.5 * d1 -> total width 3*d1 (>75 dB stopband at fs_mid - 0.5*fs_wf)
    const int s1_half = (d1 > 1) ? std::max(2, (3 * d1) / 2) : 0;
    const double guard_in = static_cast<double>((n_half_s2 + 2) * d1 + s1_half + 4);

    double span_in = static_cast<double>(nsamps) * ratio + 2.0 * guard_in;
    if (span_in > static_cast<double>(kIqRingSize - 16384)) {
        span_in = static_cast<double>(kIqRingSize - 16384);
    }

    uint64_t wp = g_fpga.iq_write_pos.load(std::memory_order_acquire);
    const double wp_d = static_cast<double>(wp);
    bool do_reset = w.reset_req.exchange(false);
    const double oldest_valid = (wp_d > static_cast<double>(kIqRingSize - 8192))
                              ? (wp_d - static_cast<double>(kIqRingSize - 8192)) : 0.0;

    if (do_reset || w.read_pos_f < oldest_valid + guard_in || w.read_pos_f > wp_d) {
        w.read_pos_f = std::max<double>(guard_in, wp_d - span_in);
        w.out_sample_idx = 0.0;
    }

    // Prevent waterfall cursor from ever drifting behind live IQ / audio
    const double chunk_in = static_cast<double>(nsamps) * ratio;
    double needed_wp = w.read_pos_f + chunk_in + guard_in;
    const double max_lag_in = std::max<double>(0.035 * fs_in, 1.25 * chunk_in);
    if (!do_reset && (wp_d - needed_wp) > max_lag_in) {
        w.read_pos_f = std::max<double>(guard_in, wp_d - (chunk_in + guard_in));
        needed_wp = w.read_pos_f + chunk_in + guard_in;
    }

    int wait_tries = 0;
    while (g_fpga.running.load() && (static_cast<double>(wp) < needed_wp) && wait_tries < 200) {
        usleep(1000);
        wp = g_fpga.iq_write_pos.load(std::memory_order_acquire);
        wait_tries++;
    }
    if (static_cast<double>(wp) < needed_wp) {
        w.read_pos_f = std::max<double>(guard_in, static_cast<double>(wp) - span_in);
    }

    const double df = f_off - cf_in;
    const float out_scale = 16000.0f;

    if (upsampling) {
        // Upsampling (Fs_wf > Fs_in): interpolate baseband IQ at exact fractional pos_f, then mix at Fs_wf
        const double dph_out = -kTwoPi * df / fs_wf;
        const double c_step = std::cos(dph_out);
        const double s_step = std::sin(dph_out);
        const double ph0 = std::fmod(dph_out * w.out_sample_idx, kTwoPi);
        double cp = std::cos(ph0);
        double sp = std::sin(ph0);

        for (int i = 0; i < nsamps; i++) {
            const double pos_f = w.read_pos_f + static_cast<double>(i) * ratio;
            const int64_t c_idx = static_cast<int64_t>(std::floor(pos_f));
            const double frac = pos_f - static_cast<double>(c_idx);

            double acc_r = 0.0, acc_i = 0.0, wsum = 0.0;
            for (int k = -n_half_s2 + 1; k <= n_half_s2; k++) {
                const double dx = static_cast<double>(k) - frac;
                const double u = dx * inv_half_s2;
                if (u <= -1.0 || u >= 1.0) continue;
                const double win = 0.42 + 0.5 * std::cos(kPi * u) + 0.08 * std::cos(kTwoPi * u);
                const double s = (std::abs(dx) < 1e-12)
                               ? 1.0
                               : (std::sin(kTwoPi * fc_s2 * dx) / (kTwoPi * fc_s2 * dx));
                const double wt = win * s;
                const std::complex<float> x = g_fpga.iq_ring[static_cast<uint64_t>(c_idx + k) & kIqRingMask];
                acc_r += wt * x.real();
                acc_i += wt * x.imag();
                wsum += wt;
            }

            const double inv_w = (std::abs(wsum) > 1e-12) ? (out_scale / wsum) : 0.0;
            const double br = acc_r * inv_w;
            const double bi = acc_i * inv_w;
            float vr = static_cast<float>(br * cp - bi * sp);
            float vi = static_cast<float>(br * sp + bi * cp);
            if (vr > 32767.0f) vr = 32767.0f;
            else if (vr < -32768.0f) vr = -32768.0f;
            if (vi > 32767.0f) vi = 32767.0f;
            else if (vi < -32768.0f) vi = -32768.0f;
            dst[2 * i] = static_cast<s2_t>(vr);
            dst[2 * i + 1] = static_cast<s2_t>(vi);

            const double ncp = cp * c_step - sp * s_step;
            const double nsp = sp * c_step + cp * s_step;
            cp = ncp;
            sp = nsp;
        }
    } else if (d1 == 1) {
        // Direct downsampling (1.0 <= ratio < 6.0): mix every sample at Fs_in + exact Blackman-sinc (step == 1)
        const double dph_in = -kTwoPi * df / fs_in;
        const double c_step = std::cos(dph_in);
        const double s_step = std::sin(dph_in);

        for (int i = 0; i < nsamps; i++) {
            const double pos_f = w.read_pos_f + static_cast<double>(i) * ratio;
            const int64_t c_idx = static_cast<int64_t>(std::floor(pos_f));
            const double frac = pos_f - static_cast<double>(c_idx);

            const int64_t m0 = c_idx + (-n_half_s2 + 1);
            const double ph_start = std::fmod(dph_in * static_cast<double>(m0), kTwoPi);
            double cp = std::cos(ph_start);
            double sp = std::sin(ph_start);

            double acc_r = 0.0, acc_i = 0.0, wsum = 0.0;
            for (int k = -n_half_s2 + 1; k <= n_half_s2; k++) {
                const double dx = static_cast<double>(k) - frac;
                const double u = dx * inv_half_s2;
                if (u > -1.0 && u < 1.0) {
                    const double win = 0.42 + 0.5 * std::cos(kPi * u) + 0.08 * std::cos(kTwoPi * u);
                    const double s = (std::abs(dx) < 1e-12)
                                   ? 1.0
                                   : (std::sin(kTwoPi * fc_s2 * dx) / (kTwoPi * fc_s2 * dx));
                    const double wt = win * s;
                    const std::complex<float> x = g_fpga.iq_ring[static_cast<uint64_t>(c_idx + k) & kIqRingMask];
                    const double xr = x.real();
                    const double xi = x.imag();
                    acc_r += wt * (xr * cp - xi * sp);
                    acc_i += wt * (xr * sp + xi * cp);
                    wsum += wt;
                }
                const double ncp = cp * c_step - sp * s_step;
                const double nsp = sp * c_step + cp * s_step;
                cp = ncp;
                sp = nsp;
            }

            const double inv_w = (std::abs(wsum) > 1e-12) ? (out_scale / wsum) : 0.0;
            float vr = static_cast<float>(acc_r * inv_w);
            float vi = static_cast<float>(acc_i * inv_w);
            if (vr > 32767.0f) vr = 32767.0f;
            else if (vr < -32768.0f) vr = -32768.0f;
            if (vi > 32767.0f) vi = 32767.0f;
            else if (vi < -32768.0f) vi = -32768.0f;
            dst[2 * i] = static_cast<s2_t>(vr);
            dst[2 * i + 1] = static_cast<s2_t>(vi);
        }
    } else {
        // Two-stage anti-aliased downsampling (ratio >= 6.0, e.g. 2..10 MSPS -> 15..240 kHz):
        // Stage 1: Mix EVERY input sample at Fs_in, then decimate by D1 with full Blackman window (width 3*D1).
        // Stage 2: Exact fractional Blackman-sinc resampler at fs_mid = fs_in / D1 with step == 1.
        const double first_mid_f = w.read_pos_f / static_cast<double>(d1);
        const double last_mid_f = (w.read_pos_f + static_cast<double>(nsamps - 1) * ratio) / static_cast<double>(d1);
        const int64_t mid_start = static_cast<int64_t>(std::floor(first_mid_f)) - n_half_s2 - 1;
        const int64_t mid_end = static_cast<int64_t>(std::ceil(last_mid_f)) + n_half_s2 + 1;
        const int n_mid = static_cast<int>(mid_end - mid_start + 1);

        const int64_t in_start = mid_start * d1 - s1_half;
        const int64_t in_end = mid_end * d1 + s1_half;
        const int n_in_need = static_cast<int>(in_end - in_start + 1);

        // Precompute Stage-1 Blackman weights (length 2*s1_half + 1, reusable buffer)
        const int s1_len = 2 * s1_half + 1;
        if (static_cast<int>(w.s1_win.size()) != s1_len) {
            w.s1_win.resize(s1_len);
            double s1_wsum = 0.0;
            for (int j = 0; j < s1_len; j++) {
                const double u = kTwoPi * static_cast<double>(j) / static_cast<double>(s1_len - 1);
                const double wv = 0.42 - 0.5 * std::cos(u) + 0.08 * std::cos(2.0 * u);
                w.s1_win[j] = static_cast<float>(wv);
                s1_wsum += wv;
            }
            const float s1_inv = static_cast<float>(1.0 / s1_wsum);
            for (int j = 0; j < s1_len; j++) w.s1_win[j] *= s1_inv;
        }
        const float* s1_win = w.s1_win.data();

        // Mix every needed input sample ONCE into reusable mix_r / mix_i (zero skipped samples!)
        if (static_cast<int>(w.mix_r.size()) < n_in_need) {
            w.mix_r.resize(n_in_need);
            w.mix_i.resize(n_in_need);
        }
        float* mix_r = w.mix_r.data();
        float* mix_i = w.mix_i.data();
        const double dph_in = -kTwoPi * df / fs_in;
        const double c_step = std::cos(dph_in);
        const double s_step = std::sin(dph_in);
        double ph = std::fmod(dph_in * static_cast<double>(in_start), kTwoPi);
        double cp = std::cos(ph);
        double sp = std::sin(ph);

        for (int j = 0; j < n_in_need; j++) {
            if ((j & 1023) == 0 && j > 0) {
                // Re-orthogonalize NCO every 1024 samples to prevent floating-point drift
                ph = std::fmod(dph_in * static_cast<double>(in_start + j), kTwoPi);
                cp = std::cos(ph);
                sp = std::sin(ph);
            }
            const std::complex<float> x = g_fpga.iq_ring[static_cast<uint64_t>(in_start + j) & kIqRingMask];
            const double xr = x.real();
            const double xi = x.imag();
            mix_r[j] = static_cast<float>(xr * cp - xi * sp);
            mix_i[j] = static_cast<float>(xr * sp + xi * cp);
            const double ncp = cp * c_step - sp * s_step;
            const double nsp = sp * c_step + cp * s_step;
            cp = ncp;
            sp = nsp;
        }

        // Stage-1 decimate by D1 into reusable mid_r / mid_i
        if (static_cast<int>(w.mid_r.size()) < n_mid) {
            w.mid_r.resize(n_mid);
            w.mid_i.resize(n_mid);
        }
        float* mid_r = w.mid_r.data();
        float* mid_i = w.mid_i.data();
        for (int m = 0; m < n_mid; m++) {
            const int base = m * d1;
            float ar = 0.0f, ai = 0.0f;
            for (int j = 0; j < s1_len; j++) {
                const float wv = s1_win[j];
                ar += wv * mix_r[base + j];
                ai += wv * mix_i[base + j];
            }
            mid_r[m] = ar;
            mid_i[m] = ai;
        }

        // Stage-2 exact fractional Blackman-sinc resampler (step == 1)
        for (int i = 0; i < nsamps; i++) {
            const double pos_mid = (w.read_pos_f + static_cast<double>(i) * ratio) / static_cast<double>(d1);
            const int64_t c_mid = static_cast<int64_t>(std::floor(pos_mid));
            const double frac = pos_mid - static_cast<double>(c_mid);
            const int c_off = static_cast<int>(c_mid - mid_start);

            double acc_r = 0.0, acc_i = 0.0, wsum = 0.0;
            for (int k = -n_half_s2 + 1; k <= n_half_s2; k++) {
                const int idx = c_off + k;
                if (idx < 0 || idx >= n_mid) continue;
                const double dx = static_cast<double>(k) - frac;
                const double u = dx * inv_half_s2;
                if (u <= -1.0 || u >= 1.0) continue;
                const double win = 0.42 + 0.5 * std::cos(kPi * u) + 0.08 * std::cos(kTwoPi * u);
                const double s = (std::abs(dx) < 1e-12)
                               ? 1.0
                               : (std::sin(kTwoPi * fc_s2 * dx) / (kTwoPi * fc_s2 * dx));
                const double wt = win * s;
                acc_r += wt * mid_r[idx];
                acc_i += wt * mid_i[idx];
                wsum += wt;
            }

            const double inv_w = (std::abs(wsum) > 1e-12) ? (out_scale / wsum) : 0.0;
            float vr = static_cast<float>(acc_r * inv_w);
            float vi = static_cast<float>(acc_i * inv_w);
            if (vr > 32767.0f) vr = 32767.0f;
            else if (vr < -32768.0f) vr = -32768.0f;
            if (vi > 32767.0f) vi = 32767.0f;
            else if (vi < -32768.0f) vi = -32768.0f;
            dst[2 * i] = static_cast<s2_t>(vr);
            dst[2 * i + 1] = static_cast<s2_t>(vi);
        }
    }

    w.read_pos_f += static_cast<double>(nsamps) * ratio;
    w.out_sample_idx += static_cast<double>(nsamps);
}

// Pick the nearest AVX2-friendly 5-smooth FFT size (64 * 2^a * 3^b * 5^c, no factor of 7, b<=3, c<=2).
// Keeping a >= 6 guarantees fast FFTW3 SIMD codelets while matching target Fs/df_px within ~2%!
int wf_nearest_5smooth(double target_n, int min_n, int max_n)
{
    int best_n = min_n;
    double best_err = 1e30;
    for (int c = 0, p5 = 1; c <= 2 && p5 * 64 <= max_n; c++, p5 *= 5) {
        for (int b = 0, p35 = p5; b <= 3 && p35 * 64 <= max_n; b++, p35 *= 3) {
            for (int64_t n = static_cast<int64_t>(p35) * 64; n <= max_n; n <<= 1) {
                if (n < min_n) continue;
                const double err = std::abs(static_cast<double>(n) - target_n);
                if (err < best_err) {
                    best_err = err;
                    best_n = static_cast<int>(n);
                }
            }
        }
    }
    return best_n;
}

// Fill symmetric analysis window, return coherent gain.
// wmode: 1 = Hann, 3 = 4-term Blackman-Harris (-92 dB), default = exact Blackman (-68 dB, FWHM 1.56 bins)
float wf_fill_window(std::vector<float>& w, int n, int wmode)
{
    w.resize(static_cast<size_t>(std::max(1, n)));
    if (n <= 1) { w[0] = 1.0f; return 1.0f; }
    const double inv = kTwoPi / static_cast<double>(n - 1);
    if (wmode == 1) {
        for (int i = 0; i < n; i++) w[i] = static_cast<float>(0.5 - 0.5 * std::cos(i * inv));
        return 0.5f;
    }
    if (wmode == 3) {
        for (int i = 0; i < n; i++) {
            const double u = i * inv;
            w[i] = static_cast<float>(0.35875 - 0.48829 * std::cos(u) + 0.14128 * std::cos(2.0 * u) - 0.01168 * std::cos(3.0 * u));
        }
        return 0.35875f;
    }
    const double a0 = 7938.0 / 18608.0, a1 = 9240.0 / 18608.0, a2 = 1430.0 / 18608.0;
    for (int i = 0; i < n; i++) {
        const double u = i * inv;
        w[i] = static_cast<float>(a0 - a1 * std::cos(u) + a2 * std::cos(2.0 * u));
    }
    return static_cast<float>(a0);
}

int wf_pyr_target_n_for_zoom(double sr_hz, double df_px_hz, int& out_slot, int zoom, bool is_real)
{
    // Native 2048-px waterfall: df_px = disp_fs / 2048 already matches KiwiSDR's WF_BETTER_LOOKING=2 RBW
    // (e.g. 7.32 Hz/px -> N=1,376,256 at z11, 3.66 Hz/px -> N=2,752,512 at z12) while delivering
    // 1:1 native screen pixels on 1920/2560px displays with ZERO upscale blur and ZERO neighbor-bin pairing!
    // On wide zooms (z0..z4), min_n = 16384 preserves crisp station separation with Welch K=4..6 smoothing.
    const double sub_bins = (zoom == 0) ? 2.0 : 1.0;
    const double df_wf_hz = df_px_hz / sub_bins;
    const int min_n = (sr_hz >= 1000000.0) ? 16384 : 2048;
    const int max_n = is_real ? 9000000 : 2900000;
    const double ideal_n = sr_hz / std::max<double>(0.1, df_wf_hz);

    if (ideal_n > static_cast<double>(max_n) * 1.05) {
        if (is_real) {
            out_slot = std::max(0, std::min(kWfPyrLevels - 1, zoom));
            return wf_nearest_5smooth(max_n, min_n, max_n);
        }
        out_slot = -1;
        return 0; // ultra-deep IQ zooms (z13..z14 @ 10 MSPS) -> exact per-user time-domain DDC
    }

    out_slot = std::max(0, std::min(kWfPyrLevels - 1, zoom));
    return wf_nearest_5smooth(ideal_n, min_n, max_n);
}

void wf_pyr_destroy_level(WfPyramidLevel& lv)
{
    {
        std::lock_guard<std::mutex> lk(lv.pub_mtx);
        lv.published.reset();
    }
    for (int i = 0; i < 3; i++) lv.pool[i].reset();
    std::lock_guard<std::mutex> lk(g_fpga.fftw_mtx);
    if (lv.plan) { fftwf_destroy_plan(lv.plan); lv.plan = nullptr; }
    if (lv.in_buf) { fftwf_free(lv.in_buf); lv.in_buf = nullptr; }
    if (lv.r_in_buf) { fftwf_free(lv.r_in_buf); lv.r_in_buf = nullptr; }
    if (lv.out_buf) { fftwf_free(lv.out_buf); lv.out_buf = nullptr; }
    lv.bh_win.clear();
    lv.prev_raw_pwr.clear();
    lv.prev_raw_wp = 0;
    lv.prev_raw_sr = 0.0;
    lv.has_prev_raw = false;
    lv.n_fft = 0;
    lv.is_real = false;
    lv.last_wp = 0;
    lv.active_n_fft.store(0, std::memory_order_relaxed);
}

void wf_pyr_ensure_level(WfPyramidLevel& lv, int lv_idx, int n_fft, bool is_real)
{
    (void)lv_idx;
    if (lv.n_fft == n_fft && lv.is_real == is_real && lv.plan != nullptr) return;
    wf_pyr_destroy_level(lv);

    {
        std::lock_guard<std::mutex> lk(g_fpga.fftw_mtx);
        int nthr = 1;
        if (n_fft >= 1000000) nthr = g_fpga.cfg.wf_fft_threads;
        else if (n_fft >= 400000) nthr = std::min(2, g_fpga.cfg.wf_fft_threads);
        if (nthr > 1) fftwf_plan_with_nthreads(nthr);
        if (is_real) {
            lv.r_in_buf = fftwf_alloc_real(n_fft);
            lv.out_buf = fftwf_alloc_complex(n_fft / 2 + 1);
            lv.plan = fftwf_plan_dft_r2c_1d(n_fft, lv.r_in_buf, lv.out_buf, FFTW_ESTIMATE);
        } else {
            lv.in_buf = fftwf_alloc_complex(n_fft);
            lv.out_buf = fftwf_alloc_complex(n_fft);
            lv.plan = fftwf_plan_dft_1d(n_fft, lv.in_buf, lv.out_buf, FFTW_FORWARD, FFTW_ESTIMATE);
        }
        if (nthr > 1) fftwf_plan_with_nthreads(1);
    }

    lv.win_cg = wf_fill_window(lv.bh_win, n_fft, g_fpga.cfg.wf_win_mode);

    const int n_bins = is_real ? (n_fft >> 1) : n_fft;
    for (int s = 0; s < 3; s++) {
        auto f = std::make_shared<WfPyramidFrame>();
        f->n_fft = n_fft;
        f->n_bins = n_bins;
        f->is_real = is_real;
        f->pwr.resize(n_bins, 0.0f);
        lv.pool[s] = std::move(f);
    }
    lv.pool_idx = 0;
    lv.n_fft = n_fft;
    lv.is_real = is_real;
    lv.last_wp = 0;
    lv.active_n_fft.store(n_fft, std::memory_order_relaxed);
}

void wf_pyr_compute_level(WfPyramidLevel& lv, int lv_idx, double sr, double cf, uint64_t wp, uint64_t now_ns)
{
    (void)lv_idx;
    const int N = lv.n_fft;
    const bool is_real = lv.is_real;
    if (N <= 0 || !lv.plan || wp < static_cast<uint64_t>(N)) return;
    if (is_real && g_fpga.real_ring.size() < kRealRingSize) return;

    // Choose Welch averaging count welch_k (50%-overlapped Blackman-Harris blocks inside <= 16 ms):
    // Smooths noise speckle on wide/medium zooms (z0..z7) while keeping deep zooms (z8..z12)
    // 100% razor-sharp single-frame with zero temporal blur!
    const int hop = std::max(1, N >> 1);
    const double t_fft = static_cast<double>(N) / std::max<double>(1000.0, sr);
    int max_k_time = (t_fft > 0.0) ? static_cast<int>(std::floor((0.016 / t_fft) * 2.0 - 1.0)) : 1;
    const int cpu_budget = is_real ? 400000 : 200000;
    int max_k_cpu = std::max(1, cpu_budget / N);
    int welch_k = (N <= 100000) ? std::max(1, std::min(6, std::min(max_k_time, max_k_cpu))) : 1;
    while (welch_k > 1 && wp < static_cast<uint64_t>(N) + static_cast<uint64_t>(welch_k - 1) * static_cast<uint64_t>(hop)) {
        welch_k--;
    }

    const int n_bins = is_real ? (N >> 1) : N;

    std::shared_ptr<WfPyramidFrame> frame;
    for (int tries = 0; tries < 3; tries++) {
        int idx = (lv.pool_idx + tries) % 3;
        if (lv.pool[idx] && lv.pool[idx].use_count() == 1) {
            frame = lv.pool[idx];
            lv.pool_idx = (idx + 1) % 3;
            break;
        }
    }
    if (!frame) {
        frame = std::make_shared<WfPyramidFrame>();
        frame->n_fft = N;
        frame->n_bins = n_bins;
        frame->is_real = is_real;
        frame->pwr.resize(n_bins);
    }

    const float* win = lv.bh_win.data();
    const fftwf_complex* out = lv.out_buf;
    float* dst = frame->pwr.data();

    const float inv_n = ((is_real ? 4000.0f : 2000.0f) * (0.35875f / lv.win_cg)) / static_cast<float>(N);
    const float pwr_scale = (inv_n * inv_n) / static_cast<float>(welch_k);

    for (int blk = 0; blk < welch_k; blk++) {
        const uint64_t start = wp - static_cast<uint64_t>(N) - static_cast<uint64_t>(blk) * static_cast<uint64_t>(hop);
        if (is_real) {
            const size_t s0 = static_cast<size_t>(start & kRealRingMask);
            const size_t first_n = std::min<size_t>(static_cast<size_t>(N), kRealRingSize - s0);
            const float* ring = g_fpga.real_ring.data();
            float* rin = lv.r_in_buf;
            for (size_t i = 0; i < first_n; i++) rin[i] = ring[s0 + i] * win[i];
            for (size_t i = first_n; i < static_cast<size_t>(N); i++) rin[i] = ring[i - first_n] * win[i];
        } else {
            const size_t s0 = static_cast<size_t>(start & kIqRingMask);
            const size_t first_n = std::min<size_t>(static_cast<size_t>(N), kIqRingSize - s0);
            const std::complex<float>* ring = g_fpga.iq_ring.data();
            fftwf_complex* in = lv.in_buf;
            for (size_t i = 0; i < first_n; i++) {
                const float wv = win[i];
                in[i][0] = ring[s0 + i].real() * wv;
                in[i][1] = ring[s0 + i].imag() * wv;
            }
            for (size_t i = first_n; i < static_cast<size_t>(N); i++) {
                const float wv = win[i];
                in[i][0] = ring[i - first_n].real() * wv;
                in[i][1] = ring[i - first_n].imag() * wv;
            }
        }

        fftwf_execute(lv.plan);

        if (blk == 0) {
            if (is_real) {
                for (int i = 0; i < n_bins; i++) {
                    const float r = out[i][0];
                    const float im = out[i][1];
                    dst[i] = (r * r + im * im) * pwr_scale;
                }
            } else {
                const int half = N >> 1;
                for (int i = 0; i < half; i++) {
                    const float r1 = out[half + i][0];
                    const float im1 = out[half + i][1];
                    dst[i] = (r1 * r1 + im1 * im1) * pwr_scale;
                    const float r2 = out[i][0];
                    const float im2 = out[i][1];
                    dst[half + i] = (r2 * r2 + im2 * im2) * pwr_scale;
                }
            }
        } else {
            if (is_real) {
                for (int i = 0; i < n_bins; i++) {
                    const float r = out[i][0];
                    const float im = out[i][1];
                    dst[i] += (r * r + im * im) * pwr_scale;
                }
            } else {
                const int half = N >> 1;
                for (int i = 0; i < half; i++) {
                    const float r1 = out[half + i][0];
                    const float im1 = out[half + i][1];
                    dst[i] += (r1 * r1 + im1 * im1) * pwr_scale;
                    const float r2 = out[i][0];
                    const float im2 = out[i][1];
                    dst[half + i] += (r2 * r2 + im2 * im2) * pwr_scale;
                }
            }
        }
    }

    frame->n_fft = N;
    frame->n_bins = n_bins;
    frame->is_real = is_real;
    frame->sr = sr;
    frame->cf = cf;
    frame->wp = wp;
    frame->ts_ns = now_ns;
    lv.last_wp = wp;

    {
        std::lock_guard<std::mutex> lk(lv.pub_mtx);
        lv.published = frame;
    }
    { std::lock_guard<std::mutex> lk(g_fpga.wf_pyr.cv_mtx); }
    g_fpga.wf_pyr.ready_cv.notify_all();
}

void wf_pyramid_worker_loop()
{
    constexpr uint64_t kIdleTimeoutNs = 1500000000ULL;

    while (g_fpga.running.load()) {
        const uint64_t t_loop0 = monotonic_ns();
        const bool is_real = g_fpga.active_is_real.load(std::memory_order_relaxed);
        const double sr = g_fpga.active_sr.load(std::memory_order_relaxed);
        const double cf = g_fpga.active_cf.load(std::memory_order_relaxed);
        const uint64_t wp = is_real
                          ? g_fpga.real_write_pos.load(std::memory_order_acquire)
                          : g_fpga.iq_write_pos.load(std::memory_order_acquire);

        uint32_t active_mask = 0;
        bool did_work = false;

        if (g_fpga.cfg.wf_pyramid && sr > 1000.0 && wp >= 1024ULL) {

            for (int lv_idx = 0; lv_idx < kWfPyrLevels; lv_idx++) {
                auto& lv = g_fpga.wf_pyr.levels[lv_idx];
                const uint64_t last_use = lv.last_used_ns.load(std::memory_order_relaxed);
                if (last_use == 0 || (t_loop0 > last_use && (t_loop0 - last_use) > kIdleTimeoutNs)) {
                    continue;
                }
                active_mask |= (1u << lv_idx);

                const int target_n = lv.req_n_fft.load(std::memory_order_relaxed);
                if (target_n < 1024 || wp < static_cast<uint64_t>(target_n)) continue;
                if (lv.n_fft == target_n && lv.is_real == is_real && lv.last_wp == wp) continue;

                const uint64_t ft0 = monotonic_ns();
                wf_pyr_ensure_level(lv, lv_idx, target_n, is_real);
                wf_pyr_compute_level(lv, lv_idx, sr, cf, wp, ft0);
                const uint64_t ft1 = monotonic_ns();
                g_fpga.wf_pyr.stat_fft_ns.fetch_add(ft1 - ft0, std::memory_order_relaxed);
                did_work = true;
            }
        }
        g_fpga.wf_pyr.stat_active_mask.store(active_mask, std::memory_order_relaxed);

        // Compute adaptive sleep interval matching requested FPS (no wasted +5 FPS overshoot)
        int fps = g_fpga.wf_pyr.max_req_fps.load(std::memory_order_relaxed);
        if (fps < 10) fps = 10;
        else if (fps > 60) fps = 60;
        const int target_ms = active_mask ? std::max(8, 1000 / std::min(64, fps + 4)) : 50;
        const uint64_t elapsed_ms = (monotonic_ns() - t_loop0) / 1000000ULL;
        const int sleep_ms = (elapsed_ms < static_cast<uint64_t>(target_ms))
                           ? static_cast<int>(target_ms - elapsed_ms) : (did_work ? 1 : 10);

        std::unique_lock<std::mutex> lk(g_fpga.wf_pyr.cv_mtx);
        g_fpga.wf_pyr.wake_cv.wait_for(lk, std::chrono::milliseconds(sleep_ms));
    }

    for (int lv_idx = 0; lv_idx < kWfPyrLevels; lv_idx++) {
        wf_pyr_destroy_level(g_fpga.wf_pyr.levels[lv_idx]);
    }
}

} // namespace

void peri_init()
{
    if (g_fpga.initialized.exchange(true)) return;

    g_fpga.cfg.tcp_port = env_int("SOFT_IQ_PORT", 5000);
    g_fpga.cfg.ext_sr = env_double("SOFT_IQ_SR", 192000.0);
    g_fpga.cfg.ext_cf = env_double("SOFT_IQ_CF", 7100000.0);
    const char* fmt = getenv("SOFT_IQ_FMT");
    g_fpga.cfg.fmt_cs16 = (fmt && (strcasecmp(fmt, "cs16") == 0 || strcasecmp(fmt, "s16") == 0 || strcasecmp(fmt, "int16") == 0));
    g_fpga.cfg.dc_block = (env_int("SOFT_IQ_DCBLOCK", 1) != 0);
    const double gain_db = env_double("SOFT_IQ_GAIN_DB", 0.0);
    g_fpga.cfg.gain_lin = static_cast<float>(std::pow(10.0, gain_db / 20.0));
    constexpr int kDefChans = 128;
    g_fpga.cfg.num_rx = std::max(1, std::min(kMaxSoftRx, env_int("SOFT_IQ_RX_CHANS", kDefChans)));
    g_fpga.cfg.num_wf = std::max(1, std::min(MAX_WF_CHANS, env_int("SOFT_IQ_WF_CHANS", kDefChans)));
    g_fpga.cfg.prebuf_ms = std::max(20, std::min(250, env_int("SOFT_IQ_PREBUF_MS", 80)));
#ifdef CIC1_DECIM
    int def_div = CIC1_DECIM;
#else
    int def_div = 1;
#endif
    g_fpga.cfg.wf_decim_div = std::max(1, env_int("SOFT_WF_DECIM_DIV", def_div));
    g_fpga.cfg.wf_pyramid = (env_int("SOFT_WF_PYRAMID", 1) != 0);
    g_fpga.cfg.wf_fft_threads = std::max(1, std::min(6, env_int("SOFT_WF_FFT_THREADS", 3)));
    const char* win_env = getenv("SOFT_WF_WIN");
    if (win_env && win_env[0]) {
        if (strcasecmp(win_env, "hann") == 0 || strcasecmp(win_env, "hanning") == 0) g_fpga.cfg.wf_win_mode = 1;
        else if (strcasecmp(win_env, "bh4") == 0 || strcasecmp(win_env, "blackman-harris") == 0) g_fpga.cfg.wf_win_mode = 3;
        else g_fpga.cfg.wf_win_mode = 2; // bh / blackman (exact Blackman)
    }

    fftwf_init_threads();
    fftwf_make_planner_thread_safe();
    fftwf_plan_with_nthreads(1);

    g_fpga.iq_ring.assign(kIqRingSize, std::complex<float>(0.0f, 0.0f));
    for (int i = 0; i < kMaxSoftRx; i++) {
        g_fpga.rx_freq_hz[i].store(g_fpga.cfg.ext_cf);
    }
    for (int w = 0; w < MAX_WF_CHANS; w++) {
        g_fpga.wf[w].rng_state = 0x13579BDFu ^ static_cast<uint32_t>(w * 2654435761u);
    }

    g_fpga.running.store(true);

    const char* src_env = getenv("SOFT_IQ_SRC");
    const bool src_auto = (!src_env || !src_env[0] || strcasecmp(src_env, "auto") == 0);
    const bool try_sdrplay = (src_auto || strcasecmp(src_env, "sdrplay") == 0);
    if (try_sdrplay) {
        SdrplayConfig sp{};
        const char* sr_env = getenv("SOFT_IQ_SR");
        sp.req_sr_hz = (sr_env && sr_env[0]) ? g_fpga.cfg.ext_sr : 2000000.0;
        sp.cf_hz = g_fpga.cfg.ext_cf;
        sp.ppm = env_double("SDRPLAY_PPM", 0.0);
        sp.bw_khz = env_int("SDRPLAY_BW", 0);
        sp.if_gr_db = env_int("SDRPLAY_IF_GR", 32);
        sp.lna_state = env_int("SDRPLAY_LNA", 0);
        sp.agc_enable = (env_int("SDRPLAY_AGC", 1) != 0);
        sp.agc_setpoint_dbfs = env_int("SDRPLAY_AGC_SETPOINT", -30);
        sp.bias_t = (env_int("SDRPLAY_BIAST", 0) != 0);
        sp.rf_notch = (env_int("SDRPLAY_NOTCH", 0) != 0);
        sp.dab_notch = (env_int("SDRPLAY_DAB_NOTCH", 0) != 0);
        const char* usb_env = getenv("SDRPLAY_USB");
        sp.use_bulk = (!usb_env || !usb_env[0] || strcasecmp(usb_env, "isoch") != 0);
        sp.gain_lin = g_fpga.cfg.gain_lin;
        sp.antenna = getenv("SDRPLAY_ANT");
        sp.serial = getenv("SDRPLAY_SERIAL");

        double actual_sr = sp.req_sr_hz;
        if (sdrplay_bridge_start(sp, &actual_sr)) {
            g_fpga.sdrplay_enabled.store(true);
            g_fpga.sdrplay_sr.store(actual_sr);
        }
    }

    const bool try_rx888 = (!g_fpga.sdrplay_enabled.load()) &&
                           (src_auto || strcasecmp(src_env, "rx888") == 0 || strcasecmp(src_env, "rx888mk2") == 0);
    if (try_rx888) {
        Rx888Config r8{};
        r8.req_sr_hz = env_double("RX888_SR", 64000000.0);
        r8.att_db = static_cast<float>(env_double("RX888_ATT", 0.0));
        r8.vga_gain_db = static_cast<float>(env_double("RX888_GAIN", 10.0));
        r8.pga = (env_int("RX888_PGA", 1) != 0);
        r8.dither = (env_int("RX888_DITHER", 1) != 0);
        r8.randomizer = (env_int("RX888_RAND", 1) != 0);
        r8.bias_hf = (env_int("RX888_BIAS_HF", 0) != 0);
        r8.gain_lin = g_fpga.cfg.gain_lin;
        r8.firmware = getenv("RX888_FIRMWARE");
        r8.serial = getenv("RX888_SERIAL");

        double actual_sr = r8.req_sr_hz;
        if (rx888_bridge_start(r8, &actual_sr)) {
            g_fpga.real_ring.assign(kRealRingSize, 0.0f);
            g_fpga.real_write_pos.store(0);
            g_fpga.rx888_enabled.store(true);
            g_fpga.rx888_sr.store(actual_sr);
        }
    }

    const bool try_rtlsdr = (!g_fpga.sdrplay_enabled.load() && !g_fpga.rx888_enabled.load()) &&
                            (src_auto || strcasecmp(src_env, "rtlsdr") == 0 || strcasecmp(src_env, "rtl") == 0);
    if (try_rtlsdr) {
        RtlsdrConfig rtl{};
        const char* sr_env = getenv("SOFT_IQ_SR");
        rtl.req_sr_hz = (sr_env && sr_env[0]) ? g_fpga.cfg.ext_sr : 2400000.0;
        rtl.cf_hz = g_fpga.cfg.ext_cf;
        rtl.freq_offset_hz = env_double("RTLSDR_OFFSET", 0.0);
        rtl.dev_index = env_int("RTLSDR_INDEX", 0);
        rtl.ppm = env_int("RTLSDR_PPM", 0);
        const char* g_env = getenv("RTLSDR_GAIN");
        if (!g_env || !g_env[0] || strcasecmp(g_env, "auto") == 0) {
            rtl.auto_gain = true;
        } else {
            rtl.auto_gain = false;
            rtl.gain_db = env_double("RTLSDR_GAIN", 29.7);
        }
        rtl.rtl_agc = (env_int("RTLSDR_AGC", 0) != 0);
        rtl.direct_sampling = std::max(0, std::min(2, env_int("RTLSDR_DIRECT", 0)));
        rtl.bias_t = (env_int("RTLSDR_BIAST", 0) != 0);
        rtl.gain_lin = g_fpga.cfg.gain_lin;
        rtl.serial = getenv("RTLSDR_SERIAL");

        double actual_sr = rtl.req_sr_hz;
        if (rtlsdr_bridge_start(rtl, &actual_sr)) {
            g_fpga.rtlsdr_enabled.store(true);
            g_fpga.rtlsdr_sr.store(actual_sr);
        }
    }

    // Publish initial active input parameters synchronously before rx_server_init() reads them
    {
        const double bench_sr = env_double("SOFT_SYNTH_SR", 0.0);
        const bool bench_real = (env_int("SOFT_SYNTH_REAL", 0) != 0);
        if (g_fpga.rx888_enabled.load()) {
            g_fpga.active_is_real.store(true);
            g_fpga.active_sr.store(g_fpga.rx888_sr.load());
            g_fpga.active_cf.store(0.0);
        } else if (g_fpga.sdrplay_enabled.load()) {
            g_fpga.active_is_real.store(false);
            g_fpga.active_sr.store(g_fpga.sdrplay_sr.load());
            g_fpga.active_cf.store(g_fpga.cfg.ext_cf);
        } else if (g_fpga.rtlsdr_enabled.load()) {
            g_fpga.active_is_real.store(false);
            g_fpga.active_sr.store(g_fpga.rtlsdr_sr.load());
            g_fpga.active_cf.store(g_fpga.cfg.ext_cf);
        } else if (bench_sr > 0.0) {
            g_fpga.active_is_real.store(bench_real);
            g_fpga.active_sr.store(bench_sr);
            g_fpga.active_cf.store(bench_real ? 0.0 : g_fpga.cfg.ext_cf);
        } else if (src_env && strcasecmp(src_env, "tcp") == 0) {
            g_fpga.active_is_real.store(false);
            g_fpga.active_sr.store(g_fpga.cfg.ext_sr);
            g_fpga.active_cf.store(g_fpga.cfg.ext_cf);
        } else {
            g_fpga.active_is_real.store(false);
            g_fpga.active_sr.store(192000.0);
            g_fpga.active_cf.store(g_fpga.cfg.ext_cf);
        }
    }

    g_fpga.tcp_thread = std::thread(tcp_accept_loop);
    g_fpga.dsp_thread = std::thread(dsp_worker_loop);
    g_fpga.wf_pyr_thread = std::thread(wf_pyramid_worker_loop);

    // Load persisted Admin SNR Logger config & history
    {
        const std::string cfg_p = std::string(DIR_CFG) + "/snr_logger.conf";
        FILE* cf = fopen(cfg_p.c_str(), "rb");
        if (cf) {
            char line[256];
            while (fgets(line, sizeof(line), cf)) {
                char* eq = strchr(line, '=');
                if (!eq) continue;
                *eq = '\0';
                std::string k = line;
                std::string v = eq + 1;
                while (!v.empty() && (v.back() == '\r' || v.back() == '\n' || v.back() == ' ')) v.pop_back();
                if (k == "enabled") g_fpga.snr_log.enabled.store(atoi(v.c_str()) != 0);
                else if (k == "freq_khz") { double f = atof(v.c_str()); if (f > 0.0) g_fpga.snr_log.freq_khz.store(f); }
                else if (k == "bw_hz") g_fpga.snr_log.bw_hz.store(std::max(200, std::min(20000, atoi(v.c_str()))));
                else if (k == "interval_sec") g_fpga.snr_log.interval_sec.store(std::max(10, std::min(900, atoi(v.c_str()))));
                else if (k == "keep_days") g_fpga.snr_log.keep_days.store(std::max(1, std::min(30, atoi(v.c_str()))));
                else if (k == "label") { std::lock_guard<std::mutex> lk(g_fpga.snr_log.mtx); g_fpga.snr_log.label = v; }
                else if (k == "location") { std::lock_guard<std::mutex> lk(g_fpga.snr_log.mtx); g_fpga.snr_log.location = v; }
                else if (k == "lat") { double la = atof(v.c_str()); if (la >= -90.0 && la <= 90.0) { std::lock_guard<std::mutex> lk(g_fpga.snr_log.mtx); g_fpga.snr_log.lat = la; } }
                else if (k == "lon") { double lo = atof(v.c_str()); if (lo >= -180.0 && lo <= 180.0) { std::lock_guard<std::mutex> lk(g_fpga.snr_log.mtx); g_fpga.snr_log.lon = lo; } }
            }
            fclose(cf);
        }
        const std::string csv_p = std::string(DIR_CFG) + "/snr_logger.csv";
        FILE* df = fopen(csv_p.c_str(), "rb");
        if (df) {
            const int keep_d = g_fpga.snr_log.keep_days.load();
            const int64_t cutoff = static_cast<int64_t>(std::time(nullptr)) - static_cast<int64_t>(keep_d) * 86400LL;
            char line[256];
            std::lock_guard<std::mutex> lk(g_fpga.snr_log.mtx);
            while (fgets(line, sizeof(line), df)) {
                long long ts = 0;
                float snr = 0.0f, sig = -120.0f, noi = -120.0f;
                if (sscanf(line, "%lld,%f,%f,%f", &ts, &snr, &sig, &noi) == 4 && ts >= cutoff) {
                    SnrPoint q;
                    q.ts = ts; q.snr_db = snr; q.sig_db = sig; q.noise_db = noi;
                    g_fpga.snr_log.points.push_back(q);
                }
            }
            fclose(df);
        }
    }

    printf("opensdr: engine initialized (RX=%d, WF=%d, CF=%.3f kHz, ext_SR=%.0f Hz, fmt=%s, dcblock=%d, gain=%.1f dB, prebuf=%d ms, wf_div=%d, pyr=%d[thr=%d])\n",
           g_fpga.cfg.num_rx, g_fpga.cfg.num_wf,
           g_fpga.cfg.ext_cf / 1000.0, g_fpga.cfg.ext_sr,
           g_fpga.cfg.fmt_cs16 ? "cs16" : "cf32",
           g_fpga.cfg.dc_block ? 1 : 0, gain_db,
           g_fpga.cfg.prebuf_ms, g_fpga.cfg.wf_decim_div,
           g_fpga.cfg.wf_pyramid ? 1 : 0, g_fpga.cfg.wf_fft_threads);
    fflush(stdout);
}

void peri_free()
{
    if (!g_fpga.initialized.exchange(false)) return;
    g_fpga.running.store(false);
    g_fpga.rx_cv.notify_all();
    g_fpga.wf_pyr.wake_cv.notify_all();
    g_fpga.wf_pyr.ready_cv.notify_all();
    sdrplay_bridge_stop();
    rx888_bridge_stop();
    rtlsdr_bridge_stop();

    soft_sock_t lfd = g_fpga.listen_fd.exchange(kInvalidSock);
    if (soft_sock_is_valid(lfd)) { shutdown(lfd, SHUT_RDWR); soft_close_sock(lfd); }
    soft_sock_t cfd = g_fpga.client_fd.exchange(kInvalidSock);
    if (soft_sock_is_valid(cfd)) { shutdown(cfd, SHUT_RDWR); soft_close_sock(cfd); }

    if (g_fpga.tcp_thread.joinable()) g_fpga.tcp_thread.join();
    if (g_fpga.dsp_thread.joinable()) g_fpga.dsp_thread.join();
    if (g_fpga.wf_pyr_thread.joinable()) g_fpga.wf_pyr_thread.join();

    for (int w = 0; w < MAX_WF_CHANS; w++) {
        std::lock_guard<std::mutex> lk(g_fpga.wf[w].mtx);
        if (g_fpga.wf[w].fwd_plan) { fftwf_destroy_plan(g_fpga.wf[w].fwd_plan); g_fpga.wf[w].fwd_plan = nullptr; }
        if (g_fpga.wf[w].fwd_in) { fftwf_free(g_fpga.wf[w].fwd_in); g_fpga.wf[w].fwd_in = nullptr; }
        if (g_fpga.wf[w].fwd_out) { fftwf_free(g_fpga.wf[w].fwd_out); g_fpga.wf[w].fwd_out = nullptr; }
        if (g_fpga.wf[w].ifft_plan) { fftwf_destroy_plan(g_fpga.wf[w].ifft_plan); g_fpga.wf[w].ifft_plan = nullptr; }
        if (g_fpga.wf[w].ifft_in) { fftwf_free(g_fpga.wf[w].ifft_in); g_fpga.wf[w].ifft_in = nullptr; }
        if (g_fpga.wf[w].ifft_out) { fftwf_free(g_fpga.wf[w].ifft_out); g_fpga.wf[w].ifft_out = nullptr; }
    }
    for (int s = 0; s < MAX_WF_CHANS; s++) {
        WfZoomSlot& zs = g_fpga.zslots[s];
        if (zs.plan) { fftwf_destroy_plan(zs.plan); zs.plan = nullptr; }
        if (zs.in) { fftwf_free(zs.in); zs.in = nullptr; }
        if (zs.out) { fftwf_free(zs.out); zs.out = nullptr; }
        zs.n_fft = 0;
    }
}

void rf_enable_airband(bool enabled) { (void) enabled; }
void rf_attn_set(float attn_dB) {
    sdrplay_bridge_set_attn(attn_dB);
    rx888_bridge_set_attn(attn_dB);
    rtlsdr_bridge_set_attn(attn_dB);
}
void sd_enable(bool write) { (void) write; }
void clock_correction(float freq_error) { (void) freq_error; }
void clock_reset_correction() {}

u64_t fpga_dna()
{
    return 0x8880000000000001ULL;
}

void fpga_start_rx()
{
    if (!g_fpga.initialized.load()) peri_init();
    {
        std::lock_guard<std::mutex> lk(g_fpga.rx_mtx);
        g_fpga.rx_rd = g_fpga.rx_wr;
        g_fpga.rx_rd_f = static_cast<double>(g_fpga.rx_wr);
        g_fpga.rx_rate_smooth = 1.0;
        g_fpga.rx_pace_t0_ns = 0;
        g_fpga.rx_paced_frames = 0;
        g_fpga.rx_primed = false;
    }
    g_fpga.rx_started.store(true);
}

void fpga_rxfreq(int rx_chan, uint64_t freq)
{
    if (rx_chan < 0 || rx_chan >= kMaxSoftRx) return;
    const double adc_clk = static_cast<double>(ADC_CLOCK_TYP);
    const double rf_off_hz = g_fpga.active_is_real.load(std::memory_order_relaxed) ? 0.0 : (freq_offset_kHz * 1000.0);
    const double hz = (static_cast<double>(freq) / kPow2_48) * adc_clk + rf_off_hz;
    g_fpga.rx_freq_hz[rx_chan].store(hz, std::memory_order_relaxed);
}

void fpga_read_rx(void* buf, uint32_t size)
{
    s4_t* dst = static_cast<s4_t*>(buf);
    const int stride = 2 * rx_chans;
    const int frames = static_cast<int>(size / (sizeof(s4_t) * stride));
    if (frames <= 0) return;

    // Hardware-paced 1:1 bit-exact FIFO read (ZERO resampling -> 0.000 Hz frequency/pitch wobble!)
    std::unique_lock<std::mutex> lk(g_fpga.rx_mtx);
    int tries = 0;
    while (!g_fpga.rx_primed && g_fpga.running.load() && tries < 60) {
        g_fpga.rx_cv.wait_for(lk, std::chrono::milliseconds(5));
        tries++;
    }

    int copied = 0;
    int wait_loops = 0;
    while (copied < frames && g_fpga.running.load()) {
        uint64_t avail = g_fpga.rx_wr - g_fpga.rx_rd;
        if (avail == 0) {
            if (wait_loops >= 15) break; // ~150 ms safety timeout if source stalled
            g_fpga.rx_cv.wait_for(lk, std::chrono::milliseconds(10));
            wait_loops++;
            continue;
        }
        wait_loops = 0;
        const int take = std::min(frames - copied, static_cast<int>(avail));
        for (int i = 0; i < take; i++) {
            const size_t idx = static_cast<size_t>((g_fpga.rx_rd + static_cast<uint64_t>(i)) & kRxFifoMask);
            std::memcpy(dst + static_cast<size_t>(copied + i) * stride,
                        &g_fpga.rx_fifo[idx * stride],
                        static_cast<size_t>(stride) * sizeof(s4_t));
        }
        g_fpga.rx_rd += static_cast<uint64_t>(take);
        g_fpga.rx_rd_f = static_cast<double>(g_fpga.rx_rd);
        copied += take;
    }
    if (copied < frames) {
        std::memset(dst + static_cast<size_t>(copied) * stride, 0,
                    static_cast<size_t>(frames - copied) * stride * sizeof(s4_t));
    }
}

void fpga_start_pps() {}

uint64_t fpga_read_pps()
{
    return static_cast<uint64_t>(ADC_CLOCK_TYP);
}

int fpga_set_antenna(int mask) { (void) mask; return 0; }
int fpga_set_pga(bool enabled) { (void) enabled; return 0; }
int fpga_set_dither(bool enabled) { (void) enabled; return 0; }
int fpga_set_led(bool enabled) { (void) enabled; return 0; }

uint32_t fpga_signature()
{
    constexpr int kDefChans = 128;
    if (!g_fpga.initialized.load()) {
        int nrx = std::max(1, std::min(kMaxSoftRx, env_int("SOFT_IQ_RX_CHANS", kDefChans)));
        int nwf = std::max(1, std::min(MAX_WF_CHANS, env_int("SOFT_IQ_WF_CHANS", kDefChans)));
        return static_cast<uint32_t>((nrx & 0xff) | ((nwf & 0xff) << 8));
    }
    return static_cast<uint32_t>((g_fpga.cfg.num_rx & 0xff) | ((g_fpga.cfg.num_wf & 0xff) << 8));
}

void fpga_setovmask(uint32_t mask) { (void) mask; }
void fpga_setadclvl(uint32_t val) { (void) val; }

int fpga_reset_wf(int wf_chan, bool cont)
{
    (void) cont;
    if (wf_chan >= 0 && wf_chan < MAX_WF_CHANS) {
        g_fpga.wf[wf_chan].reset_req.store(true);
    }
    return 0;
}

int fpga_wf_param(int wf_chan, int decimate, uint64_t freq)
{
    if (wf_chan < 0 || wf_chan >= MAX_WF_CHANS) return 0;
    auto& w = g_fpga.wf[wf_chan];
    const int old_d = w.decim.exchange(decimate);
    const uint64_t old_f = w.i_offset.exchange(freq);
    if (old_d != decimate || old_f != freq) {
        w.reset_req.store(true);
        static std::atomic<int> wf_log_cnt{0};
        if (wf_log_cnt.fetch_add(1) < 10) {
            const double adc_clk = static_cast<double>(ADC_CLOCK_TYP);
            const double rf_off_khz = g_fpga.active_is_real.load(std::memory_order_relaxed) ? 0.0 : freq_offset_kHz;
            const double f_khz = (static_cast<double>(freq) / kPow2_48) * adc_clk / 1000.0 + rf_off_khz;
            printf("opensdr: wf_param ch=%d decim=%d (div=%d -> R=%d) f_off=%.3f kHz\n",
                   wf_chan, decimate, g_fpga.cfg.wf_decim_div,
                   std::max(1, decimate / g_fpga.cfg.wf_decim_div), f_khz);
            fflush(stdout);
        }
    }
    return 0;
}

int fpga_get_wf(int rx_chan)
{
    const int nwf = g_fpga.initialized.load() ? g_fpga.cfg.num_wf : 4;
    for (;;) {
        for (int wf_chan = 0; wf_chan < nwf; wf_chan++) {
            int expected = 0;
            if (g_fpga.wf[wf_chan].owner.compare_exchange_strong(expected, rx_chan + 1))
                return wf_chan;
        }
        usleep(1000);
    }
}

void fpga_free_wf(int wf_chan, int rx_chan)
{
    (void) rx_chan;
    if (wf_chan >= 0 && wf_chan < MAX_WF_CHANS) {
        g_fpga.wf[wf_chan].owner.store(0);
    }
}

void fpga_wf_set_rate(int wf_chan, double fs_wf_hz)
{
    if (wf_chan >= 0 && wf_chan < MAX_WF_CHANS && fs_wf_hz > 100.0) {
        const double prev = g_fpga.wf[wf_chan].fs_wf_override.exchange(fs_wf_hz, std::memory_order_relaxed);
        if (std::abs(prev - fs_wf_hz) > 1.0) {
            g_fpga.wf[wf_chan].reset_req.store(true);
        }
    }
}

void fpga_read_wf(int wf_chan, void* buf, uint32_t size)
{
    if (wf_chan < 0 || wf_chan >= MAX_WF_CHANS) return;
    s2_t* samples = static_cast<s2_t*>(buf);
    const int nsamps = static_cast<int>(size / (sizeof(s2_t) * 2));
    if (nsamps <= 0) return;

    auto& w = g_fpga.wf[wf_chan];
    std::lock_guard<std::mutex> lk(w.mtx);

    const double adc_clk = static_cast<double>(ADC_CLOCK_TYP);
    const int decim_raw = std::max(1, w.decim.load(std::memory_order_relaxed));
    const int R = std::max(1, decim_raw / g_fpga.cfg.wf_decim_div);
    const double fs_ov = w.fs_wf_override.load(std::memory_order_relaxed);
    const double fs_wf = (fs_ov > 100.0) ? fs_ov : (adc_clk / static_cast<double>(R));
    const double rf_off_hz = g_fpga.active_is_real.load(std::memory_order_relaxed) ? 0.0 : (freq_offset_kHz * 1000.0);
    const double f_off = (static_cast<double>(w.i_offset.load(std::memory_order_relaxed)) / kPow2_48) * adc_clk + rf_off_hz;

    const double fs_in = g_fpga.active_sr.load(std::memory_order_relaxed);
    const double cf_in = g_fpga.active_cf.load(std::memory_order_relaxed);

    // Use phase-continuous fractional time-domain resampler whenever Fs_wf <= 4 * Fs_in
    // (covers z10..z14 at 48 kSPS, including overlapped_sampling!).
    // Use Blackman-Harris windowed 8192-pt spectral map for wide zooms (Fs_wf > 4 * Fs_in).
    if (fs_wf > fs_in * 5.001) {
        wf_fill_spectral(w, samples, nsamps, f_off, fs_wf, fs_in, cf_in);
    } else {
        wf_fill_timedomain(w, samples, nsamps, f_off, fs_wf, fs_in, cf_in);
    }
}

// Deep-zoom waterfall (z9..z14) from the per-channel narrow zoom-DDC stream:
// fresh samples every row (zero duplicate rows), exact Blackman, zero-padded >= 2 bins/pixel.
static bool wf_read_zoom_ddc_pwr(int rx_chan, int zoom, double f_off, double disp_fs, int n_bins,
                                 int interp_mode, float* pwr_out)
{
    if (rx_chan < 0 || rx_chan >= MAX_WF_CHANS || zoom < 9 || n_bins <= 0 || disp_fs <= 10.0) return false;

    const int pref = (zoom >= 12) ? 0 : ((zoom == 11) ? 1 : ((zoom == 10) ? 2 : 3));
    int t = -1;
    double fs_z = 0.0;
    for (int tt = pref; tt < kZoomTiers; tt++) {
        const double f = g_fpga.zoom_tier_fs[tt].load(std::memory_order_relaxed);
        if (f > 0.0 && 0.74 * f >= disp_fs) { t = tt; fs_z = f; break; }
    }
    if (t < 0) return false;

    const bool is_real = g_fpga.active_is_real.load(std::memory_order_relaxed);
    const double fs_in = g_fpga.active_sr.load(std::memory_order_relaxed);
    const double cf_in = g_fpga.active_cf.load(std::memory_order_relaxed);
    const uint32_t ep = g_fpga.zoom_epoch.load(std::memory_order_acquire);
    WfZoomSlot& zs = g_fpga.zslots[rx_chan];
    const double guard = 0.37 * fs_z;
    double slot_cf;
    {
        std::lock_guard<std::mutex> lk(zs.mtx);
        const bool covered = (zs.tier == t && zs.epoch == ep && zs.ring.size() == kZoomRingSize
                              && f_off >= zs.cf_hz - guard && f_off + disp_fs <= zs.cf_hz + guard);
        if (!covered) {
            if (zs.ring.size() != kZoomRingSize) zs.ring.assign(kZoomRingSize, std::complex<float>(0.0f, 0.0f));
            zs.tier = t;
            zs.epoch = ep;
            zs.cf_hz = f_off + 0.5 * disp_fs;
            zs.fine_phase = 0.0;
            zs.wr.store(0, std::memory_order_release);
            zs.last_read_wr = 0;
        }
        slot_cf = zs.cf_hz;
    }
    zs.last_used_ns.store(monotonic_ns(), std::memory_order_relaxed);

    // Wait for fresh samples (>= 30 ms on first open; strictly newer than last row -> zero duplicates)
    const uint64_t min_samps = std::max<uint64_t>(256, static_cast<uint64_t>(0.03 * fs_z));
    const uint64_t last_rd = zs.last_read_wr;
    auto ready = [&]() -> bool {
        const uint64_t w = zs.wr.load(std::memory_order_acquire);
        return !g_fpga.running.load() || (w >= min_samps && w > last_rd);
    };
    if (!ready()) {
        std::unique_lock<std::mutex> lk(g_fpga.zoom_cv_mtx);
        g_fpga.zoom_cv.wait_for(lk, std::chrono::milliseconds(60), ready);
    }
    uint64_t wr = zs.wr.load(std::memory_order_acquire);
    if (wr < 256) return false;

    const double df_out = disp_fs / static_cast<double>(n_bins);
    const double t_win = std::min<double>(1.0 / df_out, 0.55);
    const int n_win = std::max(256, std::min(static_cast<int>(kZoomRingSize) - 4096,
                                             static_cast<int>(std::llround(t_win * fs_z))));
    int cur_win = static_cast<int>(std::min<uint64_t>(static_cast<uint64_t>(n_win), wr)) & ~15;
    if (cur_win < 256) cur_win = 256;
    const double need_n = std::max(static_cast<double>(n_win), 2.0 * fs_z / df_out);
    int n_fft = 1024;
    while (static_cast<double>(n_fft) < need_n && n_fft < 65536) n_fft <<= 1;

    if (zs.n_fft != n_fft || !zs.plan) {
        std::lock_guard<std::mutex> lk(g_fpga.fftw_mtx);
        if (zs.plan) { fftwf_destroy_plan(zs.plan); zs.plan = nullptr; }
        if (zs.in) { fftwf_free(zs.in); zs.in = nullptr; }
        if (zs.out) { fftwf_free(zs.out); zs.out = nullptr; }
        zs.in = fftwf_alloc_complex(n_fft);
        zs.out = fftwf_alloc_complex(n_fft);
        zs.plan = fftwf_plan_dft_1d(n_fft, zs.in, zs.out, FFTW_FORWARD, FFTW_ESTIMATE);
        zs.n_fft = n_fft;
        zs.pwr.assign(n_fft, 0.0f);
    }
    const int wmode = g_fpga.cfg.wf_win_mode;
    if (zs.win_len != cur_win || zs.win_mode != wmode) {
        zs.win_cg = wf_fill_window(zs.win, cur_win, wmode);
        zs.win_len = cur_win;
        zs.win_mode = wmode;
    }

    {
        std::lock_guard<std::mutex> lk(zs.mtx);
        if (zs.tier != t || zs.epoch != ep) return false;
        wr = zs.wr.load(std::memory_order_acquire);
        if (wr < static_cast<uint64_t>(cur_win)) return false;
        const uint64_t start = wr - static_cast<uint64_t>(cur_win);
        const std::complex<float>* ring = zs.ring.data();
        const float* win = zs.win.data();
        for (int i = 0; i < cur_win; i++) {
            const std::complex<float> v = ring[(start + static_cast<uint64_t>(i)) & kZoomRingMask];
            zs.in[i][0] = v.real() * win[i];
            zs.in[i][1] = v.imag() * win[i];
        }
    }
    for (int i = cur_win; i < n_fft; i++) { zs.in[i][0] = 0.0f; zs.in[i][1] = 0.0f; }
    fftwf_execute(zs.plan);

    const float inv_n = (2000.0f * (0.35875f / zs.win_cg)) / static_cast<float>(cur_win);
    const float sc = inv_n * inv_n;
    const int half = n_fft >> 1;
    float* pwr = zs.pwr.data();
    for (int i = 0; i < half; i++) {
        const float r1 = zs.out[half + i][0], i1 = zs.out[half + i][1];
        pwr[i] = (r1 * r1 + i1 * i1) * sc;
        const float r2 = zs.out[i][0], i2 = zs.out[i][1];
        pwr[half + i] = (r2 * r2 + i2 * i2) * sc;
    }

    const double df_bin = fs_z / static_cast<double>(n_fft);
    const double inv_df_bin = 1.0 / df_bin;
    const double bpo = df_out * inv_df_bin;
    const int b_lo = std::max(0, half - static_cast<int>(0.42 * n_fft));
    const int b_hi = std::min(n_fft - 1, half + static_cast<int>(0.42 * n_fft));
    const double band_lo = is_real ? 0.0 : (cf_in - 0.5 * fs_in);
    const double band_hi = is_real ? (0.5 * fs_in) : (cf_in + 0.5 * fs_in);
    const bool use_cma = (interp_mode == 4);
    const bool use_drop = (interp_mode == 3);
    const bool use_last = (interp_mode == 2);
    const bool use_min = (interp_mode == 1);
    const double half_w = 0.5 * bpo;

    for (int k = 0; k < n_bins; k++) {
        const double fk = f_off + (static_cast<double>(k) + 0.5) * df_out;
        if (fk < band_lo || fk > band_hi) { pwr_out[k] = 0.0f; continue; }
        const double bc = (fk - slot_cf) * inv_df_bin + static_cast<double>(half);
        if (use_drop) {
            const int b = static_cast<int>(std::llround(bc));
            pwr_out[k] = (b < b_lo || b > b_hi) ? 0.0f : pwr[b];
            continue;
        }
        int b0 = static_cast<int>(std::ceil(bc - half_w));
        int b1 = static_cast<int>(std::floor(bc + half_w));
        if (b1 < b0) b0 = b1 = static_cast<int>(std::llround(bc));
        if (b1 < b_lo || b0 > b_hi) { pwr_out[k] = 0.0f; continue; }
        if (b0 < b_lo) b0 = b_lo;
        if (b1 > b_hi) b1 = b_hi;
        if (use_cma) {
            float sum = 0.0f;
            for (int b = b0; b <= b1; b++) sum += pwr[b];
            pwr_out[k] = sum / static_cast<float>(b1 - b0 + 1);
        } else if (use_min) {
            float mn = pwr[b0];
            for (int b = b0 + 1; b <= b1; b++) if (pwr[b] < mn) mn = pwr[b];
            pwr_out[k] = mn;
        } else if (use_last) {
            pwr_out[k] = pwr[b1];
        } else {
            float mx = pwr[b0];
            for (int b = b0 + 1; b <= b1; b++) if (pwr[b] > mx) mx = pwr[b];
            pwr_out[k] = mx;
        }
    }

    zs.last_read_wr = wr;
    return true;
}

bool fpga_read_wf_pwr(int rx_chan, int zoom, int decim, uint64_t i_offset,
                      double adc_clock_hz, int n_bins, float disp_fs_hz, float df_px_hz,
                      int interp_mode, int req_fps, float* pwr_out)
{
    (void) decim;
    if (!g_fpga.cfg.wf_pyramid || !g_fpga.initialized.load() || !pwr_out || n_bins <= 0) {
        return false;
    }

    const bool is_real = g_fpga.active_is_real.load(std::memory_order_relaxed);
    const double fs_in = g_fpga.active_sr.load(std::memory_order_relaxed);
    if (fs_in <= 1000.0 || adc_clock_hz <= 1000.0 || disp_fs_hz <= 10.0f) return false;

    if (zoom >= 9) {
        const double rf_off_z = is_real ? 0.0 : (freq_offset_kHz * 1000.0);
        const double f_off_z = (static_cast<double>(i_offset) / kPow2_48) * adc_clock_hz + rf_off_z;
        if (wf_read_zoom_ddc_pwr(rx_chan, zoom, f_off_z, static_cast<double>(disp_fs_hz), n_bins, interp_mode, pwr_out)) {
            return true;
        }
    }

    const double df_out = static_cast<double>(disp_fs_hz) / static_cast<double>(n_bins);
    const double df_target = (df_px_hz > 1.0f) ? static_cast<double>(df_px_hz) : df_out;

    int chosen_lv = -1;
    const int target_n = wf_pyr_target_n_for_zoom(fs_in, df_target, chosen_lv, zoom, is_real);
    if (chosen_lv < 0 || target_n <= 0) return false;

    const uint64_t wp_now = is_real
                          ? g_fpga.real_write_pos.load(std::memory_order_acquire)
                          : g_fpga.iq_write_pos.load(std::memory_order_acquire);
    if (wp_now < static_cast<uint64_t>(target_n)) return false;

    const uint64_t now_ns = monotonic_ns();
    auto& lv = g_fpga.wf_pyr.levels[chosen_lv];
    lv.req_n_fft.store(target_n, std::memory_order_relaxed);
    lv.last_used_ns.store(now_ns, std::memory_order_relaxed);

    const int clamped_fps = std::max(5, std::min(60, req_fps));
    const uint64_t prev_fps_ts = g_fpga.wf_pyr.max_req_fps_ts_ns.load(std::memory_order_relaxed);
    const int prev_fps = g_fpga.wf_pyr.max_req_fps.load(std::memory_order_relaxed);
    if (clamped_fps > prev_fps || (now_ns > prev_fps_ts && (now_ns - prev_fps_ts) > 2000000000ULL)) {
        g_fpga.wf_pyr.max_req_fps.store(clamped_fps, std::memory_order_relaxed);
        g_fpga.wf_pyr.max_req_fps_ts_ns.store(now_ns, std::memory_order_relaxed);
    }

    auto grab_frame = [&]() -> std::shared_ptr<const WfPyramidFrame> {
        std::lock_guard<std::mutex> lk(lv.pub_mtx);
        return lv.published;
    };

    std::shared_ptr<const WfPyramidFrame> frame = grab_frame();
    const bool stale = (!frame || frame->n_fft != target_n || frame->is_real != is_real
                        || std::abs(frame->sr - fs_in) > 1.0
                        || (now_ns > frame->ts_ns && (now_ns - frame->ts_ns) > 300000000ULL));
    if (stale) {
        g_fpga.wf_pyr.wake_cv.notify_one();
        std::unique_lock<std::mutex> lk(g_fpga.wf_pyr.cv_mtx);
        g_fpga.wf_pyr.ready_cv.wait_for(lk, std::chrono::milliseconds(40), [&]() -> bool {
            if (!g_fpga.running.load()) return true;
            auto f = grab_frame();
            return static_cast<bool>(f && f->n_fft == target_n && f->is_real == is_real
                && std::abs(f->sr - fs_in) <= 1.0
                && (monotonic_ns() - f->ts_ns) <= 300000000ULL);
        });
        frame = grab_frame();
        if (!frame || frame->n_fft != target_n || frame->is_real != is_real || std::abs(frame->sr - fs_in) > 1.0) {
            return false;
        }
    }

    // Zero duplicate rows: if this channel already drew this exact frame, kick the worker and wait for a newer one
    if (rx_chan >= 0 && rx_chan < MAX_WF_CHANS) {
        static uint64_t last_pyr_wp[MAX_WF_CHANS] = {};
        const uint64_t prev_wp = last_pyr_wp[rx_chan];
        if (frame->wp == prev_wp) {
            g_fpga.wf_pyr.wake_cv.notify_one();
            std::unique_lock<std::mutex> lk(g_fpga.wf_pyr.cv_mtx);
            g_fpga.wf_pyr.ready_cv.wait_for(lk, std::chrono::milliseconds(25), [&]() -> bool {
                if (!g_fpga.running.load()) return true;
                auto f = grab_frame();
                return static_cast<bool>(f && f->wp != prev_wp && f->n_fft == target_n && f->is_real == is_real);
            });
            auto f2 = grab_frame();
            if (f2 && f2->n_fft == target_n && f2->is_real == is_real && std::abs(f2->sr - fs_in) <= 1.0) frame = f2;
        }
        last_pyr_wp[rx_chan] = frame->wp;
    }

    const double rf_off_hz = frame->is_real ? 0.0 : (freq_offset_kHz * 1000.0);
    const double f_off = (static_cast<double>(i_offset) / kPow2_48) * adc_clock_hz + rf_off_hz;

    const int N = frame->n_fft;
    const int n_pwr_bins = frame->n_bins;
    const double df_in = frame->sr / static_cast<double>(N);
    const double inv_df_in = 1.0 / df_in;
    const double bin_offset = frame->is_real ? 0.0 : (0.5 * static_cast<double>(N));
    const double cf_in = frame->is_real ? 0.0 : frame->cf;
    const double bins_per_out = df_out * inv_df_in;

    const int b_valid_lo = std::min(n_pwr_bins - 1, 3);
    const int b_valid_hi = std::max(b_valid_lo, n_pwr_bins - 4);

    const float* pwr = frame->pwr.data();
    const bool use_cma = (interp_mode == 4);  // WF_CMA
    const bool use_drop = (interp_mode == 3); // WF_DROP
    const bool use_last = (interp_mode == 2); // WF_LAST
    const bool use_min = (interp_mode == 1);  // WF_MIN

    if (bins_per_out <= 1.15 || (use_drop && bins_per_out <= 2.2)) {
        // Exact nearest-bin lookup (zero horizontal MAX broadening or linear-interpolation smearing!)
        for (int k = 0; k < n_bins; k++) {
            const double fk = f_off + (static_cast<double>(k) + 0.5) * df_out;
            const int b = static_cast<int>(std::llround((fk - cf_in) * inv_df_in + bin_offset));
            if (b < b_valid_lo || b > b_valid_hi) {
                pwr_out[k] = 0.0f;
            } else {
                pwr_out[k] = pwr[b];
            }
        }
    } else {
        // Sub-bin aggregation across each pixel's exact [fk - 0.5*df_out, fk + 0.5*df_out]
        const double half_w = 0.5 * bins_per_out;
        for (int k = 0; k < n_bins; k++) {
            const double fk = f_off + (static_cast<double>(k) + 0.5) * df_out;
            const double bc = (fk - cf_in) * inv_df_in + bin_offset;
            int b0 = static_cast<int>(std::ceil(bc - half_w));
            int b1 = static_cast<int>(std::floor(bc + half_w));
            if (b1 < b0) b0 = b1 = static_cast<int>(std::llround(bc));
            if (b1 < b_valid_lo || b0 > b_valid_hi) {
                pwr_out[k] = 0.0f;
                continue;
            }
            if (b0 < b_valid_lo) b0 = b_valid_lo;
            if (b1 > b_valid_hi) b1 = b_valid_hi;

            if (use_cma) {
                float sum = 0.0f;
                for (int b = b0; b <= b1; b++) sum += pwr[b];
                pwr_out[k] = sum / static_cast<float>(b1 - b0 + 1);
            } else if (use_min) {
                float mn = pwr[b0];
                for (int b = b0 + 1; b <= b1; b++) {
                    if (pwr[b] < mn) mn = pwr[b];
                }
                pwr_out[k] = mn;
            } else if (use_last) {
                pwr_out[k] = pwr[b1];
            } else {
                float mx = pwr[b0];
                for (int b = b0 + 1; b <= b1; b++) {
                    if (pwr[b] > mx) mx = pwr[b];
                }
                pwr_out[k] = mx;
            }
        }
    }

    return true;
}

namespace {

struct SoftSdrKeyDef {
    const char* key;
    const char* def_val;
    const char* comment;
};

static const SoftSdrKeyDef kSoftSdrKeys[] = {
    { "WEBSDR_HARNESS_PORT",  "8073",     "Web UI port" },
    { "SOFT_IQ_SRC",          "auto",     "auto (SDRplay -> RX-888 MkII -> RTL-SDR -> TCP -> synth), rx888, sdrplay, rtlsdr, tcp, synth" },
    { "SOFT_IQ_BAND",         "auto",     "Band scale mode: auto (by CF), hf (0..30.72 MHz), vhf (30..300 MHz), uhf (300..1700 MHz)" },
    { "SOFT_IQ_CF",           "8000000",  "Center frequency (Hz)" },
    { "SOFT_IQ_SR",           "10000000", "Sample rate (Hz)" },
    { "SOFT_IQ_RX_CHANS",     "100",      "RX audio channels (1..128)" },
    { "SOFT_IQ_WF_CHANS",     "100",      "Waterfall channels (1..128)" },
    { "SOFT_WF_PYRAMID",      "1",        "1 = per-zoom shared FFT (z0..z13), 0 = per-user DDC" },
    { "SOFT_WF_FFT_THREADS",  "3",        "FFTW threads for deep zooms (1..6)" },
    { "SOFT_WF_WIN",          "bh",       "Waterfall window: bh (Blackman), bh4 (4-term Blackman-Harris), hann" },
    { "SOFT_IQ_DCBLOCK",      "1",        "1 = remove center DC spike, 0 = off" },
    { "SOFT_IQ_GAIN_DB",      "0",        "Software gain trim (dB)" },
    { "SOFT_IQ_PREBUF_MS",    "80",       "Audio jitter pre-buffer (20..250 ms)" },
    { "SDRPLAY_USB",          "bulk",     "bulk (0 drops @ 10 MSPS) or isoch" },
    { "SDRPLAY_BW",           "0",        "0 = auto, or 200..8000 kHz" },
    { "SDRPLAY_LNA",          "0",        "LNA state (0 = max gain)" },
    { "SDRPLAY_AGC",          "1",        "1 = AGC (default), 0 = manual IFGR" },
    { "SDRPLAY_AGC_SETPOINT", "-30",      "AGC setpoint (dBFS)" },
    { "SDRPLAY_IF_GR",        "32",       "Manual IF gain reduction (20..59 dB)" },
    { "SDRPLAY_ANT",          "A",        "Antenna port: A / B / C / HiZ" },
    { "SDRPLAY_NOTCH",        "0",        "MW/FM notch filter (0/1)" },
    { "SDRPLAY_DAB_NOTCH",    "0",        "DAB notch filter (0/1)" },
    { "SDRPLAY_BIAST",        "0",        "Bias-T LNA power (0/1)" },
    { "SDRPLAY_PPM",          "0",        "Frequency correction (ppm)" },
    { "SDRPLAY_SERIAL",       "",         "Optional SDRplay serial number" },
    { "RX888_SR",             "64000000", "RX-888 MkII real ADC rate: 64000000 (0..32 MHz), 64800000, 32000000, 16000000" },
    { "RX888_ATT",            "0",        "RX-888 MkII DAT-31 RF attenuator (0..31.5 dB, 0.5 dB step)" },
    { "RX888_GAIN",           "10",       "RX-888 MkII AD8370 VGA gain (-11..34 dB)" },
    { "RX888_PGA",            "1",        "RX-888 MkII PGA enable (0/1)" },
    { "RX888_DITHER",         "1",        "RX-888 MkII LTC2208 dither (0/1)" },
    { "RX888_RAND",           "1",        "RX-888 MkII LTC2208 digital randomizer (0/1)" },
    { "RX888_BIAS_HF",        "0",        "RX-888 MkII HF Bias-T power (0/1)" },
    { "RX888_FIRMWARE",       "SDDC_FX3.img", "RX-888 MkII FX3 firmware image path" },
    { "RX888_SERIAL",         "",         "Optional RX-888 MkII serial number" },
    { "RTLSDR_INDEX",         "0",        "RTL-SDR device index (0 = first)" },
    { "RTLSDR_GAIN",          "auto",     "RTL-SDR gain: auto or dB (e.g. 29.7)" },
    { "RTLSDR_AGC",           "0",        "RTL2832U digital AGC (0/1)" },
    { "RTLSDR_DIRECT",        "0",        "Direct sampling: 0=Quad, 1=I-branch, 2=Q-branch (HF on V3)" },
    { "RTLSDR_OFFSET",        "0",        "Converter frequency offset in Hz (e.g. -120000000 SpyVerter, -125000000 Ham It Up, +9750000000 LNB)" },
    { "RTLSDR_PPM",           "0",        "RTL-SDR frequency correction (ppm)" },
    { "RTLSDR_BIAST",         "0",        "RTL-SDR Bias-T power (0/1)" },
    { "RTLSDR_SERIAL",        "",         "Optional RTL-SDR serial number" },
    { "SOFT_IQ_PORT",         "5000",     "TCP IQ listen port (0 = disabled)" },
    { "SOFT_IQ_FMT",          "cf32",     "TCP IQ format: cf32 or cs16" },
};

static std::string trim_ws(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
    return s.substr(a, b - a);
}

static std::string json_escape_str(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (size_t i = 0; i < s.size(); i++) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(static_cast<char>(c)); }
        else if (c >= 0x20 && c < 0x7f) out.push_back(static_cast<char>(c));
    }
    return out;
}

static std::string resolve_opensdr_conf_path(bool for_write) {
    auto file_exists = [](const std::string& p) -> bool {
        FILE* f = fopen(p.c_str(), "rb");
        if (f) { fclose(f); return true; }
        return false;
    };

    if (file_exists("opensdr.conf")) return "opensdr.conf";
    if (!for_write && file_exists("svo888.conf")) return "svo888.conf";

#ifdef _WIN32
    char exe_path[MAX_PATH] = {};
    DWORD len = GetModuleFileNameA(NULL, exe_path, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        std::string dir(exe_path, len);
        size_t slash = dir.find_last_of("\\/");
        if (slash != std::string::npos) {
            std::string base = dir.substr(0, slash + 1);
            if (file_exists(base + "opensdr.conf")) return base + "opensdr.conf";
            if (!for_write && file_exists(base + "svo888.conf")) return base + "svo888.conf";
            return base + "opensdr.conf";
        }
    }
#else
    char exe_path[4096] = {};
    ssize_t len = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
    if (len > 0) {
        exe_path[len] = '\0';
        std::string dir(exe_path);
        size_t slash = dir.find_last_of('/');
        if (slash != std::string::npos) {
            std::string base = dir.substr(0, slash + 1);
            if (file_exists(base + "opensdr.conf")) return base + "opensdr.conf";
            if (!for_write && file_exists(base + "svo888.conf")) return base + "svo888.conf";
            return base + "opensdr.conf";
        }
    }
#endif
    return "opensdr.conf";
}

static std::map<std::string, std::string> read_opensdr_conf_map() {
    std::map<std::string, std::string> kv;
    for (const auto& def : kSoftSdrKeys) {
        const char* ev = getenv(def.key);
        kv[def.key] = (ev && ev[0]) ? std::string(ev) : std::string(def.def_val);
    }
    const std::string conf_path = resolve_opensdr_conf_path(false);
    FILE* fp = fopen(conf_path.c_str(), "rb");
    if (!fp) return kv;
    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        std::string s(line);
        if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF &&
            static_cast<unsigned char>(s[1]) == 0xBB && static_cast<unsigned char>(s[2]) == 0xBF) {
            s.erase(0, 3);
        }
        s = trim_ws(s);
        if (s.empty() || s[0] == '#' || s[0] == ';') continue;
        size_t eq = s.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim_ws(s.substr(0, eq));
        std::string v = s.substr(eq + 1);
        size_t hash = v.find('#');
        if (hash != std::string::npos) v.resize(hash);
        v = trim_ws(v);
        if (kv.count(k)) kv[k] = v;
    }
    fclose(fp);
    return kv;
}

} // namespace

void fpga_soft_sdr_get_json(char* buf, size_t buf_size)
{
    if (!buf || buf_size < 16) return;
    auto kv = read_opensdr_conf_map();

    const bool tcp_on = soft_sock_is_valid(g_fpga.client_fd.load());
    const bool sp_on = !tcp_on && sdrplay_bridge_is_active();
    const bool r8_on = !tcp_on && !sp_on && rx888_bridge_is_active();
    const bool rtl_on = !tcp_on && !sp_on && !r8_on && rtlsdr_bridge_is_active();
    const char* rt_mode = tcp_on ? "TCP" : (sp_on ? "SDRplay" : (r8_on ? "RX-888 MkII" : (rtl_on ? "RTL-SDR" : "Synthetic")));

    std::string out = "{";
    out += "\"runtime\":{";
    out += "\"mode\":\"" + std::string(rt_mode) + "\",";
    out += "\"sr\":" + std::to_string(static_cast<long long>(std::llround(g_fpga.active_sr.load()))) + ",";
    out += "\"cf\":" + std::to_string(static_cast<long long>(std::llround(g_fpga.active_cf.load()))) + ",";
    out += "\"scale_off_khz\":" + std::to_string(static_cast<long long>(std::llround(freq_offset_kHz))) + ",";
    out += "\"span_khz\":" + std::to_string(static_cast<long long>(std::llround(ui_real_srate_kHz))) + ",";
    out += "\"rx_chans\":" + std::to_string(rx_chans) + ",";
    out += "\"wf_chans\":" + std::to_string(wf_chans) + ",";
    out += "\"pyr\":" + std::to_string(g_fpga.cfg.wf_pyramid ? 1 : 0) + ",";
    out += "\"sdrplay_active\":" + std::to_string(sp_on ? 1 : 0) + ",";
    out += "\"rx888_active\":" + std::to_string(r8_on ? 1 : 0) + ",";
    out += "\"rtlsdr_active\":" + std::to_string(rtl_on ? 1 : 0);
    out += "},\"cfg\":{";

    bool first = true;
    for (const auto& def : kSoftSdrKeys) {
        if (!first) out += ",";
        first = false;
        out += "\"" + std::string(def.key) + "\":\"" + json_escape_str(kv[def.key]) + "\"";
    }
    out += "}}";

    snprintf(buf, buf_size, "%s", out.c_str());
}

bool fpga_soft_sdr_save_kv(const char* kv_lines, char* err_buf, size_t err_size)
{
    if (!kv_lines) {
        if (err_buf && err_size) snprintf(err_buf, err_size, "empty payload");
        return false;
    }

    auto kv = read_opensdr_conf_map();

    // Parse "KEY=VAL\n..." or "KEY=VAL;..."
    std::string input(kv_lines);
    size_t pos = 0;
    int parsed = 0;
    while (pos < input.size()) {
        size_t end = input.find_first_of("\n;", pos);
        if (end == std::string::npos) end = input.size();
        std::string item = trim_ws(input.substr(pos, end - pos));
        pos = end + 1;
        if (item.empty()) continue;
        size_t eq = item.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim_ws(item.substr(0, eq));
        std::string v = trim_ws(item.substr(eq + 1));
        if (!kv.count(k)) continue; // ignore unknown keys
        // Sanitize value: strip control chars & '#'
        std::string clean;
        for (char c : v) {
            unsigned char uc = static_cast<unsigned char>(c);
            if (uc >= 0x20 && uc < 0x7f && c != '#') clean.push_back(c);
        }
        kv[k] = trim_ws(clean);
        parsed++;
    }

    if (parsed == 0) {
        if (err_buf && err_size) snprintf(err_buf, err_size, "no valid settings received");
        return false;
    }

    const std::string conf_path = resolve_opensdr_conf_path(true);
    const std::string tmp_path = conf_path + ".tmp";
    FILE* fp = fopen(tmp_path.c_str(), "wb");
    if (!fp) {
        if (err_buf && err_size) snprintf(err_buf, err_size, "cannot open %s for write", tmp_path.c_str());
        return false;
    }

    fprintf(fp, "# ============================================================\n");
    fprintf(fp, "#  OpenSDR Native Server — Configuration\n");
    fprintf(fp, "#  Managed via /admin (SDR tab) or manual edit.\n");
    fprintf(fp, "# ============================================================\n\n");
    for (const auto& def : kSoftSdrKeys) {
        const std::string& val = kv[def.key];
        fprintf(fp, "%s=%s          # %s\n", def.key, val.c_str(), def.comment);
#ifdef _WIN32
        _putenv_s(def.key, val.c_str());
#else
        setenv(def.key, val.c_str(), 1);
#endif
    }
    fclose(fp);

#ifdef _WIN32
    if (!MoveFileExA(tmp_path.c_str(), conf_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        remove(conf_path.c_str());
        if (rename(tmp_path.c_str(), conf_path.c_str()) != 0) {
            if (err_buf && err_size) snprintf(err_buf, err_size, "failed to replace %s", conf_path.c_str());
            return false;
        }
    }
#else
    if (rename(tmp_path.c_str(), conf_path.c_str()) != 0) {
        if (err_buf && err_size) snprintf(err_buf, err_size, "failed to replace %s", conf_path.c_str());
        return false;
    }
#endif
    printf("opensdr: saved %s (%d keys: SRC=%s CF=%s SR=%s IFGR=%s LNA=%s WIN=%s)\n",
           conf_path.c_str(), parsed,
           kv["SOFT_IQ_SRC"].c_str(), kv["SOFT_IQ_CF"].c_str(), kv["SOFT_IQ_SR"].c_str(),
           kv["SDRPLAY_IF_GR"].c_str(), kv["SDRPLAY_LNA"].c_str(), kv["SOFT_WF_WIN"].c_str());
    fflush(stdout);
    return true;
}

#ifndef _WIN32
namespace {

static std::atomic<int> g_native_stopping{0};

static void native_signal_handler(int sig) {
    if (g_native_stopping.exchange(1) == 0) {
        printf("\nOpenSDR: caught signal %d (releasing hardware)...\n", sig);
        fflush(stdout);
        peri_free();
    }
    _exit(0);
}

static void native_load_conf_file(const std::string& path) {
    FILE* fp = fopen(path.c_str(), "rb");
    if (!fp) return;
    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        std::string s(line);
        if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF &&
            static_cast<unsigned char>(s[1]) == 0xBB && static_cast<unsigned char>(s[2]) == 0xBF) {
            s.erase(0, 3);
        }
        s = trim_ws(s);
        if (s.empty() || s[0] == '#' || s[0] == ';') continue;
        size_t eq = s.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim_ws(s.substr(0, eq));
        std::string v = s.substr(eq + 1);
        size_t hash = v.find('#');
        if (hash != std::string::npos) v.resize(hash);
        v = trim_ws(v);
        if (!k.empty() && !v.empty()) {
            const char* existing = getenv(k.c_str());
            if (!existing || !existing[0]) {
                setenv(k.c_str(), v.c_str(), 0);
            }
        }
    }
    fclose(fp);
}

} // namespace

void native_init_runtime() {
    static bool inited = false;
    if (inited) return;
    inited = true;

    const std::string conf_path = resolve_opensdr_conf_path(false);
    native_load_conf_file(conf_path);
    if (conf_path != "svo888.conf") {
        native_load_conf_file("svo888.conf");
    }

    struct sigaction sa{};
    sa.sa_handler = native_signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
}
#else
void native_init_runtime() {}
#endif

double fpga_soft_sdr_active_cf_hz() {
    if (g_fpga.initialized.load()) {
        if (g_fpga.active_is_real.load(std::memory_order_relaxed)) return 0.0;
        return g_fpga.cfg.ext_cf;
    }
    const char* src = getenv("SOFT_IQ_SRC");
    if (src && strcasecmp(src, "rx888") == 0) return 0.0;
    return env_double("SOFT_IQ_CF", 8000000.0);
}

double fpga_soft_sdr_active_sr_hz() {
    if (g_fpga.initialized.load()) {
        double sr = g_fpga.active_sr.load(std::memory_order_relaxed);
        return (sr > 0.0) ? sr : g_fpga.cfg.ext_sr;
    }
    return env_double("SOFT_IQ_SR", 10000000.0);
}

bool fpga_soft_sdr_can_set_cf() {
    if (!g_fpga.initialized.load()) return false;
    return !g_fpga.active_is_real.load(std::memory_order_relaxed);
}

uint32_t fpga_soft_sdr_cf_seq() {
    return g_fpga.cf_seq.load(std::memory_order_acquire);
}

bool fpga_soft_sdr_set_cf_live(double cf_hz, bool persist_conf) {
    if (!g_fpga.initialized.load() || g_fpga.active_is_real.load(std::memory_order_relaxed)) {
        return false;
    }
    const double sr_hz = fpga_soft_sdr_active_sr_hz();
    const double min_cf = std::max<double>(100000.0, 0.5 * sr_hz);
    const double clamped = std::max<double>(min_cf, std::min<double>(2000000000.0, cf_hz));

    if (sdrplay_bridge_is_active()) {
        if (!sdrplay_bridge_set_cf(clamped)) return false;
    } else if (rtlsdr_bridge_is_active()) {
        if (!rtlsdr_bridge_set_cf(clamped)) return false;
    }

    g_fpga.cfg.ext_cf = clamped;
    g_fpga.active_cf.store(clamped, std::memory_order_release);

    // Flush cached waterfall frames & zoom-DDC slots so clients immediately see the new RF band
    for (int lv_i = 0; lv_i < kWfPyrLevels; lv_i++) {
        std::lock_guard<std::mutex> lk(g_fpga.wf_pyr.levels[lv_i].pub_mtx);
        g_fpga.wf_pyr.levels[lv_i].published.reset();
    }
    g_fpga.zoom_epoch.fetch_add(1, std::memory_order_acq_rel);
    g_fpga.zoom_cv.notify_all();
    g_fpga.wf_pyr.wake_cv.notify_all();

    // Update receiver scale offset & visible span immediately without restart
    extern void update_freqs(bool* update_cfg);
    update_freqs(nullptr);
    g_fpga.cf_seq.fetch_add(1, std::memory_order_acq_rel);

    if (persist_conf) {
        char kv_line[64];
        snprintf(kv_line, sizeof(kv_line), "SOFT_IQ_CF=%lld\n", static_cast<long long>(std::llround(clamped)));
        char err_b[128] = {};
        fpga_soft_sdr_save_kv(kv_line, err_b, sizeof(err_b));
    }

    printf("opensdr: live CF shifted -> %.3f kHz (scale %.3f..%.3f MHz)\n",
           clamped / 1000.0, freq_offset_kHz / 1000.0, (freq_offset_kHz + ui_real_srate_kHz) / 1000.0);
    fflush(stdout);
    return true;
}

double fpga_soft_sdr_scale_offset_khz() {
    const char* src = getenv("SOFT_IQ_SRC");
    const bool is_real = (g_fpga.initialized.load() && g_fpga.active_is_real.load(std::memory_order_relaxed))
                      || (!g_fpga.initialized.load() && src && strcasecmp(src, "rx888") == 0);
    if (is_real) return 0.0;

    const double cf_hz = fpga_soft_sdr_active_cf_hz();
    const double sr_hz = fpga_soft_sdr_active_sr_hz();
    const double lo_hz = std::max<double>(0.0, cf_hz - 0.5 * sr_hz);
    return lo_hz / 1000.0;
}

double fpga_soft_sdr_span_hz() {
    const char* src = getenv("SOFT_IQ_SRC");
    const bool is_real = (g_fpga.initialized.load() && g_fpga.active_is_real.load(std::memory_order_relaxed))
                      || (!g_fpga.initialized.load() && src && strcasecmp(src, "rx888") == 0);
    const double sr_hz = fpga_soft_sdr_active_sr_hz();
    if (is_real) {
        return std::max<double>(12000.0, 0.5 * sr_hz);
    }

    const double cf_hz = fpga_soft_sdr_active_cf_hz();
    const double lo_hz = std::max<double>(0.0, cf_hz - 0.5 * sr_hz);
    const double hi_hz = cf_hz + 0.5 * sr_hz;
    return std::max<double>(12000.0, hi_hz - lo_hz);
}

void fpga_snr_log_get_cfg_json(char* buf, size_t buf_size)
{
    if (!buf || buf_size < 32) return;
    std::string lbl, loc;
    double lat = 999.0, lon = 999.0;
    size_t cnt = 0;
    int64_t last_ts = 0;
    {
        std::lock_guard<std::mutex> lk(g_fpga.snr_log.mtx);
        lbl = g_fpga.snr_log.label;
        loc = g_fpga.snr_log.location;
        lat = g_fpga.snr_log.lat;
        lon = g_fpga.snr_log.lon;
        cnt = g_fpga.snr_log.points.size();
        if (cnt > 0) last_ts = g_fpga.snr_log.points.back().ts;
    }
    const bool has_ll = (lat >= -90.0 && lat <= 90.0 && lon >= -180.0 && lon <= 180.0);
    char ll_buf[96];
    if (has_ll) {
        snprintf(ll_buf, sizeof(ll_buf), "\"lat\":%.5f,\"lon\":%.5f,", lat, lon);
    } else {
        snprintf(ll_buf, sizeof(ll_buf), "\"lat\":null,\"lon\":null,");
    }
    const double sc_lo = freq_offset_kHz;
    const double sc_hi = freq_offset_kHz + ui_real_srate_kHz;
    snprintf(buf, buf_size,
             "{\"enabled\":%d,\"freq_khz\":%.3f,\"label\":\"%s\",\"location\":\"%s\",%s\"bw_hz\":%d,\"interval_sec\":%d,"
             "\"keep_days\":%d,\"in_band\":%d,\"cur_snr\":%.2f,\"cur_sig\":%.2f,\"cur_noise\":%.2f,"
             "\"count\":%zu,\"last_ts\":%lld,\"scale_lo_khz\":%.3f,\"scale_hi_khz\":%.3f}",
             g_fpga.snr_log.enabled.load() ? 1 : 0,
             g_fpga.snr_log.freq_khz.load(),
             json_escape_str(lbl).c_str(),
             json_escape_str(loc).c_str(),
             ll_buf,
             g_fpga.snr_log.bw_hz.load(),
             g_fpga.snr_log.interval_sec.load(),
             g_fpga.snr_log.keep_days.load(),
             g_fpga.snr_log.in_band.load() ? 1 : 0,
             static_cast<double>(g_fpga.snr_log.cur_snr_db.load()),
             static_cast<double>(g_fpga.snr_log.cur_sig_db.load()),
             static_cast<double>(g_fpga.snr_log.cur_noise_db.load()),
             cnt,
             static_cast<long long>(last_ts),
             sc_lo, sc_hi);
}

bool fpga_snr_log_save_kv(const char* kv_lines, char* err_buf, size_t err_size)
{
    if (!kv_lines) {
        if (err_buf && err_size) snprintf(err_buf, err_size, "empty payload");
        return false;
    }

    bool enabled = g_fpga.snr_log.enabled.load();
    double freq_khz = g_fpga.snr_log.freq_khz.load();
    int bw_hz = g_fpga.snr_log.bw_hz.load();
    int interval_sec = g_fpga.snr_log.interval_sec.load();
    int keep_days = g_fpga.snr_log.keep_days.load();
    std::string label, location;
    double lat = 999.0, lon = 999.0;
    {
        std::lock_guard<std::mutex> lk(g_fpga.snr_log.mtx);
        label = g_fpga.snr_log.label;
        location = g_fpga.snr_log.location;
        lat = g_fpga.snr_log.lat;
        lon = g_fpga.snr_log.lon;
    }

    const double prev_freq = freq_khz;
    std::string input(kv_lines);
    size_t pos = 0;
    while (pos < input.size()) {
        size_t end = input.find_first_of("\n;", pos);
        if (end == std::string::npos) end = input.size();
        std::string item = trim_ws(input.substr(pos, end - pos));
        pos = end + 1;
        size_t eq = item.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim_ws(item.substr(0, eq));
        std::string v = trim_ws(item.substr(eq + 1));
        if (k == "enabled") enabled = (atoi(v.c_str()) != 0);
        else if (k == "freq_khz") { double f = atof(v.c_str()); if (f > 0.0 && f < 3000000.0) freq_khz = f; }
        else if (k == "bw_hz") bw_hz = std::max(200, std::min(20000, atoi(v.c_str())));
        else if (k == "interval_sec") interval_sec = std::max(10, std::min(900, atoi(v.c_str())));
        else if (k == "keep_days") keep_days = std::max(1, std::min(30, atoi(v.c_str())));
        else if (k == "lat") {
            if (v.empty()) lat = 999.0;
            else {
                char* e = nullptr;
                double la = strtod(v.c_str(), &e);
                if (e != v.c_str() && la >= -90.0 && la <= 90.0) lat = la;
            }
        }
        else if (k == "lon") {
            if (v.empty()) lon = 999.0;
            else {
                char* e = nullptr;
                double lo = strtod(v.c_str(), &e);
                if (e != v.c_str() && lo >= -180.0 && lo <= 180.0) lon = lo;
            }
        }
        else if (k == "location") {
            std::string clean;
            for (char c : v) {
                unsigned char uc = static_cast<unsigned char>(c);
                if (uc >= 0x20 && c != '\n' && c != '\r' && c != '"' && c != '\\') clean.push_back(c);
            }
            if (clean.size() > 64) clean.resize(64);
            location = trim_ws(clean);
        }
        else if (k == "label") {
            std::string clean;
            for (char c : v) {
                unsigned char uc = static_cast<unsigned char>(c);
                if (uc >= 0x20 && uc < 0x7f && c != '\n' && c != '\r') clean.push_back(c);
            }
            if (clean.size() > 48) clean.resize(48);
            label = trim_ws(clean);
        }
    }

    g_fpga.snr_log.enabled.store(enabled);
    g_fpga.snr_log.freq_khz.store(freq_khz);
    g_fpga.snr_log.bw_hz.store(bw_hz);
    g_fpga.snr_log.interval_sec.store(interval_sec);
    g_fpga.snr_log.keep_days.store(keep_days);
    {
        std::lock_guard<std::mutex> lk(g_fpga.snr_log.mtx);
        g_fpga.snr_log.label = label;
        g_fpga.snr_log.location = location;
        g_fpga.snr_log.lat = lat;
        g_fpga.snr_log.lon = lon;
    }
    if (std::abs(freq_khz - prev_freq) > 0.01) {
        g_fpga.snr_log.reset_accum.store(true);
    }

    const std::string cfg_p = std::string(DIR_CFG) + "/snr_logger.conf";
    const std::string tmp_p = cfg_p + ".tmp";
    FILE* fp = fopen(tmp_p.c_str(), "wb");
    if (!fp) {
        if (err_buf && err_size) snprintf(err_buf, err_size, "cannot write %s", cfg_p.c_str());
        return false;
    }
    fprintf(fp, "enabled=%d\nfreq_khz=%.3f\nlabel=%s\nbw_hz=%d\ninterval_sec=%d\nkeep_days=%d\nlocation=%s\n",
            enabled ? 1 : 0, freq_khz, label.c_str(), bw_hz, interval_sec, keep_days, location.c_str());
    if (lat >= -90.0 && lat <= 90.0 && lon >= -180.0 && lon <= 180.0) {
        fprintf(fp, "lat=%.5f\nlon=%.5f\n", lat, lon);
    }
    fclose(fp);
#ifdef _WIN32
    MoveFileExA(tmp_p.c_str(), cfg_p.c_str(), MOVEFILE_REPLACE_EXISTING);
#else
    rename(tmp_p.c_str(), cfg_p.c_str());
#endif
    return true;
}

void fpga_snr_log_clear()
{
    {
        std::lock_guard<std::mutex> lk(g_fpga.snr_log.mtx);
        g_fpga.snr_log.points.clear();
        g_fpga.snr_log.last_compact_ts = 0;
    }
    g_fpga.snr_log.reset_accum.store(true);
    const std::string csv_p = std::string(DIR_CFG) + "/snr_logger.csv";
    FILE* fp = fopen(csv_p.c_str(), "wb");
    if (fp) {
        fprintf(fp, "epoch_sec,snr_db,sig_db,noise_db\n");
        fclose(fp);
    }
}

void fpga_snr_log_sample_now()
{
    g_fpga.snr_log.force_sample.store(true, std::memory_order_relaxed);
}

char* fpga_snr_log_alloc_json()
{
    char cfg_buf[1024];
    fpga_snr_log_get_cfg_json(cfg_buf, sizeof(cfg_buf));

    std::vector<SnrPoint> snap;
    {
        std::lock_guard<std::mutex> lk(g_fpga.snr_log.mtx);
        snap = g_fpga.snr_log.points;
    }

    std::string out;
    out.reserve(strlen(cfg_buf) + snap.size() * 28 + 64);
    out += "{\"cfg\":";
    out += cfg_buf;
    out += ",\"points\":[";
    char row[64];
    for (size_t i = 0; i < snap.size(); i++) {
        if (i > 0) out.push_back(',');
        snprintf(row, sizeof(row), "[%lld,%.1f,%.1f,%.1f]",
                 static_cast<long long>(snap[i].ts),
                 static_cast<double>(snap[i].snr_db),
                 static_cast<double>(snap[i].sig_db),
                 static_cast<double>(snap[i].noise_db));
        out += row;
    }
    out += "]}";

    char* res = static_cast<char*>(malloc(out.size() + 1));
    if (res) {
        std::memcpy(res, out.data(), out.size() + 1);
    }
    return res;
}

char* fpga_snr_log_alloc_csv()
{
    std::vector<SnrPoint> snap;
    {
        std::lock_guard<std::mutex> lk(g_fpga.snr_log.mtx);
        snap = g_fpga.snr_log.points;
    }

    std::string out;
    out.reserve(snap.size() * 44 + 64);
    out += "timestamp_utc,epoch_sec,snr_db,sig_db,noise_db\n";
    char row[96];
    for (const auto& q : snap) {
        time_t tt = static_cast<time_t>(q.ts);
        struct tm gtm{};
#ifdef _WIN32
        gmtime_s(&gtm, &tt);
#else
        gmtime_r(&tt, &gtm);
#endif
        snprintf(row, sizeof(row), "%04d-%02d-%02dT%02d:%02d:%02dZ,%lld,%.2f,%.2f,%.2f\n",
                 gtm.tm_year + 1900, gtm.tm_mon + 1, gtm.tm_mday,
                 gtm.tm_hour, gtm.tm_min, gtm.tm_sec,
                 static_cast<long long>(q.ts),
                 static_cast<double>(q.snr_db),
                 static_cast<double>(q.sig_db),
                 static_cast<double>(q.noise_db));
        out += row;
    }

    char* res = static_cast<char*>(malloc(out.size() + 1));
    if (res) {
        std::memcpy(res, out.data(), out.size() + 1);
    }
    return res;
}
