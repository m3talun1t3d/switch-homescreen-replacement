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

// Suppress immediate menu relaunch while entering sleep mode (cleared on wakeup or timeout)
int g_SleepGraceTicks = 0;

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

void terminateCurrentApp() {
    if (!g_AppValid) return;
    if (serviceIsActive(&g_App.s) && !appletApplicationCheckFinished(&g_App)) {
        // Close any child LibraryApplets owned by the game first
        appletApplicationTerminateAllLibraryApplets(&g_App);
        appletApplicationRequestExit(&g_App);

        // Wait up to 5 seconds for graceful shutdown, then force-terminate so a stubborn game can never hang qlaunch
        bool finished = false;
        for (int i = 0; i < 200; ++i) {
            if (appletApplicationCheckFinished(&g_App)) {
                finished = true;
                break;
            }
            svcSleepThread(25000000ULL); // 25 ms
        }
        if (!finished) {
            logSys("app %016llX did not exit gracefully; force-terminating",
                   static_cast<unsigned long long>(g_AppTitleId));
            appletApplicationTerminate(&g_App);
        }
        appletApplicationJoin(&g_App);
    }
    logSys("closed app %016llX", static_cast<unsigned long long>(g_AppTitleId));
    appletApplicationClose(&g_App);
    g_AppValid = false;
    g_AppForeground = false;
    g_AppTitleId = 0;
    g_AppUserUid = {};
}

