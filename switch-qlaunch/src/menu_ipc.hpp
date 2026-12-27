#pragma once

#include <switch.h>
#include <cstdint>

namespace monolith {

enum class MenuActionKind : u32 {
    None = 0,
    LaunchGame,
    LaunchHomebrew,
    LaunchHbMenu,
    ResumeGame,
    TerminateGame,
    OpenWifi,
    OpenControllers,
    OpenAlbum,
    OpenProfile,
    Sleep,
    Reboot,
    RebootHekate,
    Shutdown
};

constexpr u32 MENU_CMD_FLAG_HOLD_R = 1u << 0; // User held R (Title Takeover / Full RAM)

struct MenuCommand {
    u32 magic = 0x4D335443; // "M3TC"
    MenuActionKind kind = MenuActionKind::None;
    u64 titleId = 0;
    AccountUid userUid {};
    u32 flags = 0;
    char nroPath[256] {};
};

struct MenuLaunchState {
    u32 magic = 0x4D335453; // "M3TS"
    u32 version = 2;
    u64 activeTitleId = 0;       // Currently running/suspended ApplicationId (0 if none)
    AccountUid activeUserUid {};
    u64 lastFailedTitleId = 0;   // Non-zero if an app just exited with an error / failed to start
    u32 lastFailedExitReason = 0;
    u32 lastFailedTermRc = 0;
};

} // namespace monolith
