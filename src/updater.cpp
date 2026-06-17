#include "updater.h"

#if defined(_WIN32)
  #include <windows.h>
  #include <shellapi.h>
#else
  #include <cstdlib>
  #include <sys/wait.h>
  #include <unistd.h>
#endif

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <vector>

#ifndef DMA_SPEED_TEST_VERSION
  #define DMA_SPEED_TEST_VERSION "dev"
#endif
#ifndef DMA_SPEED_TEST_REPO
  #define DMA_SPEED_TEST_REPO "affectioned/dma-speed-test"
#endif

namespace upd {

// --- Helpers -----------------------------------------------------------------

static std::string tempFilePath(const char* suffix) {
#if defined(_WIN32)
    char dir[MAX_PATH];
    DWORD n = GetTempPathA(MAX_PATH, dir);
    if (n == 0) std::strcpy(dir, ".\\");
    char path[MAX_PATH];
    std::snprintf(path, sizeof(path), "%sdma-speed-test-%lu.%s",
                  dir, (unsigned long)GetCurrentProcessId(), suffix);
    return path;
#else
    char path[256];
    std::snprintf(path, sizeof(path), "/tmp/dma-speed-test-%d.%s",
                  (int)getpid(), suffix);
    return path;
#endif
}

// Strip a leading 'v'/'V' and any '-...'/'+...' suffix; split on '.'; parse ints.
static std::vector<int> parseSemver(const std::string& s) {
    std::string t = s;
    if (!t.empty() && (t[0] == 'v' || t[0] == 'V')) t.erase(0, 1);
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i] == '-' || t[i] == '+') { t.resize(i); break; }
    }
    std::vector<int> out;
    std::string num;
    for (char c : t) {
        if (std::isdigit((unsigned char)c)) {
            num.push_back(c);
        } else if (c == '.') {
            out.push_back(num.empty() ? 0 : std::atoi(num.c_str()));
            num.clear();
        } else {
            break;
        }
    }
    if (!num.empty()) out.push_back(std::atoi(num.c_str()));
    return out;
}

// returns <0 if a<b, 0 if equal, >0 if a>b
static int cmpVersions(const std::string& a, const std::string& b) {
    auto va = parseSemver(a);
    auto vb = parseSemver(b);
    for (size_t i = 0; i < va.size() || i < vb.size(); ++i) {
        int ai = (i < va.size()) ? va[i] : 0;
        int bi = (i < vb.size()) ? vb[i] : 0;
        if (ai != bi) return ai - bi;
    }
    return 0;
}

// Spawn `curl` to download `url` to `outFile`. Returns true on success
// (curl exited 0 and the file is non-empty). Hidden on Windows.
static bool curlDownload(const std::string& url, const std::string& outFile) {
#if defined(_WIN32)
    std::string cmd =
        "curl.exe -sLo \"" + outFile + "\" "
        "--max-time 5 "
        "-A \"dma-speed-test/" DMA_SPEED_TEST_VERSION "\" "
        "-H \"Accept: application/vnd.github+json\" "
        "\"" + url + "\"";
    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    BOOL ok = CreateProcessA(nullptr, cmd.data(),
                             nullptr, nullptr, FALSE,
                             CREATE_NO_WINDOW,
                             nullptr, nullptr, &si, &pi);
    if (!ok) return false;
    WaitForSingleObject(pi.hProcess, 10000);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (exitCode != 0) return false;
#else
    char cmd[2048];
    std::snprintf(cmd, sizeof(cmd),
        "curl -sLo '%s' --max-time 5 "
        "-A 'dma-speed-test/%s' "
        "-H 'Accept: application/vnd.github+json' "
        "'%s' >/dev/null 2>&1",
        outFile.c_str(), DMA_SPEED_TEST_VERSION, url.c_str());
    int rc = std::system(cmd);
    if (rc != 0) return false;
#endif
    std::ifstream f(outFile, std::ios::binary | std::ios::ate);
    return f.good() && f.tellg() > 0;
}

// Scan JSON text for `"tag_name":"vX.Y.Z"` and return the value.
static std::string extractTagName(const std::string& json) {
    const std::string key = "\"tag_name\"";
    auto p = json.find(key);
    if (p == std::string::npos) return "";
    p = json.find(':', p);
    if (p == std::string::npos) return "";
    p = json.find('"', p);
    if (p == std::string::npos) return "";
    ++p;
    auto end = json.find('"', p);
    if (end == std::string::npos) return "";
    return json.substr(p, end - p);
}

// --- Updater -----------------------------------------------------------------

Updater::Updater() {
    m_result.currentVersion = DMA_SPEED_TEST_VERSION;
}

Updater::~Updater() {
    if (m_thread.joinable()) m_thread.join();
}

void Updater::start() {
    bool expected = false;
    if (!m_started.compare_exchange_strong(expected, true)) return;
    {
        std::lock_guard<std::mutex> lk(m_mtx);
        m_result.state = State::Checking;
    }
    m_thread = std::thread(&Updater::worker, this);
}

void Updater::dismiss() {
    std::lock_guard<std::mutex> lk(m_mtx);
    m_result.dismissed = true;
}

Result Updater::snapshot() const {
    std::lock_guard<std::mutex> lk(m_mtx);
    return m_result;
}

void Updater::worker() {
    const std::string repo = DMA_SPEED_TEST_REPO;
    const std::string url  = "https://api.github.com/repos/" + repo + "/releases/latest";
    const std::string tmp  = tempFilePath("json");

    bool ok = curlDownload(url, tmp);
    std::string body;
    if (ok) {
        std::ifstream f(tmp, std::ios::binary);
        std::stringstream ss; ss << f.rdbuf();
        body = ss.str();
    }
    std::remove(tmp.c_str());

    std::lock_guard<std::mutex> lk(m_mtx);
    if (!ok || body.empty()) {
        m_result.state = State::CheckFailed;
        m_result.error = "network or curl unavailable";
        return;
    }
    std::string tag = extractTagName(body);
    if (tag.empty()) {
        m_result.state = State::CheckFailed;
        m_result.error = "could not parse release tag";
        return;
    }
    m_result.latestVersion = tag;
    m_result.releaseUrl    = "https://github.com/" + repo + "/releases/latest";

    // If the current version is "dev" or any non-semver string, don't claim
    // an update is available - this avoids nagging local dev builds.
    if (m_result.currentVersion == "dev" ||
        parseSemver(m_result.currentVersion).empty()) {
        m_result.state = State::UpToDate;
        return;
    }
    m_result.state = (cmpVersions(m_result.currentVersion, tag) < 0)
                        ? State::UpdateAvailable
                        : State::UpToDate;
}

// --- openUrl -----------------------------------------------------------------

void openUrl(const std::string& url) {
#if defined(_WIN32)
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    // Quote the URL and background the call so it doesn't block the GUI thread.
    std::string cmd = "xdg-open '" + url + "' >/dev/null 2>&1 &";
    int rc = std::system(cmd.c_str());
    (void)rc;
#endif
}

} // namespace upd
