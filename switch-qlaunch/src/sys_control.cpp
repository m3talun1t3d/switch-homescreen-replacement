#include "sys_control.hpp"

#include <arpa/inet.h>
#include <sys/socket.h>
#include <cstdio>
#include <cstring>
#include <sys/statvfs.h>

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

    // Bluetooth & TV resolution
    if (g_setsysOk) {
        bool bt = true;
        if (R_SUCCEEDED(setsysGetBluetoothEnableFlag(&bt))) st.bluetoothOn = bt;
        SetSysTvSettings tv {};
        if (R_SUCCEEDED(setsysGetTvSettings(&tv))) {
            // Horizon OS TvResolution: 0=Auto, 1=1080p, 2=720p
            if (tv.tv_resolution == 1) st.tvResolution = 1;
            else if (tv.tv_resolution == 2) st.tvResolution = 2;
            else st.tvResolution = 0;
        }
    }

    // microSD space
    queryFsFree("sdmc:/", st.sdFreeGB, st.sdTotalGB);

    // Console NAND user space (via libnx ncm / fs)
    s64 nandFree = 0, nandTotal = 0;
    FsFileSystem userFs {};
    if (R_SUCCEEDED(fsOpenBisFileSystem(&userFs, FsBisPartitionId_User, ""))) {
        fsFsGetFreeSpace(&userFs, "/", &nandFree);
        fsFsGetTotalSpace(&userFs, "/", &nandTotal);
        fsFsClose(&userFs);
        st.nandFreeGB = static_cast<double>(nandFree) / (1024.0 * 1024.0 * 1024.0);
        st.nandTotalGB = static_cast<double>(nandTotal) / (1024.0 * 1024.0 * 1024.0);
    }

    return st;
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

bool cycleTvResolution(int* outNewMode) {
    if (!g_setsysOk) return false;
    SetSysTvSettings tv {};
    if (R_FAILED(setsysGetTvSettings(&tv))) return false;
    // Cycle 0=Auto -> 1=1080p -> 2=720p -> 0=Auto
    s32 next = (tv.tv_resolution + 1) % 3;
    tv.tv_resolution = next;
    Result rc = setsysSetTvSettings(&tv);
    if (outNewMode) *outNewMode = static_cast<int>(next);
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
    // Trim leading/trailing whitespace
    while (!input.empty() && (input.front() == ' ' || input.front() == '\t')) input.erase(input.begin());
    while (!input.empty() && (input.back() == ' ' || input.back() == '\t' || input.back() == '/')) input.pop_back();
    if (input.empty()) return "";

    if (input.rfind("http://", 0) != 0 && input.rfind("https://", 0) != 0) {
        input = "http://" + input;
    }

    // If user typed just an IP (e.g. 192.168.0.105) without a port, append default :8099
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

    // Atmosphere ams:bpc IRAM payload injection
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

} // namespace monolith
