#pragma once

#include <atomic>
#include <string>
#include <thread>

namespace monolith {

class FtpServer {
public:
    FtpServer() = default;
    ~FtpServer();

    bool start(int port = 5000);
    void stop();

    bool isRunning() const { return m_running.load(); }
    int port() const { return m_port; }
    bool hasActiveTransfers() const { return m_activeTransfers.load() > 0; }

private:
    void serverLoop();
    void handleClient(int ctrlFd);

    std::atomic<bool> m_running{false};
    std::atomic<int>  m_activeTransfers{0};
    int m_port = 5000;
    int m_listenFd = -1;
    std::thread m_thread;
};

} // namespace monolith
