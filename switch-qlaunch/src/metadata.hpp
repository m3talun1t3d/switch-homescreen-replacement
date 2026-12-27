#pragma once

#include "types.hpp"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace monolith {

struct GameMetadataRecord {
    std::string titleIdHex;
    std::string name;
    std::string description;
    std::string publisher;
    std::string genre;
    std::string releaseYear;
    int players = 0;
    std::string bannerPath;
    std::string boxArtPath;
};

// Synchronously load cached metadata + cached banner/box art from SD card (fast, offline)
bool loadCachedGameMetadata(const std::string& titleIdHex, GameMetadataRecord& out);

class GameMetadataClient {
public:
    GameMetadataClient() = default;
    ~GameMetadataClient();

    // Start background sync for any installed games missing real description, banner, or box art.
    // Set forceRefresh=true to re-fetch even if already cached.
    void syncAsync(const std::string& pcServerUrl, const std::vector<GameEntry>& games, bool forceRefresh = false);
    // Download & cache missing HD banners + box art for Home Network (PC) catalog games
    void syncLanArtAsync(const std::string& pcServerUrl, const std::vector<LanGameEntry>& lanGames);
    void stop();

    // Drain newly fetched metadata/artwork records to apply live on the UI thread
    std::vector<GameMetadataRecord> consumeUpdates();

    bool isSyncing() const { return m_syncing.load(); }
    int syncedCount() const { return m_syncedCount.load(); }
    int totalToSync() const { return m_totalToSync.load(); }

private:
    std::atomic<bool> m_stop { false };
    std::atomic<bool> m_lanStop { false };
    std::atomic<bool> m_syncing { false };
    std::atomic<int> m_syncedCount { 0 };
    std::atomic<int> m_totalToSync { 0 };
    std::thread m_worker;
    std::thread m_lanWorker;

    mutable std::mutex m_mutex;
    std::vector<GameMetadataRecord> m_updates;
};

} // namespace monolith
