#include "dma.h"

#if defined(_WIN32)
  #include <windows.h>
#else
  #include <limits.h>
  #include <unistd.h>
  #include <sys/time.h>
#endif

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <random>
#include <sstream>

// leechcore.h provides Windows + Linux typedefs gated on _WIN32 / LINUX.
// CMake passes -DLINUX on non-Windows.
#include "leechcore.h"

#if !defined(_WIN32)
  // leechcore.h on Linux defines BOOL but not the FALSE/TRUE macros.
  #ifndef FALSE
    #define FALSE 0
  #endif
  #ifndef TRUE
    #define TRUE 1
  #endif
#endif

namespace dma {

static constexpr uint32_t PAGE_SIZE        = 0x1000;
static constexpr size_t   HISTORY_MAX      = 600;       // ~5 min @ 2 Hz
static constexpr size_t   LOG_MAX          = 1024;      // in-memory ring (LeechCore verbose can spam)
static constexpr size_t   LOG_FILE_MAX     = 32 * 1024 * 1024;  // rotate to .1 when exceeded
static constexpr double   SAMPLE_INTERVAL  = 0.5;       // seconds per measurement window

// LeechCore printf is a free C-style variadic callback with no context arg, so
// we route it through a single mutex-protected pointer to the active Engine.
// The app only ever has one Engine instance, so a single slot is sufficient.
static std::mutex   g_lcCbMtx;
static Engine*      g_lcCbEngine = nullptr;

static int leechcorePrintfTrampoline(const char* fmt, ...) {
    char buf[4096];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) return 0;
    if (n >= (int)sizeof(buf)) {
        buf[sizeof(buf) - 1] = 0;
        n = (int)sizeof(buf) - 1;
    }
    std::lock_guard<std::mutex> lk(g_lcCbMtx);
    if (g_lcCbEngine) g_lcCbEngine->onLeechcorePrintf(buf);
    return n;
}

static void registerLcCallback(Engine* e) {
    std::lock_guard<std::mutex> lk(g_lcCbMtx);
    g_lcCbEngine = e;
}

static void unregisterLcCallback(Engine* e) {
    std::lock_guard<std::mutex> lk(g_lcCbMtx);
    if (g_lcCbEngine == e) g_lcCbEngine = nullptr;
}

static std::string exeDir() {
#if defined(_WIN32)
    char buf[1024] = {};
    unsigned long n = GetModuleFileNameA(nullptr, buf, sizeof(buf));
    for (unsigned long i = n; i > 0; --i) {
        if (buf[i - 1] == '\\' || buf[i - 1] == '/') { buf[i] = 0; break; }
    }
    return buf;
#else
    char buf[PATH_MAX] = {};
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return "./";
    buf[n] = 0;
    for (ssize_t i = n; i > 0; --i) {
        if (buf[i - 1] == '/') { buf[i] = 0; break; }
    }
    return buf;
#endif
}

static std::string utcStamp() {
#if defined(_WIN32)
    SYSTEMTIME st;
    GetSystemTime(&st);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    return buf;
#else
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    struct tm tmv;
    gmtime_r(&tv.tv_sec, &tmv);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d.%03ldZ",
                  tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
                  tmv.tm_hour, tmv.tm_min, tmv.tm_sec, (long)(tv.tv_usec / 1000));
    return buf;
#endif
}

