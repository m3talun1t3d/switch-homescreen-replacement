#pragma once

#include "types.hpp"

#include <vector>

namespace monolith {

void initSystemServices();
void exitSystemServices();

// Refreshes Wi-Fi IP, battery, brightness, Bluetooth, TV, sleep, console info, and SD/NAND free space
SystemStatus querySystemStatus();

// Display & Audio controls
bool adjustBrightness(float delta, float* outNewLevel = nullptr);
bool toggleAutoBrightness(bool* outNewState = nullptr);
bool cycleTvResolution(int* outNewMode = nullptr);
bool cycleTvRgbRange(int* outNewRange = nullptr);
bool toggleTvMatchPower(bool* outNewState = nullptr);
bool toggleTvBurnInReduction(bool* outNewState = nullptr);
bool toggleTouchSensitivity(int* outNewMode = nullptr);
bool toggleSpeakerAutoMute(bool* outNewState = nullptr);

// Sleep, Battery, Clock & Wireless controls
bool cycleHandheldSleepPlan(int* outNewPlan = nullptr);
bool cycleDockedSleepPlan(int* outNewPlan = nullptr);
bool toggleSleepWhileMedia(bool* outNewState = nullptr);
bool toggleWakeOnPowerChange(bool* outNewState = nullptr);
bool toggleShowBatteryPercent(bool* outNewState = nullptr);
bool toggleClockAutoSync(bool* outNewState = nullptr);
bool toggleWifiRadio(bool* outNewState = nullptr);
bool toggleBluetooth(bool* outNewState = nullptr);
bool toggleNfc(bool* outNewState = nullptr);
bool togglePrimaryAlbumStorage(bool* outOnSd = nullptr);

// Software & Data Management
std::vector<SoftwareStorageEntry> scanSoftwareStorage(const std::vector<GameEntry>& games);
Result deleteSoftwareCompletely(u64 titleId);
Result archiveSoftware(u64 titleId);
Result cleanupRedundantSoftware();

// Save Data Management
std::vector<SaveDataEntry> scanSaveDataEntries(const std::vector<GameEntry>& games,
                                               const std::vector<UserProfileEntry>& users);
Result deleteSaveDataEntry(const SaveDataEntry& entry);

// Atmosphere Sysmodules Management (live start/stop via pm:shell + boot2.flag toggle)
std::vector<SysmoduleEntry> scanSysmodules();
Result startSysmodule(u64 programId);
Result stopSysmodule(u64 programId);
bool setSysmoduleBootFlag(const std::string& folderName, bool enable);

// Native Nintendo Switch Library Applets
Result openWifiSetupApplet();
Result openControllersApplet();
Result openAlbumApplet();
Result openUserProfileApplet();

// Native Switch on-screen keyboard prompts
bool promptPcServerUrl(const std::string& currentUrl, std::string& outNormalizedUrl);
bool promptConsoleNickname(const std::string& currentName, std::string& outNewName);

// Formatting helper for storage/save sizes
std::string formatByteSize(u64 bytes);

// Power & Hekate Bootloader
Result enterSleepMode();
Result rebootToHekate();
Result rebootConsole();
Result shutdownConsole();

} // namespace monolith
