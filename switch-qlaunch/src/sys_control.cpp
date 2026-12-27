#include "sys_control.hpp"
#include "titles.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <sstream>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unordered_map>

namespace monolith {

static bool g_lblOk = false;
static bool g_setsysOk = false;
static bool g_psmOk = false;
static bool g_spsmOk = false;

void initSystemServices() {
    g_lblOk    = R_SUCCEEDED(lblInitialize());
    g_setsysOk = R_SUCCEEDED(setsysInitialize());
    g_psmOk    = R_SUCCEEDED(psmInitialize());
    g_spsmOk   = R_SUCCEEDED(spsmInitialize());
    nifmInitialize(NifmServiceType_User);
    accountInitialize(AccountServiceType_System);
    nsInitialize();
    ncmInitialize();
}

void exitSystemServices() {
    ncmExit();
    nsExit();
    accountExit();
    nifmExit();
    if (g_spsmOk) spsmExit();
    if (g_psmOk) psmExit();
    if (g_setsysOk) setsysExit();
    if (g_lblOk) lblExit();
}

static void queryFsFree(const char* path, double& freeGB, double& totalGB) {
    struct statvfs st {};
    if (statvfs(path, &st) == 0) {
        double total = static_cast<double>(st.f_blocks) * static_cast<double>(st.f_frsize);
        double avail = static_cast<double>(st.f_bavail) * static_cast<double>(st.f_frsize);
        totalGB = total / (1024.0 * 1024.0 * 1024.0);
        freeGB  = avail / (1024.0 * 1024.0 * 1024.0);
    }
}

std::string formatByteSize(u64 bytes) {
    char buf[48];
    if (bytes >= 1024ULL * 1024ULL * 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= 1024ULL * 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    }
    return buf;
}

static const char* productModelLabel(SetSysProductModel model) {
    switch (model) {
        case SetSysProductModel_Nx:     return "Switch (Erista)";
        case SetSysProductModel_Iowa:   return "Switch (Mariko / V2)";
        case SetSysProductModel_Hoag:   return "Switch Lite";
        case SetSysProductModel_Aula:   return "Switch OLED";
        default:                        return "Nintendo Switch";
    }
}

SystemStatus querySystemStatus() {
    SystemStatus st;

    // Wi-Fi IP & connectivity
    u32 ip = 0;
    if (R_SUCCEEDED(nifmGetCurrentIpAddress(&ip)) && ip != 0) {
        st.wifiConnected = true;
        struct in_addr addr {};
        addr.s_addr = ip;
        char buf[INET_ADDRSTRLEN] {};
        if (inet_ntop(AF_INET, &addr, buf, sizeof(buf))) {
            st.ipAddress = buf;
        }
    }

    // Battery & charger
    if (g_psmOk) {
        u32 pct = 100;
        if (R_SUCCEEDED(psmGetBatteryChargePercentage(&pct))) st.batteryPercent = pct;
        PsmChargerType ctype = PsmChargerType_Unconnected;
        if (R_SUCCEEDED(psmGetChargerType(&ctype))) st.charging = (ctype != PsmChargerType_Unconnected);
    }

    // Brightness
    if (g_lblOk) {
        float b = 0.8f;
        if (R_SUCCEEDED(lblGetCurrentBrightnessSetting(&b))) st.brightness = b;
    }

    // Comprehensive Horizon OS system settings
    if (g_setsysOk) {
        SetSysBacklightSettingsEx bl {};
        if (R_SUCCEEDED(setsysGetBacklightSettingsEx(&bl))) {
            st.autoBrightness = (bl.auto_brightness_flags & 1u) != 0;
        }

        bool flag = false;
        if (R_SUCCEEDED(setsysGetBluetoothEnableFlag(&flag))) st.bluetoothOn = flag;
        if (R_SUCCEEDED(setsysGetWirelessLanEnableFlag(&flag))) st.wifiRadioOn = flag;
        if (R_SUCCEEDED(setsysGetNfcEnableFlag(&flag))) st.nfcOn = flag;
        if (R_SUCCEEDED(setsysGetSpeakerAutoMuteFlag(&flag))) st.speakerAutoMute = flag;
        if (R_SUCCEEDED(setsysGetBatteryPercentageFlag(&flag))) st.showBatteryPercent = flag;
        if (R_SUCCEEDED(setsysIsUserSystemClockAutomaticCorrectionEnabled(&flag))) st.clockAutoSync = flag;

        SetSysTvSettings tv {};
        if (R_SUCCEEDED(setsysGetTvSettings(&tv))) {
            st.tvResolution      = std::clamp(static_cast<int>(tv.tv_resolution), 0, 2);
            st.tvRgbRange        = std::clamp(static_cast<int>(tv.rgb_range), 0, 2);
            st.tvMatchPower      = (tv.flags & (1u << 0)) != 0;
            st.tvBurnInReduction = (tv.flags & (1u << 1)) != 0;
        }

        SetSysTouchScreenMode tm = SetSysTouchScreenMode_Standard;
        if (R_SUCCEEDED(setsysGetTouchScreenMode(&tm))) {
            st.touchSensitivity = (tm == SetSysTouchScreenMode_Stylus) ? 0 : 1;
        }

        SetSysSleepSettings sleep {};
        if (R_SUCCEEDED(setsysGetSleepSettings(&sleep))) {
            st.handheldSleepPlan = std::clamp(static_cast<int>(sleep.handheld_sleep_plan), 0, 5);
            st.dockedSleepPlan   = std::clamp(static_cast<int>(sleep.console_sleep_plan), 0, 5);
            st.sleepWhileMedia   = (sleep.flags & (1u << 0)) != 0;
            st.wakeOnPowerChange = (sleep.flags & (1u << 1)) != 0;
        }

        SetSysPrimaryAlbumStorage alb = SetSysPrimaryAlbumStorage_SdCard;
        if (R_SUCCEEDED(setsysGetPrimaryAlbumStorage(&alb))) {
            st.albumOnSd = (alb == SetSysPrimaryAlbumStorage_SdCard);
        }

        SetSysFirmwareVersion fw {};
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) {
            char fwBuf[32];
            std::snprintf(fwBuf, sizeof(fwBuf), "%u.%u.%u", fw.major, fw.minor, fw.micro);
            st.firmwareVersion = fwBuf;
        }

        SetSysProductModel model = SetSysProductModel_Invalid;
        if (R_SUCCEEDED(setsysGetProductModel(&model))) {
            st.consoleModel = productModelLabel(model);
        }

        SetSysDeviceNickName nick {};
        if (R_SUCCEEDED(setsysGetDeviceNickname(&nick)) && nick.nickname[0] != '\0') {
            nick.nickname[sizeof(nick.nickname) - 1] = '\0';
            st.consoleNickname = nick.nickname;
        }

        SetSysSerialNumber serial {};
        if (R_SUCCEEDED(setsysGetSerialNumber(&serial)) && serial.number[0] != '\0') {
            serial.number[sizeof(serial.number) - 1] = '\0';
            st.serialNumber = serial.number;
        }
    }

