// Dynamic RX-888 / RX-888 MkII USB 3.0 FX3 bridge for OpenSDR Soft-FPGA
// Protocol & FX3 RAM uploader based on open-source SDDC_FX3 / ka9q-radio (rx888.c / ezusb.c).
// Zero link-time dependency: loads libusb-1.0.dll (Windows) or libusb-1.0.so.0 (Linux) at runtime.

#include "rx888_bridge.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#else
#include <dlfcn.h>
#include <sys/time.h>
#include <unistd.h>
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

// USB IDs for Cypress FX3 (RX-888 / RX-888 MkII)
constexpr uint16_t kFx3Vid          = 0x04B4;
constexpr uint16_t kFx3BootPid      = 0x00F3; // Unloaded Cypress FX3 bootloader
constexpr uint16_t kFx3LoadedPid    = 0x00F1; // Running SDDC_FX3 firmware
constexpr uint8_t  kFx3EpIn         = 0x81;   // Bulk IN endpoint 1
constexpr uint8_t  kEzusbRwInternal = 0xA0;

// SDDC_FX3 vendor commands (from ka9q-radio / ExtIO_sddc Interface.h)
enum Fx3Cmd : uint8_t {
    FX3_STARTFX3  = 0xAA,
    FX3_STOPFX3   = 0xAB,
    FX3_TESTFX3   = 0xAC,
    FX3_GPIOFX3   = 0xAD,
    FX3_STARTADC  = 0xB2,
    FX3_SETARGFX3 = 0xB6,
};

enum Fx3Arg : uint16_t {
    FX3_ARG_DAT31_ATT  = 10, // 0..63 (0.5 dB steps = 0..31.5 dB)
    FX3_ARG_AD8340_VGA = 11, // AD8370 VGA code
};

enum Fx3Gpio : uint32_t {
    FX3_GPIO_SHDWN   = (1u << 5),
    FX3_GPIO_DITH    = (1u << 6),
    FX3_GPIO_RANDO   = (1u << 7),
    FX3_GPIO_BIAS_HF = (1u << 8),
    FX3_GPIO_VHF_EN  = (1u << 15),
    FX3_GPIO_PGA_EN  = (1u << 16),
};

// Minimal ABI-exact libusb-1.0 definitions (verified against libusb-1.0.27 headers on x64)
struct libusb_context;
struct libusb_device;
struct libusb_device_handle;
struct libusb_transfer;

constexpr uint8_t kUsbEndpointIn      = 0x80;
constexpr uint8_t kUsbEndpointOut     = 0x00;
constexpr uint8_t kUsbTypeVendor      = (0x02 << 5);
constexpr uint8_t kUsbRecipientDevice = 0x00;
constexpr uint8_t kUsbTransferBulk    = 2;

enum UsbTransferStatus : int {
    USB_XFER_COMPLETED = 0,
    USB_XFER_ERROR     = 1,
    USB_XFER_TIMED_OUT = 2,
    USB_XFER_CANCELLED = 3,
    USB_XFER_STALL     = 4,
    USB_XFER_NO_DEVICE = 5,
    USB_XFER_OVERFLOW  = 6,
};

struct UsbDeviceDescriptor {
    uint8_t  bLength;
    uint8_t  bDescriptorType;
    uint16_t bcdUSB;
    uint8_t  bDeviceClass;
    uint8_t  bDeviceSubClass;
    uint8_t  bDeviceProtocol;
    uint8_t  bMaxPacketSize0;
    uint16_t idVendor;
    uint16_t idProduct;
    uint16_t bcdDevice;
    uint8_t  iManufacturer;
    uint8_t  iProduct;
    uint8_t  iSerialNumber;
    uint8_t  bNumConfigurations;
};

using usb_transfer_cb_t = void (*)(libusb_transfer* transfer);

struct libusb_transfer {
    libusb_device_handle* dev_handle;
    uint8_t               flags;
    unsigned char         endpoint;
    unsigned char         type;
    unsigned int          timeout;
    UsbTransferStatus     status;
    int                   length;
    int                   actual_length;
    usb_transfer_cb_t     callback;
    void*                 user_data;
    unsigned char*        buffer;
    int                   num_iso_packets;
};

