#pragma once

#include "types.hpp"

#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace monolith {

class BackgroundInstaller {
public:
    BackgroundInstaller() = default;
    ~BackgroundInstaller();

    void start(int webPort = 8080);
    void stop();

    // Queues ONLY the missing (not yet installed) files for a grouped PC game (never overwrites!)
    int enqueueMissingLanContent(const std::string& pcServerUrl, const LanGameEntry& game, bool installToNand);

    // Queue a locally uploaded file from the embedded Web Browser Uploader
    void enqueueLocalFile(const std::string& title, const std::string& localPath, u64 sizeBytes, bool installToNand);

    // Thread-safe snapshots for UI
    std::vector<InstallJob> getJobsSnapshot() const;
    bool getActiveJob(InstallJob& out) const;
    bool isServerRunning() const { return m_running.load(); }
    void togglePaused() { m_paused.store(!m_paused.load()); }
    bool isPaused() const { return m_paused.load(); }

    // Returns true once whenever a game finishes installing so UI can rescan titles
    bool consumeTitlesChangedFlag();

private:
    void httpServerLoop(int port);
    void handleHttpClient(int clientFd);
    void workerLoop();
    bool installNspFile(InstallJob& job, const std::string& nspPath);
    bool downloadToTemp(InstallJob& job, const std::string& tempPath);

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_paused{false};
    std::atomic<bool> m_titlesChanged{false};
    int m_serverFd = -1;

    mutable std::mutex m_mutex;
    std::vector<InstallJob> m_jobs;
    std::thread m_httpThread;
    std::thread m_workerThread;
};

} // namespace monolith
