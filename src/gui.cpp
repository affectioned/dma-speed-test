#include "gui.h"
#include "dma.h"
#include "updater.h"

#include "imgui.h"

#ifndef DMA_SPEED_TEST_VERSION
  #define DMA_SPEED_TEST_VERSION "dev"
#endif

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace gui {

struct DeviceProfile {
    const char* name;
    double      expectedMBs;
    const char* connection;
    const char* pcie;
};

// PCILeech / MemProcFS supported devices and their advertised speeds.
// Order: fastest first; "Custom..." last for manual entry.
static const DeviceProfile DEVICES[] = {
    { "ZDMA",              1000.0, "Thunderbolt3", "PCIe gen2 x4"    },
    { "GBOX",               220.0, "Thunderbolt3", "PCIe gen2 x1-x4" },
    { "CaptainDMA M2 100T", 220.0, "USB-C",        "PCIe gen2 x1"    },
    { "CaptainDMA 100T",    220.0, "USB-C",        "PCIe gen2 x1"    },
    { "CaptainDMA 75T",     200.0, "USB-C",        "PCIe gen2 x1"    },
    { "Enigma X1",          200.0, "USB-C",        "PCIe gen2 x1"    },
    { "CaptainDMA M2",      190.0, "USB-C",        "PCIe gen2 x1-x4" },
    { "CaptainDMA 4.1th",   190.0, "USB-C",        "PCIe gen2 x1"    },
    { "LeetDMA",            190.0, "USB-C",        "PCIe gen2 x1"    },
    { "AC701/FT601",        190.0, "USB3",         "PCIe gen2 x4"    },
    { "Custom...",            0.0, "",             ""                },
};
static constexpr int DEVICE_COUNT = (int)(sizeof(DEVICES) / sizeof(DEVICES[0]));

static dma::TestConfig g_cfg;
static std::string     g_lastError;
static int             g_deviceIdx       = 7;     // default: CaptainDMA 4.1th (190 MB/s)
static float           g_customMBs       = 190.0f;
static bool            g_manualOverride  = false; // false => auto-detect from FPGA_ID when connected
static bool            g_verboseLogging  = false; // gate LeechCore VVV per-TLP trace

// Threshold buckets are relative to the device's expected throughput.
struct VerdictBucket { double pctMin; ImVec4 color; const char* label; };
static const VerdictBucket VERDICTS[] = {
    { 100.0, ImVec4(0.30f, 0.85f, 0.40f, 1.0f), "GREAT" },  // at/above spec
    {  85.0, ImVec4(0.65f, 0.90f, 0.40f, 1.0f), "GOOD"  },  // within tolerance
    {  60.0, ImVec4(0.95f, 0.85f, 0.30f, 1.0f), "OK"    },  // degraded
    {   0.0, ImVec4(0.95f, 0.30f, 0.30f, 1.0f), "BAD"   },  // broken
};

static const VerdictBucket& bucketFor(double mbps, double expected) {
    double pct = (expected > 0.0) ? (mbps / expected) * 100.0 : 0.0;
    for (auto& b : VERDICTS) if (pct >= b.pctMin) return b;
    return VERDICTS[3];
}
static ImVec4       thresholdColor(double mbps, double expected) { return bucketFor(mbps, expected).color; }
static const char*  thresholdLabel(double mbps, double expected) { return bucketFor(mbps, expected).label; }

static void drawConnectionPanel(dma::Engine& eng) {
    ImGui::SeparatorText("Connection");
    const auto& info = eng.info();

    if (!eng.isConnected()) {
        ImGui::TextColored(ImVec4(0.95f, 0.55f, 0.55f, 1.0f), "Disconnected");
        if (!g_lastError.empty()) {
            ImGui::TextWrapped("Last error: %s", g_lastError.c_str());
        }
        if (ImGui::Checkbox("Verbose firmware logging", &g_verboseLogging)) {
            eng.setVerbose(g_verboseLogging);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip(
                "Enable LeechCore's per-TLP RX/TX trace (PRINTF_VVV).\n"
                "Useful for diagnosing firmware issues, but can write\n"
                "megabytes per second to dma-speed-test.log during tests.\n"
                "Connect / reconnect for the change to take effect.");
        }
        if (g_verboseLogging) {
            ImGui::TextColored(ImVec4(0.98f, 0.75f, 0.30f, 1.0f),
                "WARNING: verbose logging degrades the speed test.");
            ImGui::TextColored(ImVec4(0.98f, 0.75f, 0.30f, 1.0f),
                "Use for debugging only - turn off for accurate results.");
        }
        if (ImGui::Button("Connect to FPGA", ImVec2(180, 30))) {
            g_lastError.clear();
            eng.setVerbose(g_verboseLogging);
            if (!eng.connect(g_lastError) && g_lastError.empty()) {
                g_lastError = "Unknown error";
            }
        }
        return;
    }

    ImGui::TextColored(ImVec4(0.40f, 0.90f, 0.50f, 1.0f), "Connected  [%s]", info.deviceString.c_str());
    ImGui::Text("PCIe   : %02X:%02X.%X",
                (info.deviceId >> 8) & 0xFF,
                (info.deviceId >> 3) & 0x1F,
                (info.deviceId >> 0) & 0x07);
    ImGui::Text("FPGA ID: 0x%llX", (unsigned long long)info.fpgaId);
    ImGui::Text("FW     : %u.%u", info.versionMajor, info.versionMinor);
    ImGui::Text("RX/TX  : %u / %u bytes max", info.maxSizeRx, info.maxSizeTx);
    ImGui::Text("Algo   : %s  %s",
                info.algoTiny ? "tiny" : "default",
                info.algoSync ? "sync" : "async");

    ImGui::Spacing();
    if (ImGui::Checkbox("Verbose firmware logging", &g_verboseLogging)) {
        eng.setVerbose(g_verboseLogging);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "LeechCore PRINTF_VVV per-TLP trace.\n"
            "Applies on the next connect - reconnect to change.");
    }
    if (g_verboseLogging) {
        ImGui::TextColored(ImVec4(0.98f, 0.75f, 0.30f, 1.0f),
            "WARNING: verbose logging degrades the speed test.");
        ImGui::TextColored(ImVec4(0.98f, 0.75f, 0.30f, 1.0f),
            "Use for debugging only - turn off for accurate results.");
    }
    if (ImGui::Button("Disconnect", ImVec2(180, 26))) {
        eng.disconnect();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(eng.isTesting());
    if (ImGui::Button("Run Diagnostics", ImVec2(180, 26))) {
        eng.runDiagnostics();
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Dump PCIe config space, FPGA options, sample reads and\n"
                          "LeechCore call statistics into the log - useful when\n"
                          "the firmware is misbehaving but the link is up.");
    }
}