    // microSD space
    queryFsFree("sdmc:/", st.sdFreeGB, st.sdTotalGB);

    // Console NAND user space (via libnx fs)
    s64 nandFree = 0, nandTotal = 0;
    FsFileSystem userFs {};
    if (R_SUCCEEDED(fsOpenBisFileSystem(&userFs, FsBisPartitionId_User, ""))) {
        fsFsGetFreeSpace(&userFs, "/", &nandFree);
        fsFsGetTotalSpace(&userFs, "/", &nandTotal);
        fsFsClose(&userFs);
        st.nandFreeGB  = static_cast<double>(nandFree)  / (1024.0 * 1024.0 * 1024.0);
        st.nandTotalGB = static_cast<double>(nandTotal) / (1024.0 * 1024.0 * 1024.0);
    }

    return st;
}

void pollHudSystemStatus(SystemStatus& st) {
    u32 ip = 0;
    if (R_SUCCEEDED(nifmGetCurrentIpAddress(&ip)) && ip != 0) {
        st.wifiConnected = true;
        struct in_addr addr {};
        addr.s_addr = ip;
        char buf[INET_ADDRSTRLEN] {};
        if (inet_ntop(AF_INET, &addr, buf, sizeof(buf))) {
            st.ipAddress = buf;
        }
    } else {
        st.wifiConnected = false;
    }

    if (g_psmOk) {
        u32 pct = 100;
        if (R_SUCCEEDED(psmGetBatteryChargePercentage(&pct))) st.batteryPercent = pct;
        PsmChargerType ctype = PsmChargerType_Unconnected;
        if (R_SUCCEEDED(psmGetChargerType(&ctype))) st.charging = (ctype != PsmChargerType_Unconnected);
    }
}

bool adjustBrightness(float delta, float* outNewLevel) {
    if (!g_lblOk) return false;
    float cur = 0.8f;
    lblGetCurrentBrightnessSetting(&cur);
    cur += delta;
    if (cur < 0.1f) cur = 0.1f;
    if (cur > 1.0f) cur = 1.0f;
    Result rc = lblSetCurrentBrightnessSetting(cur);
    if (outNewLevel) *outNewLevel = cur;
    return R_SUCCEEDED(rc);
}

bool toggleAutoBrightness(bool* outNewState) {
    if (!g_setsysOk) return false;
    SetSysBacklightSettingsEx bl {};
    if (R_FAILED(setsysGetBacklightSettingsEx(&bl))) return false;
    bool next = (bl.auto_brightness_flags & 1u) == 0;
    if (next) bl.auto_brightness_flags |= 1u;
    else      bl.auto_brightness_flags &= ~1u;
    Result rc = setsysSetBacklightSettingsEx(&bl);
    if (outNewState) *outNewState = next;
    return R_SUCCEEDED(rc);
}

bool cycleTvResolution(int* outNewMode) {
    if (!g_setsysOk) return false;
    SetSysTvSettings tv {};
    if (R_FAILED(setsysGetTvSettings(&tv))) return false;
    s32 next = (tv.tv_resolution + 1) % 3;
    tv.tv_resolution = next;
    Result rc = setsysSetTvSettings(&tv);
    if (outNewMode) *outNewMode = static_cast<int>(next);
    return R_SUCCEEDED(rc);
}

bool cycleTvRgbRange(int* outNewRange) {
    if (!g_setsysOk) return false;
    SetSysTvSettings tv {};
    if (R_FAILED(setsysGetTvSettings(&tv))) return false;
    s32 next = (tv.rgb_range + 1) % 3;
    tv.rgb_range = next;
    Result rc = setsysSetTvSettings(&tv);
    if (outNewRange) *outNewRange = static_cast<int>(next);
    return R_SUCCEEDED(rc);
}

bool toggleTvMatchPower(bool* outNewState) {
    if (!g_setsysOk) return false;
    SetSysTvSettings tv {};
    if (R_FAILED(setsysGetTvSettings(&tv))) return false;
    bool next = (tv.flags & (1u << 0)) == 0;
    if (next) tv.flags |= (1u << 0);
    else      tv.flags &= ~(1u << 0);
    Result rc = setsysSetTvSettings(&tv);
    if (outNewState) *outNewState = next;
    return R_SUCCEEDED(rc);
}