using fn_usb_init_t                      = int (*)(libusb_context** ctx);
using fn_usb_exit_t                      = void (*)(libusb_context* ctx);
using fn_usb_get_device_list_t           = ptrdiff_t (*)(libusb_context* ctx, libusb_device*** list);
using fn_usb_free_device_list_t          = void (*)(libusb_device** list, int unref_devices);
using fn_usb_get_device_descriptor_t     = int (*)(libusb_device* dev, UsbDeviceDescriptor* desc);
using fn_usb_get_device_speed_t          = int (*)(libusb_device* dev);
using fn_usb_open_t                      = int (*)(libusb_device* dev, libusb_device_handle** handle);
using fn_usb_close_t                     = void (*)(libusb_device_handle* handle);
using fn_usb_claim_interface_t           = int (*)(libusb_device_handle* handle, int iface);
using fn_usb_release_interface_t         = int (*)(libusb_device_handle* handle, int iface);
using fn_usb_kernel_driver_active_t      = int (*)(libusb_device_handle* handle, int iface);
using fn_usb_detach_kernel_driver_t      = int (*)(libusb_device_handle* handle, int iface);
using fn_usb_get_string_desc_ascii_t     = int (*)(libusb_device_handle* handle, uint8_t desc_idx, unsigned char* data, int length);
using fn_usb_control_transfer_t          = int (*)(libusb_device_handle* handle, uint8_t req_type, uint8_t req, uint16_t val, uint16_t idx, unsigned char* data, uint16_t len, unsigned int timeout);
using fn_usb_alloc_transfer_t            = libusb_transfer* (*)(int iso_packets);
using fn_usb_free_transfer_t             = void (*)(libusb_transfer* transfer);
using fn_usb_submit_transfer_t           = int (*)(libusb_transfer* transfer);
using fn_usb_cancel_transfer_t           = int (*)(libusb_transfer* transfer);
using fn_usb_handle_events_timeout_t     = int (*)(libusb_context* ctx, struct timeval* tv, int* completed);
using fn_usb_error_name_t                = const char* (*)(int errcode);

struct LibusbApi {
#ifdef _WIN32
    HMODULE mod = nullptr;
#else
    void* mod = nullptr;
#endif
    fn_usb_init_t                  init = nullptr;
    fn_usb_exit_t                  exit = nullptr;
    fn_usb_get_device_list_t       get_device_list = nullptr;
    fn_usb_free_device_list_t      free_device_list = nullptr;
    fn_usb_get_device_descriptor_t get_device_descriptor = nullptr;
    fn_usb_get_device_speed_t      get_device_speed = nullptr;
    fn_usb_open_t                  open = nullptr;
    fn_usb_close_t                 close = nullptr;
    fn_usb_claim_interface_t       claim_interface = nullptr;
    fn_usb_release_interface_t     release_interface = nullptr;
    fn_usb_kernel_driver_active_t  kernel_driver_active = nullptr;
    fn_usb_detach_kernel_driver_t  detach_kernel_driver = nullptr;
    fn_usb_get_string_desc_ascii_t get_string_desc_ascii = nullptr;
    fn_usb_control_transfer_t      control_transfer = nullptr;
    fn_usb_alloc_transfer_t        alloc_transfer = nullptr;
    fn_usb_free_transfer_t         free_transfer = nullptr;
    fn_usb_submit_transfer_t       submit_transfer = nullptr;
    fn_usb_cancel_transfer_t       cancel_transfer = nullptr;
    fn_usb_handle_events_timeout_t handle_events_timeout_completed = nullptr;
    fn_usb_error_name_t            error_name = nullptr;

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
        char exe_path[MAX_PATH] = {};
        DWORD len = GetModuleFileNameA(NULL, exe_path, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            std::string dir(exe_path, len);
            size_t slash = dir.find_last_of("\\/");
            if (slash != std::string::npos) {
                std::string p = dir.substr(0, slash + 1) + "libusb-1.0.dll";
                mod = LoadLibraryA(p.c_str());
            }
        }
        if (!mod) mod = LoadLibraryA("libusb-1.0.dll");
#else
        mod = dlopen("libusb-1.0.so.0", RTLD_NOW);
        if (!mod) mod = dlopen("libusb-1.0.so", RTLD_NOW);
#endif
        if (!mod) return false;