static void drawConfigPanel(dma::Engine& eng) {
    ImGui::SeparatorText("Test Configuration");

    // --- Auto-detect / manual override ---
    const bool useAuto = !g_manualOverride && eng.isConnected();
    if (eng.isConnected()) {
        if (useAuto) {
            auto det = dma::detectProfile(eng.info());
            ImGui::TextUnformatted("Detected:");
            ImGui::SameLine();
            ImVec4 col = det.recognised
                ? ImVec4(0.45f, 0.90f, 0.55f, 1.0f)
                : ImVec4(0.95f, 0.80f, 0.40f, 1.0f);
            ImGui::TextColored(col, "%s", det.name.c_str());
            ImGui::TextDisabled("LeechCore profile: %s  (fpga_id=0x%llX, fw %u.%u)",
                                det.profile.c_str(),
                                (unsigned long long)eng.info().fpgaId,
                                eng.info().versionMajor, eng.info().versionMinor);
            if (!det.notes.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.75f, 0.75f, 0.75f, 1.0f));
                ImGui::TextWrapped("%s", det.notes.c_str());
                ImGui::PopStyleColor();
            }
            ImGui::TextDisabled("Expected: %.0f MB/s", det.expectedMBs);
            g_cfg.expectedMBs = det.expectedMBs;
            g_cfg.deviceName  = det.name;
        } else {
            ImGui::TextDisabled("Auto-detect overridden - pick the device manually below.");
        }
    } else {
        ImGui::TextDisabled("(Not connected - device will be auto-detected on connect.");
        ImGui::TextDisabled(" Use the dropdown below to preview expected throughput.)");
    }

    ImGui::Checkbox("Manual override", &g_manualOverride);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Bypass FPGA-ID detection and pick the device by name.\n"
                          "Useful when multiple boards share the same LeechCore profile,\n"
                          "or when the detected expected MB/s doesn't match your board.");
    }

    // --- Manual dropdown (active when not connected OR override is on) ---
    if (!useAuto) {
        if (ImGui::BeginCombo("Device", DEVICES[g_deviceIdx].name)) {
            for (int i = 0; i < DEVICE_COUNT; ++i) {
                bool sel = (i == g_deviceIdx);
                if (ImGui::Selectable(DEVICES[i].name, sel)) g_deviceIdx = i;
                if (sel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }

        const DeviceProfile& dev = DEVICES[g_deviceIdx];
        const bool isCustom = (dev.expectedMBs == 0.0);
        if (isCustom) {
            ImGui::SliderFloat("Expected (MB/s)", &g_customMBs, 50.0f, 2000.0f, "%.0f");
            g_cfg.expectedMBs = (double)g_customMBs;
            g_cfg.deviceName  = "Custom";
        } else {
            g_cfg.expectedMBs = dev.expectedMBs;
            g_cfg.deviceName  = dev.name;
            ImGui::TextDisabled("Rated: %.0f MB/s   %s   %s",
                                dev.expectedMBs, dev.connection, dev.pcie);
        }
    }

    ImGui::Spacing();

    int duration = (int)g_cfg.durationSeconds;
    ImGui::SliderInt("Duration (s)", &duration, 5, 600);
    g_cfg.durationSeconds = (uint32_t)duration;

    static const char* kModeNames[] = {
        "Scatter (random 4 KiB pages)",
        "Large block (single LcRead per call - matches Lone's throughput test)",
    };
    int modeIdx = (int)g_cfg.mode;
    if (ImGui::Combo("Test mode", &modeIdx, kModeNames, IM_ARRAYSIZE(kModeNames))) {
        g_cfg.mode = (dma::TestMode)modeIdx;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Scatter:     LcReadScatter with N 4 KiB pages per call.\n"
            "             Measures small-page / random-access throughput.\n"
            "Large block: single LcRead per call with one big contiguous buffer.\n"
            "             Measures burst throughput - directly comparable to\n"
            "             Lone's DMA Test Tool throughput result.");
    }

    if (g_cfg.mode == dma::TestMode::Scatter) {
        int pages = (int)g_cfg.pagesPerBatch;
        if (ImGui::SliderInt("Pages / batch", &pages, 1, 4096)) {
            g_cfg.pagesPerBatch = (uint32_t)std::max(1, pages);
        }
        ImGui::SameLine();
        ImGui::TextDisabled("(%u KiB / batch)", g_cfg.pagesPerBatch * 4);
    } else {
        int blockKiB = (int)(g_cfg.blockSizeBytes / 1024);
        if (ImGui::SliderInt("Block size (KiB)", &blockKiB, 4, 65536)) {
            g_cfg.blockSizeBytes = (uint32_t)std::max(4, blockKiB) * 1024u;
        }
        ImGui::SameLine();
        ImGui::TextDisabled("(%.1f MiB / read)", g_cfg.blockSizeBytes / (1024.0 * 1024.0));
    }

    float dropoutPct = (float)g_cfg.dropoutPercent;
    ImGui::SliderFloat("Drop-out threshold (% of expected)", &dropoutPct, 10.0f, 95.0f, "%.0f%%");
    g_cfg.dropoutPercent = (double)dropoutPct;
    ImGui::SameLine();
    ImGui::TextDisabled("(< %.0f MB/s)", g_cfg.expectedMBs * dropoutPct / 100.0);

    ImGui::Checkbox("Randomize physical addresses", &g_cfg.randomize);

    static char baseBuf [32] = "0x10000";
    static char rangeBuf[32] = "0x40000000";
    ImGui::InputText("Base phys addr",  baseBuf,  sizeof(baseBuf),  ImGuiInputTextFlags_CharsHexadecimal);
    ImGui::InputText("Range (bytes)",   rangeBuf, sizeof(rangeBuf), ImGuiInputTextFlags_CharsHexadecimal);
    g_cfg.physBaseAddr   = std::strtoull(baseBuf,  nullptr, 16);
    g_cfg.physRangeBytes = std::strtoull(rangeBuf, nullptr, 16);
    if (g_cfg.physRangeBytes == 0) g_cfg.physRangeBytes = 0x40000000ULL;

    ImGui::Spacing();
    const bool canStart = eng.isConnected() && !eng.isTesting();
    ImGui::BeginDisabled(!canStart);
    if (ImGui::Button("Start Test", ImVec2(140, 30))) {
        eng.startTest(g_cfg);
    }
    ImGui::EndDisabled();

    ImGui::SameLine();
    ImGui::BeginDisabled(!eng.isTesting());
    if (ImGui::Button("Stop", ImVec2(140, 30))) {
        eng.stopTest();
    }
    ImGui::EndDisabled();
}