bool toggleTvBurnInReduction(bool* outNewState) {
    if (!g_setsysOk) return false;
    SetSysTvSettings tv {};
    if (R_FAILED(setsysGetTvSettings(&tv))) return false;
    bool next = (tv.flags & (1u << 1)) == 0;
    if (next) tv.flags |= (1u << 1);
    else      tv.flags &= ~(1u << 1);
    Result rc = setsysSetTvSettings(&tv);
    if (outNewState) *outNewState = next;
    return R_SUCCEEDED(rc);
}

bool toggleTouchSensitivity(int* outNewMode) {
    if (!g_setsysOk) return false;
    SetSysTouchScreenMode cur = SetSysTouchScreenMode_Standard;
    setsysGetTouchScreenMode(&cur);
    SetSysTouchScreenMode next = (cur == SetSysTouchScreenMode_Standard)
        ? SetSysTouchScreenMode_Stylus
        : SetSysTouchScreenMode_Standard;
    Result rc = setsysSetTouchScreenMode(next);
    if (outNewMode) *outNewMode = (next == SetSysTouchScreenMode_Stylus) ? 0 : 1;
    return R_SUCCEEDED(rc);
}

bool toggleSpeakerAutoMute(bool* outNewState) {
    if (!g_setsysOk) return false;
    bool cur = true;
    setsysGetSpeakerAutoMuteFlag(&cur);
    bool next = !cur;
    Result rc = setsysSetSpeakerAutoMuteFlag(next);
    if (outNewState) *outNewState = next;
    return R_SUCCEEDED(rc);
}

bool cycleHandheldSleepPlan(int* outNewPlan) {
    if (!g_setsysOk) return false;
    SetSysSleepSettings s {};
    if (R_FAILED(setsysGetSleepSettings(&s))) return false;
    s32 next = (s.handheld_sleep_plan + 1) % 6;
    s.handheld_sleep_plan = next;
    Result rc = setsysSetSleepSettings(&s);
    if (outNewPlan) *outNewPlan = static_cast<int>(next);
    return R_SUCCEEDED(rc);
}

bool cycleDockedSleepPlan(int* outNewPlan) {
    if (!g_setsysOk) return false;
    SetSysSleepSettings s {};
    if (R_FAILED(setsysGetSleepSettings(&s))) return false;
    s32 next = (s.console_sleep_plan + 1) % 6;
    s.console_sleep_plan = next;
    Result rc = setsysSetSleepSettings(&s);
    if (outNewPlan) *outNewPlan = static_cast<int>(next);
    return R_SUCCEEDED(rc);
}

bool toggleSleepWhileMedia(bool* outNewState) {
    if (!g_setsysOk) return false;
    SetSysSleepSettings s {};
    if (R_FAILED(setsysGetSleepSettings(&s))) return false;
    bool next = (s.flags & (1u << 0)) == 0;
    if (next) s.flags |= (1u << 0);
    else      s.flags &= ~(1u << 0);
    Result rc = setsysSetSleepSettings(&s);
    if (outNewState) *outNewState = next;
    return R_SUCCEEDED(rc);
}

bool toggleWakeOnPowerChange(bool* outNewState) {
    if (!g_setsysOk) return false;
    SetSysSleepSettings s {};
    if (R_FAILED(setsysGetSleepSettings(&s))) return false;
    bool next = (s.flags & (1u << 1)) == 0;
    if (next) s.flags |= (1u << 1);
    else      s.flags &= ~(1u << 1);
    Result rc = setsysSetSleepSettings(&s);
    if (outNewState) *outNewState = next;
    return R_SUCCEEDED(rc);
}

bool toggleShowBatteryPercent(bool* outNewState) {
    if (!g_setsysOk) return false;
    bool cur = true;
    setsysGetBatteryPercentageFlag(&cur);
    bool next = !cur;
    Result rc = setsysSetBatteryPercentageFlag(next);
    if (outNewState) *outNewState = next;
    return R_SUCCEEDED(rc);
}

bool toggleClockAutoSync(bool* outNewState) {
    if (!g_setsysOk) return false;
    bool cur = true;
    setsysIsUserSystemClockAutomaticCorrectionEnabled(&cur);
    bool next = !cur;
    Result rc = setsysSetUserSystemClockAutomaticCorrectionEnabled(next);
    if (outNewState) *outNewState = next;
    return R_SUCCEEDED(rc);
}

bool toggleWifiRadio(bool* outNewState) {
    if (!g_setsysOk) return false;
    bool cur = true;
    setsysGetWirelessLanEnableFlag(&cur);
    bool next = !cur;
    Result rc = setsysSetWirelessLanEnableFlag(next);
    if (outNewState) *outNewState = next;
    return R_SUCCEEDED(rc);
}

bool toggleBluetooth(bool* outNewState) {
    if (!g_setsysOk) return false;
    bool cur = true;
    setsysGetBluetoothEnableFlag(&cur);
    bool next = !cur;
    Result rc = setsysSetBluetoothEnableFlag(next);
    if (outNewState) *outNewState = next;
    return R_SUCCEEDED(rc);
}

bool toggleNfc(bool* outNewState) {
    if (!g_setsysOk) return false;
    bool cur = true;
    setsysGetNfcEnableFlag(&cur);
    bool next = !cur;
    Result rc = setsysSetNfcEnableFlag(next);
    if (outNewState) *outNewState = next;
    return R_SUCCEEDED(rc);
}

