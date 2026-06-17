Abbey DMA Test
==============

Cross-platform DMA speed test for FPGA devices (FT601 USB3).
Source-only repo: no binaries are checked in. Every build is
either reproducible locally from source, or fetched as a
GitHub Actions-built release artifact.

----------------------------------------------------------------------
Get a pre-built binary
----------------------------------------------------------------------
Download the latest release from the project's GitHub Releases page.
Each release is built by GitHub Actions directly from the tagged
commit, so the provenance is verifiable.

Archives:
  abbey-dma-test-windows-x64.zip      (Windows, x64)
  abbey-dma-test-linux-x64.tar.gz     (Linux, x64)

Extract and run abbey-dma-test(.exe).

----------------------------------------------------------------------
Build from source - Windows
----------------------------------------------------------------------
Requirements:
  - Visual Studio 2022 with "Desktop development with C++"
  - CMake 3.18+

Then:
  build.bat

(MemProcFS is downloaded automatically by CMake at configure time.)

----------------------------------------------------------------------
Build from source - Debian / Ubuntu
----------------------------------------------------------------------
Requirements (apt):
  sudo apt update
  sudo apt install -y build-essential cmake pkg-config \
                      libglfw3-dev libgl1-mesa-dev libusb-1.0-0

Then:
  ./build.sh

Grant FPGA USB device access. Either run with sudo, or add a udev
rule for the FT601 (VID:PID 0403:601F):
  echo 'SUBSYSTEM=="usb", ATTR{idVendor}=="0403", ATTR{idProduct}=="601f", MODE="0666"' \
      | sudo tee /etc/udev/rules.d/60-ftdi-ft601.rules
  sudo udevadm control --reload && sudo udevadm trigger

----------------------------------------------------------------------
Usage
----------------------------------------------------------------------
- Click "Connect to FPGA" to open the device.
- Configure duration / pages-per-batch / drop-out threshold.
- Click "Start Test" to begin.

A log file 'abbey-dma-test.log' is written next to the binary, with
UTC timestamps for every connect, session start, and per-test summary.

Speed reference
---------------
   < 60 MB/s : BAD   - check USB cable / USB3 port / PCIe slot.
  >= 100     : GOOD
  >= 150     : GREAT

Pinned dependency
-----------------
MemProcFS v5.17 (vmm 5.17.8). Override the version by passing
  -DMEMPROCFS_VERSION=... -DMEMPROCFS_LINUX_BUILD=... -DMEMPROCFS_LINUX_DATE=...
to cmake at configure time.
