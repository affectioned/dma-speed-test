#!/usr/bin/env bash
# Abbey DMA Test - Linux build script (Debian / Ubuntu)
set -euo pipefail

cd "$(dirname "$0")"

# Required packages on Debian/Ubuntu:
#   sudo apt update
#   sudo apt install -y build-essential cmake pkg-config \
#                       libglfw3-dev libgl1-mesa-dev libusb-1.0-0
#
# libleechcore.so requires libusb-1.0 at runtime for the FT601 USB3 chip.

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"

# Make the built binary executable from the repo root, with .so files alongside.
cp -f build/abbey-dma-test ./abbey-dma-test
cp -f build/leechcore.so ./leechcore.so 2>/dev/null || true
cp -f build/leechcore_ft601_driver_linux.so ./leechcore_ft601_driver_linux.so 2>/dev/null || true

echo
echo "Build OK. Run with:  ./abbey-dma-test"
echo "  - The FPGA USB device needs to be accessible (udev rule or run as root)."
echo "  - Log file is written to abbey-dma-test.log next to the binary."