        init                          = reinterpret_cast<fn_usb_init_t>(sym("libusb_init"));
        exit                          = reinterpret_cast<fn_usb_exit_t>(sym("libusb_exit"));
        get_device_list               = reinterpret_cast<fn_usb_get_device_list_t>(sym("libusb_get_device_list"));
        free_device_list              = reinterpret_cast<fn_usb_free_device_list_t>(sym("libusb_free_device_list"));
        get_device_descriptor         = reinterpret_cast<fn_usb_get_device_descriptor_t>(sym("libusb_get_device_descriptor"));
        get_device_speed              = reinterpret_cast<fn_usb_get_device_speed_t>(sym("libusb_get_device_speed"));
        open                          = reinterpret_cast<fn_usb_open_t>(sym("libusb_open"));
        close                         = reinterpret_cast<fn_usb_close_t>(sym("libusb_close"));
        claim_interface               = reinterpret_cast<fn_usb_claim_interface_t>(sym("libusb_claim_interface"));
        release_interface             = reinterpret_cast<fn_usb_release_interface_t>(sym("libusb_release_interface"));
        kernel_driver_active          = reinterpret_cast<fn_usb_kernel_driver_active_t>(sym("libusb_kernel_driver_active"));
        detach_kernel_driver          = reinterpret_cast<fn_usb_detach_kernel_driver_t>(sym("libusb_detach_kernel_driver"));
        get_string_desc_ascii         = reinterpret_cast<fn_usb_get_string_desc_ascii_t>(sym("libusb_get_string_descriptor_ascii"));
        control_transfer              = reinterpret_cast<fn_usb_control_transfer_t>(sym("libusb_control_transfer"));
        alloc_transfer                = reinterpret_cast<fn_usb_alloc_transfer_t>(sym("libusb_alloc_transfer"));
        free_transfer                 = reinterpret_cast<fn_usb_free_transfer_t>(sym("libusb_free_transfer"));
        submit_transfer               = reinterpret_cast<fn_usb_submit_transfer_t>(sym("libusb_submit_transfer"));
        cancel_transfer               = reinterpret_cast<fn_usb_cancel_transfer_t>(sym("libusb_cancel_transfer"));
        handle_events_timeout_completed = reinterpret_cast<fn_usb_handle_events_timeout_t>(sym("libusb_handle_events_timeout_completed"));
        error_name                    = reinterpret_cast<fn_usb_error_name_t>(sym("libusb_error_name"));

