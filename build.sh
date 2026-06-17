#!/usr/bin/env bash
# DMA Speed Test - Linux build script (Debian / Ubuntu)
set -euo pipefail

cd "$(dirname "$0")"

# Required packages on Debian/Ubuntu:
#   sudo apt update
#   sudo apt install -y build-essential cmake pkg-config libglfw3-dev curl
#
# (libgl1-mesa-dev is pulled in transitively by libglfw3-dev. libusb-1.0
# is required at *runtime* by libleechcore.so for the FT601 USB3 chip
# and is preinstalled on every Debian/Ubuntu Desktop install.)

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"

# Make the built binary executable from the repo root, with .so files alongside.
cp -f build/dma-speed-test ./dma-speed-test
cp -f build/leechcore.so ./leechcore.so 2>/dev/null || true
cp -f build/leechcore_ft601_driver_linux.so ./leechcore_ft601_driver_linux.so 2>/dev/null || true

echo
echo "Build OK. Run with:  ./dma-speed-test"
echo "  - The FPGA USB device needs to be accessible (udev rule or run as root)."
echo "  - Log file is written to dma-speed-test.log next to the binary."