DeviceProfileMatch detectProfile(const DeviceInfo& info) {
    // FPGA_ID is an index into LeechCore's PERFORMANCE_PROFILES table; see
    // ufrisk/LeechCore device_fpga.c. Several physical boards (CaptainDMA,
    // LeetDMA, etc.) ship the same profile, so we surface the LeechCore
    // canonical name plus an aliases note.
    struct Entry {
        uint64_t    id;
        const char* profile;
        const char* name;
        double      mbs;
        const char* notes;
    };
    static const Entry TABLE[] = {
        { 0x00, "SP605 / FT601",       "SP605 / FT601",                   150.0, "Xilinx SP605 development board" },
        { 0x01, "PCIeScreamer R1",     "PCIeScreamer R1",                 100.0, "Legacy revision - known unstable link" },
        { 0x02, "AC701 / FT601",       "AC701 / FT601",                   190.0, "" },
        { 0x03, "PCIeScreamer R2",     "PCIeScreamer R2",                 130.0, "" },
        { 0x04, "ScreamerM2",          "ScreamerM2 (M.2 class)",          190.0, "Also matches CaptainDMA M2 / LeetDMA and other M.2 boards using this profile" },
        { 0x05, "NeTV2 RawUDP",        "NeTV2 (UDP transport)",            30.0, "Network DMA - throughput depends on link, not PCIe rating" },
        { 0x09, "Enigma X1",           "Enigma X1",                       200.0, "" },
        { 0x0A, "Enigma X1 (ext)",     "Enigma X1 (extended)",            200.0, "Newer Enigma X1 firmware revision" },
        { 0x0B, "ScreamerM2x4",        "ScreamerM2 x4 / 75T-class",       200.0, "Also matches CaptainDMA 75T and other 4-lane M.2 boards" },
        { 0x0C, "PCIeSquirrel",        "PCIeSquirrel",                    150.0, "" },
        { 0x0D, "Device #13N",         "75T-class (default algo)",        200.0, "Generic 75T-family profile" },
        { 0x0E, "Device #14T",         "75T-class (tiny algo)",           190.0, "Tiny-algorithm 75T variant" },
        { 0x0F, "Device #15N",         "100T-class (default algo)",       220.0, "Generic 100T-family profile" },
        { 0x10, "Device #16T",         "100T-class (tiny algo)",          220.0, "Tiny-algorithm 100T variant" },
    };
    for (const auto& e : TABLE) {
        if (e.id == info.fpgaId) {
            DeviceProfileMatch m;
            m.profile     = e.profile;
            m.name        = e.name;
            m.expectedMBs = e.mbs;
            m.notes       = e.notes;
            m.recognised  = true;
            return m;
        }
    }
    DeviceProfileMatch m;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "Unknown FPGA profile (id=0x%llX)",
                  (unsigned long long)info.fpgaId);
    m.profile     = buf;
    m.name        = "Unknown";
    m.expectedMBs = 190.0;
    m.notes       = "Use \"Manual override\" to pick the closest matching device.";
    m.recognised  = false;
    return m;
}

Engine::Engine() {
    std::string path = exeDir() + "dma-speed-test.log";
    m_logFile = std::fopen(path.c_str(), "ab");
    if (m_logFile) {
        // Pick up the on-disk size so a session started against an already-
        // large file rotates immediately instead of growing further. "ab"
        // leaves the position at EOF, so ftell == current size.
        long sz   = std::ftell(m_logFile);
        m_logBytes = (sz > 0) ? (size_t)sz : 0;
        if (m_logBytes >= LOG_FILE_MAX) {
            rotateLogFileLocked();
        }
        if (m_logFile) {
            int n = std::fprintf(m_logFile, "\n%s  --- dma-speed-test session start ---\n",
                                 utcStamp().c_str());
            std::fflush(m_logFile);
            if (n > 0) m_logBytes += (size_t)n;
        }
    }
}

Engine::~Engine() {
    stopTest();
    if (m_worker.joinable()) m_worker.join();
    disconnect();
    std::lock_guard<std::mutex> lk(m_logMtx);
    if (m_logFile) {
        std::fprintf(m_logFile, "%s  --- session end ---\n", utcStamp().c_str());
        std::fclose(m_logFile);
        m_logFile = nullptr;
    }
}

