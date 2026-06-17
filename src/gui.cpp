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

static dma::TestConfig g_cfg;
static std::string     g_lastError;

static ImVec4 thresholdColor(double mbps) {
    if (mbps >= 150.0) return ImVec4(0.30f, 0.85f, 0.40f, 1.0f); // great
    if (mbps >= 100.0) return ImVec4(0.95f, 0.85f, 0.30f, 1.0f); // good
    if (mbps >=  60.0) return ImVec4(0.95f, 0.60f, 0.25f, 1.0f); // ok
    return ImVec4(0.95f, 0.30f, 0.30f, 1.0f);                    // bad
}
static const char* thresholdLabel(double mbps) {
    if (mbps >= 150.0) return "GREAT";
    if (mbps >= 100.0) return "GOOD";
    if (mbps >=  60.0) return "OK";
    return "BAD";
}

static void drawConnectionPanel(dma::Engine& eng) {
    ImGui::SeparatorText("Connection");
    const auto& info = eng.info();

    if (!eng.isConnected()) {
        ImGui::TextColored(ImVec4(0.95f, 0.55f, 0.55f, 1.0f), "Disconnected");
        if (!g_lastError.empty()) {
            ImGui::TextWrapped("Last error: %s", g_lastError.c_str());
        }
        if (ImGui::Button("Connect to FPGA", ImVec2(180, 30))) {
            g_lastError.clear();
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
    if (ImGui::Button("Disconnect", ImVec2(180, 26))) {
        eng.disconnect();
    }
}

static void drawConfigPanel(dma::Engine& eng) {
    ImGui::SeparatorText("Test Configuration");

    int duration = (int)g_cfg.durationSeconds;
    ImGui::SliderInt("Duration (s)", &duration, 5, 600);
    g_cfg.durationSeconds = (uint32_t)duration;

    int pages = (int)g_cfg.pagesPerBatch;
    if (ImGui::SliderInt("Pages / batch", &pages, 1, 4096)) {
        g_cfg.pagesPerBatch = (uint32_t)std::max(1, pages);
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(%u KiB / batch)", g_cfg.pagesPerBatch * 4);

    float dropout = (float)g_cfg.dropoutMBs;
    ImGui::SliderFloat("Drop-out threshold (MB/s)", &dropout, 10.0f, 200.0f, "%.0f");
    g_cfg.dropoutMBs = (double)dropout;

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

    ImVec4 col = thresholdColor(snap.currentMBs);
    char big[64];
    std::snprintf(big, sizeof(big), "%.1f MB/s", snap.currentMBs);

    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::SetWindowFontScale(2.4f);
    ImGui::TextUnformatted(big);
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopStyleColor();

    ImGui::SameLine();
    ImGui::TextColored(col, "  [%s]", thresholdLabel(snap.currentMBs));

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

static void drawHistoryPlot(const dma::TestSnapshot& snap) {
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
    if (vmax < 100.0f) vmax = 100.0f;
    char overlay[64];
    std::snprintf(overlay, sizeof(overlay), "now %.1f / peak %.1f", snap.currentMBs, snap.peakMBs);
    ImGui::PlotLines("##mbs", values.data(), (int)values.size(), 0,
                     overlay, 0.0f, vmax * 1.1f, ImVec2(-FLT_MIN, 120));

    // threshold reference lines drawn via overlay text
    ImGui::TextColored(ImVec4(0.30f,0.85f,0.40f,1.0f), "Great >=150"); ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.95f,0.85f,0.30f,1.0f), "  Good >=100"); ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.95f,0.60f,0.25f,1.0f), "  OK >=60");    ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.95f,0.30f,0.30f,1.0f), "  Bad <60");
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
    drawHistoryPlot(snap);
    ImGui::Spacing();
    drawLog(snap);

    drawFooter();

    ImGui::End();
}

} // namespace gui
