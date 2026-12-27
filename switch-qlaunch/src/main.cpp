#include "menu_ipc.hpp"
#include "sys_control.hpp"
#include "ui_cinema.hpp"

#include <cstdio>
#include <curl/curl.h>
#include <switch.h>

static void logBoot(const char* line) {
    FILE* f = std::fopen("sdmc:/monolith/boot.log", "a");
    if (f) {
        std::fprintf(f, "[MonolithMenu] %s\n", line);
        std::fclose(f);
    }
}

#ifdef MONOLITH_MENU_APPLET
// Exact uMenu-proven LibraryApplet startup (0100000000001042 / 010000000000100B)
extern "C" {

u32 __nx_applet_type = AppletType_LibraryApplet;
TimeServiceType __nx_time_service_type = TimeServiceType_Menu;
u32 __nx_fs_num_sessions = 1;

static u64 g_MemTotalBytes = 0;
static u64 g_MemUsedBytes  = 0;
static u64 g_HeapGranted   = 0;

void __libnx_initheap(void) {
    extern char* fake_heap_start;
    extern char* fake_heap_end;

    u64 mem_available = 0, mem_used = 0;
    svcGetInfo(&mem_available, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&mem_used,      InfoType_UsedMemorySize,  CUR_PROCESS_HANDLE, 0);
    g_MemTotalBytes = mem_available;
    g_MemUsedBytes  = mem_used;

    size_t size = 0;
    const u64 reserve = 0x400000; // Leave 4 MB headroom for kernel/threads/IPC
    if (mem_available > mem_used + reserve) {
        size = static_cast<size_t>((mem_available - mem_used - reserve) & ~0x1FFFFFULL);
    }
    // Cap at 384 MB (plenty for Mesa/SDL2 + textures, always fits in 36-bit heap region)
    if (size > 0x18000000) size = 0x18000000;
    if (size < 0x02000000) size = 0x02000000;

    void* addr = nullptr;
    Result rc = MAKERESULT(Module_Libnx, LibnxError_HeapAllocFailed);
    while (size >= 0x01000000) {
        rc = svcSetHeapSize(&addr, size);
        if (R_SUCCEEDED(rc)) break;
        size -= 0x00200000; // Step down 2 MB until kernel grants it
    }
    if (R_FAILED(rc)) {
        diagAbortWithResult(rc);
    }

    g_HeapGranted   = size;
    fake_heap_start = static_cast<char*>(addr);
    fake_heap_end   = static_cast<char*>(addr) + size;
}

void __libnx_init_time(void);
void __nx_win_init(void);
void __nx_win_exit(void);

void __appInit(void) {
    Result rc = smInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);

    rc = fsInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);
    fsdevMountSdmc();

    if (R_SUCCEEDED(timeInitialize())) {
        __libnx_init_time();
    }

    // Crucial: set real HOS version BEFORE appletInitialize()!
    if (R_SUCCEEDED(setsysInitialize())) {
        SetSysFirmwareVersion fw {};
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) {
            hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro) | BIT(31));
        }
        setsysExit();
    }

    rc = appletInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);

    rc = hidInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);

    __nx_win_init();
}

void __appExit(void) {
    __nx_win_exit();
    hidExit();
    appletExit();
    timeExit();
    fsdevUnmountAll();
    fsExit();
    smExit();
}

} // extern "C"
#endif

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