        if (!init || !exit || !get_device_list || !free_device_list || !get_device_descriptor ||
            !open || !close || !claim_interface || !release_interface || !control_transfer ||
            !alloc_transfer || !free_transfer || !submit_transfer || !cancel_transfer ||
            !handle_events_timeout_completed) {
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

// 8M real float ring buffer (32 MB = 131 ms @ 64 MSPS, 262 ms @ 32 MSPS)
constexpr size_t kRealRingPow2 = 23;
constexpr size_t kRealRingSize = (1ULL << kRealRingPow2);
constexpr size_t kRealRingMask = kRealRingSize - 1;

constexpr int kQueueDepth = 16;
constexpr int kTransferBytes = 131072; // 65536 int16 samples (~1.02 ms @ 64 MSPS)

struct Rx888State {
    LibusbApi usb;
    std::mutex life_mtx;
    libusb_context* ctx = nullptr;
    libusb_device_handle* handle = nullptr;
    std::atomic<bool> active{false};
    std::atomic<bool> stopping{false};
    std::atomic<int> xfers_in_progress{0};
    std::thread event_thread;

    std::vector<libusb_transfer*> transfers;
    std::vector<std::vector<uint8_t>> xfer_bufs;

    bool randomizer = true;
    float sample_scale = 1.0f / 32768.0f;
    float base_att_db = 0.0f;
    uint32_t gpios = 0;

    // Lock-free real float ring buffer
    std::vector<float> ring;
    std::atomic<uint64_t> wr{0};
    std::atomic<uint64_t> rd{0};
    std::atomic<uint64_t> drops{0};
    std::mutex cv_mtx;
    std::condition_variable cv;
};

Rx888State g_rx888;

// Exact AD8370 VGA code formula from ka9q-radio rx888.c
int rx888_gain2val(float gain_db) {
    constexpr float kVernier = 0.055744f;
    constexpr float kPregain = 7.079458f;
    const int highgain = (gain_db < 0.0f) ? 0 : 1;
    if (gain_db > 34.0f) gain_db = 34.0f;
    if (gain_db < -11.0f) gain_db = -11.0f;
    const float voltage = std::pow(10.0f, gain_db / 20.0f);
    int g = static_cast<int>(std::lround(voltage / (kVernier * (1.0f + (kPregain - 1.0f) * highgain))));
    if (g > 127) g = 127;
    if (g <= 0) g = 1;
    return g | (highgain << 7);
}

int fx3_command_send(libusb_device_handle* h, Fx3Cmd cmd, uint32_t data) {
    int rc = g_rx888.usb.control_transfer(
        h, kUsbTypeVendor | kUsbEndpointOut, cmd, 0, 0,
        reinterpret_cast<unsigned char*>(&data), sizeof(data), 1000);
    return (rc < 0) ? rc : 0;
}

int fx3_argument_send(libusb_device_handle* h, Fx3Arg arg, uint16_t val) {
    uint8_t zero = 0;
    int rc = g_rx888.usb.control_transfer(
        h, kUsbTypeVendor | kUsbEndpointOut, FX3_SETARGFX3, val, arg,
        &zero, sizeof(zero), 1000);
    return (rc < 0) ? rc : 0;
}

std::string find_fx3_firmware(const char* custom_path) {
    auto exists = [](const std::string& p) -> bool {
        if (p.empty()) return false;
        FILE* f = fopen(p.c_str(), "rb");
        if (f) { fclose(f); return true; }
        return false;
    };

    if (custom_path && custom_path[0] && exists(custom_path)) return custom_path;
    const char* name = (custom_path && custom_path[0]) ? custom_path : "SDDC_FX3.img";
    if (exists(name)) return name;
    if (exists(std::string("config/") + name)) return std::string("config/") + name;

#ifdef _WIN32
    char exe_path[MAX_PATH] = {};
    DWORD len = GetModuleFileNameA(NULL, exe_path, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        std::string dir(exe_path, len);
        size_t slash = dir.find_last_of("\\/");
        if (slash != std::string::npos) {
            std::string base = dir.substr(0, slash + 1);
            if (exists(base + name)) return base + name;
            if (exists(base + "config\\" + name)) return base + "config\\" + name;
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
            if (exists(base + name)) return base + name;
            if (exists(base + "config/" + name)) return base + "config/" + name;
        }
    }
#endif
    return "";
}

// Upload Cypress FX3 RAM image (AN76405 format, same as ka9q-radio ezusb.c)
bool fx3_upload_ram_image(libusb_device_handle* h, const std::string& path) {
    FILE* fp = fopen(path.c_str(), "rb");
    if (!fp) {
        printf("rx888: cannot open FX3 firmware '%s'\n", path.c_str());
        return false;
    }

    uint8_t hdr[4] = {};
    if (fread(hdr, 1, 4, fp) != 4 || hdr[0] != 'C' || hdr[1] != 'Y' || hdr[3] != 0xB0) {
        printf("rx888: invalid Cypress FX3 image header in '%s'\n", path.c_str());
        fclose(fp);
        return false;
    }

    uint32_t checksum = 0;
    uint32_t entry_addr = 0;
    std::vector<uint32_t> words;
    uint8_t verify_buf[4096];

    for (;;) {
        uint32_t dlen_words = 0, daddr = 0;
        if (fread(&dlen_words, 4, 1, fp) != 1 || fread(&daddr, 4, 1, fp) != 1) {
            printf("rx888: truncated FX3 firmware '%s'\n", path.c_str());
            fclose(fp);
            return false;
        }
        if (dlen_words == 0) {
            entry_addr = daddr;
            break;
        }
        if (dlen_words > 262144) {
            printf("rx888: absurd FX3 section size %u\n", dlen_words);
            fclose(fp);
            return false;
        }
        words.resize(dlen_words);
        if (fread(words.data(), 4, dlen_words, fp) != dlen_words) {
            printf("rx888: failed reading FX3 section\n");
            fclose(fp);
            return false;
        }
        for (uint32_t w : words) checksum += w;

        uint32_t rem = dlen_words * 4;
        unsigned char* ptr = reinterpret_cast<unsigned char*>(words.data());
        uint32_t addr = daddr;
        while (rem > 0) {
            uint16_t chunk = static_cast<uint16_t>(std::min<uint32_t>(4096, rem));
            int wr = g_rx888.usb.control_transfer(
                h, kUsbEndpointOut | kUsbTypeVendor | kUsbRecipientDevice,
                kEzusbRwInternal, static_cast<uint16_t>(addr & 0xFFFF),
                static_cast<uint16_t>(addr >> 16), ptr, chunk, 1500);
            if (wr != chunk) {
                printf("rx888: FX3 firmware write failed at 0x%08x (rc=%d)\n", addr, wr);
                fclose(fp);
                return false;
            }
            int rd = g_rx888.usb.control_transfer(
                h, kUsbEndpointIn | kUsbTypeVendor | kUsbRecipientDevice,
                kEzusbRwInternal, static_cast<uint16_t>(addr & 0xFFFF),
                static_cast<uint16_t>(addr >> 16), verify_buf, chunk, 1500);
            if (rd != chunk || std::memcmp(ptr, verify_buf, chunk) != 0) {
                printf("rx888: FX3 firmware verify failed at 0x%08x\n", addr);
                fclose(fp);
                return false;
            }
            rem -= chunk;
            ptr += chunk;
            addr += chunk;
        }
    }

    uint32_t expected_csum = 0;
    if (fread(&expected_csum, 4, 1, fp) != 1 || expected_csum != checksum) {
        printf("rx888: FX3 firmware checksum mismatch (got 0x%08x, expected 0x%08x)\n", checksum, expected_csum);
        fclose(fp);
        return false;
    }
    fclose(fp);

    // Transfer execution to FX3 entry point (device immediately disconnects & re-enumerates as 04b4:00f1)
    g_rx888.usb.control_transfer(
        h, kUsbEndpointOut | kUsbTypeVendor | kUsbRecipientDevice,
        kEzusbRwInternal, static_cast<uint16_t>(entry_addr & 0xFFFF),
        static_cast<uint16_t>(entry_addr >> 16), nullptr, 0, 1500);
    return true;
}

bool load_unloaded_rx888_if_present(libusb_context* ctx, const char* custom_fw) {
    libusb_device** list = nullptr;
    ptrdiff_t cnt = g_rx888.usb.get_device_list(ctx, &list);
    if (cnt <= 0 || !list) return false;

    bool loaded_any = false;
    for (ptrdiff_t i = 0; i < cnt; i++) {
        UsbDeviceDescriptor desc{};
        if (g_rx888.usb.get_device_descriptor(list[i], &desc) != 0) continue;
        if (desc.idVendor != kFx3Vid || desc.idProduct != kFx3BootPid) continue;

        std::string fw = find_fx3_firmware(custom_fw);
        if (fw.empty()) {
            printf("rx888: found unloaded RX-888 FX3 (04b4:00f3), but SDDC_FX3.img not found!\n");
            fflush(stdout);
            continue;
        }

        libusb_device_handle* h = nullptr;
        int rc = g_rx888.usb.open(list[i], &h);
        if (rc != 0 || !h) {
#ifdef _WIN32
            printf("rx888: found bootloader 04b4:00f3, but libusb_open failed (rc=%d; install WinUSB via Zadig)\n", rc);
#else
            printf("rx888: found bootloader 04b4:00f3, but libusb_open failed (rc=%d; install 99-opensdr.rules udev rules)\n", rc);
#endif
            fflush(stdout);
            continue;
        }
        printf("rx888: uploading FX3 firmware '%s' to 04b4:00f3...\n", fw.c_str());
        fflush(stdout);
        if (fx3_upload_ram_image(h, fw)) {
            loaded_any = true;
            printf("rx888: FX3 firmware uploaded, waiting for USB re-enumeration (04b4:00f1)...\n");
            fflush(stdout);
        }
        g_rx888.usb.close(h);
    }

    g_rx888.usb.free_device_list(list, 1);
    return loaded_any;
}

void rx888_usb_cb(libusb_transfer* xfer) {
    g_rx888.xfers_in_progress.fetch_sub(1, std::memory_order_relaxed);
    if (!xfer) return;

    if (xfer->status == USB_XFER_NO_DEVICE) {
        printf("rx888: USB device disconnected\n");
        fflush(stdout);
        g_rx888.active.store(false, std::memory_order_release);
        g_rx888.cv.notify_all();
        return;
    }

    const bool running = g_rx888.active.load(std::memory_order_acquire) &&
                         !g_rx888.stopping.load(std::memory_order_relaxed);

    if (xfer->status == USB_XFER_COMPLETED && xfer->actual_length >= 2) {
        const int nsamps = xfer->actual_length / 2;
        const int expected_samps = xfer->length / 2;
        const int16_t* src = reinterpret_cast<const int16_t*>(xfer->buffer);

        const uint64_t r = g_rx888.rd.load(std::memory_order_acquire);
        uint64_t w = g_rx888.wr.load(std::memory_order_relaxed);
        const uint64_t avail = w - r;
        if (avail + static_cast<uint64_t>(expected_samps) >= kRealRingSize - 4096) {
            g_rx888.drops.fetch_add(static_cast<uint64_t>(nsamps), std::memory_order_relaxed);
        } else {
            float* ring = g_rx888.ring.data();
            const float sc = g_rx888.sample_scale;
            if (g_rx888.randomizer) {
                for (int i = 0; i < nsamps; i++) {
                    int16_t x = src[i];
                    x ^= static_cast<int16_t>(-(x & 1) & ~1);
                    ring[(w + static_cast<uint64_t>(i)) & kRealRingMask] = static_cast<float>(x) * sc;
                }
            } else {
                for (int i = 0; i < nsamps; i++) {
                    ring[(w + static_cast<uint64_t>(i)) & kRealRingMask] = static_cast<float>(src[i]) * sc;
                }
            }
            // Zero-fill any short USB transfer remainder to keep exact sample pacing
            for (int i = nsamps; i < expected_samps; i++) {
                ring[(w + static_cast<uint64_t>(i)) & kRealRingMask] = 0.0f;
            }
            if (nsamps < expected_samps) {
                g_rx888.drops.fetch_add(static_cast<uint64_t>(expected_samps - nsamps), std::memory_order_relaxed);
            }
            g_rx888.wr.store(w + static_cast<uint64_t>(expected_samps), std::memory_order_release);
            g_rx888.cv.notify_one();
        }
    } else if (xfer->status != USB_XFER_CANCELLED && running) {
        g_rx888.drops.fetch_add(static_cast<uint64_t>(xfer->length / 2), std::memory_order_relaxed);
    }

    if (running) {
        if (g_rx888.usb.submit_transfer(xfer) == 0) {
            g_rx888.xfers_in_progress.fetch_add(1, std::memory_order_relaxed);
        }
    }
}

} // namespace

bool rx888_bridge_start(const Rx888Config& cfg, double* out_actual_sr_hz)
{
    std::lock_guard<std::mutex> lk(g_rx888.life_mtx);
    if (g_rx888.active.load()) return true;

    if (!g_rx888.usb.load()) {
        printf("rx888: libusb-1.0 not found (skipping RX-888 MkII)\n");
        fflush(stdout);
        return false;
    }

    libusb_context* ctx = nullptr;
    if (g_rx888.usb.init(&ctx) != 0 || !ctx) {
        printf("rx888: libusb_init failed\n");
        return false;
    }

    // 1. If device is in FX3 bootloader mode (04b4:00f3), upload SDDC_FX3.img first
    bool uploaded = load_unloaded_rx888_if_present(ctx, cfg.firmware);

    // 2. Find loaded RX-888 (04b4:00f1) — poll briefly if we just uploaded firmware
    libusb_device_handle* handle = nullptr;
    std::string found_serial;
    int found_speed = 0;
    const int max_tries = uploaded ? 25 : 1; // up to 5s after upload
    for (int attempt = 0; attempt < max_tries && !handle; attempt++) {
        if (attempt > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        libusb_device** list = nullptr;
        ptrdiff_t cnt = g_rx888.usb.get_device_list(ctx, &list);
        if (cnt <= 0 || !list) continue;

        for (ptrdiff_t i = 0; i < cnt; i++) {
            UsbDeviceDescriptor desc{};
            if (g_rx888.usb.get_device_descriptor(list[i], &desc) != 0) continue;
            if (desc.idVendor != kFx3Vid || desc.idProduct != kFx3LoadedPid) continue;

            libusb_device_handle* h = nullptr;
            if (g_rx888.usb.open(list[i], &h) != 0 || !h) continue;

            char ser[128] = {};
            if (desc.iSerialNumber && g_rx888.usb.get_string_desc_ascii) {
                g_rx888.usb.get_string_desc_ascii(h, desc.iSerialNumber, reinterpret_cast<unsigned char*>(ser), sizeof(ser) - 1);
            }
            if (cfg.serial && cfg.serial[0] && strcasecmp(cfg.serial, ser) != 0) {
                g_rx888.usb.close(h);
                continue;
            }
            found_serial = ser;
            found_speed = g_rx888.usb.get_device_speed ? g_rx888.usb.get_device_speed(list[i]) : 0;
            handle = h;
            break;
        }
        g_rx888.usb.free_device_list(list, 1);
    }

    if (!handle) {
        g_rx888.usb.exit(ctx);
        return false;
    }

    if (found_speed > 0 && found_speed < 4) {
        printf("rx888: WARNING — USB speed=%d (< SuperSpeed USB 3.0); plug into a blue USB 3.0 port!\n", found_speed);
    }

    // Stop any previous stream, detach kernel driver on Linux, claim interface 0
    fx3_command_send(handle, FX3_STOPFX3, 0);
    if (g_rx888.usb.kernel_driver_active && g_rx888.usb.detach_kernel_driver) {
        if (g_rx888.usb.kernel_driver_active(handle, 0) == 1) {
            g_rx888.usb.detach_kernel_driver(handle, 0);
        }
    }
    if (g_rx888.usb.claim_interface(handle, 0) != 0) {
        printf("rx888: failed to claim USB interface 0\n");
        g_rx888.usb.close(handle);
        g_rx888.usb.exit(ctx);
        return false;
    }

    // Query firmware identity
    uint8_t info[4] = {};
    int iret = g_rx888.usb.control_transfer(
        handle, kUsbTypeVendor | kUsbEndpointIn, FX3_TESTFX3, 0, 0, info, sizeof(info), 1000);
    if (iret == 4) {
        printf("rx888: hardware 0x%02x, firmware %u.%u, serial=%s\n",
               info[0], info[1], info[2], found_serial.empty() ? "-" : found_serial.c_str());
    }

    // Configure HF direct-sampling GPIOs (clear VHF_EN)
    uint32_t gpios = 0;
    if (cfg.dither) gpios |= FX3_GPIO_DITH;
    if (cfg.randomizer) gpios |= FX3_GPIO_RANDO;
    if (cfg.bias_hf) gpios |= FX3_GPIO_BIAS_HF;
    if (cfg.pga) gpios |= FX3_GPIO_PGA_EN;
    g_rx888.gpios = gpios;
    fx3_command_send(handle, FX3_GPIOFX3, gpios);

    // Clamp & program ADC sample rate (16M .. 64.8M Hz recommended)
    double req_sr = cfg.req_sr_hz;
    if (req_sr < 1000000.0) req_sr = 32000000.0;
    if (req_sr > 130000000.0) req_sr = 64000000.0;
    uint32_t adc_hz = static_cast<uint32_t>(std::llround(req_sr));
    if (fx3_command_send(handle, FX3_STARTADC, adc_hz) != 0) {
        printf("rx888: STARTADC(%u Hz) failed\n", adc_hz);
        g_rx888.usb.release_interface(handle, 0);
        g_rx888.usb.close(handle);
        g_rx888.usb.exit(ctx);
        return false;
    }

    // Program DAT-31 RF attenuator (0..31.5 dB -> 0..63) & AD8370 VGA gain (-11..+34 dB)
    float att = std::max(0.0f, std::min(31.5f, cfg.att_db));
    int att_code = static_cast<int>(std::lround(att * 2.0f));
    fx3_argument_send(handle, FX3_ARG_DAT31_ATT, static_cast<uint16_t>(att_code));

    int vga_code = rx888_gain2val(cfg.vga_gain_db);
    fx3_argument_send(handle, FX3_ARG_AD8340_VGA, static_cast<uint16_t>(vga_code));

    g_rx888.ctx = ctx;
    g_rx888.handle = handle;
    g_rx888.randomizer = cfg.randomizer;
    g_rx888.sample_scale = cfg.gain_lin * (1.0f / 32768.0f);
    g_rx888.base_att_db = att;
    g_rx888.ring.assign(kRealRingSize, 0.0f);
    g_rx888.wr.store(0);
    g_rx888.rd.store(0);
    g_rx888.drops.store(0);
    g_rx888.xfers_in_progress.store(0);
    g_rx888.stopping.store(false);
    g_rx888.active.store(true);

    // Allocate & submit async Bulk IN transfers on EP 0x81
    g_rx888.transfers.assign(kQueueDepth, nullptr);
    g_rx888.xfer_bufs.resize(kQueueDepth);
    int submitted = 0;
    for (int i = 0; i < kQueueDepth; i++) {
        g_rx888.xfer_bufs[i].resize(kTransferBytes);
        libusb_transfer* xfer = g_rx888.usb.alloc_transfer(0);
        if (!xfer) continue;
        xfer->dev_handle      = handle;
        xfer->flags           = 0;
        xfer->endpoint        = kFx3EpIn;
        xfer->type            = kUsbTransferBulk;
        xfer->timeout         = 1000;
        xfer->length          = kTransferBytes;
        xfer->callback        = rx888_usb_cb;
        xfer->user_data       = nullptr;
        xfer->buffer          = g_rx888.xfer_bufs[i].data();
        xfer->num_iso_packets = 0;
        g_rx888.transfers[i]  = xfer;

        if (g_rx888.usb.submit_transfer(xfer) == 0) {
            g_rx888.xfers_in_progress.fetch_add(1, std::memory_order_relaxed);
            submitted++;
        }
    }

    if (submitted == 0) {
        printf("rx888: failed to submit any USB bulk transfers\n");
        g_rx888.active.store(false);
        for (auto* x : g_rx888.transfers) if (x) g_rx888.usb.free_transfer(x);
        g_rx888.transfers.clear();
        g_rx888.usb.release_interface(handle, 0);
        g_rx888.usb.close(handle);
        g_rx888.usb.exit(ctx);
        g_rx888.handle = nullptr;
        g_rx888.ctx = nullptr;
        return false;
    }

    // Start FX3 GPIF II DMA stream!
    fx3_command_send(handle, FX3_STARTFX3, 0);

    g_rx888.event_thread = std::thread([]() {
        while (g_rx888.active.load(std::memory_order_acquire) ||
               g_rx888.xfers_in_progress.load(std::memory_order_relaxed) > 0) {
            struct timeval tv{};
            tv.tv_sec = 0;
            tv.tv_usec = 100000; // 100 ms
            int rc = g_rx888.usb.handle_events_timeout_completed(g_rx888.ctx, &tv, nullptr);
            if (rc < 0 && g_rx888.stopping.load()) break;
        }
    });

    if (out_actual_sr_hz) *out_actual_sr_hz = static_cast<double>(adc_hz);

    printf("rx888: streaming HF direct ADC | SR=%.3f MSPS (0..%.2f MHz) | ATT=%.1f dB | VGA=%.1f dB | PGA=%d | dith=%d | rand=%d | biasHF=%d\n",
           adc_hz / 1e6, adc_hz / 2e6, att, cfg.vga_gain_db,
           cfg.pga ? 1 : 0, cfg.dither ? 1 : 0, cfg.randomizer ? 1 : 0, cfg.bias_hf ? 1 : 0);
    fflush(stdout);
    return true;
}

void rx888_bridge_stop()
{
    std::lock_guard<std::mutex> lk(g_rx888.life_mtx);
    if (!g_rx888.handle && !g_rx888.event_thread.joinable()) return;

    g_rx888.stopping.store(true);
    g_rx888.active.store(false);
    g_rx888.cv.notify_all();

    if (g_rx888.handle) {
        fx3_command_send(g_rx888.handle, FX3_STOPFX3, 0);
    }
    for (auto* x : g_rx888.transfers) {
        if (x) g_rx888.usb.cancel_transfer(x);
    }
    if (g_rx888.event_thread.joinable()) {
        try { g_rx888.event_thread.join(); } catch (...) {}
    }
    for (auto* x : g_rx888.transfers) {
        if (x) g_rx888.usb.free_transfer(x);
    }
    g_rx888.transfers.clear();
    g_rx888.xfer_bufs.clear();

    if (g_rx888.handle) {
        g_rx888.usb.release_interface(g_rx888.handle, 0);
        g_rx888.usb.close(g_rx888.handle);
        g_rx888.handle = nullptr;
    }
    if (g_rx888.ctx) {
        g_rx888.usb.exit(g_rx888.ctx);
        g_rx888.ctx = nullptr;
    }
}

bool rx888_bridge_is_active()
{
    return g_rx888.active.load(std::memory_order_acquire);
}

uint64_t rx888_bridge_drops()
{
    return g_rx888.drops.load(std::memory_order_relaxed);
}

bool rx888_bridge_read_real(float* dst, int count, int timeout_ms)
{
    if (!dst || count <= 0) return false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    int copied = 0;

    while (copied < count) {
        const uint64_t w = g_rx888.wr.load(std::memory_order_acquire);
        uint64_t r = g_rx888.rd.load(std::memory_order_relaxed);
        const uint64_t avail = w - r;
        if (avail > 0) {
            const int take = std::min<int>(count - copied, static_cast<int>(avail));
            const float* ring = g_rx888.ring.data();
            for (int i = 0; i < take; i++) {
                dst[copied + i] = ring[(r + static_cast<uint64_t>(i)) & kRealRingMask];
            }
            g_rx888.rd.store(r + static_cast<uint64_t>(take), std::memory_order_release);
            copied += take;
            continue;
        }
        if (!g_rx888.active.load(std::memory_order_acquire)) return false;

        std::unique_lock<std::mutex> lk(g_rx888.cv_mtx);
        if (g_rx888.cv.wait_until(lk, deadline) == std::cv_status::timeout) {
            if (g_rx888.wr.load(std::memory_order_acquire) == g_rx888.rd.load(std::memory_order_relaxed)) {
                return false;
            }
        }
    }
    return true;
}

void rx888_bridge_set_attn(float attn_dB)
{
    std::lock_guard<std::mutex> lk(g_rx888.life_mtx);
    if (!g_rx888.active.load() || !g_rx888.handle) return;
    float total = std::max(0.0f, std::min(31.5f, g_rx888.base_att_db + attn_dB));
    int code = static_cast<int>(std::lround(total * 2.0f));
    fx3_argument_send(g_rx888.handle, FX3_ARG_DAT31_ATT, static_cast<uint16_t>(code));
}