void Engine::appendLog(const std::string& s) {
    const std::string stamped = utcStamp() + "  " + s;
    {
        std::lock_guard<std::mutex> lk(m_mtx);
        if (m_state.log.size() >= LOG_MAX) {
            m_state.log.erase(m_state.log.begin(), m_state.log.begin() + (m_state.log.size() - LOG_MAX + 1));
        }
        m_state.log.push_back(stamped);
    }
    std::lock_guard<std::mutex> flk(m_logMtx);
    if (m_logFile) {
        int n = std::fprintf(m_logFile, "%s\n", stamped.c_str());
        std::fflush(m_logFile);
        if (n > 0) m_logBytes += (size_t)n;
        if (m_logBytes >= LOG_FILE_MAX) {
            rotateLogFileLocked();
        }
    }
}

// Close the current log, move it to .1 (replacing any previous .1), reopen
// fresh. Caller must hold m_logMtx.
void Engine::rotateLogFileLocked() {
    if (!m_logFile) return;
    std::fclose(m_logFile);
    m_logFile = nullptr;

    std::string path   = exeDir() + "dma-speed-test.log";
    std::string backup = path + ".1";
    std::remove(backup.c_str());
    std::rename(path.c_str(), backup.c_str());

    m_logFile  = std::fopen(path.c_str(), "ab");
    m_logBytes = 0;
    if (m_logFile) {
        int n = std::fprintf(m_logFile,
            "%s  --- log rotated; previous file at dma-speed-test.log.1 ---\n",
            utcStamp().c_str());
        std::fflush(m_logFile);
        if (n > 0) m_logBytes += (size_t)n;
    }
}

void Engine::onLeechcorePrintf(const char* chunk) {
    // Called under g_lcCbMtx. Accumulate into m_lcLineBuf and emit a "[LC]"
    // prefixed log line for each \n. Carriage returns are dropped.
    std::lock_guard<std::mutex> lk(m_lcBufMtx);
    for (const char* p = chunk; *p; ++p) {
        char c = *p;
        if (c == '\r') continue;
        if (c == '\n') {
            if (!m_lcLineBuf.empty()) {
                appendLog(std::string("[LC] ") + m_lcLineBuf);
                m_lcLineBuf.clear();
            }
            continue;
        }
        // Replace tabs with two spaces so log alignment survives ImGui rendering.
        if (c == '\t') { m_lcLineBuf.append("  "); continue; }
        m_lcLineBuf.push_back(c);
    }
}

void Engine::flushLcLineBuffer() {
    std::lock_guard<std::mutex> lk(m_lcBufMtx);
    if (!m_lcLineBuf.empty()) {
        appendLog(std::string("[LC] ") + m_lcLineBuf);
        m_lcLineBuf.clear();
    }
}

