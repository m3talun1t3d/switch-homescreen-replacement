#pragma once

#include "types.hpp"

#include <atomic>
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

    // Queue a locally stored or web-uploaded file (.nsp/.nsz/.xci/.xcz)
    void enqueueLocalFile(const std::string& title, const std::string& localPath, u64 sizeBytes, bool installToNand, bool deleteAfterInstall = true);

    // Cancel controls (aborts active HTTP stream & cleans up NCM placeholder immediately)
    void cancelActiveJob();
    void cancelAllJobs();
    void clearFinishedJobs();

    // Thread-safe snapshots for UI
    std::vector<InstallJob> getJobsSnapshot() const;
    bool getActiveJob(InstallJob& out) const;
    bool hasActiveOrQueuedJobs() const;
    bool isServerRunning() const { return m_running.load(); }
    void togglePaused() { m_paused.store(!m_paused.load()); }
    bool isPaused() const { return m_paused.load(); }

    // Returns true once whenever a game finishes installing so UI can rescan titles
    bool consumeTitlesChangedFlag();

private:
    void updateWakeFlagFile();
    void httpServerLoop(int port);
    void handleHttpClient(int clientFd);
    void workerLoop();

    // Direct streaming NSP installer (works from HTTP Range URL with ZERO SD temp file, or from local file)
    bool installNsp(InstallJob& job, const std::string& httpUrl, const std::string& localPath, std::string& outErr);
    void updateJobState(const std::string& jobId, float progress, float speedMBs, const std::string& stage, u64 doneBytes = 0, u64 totalBytes = 0);

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_paused{false};
    std::atomic<bool> m_titlesChanged{false};
    std::atomic<bool> m_cancelActive{false};
    std::atomic<int>  m_activeUploads{0};
    int m_serverFd = -1;

    mutable std::mutex m_mutex;
    std::vector<InstallJob> m_jobs;
    std::thread m_httpThread;
    std::thread m_workerThread;
};

} // namespace monolith
