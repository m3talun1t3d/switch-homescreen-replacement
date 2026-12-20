#pragma once

#include "gfx.hpp"
#include "installer.hpp"
#include "lan_catalog.hpp"
#include "menu_ipc.hpp"
#include "metadata.hpp"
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
    HeroFavorite,
    HeroBoxArt,
    GameCard,
    HomebrewCard,
    GamesFilter,
    LanFilter,
    LanRefresh,
    LanEditIp,
    LanGameRow,
    SystemCard,
    UserPickerCard,
    UserPickerCancel,
    UserPickerBackdrop,
    CloseConfirmAction,
    CloseConfirmCancel,
    CloseConfirmBackdrop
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

    void showToast(const std::string& msg, SDL_Color accent = {245, 158, 11, 255});
    void editPcServerAddress();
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

    // Navigation & smooth UI animation state
    PageId m_page = PageId::Home;
    int m_focusRow = 1;       // Home: 0=Hero, 1=Games, 2=Homebrew | Games: 0=Hero, 1=Filters, 2=Games
    int m_heroBtnIdx = 0;     // 0=Play, 1=Favorite
    int m_gameIdx = 0;
    float m_gameScrollX = 0.0f;
    float m_gamesPageScrollX = 0.0f;
    int m_hbIdx = 0;
    float m_hbScrollX = 0.0f;
    int m_filterIdx = 0;      // Games tab: 0=All, 1=Favorites
    int m_lanFilterIdx = 0;   // Install tab: 0=All, 1=Not Installed, 2=Updates, 3=Installed
    int m_lanIdx = 0;
    int m_sysIdx = 0;
    bool m_heroShowsHomebrew = false;
    bool m_rTabPending = false;
    bool m_rHeld = false;

    // Stock-style "Select a User" modal state
    bool m_userPickerOpen = false;
    int m_pendingGameIdx = 0;
    int m_userPickerIdx = 0;
    int m_lastUserIdx = 0;

    // Currently running/suspended software state + "Close Software?" modal
    u64 m_runningTitleId = 0;
    AccountUid m_runningUserUid {};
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

    std::string m_toastMsg;
    SDL_Color m_toastColor = {245, 158, 11, 255};
    double m_toastTimer = 0.0;
};

} // namespace monolith