static void drawLiveResults(const dma::TestSnapshot& snap, const dma::TestConfig& cfg) {
    ImGui::SeparatorText("Live Results");

    ImVec4 col = thresholdColor(snap.currentMBs, cfg.expectedMBs);
    char big[64];
    std::snprintf(big, sizeof(big), "%.1f MB/s", snap.currentMBs);

    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::SetWindowFontScale(2.4f);
    ImGui::TextUnformatted(big);
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopStyleColor();

    ImGui::SameLine();
    double pct = (cfg.expectedMBs > 0.0) ? (snap.currentMBs / cfg.expectedMBs) * 100.0 : 0.0;
    ImGui::TextColored(col, "  [%s]  %.0f%% of expected (%.0f MB/s)",
                       thresholdLabel(snap.currentMBs, cfg.expectedMBs),
                       pct, cfg.expectedMBs);

    float progress = 0.0f;
    if (cfg.durationSeconds > 0) {
        progress = (float)std::min(1.0, snap.elapsedSec / (double)cfg.durationSeconds);
    } else if (snap.running) {
        progress = 0.0f;
    }
    char progLabel[64];
    std::snprintf(progLabel, sizeof(progLabel), "%.1fs / %us", snap.elapsedSec, cfg.durationSeconds);
    ImGui::ProgressBar(progress, ImVec2(-FLT_MIN, 18), progLabel);

    ImGui::Columns(4, "stats", false);
    ImGui::Text("Average");  ImGui::Text("%.1f MB/s", snap.averageMBs); ImGui::NextColumn();
    ImGui::Text("Peak");     ImGui::Text("%.1f MB/s", snap.peakMBs);    ImGui::NextColumn();
    ImGui::Text("Min");      ImGui::Text("%.1f MB/s", snap.minMBs);     ImGui::NextColumn();
    ImGui::Text("Drop-outs");ImGui::Text("%u",        snap.dropouts);   ImGui::NextColumn();

    ImGui::NextColumn();
    ImGui::Text("Data read");
    ImGui::Text("%.1f MiB", snap.bytesRead / 1048576.0); ImGui::NextColumn();
    ImGui::Text("Pages OK");
    ImGui::Text("%llu", (unsigned long long)snap.pagesRead); ImGui::NextColumn();
    ImGui::Text("Pages failed");
    ImGui::Text("%llu", (unsigned long long)snap.pagesFailed); ImGui::NextColumn();
    ImGui::Text("Status");
    ImGui::TextColored(snap.running ? ImVec4(0.4f,0.9f,0.5f,1.0f) : ImVec4(0.7f,0.7f,0.7f,1.0f),
                       snap.running ? "Running" : "Idle");
    ImGui::Columns(1);
}

