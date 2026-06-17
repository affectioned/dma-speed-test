#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

namespace upd {

enum class State {
    Idle,             // not started
    Checking,         // request in flight
    UpToDate,         // running >= latest
    UpdateAvailable,  // running < latest
    CheckFailed       // network/parse error; not surfaced loudly
};

struct Result {
    State        state           = State::Idle;
    std::string  currentVersion;  // embedded at build time
    std::string  latestVersion;   // from GitHub
    std::string  releaseUrl;      // page to send the user to
    std::string  error;
    bool         dismissed       = false;
};

class Updater {
public:
    Updater();
    ~Updater();

    // Kick off the background check. No-op if already running or completed.
    void start();

    // Hide the banner for this session.
    void dismiss();

    // Thread-safe copy of current state.
    Result snapshot() const;

private:
    void worker();

    std::thread        m_thread;
    std::atomic<bool>  m_started{false};
    mutable std::mutex m_mtx;
    Result             m_result;
};

// Open a URL in the user's default browser/handler. Cross-platform.
void openUrl(const std::string& url);

} // namespace upd