bool togglePrimaryAlbumStorage(bool* outOnSd) {
    if (!g_setsysOk) return false;
    SetSysPrimaryAlbumStorage cur = SetSysPrimaryAlbumStorage_SdCard;
    setsysGetPrimaryAlbumStorage(&cur);
    SetSysPrimaryAlbumStorage next = (cur == SetSysPrimaryAlbumStorage_SdCard)
        ? SetSysPrimaryAlbumStorage_Nand
        : SetSysPrimaryAlbumStorage_SdCard;
    Result rc = setsysSetPrimaryAlbumStorage(next);
    if (outOnSd) *outOnSd = (next == SetSysPrimaryAlbumStorage_SdCard);
    return R_SUCCEEDED(rc);
}

static u64 queryAppOccupiedBytes(u64 titleId) {
    NsApplicationOccupiedSize occ {};
    if (R_FAILED(nsCalculateApplicationOccupiedSize(titleId, &occ))) return 0;

    // Horizon OS NsApplicationOccupiedSize stores 4 storage entries (32 bytes each):
    // { u8 storageId, pad[7], u64 appSize, u64 patchSize, u64 aocSize } or total size fields.
    // Summing valid entry fields (or extracting largest valid total < 1 TB) matches SwitchU cleanly.
    struct OccEntry {
        u8  storageId;
        u8  pad[7];
        u64 appSize;
        u64 patchSize;
        u64 aocSize;
    };
    static_assert(sizeof(OccEntry) * 4 == sizeof(occ.unk_x0), "OccEntry size check");
    OccEntry entries[4] {};
    std::memcpy(entries, occ.unk_x0, sizeof(entries));

    u64 sum = 0;
    for (int i = 0; i < 4; ++i) {
        if (entries[i].storageId == NcmStorageId_SdCard ||
            entries[i].storageId == NcmStorageId_BuiltInUser ||
            entries[i].storageId == NcmStorageId_GameCard) {
            if (entries[i].appSize   < (1ULL << 40)) sum += entries[i].appSize;
            if (entries[i].patchSize < (1ULL << 40)) sum += entries[i].patchSize;
            if (entries[i].aocSize   < (1ULL << 40)) sum += entries[i].aocSize;
        }
    }
    if (sum > 0) return sum;

    u64 best = 0;
    for (size_t off = 0; off + sizeof(u64) <= sizeof(occ.unk_x0); off += sizeof(u64)) {
        u64 cand = 0;
        std::memcpy(&cand, &occ.unk_x0[off], sizeof(cand));
        if (cand > best && cand < (1ULL << 40)) best = cand;
    }
    return best;
}

static std::string queryAppStorageLocation(u64 titleId) {
    NsApplicationContentMetaStatus statuses[64] {};
    s32 count = 0;
    if (R_FAILED(nsListApplicationContentMetaStatus(titleId, 0, statuses, 64, &count)) || count <= 0) {
        return "Archived / Unknown";
    }
    bool onSd = false, onNand = false, onCard = false;
    for (s32 i = 0; i < count; ++i) {
        switch (static_cast<NcmStorageId>(statuses[i].storageID)) {
            case NcmStorageId_SdCard:      onSd = true; break;
            case NcmStorageId_BuiltInUser: onNand = true; break;
            case NcmStorageId_GameCard:    onCard = true; break;
            default: break;
        }
    }
    if (onSd && onNand) return "SD + Console";
    if (onSd)           return "microSD Card";
    if (onNand)         return "Console Storage";
    if (onCard)         return "Game Card";
    return "Installed";
}

std::vector<SoftwareStorageEntry> scanSoftwareStorage(const std::vector<GameEntry>& games) {
    std::vector<SoftwareStorageEntry> out;
    out.reserve(games.size());
    for (const auto& g : games) {
        SoftwareStorageEntry e;
        e.titleId        = g.titleId;
        e.titleIdHex     = g.titleIdHex;
        e.name           = g.name;
        e.publisher      = g.publisher;
        e.displayVersion = g.displayVersion;
        e.storageLocation = queryAppStorageLocation(g.titleId);
        e.sizeBytes      = queryAppOccupiedBytes(g.titleId);
        out.push_back(std::move(e));
    }
    std::sort(out.begin(), out.end(), [](const SoftwareStorageEntry& a, const SoftwareStorageEntry& b) {
        if (a.sizeBytes != b.sizeBytes) return a.sizeBytes > b.sizeBytes;
        return a.name < b.name;
    });
    return out;
}

Result deleteSoftwareCompletely(u64 titleId) {
    return nsDeleteApplicationCompletely(titleId);
}

Result archiveSoftware(u64 titleId) {
    return nsDeleteApplicationEntity(titleId);
}

Result cleanupRedundantSoftware() {
    return nsDeleteRedundantApplicationEntity();
}

