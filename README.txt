Abbey DMA Test
==============

Run this tool from your RADAR (2nd) PC. Cross-platform (Windows + Debian/Ubuntu).

----------------------------------------------------------------------
Windows
----------------------------------------------------------------------
1. (Optional) Install the VC 2015-2022 Redist x64 Package:
     https://aka.ms/vs/17/release/vc_redist.x64.exe

2. To run:    abbey-dma-test.exe

3. To rebuild from source:
     - Install Visual Studio 2022 with "Desktop development with C++"
     - Run: build.bat

----------------------------------------------------------------------
Debian / Ubuntu
----------------------------------------------------------------------
1. Install dependencies:
     sudo apt update
     sudo apt install -y build-essential cmake pkg-config \
                         libglfw3-dev libgl1-mesa-dev libusb-1.0-0

2. Build:
     ./build.sh

3. Grant access to the FPGA USB device. Either:
     a) Run as root:  sudo ./abbey-dma-test
     b) Add a udev rule for the FT601 (VID:PID 0403:601F). Example:
          echo 'SUBSYSTEM=="usb", ATTR{idVendor}=="0403", ATTR{idProduct}=="601f", MODE="0666"' \
              | sudo tee /etc/udev/rules.d/60-ftdi-ft601.rules
          sudo udevadm control --reload && sudo udevadm trigger

----------------------------------------------------------------------
Usage
----------------------------------------------------------------------
- Click "Connect to FPGA" to open the device.
- Configure duration / pages-per-batch / drop-out threshold.
- Click "Start Test" to begin.

A log file 'abbey-dma-test.log' is written next to the binary with
every connection, session, and per-test summary line (UTC timestamps).

Speed reference
---------------
   < 60 MB/s : BAD   - check USB cable / USB3 port / PCIe slot.
  >= 100     : GOOD
  >= 150     : GREAT

Built against MemProcFS v5.17 (vmm 5.17.8, leechcore matching).
