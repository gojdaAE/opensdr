#pragma once

#include <complex>
#include <cstddef>
#include <cstdint>

struct RtlsdrConfig {
    double req_sr_hz = 2400000.0;   // Sample rate in Hz (225001 .. 3200000; 2048000 or 2400000 recommended)
    double cf_hz = 7100000.0;       // Center RF frequency in Hz
    double freq_offset_hz = 0.0;    // Converter offset in Hz (tuner tunes to cf_hz - freq_offset_hz; e.g. -125000000 for +125M upconverter)
    int dev_index = 0;              // Device index (used when serial is empty)
    int ppm = 0;                    // Frequency correction in ppm
    bool auto_gain = true;          // true = hardware tuner auto gain, false = manual gain_db
    double gain_db = 29.7;          // Manual tuner gain in dB (snapped to nearest tuner step)
    bool rtl_agc = false;           // RTL2832U digital AGC
    int direct_sampling = 0;        // 0 = quadrature, 1 = Direct I-branch, 2 = Direct Q-branch (HF on V3)
    bool bias_t = false;            // Enable Bias-T (RTL-SDR Blog V3/V4)
    float gain_lin = 1.0f;          // Additional software linear gain
    const char* serial = nullptr;   // Optional serial number filter
};

// Opens RTL-SDR dynamically via rtlsdr.dll / librtlsdr.so and starts async IQ streaming.
// out_actual_sr_hz receives the actual hardware sample rate.
bool rtlsdr_bridge_start(const RtlsdrConfig& cfg, double* out_actual_sr_hz);

// Stops async streaming and closes the RTL-SDR device cleanly.
void rtlsdr_bridge_stop();

// True while the RTL-SDR device is actively streaming.
bool rtlsdr_bridge_is_active();

// Blocks up to timeout_ms waiting for `count` complex float samples from RTL-SDR.
bool rtlsdr_bridge_read(std::complex<float>* dst, int count, int timeout_ms);

// Cumulative ring-buffer drop count (if consumer falls behind USB callback).
uint64_t rtlsdr_bridge_drops();

// Live gain / RF attenuator control from Web UI slider (0..31 dB).
void rtlsdr_bridge_set_attn(float attn_dB);

// Live RF center-frequency retune without restart (Hz).
bool rtlsdr_bridge_set_cf(double cf_hz);