void Engine::logFpgaOptions(const char* prefix) {
    if (!m_lc) return;
    struct Opt { const char* name; uint64_t id; const char* fmt; };
    static const Opt OPTS[] = {
        { "CORE_VERSION_MAJOR",       LC_OPT_CORE_VERSION_MAJOR,       "%llu"  },
        { "CORE_VERSION_MINOR",       LC_OPT_CORE_VERSION_MINOR,       "%llu"  },
        { "CORE_VERSION_REVISION",    LC_OPT_CORE_VERSION_REVISION,    "%llu"  },
        { "CORE_ADDR_MAX",            LC_OPT_CORE_ADDR_MAX,            "0x%llX"},
        { "CORE_VOLATILE",            LC_OPT_CORE_VOLATILE,            "%llu"  },
        { "CORE_READONLY",            LC_OPT_CORE_READONLY,            "%llu"  },
        { "FPGA_PROBE_MAXPAGES",      LC_OPT_FPGA_PROBE_MAXPAGES,      "%llu"  },
        { "FPGA_MAX_SIZE_RX",         LC_OPT_FPGA_MAX_SIZE_RX,         "%llu"  },
        { "FPGA_MAX_SIZE_TX",         LC_OPT_FPGA_MAX_SIZE_TX,         "%llu"  },
        { "FPGA_DELAY_PROBE_READ",    LC_OPT_FPGA_DELAY_PROBE_READ,    "%llu us"},
        { "FPGA_DELAY_PROBE_WRITE",   LC_OPT_FPGA_DELAY_PROBE_WRITE,   "%llu us"},
        { "FPGA_DELAY_WRITE",         LC_OPT_FPGA_DELAY_WRITE,         "%llu us"},
        { "FPGA_DELAY_READ",          LC_OPT_FPGA_DELAY_READ,          "%llu us"},
        { "FPGA_RETRY_ON_ERROR",      LC_OPT_FPGA_RETRY_ON_ERROR,      "%llu"  },
        { "FPGA_DEVICE_ID",           LC_OPT_FPGA_DEVICE_ID,           "0x%04llX (BDF)"},
        { "FPGA_FPGA_ID",             LC_OPT_FPGA_FPGA_ID,             "0x%llX"},
        { "FPGA_VERSION_MAJOR",       LC_OPT_FPGA_VERSION_MAJOR,       "%llu"  },
        { "FPGA_VERSION_MINOR",       LC_OPT_FPGA_VERSION_MINOR,       "%llu"  },
        { "FPGA_ALGO_TINY",           LC_OPT_FPGA_ALGO_TINY,           "%llu"  },
        { "FPGA_ALGO_SYNCHRONOUS",    LC_OPT_FPGA_ALGO_SYNCHRONOUS,    "%llu"  },
    };
    for (const auto& o : OPTS) {
        QWORD v = 0;
        if (LcGetOption(m_lc, o.id, &v)) {
            char val[64]; std::snprintf(val, sizeof(val), o.fmt, (unsigned long long)v);
            char line[160]; std::snprintf(line, sizeof(line), "%s  %-24s = %s", prefix, o.name, val);
            appendLog(line);
        } else {
            char line[160]; std::snprintf(line, sizeof(line), "%s  %-24s = <unavailable>", prefix, o.name);
            appendLog(line);
        }
    }
}

