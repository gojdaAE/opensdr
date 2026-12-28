#pragma once

#include <complex>
#include <cstddef>
#include <cstdint>

struct SdrplayConfig {
    double req_sr_hz = 2000000.0;   // Effective output sample rate after decimation (250k .. 10M)
    double cf_hz = 7100000.0;       // Center RF frequency in Hz
    double ppm = 0.0;               // Frequency correction in ppm
    int bw_khz = 0;                 // 0 = auto from SR; else 200,300,600,1536,5000,6000,7000,8000
    int if_gr_db = 40;              // Manual IF gain reduction (20..59 dB)
    int lna_state = 2;              // RF LNA state (0 = max gain)
    bool agc_enable = true;         // Enable SDRplay 50 Hz IF AGC
    int agc_setpoint_dbfs = -30;    // AGC setpoint in dBFS (-72..0)
    bool bias_t = false;            // Enable Bias-T (4.7V)
    bool rf_notch = false;          // Enable MW/FM RF notch
    bool dab_notch = false;         // Enable DAB notch
    bool use_bulk = true;           // USB Bulk mode (much fewer drops at 6..10 MSPS than ISOCH)
    float gain_lin = 1.0f;          // Additional software linear gain
    const char* antenna = nullptr;  // "A", "B", "C", "HIZ"
    const char* serial = nullptr;   // Optional serial number filter
};

// Returns cumulative USB packet-gap samples compensated since start
uint64_t sdrplay_bridge_usb_gaps();

// Returns true if an SDRplay device was opened and streaming started.
// out_actual_sr_hz receives the actual effective sample rate (ADC_fs / decim).
bool sdrplay_bridge_start(const SdrplayConfig& cfg, double* out_actual_sr_hz);

// Stops streaming, releases the device, and closes the API.
void sdrplay_bridge_stop();

// True while the SDRplay device is actively streaming.
bool sdrplay_bridge_is_active();

// Blocks up to timeout_ms waiting for `count` complex float samples from SDRplay.
// Returns true if `count` samples were written to `dst`, false on stop/disconnect/timeout.
bool sdrplay_bridge_read(std::complex<float>* dst, int count, int timeout_ms);

// Called periodically from DSP thread to handle async overload ACKs safely outside callback thread.
void sdrplay_bridge_poll_events();

// Live gain / RF attenuator control from Web UI slider (0..31 dB).
void sdrplay_bridge_set_attn(float attn_dB);

// Live RF center-frequency retune without restart (Hz).
bool sdrplay_bridge_set_cf(double cf_hz);