std::vector<SaveDataEntry> scanSaveDataEntries(const std::vector<GameEntry>& games,
                                               const std::vector<UserProfileEntry>& users) {
    std::unordered_map<u64, std::string> titleNames;
    for (const auto& g : games) {
        titleNames[g.titleId] = g.name;
    }

    auto findUserName = [&](const AccountUid& uid) -> std::string {
        for (const auto& u : users) {
            if (u.uid.uid[0] == uid.uid[0] && u.uid.uid[1] == uid.uid[1]) {
                return u.nickname;
            }
        }
        return "Deleted / Other User";
    };

    std::vector<SaveDataEntry> out;
    FsSaveDataInfoReader reader {};
    if (R_FAILED(fsOpenSaveDataInfoReader(&reader, FsSaveDataSpaceId_All))) {
        return out;
    }

    FsSaveDataInfo infos[64] {};
    s64 totalRead = 0;
    while (R_SUCCEEDED(fsSaveDataInfoReaderRead(&reader, infos, 64, &totalRead)) && totalRead > 0) {
        for (s64 i = 0; i < totalRead; ++i) {
            const auto& inf = infos[i];
            // Only show application saves (never expose critical System saves!)
            if (inf.application_id == 0) continue;
            if (inf.save_data_type != FsSaveDataType_Account &&
                inf.save_data_type != FsSaveDataType_Device &&
                inf.save_data_type != FsSaveDataType_Cache &&
                inf.save_data_type != FsSaveDataType_Bcat) {
                continue;
            }

            SaveDataEntry e;
            e.saveDataId      = inf.save_data_id;
            e.applicationId   = inf.application_id;
            e.titleIdHex      = formatTitleIdHex(inf.application_id);
            e.saveDataType    = inf.save_data_type;
            e.saveDataSpaceId = inf.save_data_space_id;
            e.saveDataIndex   = inf.save_data_index;
            e.uid             = inf.uid;
            e.sizeBytes       = inf.size;

            auto it = titleNames.find(inf.application_id);
            if (it != titleNames.end()) {
                e.gameName = it->second;
            } else {
                e.gameName = "Uninstalled Title (" + e.titleIdHex + ")";
            }

            switch (inf.save_data_type) {
                case FsSaveDataType_Account:
                    e.typeLabel  = "User Save";
                    e.ownerLabel = findUserName(inf.uid);
                    break;
                case FsSaveDataType_Device:
                    e.typeLabel  = "Device Save";
                    e.ownerLabel = "All Users (Device)";
                    break;
                case FsSaveDataType_Cache:
                    e.typeLabel  = "Cache Storage";
                    e.ownerLabel = "Game Cache";
                    break;
                case FsSaveDataType_Bcat:
                    e.typeLabel  = "BCAT Data";
                    e.ownerLabel = "Event / Delivery Cache";
                    break;
                default:
                    e.typeLabel  = "Save Data";
                    e.ownerLabel = "System";
                    break;
            }

            out.push_back(std::move(e));
        }
    }

    fsSaveDataInfoReaderClose(&reader);

    std::sort(out.begin(), out.end(), [](const SaveDataEntry& a, const SaveDataEntry& b) {
        if (a.sizeBytes != b.sizeBytes) return a.sizeBytes > b.sizeBytes;
        if (a.gameName != b.gameName) return a.gameName < b.gameName;
        return a.ownerLabel < b.ownerLabel;
    });
    return out;
}

Result deleteSaveDataEntry(const SaveDataEntry& entry) {
    // Prefer nsDeleteSaveData (HOS 6.0.0+), fallback to fsDeleteSaveDataFileSystemBySaveDataSpaceId
    Result rc = nsDeleteSaveData(static_cast<FsSaveDataSpaceId>(entry.saveDataSpaceId), entry.saveDataId);
    if (R_FAILED(rc)) {
        rc = fsDeleteSaveDataFileSystemBySaveDataSpaceId(
            static_cast<FsSaveDataSpaceId>(entry.saveDataSpaceId), entry.saveDataId);
    }
    return rc;
}