bool Engine::connect(std::string& errOut) {
    if (m_lc) return true;

    appendLog(m_verbose
        ? "Connecting to FPGA (verbose firmware logging enabled - log will be noisy)..."
        : "Connecting to FPGA...");

    LC_CONFIG cfg = {};
    cfg.dwVersion         = LC_CONFIG_VERSION;
    // Default: V + VV so init failures (DTB, link probing, firmware mismatches)
    // and high-level errors still land in the log. VVV is the per-TLP RX/TX
    // trace - it can emit MB/s of log spam during a sustained read test, so
    // it's gated behind setVerbose(true).
    cfg.dwPrintfVerbosity = LC_CONFIG_PRINTF_ENABLED
                          | LC_CONFIG_PRINTF_V
                          | LC_CONFIG_PRINTF_VV
                          | (m_verbose ? LC_CONFIG_PRINTF_VVV : 0);
    cfg.pfn_printf_opt    = &leechcorePrintfTrampoline;
    std::strncpy(cfg.szDevice, "fpga", sizeof(cfg.szDevice) - 1);

    registerLcCallback(this);

    PLC_CONFIG_ERRORINFO pErrInfo = nullptr;
    HANDLE hLC = LcCreateEx(&cfg, &pErrInfo);
    flushLcLineBuffer();

    // The user-facing message returned in the error info struct - present on
    // both failure and "success with warnings" (e.g. user input requested).
    auto narrowUserText = [](PLC_CONFIG_ERRORINFO ei) -> std::string {
        if (!ei || ei->dwVersion != LC_CONFIG_ERRORINFO_VERSION || !ei->cwszUserText) return {};
        std::string msg;
        msg.reserve(ei->cwszUserText);
        for (uint32_t i = 0; i < ei->cwszUserText && ei->wszUserText[i]; ++i) {
            uint16_t c = (uint16_t)ei->wszUserText[i];
            if (c == '\r') continue;
            if (c == '\n') { msg.push_back(' '); continue; }
            msg.push_back((c < 0x80) ? (char)c : '?');
        }
        return msg;
    };

    if (!hLC) {
        std::string userMsg = narrowUserText(pErrInfo);
        if (userMsg.empty()) userMsg = "LcCreate failed - no FPGA device detected";
        appendLog(std::string("LcCreateEx FAILED: ") + userMsg);
        if (pErrInfo && pErrInfo->fUserInputRequest) {
            appendLog("  (LeechCore is requesting interactive user input; not supported here)");
        }
        if (pErrInfo) LcMemFree(pErrInfo);
        errOut              = userMsg;
        m_info.errorMessage = userMsg;
        m_info.connected    = false;
        unregisterLcCallback(this);
        return false;
    }
    if (pErrInfo) {
        std::string warn = narrowUserText(pErrInfo);
        if (!warn.empty()) appendLog(std::string("LcCreateEx warning: ") + warn);
        LcMemFree(pErrInfo);
    }

    m_lc                = hLC;
    m_info              = {};
    m_info.connected    = true;
    m_info.deviceString = cfg.szDevice;

    // Keep verbose flags hot for the lifetime of the session so subsequent
    // read failures and re-probes also surface in the log. VERBOSE_EXTRA is
    // the equivalent of PRINTF_VVV (per-TLP trace) - kept off unless the user
    // opted into verbose firmware logging.
    LcSetOption(hLC, LC_OPT_CORE_PRINTF_ENABLE,   1);
    LcSetOption(hLC, LC_OPT_CORE_VERBOSE,         1);
    LcSetOption(hLC, LC_OPT_CORE_VERBOSE_EXTRA,   m_verbose ? 1 : 0);

    QWORD v = 0;
    if (LcGetOption(hLC, LC_OPT_FPGA_DEVICE_ID,     &v)) m_info.deviceId     = (uint16_t)v;
    if (LcGetOption(hLC, LC_OPT_FPGA_FPGA_ID,       &v)) m_info.fpgaId       = v;
    if (LcGetOption(hLC, LC_OPT_FPGA_VERSION_MAJOR, &v)) m_info.versionMajor = (uint32_t)v;
    if (LcGetOption(hLC, LC_OPT_FPGA_VERSION_MINOR, &v)) m_info.versionMinor = (uint32_t)v;
    if (LcGetOption(hLC, LC_OPT_FPGA_MAX_SIZE_RX,   &v)) m_info.maxSizeRx    = (uint32_t)v;
    if (LcGetOption(hLC, LC_OPT_FPGA_MAX_SIZE_TX,   &v)) m_info.maxSizeTx    = (uint32_t)v;
    if (LcGetOption(hLC, LC_OPT_FPGA_ALGO_TINY,        &v)) m_info.algoTiny  = (v != 0);
    if (LcGetOption(hLC, LC_OPT_FPGA_ALGO_SYNCHRONOUS, &v)) m_info.algoSync  = (v != 0);

    char hdr[256];
    std::snprintf(hdr, sizeof(hdr),
        "Connected to FPGA  bus:dev:fn=%02X:%02X.%X  fpga_id=0x%llX  ver=%u.%u  rx=%u tx=%u",
        (m_info.deviceId >> 8) & 0xFF,
        (m_info.deviceId >> 3) & 0x1F,
        (m_info.deviceId >> 0) & 0x07,
        (unsigned long long)m_info.fpgaId,
        m_info.versionMajor, m_info.versionMinor,
        m_info.maxSizeRx, m_info.maxSizeTx);
    appendLog(hdr);

    appendLog("FPGA options after connect:");
    logFpgaOptions("  ");
    flushLcLineBuffer();
    return true;
}

void Engine::disconnect() {
    stopTest();
    if (m_worker.joinable()) m_worker.join();
    if (m_lc) {
        LcClose(m_lc);
        m_lc = nullptr;
        flushLcLineBuffer();
    }
    unregisterLcCallback(this);
    m_info.connected = false;
}

