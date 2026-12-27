#pragma once

#include "types.hpp"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace monolith {

class LanCatalogClient {
public:
    LanCatalogClient() = default;
    ~LanCatalogClient();

    // Asynchronously fetches grouped <pcServerUrl>/api/catalog.json
    void refreshAsync(const std::string& pcServerUrl, const InstalledInventory& inv);
    void stop();

    // Recomputes Not Installed / Update Available / Installed & missingFiles without network
    void recomputeStatuses(const InstalledInventory& inv);

    bool isLoading() const { return m_loading.load(); }
    bool isConnected() const { return m_connected.load(); }
    uint64_t generation() const { return m_generation.load(); }
    std::string statusMessage() const;
    std::vector<LanGameEntry> games() const;

private:
    void parseCatalogJson(const std::string& json, const InstalledInventory& inv);
    static void evaluateGameStatus(LanGameEntry& g, const InstalledInventory& inv);

    mutable std::mutex m_mutex;
    std::vector<LanGameEntry> m_games;
    std::string m_status = "Press Y to scan your PC games folder";
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_loading{false};
    std::atomic<bool> m_connected{false};
    std::atomic<uint64_t> m_generation{0};
    std::thread m_worker;
};

} // namespace monolith
