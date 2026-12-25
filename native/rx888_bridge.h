#pragma once

#include <cstddef>
#include <cstdint>

struct Rx888Config {
    double req_sr_hz = 64000000.0;      // Real ADC sample rate (16M / 32M / 64M / 64.8M Hz)
    float att_db = 0.0f;                // DAT-31 RF step attenuator (0 .. 31.5 dB, 0.5 dB step)
    float vga_gain_db = 10.0f;          // AD8370 VGA gain (-10 .. 34 dB)
    bool pga = true;                    // LTC2208 / front-end PGA enable
    bool dither = true;                 // LTC2208 ADC dither
    bool randomizer = true;             // LTC2208 digital output randomizer
    bool bias_hf = false;               // HF Bias-T power
    float gain_lin = 1.0f;              // Additional software linear gain
    const char* firmware = nullptr;     // Path to SDDC_FX3.img (nullptr = auto search)
    const char* serial = nullptr;       // Optional hex serial filter
};

// Opens RX-888 / RX-888 MkII dynamically via libusb-1.0, uploads SDDC_FX3.img if in
// bootloader mode (04b4:00f3 -> 04b4:00f1), configures HF direct sampling, and starts
// async USB 3.0 bulk streaming of real float samples (0 .. Fs/2).
bool rx888_bridge_start(const Rx888Config& cfg, double* out_actual_sr_hz);

// Stops USB streaming, sends STOPFX3, releases interface, and closes libusb cleanly.
void rx888_bridge_stop();

// True while RX-888 MkII is actively streaming real ADC samples.
bool rx888_bridge_is_active();

// Blocks up to timeout_ms waiting for `count` real float samples from RX-888 MkII.
bool rx888_bridge_read_real(float* dst, int count, int timeout_ms);

// Cumulative dropped/zero-filled samples due to USB transfer errors or ring overrun.
uint64_t rx888_bridge_drops();

// Live RF attenuator control from Web UI slider (0..31.5 dB -> DAT-31).
void rx888_bridge_set_attn(float attn_dB);