#ifdef MONOLITH_MENU_APPLET
    // Guard against games trying to open Nintendo eShop (010000000000100B / LibAppletShop):
    // only run MonolithMenu when launched by SystemAppletMenu (qlaunch).
    AppletIdentityInfo callerInfo {};
    if (R_SUCCEEDED(appletGetCallerAppletIdentityInfo(&callerInfo)) &&
        callerInfo.appletId != AppletId_SystemAppletMenu) {
        char cbuf[128];
        std::snprintf(cbuf, sizeof(cbuf), "ignoring non-qlaunch caller appletId=0x%X tid=%016llX",
                      static_cast<unsigned>(callerInfo.appletId),
                      static_cast<unsigned long long>(callerInfo.application_id));
        logBoot(cbuf);
        return 0;
    }

    // Drain the initial LibAppletArgs storage pushed by MonolithSystem
    AppletStorage argsSt {};
    if (R_SUCCEEDED(appletPopInData(&argsSt))) {
        appletStorageClose(&argsSt);
    }

    // Pop optional MenuLaunchState (currently running/suspended game + last launch/exit error)
    u64 runningTitleId = 0;
    AccountUid runningUserUid {};
    u64 lastFailedTitleId = 0;
    u32 lastFailedExitReason = 0;
    u32 lastFailedTermRc = 0;
    AppletStorage stateSt {};
    if (R_SUCCEEDED(appletPopInData(&stateSt))) {
        s64 stSize = 0;
        monolith::MenuLaunchState state {};
        if (R_SUCCEEDED(appletStorageGetSize(&stateSt, &stSize)) && stSize >= 24) {
            size_t toRead = static_cast<size_t>(stSize);
            if (toRead > sizeof(state)) toRead = sizeof(state);
            if (R_SUCCEEDED(appletStorageRead(&stateSt, 0, &state, toRead)) &&
                state.magic == 0x4D335453) {
                runningTitleId = state.activeTitleId;
                runningUserUid = state.activeUserUid;
                if (state.version >= 2 && toRead >= sizeof(state)) {
                    lastFailedTitleId = state.lastFailedTitleId;
                    lastFailedExitReason = state.lastFailedExitReason;
                    lastFailedTermRc = state.lastFailedTermRc;
                }
            }
        }
        appletStorageClose(&stateSt);
    }
    if (runningTitleId == 0) {
        u64 curAppId = 0;
        if (R_SUCCEEDED(appletGetCurrentApplicationId(&curAppId)) && curAppId != 0) {
            runningTitleId = curAppId;
        }
    }
#endif

    // High-throughput yet LibraryApplet-safe Switch BSD socket config
    static const SocketInitConfig sockCfg = {
        .tcp_tx_buf_size        = 0x10000,   // 64 KB
        .tcp_rx_buf_size        = 0x20000,   // 128 KB initial
        .tcp_tx_buf_max_size    = 0x40000,   // 256 KB max TX
        .tcp_rx_buf_max_size    = 0x100000,  // 1 MB max RX window
        .udp_tx_buf_size        = 0x2400,
        .udp_rx_buf_size        = 0xA500,
        .sb_efficiency          = 4,
        .num_bsd_sessions       = 3,
        .bsd_service_type       = BsdServiceType_User,
    };
    socketInitialize(&sockCfg);
    curl_global_init(CURL_GLOBAL_DEFAULT);
    monolith::initSystemServices();
#ifdef MONOLITH_MENU_APPLET
    {
        char hbuf[160];
        std::snprintf(hbuf, sizeof(hbuf), "services initialized (heap=%lluMB total=%lluMB used=%lluMB)",
                      static_cast<unsigned long long>(g_HeapGranted / (1024 * 1024)),
                      static_cast<unsigned long long>(g_MemTotalBytes / (1024 * 1024)),
                      static_cast<unsigned long long>(g_MemUsedBytes / (1024 * 1024)));
        logBoot(hbuf);
    }
#else
    logBoot("services initialized");
#endif

    {
        monolith::MonolithCinemaUI ui;
#ifdef MONOLITH_MENU_APPLET
        ui.setRunningApplication(runningTitleId, runningUserUid);
        ui.setLastFailedApplication(lastFailedTitleId, lastFailedExitReason, lastFailedTermRc);
#endif
        if (ui.init()) {
            logBoot("UI init OK, entering main loop");
            ui.runMainLoop();
            ui.shutdown();
        } else {
            logBoot("UI init FAILED");
        }
    }

    monolith::exitSystemServices();
    curl_global_cleanup();
    socketExit();
    return 0;
}
