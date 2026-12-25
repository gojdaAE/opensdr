#!/usr/bin/env bash
set -euo pipefail

echo "============================================================"
echo "  OpenSDR — Linux Dependencies Installer (Debian / Ubuntu)"
echo "============================================================"

if ! command -v apt-get >/dev/null 2>&1; then
    echo "This helper targets Debian / Ubuntu / Raspberry Pi OS (apt)."
    echo "On other distros, install: gcc/g++, cmake, pkg-config, perl, fftw3f, zlib, fdk-aac, libcurl, openssl, libconfig++, sqlite3, libgps, libunwind, libusb-1.0, rtl-sdr."
    exit 1
fi

sudo apt-get update
sudo apt-get install -y \
    build-essential \
    cmake \
    pkg-config \
    perl \
    libfftw3-dev \
    zlib1g-dev \
    libfdk-aac-dev \
    libcurl4-openssl-dev \
    libssl-dev \
    libconfig++-dev \
    libsqlite3-dev \
    libusb-1.0-0 \
    librtlsdr0

echo ""
echo "[OK] Dependencies installed!"
echo "Notes:"
echo "  - RX-888 MkII: works out of the box via libusb-1.0 + bundled SDDC_FX3.img."
echo "  - RTL-SDR:     works out of the box via librtlsdr0 (blacklist dvb_usb_rtl28xxu if needed)."
echo "  - SDRplay:     install official SDRplay API v3 Linux installer from sdrplay.com/downloads/"
echo "                 BEFORE running linux/build_linux.sh to enable native SDRplay support."
echo "  - udev rules:  sudo cp linux/99-opensdr.rules /etc/udev/rules.d/ && sudo udevadm control --reload-rules && sudo udevadm trigger"