static std::string sanitizePathToken(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (unsigned char c : in) {
        if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            out.push_back('_');
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    if (out.empty()) out = "Save";
    if (out.size() > 48) out.resize(48);
    return out;
}

static void mkdirRecursiveSimple(const std::string& dir) {
    size_t pos = dir.find('/');
    while (pos != std::string::npos) {
        std::string sub = dir.substr(0, pos);
        if (!sub.empty() && sub.back() != ':') mkdir(sub.c_str(), 0777);
        pos = dir.find('/', pos + 1);
    }
    mkdir(dir.c_str(), 0777);
}

static bool copyTreeSave(const std::string& srcDir, const std::string& dstDir, std::string& outErr) {
    mkdirRecursiveSimple(dstDir);
    DIR* d = opendir(srcDir.c_str());
    if (!d) {
        outErr = "Failed to open source directory";
        return false;
    }
    std::vector<u8> buf(256 * 1024);
    struct dirent* ent = nullptr;
    bool ok = true;
    while ((ent = readdir(d)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;
        std::string sPath = (srcDir.back() == '/') ? (srcDir + name) : (srcDir + "/" + name);
        std::string dPath = (dstDir.back() == '/') ? (dstDir + name) : (dstDir + "/" + name);
        struct stat st {};
        if (stat(sPath.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (!copyTreeSave(sPath, dPath, outErr)) { ok = false; break; }
        } else {
            FILE* in = std::fopen(sPath.c_str(), "rb");
            if (!in) { outErr = "Failed to read save file"; ok = false; break; }
            FILE* out = std::fopen(dPath.c_str(), "wb");
            if (!out) { std::fclose(in); outErr = "Failed to write file (check space)"; ok = false; break; }
            while (true) {
                size_t n = std::fread(buf.data(), 1, buf.size(), in);
                if (n == 0) break;
                if (std::fwrite(buf.data(), 1, n, out) != n) {
                    outErr = "Write error during save copy";
                    ok = false;
                    break;
                }
            }
            std::fclose(out);
            std::fclose(in);
            if (!ok) break;
        }
    }
    closedir(d);
    return ok;
}

static void clearDirectoryContents(const std::string& dirPath) {
    DIR* d = opendir(dirPath.c_str());
    if (!d) return;
    struct dirent* ent = nullptr;
    while ((ent = readdir(d)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;
        std::string full = (dirPath.back() == '/') ? (dirPath + name) : (dirPath + "/" + name);
        struct stat st {};
        if (stat(full.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            fsdevDeleteDirectoryRecursively(full.c_str());
        } else {
            std::remove(full.c_str());
        }
    }
    closedir(d);
}

static bool mountSaveDataFs(const SaveDataEntry& entry, const char* devName, std::string& outErr) {
    FsSaveDataAttribute attr {};
    attr.application_id  = entry.applicationId;
    attr.uid             = entry.uid;
    attr.save_data_type  = entry.saveDataType;
    attr.save_data_rank  = FsSaveDataRank_Primary;
    attr.save_data_index = entry.saveDataIndex;

    FsFileSystem saveFs {};
    Result rc = fsOpenSaveDataFileSystem(&saveFs, static_cast<FsSaveDataSpaceId>(entry.saveDataSpaceId), &attr);
    if (R_FAILED(rc)) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "Cannot mount save (0x%08X)", rc);
        outErr = buf;
        return false;
    }
    if (fsdevMountDevice(devName, saveFs) < 0) {
        outErr = "fsdevMountDevice failed";
        return false;
    }
    return true;
}

bool backupSaveDataEntry(const SaveDataEntry& entry, std::string& outBackupPath, std::string& outErr) {
    if (!mountSaveDataFs(entry, "monsave", outErr)) return false;

    std::time_t now = std::time(nullptr);
    struct tm tmBuf {};
    localtime_r(&now, &tmBuf);
    char ts[32];
    std::snprintf(ts, sizeof(ts), "%04d%02d%02d_%02d%02d%02d",
                  tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday,
                  tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec);

    std::string dirName = sanitizePathToken(entry.ownerLabel) + "_" + ts;
    std::string dstDir  = "sdmc:/monolith/saves/" + entry.titleIdHex + "/" + dirName;
    bool ok = copyTreeSave("monsave:/", dstDir, outErr);
    fsdevUnmountDevice("monsave");
    if (ok) outBackupPath = dstDir;
    return ok;
}

std::vector<SaveBackupEntry> listSaveBackups(const SaveDataEntry& entry) {
    std::vector<SaveBackupEntry> out;

    auto scanFolder = [&](const std::string& baseDir, const std::string& tag) {
        DIR* d = opendir(baseDir.c_str());
        if (!d) return;
        struct dirent* ent = nullptr;
        while ((ent = readdir(d)) != nullptr) {
            std::string name = ent->d_name;
            if (name == "." || name == "..") continue;
            std::string full = baseDir + "/" + name;
            struct stat st {};
            if (stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                SaveBackupEntry b;
                b.label = name;
                b.folderPath = full;
                b.sourceTag = tag;
                out.push_back(std::move(b));
            }
        }
        closedir(d);
    };

    scanFolder("sdmc:/monolith/saves/" + entry.titleIdHex, "Monolith");
    // Also detect existing JKSV folder backups for seamless migration!
    scanFolder("sdmc:/JKSV/" + entry.gameName, "JKSV");
    std::string cleanGame = sanitizePathToken(entry.gameName);
    if (cleanGame != entry.gameName) {
        scanFolder("sdmc:/JKSV/" + cleanGame, "JKSV");
    }

    std::sort(out.begin(), out.end(), [](const SaveBackupEntry& a, const SaveBackupEntry& b) {
        return a.label > b.label; // Newest timestamp first
    });
    return out;
}

bool restoreSaveDataEntry(const SaveDataEntry& entry, const std::string& backupFolderPath, std::string& outErr) {
    if (!mountSaveDataFs(entry, "monsave", outErr)) return false;

    clearDirectoryContents("monsave:/");
    bool ok = copyTreeSave(backupFolderPath, "monsave:/", outErr);
    if (ok) {
        Result crc = fsdevCommitDevice("monsave");
        if (R_FAILED(crc)) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "Save commit failed (0x%08X)", crc);
            outErr = buf;
            ok = false;
        }
    }
    fsdevUnmountDevice("monsave");
    return ok;
}

int backupAllSaveData(const std::vector<SaveDataEntry>& entries, int& outFailed) {
    int okCount = 0;
    outFailed = 0;
    for (const auto& sv : entries) {
        // Back up User & Device saves (skip volatile Cache/BCAT by default in bulk backup)
        if (sv.saveDataType != FsSaveDataType_Account && sv.saveDataType != FsSaveDataType_Device) {
            continue;
        }
        std::string outPath, err;
        if (backupSaveDataEntry(sv, outPath, err)) okCount++;
        else outFailed++;
    }
    return okCount;
}

static bool pathExists(const std::string& p) {
    struct stat st {};
    return stat(p.c_str(), &st) == 0;
}

static std::string extractSimpleJsonString(const std::string& body, const std::string& key) {
    std::string needle = "\"" + key + "\"";
    size_t pos = body.find(needle);
    if (pos == std::string::npos) return "";
    pos = body.find(':', pos + needle.size());
    if (pos == std::string::npos) return "";
    pos = body.find('"', pos);
    if (pos == std::string::npos) return "";
    size_t end = body.find('"', pos + 1);
    if (end == std::string::npos) return "";
    return body.substr(pos + 1, end - pos - 1);
}

static bool extractSimpleJsonBool(const std::string& body, const std::string& key, bool fallback) {
    std::string needle = "\"" + key + "\"";
    size_t pos = body.find(needle);
    if (pos == std::string::npos) return fallback;
    pos = body.find(':', pos + needle.size());
    if (pos == std::string::npos) return fallback;
    while (pos + 1 < body.size() && (body[pos + 1] == ' ' || body[pos + 1] == '\t')) ++pos;
    if (body.compare(pos + 1, 4, "true") == 0) return true;
    if (body.compare(pos + 1, 5, "false") == 0) return false;
    return fallback;
}

static bool isHex16(const std::string& s) {
    if (s.size() != 16) return false;
    for (char c : s) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
    }
    return true;
}

