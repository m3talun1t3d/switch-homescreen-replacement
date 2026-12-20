// MonolithSystem — Lightweight Core-3 qlaunch backend (0100000000001000/exefs.nsp)
// Exact uLaunch-proven split architecture:
//   - Tiny static 2 MB heap in System Applet pool (zero SDL2 / GPU in 0x1000!)
//   - Launches our full GPU Switch Homescreen Replacement UI (MonolithMenu) as LibraryAppletShop (010000000000100B)
//   - Handles HOME button, Power/Sleep, Game launching, and Switch Library Applets!

#include "../src/menu_ipc.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <switch.h>

extern "C" {

u32 __nx_applet_type = AppletType_SystemApplet;
u32 __nx_fs_num_sessions = 1;

alignas(0x1000) static u8 g_StaticHeap[2 * 1024 * 1024];

void __libnx_initheap(void) {
    extern char* fake_heap_start;
    extern char* fake_heap_end;
    fake_heap_start = reinterpret_cast<char*>(g_StaticHeap);
    fake_heap_end   = reinterpret_cast<char*>(g_StaticHeap + sizeof(g_StaticHeap));
}

void __appInit(void) {
    Result rc = smInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);

    // Crucial: set real HOS version BEFORE appletInitialize()!
    if (R_SUCCEEDED(setsysInitialize())) {
        SetSysFirmwareVersion fw {};
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) {
            hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro) | BIT(31));
        }
        setsysExit();
    }

    rc = fsInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);

    rc = appletInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);

    nsInitialize();
    accountInitialize(AccountServiceType_System);
    spsmInitialize();
    fsdevMountSdmc();
}

void __appExit(void) {
    fsdevUnmountAll();
    spsmExit();
    accountExit();
    nsExit();
    appletExit();
    fsExit();
    smExit();
}

} // extern "C"