void Engine::runDiagnostics() {
    if (!m_lc) {
        appendLog("Diagnostics: not connected to FPGA");
        return;
    }
    appendLog("==== FPGA / PCIeLeech firmware diagnostics ====");

    // 1) Full FPGA / core option dump.
    appendLog("Option dump:");
    logFpgaOptions("  ");

    // 2) PCIe config space (legacy 0x100 bytes). Dump first 64 bytes as hex
    //    so we can eyeball vendor/device, command/status, BARs and the PCIe
    //    capability pointer at offset 0x34.
    {
        PBYTE  pb = nullptr;
        DWORD  cb = 0;
        if (LcCommand(m_lc, LC_CMD_FPGA_PCIECFGSPACE, 0, nullptr, &pb, &cb) && pb && cb >= 0x40) {
            char line[160];
            uint16_t vendor = (uint16_t)(pb[0] | (pb[1] << 8));
            uint16_t devid  = (uint16_t)(pb[2] | (pb[3] << 8));
            uint16_t cmd    = (uint16_t)(pb[4] | (pb[5] << 8));
            uint16_t stat   = (uint16_t)(pb[6] | (pb[7] << 8));
            std::snprintf(line, sizeof(line),
                "PCIe cfg: vendor=0x%04X device=0x%04X cmd=0x%04X status=0x%04X (mem-en=%u bus-master=%u)",
                vendor, devid, cmd, stat, (cmd >> 1) & 1, (cmd >> 2) & 1);
            appendLog(line);

            for (DWORD off = 0; off < 0x40; off += 16) {
                int n = std::snprintf(line, sizeof(line), "  cfg[0x%02X]:", off);
                for (DWORD i = 0; i < 16 && (off + i) < cb; ++i) {
                    n += std::snprintf(line + n, sizeof(line) - n, " %02X", pb[off + i]);
                }
                appendLog(line);
            }
            LcMemFree(pb);
        } else {
            appendLog("PCIe cfg: <LC_CMD_FPGA_PCIECFGSPACE unavailable>");
            if (pb) LcMemFree(pb);
        }
    }

    // 3) Sample reads at a spread of low physical addresses. A healthy
    //    firmware should return data; a faulty one tends to return zeros or
    //    fail outright. We log the first 4 bytes as a fingerprint.
    appendLog("Sample reads:");
    static const uint64_t probeAddrs[] = {
        0x0, 0x10000, 0x100000, 0x1000000, 0x10000000ULL
    };
    for (uint64_t addr : probeAddrs) {
        uint8_t buf[16] = {};
        BOOL ok = LcRead(m_lc, addr, sizeof(buf), buf);
        char line[160];
        std::snprintf(line, sizeof(line),
            "  @ 0x%010llX  %s  %02X %02X %02X %02X %02X %02X %02X %02X",
            (unsigned long long)addr, ok ? "OK    " : "FAILED",
            buf[0], buf[1], buf[2], buf[3], buf[4], buf[5], buf[6], buf[7]);
        appendLog(line);
    }

    // 4) Call statistics so we can see how many reads have completed and
    //    roughly how long the FPGA round-trip takes.
    {
        PBYTE  pb = nullptr;
        DWORD  cb = 0;
        if (LcCommand(m_lc, LC_CMD_STATISTICS_GET, 0, nullptr, &pb, &cb)
            && pb && cb >= sizeof(LC_STATISTICS)) {
            PLC_STATISTICS s = (PLC_STATISTICS)pb;
            char line[200];
            std::snprintf(line, sizeof(line), "Call statistics (freq=%llu Hz):", (unsigned long long)s->qwFreq);
            appendLog(line);
            for (int i = 0; i <= LC_STATISTICS_ID_MAX; ++i) {
                double sec = (s->qwFreq > 0) ? (double)s->Call[i].tm / (double)s->qwFreq : 0.0;
                std::snprintf(line, sizeof(line),
                    "  %-18s  calls=%llu  total=%.3fs  avg=%.1f us",
                    LC_STATISTICS_NAME[i],
                    (unsigned long long)s->Call[i].c,
                    sec,
                    (s->Call[i].c > 0) ? (sec * 1e6 / (double)s->Call[i].c) : 0.0);
                appendLog(line);
            }
            LcMemFree(pb);
        } else {
            appendLog("Statistics: <LC_CMD_STATISTICS_GET unavailable>");
            if (pb) LcMemFree(pb);
        }
    }

    flushLcLineBuffer();
    appendLog("==== diagnostics complete ====");
}

