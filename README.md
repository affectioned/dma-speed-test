# DMA Speed Test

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

## Get a pre-built binary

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

## Usage

1. Click **Connect to FPGA** to open the device.
2. Set duration, pages per batch, and the drop-out threshold.
3. Click **Start Test**.

A log file `dma-speed-test.log` is written next to the binary with
UTC-stamped lines for every connect, session start, and per-test
summary.

### Debugging faulty firmware

LeechCore's own verbose output (`DEVICE: FPGA: …`, `FPGA: TINY PCIe
TLP algorithm auto-selected!`, init errors, per-read TLP failures) is
captured and routed into the in-app **Log** panel and `dma-speed-test.log`
with a `[LC]` prefix. Verbosity is maxed out (`PRINTF_V | VV | VVV`
during init, `CORE_VERBOSE` + `CORE_VERBOSE_EXTRA` after connect), so
faulty PCILeech firmware that fails to bring up the link, mis-reports
its FPGA ID, or returns garbled TLPs leaves a full trail behind.

Once the device is connected, the **Run Diagnostics** button (next to
**Disconnect**) does a one-shot dump into the log:

- every readable `LC_OPT_CORE_*` / `LC_OPT_FPGA_*` option (max
  RX/TX size, probe delays, retry-on-error, ALGO_TINY / ALGO_SYNC,
  FPGA ID, firmware version, …),
- PCIe config space header (vendor / device / command / status,
  decoded mem-enable & bus-master bits) plus a hex dump of the first
  64 bytes,
- sample `LcRead` calls at five low physical addresses with OK / FAILED
  and the first 8 bytes of each,
- LeechCore call statistics (number of calls, total time, average µs
  per `LcRead` / `LcReadScatter` / `LcWrite` / …).

Useful when a board enumerates and the link is up but reads come back
zeroed or intermittent.

### Speed reference

Pick your board from the **Device** dropdown in the config panel — the
test then judges throughput relative to that device's rated speed
rather than against a fixed MB/s threshold (so a 1000 MB/s ZDMA and
a 190 MB/s LeetDMA aren't held to the same bar).

Supported devices and rated speeds (from PCILeech/MemProcFS):

| Device              | Connection     | Rated   | PCIe            |
| ------------------- | -------------- | ------- | --------------- |
| ZDMA                | Thunderbolt 3  | 1000    | gen2 x4         |
| GBOX                | Thunderbolt 3  |  220    | gen2 x1–x4      |
| CaptainDMA M2 100T  | USB-C          |  220    | gen2 x1         |
| CaptainDMA 100T     | USB-C          |  220    | gen2 x1         |
| CaptainDMA 75T      | USB-C          |  200    | gen2 x1         |
| Enigma X1           | USB-C          |  200    | gen2 x1         |
| CaptainDMA M2       | USB-C          |  190    | gen2 x1–x4      |
| CaptainDMA 4.1th    | USB-C          |  190    | gen2 x1         |
| LeetDMA             | USB-C          |  190    | gen2 x1         |
| AC701/FT601         | USB3           |  190    | gen2 x4         |
| Custom…             | —              |  user-set | —             |

Verdict buckets (percentage of the selected device's rated MB/s):

| % of rated   | Verdict | What it means                                            |
| ------------ | ------- | -------------------------------------------------------- |
| `≥100%`      | great   | At or above spec.                                        |
| `≥85%`       | good    | Within normal tolerance.                                 |
| `≥60%`       | ok      | Degraded — usable, worth investigating.                  |
| `<60%`       | bad     | Replace USB cable, try a different USB3 port or slot.    |

The drop-out threshold (defaults to 60%) is also a percentage of the
selected device, so per-board tuning is one slider, not two numbers.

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
src/                       application code
  main.cpp                 GLFW + OpenGL3 entry point
  dma.{h,cpp}              LeechCore wrapper + benchmark thread
  gui.{h,cpp}              Dear ImGui interface
third_party/imgui/         vendored Dear ImGui (1.91.5)
CMakeLists.txt             cross-platform build; downloads MemProcFS
.github/workflows/build.yml  CI: build both platforms, draft release on tag
build.bat / build.sh       convenience wrappers around CMake
```

---

## License

This project's own source code is provided under the MIT License.
Bundled / fetched dependencies are governed by their own licenses
([MemProcFS](https://github.com/ufrisk/MemProcFS/blob/master/LICENSE),
[Dear ImGui](https://github.com/ocornut/imgui/blob/master/LICENSE.txt),
[GLFW](https://github.com/glfw/glfw/blob/master/LICENSE.md)).
