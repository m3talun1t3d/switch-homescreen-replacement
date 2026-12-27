#pragma once

#include <switch.h>
#include <SDL2/SDL.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace monolith {

enum class PageId {
    Home = 0,
    Games,
    Homebrew,
    Install,
    Files,
    System
};

struct GameEntry {
    u64 titleId = 0;
    std::string titleIdHex;
    std::string name;
    std::string publisher;
    std::string displayVersion;
    std::string genre;
    std::string releaseYear;
    int players = 0;
    std::string description;
    bool hasRealMeta = false;
    bool favorite = false;

    std::vector<u8> iconJpeg;        // Optional in-memory 256x256 JPEG (empty when loaded from SD cache to save RAM)
    std::string iconCachePath;       // Cached icon JPEG on SD (sdmc:/monolith/cache/icons/<TID>.jpg)
    std::string customArtPath;       // Cached 16:9 HD eShop banner (sdmc:/monolith/art/<TID>_banner.jpg or <TID>.jpg)
    std::string boxArtPath;          // Cached HD official box art (sdmc:/monolith/art/<TID>_box.jpg)
    SDL_Texture* cardTex = nullptr;  // Pre-rendered rounded 16:9 cinema card texture
    SDL_Texture* heroTex = nullptr;  // Pre-rendered lush 1280x720 full-bleed hero texture
    SDL_Texture* boxArtTex = nullptr;// Pre-rendered rounded HD box art cover for hero showcase
    SDL_Color accentColor = {56, 189, 248, 255};
};

struct HomebrewEntry {
    std::string name;
    std::string author;
    std::string version;
    std::string nroPath;
    std::string category;
    std::string description;

    std::vector<u8> iconJpeg;       // Embedded JPEG icon from NRO ASET section
    SDL_Texture* tileTex = nullptr; // Pre-rendered gradient developer tile texture
    SDL_Texture* heroTex = nullptr; // Full-bleed atmospheric backdrop
    SDL_Color cardColor = {51, 65, 85, 255};
};

struct UserProfileEntry {
    AccountUid uid {};
    std::string nickname;
    std::vector<u8> iconJpeg;        // Real Switch user avatar JPEG (character or Mii)
    SDL_Texture* avatarTex = nullptr;// Pre-rendered rounded portrait avatar texture
    SDL_Color accentColor = {56, 189, 248, 255};
};

struct InstalledInventory {
    std::unordered_set<u64> baseIds;
    std::unordered_map<u64, u32> patchVersions; // baseId -> installed patch version
    std::unordered_set<u64> dlcIds;
};

struct LanContentFile {
    u64 titleId = 0;
    std::string titleIdHex;
    std::string kind;   // "base", "update", "dlc"
    u32 version = 0;
    u64 sizeBytes = 0;
    std::string ext;
    std::string urlPath;
};

enum class LanInstallState {
    NotInstalled,
    UpdateAvailable,
    UpToDate
};

struct LanGameEntry {
    std::string baseTitleIdHex;
    std::string artIdHex;
    u64 baseTitleId = 0;
    std::string title;
    std::string publisher;
    std::string genre;
    std::string releaseYear;
    int players = 0;
    std::string description;
    std::string bannerPath;
    std::string boxArtPath;
    SDL_Color accentColor = {56, 189, 248, 255};
    bool hasBase = false;
    bool hasUpdate = false;
    u32 updateVersion = 0;
    int dlcCount = 0;
    u64 totalSizeBytes = 0;
    double sizeGB = 0.0;

    std::vector<LanContentFile> files;
    std::vector<LanContentFile> missingFiles;
    double missingSizeGB = 0.0;
    LanInstallState state = LanInstallState::NotInstalled;
    std::string statusBadge = "Not Installed";
    std::string contentSummary;
};

enum class JobStatus {
    Queued,
    Active,
    Done,
    Failed
};

