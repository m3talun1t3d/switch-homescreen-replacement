#pragma once

#include "types.hpp"

#include <vector>

namespace monolith {

std::string formatTitleIdHex(u64 tid);
u64 parseTitleIdHex(const std::string& hex);

// Enumerates all installed Horizon OS titles via ns service (accelerated by SD binary cache)
std::vector<GameEntry> scanInstalledGames(const AppConfig& cfg);
void saveTitlesCache(const std::vector<GameEntry>& games);
void invalidateTitlesCache();

// Queries exact installed Base IDs, Update versions, and DLC IDs for smart LAN update detection
InstalledInventory scanInstalledInventory(const std::vector<GameEntry>& games);

// Enumerates sdmc:/switch/*.nro (and 1 subfolder deep) with real NRO ASET metadata
std::vector<HomebrewEntry> scanHomebrewApps();

// Enumerates all Nintendo Switch user profiles (real nicknames & JPEG avatars)
std::vector<UserProfileEntry> scanUserProfiles(int* outDefaultIdx = nullptr);
void saveLastSelectedUser(AccountUid uid);

// Launches an installed Switch title
Result launchSwitchGame(u64 titleId);

// Launches a Homebrew .nro app
Result launchHomebrewNro(const std::string& nroPath);

// Frees SDL textures cleanly
void freeGameTextures(std::vector<GameEntry>& games);
void freeHomebrewTextures(std::vector<HomebrewEntry>& apps);
void freeUserTextures(std::vector<UserProfileEntry>& users);

} // namespace monolith