Result launchLibraryApplet(AppletId id, bool isMenu) {
    closeHolder();
    // Refresh running application state before launching menu so activeTitleId is accurate
    bool appRunning = isAppActive();

    Result rc = appletCreateLibraryApplet(&g_Holder, id, LibAppletMode_AllForeground);
    if (R_FAILED(rc)) {
        logSys("createLibraryApplet(0x%X) failed rc=0x%08X", static_cast<unsigned>(id), rc);
        return rc;
    }

    LibAppletArgs args {};
    libappletArgsCreate(&args, 0);
    libappletArgsSetPlayStartupSound(&args, isMenu && !appRunning);
    libappletArgsPush(&args, &g_Holder);

    if (isMenu) {
        monolith::MenuLaunchState state {};
        state.activeTitleId = appRunning ? g_AppTitleId : 0;
        state.activeUserUid = appRunning ? g_AppUserUid : AccountUid{};
        AppletStorage st {};
        if (R_SUCCEEDED(appletCreateStorage(&st, sizeof(state)))) {
            appletStorageWrite(&st, 0, &state, sizeof(state));
            // Note: appletHolderPushInData automatically closes &st
            appletHolderPushInData(&g_Holder, &st);
        }
    }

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

void startSleep(const char* source) {
    g_SleepGraceTicks = 120; // ~1.8s grace period so we don't spawn menu mid-sleep transition
    Result rc = appletStartSleepSequence(true);
    logSys("startSleep(%s) appFg=%d rc=0x%08X", source, g_AppForeground ? 1 : 0, rc);

    // Fallback: if sleep failed while an application holds foreground, reclaim foreground and retry
    if (R_FAILED(rc) && isAppActive() && g_AppForeground) {
        Result frc = appletRequestToGetForeground();
        g_AppForeground = false;
        Result rc2 = appletStartSleepSequence(true);
        logSys("startSleep(%s) retry after fg(0x%08X) rc=0x%08X", source, frc, rc2);
    }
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
        terminateCurrentApp();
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
    g_SleepGraceTicks = 0;
    if (isHolderActive() && !g_HolderIsMenu) {
        closeHolder();
        clearHomebrewLaunchFiles();
        appletRequestToGetForeground();
        launchMenu();
    } else if (isAppActive() && g_AppForeground) {
        // CRITICAL: Use IHomeMenuFunctions::RequestToGetForeground (NOT IWindowController::AcquireForegroundRights!)
        // to suspend the running game and bring qlaunch + MonolithMenu back to foreground!
        Result frc = appletRequestToGetForeground();
        logSys("HOME pressed while app %016llX active: RequestToGetForeground rc=0x%08X",
               static_cast<unsigned long long>(g_AppTitleId), frc);
        g_AppForeground = false;
        launchMenu();
    } else if (isHolderActive() && g_HolderIsMenu && isAppActive() && !g_AppForeground) {
        // Pressing HOME while MonolithMenu is open resumes the suspended game!
        closeHolder();
        g_AppForeground = true;
        Result rrc = appletApplicationRequestForApplicationToGetForeground(&g_App);
        logSys("HOME pressed in menu: resumed app %016llX rc=0x%08X",
               static_cast<unsigned long long>(g_AppTitleId), rrc);
    } else if (!isHolderActive()) {
        appletRequestToGetForeground();
        launchMenu();
    }
}

void handleMenuCommand(const monolith::MenuCommand& cmd) {
    if (cmd.magic != 0x4D335443) return;
    bool holdR = (cmd.flags & monolith::MENU_CMD_FLAG_HOLD_R) != 0;
    switch (cmd.kind) {
        case monolith::MenuActionKind::LaunchGame:
            if (R_FAILED(launchGame(cmd.titleId, cmd.userUid, holdR, true))) {
                appletRequestToGetForeground();
                launchMenu();
            }
            break;
        case monolith::MenuActionKind::LaunchHomebrew: {
            char safePath[256] {};
            std::memcpy(safePath, cmd.nroPath, sizeof(safePath) - 1);
            if (R_FAILED(launchHomebrew(safePath, cmd.titleId, holdR))) {
                appletRequestToGetForeground();
                launchMenu();
            }
            break;
        }
        case monolith::MenuActionKind::LaunchHbMenu:
            if (R_FAILED(launchHomebrew(nullptr, cmd.titleId, holdR))) {
                appletRequestToGetForeground();
                launchMenu();
            }
            break;
        case monolith::MenuActionKind::ResumeGame:
            if (isAppActive()) {
                g_AppForeground = true;
                Result rrc = appletApplicationRequestForApplicationToGetForeground(&g_App);
                logSys("menu ResumeGame %016llX rc=0x%08X",
                       static_cast<unsigned long long>(g_AppTitleId), rrc);
            } else {
                appletRequestToGetForeground();
                launchMenu();
            }
            break;
        case monolith::MenuActionKind::TerminateGame:
            terminateCurrentApp();
            clearHomebrewLaunchFiles();
            appletRequestToGetForeground();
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
            startSleep("Menu:Sleep");
            break;
        case monolith::MenuActionKind::Reboot:
            appletStartRebootSequence();
            break;
        case monolith::MenuActionKind::RebootHekate:
            rebootToHekatePayload();
            break;
        default:
            appletRequestToGetForeground();
            launchMenu();
            break;
    }
}

void pollMessages() {
    // 1. Drain ALL General Channel Messages (SAMS: HomeButton / Sleep / Shutdown / Reboot)
    AppletStorage st {};
    while (R_SUCCEEDED(appletPopFromGeneralChannel(&st))) {
        struct { u32 magic; u32 ver; u32 msg; u32 param; } hdr {};
        if (R_SUCCEEDED(appletStorageRead(&st, 0, &hdr, sizeof(hdr))) && hdr.magic == 0x534D4153 /* SAMS */) {
            logSys("GeneralChannel SAMS ver=%u msg=%u param=%u", hdr.ver, hdr.msg, hdr.param);
            if (hdr.msg == 2) {
                handleHomeButton();                     // RequestHomeMenu (SwitchBrew verified: 0x02)
            } else if (hdr.msg == 3) {
                startSleep("GeneralChannel:Sleep");     // Sleep request
            }
        }
        appletStorageClose(&st);
    }

    // 2. Drain ALL Applet Messages (HOME / Power button / Sleep / AutoPowerDown)
    u32 msg = 0;
    while (R_SUCCEEDED(appletGetMessage(&msg))) {
        switch (msg) {
            case 20: // DetectShortPressingHomeButton
                handleHomeButton();
                break;
            case 22: // DetectShortPressingPowerButton
                startSleep("PowerButton");
                break;
            case 25: // RequestToPrepareSleep
                logSys("AppletMessage=25 RequestToPrepareSleep");
                g_SleepGraceTicks = 120;
                break;
            case 26: // FinishedSleepSequence (console just woke up!)
                logSys("AppletMessage=26 FinishedSleepSequence");
                g_SleepGraceTicks = 0;
                break;
            case 27: // SleepRequiredByHighTemperature
                startSleep("HighTemperature");
                break;
            case 28: // SleepRequiredByLowBattery
                startSleep("LowBattery");
                break;
            case 29: // AutoPowerDown
                startSleep("AutoPowerDown");
                break;
            case 1:  // ChangeIntoForeground
            case 2:  // ChangeIntoBackground
            case 15: // FocusStateChanged
            case 16: // Resume
            case 30: // OperationModeChanged
            case 31: // PerformanceModeChanged
                break;
            default:
                logSys("AppletMessage=%u", msg);
                break;
        }
    }
}

} // namespace

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    // Acquire foreground rights once at boot (IWindowController cmd 10) and apply idle/auto-sleep policy
    serviceDispatch(appletGetServiceSession_WindowController(), 10);
    appletRequestToGetForeground();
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
        if (g_SleepGraceTicks > 0) g_SleepGraceTicks--;

        pollMessages();

        // Keep running application state up to date (catches games exiting on their own)
        bool appRunning = isAppActive();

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
                appRunning = isAppActive();
                if ((!appRunning || !g_AppForeground) && g_SleepGraceTicks == 0) {
                    appletRequestToGetForeground();
                    launchMenu();
                }
            }
        } else if (!g_HolderValid && (!appRunning || !g_AppForeground) && g_SleepGraceTicks == 0) {
            // Reclaim foreground and show menu whenever no LibraryApplet and no foreground game is active
            appletRequestToGetForeground();
            launchMenu();
        }

        svcSleepThread(15000000ULL); // 15 ms
    }

    return 0;
}