namespace {

constexpr const char* NEXT_NRO_FILE   = "sdmc:/monolith/next_nro.txt";
constexpr const char* EXIT_AFTER_FLAG = "sdmc:/monolith/hb_exit_after.flag";

// Exact Horizon OS AccountPreselectedUser launch parameter (must be 0x88 bytes!)
struct AccountPreselectedUserLaunchParam {
    u32 magic;               // 0xC79497CA
    u8  is_account_selected; // 1
    u8  pad[3];              // {0, 0, 0}
    AccountUid uid;          // offset 0x08 (16 bytes)
    u8  reserved[0x70];      // offset 0x18 (112 bytes, zeroed)
};
static_assert(sizeof(AccountPreselectedUserLaunchParam) == 0x88, "PreselectedUser struct must be 0x88 bytes");

AppletHolder g_Holder {};
bool g_HolderValid = false;
bool g_HolderIsMenu = false;

AppletApplication g_App {};
bool g_AppValid = false;
bool g_AppForeground = false;
u64  g_AppTitleId = 0;
AccountUid g_AppUserUid {};

alignas(0x1000) u8 g_RebootPayload[0x24000];

void logSys(const char* fmt, ...) {
    FILE* lf = std::fopen("sdmc:/monolith/boot.log", "a");
    if (!lf) return;
    std::fputs("[MonolithSystem] ", lf);
    va_list args;
    va_start(args, fmt);
    std::vfprintf(lf, fmt, args);
    va_end(args);
    std::fputc('\n', lf);
    std::fclose(lf);
}

void clearHomebrewLaunchFiles() {
    std::remove(NEXT_NRO_FILE);
    std::remove(EXIT_AFTER_FLAG);
}

bool isHolderActive() {
    if (!g_HolderValid) return false;
    if (!serviceIsActive(&g_Holder.s)) return false;
    return !appletHolderCheckFinished(&g_Holder);
}

void closeHolder() {
    if (g_HolderValid) {
        if (serviceIsActive(&g_Holder.s) && !appletHolderCheckFinished(&g_Holder)) {
            appletHolderRequestExitOrTerminate(&g_Holder, 5000000000ULL);
        }
        appletHolderClose(&g_Holder);
        g_HolderValid = false;
        g_HolderIsMenu = false;
    }
}

bool isAppActive() {
    if (!g_AppValid) return false;
    if (!serviceIsActive(&g_App.s)) return false;
    if (appletApplicationCheckFinished(&g_App)) {
        appletApplicationJoin(&g_App);
        AppletApplicationExitReason reason = appletApplicationGetExitReason(&g_App);
        logSys("app %016llX finished exitReason=%d",
               static_cast<unsigned long long>(g_AppTitleId), static_cast<int>(reason));
        appletApplicationClose(&g_App);
        g_AppValid = false;
        g_AppForeground = false;
        g_AppTitleId = 0;
        g_AppUserUid = {};
        clearHomebrewLaunchFiles();
        return false;
    }
    return true;
}

Result launchLibraryApplet(AppletId id, bool isMenu) {
    closeHolder();
    Result rc = appletCreateLibraryApplet(&g_Holder, id, LibAppletMode_AllForeground);
    if (R_FAILED(rc)) {
        logSys("createLibraryApplet(0x%X) failed rc=0x%08X", static_cast<unsigned>(id), rc);
        return rc;
    }

    LibAppletArgs args {};
    libappletArgsCreate(&args, 0);
    libappletArgsSetPlayStartupSound(&args, isMenu);
    libappletArgsPush(&args, &g_Holder);

    rc = appletHolderStart(&g_Holder);
    if (R_SUCCEEDED(rc)) {
        g_HolderValid = true;
        g_HolderIsMenu = isMenu;
    } else {
        logSys("holderStart(0x%X) failed rc=0x%08X", static_cast<unsigned>(id), rc);
        appletHolderClose(&g_Holder);
    }
    return rc;
}

Result launchMenu() {
    return launchLibraryApplet(AppletId_LibraryAppletShop, true);
}

Result launchGame(u64 titleId, AccountUid selectedUid, bool forceNewLaunch, bool clearHbFiles) {
    if (clearHbFiles) {
        clearHomebrewLaunchFiles();
    }

    AccountUid uid = selectedUid;
    if (!accountUidIsValid(&uid)) {
        accountGetLastOpenedUser(&uid);
    }
    if (!accountUidIsValid(&uid)) {
        s32 count = 0;
        accountListAllUsers(&uid, 1, &count);
    }

    // Resume if the same game AND same user are already running (and user didn't hold R for fresh launch)
    if (isAppActive()) {
        bool sameUser = (!accountUidIsValid(&uid) ||
                         (g_AppUserUid.uid[0] == uid.uid[0] && g_AppUserUid.uid[1] == uid.uid[1]));
        if (!forceNewLaunch && g_AppTitleId == titleId && sameUser) {
            g_AppForeground = true;
            appletApplicationRequestForApplicationToGetForeground(&g_App);
            logSys("resumed app %016llX", static_cast<unsigned long long>(titleId));
            return 0;
        }
        appletApplicationRequestExit(&g_App);
        appletApplicationJoin(&g_App);
        appletApplicationClose(&g_App);
        g_AppValid = false;
        g_AppForeground = false;
        g_AppTitleId = 0;
        g_AppUserUid = {};
    }

    Result rc = appletCreateApplication(&g_App, titleId);
    if (R_FAILED(rc)) {
        logSys("createApplication(%016llX) failed rc=0x%08X",
               static_cast<unsigned long long>(titleId), rc);
        return rc;
    }

    if (accountUidIsValid(&uid)) {
        // Set available users (HOS 6.0.0+)
        appletApplicationSetUsers(&g_App, &uid, 1, false);

        // Push exact 0x88-byte PreselectedUser launch parameter required by nn::account
        AppletStorage st {};
        Result stRc = appletCreateStorage(&st, sizeof(AccountPreselectedUserLaunchParam));
        if (R_SUCCEEDED(stRc)) {
            AccountPreselectedUserLaunchParam lp {};
            lp.magic = 0xC79497CA;
            lp.is_account_selected = 1;
            lp.uid = uid;
            appletStorageWrite(&st, 0, &lp, sizeof(lp));
            // Note: appletApplicationPushLaunchParameter automatically closes &st
            appletApplicationPushLaunchParameter(&g_App, AppletLaunchParameterKind_PreselectedUser, &st);
        }
    }

    rc = appletApplicationStart(&g_App);
    logSys("launchGame(%016llX, uid=%016llX, forceNew=%d) rc=0x%08X",
           static_cast<unsigned long long>(titleId),
           static_cast<unsigned long long>(uid.uid[0]),
           forceNewLaunch ? 1 : 0,
           rc);
    if (R_SUCCEEDED(rc)) {
        g_AppValid = true;
        g_AppForeground = true;
        g_AppTitleId = titleId;
        g_AppUserUid = uid;
        appletApplicationRequestForApplicationToGetForeground(&g_App);
    } else {
        appletApplicationClose(&g_App);
    }
    return rc;
}

Result launchHomebrew(const char* nroPath, u64 donorTitleId, bool holdR) {
    mkdir("sdmc:/monolith", 0777);
    clearHomebrewLaunchFiles();

    if (nroPath && nroPath[0] != '\0') {
        FILE* f = std::fopen(NEXT_NRO_FILE, "wb");
        if (f) {
            std::fputs(nroPath, f);
            std::fclose(f);
        }
        FILE* fl = std::fopen(EXIT_AFTER_FLAG, "wb");
        if (fl) {
            std::fputs("1", fl);
            std::fclose(fl);
        }
        logSys("launchHomebrew nro=%s holdR=%d donor=%016llX",
               nroPath, holdR ? 1 : 0, static_cast<unsigned long long>(donorTitleId));
    } else {
        logSys("launchHbMenu holdR=%d donor=%016llX",
               holdR ? 1 : 0, static_cast<unsigned long long>(donorTitleId));
    }

    // If user held R and a donor game is installed, trigger Atmosphere Full-RAM Title Takeover!
    if (holdR && donorTitleId != 0) {
        return launchGame(donorTitleId, AccountUid{}, true, false);
    }

    // Otherwise launch PhotoViewer (010000000000100D), which Atmosphere redirects to hbl.nsp (!R)
    return launchLibraryApplet(AppletId_LibraryAppletPhotoViewer, false);
}

void rebootToHekatePayload() {
    if (R_FAILED(splInitialize())) {
        appletStartRebootSequence();
        return;
    }
    FILE* f = std::fopen("sdmc:/bootloader/update.bin", "rb");
    if (!f) f = std::fopen("sdmc:/atmosphere/reboot_payload.bin", "rb");
    if (f) {
        std::memset(g_RebootPayload, 0, sizeof(g_RebootPayload));
        size_t n = std::fread(g_RebootPayload, 1, sizeof(g_RebootPayload), f);
        std::fclose(f);
        if (n > 0) {
            Service bpcAms {};
            if (R_SUCCEEDED(smGetService(&bpcAms, "bpc:ams"))) {
                Result rc = serviceDispatch(&bpcAms, 65001,
                    .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
                    .buffers = { { g_RebootPayload, sizeof(g_RebootPayload) } }
                );
                serviceClose(&bpcAms);
                if (R_SUCCEEDED(rc)) {
                    spsmShutdown(true);
                }
            }
        }
    }
    splExit();
    appletStartRebootSequence();
}

void handleHomeButton() {
    if (isHolderActive() && !g_HolderIsMenu) {
        closeHolder();
        clearHomebrewLaunchFiles();
        launchMenu();
    } else if (isAppActive() && g_AppForeground) {
        // Bring qlaunch foreground and open MonolithMenu
        serviceDispatch(appletGetServiceSession_WindowController(), 10); // AcquireForegroundRights / Return foreground
        g_AppForeground = false;
        launchMenu();
    } else if (isHolderActive() && g_HolderIsMenu && isAppActive() && !g_AppForeground) {
        // Pressing HOME while MonolithMenu is open resumes the suspended game!
        closeHolder();
        g_AppForeground = true;
        appletApplicationRequestForApplicationToGetForeground(&g_App);
    } else if (!isHolderActive()) {
        launchMenu();
    }
}

void handleMenuCommand(const monolith::MenuCommand& cmd) {
    if (cmd.magic != 0x4D335443) return;
    bool holdR = (cmd.flags & monolith::MENU_CMD_FLAG_HOLD_R) != 0;
    switch (cmd.kind) {
        case monolith::MenuActionKind::LaunchGame:
            if (R_FAILED(launchGame(cmd.titleId, cmd.userUid, holdR, true))) {
                launchMenu();
            }
            break;
        case monolith::MenuActionKind::LaunchHomebrew: {
            char safePath[256] {};
            std::memcpy(safePath, cmd.nroPath, sizeof(safePath) - 1);
            if (R_FAILED(launchHomebrew(safePath, cmd.titleId, holdR))) {
                launchMenu();
            }
            break;
        }
        case monolith::MenuActionKind::LaunchHbMenu:
            if (R_FAILED(launchHomebrew(nullptr, cmd.titleId, holdR))) {
                launchMenu();
            }
            break;
        case monolith::MenuActionKind::ResumeGame:
            if (isAppActive()) {
                g_AppForeground = true;
                appletApplicationRequestForApplicationToGetForeground(&g_App);
            } else {
                launchMenu();
            }
            break;
        case monolith::MenuActionKind::TerminateGame:
            if (isAppActive()) {
                appletApplicationRequestExit(&g_App);
                appletApplicationJoin(&g_App);
                appletApplicationClose(&g_App);
                g_AppValid = false;
                g_AppForeground = false;
                g_AppTitleId = 0;
                g_AppUserUid = {};
            }
            clearHomebrewLaunchFiles();
            launchMenu();
            break;
        case monolith::MenuActionKind::OpenWifi:
            launchLibraryApplet(AppletId_LibraryAppletNetConnect, false);
            break;
        case monolith::MenuActionKind::OpenControllers:
            launchLibraryApplet(AppletId_LibraryAppletController, false);
            break;
        case monolith::MenuActionKind::OpenAlbum:
            clearHomebrewLaunchFiles();
            launchLibraryApplet(AppletId_LibraryAppletPhotoViewer, false);
            break;
        case monolith::MenuActionKind::OpenProfile:
            launchLibraryApplet(AppletId_LibraryAppletMyPage, false);
            break;
        case monolith::MenuActionKind::Sleep:
            appletStartSleepSequence(true);
            break;
        case monolith::MenuActionKind::Reboot:
            appletStartRebootSequence();
            break;
        case monolith::MenuActionKind::RebootHekate:
            rebootToHekatePayload();
            break;
        default:
            launchMenu();
            break;
    }
}

void pollMessages() {
    // 1. General Channel Messages (HOME / Sleep / Shutdown / Reboot)
    AppletStorage st {};
    if (R_SUCCEEDED(appletPopFromGeneralChannel(&st))) {
        struct { u32 magic; u32 unk; u32 msg; u32 unk2; } hdr {};
        if (R_SUCCEEDED(appletStorageRead(&st, 0, &hdr, sizeof(hdr))) && hdr.magic == 0x534D4153 /* SAMS */) {
            if (hdr.msg == 5) handleHomeButton();                 // RequestHomeMenu
            else if (hdr.msg == 11) appletStartSleepSequence(true);
            else if (hdr.msg == 12) appletStartShutdownSequence();
            else if (hdr.msg == 13) appletStartRebootSequence();
        }
        appletStorageClose(&st);
    }

    // 2. Applet Messages (HOME / Power button)
    u32 msg = 0;
    if (R_SUCCEEDED(appletGetMessage(&msg))) {
        if (msg == 20) handleHomeButton();                        // DetectShortPressingHomeButton
        else if (msg == 22 || msg == 28) appletStartSleepSequence(true); // Power button / AutoPowerDown
    }
}

} // namespace

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    appletLoadAndApplyIdlePolicySettings();
    clearHomebrewLaunchFiles();

    FILE* lf = std::fopen("sdmc:/monolith/boot.log", "w");
    if (lf) { std::fprintf(lf, "[MonolithSystem] started HOS=0x%08X\n", hosversionGet()); std::fclose(lf); }

    // Launch our full Switch Homescreen Replacement UI (010000000000100B / 0100000000001042)
    Result lrc = launchMenu();
    lf = std::fopen("sdmc:/monolith/boot.log", "a");
    if (lf) { std::fprintf(lf, "[MonolithSystem] launchMenu rc=0x%08X\n", lrc); std::fclose(lf); }

    // Never exit qlaunch (exiting triggers AM fatal 2128-0100!)
    while (true) {
        pollMessages();

        // Check if active LibraryApplet (MonolithMenu or Wi-Fi/Album/Controllers/HBL) finished
        if (g_HolderValid && !isHolderActive()) {
            bool wasMenu = g_HolderIsMenu;
            monolith::MenuCommand cmd {};
            bool gotCmd = false;
            if (wasMenu) {
                size_t outSize = 0;
                if (R_SUCCEEDED(libappletPopOutData(&g_Holder, &cmd, sizeof(cmd), &outSize)) && outSize == sizeof(cmd)) {
                    gotCmd = true;
                }
            }
            appletHolderClose(&g_Holder);
            g_HolderValid = false;
            g_HolderIsMenu = false;

            if (wasMenu && gotCmd) {
                handleMenuCommand(cmd);
            } else {
                if (!wasMenu) clearHomebrewLaunchFiles();
                if (!isAppActive() || !g_AppForeground) {
                    launchMenu();
                }
            }
        } else if (!g_HolderValid && !isAppActive()) {
            launchMenu();
        }

        svcSleepThread(15000000ULL); // 15 ms
    }

    return 0;
}
