#pragma once

#include "file_manager.hpp"
#include "ftp_server.hpp"
#include "gfx.hpp"
#include "installer.hpp"
#include "lan_catalog.hpp"
#include "menu_ipc.hpp"
#include "metadata.hpp"
#include "sound.hpp"
#include "types.hpp"

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace monolith {

enum class TouchTarget {
    BrandLogo = 0,
    NavTab,
    SettingsGear,
    InstallStatusPill,
    HeroPlay,
    HeroCloseGame,
    HeroBoxArt,
    GameCard,
    HomebrewCard,
    LanFilter,
    LanRefresh,
    LanEditIp,
    LanGameRow,
    InstallCancelAll,
    InstallClearDone,
    InstallToggleFtp,
    SystemCard,
    SysCategory,
    SysSoftwareRow,
    SysSoftwareDelete,
    SysSoftwareArchive,
    SysSoftwareCleanup,
    SysSaveFilter,
    SysSaveRow,
    SysSaveDelete,
    SysModuleRow,
    SysModuleToggleLive,
    SysModuleToggleBoot,
    SysModuleRefresh,
    FmRow,
    FmRename,
    FmDelete,
    FmNewFolder,
    FmPaste,
    FmRefresh,
    FileViewerClose,
    UserPickerCard,
    UserPickerCancel,
    UserPickerBackdrop,
    CloseConfirmAction,
    CloseConfirmCancel,
    CloseConfirmBackdrop,
    DataConfirmAction,
    DataConfirmCancel,
    DataConfirmBackdrop,
    ErrorModalDismiss,
    ErrorModalBackdrop
};

struct TouchHitRect {
    SDL_Rect rect;
    TouchTarget target;
    int index = 0;
};

struct CachedTextTex {
    SDL_Texture* tex = nullptr;
    int w = 0;
    int h = 0;
};

class MonolithCinemaUI {
public:
    MonolithCinemaUI() = default;
    ~MonolithCinemaUI();

    bool init();
    void shutdown();
    void runMainLoop();
    void setRunningApplication(u64 titleId, AccountUid userUid) {
        m_runningTitleId = titleId;
        m_runningUserUid = userUid;
    }
    void setLastFailedApplication(u64 titleId, u32 exitReason, u32 termRc) {
        m_lastFailedTitleId = titleId;
        m_lastFailedExitReason = exitReason;
        m_lastFailedTermRc = termRc;
    }

private:
    void loadAssetsAndData();
    void reloadInstalledGames();
    void ensureGameTextures(GameEntry& g);
    void ensureHomebrewTextures(HomebrewEntry& h);
    void ensureUserTexture(UserProfileEntry& u);
    void clearTextCache();

    void handleInput(PadState& pad, bool& running);
    void handleTouch(bool& running);
    void executeTouchTap(const TouchHitRect& hit, bool& running);
    void triggerSystemCard(int idx, bool& running);
    void refreshStorageAndSaves(bool force = false);
    void refreshSysmodules();
    void toggleSysmoduleLive(int idx);
    void toggleSysmoduleBoot(int idx);
    void refreshFileManager();
    void openFileManagerEntry(int idx, bool& running);
    void closeFileViewer();
    std::vector<SaveDataEntry> getFilteredSaveEntries() const;
    void openDataConfirm(int actionKind, u64 titleId, int saveIdx, const std::string& title, const std::string& body, const std::string& btnLabel);
    void executeDataConfirmAction();
    void updateAnimations(double dt);
    void render();

    void drawText(const std::string& text, int x, int y, TTF_Font* font, SDL_Color c, int maxW = 0, bool shadow = false);
    void drawWrappedText(const std::string& text, int x, int y, TTF_Font* font, SDL_Color c, int maxW, int maxLines, int lineHeight, bool shadow = false);
    int measureText(const std::string& text, TTF_Font* font);

    void renderBackdrop();
    void renderTopBar();
    void renderHero();
    void renderHomeShelves();
    void renderGamesShelves();
    void renderHomebrewShelves();
    void renderInstallPage();
    void renderSystemPage();
    void renderFooterAndToast();
    void renderUserPickerModal();
    void renderCloseConfirmModal();
    void renderDataConfirmModal();
    void renderErrorModal();
    void renderFileViewerModal();

    void showToast(const std::string& msg, SDL_Color accent = {245, 158, 11, 255}, double durationSec = 3.2);
    void editPcServerAddress();
    void toggleFtpServer();
    void dispatchMenuCommand(MenuActionKind kind, u64 titleId, bool& running, u32 flags = 0, const std::string& nroPath = "", AccountUid userUid = {});
    void dispatchHomebrewLaunch(const std::string& nroPath, bool holdR, bool& running);
    void requestLaunchGame(int gameIdx, bool holdR, bool& running);
    void confirmUserPickerLaunch(int userIdx, bool holdR, bool& running);
    int findRunningGameIndex() const;
    bool isSelectedGameRunning() const;
    std::vector<LanGameEntry> getFilteredLanGames() const;

    SDL_Window* m_window = nullptr;
    SDL_Renderer* m_renderer = nullptr;
    GfxEngine m_gfx;
    SoundEngine m_sound;
    std::unordered_map<uint64_t, CachedTextTex> m_textCache;

    TTF_Font* m_fontHero = nullptr;
    TTF_Font* m_fontTitle = nullptr;
    TTF_Font* m_fontBody = nullptr;
    TTF_Font* m_fontBodyReg = nullptr;
    TTF_Font* m_fontSmall = nullptr;
    TTF_Font* m_fontMicro = nullptr;
    PlFontData m_sharedFontData {};

    AppConfig m_cfg;
    SystemStatus m_sys;
    std::vector<GameEntry> m_games;
    InstalledInventory m_inventory;
    std::vector<HomebrewEntry> m_homebrew;
    std::vector<UserProfileEntry> m_users;
    LanCatalogClient m_lanCatalog;
    GameMetadataClient m_metaClient;
    BackgroundInstaller m_installer;
    FtpServer m_ftpServer;

    // Navigation & smooth UI animation state
    PageId m_page = PageId::Home;
    int m_focusRow = 1;       // Home: 0=Hero, 1=Games, 2=Homebrew | Games: 0=Hero, 1=Games
    int m_heroBtnIdx = 0;     // 0=Play/Resume, 1=Close (if running)
    int m_gameIdx = 0;        // User's game shelf selector (NEVER moved by auto-cycle!)
    int m_heroGameIdx = 0;    // Top Hero showcase game index (auto-cycles on 30s idle timeout)
    float m_gameScrollX = 0.0f;
    float m_gamesPageScrollX = 0.0f;
    int m_hbIdx = 0;
    float m_hbScrollX = 0.0f;
    int m_lanFilterIdx = 0;   // Install tab: 0=All, 1=Not Installed, 2=Updates, 3=Installed
    int m_lanIdx = 0;

    // 8-Category Switch System Settings + Software, Save Data, Sysmodules & SD File Manager
    int m_sysCategory = 0;    // 0=Software&Data, 1=SaveData, 2=Display&Audio, 3=Sleep&Battery, 4=Network&Applets, 5=Console&Power, 6=Sysmodules, 7=FileManager
    bool m_sysInPane = false; // false=left category sidebar focused, true=right pane focused
    int m_sysIdx = 0;         // Selected item in Display/Sleep/Network/Console panes
    int m_sysSoftwareIdx = 0;
    int m_sysSaveFilter = 0;  // 0=All, 1=User Saves, 2=Device/Cache/BCAT
    int m_sysSaveIdx = 0;
    int m_sysModuleIdx = 0;
    bool m_storageLoaded = false;
    std::vector<SoftwareStorageEntry> m_softwareStorage;
    std::vector<SaveDataEntry> m_saveEntries;
    std::vector<SysmoduleEntry> m_sysmodules;

    // Built-in SD Card File Manager state
    std::string m_fmPath = "sdmc:/";
    std::vector<FileEntry> m_fmEntries;
    int m_fmIdx = 0;
    std::string m_fmClipPath;
    std::string m_fmClipName;
    bool m_fmClipIsCut = false;
    std::string m_fmDeletePath;
    bool m_fileViewerOpen = false;
    bool m_fileViewerIsImage = false;
    std::string m_fileViewerTitle;
    std::vector<std::string> m_fileViewerLines;
    int m_fileViewerScroll = 0;
    SDL_Texture* m_fileViewerTex = nullptr;
    int m_fileViewerTexW = 0;
    int m_fileViewerTexH = 0;

    // Confirmation modal for Delete Software / Archive Software / Delete Save Data
    bool m_dataConfirmOpen = false;
    int m_dataConfirmKind = 0; // 1=DeleteSoftware, 2=ArchiveSoftware, 3=DeleteSaveData
    int m_dataConfirmBtn = 0;  // 0=Confirm, 1=Cancel
    u64 m_dataConfirmTid = 0;
    SaveDataEntry m_dataConfirmSave {};
    std::string m_dataConfirmTitle;
    std::string m_dataConfirmBody;
    std::string m_dataConfirmBtnLabel;
    bool m_heroShowsHomebrew = false;
    bool m_rTabPending = false;
    bool m_rHeld = false;

    // Stock-style "Select a User" modal state
    bool m_userPickerOpen = false;
    int m_pendingGameIdx = 0;
    int m_userPickerIdx = 0;
    int m_lastUserIdx = 0;

    // Currently running/suspended software state + last failed exit diagnostic modal + "Close Software?" modal
    u64 m_runningTitleId = 0;
    AccountUid m_runningUserUid {};
    u64 m_lastFailedTitleId = 0;
    u32 m_lastFailedExitReason = 0;
    u32 m_lastFailedTermRc = 0;
    bool m_errorModalOpen = false;
    int m_errorModalGameIdx = -1;
    std::string m_errorModalTitle;
    std::string m_errorModalCode;
    std::string m_errorModalBody;
    bool m_closeConfirmOpen = false;
    int m_closeConfirmBtn = 0; // 0=Close Software, 1=Cancel

    // Touchscreen hit targets & drag state
    std::vector<TouchHitRect> m_hitRects;
    bool m_touchDown = false;
    bool m_touchDragging = false;
    int m_touchStartX = 0;
    int m_touchStartY = 0;
    int m_touchLastX = 0;
    int m_touchLastY = 0;
    int m_touchDragMode = 0;  // 0=none, 1=homeGames, 2=homeHb, 3=gamesPage, 4=hbPage, 5=lanList
    float m_touchLanAccumY = 0.0f;
    bool m_manualGameScroll = false;
    bool m_manualGamesPageScroll = false;
    bool m_manualHbScroll = false;
    int m_powerConfirmIdx = -1;
    double m_powerConfirmTimer = 0.0;

    // Smooth hero crossfade state
    SDL_Texture* m_curHeroTex = nullptr;
    SDL_Texture* m_prevHeroTex = nullptr;
    float m_heroFade = 1.0f;

    double m_autoCycleSec = 0.0;
    double m_sysPollSec = 0.0;
    bool m_installWakeLock = false;
    double m_wakePingSec = 0.0;

    std::string m_toastMsg;
    SDL_Color m_toastColor = {245, 158, 11, 255};
    double m_toastTimer = 0.0;
};

} // namespace monolith