static void drawHistoryPlot(const dma::TestSnapshot& snap, const dma::TestConfig& cfg) {
    ImGui::SeparatorText("MB/s history");
    if (snap.history.empty()) {
        ImGui::TextDisabled("(no samples yet)");
        return;
    }
    std::vector<float> values;
    values.reserve(snap.history.size());
    float vmax = 0.0f;
    for (auto& s : snap.history) {
        values.push_back((float)s.mbps);
        if ((float)s.mbps > vmax) vmax = (float)s.mbps;
    }
    // Scale y-axis to ~120% of expected so the "rated" line sits at the
    // visual ~85% mark - but expand if real readings exceed expected.
    float scale = std::max(vmax, (float)cfg.expectedMBs) * 1.2f;
    if (scale < 100.0f) scale = 100.0f;
    char overlay[80];
    std::snprintf(overlay, sizeof(overlay), "now %.1f  /  rated %.0f  /  peak %.1f",
                  snap.currentMBs, cfg.expectedMBs, snap.peakMBs);
    ImGui::PlotLines("##mbs", values.data(), (int)values.size(), 0,
                     overlay, 0.0f, scale, ImVec2(-FLT_MIN, 120));

    // Verdict scale legend (relative to device's expected throughput)
    ImGui::TextColored(VERDICTS[0].color, "Great >=100%%"); ImGui::SameLine();
    ImGui::TextColored(VERDICTS[1].color, "  Good >=85%%"); ImGui::SameLine();
    ImGui::TextColored(VERDICTS[2].color, "  OK >=60%%");   ImGui::SameLine();
    ImGui::TextColored(VERDICTS[3].color, "  Bad <60%%");
}

