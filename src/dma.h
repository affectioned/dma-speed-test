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

struct LiveSample {
    double   tSec;        // seconds since test start
    double   mbps;        // instantaneous MB/s for this window
    uint32_t failedPages; // page reads that failed in this window
};

struct TestConfig {
    uint32_t pagesPerBatch    = 0x400;  // scatter pages per call (0x1000 each = 4 MiB / batch)
    uint64_t physBaseAddr     = 0x10000;
    uint64_t physRangeBytes   = 0x40000000ULL; // 1 GiB random window by default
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

    void*                       m_lc       = nullptr;  // HANDLE from LcCreate
    DeviceInfo                  m_info;
    std::thread                 m_worker;
    std::atomic<bool>           m_running{false};
    std::atomic<bool>           m_stopReq{false};

    std::mutex                  m_mtx;
    TestSnapshot                m_state;

    std::mutex                  m_logMtx;
    FILE*                       m_logFile  = nullptr;

    // Line-assembly buffer for the LeechCore printf hook. LeechCore emits
    // partial chunks (e.g. "[CORE]\t" then the message then "\n"); we buffer
    // until newline so each log entry corresponds to one printf line.
    std::mutex                  m_lcBufMtx;
    std::string                 m_lcLineBuf;
};

} // namespace dma
