# DMA Speed Test

> [!IMPORTANT]
> **This project is archived and no longer maintained.**
> It has been replaced by **[DMA Doctor](https://github.com/affectioned/dma-doctor)**: a single-file,
> cross-platform (Windows + Linux) tester that also pinpoints *why* a card fails
> (USB, driver, firmware, PCIe link, IOMMU) and runs latency / throughput / stress tests.

A cross-platform throughput tester for FPGA-based DMA devices
(FT601 USB3, via [MemProcFS](https://github.com/ufrisk/MemProcFS) /
[LeechCore](https://github.com/ufrisk/LeechCore)). Built with C++17,
Dear ImGui, GLFW, and OpenGL3.

<img width="1918" height="1077" alt="image" src="https://github.com/user-attachments/assets/88b634e2-0ae4-419b-94c9-3f5df0d4517c" />


Source-only repository — **no binaries are committed**. Releases are
produced by GitHub Actions directly from the tagged commit, so anyone
can verify the provenance of a download.

> ## Disclaimer — Educational Use Only
>
> This project is provided **strictly for educational and research
> purposes**. It exists to help users diagnose throughput problems
> with legitimately-owned hardware (PCIe FPGA cards, USB3 cables,
> motherboard slots) and to learn how DMA / scatter-gather memory
> reads are performed via the MemProcFS / LeechCore APIs.
>
> Direct Memory Access against a system you do not own, or that you
> are not authorized to test, may be illegal in your jurisdiction.
> Using this tool to gain an unfair advantage in any online game or
> service is prohibited by the terms of service of essentially every
> game publisher. **You are solely responsible for how you use it.**
>
> The authors and contributors accept no liability for misuse,
> hardware damage, voided warranties, account bans, or any other
> consequence. No warranty of any kind is provided.

---

## Contents

- [What it does](#what-it-does)
- [Quick start](#quick-start)
- [Build from source](#build-from-source)
- [Using the app](#using-the-app)
  - [Connecting](#connecting)
  - [Device auto-detect](#device-auto-detect)
  - [Test modes](#test-modes)
  - [Reading the results](#reading-the-results)
- [Logging and diagnostics](#logging-and-diagnostics)
- [Update check](#update-check)
- [Pinned dependency](#pinned-dependency)
- [Project layout](#project-layout)
- [License](#license)

---

## What it does

Drives a connected PCILeech-class FPGA over USB3 (FT601) and measures
sustained read throughput, then judges the result against the rated
speed of your specific board. Two measurement modes are available:

- **Scatter** — random 4 KiB pages via `LcReadScatter`, for small-page
  / random-access throughput. The default.
- **Large block** — one big contiguous `LcRead` per call, directly
  comparable to Lone's DMA Test Tool throughput number.

Live MB/s, peak / average / min, drop-out count, a rolling history
plot, and per-test summary lines in `dma-speed-test.log`.

---

## Quick start

Grab the latest archive from the
[**Releases**](../../releases) page:

| Platform     | Archive                                |
| ------------ | -------------------------------------- |
| Windows x64  | `dma-speed-test-windows-x64.zip`       |
| Linux x64    | `dma-speed-test-linux-x64.tar.gz`      |

Each archive contains the executable plus the MemProcFS runtime libs
it needs. Extract and run `dma-speed-test` / `dma-speed-test.exe`.

Builds are produced by [GitHub Actions](.github/workflows/build.yml)
on the tagged commit — you can trace each release back to the exact
source it was built from.

---

## Build from source

### Windows

Requirements:

- Visual Studio 2022 with the **Desktop development with C++** workload
- CMake 3.18 or newer (bundled with VS, or from <https://cmake.org>)

```bat
build.bat
```

`build.bat` is a thin wrapper around CMake — it configures, builds,
and copies `dma-speed-test.exe` into the repo root. MemProcFS is
downloaded automatically at configure time.

### Debian / Ubuntu

Install dependencies (most are preinstalled on every recent
Debian/Ubuntu — typically only `libglfw3-dev` is actually missing):

```bash
sudo apt update
sudo apt install -y build-essential cmake pkg-config libglfw3-dev curl
```

`libgl1-mesa-dev` is pulled in transitively by `libglfw3-dev`.
`libusb-1.0-0` is required at runtime by the MemProcFS FT601 driver
and ships with every Desktop install.

Build:

```bash
./build.sh
```

Grant FPGA USB device access (otherwise `LcCreate` fails with
permission errors). Either run with `sudo`, or add a udev rule for
the FT601 (VID:PID `0403:601F`):

```bash
echo 'SUBSYSTEM=="usb", ATTR{idVendor}=="0403", ATTR{idProduct}=="601f", MODE="0666"' \
    | sudo tee /etc/udev/rules.d/60-ftdi-ft601.rules
sudo udevadm control --reload && sudo udevadm trigger
```

---

## Using the app

### Connecting

Click **Connect to FPGA**. On success the connection panel shows:

- PCIe bus/device/function address
- FPGA ID (the LeechCore performance-profile index)
- Firmware major.minor
- Max RX/TX TLP size
- Active algorithm (`tiny` / `default`, `sync` / `async`)

If the link doesn't come up, see [Logging and diagnostics](#logging-and-diagnostics).

### Device auto-detect

Once connected, the FPGA ID is mapped to a known LeechCore profile
and the rated MB/s for that board is filled in automatically. Some
profiles are shared across several physical boards (e.g. `ScreamerM2`
also matches CaptainDMA M2 and LeetDMA) — the UI surfaces the
canonical profile name plus a note listing the common aliases.

If auto-detect picks the wrong board (or the FPGA ID is unknown),
tick **Manual override** and choose from the dropdown:

| Device              | Connection     | Rated MB/s | PCIe            |
| ------------------- | -------------- | ---------: | --------------- |
| ZDMA                | Thunderbolt 3  |       1000 | gen2 x4         |
| GBOX                | Thunderbolt 3  |        220 | gen2 x1–x4      |
| CaptainDMA M2 100T  | USB-C          |        220 | gen2 x1         |
| CaptainDMA 100T     | USB-C          |        220 | gen2 x1         |
| CaptainDMA 75T      | USB-C          |        200 | gen2 x1         |
| Enigma X1           | USB-C          |        200 | gen2 x1         |
| CaptainDMA M2       | USB-C          |        190 | gen2 x1–x4      |
| CaptainDMA 4.1th    | USB-C          |        190 | gen2 x1         |
| LeetDMA             | USB-C          |        190 | gen2 x1         |
| AC701/FT601         | USB3           |        190 | gen2 x4         |
| Custom…             | —              |   user-set | —               |

### Test modes

| Mode            | API call          | What it measures                                                |
| --------------- | ----------------- | --------------------------------------------------------------- |
| **Scatter**     | `LcReadScatter`   | N × 4 KiB pages per call — random small-page throughput.        |
| **Large block** | `LcRead`          | One contiguous buffer per call — burst throughput (Lone-style). |

Knobs:

- **Duration (s)** — 5 to 600.
- **Pages / batch** (scatter) — 1 to 4096, default 1024 (= 4 MiB / call).
- **Block size (KiB)** (large block) — 4 to 65536, default 16 MiB.
- **Drop-out threshold (% of expected)** — a window below this counts
  as a drop-out. Defaults to 60% so per-board tuning is one slider,
  not two MB/s numbers.
- **Randomize physical addresses** — pick fresh random offsets within
  the configured window each call (on by default).
- **Base phys addr / Range (bytes)** — physical-address window to
  read from. Defaults to `0x10000`+1 GiB.

### Reading the results

The current MB/s number is colored by verdict bucket (percentage of
the selected device's rated MB/s):

| % of rated   | Verdict | What it means                                            |
| ------------ | ------- | -------------------------------------------------------- |
| `≥100%`      | GREAT   | At or above spec.                                        |
| `≥85%`       | GOOD    | Within normal tolerance.                                 |
| `≥60%`       | OK      | Degraded — usable, worth investigating.                  |
| `<60%`       | BAD     | Replace USB cable, try a different USB3 port or slot.    |

The stats grid shows average, peak, min, drop-out count, total data
read, pages OK / failed. Below it, a rolling MB/s history plot
scales to ~120% of the rated speed so the rated line sits at roughly
the visual 85% mark.

---

## Logging and diagnostics

A log file `dma-speed-test.log` is written next to the binary with
UTC-stamped lines for every connect, session start, and per-test
summary. The file is capped at **32 MiB** and rotated to `.1` when
it fills.

### Verbose firmware logging

LeechCore's per-TLP printf trace (`PRINTF_VVV`, `CORE_VERBOSE_EXTRA`)
is **off by default** because it can write megabytes per second to
the log and noticeably skew throughput numbers. Toggle **Verbose
firmware logging** in the connection panel to enable it, then
reconnect. A warning banner appears while it's on.

When enabled, LeechCore's own output (`DEVICE: FPGA: …`, init errors,
per-read TLP failures, etc.) is routed into the in-app **Log** panel
and the log file with an `[LC]` prefix — useful when firmware fails
to bring up the link, mis-reports its FPGA ID, or returns garbled
TLPs.

### Run Diagnostics

Once connected, the **Run Diagnostics** button (next to **Disconnect**)
does a one-shot dump into the log:

- every readable `LC_OPT_CORE_*` / `LC_OPT_FPGA_*` option (max RX/TX
  size, probe delays, retry-on-error, ALGO_TINY / ALGO_SYNC, FPGA ID,
  firmware version, …),
- PCIe config-space header (vendor / device / command / status, decoded
  mem-enable & bus-master bits) plus a hex dump of the first 64 bytes,
- sample `LcRead` calls at five low physical addresses with OK / FAILED
  and the first 8 bytes of each,
- LeechCore call statistics (number of calls, total time, average µs
  per `LcRead` / `LcReadScatter` / `LcWrite` / …).

Useful when a board enumerates and the link is up but reads come back
zeroed or intermittent.

---

## Update check

On startup the app makes **one HTTPS request** to the public GitHub
Releases API for this repository:

```
GET https://api.github.com/repos/affectioned/dma-speed-test/releases/latest
```

The response's `tag_name` is compared against the version embedded at
build time. If a newer release exists, a banner appears in the GUI with
an **Open release page** button. That's it — the app does **not**:

- download or install the new release automatically,
- send any telemetry, identifiers, or test data,
- track repeat visits.

The only thing GitHub sees is the request itself (your IP and a
`User-Agent` of `dma-speed-test/<version>`). The request is made on a
background thread, so the GUI never blocks on it; if the network is
unreachable or `curl` isn't installed the check fails silently. Local
builds without a tag (version reported as `dev` or a commit hash) skip
the comparison entirely and never show the banner.

Maintainers / forkers — redirect the check to a different repo at
build time:

```bash
cmake -S . -B build -DDMA_SPEED_TEST_REPO=your-org/your-fork
```

---

## Pinned dependency

MemProcFS **v5.17** (vmm 5.17.8). Override the version at configure time:

```bash
cmake -S . -B build \
  -DMEMPROCFS_VERSION=5.17 \
  -DMEMPROCFS_LINUX_BUILD=5.17.8 \
  -DMEMPROCFS_LINUX_DATE=20260611
```

---

## Project layout

```
src/
  main.cpp                 GLFW + OpenGL3 entry point
  dma.{h,cpp}              LeechCore wrapper + benchmark thread + FPGA-ID detect
  gui.{h,cpp}              Dear ImGui interface
  updater.{h,cpp}          background GitHub release check
third_party/imgui/         vendored Dear ImGui (1.91.5)
CMakeLists.txt             cross-platform build; downloads MemProcFS
.github/workflows/build.yml  CI: builds both platforms, publishes release on tag
build.bat / build.sh       convenience wrappers around CMake
```

---

## License

This project's own source code is provided under the MIT License.
Bundled / fetched dependencies are governed by their own licenses
([MemProcFS](https://github.com/ufrisk/MemProcFS/blob/master/LICENSE),
[Dear ImGui](https://github.com/ocornut/imgui/blob/master/LICENSE.txt),
[GLFW](https://github.com/glfw/glfw/blob/master/LICENSE.md)).
