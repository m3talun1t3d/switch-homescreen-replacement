// MonolithHbBoot — Ultra-lightweight (<5ms) nx-hbloader trampoline (sdmc:/hbmenu.nro)
// Allows Switch Homescreen Replacement qlaunch to directly launch any .nro homebrew app using Atmosphere's
// official hbl.nsp, while keeping stock hbmenu (sdmc:/monolith/hbmenu_orig.nro) 100% intact.

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <switch.h>

#define NEXT_NRO_FILE   "sdmc:/monolith/next_nro.txt"
#define EXIT_AFTER_FLAG "sdmc:/monolith/hb_exit_after.flag"
#define ORIG_HBMENU     "sdmc:/monolith/hbmenu_orig.nro"

u32 __nx_fs_num_sessions = 1;
bool __nx_fsdev_support_cwd = false;

void __appInit(void) {
    Result rc = smInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);
    rc = fsInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);
    fsdevMountSdmc();
}

void __appExit(void) {
    fsdevUnmountAll();
    fsExit();
    smExit();
}

static bool fileExists(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

static void chainNro(const char* path) {
    char argvBuf[640];
    snprintf(argvBuf, sizeof(argvBuf), "\"%s\"", path);
    envSetNextLoad(path, argvBuf);
}

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    // 1. One-shot direct homebrew launch requested by Switch Homescreen Replacement
    FILE* f = fopen(NEXT_NRO_FILE, "rb");
    if (f) {
        char path[512] = {0};
        size_t n = fread(path, 1, sizeof(path) - 1, f);
        fclose(f);
        remove(NEXT_NRO_FILE);

        while (n > 0 && (path[n - 1] == '\r' || path[n - 1] == '\n' ||
                         path[n - 1] == ' '  || path[n - 1] == '\t')) {
            path[--n] = '\0';
        }
        if (n > 0 && fileExists(path)) {
            chainNro(path);
            return 0;
        }
    }

    // 2. If a direct-launched homebrew app just exited, return cleanly to MonolithMenu
    if (fileExists(EXIT_AFTER_FLAG)) {
        remove(EXIT_AFTER_FLAG);
        fsdevUnmountAll();
        fsExit();
        smExit();
        svcExitProcess();
    }

    // 3. Standard hbmenu launch (holding R on a game, Album, or stock Home Menu fallback)
    if (fileExists(ORIG_HBMENU)) {
        chainNro(ORIG_HBMENU);
        return 0;
    }
    if (fileExists("sdmc:/switch/sphaira.nro")) {
        chainNro("sdmc:/switch/sphaira.nro");
        return 0;
    }
    if (fileExists("sdmc:/switch/hbmenu.nro")) {
        chainNro("sdmc:/switch/hbmenu.nro");
        return 0;
    }

    fsdevUnmountAll();
    fsExit();
    smExit();
    svcExitProcess();
    return 0;
}
