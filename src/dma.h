#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dma {

struct DeviceInfo {
    bool        connected      = false;
    uint16_t    deviceId       = 0;   // bus:dev:fn
    uint64_t    fpgaId         = 0;
    uint32_t    versionMajor   = 0;
    uint32_t    versionMinor   = 0;
    uint32_t    maxSizeRx      = 0;
    uint32_t    maxSizeTx      = 0;
    bool        algoTiny       = false;
    bool        algoSync       = false;
    std::string deviceString;          // "fpga" etc.
    std::string errorMessage;
};

// Best-effort identification of the physical DMA card from LeechCore's
// FPGA-ID profile index. A single profile (e.g. "ScreamerM2") can be
// packaged as several marketing names, so this is a hint - manual override
// is provided in the UI when the user knows their exact board.
struct DeviceProfileMatch {
    std::string profile;       // LeechCore canonical profile name
    std::string name;          // user-facing best guess (may list aliases)
    double      expectedMBs    = 190.0;
    std::string notes;         // caveats / alternative boards that match
    bool        recognised     = false;
};

DeviceProfileMatch detectProfile(const DeviceInfo& info);

struct LiveSample {
    double   tSec;        // seconds since test start
    double   mbps;        // instantaneous MB/s for this window
    uint32_t failedPages; // page reads that failed in this window
};

enum class TestMode {
    Scatter    = 0,  // LcReadScatter with N 4 KiB pages per call (random small-page throughput)
    LargeBlock = 1,  // single LcRead per call with one large contiguous buffer (Lone-style throughput)
};

struct TestConfig {
    TestMode mode             = TestMode::Scatter;
    uint32_t pagesPerBatch    = 0x400;          // scatter mode: pages per LcReadScatter call
    uint32_t blockSizeBytes   = 16 * 1024 * 1024; // large-block mode: bytes per LcRead call
    uint64_t physBaseAddr     = 0x10000;
    uint64_t physRangeBytes   = 0x40000000ULL; // 1 GiB window by default
    uint32_t durationSeconds  = 60;
    double   expectedMBs      = 190.0;  // device's rated speed (used for verdict + drop-out)
    double   dropoutPercent   = 60.0;   // window MB/s below this % of expected => drop-out
    std::string deviceName    = "CaptainDMA 4.1th"; // for logging only
    bool     randomize        = true;
    bool     useScatter       = true;
};

struct TestSnapshot {
    bool                    running        = false;
    double                  elapsedSec     = 0.0;
    double                  currentMBs     = 0.0;
    double                  averageMBs     = 0.0;
    double                  peakMBs        = 0.0;
    double                  minMBs         = 0.0;
    uint64_t                bytesRead      = 0;
    uint64_t                pagesRead      = 0;
    uint64_t                pagesFailed    = 0;
    uint32_t                dropouts       = 0;
    std::vector<LiveSample> history;        // sliding window for graph
    std::vector<std::string> log;
};

class Engine {
public:
    Engine();
    ~Engine();

    bool connect(std::string& errOut);
    void disconnect();
    bool isConnected() const { return m_lc != nullptr; }

    // Controls whether LeechCore's VVV / VERBOSE_EXTRA per-TLP trace is enabled.
    // Off by default - that trace can write MB/s to the log file. Applies on
    // the next connect() call; flipping this while connected has no effect
    // until you reconnect.
    void setVerbose(bool v) { m_verbose = v; }
    bool isVerbose() const  { return m_verbose; }

    const DeviceInfo& info() const { return m_info; }

    void startTest(const TestConfig& cfg);
    void stopTest();
    bool isTesting() const { return m_running.load(); }

    TestSnapshot snapshot();

    // Probe the FPGA link and dump everything we can read (config space, link
    // registers, PCIe cfg regs, sample reads, call statistics) into the log.
    // Safe to call from the UI thread - synchronous, fast.
    void runDiagnostics();

    // Called from the LeechCore printf callback (one printf chunk per call).
    // Public so a free-function trampoline in dma.cpp can reach it; not part
    // of the public Engine contract.
    void onLeechcorePrintf(const char* chunk);

private:
    void testThread(TestConfig cfg);
    void appendLog(const std::string& s);
    void flushLcLineBuffer();
    void logFpgaOptions(const char* prefix);
    void rotateLogFileLocked();   // caller must hold m_logMtx

    void*                       m_lc       = nullptr;  // HANDLE from LcCreate
    DeviceInfo                  m_info;
    std::thread                 m_worker;
    std::atomic<bool>           m_running{false};
    std::atomic<bool>           m_stopReq{false};

    std::mutex                  m_mtx;
    TestSnapshot                m_state;

    std::mutex                  m_logMtx;
    FILE*                       m_logFile  = nullptr;
    size_t                      m_logBytes = 0;       // bytes in current log file
    bool                        m_verbose  = false;   // gate LC_CONFIG_PRINTF_VVV

    // Line-assembly buffer for the LeechCore printf hook. LeechCore emits
    // partial chunks (e.g. "[CORE]\t" then the message then "\n"); we buffer
    // until newline so each log entry corresponds to one printf line.
    std::mutex                  m_lcBufMtx;
    std::string                 m_lcLineBuf;
};

} // namespace dma