static void drawLog(const dma::TestSnapshot& snap) {
    ImGui::SeparatorText("Log");
    ImGui::BeginChild("log", ImVec2(0, 140), true, ImGuiWindowFlags_HorizontalScrollbar);
    for (auto& l : snap.log) ImGui::TextUnformatted(l.c_str());
    if (!snap.log.empty()) ImGui::SetScrollHereY(1.0f);
    ImGui::EndChild();
}

static void drawUpdateBanner(upd::Updater& updater) {
    auto u = updater.snapshot();
    if (u.state != upd::State::UpdateAvailable || u.dismissed) return;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.25f, 0.18f, 0.05f, 1.0f));
    ImGui::BeginChild("update_banner", ImVec2(0, 36), true,
                      ImGuiWindowFlags_NoScrollbar);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(ImVec4(0.98f, 0.85f, 0.35f, 1.0f),
                       "Update available:  %s  -->  %s",
                       u.currentVersion.c_str(), u.latestVersion.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("Open release page")) {
        upd::openUrl(u.releaseUrl);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Dismiss")) {
        updater.dismiss();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::Spacing();
}

static void drawFooter() {
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextDisabled("dma-speed-test  %s", DMA_SPEED_TEST_VERSION);
}

void draw(dma::Engine& engine, upd::Updater& updater) {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("DMA Speed Test", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                 ImGuiWindowFlags_NoMove     | ImGuiWindowFlags_NoCollapse |
                 ImGuiWindowFlags_NoBringToFrontOnFocus);

    drawUpdateBanner(updater);

    drawConnectionPanel(engine);
    ImGui::Spacing();
    drawConfigPanel(engine);
    ImGui::Spacing();

    auto snap = engine.snapshot();
    drawLiveResults(snap, g_cfg);
    ImGui::Spacing();
    drawHistoryPlot(snap, g_cfg);
    ImGui::Spacing();
    drawLog(snap);

    drawFooter();

    ImGui::End();
}

} // namespace gui