void Engine::startTest(const TestConfig& cfg) {
    if (!m_lc || m_running.load()) return;
    m_stopReq.store(false);
    m_running.store(true);
    {
        std::lock_guard<std::mutex> lk(m_mtx);
        m_state                = {};
        m_state.running        = true;
    }
    if (m_worker.joinable()) m_worker.join();
    m_worker = std::thread(&Engine::testThread, this, cfg);
}

void Engine::stopTest() {
    m_stopReq.store(true);
}

TestSnapshot Engine::snapshot() {
    std::lock_guard<std::mutex> lk(m_mtx);
    return m_state;
}

void Engine::testThread(TestConfig cfg) {
    using clock = std::chrono::steady_clock;

    const uint64_t base = cfg.physBaseAddr & ~(uint64_t)(PAGE_SIZE - 1);

    PPMEM_SCATTER ppMEMs = nullptr;
    std::vector<uint8_t> blockBuf;
    uint32_t pages     = 0;
    uint32_t blockSize = 0;

    if (cfg.mode == TestMode::Scatter) {
        pages = std::max<uint32_t>(1, cfg.pagesPerBatch);
        if (!LcAllocScatter1(pages, &ppMEMs)) {
            appendLog("LcAllocScatter1 failed");
            m_running.store(false);
            std::lock_guard<std::mutex> lk(m_mtx);
            m_state.running = false;
            return;
        }
    } else {
        // Round block size down to a page boundary; DMA reads are naturally page-aligned.
        blockSize = std::max<uint32_t>(PAGE_SIZE, cfg.blockSizeBytes) & ~(PAGE_SIZE - 1);
        try {
            blockBuf.assign(blockSize, 0);
        } catch (...) {
            char msg[96];
            std::snprintf(msg, sizeof(msg),
                "Failed to allocate %u KiB large-block buffer", blockSize / 1024);
            appendLog(msg);
            m_running.store(false);
            std::lock_guard<std::mutex> lk(m_mtx);
            m_state.running = false;
            return;
        }
    }

    std::mt19937_64 rng((uint64_t)clock::now().time_since_epoch().count());
    const uint64_t unitBytes  = (cfg.mode == TestMode::Scatter)
                                    ? (uint64_t)pages * PAGE_SIZE
                                    : (uint64_t)blockSize;
    const uint64_t range      = std::max<uint64_t>(cfg.physRangeBytes, unitBytes);
    const uint64_t pageBudget = range / PAGE_SIZE;
    const uint64_t blockBudget = (blockSize > 0)
                                    ? std::max<uint64_t>(1, range / blockSize)
                                    : 0;

    auto tStart = clock::now();
    auto tWindow = tStart;
    uint64_t windowBytes = 0;
    uint32_t windowFails = 0;
    uint64_t seqCursor   = 0;

    const double dropoutMBs = cfg.expectedMBs * (cfg.dropoutPercent / 100.0);
    {
        char buf[256];
        if (cfg.mode == TestMode::Scatter) {
            std::snprintf(buf, sizeof(buf),
                "Test started [scatter]: device=%s expected=%.0f MB/s drop<%.0f MB/s (%.0f%%)  "
                "%u pages/batch (%u KiB), range 0x%llX..+0x%llX, %us",
                cfg.deviceName.c_str(), cfg.expectedMBs, dropoutMBs, cfg.dropoutPercent,
                pages, pages * PAGE_SIZE / 1024,
                (unsigned long long)base, (unsigned long long)range,
                cfg.durationSeconds);
        } else {
            std::snprintf(buf, sizeof(buf),
                "Test started [large-block]: device=%s expected=%.0f MB/s drop<%.0f MB/s (%.0f%%)  "
                "%u KiB / read, range 0x%llX..+0x%llX, %us",
                cfg.deviceName.c_str(), cfg.expectedMBs, dropoutMBs, cfg.dropoutPercent,
                blockSize / 1024,
                (unsigned long long)base, (unsigned long long)range,
                cfg.durationSeconds);
        }
        appendLog(buf);
    }

    while (!m_stopReq.load()) {
        if (cfg.mode == TestMode::Scatter) {
            uint64_t cursor = (cfg.randomize)
                ? base + (rng() % pageBudget) * PAGE_SIZE
                : base;
            for (uint32_t i = 0; i < pages; ++i) {
                if (cfg.randomize) {
                    ppMEMs[i]->qwA = base + (rng() % pageBudget) * PAGE_SIZE;
                } else {
                    ppMEMs[i]->qwA = cursor + (uint64_t)i * PAGE_SIZE;
                }
                ppMEMs[i]->f = FALSE;
            }

            LcReadScatter(m_lc, pages, ppMEMs);

            uint32_t ok = 0, fail = 0;
            for (uint32_t i = 0; i < pages; ++i) {
                if (ppMEMs[i]->f) ++ok; else ++fail;
            }
            windowBytes += (uint64_t)ok * PAGE_SIZE;
            windowFails += fail;
        } else {
            uint64_t addr;
            if (cfg.randomize) {
                addr = base + (rng() % blockBudget) * blockSize;
            } else {
                addr = base + seqCursor;
                seqCursor += blockSize;
                if (seqCursor + blockSize > range) seqCursor = 0;
            }
            BOOL ok = LcRead(m_lc, addr, blockSize, blockBuf.data());
            if (ok) {
                windowBytes += blockSize;
            } else {
                // Express failures in 4 KiB-page units so the existing
                // pagesFailed counter stays consistent across both modes.
                windowFails += blockSize / PAGE_SIZE;
            }
        }

        auto now = clock::now();
        double elapsedSec = std::chrono::duration<double>(now - tStart).count();
        double windowSec  = std::chrono::duration<double>(now - tWindow).count();
        if (windowSec >= SAMPLE_INTERVAL) {
            double mbps = (windowBytes / 1.0e6) / windowSec;

            std::lock_guard<std::mutex> lk(m_mtx);
            m_state.elapsedSec   = elapsedSec;
            m_state.currentMBs   = mbps;
            m_state.bytesRead   += windowBytes;
            m_state.pagesRead   += (windowBytes / PAGE_SIZE);
            m_state.pagesFailed += windowFails;
            m_state.peakMBs      = std::max(m_state.peakMBs, mbps);
            m_state.minMBs       = (m_state.history.empty()) ? mbps : std::min(m_state.minMBs, mbps);
            m_state.averageMBs   = (m_state.bytesRead / 1.0e6) / std::max(elapsedSec, 1e-6);

            if (mbps < dropoutMBs) m_state.dropouts++;

            m_state.history.push_back({elapsedSec, mbps, windowFails});
            if (m_state.history.size() > HISTORY_MAX) {
                m_state.history.erase(m_state.history.begin(),
                                       m_state.history.begin() + (m_state.history.size() - HISTORY_MAX));
            }

            tWindow     = now;
            windowBytes = 0;
            windowFails = 0;
        }

        if (cfg.durationSeconds > 0 && elapsedSec >= (double)cfg.durationSeconds) break;
    }

    if (ppMEMs) LcMemFree(ppMEMs);

    char buf[200];
    double avg, peak, mn;
    uint32_t drops;
    uint64_t failed;
    {
        std::lock_guard<std::mutex> lk(m_mtx);
        m_state.running = false;
        avg    = m_state.averageMBs;
        peak   = m_state.peakMBs;
        mn     = m_state.minMBs;
        drops  = m_state.dropouts;
        failed = m_state.pagesFailed;
    }
    std::snprintf(buf, sizeof(buf),
        "Test ended.  avg=%.1f MB/s  peak=%.1f MB/s  min=%.1f MB/s  dropouts=%u  failed_pages=%llu",
        avg, peak, mn, drops, (unsigned long long)failed);
    appendLog(buf);
    m_running.store(false);
}

} // namespace dma