std::vector<SysmoduleEntry> scanSysmodules() {
    std::vector<SysmoduleEntry> out;
    DIR* dir = opendir("sdmc:/atmosphere/contents");
    if (!dir) return out;

    bool dmntOk = R_SUCCEEDED(pmdmntInitialize());

    struct dirent* ent = nullptr;
    while ((ent = readdir(dir)) != nullptr) {
        std::string folder = ent->d_name;
        if (folder == "." || folder == "..") continue;
        if (!isHex16(folder)) continue;

        u64 tid = std::strtoull(folder.c_str(), nullptr, 16);
        // Never expose Monolith's own homescreen applets in the Sysmodules toggle list
        if (tid == 0x0100000000001000ULL ||
            tid == 0x010000000000100BULL ||
            tid == 0x0100000000001042ULL) {
            continue;
        }

        std::string base = "sdmc:/atmosphere/contents/" + folder;
        std::string exefsPath   = base + "/exefs.nsp";
        std::string toolboxPath = base + "/toolbox.json";
        std::string bootFlag    = base + "/flags/boot2.flag";

        // Only treat folders with exefs.nsp AND (toolbox.json or boot2.flag) as Atmosphere sysmodules
        if (!pathExists(exefsPath)) continue;
        bool hasToolbox  = pathExists(toolboxPath);
        bool bootEnabled = pathExists(bootFlag);
        if (!hasToolbox && !bootEnabled) continue;

        SysmoduleEntry e {};
        e.programId   = tid;
        e.folderName  = folder;
        e.name        = folder;
        e.bootEnabled = bootEnabled;

        if (hasToolbox) {
            std::ifstream tf(toolboxPath);
            if (tf.is_open()) {
                std::stringstream ss;
                ss << tf.rdbuf();
                std::string body = ss.str();
                std::string nm = extractSimpleJsonString(body, "name");
                if (!nm.empty()) e.name = nm;
                e.version = extractSimpleJsonString(body, "version");
                e.requiresReboot = extractSimpleJsonBool(body, "requires_reboot", false);
                std::string altTidStr = extractSimpleJsonString(body, "tid");
                if (isHex16(altTidStr)) {
                    u64 altTid = std::strtoull(altTidStr.c_str(), nullptr, 16);
                    if (altTid != tid) e.altProgramId = altTid;
                }
            }
        }

        if (dmntOk) {
            u64 pid = 0;
            if (R_SUCCEEDED(pmdmntGetProcessId(&pid, e.programId)) && pid != 0) {
                e.running = true;
            } else if (e.altProgramId != 0 &&
                       R_SUCCEEDED(pmdmntGetProcessId(&pid, e.altProgramId)) && pid != 0) {
                e.running = true;
            }
        }

        out.push_back(std::move(e));
    }

    if (dmntOk) pmdmntExit();
    closedir(dir);

    std::sort(out.begin(), out.end(), [](const SysmoduleEntry& a, const SysmoduleEntry& b) {
        if (a.running != b.running) return a.running > b.running;
        return a.name < b.name;
    });
    return out;
}

Result startSysmodule(u64 programId) {
    if (programId == 0) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    Result rc = pmshellInitialize();
    if (R_FAILED(rc)) return rc;

    NcmProgramLocation loc {};
    loc.program_id = programId;
    loc.storageID  = NcmStorageId_None;
    u64 pid = 0;
    rc = pmshellLaunchProgram(0, &loc, &pid);
    pmshellExit();
    return rc;
}

Result stopSysmodule(u64 programId) {
    if (programId == 0) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    Result rc = pmshellInitialize();
    if (R_FAILED(rc)) return rc;

    rc = pmshellTerminateProgram(programId);
    pmshellExit();
    return rc;
}

bool setSysmoduleBootFlag(const std::string& folderName, bool enable) {
    if (folderName.empty()) return false;
    std::string flagsDir = "sdmc:/atmosphere/contents/" + folderName + "/flags";
    std::string flagPath = flagsDir + "/boot2.flag";
    if (enable) {
        mkdir(flagsDir.c_str(), 0777);
        FILE* f = std::fopen(flagPath.c_str(), "wb");
        if (!f) return false;
        std::fclose(f);
        return true;
    } else {
        std::remove(flagPath.c_str());
        return !pathExists(flagPath);
    }
}

static Result runLibraryAppletSimple(AppletId id) {
    AppletHolder holder {};
    Result rc = appletCreateLibraryApplet(&holder, id, LibAppletMode_AllForeground);
    if (R_FAILED(rc)) return rc;

    LibAppletArgs args {};
    libappletArgsCreate(&args, 0);
    libappletArgsPush(&args, &holder);

    rc = appletHolderStart(&holder);
    if (R_SUCCEEDED(rc)) {
        appletHolderJoin(&holder);
    }
    appletHolderClose(&holder);
    return rc;
}

Result openWifiSetupApplet() {
    return runLibraryAppletSimple(AppletId_LibraryAppletNetConnect);
}

