#include "dma.h"

#if defined(_WIN32)
  #include <windows.h>
#else
  #include <limits.h>
  #include <unistd.h>
  #include <sys/time.h>
#endif

#include <algorithm>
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
static constexpr size_t   LOG_MAX          = 256;
static constexpr double   SAMPLE_INTERVAL  = 0.5;       // seconds per measurement window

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

Engine::Engine() {
    std::string path = exeDir() + "dma-speed-test.log";
    m_logFile = std::fopen(path.c_str(), "ab");
    if (m_logFile) {
        std::fprintf(m_logFile, "\n%s  --- dma-speed-test session start ---\n", utcStamp().c_str());
        std::fflush(m_logFile);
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
        std::fprintf(m_logFile, "%s\n", stamped.c_str());
        std::fflush(m_logFile);
    }
}

bool Engine::connect(std::string& errOut) {
    if (m_lc) return true;

    LC_CONFIG cfg = {};
    cfg.dwVersion        = LC_CONFIG_VERSION;
    cfg.dwPrintfVerbosity = LC_CONFIG_PRINTF_ENABLED;
    std::strncpy(cfg.szDevice, "fpga", sizeof(cfg.szDevice) - 1);

    PLC_CONFIG_ERRORINFO pErrInfo = nullptr;
    HANDLE hLC = LcCreateEx(&cfg, &pErrInfo);
    if (!hLC) {
        if (pErrInfo && pErrInfo->dwVersion == LC_CONFIG_ERRORINFO_VERSION && pErrInfo->cwszUserText) {
            // wszUserText is UTF-16. Most LeechCore error strings are ASCII,
            // so do a permissive narrow copy that keeps the low byte and
            // substitutes '?' for anything outside ASCII.
            std::string msg;
            msg.reserve(pErrInfo->cwszUserText);
            for (uint32_t i = 0; i < pErrInfo->cwszUserText && pErrInfo->wszUserText[i]; ++i) {
                uint16_t c = (uint16_t)pErrInfo->wszUserText[i];
                msg.push_back((c < 0x80) ? (char)c : '?');
            }
            errOut = msg.empty() ? "LcCreate failed" : msg;
        } else {
            errOut = "LcCreate failed - no FPGA device detected";
        }
        if (pErrInfo) LcMemFree(pErrInfo);
        m_info.errorMessage = errOut;
        m_info.connected    = false;
        return false;
    }
    if (pErrInfo) LcMemFree(pErrInfo);

    m_lc                = hLC;
    m_info              = {};
    m_info.connected    = true;
    m_info.deviceString = cfg.szDevice;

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
    return true;
}

void Engine::disconnect() {
    stopTest();
    if (m_worker.joinable()) m_worker.join();
    if (m_lc) {
        LcClose(m_lc);
        m_lc = nullptr;
    }
    m_info.connected = false;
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
    const uint32_t pages = std::max<uint32_t>(1, cfg.pagesPerBatch);

    PPMEM_SCATTER ppMEMs = nullptr;
    if (!LcAllocScatter1(pages, &ppMEMs)) {
        appendLog("LcAllocScatter1 failed");
        m_running.store(false);
        std::lock_guard<std::mutex> lk(m_mtx);
        m_state.running = false;
        return;
    }

    std::mt19937_64 rng((uint64_t)clock::now().time_since_epoch().count());
    const uint64_t base   = cfg.physBaseAddr & ~(uint64_t)(PAGE_SIZE - 1);
    const uint64_t range  = std::max<uint64_t>(cfg.physRangeBytes, (uint64_t)pages * PAGE_SIZE);
    const uint64_t pageBudget = range / PAGE_SIZE;

    auto tStart = clock::now();
    auto tWindow = tStart;
    uint64_t windowBytes = 0;
    uint32_t windowFails = 0;

    const double dropoutMBs = cfg.expectedMBs * (cfg.dropoutPercent / 100.0);
    {
        char buf[256];
        std::snprintf(buf, sizeof(buf),
            "Test started: device=%s expected=%.0f MB/s drop<%.0f MB/s (%.0f%%)  "
            "%u pages/batch (%u KiB), range 0x%llX..+0x%llX, %us",
            cfg.deviceName.c_str(), cfg.expectedMBs, dropoutMBs, cfg.dropoutPercent,
            pages, pages * PAGE_SIZE / 1024,
            (unsigned long long)base, (unsigned long long)range,
            cfg.durationSeconds);
        appendLog(buf);
    }

    while (!m_stopReq.load()) {
        // assign addresses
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

    LcMemFree(ppMEMs);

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