struct InstallJob {
    std::string id;
    std::string title;
    std::string sourceUrl;    // Full HTTP URL if LAN pull
    std::string localFile;    // Temp file path if Web browser upload
    std::string sourceLabel;  // "Home Network" or "Web Upload"
    std::string stageText;
    u64 totalBytes = 0;
    u64 doneBytes = 0;
    float progress = 0.0f;    // 0..100
    float speedMBs = 0.0f;
    bool installToNand = false;
    bool deleteAfterInstall = false;
    JobStatus status = JobStatus::Queued;
};

struct AppConfig {
    std::string pcServerUrl = "http://192.168.1.100:8099";
    int webUploadPort = 8080;
    int ftpPort = 5000;
    bool ftpEnabled = false;
    bool installToNand = false;
    bool sfxEnabled = true;
    bool bgmEnabled = true;
    bool showHomebrew = true;
    std::unordered_set<std::string> favorites;
};

struct SystemStatus {
    bool wifiConnected = false;
    std::string ipAddress = "0.0.0.0";
    u32 batteryPercent = 100;
    bool charging = false;
    float brightness = 0.8f;
    bool autoBrightness = false;
    bool bluetoothOn = true;
    bool wifiRadioOn = true;
    bool nfcOn = true;
    int tvResolution = 0;       // 0=Auto, 1=1080p, 2=720p
    int tvRgbRange = 0;         // 0=Auto, 1=Full, 2=Limited
    bool tvMatchPower = true;
    bool tvBurnInReduction = true;
    int touchSensitivity = 1;   // 0=Stylus, 1=Standard
    bool speakerAutoMute = true;
    int handheldSleepPlan = 3;  // 0..5 (1m,3m,5m,10m,30m,Never)
    int dockedSleepPlan = 0;    // 0..5 (1h,2h,3h,6h,12h,Never)
    bool sleepWhileMedia = true;
    bool wakeOnPowerChange = true;
    bool showBatteryPercent = true;
    bool clockAutoSync = true;
    bool albumOnSd = true;
    std::string firmwareVersion = "Unknown";
    std::string consoleModel = "Nintendo Switch";
    std::string consoleNickname = "Nintendo Switch";
    std::string serialNumber;
    double sdFreeGB = 0.0;
    double sdTotalGB = 0.0;
    double nandFreeGB = 0.0;
    double nandTotalGB = 0.0;
};

struct SoftwareStorageEntry {
    u64 titleId = 0;
    std::string titleIdHex;
    std::string name;
    std::string publisher;
    std::string displayVersion;
    std::string storageLocation; // "microSD Card" / "Console Storage" / "Game Card"
    u64 sizeBytes = 0;
};

struct SaveDataEntry {
    u64 saveDataId = 0;
    u64 applicationId = 0;
    std::string titleIdHex;
    std::string gameName;
    std::string ownerLabel;      // User nickname or "Device" / "Cache" / "BCAT"
    std::string typeLabel;       // "User Save" / "Device Save" / "Cache" / "BCAT"
    u8 saveDataType = 0;
    u8 saveDataSpaceId = 0;
    u16 saveDataIndex = 0;
    AccountUid uid {};
    u64 sizeBytes = 0;
};

struct SaveBackupEntry {
    std::string label;           // e.g. "Nic_20261227_221500" or "[JKSV] backup1"
    std::string folderPath;      // Full sdmc:/ path to backup directory
    std::string sourceTag;       // "Monolith" or "JKSV"
};

struct SysmoduleEntry {
    u64 programId = 0;           // 64-bit Program ID from folder name under /atmosphere/contents/
    u64 altProgramId = 0;        // Optional "tid" from toolbox.json if different
    std::string folderName;      // Exact directory name under /atmosphere/contents/
    std::string name;            // Display name from toolbox.json (or folderName)
    std::string version;         // Optional version string from toolbox.json
    bool requiresReboot = false; // Whether toolbox.json marks requires_reboot=true
    bool running = false;        // Currently running in background (pmdmntGetProcessId)
    bool bootEnabled = false;    // flags/boot2.flag exists
};

} // namespace monolith