Result openControllersApplet() {
    return runLibraryAppletSimple(AppletId_LibraryAppletController);
}

Result openAlbumApplet() {
    return runLibraryAppletSimple(AppletId_LibraryAppletPhotoViewer);
}

Result openUserProfileApplet() {
    return runLibraryAppletSimple(AppletId_LibraryAppletMyPage);
}

static std::string normalizePcUrl(std::string input) {
    while (!input.empty() && (input.front() == ' ' || input.front() == '\t')) input.erase(input.begin());
    while (!input.empty() && (input.back() == ' ' || input.back() == '\t' || input.back() == '/')) input.pop_back();
    if (input.empty()) return "";

    if (input.rfind("http://", 0) != 0 && input.rfind("https://", 0) != 0) {
        input = "http://" + input;
    }

    size_t schemeEnd = input.find("://");
    size_t hostStart = (schemeEnd == std::string::npos) ? 0 : schemeEnd + 3;
    size_t slashPos  = input.find('/', hostStart);
    std::string hostPort = (slashPos == std::string::npos) ? input.substr(hostStart) : input.substr(hostStart, slashPos - hostStart);
    if (hostPort.find(':') == std::string::npos) {
        if (slashPos == std::string::npos) {
            input += ":8099";
        } else {
            input.insert(slashPos, ":8099");
        }
    }
    return input;
}

bool promptPcServerUrl(const std::string& currentUrl, std::string& outNormalizedUrl) {
    SwkbdConfig kbd {};
    if (R_FAILED(swkbdCreate(&kbd, 0))) {
        return false;
    }
    swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetHeaderText(&kbd, "Home Network PC Server");
    swkbdConfigSetSubText(&kbd, "Enter your PC IP address (e.g. 192.168.1.100 or http://192.168.1.100:8099)");
    swkbdConfigSetGuideText(&kbd, "192.168.1.100:8099");
    swkbdConfigSetInitialText(&kbd, currentUrl.c_str());
    swkbdConfigSetOkButtonText(&kbd, "Save");
    swkbdConfigSetStringLenMax(&kbd, 128);
    swkbdConfigSetBlurBackground(&kbd, 1);

    char buf[140] {};
    Result rc = swkbdShow(&kbd, buf, sizeof(buf));
    swkbdClose(&kbd);

    if (R_SUCCEEDED(rc) && buf[0] != '\0') {
        std::string norm = normalizePcUrl(buf);
        if (!norm.empty()) {
            outNormalizedUrl = norm;
            return true;
        }
    }
    return false;
}

bool promptConsoleNickname(const std::string& currentName, std::string& outNewName) {
    if (!g_setsysOk) return false;
    SwkbdConfig kbd {};
    if (R_FAILED(swkbdCreate(&kbd, 0))) return false;

    swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetHeaderText(&kbd, "Console Nickname");
    swkbdConfigSetSubText(&kbd, "Enter a new name for this Nintendo Switch");
    swkbdConfigSetInitialText(&kbd, currentName.c_str());
    swkbdConfigSetOkButtonText(&kbd, "Save");
    swkbdConfigSetStringLenMax(&kbd, 32);
    swkbdConfigSetBlurBackground(&kbd, 1);

    char buf[64] {};
    Result rc = swkbdShow(&kbd, buf, sizeof(buf));
    swkbdClose(&kbd);

    if (R_SUCCEEDED(rc) && buf[0] != '\0') {
        SetSysDeviceNickName nick {};
        std::snprintf(nick.nickname, sizeof(nick.nickname), "%s", buf);
        if (R_SUCCEEDED(setsysSetDeviceNickname(&nick))) {
            outNewName = nick.nickname;
            return true;
        }
    }
    return false;
}

Result enterSleepMode() {
#ifdef MONOLITH_QLAUNCH
    return appletStartSleepSequence(true);
#else
    return appletRequestToSleep();
#endif
}

// Reboot directly into Hekate NYX via Atmosphere bpc:ams reboot-to-payload
alignas(0x1000) static u8 g_rebootPayload[0x24000];

Result rebootToHekate() {
    Result rc = splInitialize();
    if (R_FAILED(rc)) return rc;

    FILE* f = std::fopen("sdmc:/bootloader/update.bin", "rb");
    if (!f) f = std::fopen("sdmc:/atmosphere/reboot_payload.bin", "rb");
    if (!f) {
        splExit();
        return MAKERESULT(Module_Libnx, LibnxError_NotFound);
    }

    std::memset(g_rebootPayload, 0, sizeof(g_rebootPayload));
    size_t readBytes = std::fread(g_rebootPayload, 1, sizeof(g_rebootPayload), f);
    std::fclose(f);
    if (readBytes == 0) {
        splExit();
        return MAKERESULT(Module_Libnx, LibnxError_IoError);
    }

    Service bpcAms {};
    rc = smGetService(&bpcAms, "bpc:ams");
    if (R_SUCCEEDED(rc)) {
        rc = serviceDispatch(&bpcAms, 65001,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
            .buffers = { { g_rebootPayload, sizeof(g_rebootPayload) } }
        );
        serviceClose(&bpcAms);
        if (R_SUCCEEDED(rc) && g_spsmOk) {
            spsmShutdown(true);
        }
    }
    splExit();
    return rc;
}

Result rebootConsole() {
    if (!g_spsmOk) return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    return spsmShutdown(true);
}

Result shutdownConsole() {
    if (!g_spsmOk) return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    return spsmShutdown(false);
}

} // namespace monolith
