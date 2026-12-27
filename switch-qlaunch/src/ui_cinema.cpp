#include "ui_cinema.hpp"
#include "config.hpp"
#include "sys_control.hpp"
#include "titles.hpp"

#include <SDL2/SDL_image.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>

namespace monolith {

static constexpr int SCREEN_W = 1280;
static constexpr int SCREEN_H = 720;
static constexpr double HERO_AUTO_CYCLE_SEC = 30.0;

static constexpr SDL_Color COL_BG          = {5, 7, 12, 255};
static constexpr SDL_Color COL_GLASS       = {12, 16, 26, 218};
static constexpr SDL_Color COL_CARD        = {14, 18, 29, 232};
static constexpr SDL_Color COL_BORDER      = {255, 255, 255, 32};
static constexpr SDL_Color COL_BORDER_SOFT = {255, 255, 255, 22};
static constexpr SDL_Color COL_WHITE       = {255, 255, 255, 255};
static constexpr SDL_Color COL_WHITE_GLOW  = {255, 255, 255, 115};
static constexpr SDL_Color COL_BLACK       = {5, 7, 12, 255};
static constexpr SDL_Color COL_MUTED       = {226, 232, 240, 200};
static constexpr SDL_Color COL_DIM         = {148, 163, 184, 155};
static constexpr SDL_Color COL_GOLD        = {245, 158, 11, 255};
static constexpr SDL_Color COL_GOLD_GLOW   = {245, 158, 11, 130};
static constexpr SDL_Color COL_CYAN        = {56, 189, 248, 255};
static constexpr SDL_Color COL_PURPLE      = {192, 132, 252, 255};
static constexpr SDL_Color COL_EMERALD     = {16, 185, 129, 255};
static constexpr SDL_Color COL_EMERALD_GLOW= {16, 185, 129, 130};
static constexpr SDL_Color COL_CRIMSON     = {239, 68, 68, 255};
static constexpr SDL_Color COL_CRIMSON_GLOW= {239, 68, 68, 135};

MonolithCinemaUI::~MonolithCinemaUI() {
    shutdown();
}

bool MonolithCinemaUI::init() {
    auto logStep = [](const char* msg) {
        FILE* f = std::fopen("sdmc:/monolith/boot.log", "a");
        if (f) { std::fprintf(f, "[MonolithUI] %s\n", msg); std::fclose(f); }
    };

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) { logStep("SDL_Init FAILED"); return false; }
    if ((IMG_Init(IMG_INIT_JPG | IMG_INIT_PNG) & (IMG_INIT_JPG | IMG_INIT_PNG)) == 0) { logStep("IMG_Init FAILED"); return false; }
    if (TTF_Init() != 0) { logStep("TTF_Init FAILED"); return false; }

    m_window = SDL_CreateWindow("Switch Homescreen Replacement", 0, 0, SCREEN_W, SCREEN_H, SDL_WINDOW_FULLSCREEN);
    if (!m_window) { logStep("SDL_CreateWindow FAILED"); return false; }
    logStep("SDL_CreateWindow OK");

    m_renderer = SDL_CreateRenderer(m_window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!m_renderer) {
        logStep("SDL_CreateRenderer ACCEL FAILED, trying software");
        m_renderer = SDL_CreateRenderer(m_window, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!m_renderer) { logStep("SDL_CreateRenderer FAILED"); return false; }
    logStep("SDL_CreateRenderer OK");
    SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);

    m_gfx.init(m_renderer);
    logStep("m_gfx.init OK");

    // Load Nintendo Switch built-in shared standard font with crisp bold & regular weights
    if (R_SUCCEEDED(plInitialize(PlServiceType_User)) &&
        R_SUCCEEDED(plGetSharedFontByType(&m_sharedFontData, PlSharedFontType_Standard))) {
        auto loadPt = [&](int pt, bool bold) -> TTF_Font* {
            SDL_RWops* rw = SDL_RWFromConstMem(m_sharedFontData.address, static_cast<int>(m_sharedFontData.size));
            TTF_Font* f = TTF_OpenFontRW(rw, 1, pt);
            if (f && bold) TTF_SetFontStyle(f, TTF_STYLE_BOLD);
            return f;
        };
        m_fontHero    = loadPt(40, true);
        m_fontTitle   = loadPt(21, true);
        m_fontBody    = loadPt(16, true);
        m_fontBodyReg = loadPt(16, false);
        m_fontSmall   = loadPt(14, true);
        m_fontMicro   = loadPt(11, true);
    }

    loadAssetsAndData();
    return true;
}

void MonolithCinemaUI::clearTextCache() {
    for (auto& kv : m_textCache) {
        if (kv.second.tex) SDL_DestroyTexture(kv.second.tex);
    }
    m_textCache.clear();
}

void MonolithCinemaUI::shutdown() {
    if (m_installWakeLock) {
        appletSetAutoSleepDisabled(false);
        appletSetMediaPlaybackState(false);
        appletSetIdleTimeDetectionExtension(AppletIdleTimeDetectionExtension_None);
        m_installWakeLock = false;
    }
    m_sound.shutdown();
    closeFileViewer();
    m_ftpServer.stop();
    m_lanCatalog.stop();
    m_metaClient.stop();
    m_installer.stop();
    clearTextCache();
    freeGameTextures(m_games);
    freeHomebrewTextures(m_homebrew);
    freeUserTextures(m_users);
    m_gfx.shutdown();

    if (m_fontHero)    { TTF_CloseFont(m_fontHero);    m_fontHero = nullptr; }
    if (m_fontTitle)   { TTF_CloseFont(m_fontTitle);   m_fontTitle = nullptr; }
    if (m_fontBody)    { TTF_CloseFont(m_fontBody);    m_fontBody = nullptr; }
    if (m_fontBodyReg) { TTF_CloseFont(m_fontBodyReg); m_fontBodyReg = nullptr; }
    if (m_fontSmall)   { TTF_CloseFont(m_fontSmall);   m_fontSmall = nullptr; }
    if (m_fontMicro)   { TTF_CloseFont(m_fontMicro);   m_fontMicro = nullptr; }
    plExit();

    if (m_renderer) { SDL_DestroyRenderer(m_renderer); m_renderer = nullptr; }
    if (m_window)   { SDL_DestroyWindow(m_window);     m_window = nullptr; }

    TTF_Quit();
    IMG_Quit();
    SDL_Quit();
}

void MonolithCinemaUI::loadAssetsAndData() {
    m_cfg = loadConfig();
    m_sound.init(m_cfg.sfxEnabled, m_cfg.bgmEnabled);
    m_sys = querySystemStatus();
    reloadInstalledGames();
    m_homebrew = scanHomebrewApps();
    freeUserTextures(m_users);
    m_users = scanUserProfiles(&m_lastUserIdx);
    m_userPickerIdx = m_lastUserIdx;

    // If a game is currently suspended in background, focus it immediately on return to Home
    int runIdx = findRunningGameIndex();
    if (runIdx >= 0) {
        m_gameIdx = runIdx;
        m_heroGameIdx = runIdx;
        m_focusRow = 1;
        m_heroShowsHomebrew = false;
    } else {
        m_heroGameIdx = m_gameIdx;
    }

    m_installer.start(m_cfg.webUploadPort);
    if (m_cfg.ftpEnabled) {
        m_ftpServer.start(m_cfg.ftpPort);
    }
    m_lanCatalog.refreshAsync(m_cfg.pcServerUrl, m_inventory);

    // If a game just failed to start or crashed on exit, open a clear Switch-style Error Popup Modal!
    if (m_lastFailedTitleId != 0 && (m_lastFailedTermRc != 0 || m_lastFailedExitReason != 0)) {
        std::string gameName;
        m_errorModalGameIdx = -1;
        for (int i = 0; i < static_cast<int>(m_games.size()); ++i) {
            if (m_games[i].titleId == m_lastFailedTitleId) {
                gameName = m_games[i].name;
                m_errorModalGameIdx = i;
                m_gameIdx = i;
                m_heroGameIdx = i;
                break;
            }
        }
        if (gameName.empty()) {
            char tidBuf[24];
            std::snprintf(tidBuf, sizeof(tidBuf), "%016llX", static_cast<unsigned long long>(m_lastFailedTitleId));
            gameName = tidBuf;
        }
        m_errorModalTitle = gameName;
        if (m_lastFailedTermRc != 0) {
            u32 mod  = 2000u + R_MODULE(m_lastFailedTermRc);
            u32 desc = R_DESCRIPTION(m_lastFailedTermRc);
            char codeBuf[48];
            std::snprintf(codeBuf, sizeof(codeBuf), "Error Code: %04u-%04u  (0x%08X)", mod, desc, m_lastFailedTermRc);
            m_errorModalCode = codeBuf;
            if (mod == 2002 && desc == 4075) {
                m_errorModalBody = "Corrupted software, update, or DLC data detected (SHA-256 hash mismatch). Delete this software under System > Software & Data (your save data is kept) and reinstall it from a verified copy.";
            } else if (mod == 2002 && desc == 1002) {
                m_errorModalBody = "A required game file or save data container could not be found (Fs::ResultTargetNotFound). Check your install or SD card.";
            } else if (mod == 2016 || (mod == 2155 && desc == 8007)) {
                m_errorModalBody = "Title signature or ticket verification failed. Ensure Atmosphère patches / sigpatches match your firmware and reinstall the title if needed.";
            } else {
                m_errorModalBody = "The software was closed because an error occurred (exitReason=" + std::to_string(m_lastFailedExitReason) + "). Check /monolith/boot.log or /atmosphere/crash_reports/ for details.";
            }
        } else {
            m_errorModalCode = "Unexpected Exit (Reason " + std::to_string(m_lastFailedExitReason) + ")";
            m_errorModalBody = "The software closed unexpectedly before starting. Check /monolith/boot.log or /atmosphere/crash_reports/ for details.";
        }
        m_errorModalOpen = true;
        m_sound.play(SfxId::Warn);
        m_lastFailedTitleId = 0;
        m_lastFailedExitReason = 0;
        m_lastFailedTermRc = 0;
    }
}

void MonolithCinemaUI::reloadInstalledGames() {
    m_metaClient.stop();
    m_curHeroTex = nullptr;
    m_prevHeroTex = nullptr;
    freeGameTextures(m_games);
    m_games = scanInstalledGames(m_cfg);
    m_inventory = scanInstalledInventory(m_games);
    if (m_gameIdx >= static_cast<int>(m_games.size())) m_gameIdx = 0;
    if (m_heroGameIdx >= static_cast<int>(m_games.size())) m_heroGameIdx = m_gameIdx;
    m_storageLoaded = false;
    m_lanCatalog.recomputeStatuses(m_inventory);
    m_metaClient.syncAsync(m_cfg.pcServerUrl, m_games, false);
}

void MonolithCinemaUI::ensureGameTextures(GameEntry& g) {
    if (g.cardTex && g.heroTex && g.boxArtTex) return;

    // Keep RAM lean: evict unused hero textures if too many are cached
    int heroCount = 0;
    for (const auto& item : m_games) {
        if (item.heroTex) heroCount++;
    }
    if (heroCount > 12) {
        for (auto& item : m_games) {
            if (&item != &g && item.heroTex && item.heroTex != m_curHeroTex && item.heroTex != m_prevHeroTex) {
                SDL_DestroyTexture(item.heroTex);
                item.heroTex = nullptr;
            }
        }
    }

    SDL_Surface* iconSurf = nullptr;
    if (!g.iconJpeg.empty()) {
        SDL_RWops* rw = SDL_RWFromConstMem(g.iconJpeg.data(), static_cast<int>(g.iconJpeg.size()));
        if (rw) iconSurf = IMG_Load_RW(rw, 1);
    }

    SDL_Surface* customSurf = nullptr;
    if (!g.customArtPath.empty()) {
        customSurf = IMG_Load(g.customArtPath.c_str());
    }

    SDL_Surface* boxSurf = nullptr;
    if (!g.boxArtPath.empty()) {
        boxSurf = IMG_Load(g.boxArtPath.c_str());
    }

    if (!g.cardTex) {
        SDL_Surface* cardSrc = customSurf ? customSurf : (boxSurf ? boxSurf : iconSurf);
        g.cardTex = m_gfx.createRoundedGameCard(cardSrc, g.accentColor, 232, 130, 16);
    }
    if (!g.heroTex) {
        g.heroTex = m_gfx.createHeroBackdrop(boxSurf ? boxSurf : iconSurf, customSurf, g.accentColor);
    }
    if (!g.boxArtTex) {
        SDL_Surface* coverSrc = boxSurf ? boxSurf : (iconSurf ? iconSurf : customSurf);
        g.boxArtTex = m_gfx.createRoundedBoxArt(coverSrc, g.accentColor, 148, 148, 16);
    }

    if (iconSurf)   SDL_FreeSurface(iconSurf);
    if (customSurf) SDL_FreeSurface(customSurf);
    if (boxSurf)    SDL_FreeSurface(boxSurf);
}

void MonolithCinemaUI::ensureHomebrewTextures(HomebrewEntry& h) {
    if (h.tileTex && h.heroTex) return;

    SDL_Surface* iconSurf = nullptr;
    if (!h.iconJpeg.empty()) {
        SDL_RWops* rw = SDL_RWFromConstMem(h.iconJpeg.data(), static_cast<int>(h.iconJpeg.size()));
        if (rw) iconSurf = IMG_Load_RW(rw, 1);
    }

    if (!h.tileTex) {
        h.tileTex = m_gfx.createHomebrewTile(iconSurf, h.cardColor, 192, 96, 16);
    }
    if (!h.heroTex) {
        h.heroTex = m_gfx.createHeroBackdrop(iconSurf, nullptr, h.cardColor);
    }
    if (iconSurf) SDL_FreeSurface(iconSurf);
}

void MonolithCinemaUI::ensureUserTexture(UserProfileEntry& u) {
    if (u.avatarTex) return;
    SDL_Surface* surf = nullptr;
    if (!u.iconJpeg.empty()) {
        SDL_RWops* rw = SDL_RWFromConstMem(u.iconJpeg.data(), static_cast<int>(u.iconJpeg.size()));
        if (rw) surf = IMG_Load_RW(rw, 1);
    }
    u.avatarTex = m_gfx.createRoundedBoxArt(surf, u.accentColor, 136, 136, 26);
    if (surf) SDL_FreeSurface(surf);
}

void MonolithCinemaUI::showToast(const std::string& msg, SDL_Color accent, double durationSec) {
    m_toastMsg = msg;
    m_toastColor = accent;
    m_toastTimer = durationSec;
}

void MonolithCinemaUI::editPcServerAddress() {
    std::string newUrl;
    if (promptPcServerUrl(m_cfg.pcServerUrl, newUrl)) {
        m_cfg.pcServerUrl = newUrl;
        saveConfig(m_cfg);
        m_lanCatalog.refreshAsync(m_cfg.pcServerUrl, m_inventory);
        m_metaClient.syncAsync(m_cfg.pcServerUrl, m_games, false);
        showToast("PC Server saved: " + m_cfg.pcServerUrl, COL_EMERALD);
    }
}

void MonolithCinemaUI::toggleFtpServer() {
    if (m_ftpServer.isRunning()) {
        m_ftpServer.stop();
        m_cfg.ftpEnabled = false;
        saveConfig(m_cfg);
        m_sound.play(SfxId::Back);
        showToast("Built-in FTP Server stopped.", COL_GOLD);
    } else {
        if (m_ftpServer.start(m_cfg.ftpPort)) {
            m_cfg.ftpEnabled = true;
            saveConfig(m_cfg);
            m_sound.play(SfxId::Select);
            showToast("FTP Server ON: ftp://" + m_sys.ipAddress + ":" + std::to_string(m_cfg.ftpPort), COL_EMERALD, 5.0);
        } else {
            m_cfg.ftpEnabled = false;
            saveConfig(m_cfg);
            m_sound.play(SfxId::Warn);
            showToast("Failed to start FTP Server on port " + std::to_string(m_cfg.ftpPort), COL_CRIMSON);
        }
    }
}

void MonolithCinemaUI::dispatchMenuCommand(MenuActionKind kind, u64 titleId, bool& running, u32 flags, const std::string& nroPath, AccountUid userUid) {
#ifdef MONOLITH_MENU_APPLET
    MenuCommand cmd {};
    cmd.kind = kind;
    cmd.titleId = titleId;
    cmd.userUid = userUid;
    cmd.flags = flags;
    if (!nroPath.empty()) {
        std::snprintf(cmd.nroPath, sizeof(cmd.nroPath), "%s", nroPath.c_str());
    }
    AppletStorage st {};
    if (R_SUCCEEDED(appletCreateStorage(&st, sizeof(cmd)))) {
        appletStorageWrite(&st, 0, &cmd, sizeof(cmd));
        // Note: appletPushOutData automatically closes &st
        appletPushOutData(&st);
    }
    running = false;
#else
    (void)flags;
    (void)userUid;
    switch (kind) {
        case MenuActionKind::LaunchGame:      launchSwitchGame(titleId); break;
        case MenuActionKind::LaunchHomebrew:  launchHomebrewNro(nroPath); running = false; break;
        case MenuActionKind::LaunchHbMenu:    launchHomebrewNro("sdmc:/monolith/hbmenu_orig.nro"); running = false; break;
        case MenuActionKind::OpenWifi:        openWifiSetupApplet(); m_sys = querySystemStatus(); break;
        case MenuActionKind::OpenControllers: openControllersApplet(); break;
        case MenuActionKind::OpenAlbum:       openAlbumApplet(); break;
        case MenuActionKind::OpenProfile:     openUserProfileApplet(); break;
        case MenuActionKind::RebootHekate:    rebootToHekate(); break;
        case MenuActionKind::Reboot:          rebootConsole(); break;
        case MenuActionKind::Shutdown:        shutdownConsole(); break;
        case MenuActionKind::Sleep:           enterSleepMode(); break;
        default: break;
    }
#endif
}

void MonolithCinemaUI::dispatchHomebrewLaunch(const std::string& nroPath, bool holdR, bool& running) {
    m_sound.play(SfxId::Launch);
    u64 donorTid = m_games.empty() ? 0 : m_games[0].titleId;
    u32 flags = holdR ? MENU_CMD_FLAG_HOLD_R : 0;
    if (nroPath == "__HBMENU__") {
        dispatchMenuCommand(MenuActionKind::LaunchHbMenu, donorTid, running, flags);
    } else {
        dispatchMenuCommand(MenuActionKind::LaunchHomebrew, donorTid, running, flags, nroPath);
    }
}

int MonolithCinemaUI::findRunningGameIndex() const {
    if (m_runningTitleId == 0) return -1;
    for (int i = 0; i < static_cast<int>(m_games.size()); ++i) {
        if (m_games[i].titleId == m_runningTitleId) return i;
    }
    return -1;
}

bool MonolithCinemaUI::isSelectedGameRunning() const {
    if (m_runningTitleId == 0 || m_heroShowsHomebrew || m_games.empty()) return false;
    const auto& g = m_games[m_heroGameIdx % m_games.size()];
    return g.titleId == m_runningTitleId;
}

void MonolithCinemaUI::requestLaunchGame(int gameIdx, bool holdR, bool& running) {
    if (gameIdx < 0 || gameIdx >= static_cast<int>(m_games.size())) return;

    // Holding R + A triggers Full-RAM hbmenu Title Takeover immediately without user picker delay
    if (holdR) {
        m_sound.play(SfxId::Launch);
        dispatchMenuCommand(MenuActionKind::LaunchGame, m_games[gameIdx].titleId, running, MENU_CMD_FLAG_HOLD_R);
        return;
    }

    // If this exact game is already suspended, resume it directly without asking to pick a user again
    if (m_runningTitleId != 0 && m_games[gameIdx].titleId == m_runningTitleId) {
        m_sound.play(SfxId::Launch);
        dispatchMenuCommand(MenuActionKind::ResumeGame, m_runningTitleId, running);
        return;
    }

    // Single-user Switch: launch straight in (just like stock "Skip Selection Screen")
    if (m_users.size() <= 1) {
        m_sound.play(SfxId::Launch);
        AccountUid uid = m_users.empty() ? AccountUid{} : m_users[0].uid;
        if (accountUidIsValid(&uid)) saveLastSelectedUser(uid);
        dispatchMenuCommand(MenuActionKind::LaunchGame, m_games[gameIdx].titleId, running, 0, "", uid);
        return;
    }

    // Multiple users present: open sleek Monolith Cinema "Select a User" modal!
    m_sound.play(SfxId::Select);
    m_pendingGameIdx = gameIdx;
    m_userPickerIdx = std::clamp(m_lastUserIdx, 0, static_cast<int>(m_users.size()) - 1);
    m_userPickerOpen = true;
    m_autoCycleSec = 0.0;
}

void MonolithCinemaUI::confirmUserPickerLaunch(int userIdx, bool holdR, bool& running) {
    if (m_pendingGameIdx < 0 || m_pendingGameIdx >= static_cast<int>(m_games.size())) {
        m_userPickerOpen = false;
        return;
    }
    AccountUid uid {};
    if (userIdx >= 0 && userIdx < static_cast<int>(m_users.size())) {
        m_lastUserIdx = userIdx;
        uid = m_users[userIdx].uid;
        saveLastSelectedUser(uid);
    }
    m_userPickerOpen = false;
    m_sound.play(SfxId::Launch);
    u32 flags = holdR ? MENU_CMD_FLAG_HOLD_R : 0;
    dispatchMenuCommand(MenuActionKind::LaunchGame, m_games[m_pendingGameIdx].titleId, running, flags, "", uid);
}

std::vector<LanGameEntry> MonolithCinemaUI::getFilteredLanGames() const {
    auto all = m_lanCatalog.games();
    if (m_lanFilterIdx == 0) return all;
    std::vector<LanGameEntry> out;
    for (const auto& g : all) {
        if (m_lanFilterIdx == 1 && g.state == LanInstallState::NotInstalled) out.push_back(g);
        else if (m_lanFilterIdx == 2 && g.state == LanInstallState::UpdateAvailable) out.push_back(g);
        else if (m_lanFilterIdx == 3 && g.state == LanInstallState::UpToDate) out.push_back(g);
    }
    return out;
}

int MonolithCinemaUI::measureText(const std::string& text, TTF_Font* font) {
    if (!font || text.empty()) return 0;
    int w = 0, h = 0;
    TTF_SizeUTF8(font, text.c_str(), &w, &h);
    return w;
}

void MonolithCinemaUI::drawText(const std::string& text, int x, int y, TTF_Font* font, SDL_Color c, int maxW, bool shadow) {
    if (!font || text.empty()) return;

    // FNV-1a cache key over (font ptr, maxW, raw text) — renders white glyph ONCE and tints on GPU!
    uint64_t key = 1469598103934665603ULL;
    auto mix = [&](uint64_t v) { key ^= v; key *= 1099511628211ULL; };
    mix(reinterpret_cast<uintptr_t>(font));
    mix(static_cast<uint64_t>(maxW));
    for (unsigned char ch : text) mix(ch);

    CachedTextTex entry {};
    auto it = m_textCache.find(key);
    if (it != m_textCache.end()) {
        entry = it->second;
    } else {
        std::string clipped = text;
        if (maxW > 0 && measureText(clipped, font) > maxW) {
            while (clipped.size() > 4 && measureText(clipped + "...", font) > maxW) {
                clipped.pop_back();
            }
            clipped += "...";
        }
        SDL_Surface* surf = TTF_RenderUTF8_Blended(font, clipped.c_str(), {255, 255, 255, 255});
        if (!surf) return;
        SDL_Texture* tex = SDL_CreateTextureFromSurface(m_renderer, surf);
        if (!tex) { SDL_FreeSurface(surf); return; }
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        entry = { tex, surf->w, surf->h };
        SDL_FreeSurface(surf);

        if (m_textCache.size() >= 384) {
            clearTextCache();
        }
        m_textCache[key] = entry;
    }

    if (!entry.tex) return;
    if (shadow) {
        SDL_SetTextureColorMod(entry.tex, 0, 0, 0);
        SDL_SetTextureAlphaMod(entry.tex, 215);
        SDL_Rect sdst {x + 2, y + 3, entry.w, entry.h};
        SDL_RenderCopy(m_renderer, entry.tex, nullptr, &sdst);
    }
    SDL_SetTextureColorMod(entry.tex, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(entry.tex, c.a);
    SDL_Rect dst {x, y, entry.w, entry.h};
    SDL_RenderCopy(m_renderer, entry.tex, nullptr, &dst);
}

void MonolithCinemaUI::drawWrappedText(const std::string& text, int x, int y, TTF_Font* font, SDL_Color c, int maxW, int maxLines, int lineHeight, bool shadow) {
    if (!font || text.empty() || maxLines <= 0) return;

    std::vector<std::string> words;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\n' || text[i] == '\r' || text[i] == '\t')) ++i;
        size_t start = i;
        while (i < text.size() && text[i] != ' ' && text[i] != '\n' && text[i] != '\r' && text[i] != '\t') ++i;
        if (i > start) words.push_back(text.substr(start, i - start));
    }

    std::vector<std::string> lines;
    std::string cur;
    size_t wIdx = 0;
    while (wIdx < words.size() && static_cast<int>(lines.size()) < maxLines) {
        std::string cand = cur.empty() ? words[wIdx] : (cur + " " + words[wIdx]);
        if (measureText(cand, font) <= maxW || cur.empty()) {
            cur = std::move(cand);
            wIdx++;
        } else {
            lines.push_back(std::move(cur));
            cur.clear();
        }
    }
    if (!cur.empty() && static_cast<int>(lines.size()) < maxLines) {
        lines.push_back(std::move(cur));
    }

    // Add ellipsis on the final line if there are remaining words
    if (wIdx < words.size() && !lines.empty()) {
        std::string& last = lines.back();
        while (last.size() > 4 && measureText(last + "...", font) > maxW) {
            size_t sp = last.rfind(' ');
            if (sp != std::string::npos && sp > 0) last.resize(sp);
            else last.pop_back();
        }
        while (!last.empty() && (last.back() == ',' || last.back() == '.' || last.back() == ';')) last.pop_back();
        last += "...";
    }

    for (int ln = 0; ln < static_cast<int>(lines.size()); ++ln) {
        drawText(lines[ln], x, y + ln * lineHeight, font, c, maxW, shadow);
    }
}

void MonolithCinemaUI::renderBackdrop() {
    SDL_Texture* desired = nullptr;
    if (m_heroShowsHomebrew && !m_homebrew.empty()) {
        auto& hb = m_homebrew[m_hbIdx % m_homebrew.size()];
        ensureHomebrewTextures(hb);
        desired = hb.heroTex;
    } else if (!m_games.empty()) {
        auto& g = m_games[m_heroGameIdx % m_games.size()];
        ensureGameTextures(g);
        desired = g.heroTex;
    }

    if (desired != m_curHeroTex) {
        m_prevHeroTex = m_curHeroTex;
        m_curHeroTex = desired;
        m_heroFade = 0.0f;
    }

    SDL_Rect full {0, 0, SCREEN_W, SCREEN_H};
    if (m_prevHeroTex && m_heroFade < 1.0f) {
        SDL_SetTextureAlphaMod(m_prevHeroTex, 255);
        SDL_RenderCopy(m_renderer, m_prevHeroTex, nullptr, &full);
    }
    if (m_curHeroTex) {
        SDL_SetTextureBlendMode(m_curHeroTex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureAlphaMod(m_curHeroTex, static_cast<Uint8>(std::clamp(m_heroFade, 0.0f, 1.0f) * 255.0f));
        SDL_RenderCopy(m_renderer, m_curHeroTex, nullptr, &full);
    }

    // Silky continuous 3-layer Monolith Cinema scrim
    m_gfx.drawHeroScrim();
}

void MonolithCinemaUI::renderTopBar() {
    // 1. Embedded metallic launcher emblem with warm amber-gold aura
    m_gfx.drawBrandLogo(32, 12, 56);
    m_hitRects.push_back({{24, 8, 72, 64}, TouchTarget::BrandLogo, 0});

    // 2. Frosted Pill Nav Bar (Matches monolith-cinema.html!)
    const char* labels[] = {"Home", "Games", "Homebrew", "Install", "System"};
    int navX = 104, navY = 18, navW = 544, navH = 44;
    m_gfx.drawRoundedBox(navX, navY, navW, navH, 22, COL_GLASS, COL_BORDER, 1);

    // L Bumper cap
    m_gfx.drawRoundedBox(navX + 8, navY + 11, 24, 22, 10, {255, 255, 255, 22}, COL_BORDER_SOFT, 1);
    drawText("L", navX + 16, navY + 14, m_fontMicro, COL_MUTED);

    int curX = navX + 38;
    for (int i = 0; i < 5; ++i) {
        bool active = (static_cast<int>(m_page) == i);
        int pillW = (i == 2) ? 104 : 88;
        if (active) {
            m_gfx.drawRoundedBox(curX, navY + 5, pillW, 34, 17, COL_WHITE, {0,0,0,0}, 0, {0,0,0,110}, 6);
            drawText(labels[i], curX + (pillW - measureText(labels[i], m_fontSmall)) / 2, navY + 12, m_fontSmall, COL_BLACK);
        } else {
            drawText(labels[i], curX + (pillW - measureText(labels[i], m_fontSmall)) / 2, navY + 12, m_fontSmall, COL_MUTED);
        }
        m_hitRects.push_back({{curX, navY, pillW, navH}, TouchTarget::NavTab, i});
        curX += pillW + 4;
    }

    // R Bumper cap
    m_gfx.drawRoundedBox(navX + navW - 32, navY + 11, 24, 22, 10, {255, 255, 255, 22}, COL_BORDER_SOFT, 1);
    drawText("R", navX + navW - 24, navY + 14, m_fontMicro, COL_MUTED);

    // 3. Top-Right Status Cluster (Clock + Settings Gear + Wi-Fi/Battery + Live Wi-Fi Install Pill)
    int rightEdge = SCREEN_W - 38;

    std::time_t now = std::time(nullptr);
    char clkBuf[16] = "12:00 PM";
    if (std::tm* lt = std::localtime(&now)) {
        std::strftime(clkBuf, sizeof(clkBuf), "%I:%M %p", lt);
        if (clkBuf[0] == '0') clkBuf[0] = ' ';
    }
    int clkW = measureText(clkBuf, m_fontTitle);
    drawText(clkBuf, rightEdge - clkW, 27, m_fontTitle, COL_WHITE, 0, true);

    // Settings Gear Button (matches geminiai / monolith-cinema.html)
    int gearX = rightEdge - clkW - 52;
    bool onSys = (m_page == PageId::System);
    m_gfx.drawRoundedBox(gearX, 20, 40, 40, 12, onSys ? COL_WHITE : COL_GLASS, COL_BORDER, 1);
    m_gfx.drawGearIcon(gearX + 20, 40, 22, onSys ? COL_BLACK : COL_MUTED);
    m_hitRects.push_back({{gearX - 4, 16, 48, 48}, TouchTarget::SettingsGear, 0});

    // Wi-Fi + Battery Pill
    int metW = 128;
    int metX = gearX - metW - 10;
    m_gfx.drawRoundedBox(metX, 20, metW, 40, 20, COL_GLASS, COL_BORDER, 1);
    m_gfx.drawGlowDot(metX + 18, 40, 4, m_sys.wifiConnected ? COL_EMERALD : COL_DIM);
    std::string metStr = std::string(m_sys.wifiConnected ? "Wi-Fi  " : "Off  ") + std::to_string(m_sys.batteryPercent) + "%";
    drawText(metStr, metX + 30, 31, m_fontSmall, COL_WHITE);
    m_hitRects.push_back({{metX, 18, metW, 44}, TouchTarget::SettingsGear, 1});

    // Live Background Wi-Fi Install + Built-in FTP Pill
    InstallJob activeJob;
    bool hasActive = m_installer.getActiveJob(activeJob);
    bool ftpOn = m_ftpServer.isRunning();
    std::string instLabel = hasActive
        ? ("Installing " + activeJob.title.substr(0, 14) + " (" + std::to_string(static_cast<int>(activeJob.progress)) + "%)")
        : (ftpOn ? ("FTP :" + std::to_string(m_cfg.ftpPort) + "  •  Wi-Fi Ready")
                 : (m_installer.isPaused() ? "Installer Paused" : "Wi-Fi Install Ready"));

    int instW = std::max(176, measureText(instLabel, m_fontSmall) + 42);
    int instX = metX - instW - 10;
    m_gfx.drawRoundedBox(instX, 20, instW, 40, 20,
                         hasActive ? SDL_Color{14, 72, 115, 220} : COL_GLASS,
                         hasActive ? COL_CYAN : COL_BORDER, 1,
                         hasActive ? SDL_Color{56, 189, 248, 70} : SDL_Color{0,0,0,0}, hasActive ? 10 : 0);
    m_gfx.drawGlowDot(instX + 18, 40, 5, hasActive ? COL_CYAN : (m_installer.isPaused() ? COL_DIM : COL_EMERALD));
    drawText(instLabel, instX + 32, 31, m_fontSmall, COL_WHITE, instW - 42);
    m_hitRects.push_back({{instX, 18, instW, 44}, TouchTarget::InstallStatusPill, 0});
}

void MonolithCinemaUI::renderHero() {
    if (m_page == PageId::Install || m_page == PageId::System) return;

    int x = 44;
    int y = 84;

    if (m_heroShowsHomebrew && !m_homebrew.empty()) {
        auto& hb = m_homebrew[m_hbIdx % m_homebrew.size()];

        // Category pill
        m_gfx.drawRoundedBox(x, y, 166, 30, 15, {245, 158, 11, 42}, {245, 158, 11, 140}, 1);
        drawText("★  HOMEBREW APP", x + 16, y + 8, m_fontMicro, COL_GOLD);

        // Counter pill
        char cnt[24];
        std::snprintf(cnt, sizeof(cnt), "%02d / %02d", m_hbIdx + 1, static_cast<int>(m_homebrew.size()));
        m_gfx.drawRoundedBox(x + 178, y, 76, 30, 15, COL_GLASS, COL_BORDER_SOFT, 1);
        drawText(cnt, x + 194, y + 8, m_fontMicro, COL_MUTED);

        drawText(hb.name, x, y + 40, m_fontHero, COL_WHITE, 780, true);
        if (!hb.author.empty()) {
            m_gfx.drawRoundedBox(x, y + 96, measureText(hb.author, m_fontMicro) + 22, 24, 7, {255, 255, 255, 26}, COL_BORDER, 1);
            drawText(hb.author, x + 11, y + 101, m_fontMicro, COL_WHITE);
        }
        drawText(hb.description, x, y + 128, m_fontBodyReg, COL_MUTED, 740, true);

        bool btnFocused = (m_focusRow == 0);
        m_gfx.drawRoundedBox(x, y + 166, 204, 46, 23,
                             btnFocused ? COL_GOLD : COL_WHITE,
                             btnFocused ? COL_WHITE : SDL_Color{0,0,0,0}, btnFocused ? 2 : 0,
                             btnFocused ? COL_GOLD_GLOW : SDL_Color{0,0,0,110}, btnFocused ? 14 : 8);
        drawText("▶  Open App", x + 44, y + 179, m_fontBody, COL_BLACK);
        m_hitRects.push_back({{x, y + 166, 204, 46}, TouchTarget::HeroPlay, 0});
        return;
    }

    if (m_games.empty()) {
        drawText("Switch Homescreen Replacement", x, y + 40, m_fontHero, COL_WHITE, 820, true);
        drawText("Press R to open the Install tab and browse your Home Network games.", x, y + 100, m_fontBodyReg, COL_MUTED, 760, true);
        return;
    }

    auto& g = m_games[m_heroGameIdx % m_games.size()];
    ensureGameTextures(g);
    bool isRunningThis = (m_runningTitleId != 0 && g.titleId == m_runningTitleId);

    // Category pill
    SDL_Color bCol = isRunningThis ? COL_EMERALD : COL_CYAN;
    std::string bTxt = isRunningThis ? "●  CURRENTLY PLAYING" : "★  IN YOUR LIBRARY";
    int bW = measureText(bTxt, m_fontMicro) + 32;
    m_gfx.drawRoundedBox(x, y, bW, 28, 14, {bCol.r, bCol.g, bCol.b, 46}, {bCol.r, bCol.g, bCol.b, 145}, 1);
    drawText(bTxt, x + 16, y + 7, m_fontMicro, bCol);

    // Auto-cycle counter + smooth 30s gold progress bar pill
    int tX = x + bW + 12;
    char cnt[24];
    std::snprintf(cnt, sizeof(cnt), "%02d / %02d", (m_heroGameIdx % static_cast<int>(m_games.size())) + 1, static_cast<int>(m_games.size()));
    m_gfx.drawRoundedBox(tX, y, 132, 28, 14, COL_GLASS, COL_BORDER_SOFT, 1);
    drawText(cnt, tX + 14, y + 7, m_fontMicro, COL_MUTED);
    m_gfx.drawRoundedBox(tX + 74, y + 12, 44, 5, 2, {255, 255, 255, 48});
    int fillW = std::max(4, static_cast<int>(44.0 * std::min(1.0, m_autoCycleSec / HERO_AUTO_CYCLE_SEC)));
    m_gfx.drawRoundedBox(tX + 74, y + 12, fillW, 5, 2, COL_GOLD);

    // Cinema Hero Title
    drawText(g.name, x, y + 34, m_fontHero, COL_WHITE, 790, true);

    // Rich Metadata Chips Row (Publisher, Genre, Release Year, Players, Version)
    int mx = x;
    int my = y + 84;
    if (!g.publisher.empty()) {
        int pw = measureText(g.publisher, m_fontMicro) + 20;
        m_gfx.drawRoundedBox(mx, my, pw, 24, 7, {255, 255, 255, 26}, COL_BORDER, 1);
        drawText(g.publisher, mx + 10, my + 5, m_fontMicro, COL_WHITE);
        mx += pw + 8;
    }
    if (!g.genre.empty()) {
        int gw = measureText(g.genre, m_fontMicro) + 20;
        m_gfx.drawRoundedBox(mx, my, gw, 24, 7, {56, 189, 248, 34}, {56, 189, 248, 110}, 1);
        drawText(g.genre, mx + 10, my + 5, m_fontMicro, COL_CYAN);
        mx += gw + 8;
    }
    std::string metaTrail;
    if (!g.releaseYear.empty()) metaTrail += g.releaseYear;
    if (g.players > 0) {
        if (!metaTrail.empty()) metaTrail += "  •  ";
        metaTrail += (g.players == 1) ? "1 Player" : ("1-" + std::to_string(g.players) + " Players");
    }
    if (!g.displayVersion.empty()) {
        if (!metaTrail.empty()) metaTrail += "  •  ";
        metaTrail += "v" + g.displayVersion;
    }
    if (!metaTrail.empty()) {
        drawText(metaTrail, mx + 4, my + 4, m_fontSmall, COL_GOLD, 980 - mx, true);
    }

    // Real Multi-Line Wrapped Game Synopsis (up to 3 crisp lines!)
    drawWrappedText(g.description, x, y + 116, m_fontBodyReg, COL_MUTED, 760, 3, 21, true);

    // Rounded Pill Action Deck: Play/Resume Game + (optional) Close Software
    if (!isRunningThis && m_heroBtnIdx > 0) m_heroBtnIdx = 0;
    bool playFocus  = (m_focusRow == 0 && m_heroBtnIdx == 0);
    bool closeFocus = (isRunningThis && m_focusRow == 0 && m_heroBtnIdx == 1);

    std::string playTxt = isRunningThis ? "▶  Resume Game" : "▶  Play Game";
    int playW = isRunningThis ? 204 : 192;
    SDL_Color playFill = playFocus ? (isRunningThis ? COL_EMERALD : COL_GOLD) : COL_WHITE;
    SDL_Color playGlow = playFocus ? (isRunningThis ? COL_EMERALD_GLOW : COL_GOLD_GLOW) : SDL_Color{0,0,0,120};
    m_gfx.drawRoundedBox(x, y + 186, playW, 44, 22,
                         playFill,
                         playFocus ? COL_WHITE : SDL_Color{0,0,0,0}, playFocus ? 2 : 0,
                         playGlow, playFocus ? 16 : 8);
    drawText(playTxt, x + (playW - measureText(playTxt, m_fontBody)) / 2, y + 198, m_fontBody, COL_BLACK);
    m_hitRects.push_back({{x, y + 186, playW, 44}, TouchTarget::HeroPlay, 0});

    if (isRunningThis) {
        int nextBtnX = x + playW + 14;
        std::string closeTxt = "✕  Close Software";
        int closeW = measureText(closeTxt, m_fontBody) + 46;
        m_gfx.drawRoundedBox(nextBtnX, y + 186, closeW, 44, 22,
                             closeFocus ? COL_CRIMSON : SDL_Color{239, 68, 68, 42},
                             closeFocus ? COL_WHITE : SDL_Color{239, 68, 68, 165}, closeFocus ? 2 : 1,
                             closeFocus ? COL_CRIMSON_GLOW : SDL_Color{0,0,0,0}, closeFocus ? 14 : 0);
        drawText(closeTxt, nextBtnX + 23, y + 198, m_fontBody, COL_WHITE);
        m_hitRects.push_back({{nextBtnX, y + 186, closeW, 44}, TouchTarget::HeroCloseGame, 0});
    }

    // Crisp Framed Official Box Art Showcase on upper-right
    if (g.boxArtTex) {
        int bx = SCREEN_W - 44 - 148;
        int by = 102;
        m_gfx.drawRoundedBox(bx - 4, by - 4, 156, 156, 18, {5, 7, 12, 160}, {255, 255, 255, 42}, 1, {0, 0, 0, 170}, 16);
        SDL_Rect boxDst {bx, by, 148, 148};
        SDL_RenderCopy(m_renderer, g.boxArtTex, nullptr, &boxDst);
        m_hitRects.push_back({{bx - 4, by - 4, 156, 156}, TouchTarget::HeroBoxArt, 0});
    }
}

void MonolithCinemaUI::renderHomeShelves() {
    // Row 1: Installed Games Cinema Cards (232x130, rounded 16px, full-bleed art + white glow halo!)
    int gY = 342;
    drawText("CONTINUE PLAYING & YOUR GAMES (" + std::to_string(m_games.size()) + ")", 44, gY - 24, m_fontMicro, COL_DIM);

    const int cardW = 232, cardH = 130, gap = 16;
    const int startX = 44;

    for (int i = 0; i < static_cast<int>(m_games.size()); ++i) {
        int cx = startX + i * (cardW + gap) - static_cast<int>(m_gameScrollX);
        if (cx + cardW < -20 || cx > SCREEN_W + 20) continue;

        bool focused = (m_focusRow == 1 && i == m_gameIdx);
        bool heroSel = (!m_heroShowsHomebrew && i == m_gameIdx);
        int dw = focused ? cardW + 10 : cardW;
        int dh = focused ? cardH + 6  : cardH;
        int dx = focused ? cx - 5 : cx;
        int dy = focused ? gY - 7 : gY;

        auto& g = m_games[i];
        ensureGameTextures(g);

        if (g.cardTex) {
            SDL_Rect dst {dx, dy, dw, dh};
            SDL_RenderCopy(m_renderer, g.cardTex, nullptr, &dst);
        }
        bool isPlaying = (m_runningTitleId != 0 && g.titleId == m_runningTitleId);
        if (isPlaying) {
            m_gfx.drawRoundedBox(dx + 8, dy + 8, 86, 22, 11, {5, 18, 14, 225}, COL_EMERALD, 1);
            m_gfx.drawGlowDot(dx + 19, dy + 19, 3, COL_EMERALD);
            drawText("PLAYING", dx + 28, dy + 12, m_fontMicro, COL_EMERALD);
        }

        drawText(g.name, dx + 12, dy + dh - 40, m_fontSmall, COL_WHITE, dw - 24, true);
        drawText(isPlaying ? "Suspended • X: Close" : (g.publisher.empty() ? "Installed" : g.publisher),
                 dx + 12, dy + dh - 20, m_fontMicro, isPlaying ? COL_EMERALD : COL_GOLD, dw - 24);

        if (focused) {
            m_gfx.drawFocusHalo(dx, dy, dw, dh, 16, isPlaying ? COL_EMERALD : COL_WHITE, 3,
                                isPlaying ? COL_EMERALD_GLOW : COL_WHITE_GLOW, 16);
        } else if (isPlaying) {
            m_gfx.drawFocusHalo(dx, dy, dw, dh, 16, COL_EMERALD, 2, COL_EMERALD_GLOW, 10);
        } else if (heroSel) {
            m_gfx.drawFocusHalo(dx, dy, dw, dh, 16, {255, 255, 255, 120}, 2, {0,0,0,0}, 0);
        }
        m_hitRects.push_back({{dx, dy, dw, dh}, TouchTarget::GameCard, i});
    }

    // Row 2: Homebrew & Apps Developer Tiles (192x96, rounded 16px, diagonal gradient!)
    int hY = 532;
    drawText("HOMEBREW & APPS (" + std::to_string(m_homebrew.size()) + ")", 44, hY - 24, m_fontMicro, COL_DIM);

    const int hbW = 192, hbH = 96, hbGap = 14;
    if (m_homebrew.empty()) {
        m_gfx.drawRoundedBox(44, hY, 470, 74, 16, COL_CARD, COL_BORDER, 1);
        drawText("Place .nro homebrew apps in sdmc:/switch/ to see them here.", 62, hY + 28, m_fontSmall, COL_MUTED);
    } else {
        for (int i = 0; i < static_cast<int>(m_homebrew.size()); ++i) {
            int cx = startX + i * (hbW + hbGap) - static_cast<int>(m_hbScrollX);
            if (cx + hbW < -20 || cx > SCREEN_W + 20) continue;

            bool focused = (m_focusRow == 2 && i == m_hbIdx);
            int dw = focused ? hbW + 8 : hbW;
            int dh = focused ? hbH + 4 : hbH;
            int dx = focused ? cx - 4 : cx;
            int dy = focused ? hY - 6 : hY;

            auto& hb = m_homebrew[i];
            ensureHomebrewTextures(hb);

            if (hb.tileTex) {
                SDL_Rect dst {dx, dy, dw, dh};
                SDL_RenderCopy(m_renderer, hb.tileTex, nullptr, &dst);
            }
            drawText(hb.name, dx + 14, dy + dh - 36, m_fontSmall, COL_WHITE, dw - 24, true);
            drawText(hb.author.empty() ? "Homebrew" : hb.author, dx + 14, dy + dh - 18, m_fontMicro, COL_MUTED, dw - 24);

            if (focused) {
                m_gfx.drawFocusHalo(dx, dy, dw, dh, 16, COL_WHITE, 3, COL_WHITE_GLOW, 16);
            }
            m_hitRects.push_back({{dx, dy, dw, dh}, TouchTarget::HomebrewCard, i});
        }
    }
}

void MonolithCinemaUI::renderGamesShelves() {
    int gY = 368;
    drawText("YOUR COMPLETE GAME LIBRARY (" + std::to_string(m_games.size()) + ")", 44, gY - 24, m_fontMicro, COL_DIM);

    const int cardW = 246, cardH = 142, gap = 18;
    int scrollOff = static_cast<int>(m_gamesPageScrollX);

    for (int i = 0; i < static_cast<int>(m_games.size()); ++i) {
        int cx = 44 + i * (cardW + gap) - scrollOff;
        if (cx + cardW < -20 || cx > SCREEN_W + 20) continue;

        bool focused = (m_focusRow == 1 && i == m_gameIdx);
        int dw = focused ? cardW + 10 : cardW;
        int dh = focused ? cardH + 6  : cardH;
        int dx = focused ? cx - 5 : cx;
        int dy = focused ? gY - 7 : gY;

        auto& g = m_games[i];
        ensureGameTextures(g);
        if (g.cardTex) {
            SDL_Rect dst {dx, dy, dw, dh};
            SDL_RenderCopy(m_renderer, g.cardTex, nullptr, &dst);
        }
        bool isPlaying = (m_runningTitleId != 0 && g.titleId == m_runningTitleId);
        if (isPlaying) {
            m_gfx.drawRoundedBox(dx + 8, dy + 8, 86, 22, 11, {5, 18, 14, 225}, COL_EMERALD, 1);
            m_gfx.drawGlowDot(dx + 19, dy + 19, 3, COL_EMERALD);
            drawText("PLAYING", dx + 28, dy + 12, m_fontMicro, COL_EMERALD);
        }
        drawText(g.name, dx + 12, dy + dh - 40, m_fontSmall, COL_WHITE, dw - 24, true);
        drawText(isPlaying ? "Suspended • X: Close" : (g.publisher.empty() ? "Installed" : g.publisher),
                 dx + 12, dy + dh - 20, m_fontMicro, isPlaying ? COL_EMERALD : COL_GOLD, dw - 24);
        if (focused) {
            m_gfx.drawFocusHalo(dx, dy, dw, dh, 16, isPlaying ? COL_EMERALD : COL_WHITE, 3,
                                isPlaying ? COL_EMERALD_GLOW : COL_WHITE_GLOW, 16);
        } else if (isPlaying) {
            m_gfx.drawFocusHalo(dx, dy, dw, dh, 16, COL_EMERALD, 2, COL_EMERALD_GLOW, 10);
        }
        m_hitRects.push_back({{dx, dy, dw, dh}, TouchTarget::GameCard, i});
    }
}

void MonolithCinemaUI::renderHomebrewShelves() {
    int hY = 384;
    drawText("HOMEBREW APPLICATIONS (" + std::to_string(m_homebrew.size()) + ")", 44, hY - 26, m_fontMicro, COL_DIM);

    const int hbW = 224, hbH = 114, gap = 16;
    for (int i = 0; i < static_cast<int>(m_homebrew.size()); ++i) {
        int cx = 44 + i * (hbW + gap) - static_cast<int>(m_hbScrollX);
        if (cx + hbW < -20 || cx > SCREEN_W + 20) continue;

        bool focused = (m_focusRow == 1 && i == m_hbIdx);
        int dw = focused ? hbW + 10 : hbW;
        int dh = focused ? hbH + 6  : hbH;
        int dx = focused ? cx - 5 : cx;
        int dy = focused ? hY - 7 : hY;

        auto& hb = m_homebrew[i];
        ensureHomebrewTextures(hb);
        if (hb.tileTex) {
            SDL_Rect dst {dx, dy, dw, dh};
            SDL_RenderCopy(m_renderer, hb.tileTex, nullptr, &dst);
        }
        drawText(hb.name, dx + 14, dy + dh - 38, m_fontSmall, COL_WHITE, dw - 26, true);
        drawText(hb.author.empty() ? "Homebrew" : hb.author, dx + 14, dy + dh - 18, m_fontMicro, COL_MUTED, dw - 26);
        if (focused) {
            m_gfx.drawFocusHalo(dx, dy, dw, dh, 16, COL_WHITE, 3, COL_WHITE_GLOW, 16);
        }
        m_hitRects.push_back({{dx, dy, dw, dh}, TouchTarget::HomebrewCard, i});
    }
}

void MonolithCinemaUI::renderInstallPage() {
    // Left Rounded Glass Card: Web Browser Upload + Storage + Background Queue
    int lx = 44, ly = 90, lw = 452, lh = 568;
    m_gfx.drawRoundedBox(lx, ly, lw, lh, 18, COL_CARD, COL_BORDER, 1);

    drawText("Send Games Over Wi-Fi", lx + 22, ly + 18, m_fontTitle, COL_WHITE);
    drawText("Open in any PC or phone browser:", lx + 22, ly + 48, m_fontSmall, COL_MUTED);

    std::string webUrl = "http://" + m_sys.ipAddress + ":" + std::to_string(m_cfg.webUploadPort);
    m_gfx.drawRoundedBox(lx + 22, ly + 72, lw - 44, 42, 13, {14, 165, 233, 30}, {56, 189, 248, 120}, 1);
    drawText(webUrl, lx + 36, ly + 82, m_fontBody, COL_CYAN);

    // Built-in Toggleable FTP Server bar (tap or press + on Install tab!)
    bool ftpOn = m_ftpServer.isRunning();
    m_gfx.drawRoundedBox(lx + 22, ly + 120, lw - 44, 34, 12,
                         ftpOn ? SDL_Color{16, 185, 129, 32} : SDL_Color{255, 255, 255, 12},
                         ftpOn ? COL_EMERALD : COL_BORDER_SOFT, 1);
    m_gfx.drawGlowDot(lx + 38, ly + 137, 4, ftpOn ? COL_EMERALD : COL_DIM);
    std::string ftpBarTxt = ftpOn
        ? ("FTP ON: ftp://" + m_sys.ipAddress + ":" + std::to_string(m_cfg.ftpPort) + "  (+ / Tap to Stop)")
        : ("FTP Server: OFF   (+ / Tap to Start on :" + std::to_string(m_cfg.ftpPort) + ")");
    drawText(ftpBarTxt, lx + 50, ly + 130, m_fontMicro, ftpOn ? COL_EMERALD : COL_MUTED, lw - 80);
    m_hitRects.push_back({{lx + 22, ly + 118, lw - 44, 38}, TouchTarget::InstallToggleFtp, 0});

    // Smooth Rounded Storage Bars
    char sdBuf[64], nandBuf[64];
    std::snprintf(sdBuf, sizeof(sdBuf), "microSD Card: %.1f GB free of %.1f GB", m_sys.sdFreeGB, m_sys.sdTotalGB);
    std::snprintf(nandBuf, sizeof(nandBuf), "Console Storage: %.1f GB free of %.1f GB", m_sys.nandFreeGB, m_sys.nandTotalGB);

    drawText(sdBuf, lx + 22, ly + 164, m_fontMicro, COL_MUTED);
    m_gfx.drawRoundedBox(lx + 22, ly + 181, lw - 44, 9, 4, {255, 255, 255, 28});
    float sdRatio = (m_sys.sdTotalGB > 0.1) ? static_cast<float>(1.0 - m_sys.sdFreeGB / m_sys.sdTotalGB) : 0.0f;
    int sdFill = std::max(10, static_cast<int>((lw - 44) * std::clamp(sdRatio, 0.0f, 1.0f)));
    m_gfx.drawRoundedBox(lx + 22, ly + 181, sdFill, 9, 4, COL_GOLD);

    drawText(nandBuf, lx + 22, ly + 200, m_fontMicro, COL_MUTED);
    m_gfx.drawRoundedBox(lx + 22, ly + 217, lw - 44, 9, 4, {255, 255, 255, 28});
    float nandRatio = (m_sys.nandTotalGB > 0.1) ? static_cast<float>(1.0 - m_sys.nandFreeGB / m_sys.nandTotalGB) : 0.0f;
    int nandFill = std::max(10, static_cast<int>((lw - 44) * std::clamp(nandRatio, 0.0f, 1.0f)));
    m_gfx.drawRoundedBox(lx + 22, ly + 217, nandFill, 9, 4, COL_CYAN);

    // Live Background Activity Queue + Cancel / Clear controls
    drawText("BACKGROUND INSTALL QUEUE", lx + 22, ly + 244, m_fontMicro, COL_GOLD);
    auto jobs = m_installer.getJobsSnapshot();
    bool hasBusyJobs = m_installer.hasActiveOrQueuedJobs();
    if (hasBusyJobs) {
        int cBtnW = 112;
        int cBtnX = lx + lw - 22 - cBtnW;
        m_gfx.drawRoundedBox(cBtnX, ly + 236, cBtnW, 26, 13, {239, 68, 68, 42}, {239, 68, 68, 175}, 1);
        drawText("- : Cancel", cBtnX + 20, ly + 242, m_fontMicro, COL_CRIMSON);
        m_hitRects.push_back({{cBtnX - 4, ly + 232, cBtnW + 8, 34}, TouchTarget::InstallCancelAll, 0});
    } else if (!jobs.empty()) {
        int cBtnW = 98;
        int cBtnX = lx + lw - 22 - cBtnW;
        m_gfx.drawRoundedBox(cBtnX, ly + 236, cBtnW, 26, 13, {255, 255, 255, 16}, COL_BORDER_SOFT, 1);
        drawText("- : Clear", cBtnX + 18, ly + 242, m_fontMicro, COL_MUTED);
        m_hitRects.push_back({{cBtnX - 4, ly + 232, cBtnW + 8, 34}, TouchTarget::InstallClearDone, 0});
    }

    if (jobs.empty()) {
        m_gfx.drawRoundedBox(lx + 22, ly + 270, lw - 44, 72, 14, {255, 255, 255, 10}, COL_BORDER_SOFT, 1);
        drawText("No active transfers.", lx + 36, ly + 286, m_fontSmall, COL_WHITE);
        drawText("Pick a game on the right to stream-install over Wi-Fi.", lx + 36, ly + 308, m_fontMicro, COL_DIM);
    } else {
        int jy = ly + 270;
        for (size_t i = 0; i < std::min<size_t>(jobs.size(), 4); ++i) {
            const auto& j = jobs[i];
            bool act = (j.status == JobStatus::Active);
            bool fail = (j.status == JobStatus::Failed);
            bool done = (j.status == JobStatus::Done);
            SDL_Color cardBg = act ? SDL_Color{14, 165, 233, 28}
                                   : (fail ? SDL_Color{239, 68, 68, 22} : SDL_Color{255, 255, 255, 10});
            SDL_Color cardBd = act ? COL_CYAN : (fail ? SDL_Color{239, 68, 68, 140} : COL_BORDER_SOFT);
            m_gfx.drawRoundedBox(lx + 22, jy, lw - 44, 62, 13, cardBg, cardBd, 1);

            char rightBuf[36];
            SDL_Color rightCol = COL_CYAN;
            if (done) {
                std::snprintf(rightBuf, sizeof(rightBuf), "Ready");
                rightCol = COL_EMERALD;
            } else if (fail) {
                std::snprintf(rightBuf, sizeof(rightBuf), j.stageText == "Cancelled" ? "Cancelled" : "Failed");
                rightCol = COL_CRIMSON;
            } else if (act && j.speedMBs > 0.05f) {
                std::snprintf(rightBuf, sizeof(rightBuf), "%d%% • %.1f MB/s", static_cast<int>(j.progress), j.speedMBs);
            } else {
                std::snprintf(rightBuf, sizeof(rightBuf), "%d%%", static_cast<int>(j.progress));
            }
            int rightW = measureText(rightBuf, m_fontMicro);
            drawText(j.title, lx + 34, jy + 8, m_fontSmall, COL_WHITE, lw - 88 - rightW);
            drawText(rightBuf, lx + lw - 34 - rightW, jy + 10, m_fontMicro, rightCol);

            m_gfx.drawRoundedBox(lx + 34, jy + 31, lw - 68, 7, 3, {255, 255, 255, 32});
            int pf = std::max(6, static_cast<int>((lw - 68) * (j.progress / 100.0f)));
            SDL_Color barCol = done ? COL_EMERALD : (fail ? COL_CRIMSON : COL_CYAN);
            m_gfx.drawRoundedBox(lx + 34, jy + 31, pf, 7, 3, barCol);
            drawText(j.stageText, lx + 34, jy + 43, m_fontMicro, fail ? COL_CRIMSON : COL_MUTED, lw - 68);
            jy += 70;
        }
    }

    // Right Rounded Glass Card: Grouped Home Network Games (ONE row per game + Smart Update Detection!)
    int rx = 516, ry = 90, rw = SCREEN_W - 516 - 44, rh = 568;
    m_gfx.drawRoundedBox(rx, ry, rw, rh, 18, COL_CARD, COL_BORDER, 1);

    drawText("Home Network Games (Your PC)", rx + 22, ry + 18, m_fontTitle, COL_WHITE);
    drawText(m_lanCatalog.statusMessage(), rx + 22, ry + 48, m_fontMicro, COL_CYAN, rw - 240);

    // Tappable PC IP & Refresh action pills in top-right of Install card
    int ipBtnW = 86, refBtnW = 94;
    int refBtnX = rx + rw - 22 - refBtnW;
    int ipBtnX  = refBtnX - 8 - ipBtnW;
    m_gfx.drawRoundedBox(ipBtnX, ry + 18, ipBtnW, 30, 15, {245, 158, 11, 28}, {245, 158, 11, 120}, 1);
    drawText("X: PC IP", ipBtnX + 14, ry + 26, m_fontMicro, COL_GOLD);
    m_hitRects.push_back({{ipBtnX, ry + 14, ipBtnW, 38}, TouchTarget::LanEditIp, 0});

    m_gfx.drawRoundedBox(refBtnX, ry + 18, refBtnW, 30, 15, {56, 189, 248, 28}, {56, 189, 248, 120}, 1);
    drawText("Y: Refresh", refBtnX + 12, ry + 26, m_fontMicro, COL_CYAN);
    m_hitRects.push_back({{refBtnX, ry + 14, refBtnW, 38}, TouchTarget::LanRefresh, 0});

    // Filter Pills (All / Not Installed / Updates / Installed — tap or Left/Right!)
    const char* lanFilters[] = {"All", "Not Installed", "Updates", "Installed"};
    int lfx = rx + 22, lfy = ry + 72;
    for (int i = 0; i < 4; ++i) {
        bool sel = (m_lanFilterIdx == i);
        int fw = measureText(lanFilters[i], m_fontMicro) + 28;
        m_gfx.drawRoundedBox(lfx, lfy, fw, 28, 14, sel ? COL_WHITE : SDL_Color{255,255,255,14}, COL_BORDER_SOFT, 1);
        drawText(lanFilters[i], lfx + 14, lfy + 7, m_fontMicro, sel ? COL_BLACK : COL_MUTED);
        m_hitRects.push_back({{lfx, lfy - 4, fw, 36}, TouchTarget::LanFilter, i});
        lfx += fw + 8;
    }

    auto lanGames = getFilteredLanGames();
    if (m_lanIdx >= static_cast<int>(lanGames.size())) m_lanIdx = std::max(0, static_cast<int>(lanGames.size()) - 1);

    if (lanGames.empty()) {
        m_gfx.drawRoundedBox(rx + 22, ry + 118, rw - 44, 104, 14, {255, 255, 255, 10}, COL_BORDER_SOFT, 1);
        drawText(m_lanCatalog.isConnected() ? "No games match this filter (use Left/Right to switch filter)"
                                            : "Start start_game_server.bat on your PC, then press Y to refresh.",
                 rx + 36, ry + 142, m_fontSmall, COL_MUTED, rw - 72);
        drawText("PC Server: " + m_cfg.pcServerUrl + "   (Press X to edit IP)", rx + 36, ry + 174, m_fontSmall, COL_GOLD, rw - 72);
    } else {
        int itemY = ry + 112;
        int startIdx = std::max(0, m_lanIdx - 5);
        for (int i = startIdx; i < static_cast<int>(lanGames.size()) && i < startIdx + 6; ++i) {
            const auto& lg = lanGames[i];
            bool focused = (i == m_lanIdx);

            m_gfx.drawRoundedBox(rx + 22, itemY, rw - 44, 64, 14,
                                 focused ? SDL_Color{255, 255, 255, 32} : SDL_Color{255, 255, 255, 11},
                                 focused ? COL_WHITE : COL_BORDER_SOFT, focused ? 2 : 1,
                                 focused ? COL_WHITE_GLOW : SDL_Color{0,0,0,0}, focused ? 10 : 0);

            drawText(lg.title, rx + 36, itemY + 10, m_fontBody, COL_WHITE, rw - 255);

            // Friendly subtitle showing grouped content + size to download
            char subBuf[128];
            if (lg.state == LanInstallState::UpToDate) {
                std::snprintf(subBuf, sizeof(subBuf), "%s • %.2f GB", lg.contentSummary.c_str(), lg.sizeGB);
            } else if (lg.state == LanInstallState::UpdateAvailable) {
                std::snprintf(subBuf, sizeof(subBuf), "%s • %.2f GB new content to install", lg.contentSummary.c_str(), lg.missingSizeGB);
            } else {
                std::snprintf(subBuf, sizeof(subBuf), "%s • %.2f GB", lg.contentSummary.c_str(), lg.sizeGB);
            }
            drawText(subBuf, rx + 36, itemY + 37, m_fontMicro, COL_MUTED, rw - 255);

            // Smart color-coded rounded status pill!
            SDL_Color bc = COL_GOLD;
            SDL_Color bgFill = {245, 158, 11, 38};
            if (lg.state == LanInstallState::UpToDate) {
                bc = COL_EMERALD;
                bgFill = {16, 185, 129, 38};
            } else if (lg.state == LanInstallState::UpdateAvailable) {
                bc = COL_CYAN;
                bgFill = {56, 189, 248, 38};
            }

            int bw = measureText(lg.statusBadge, m_fontMicro) + 24;
            m_gfx.drawRoundedBox(rx + rw - 36 - bw, itemY + 18, bw, 28, 14, bgFill, bc, 1);
            drawText(lg.statusBadge, rx + rw - 24 - bw, itemY + 25, m_fontMicro, bc);
            m_hitRects.push_back({{rx + 22, itemY, rw - 44, 64}, TouchTarget::LanGameRow, i});

            itemY += 72;
        }
    }
}

void MonolithCinemaUI::refreshStorageAndSaves(bool force) {
    if (m_storageLoaded && !force) return;
    m_sys = querySystemStatus();
    m_softwareStorage = scanSoftwareStorage(m_games);
    m_saveEntries = scanSaveDataEntries(m_games, m_users);
    m_sysmodules = scanSysmodules();
    m_storageLoaded = true;
    if (m_sysSoftwareIdx >= static_cast<int>(m_softwareStorage.size())) {
        m_sysSoftwareIdx = std::max(0, static_cast<int>(m_softwareStorage.size()) - 1);
    }
    auto filt = getFilteredSaveEntries();
    if (m_sysSaveIdx >= static_cast<int>(filt.size())) {
        m_sysSaveIdx = std::max(0, static_cast<int>(filt.size()) - 1);
    }
    if (m_sysModuleIdx >= static_cast<int>(m_sysmodules.size())) {
        m_sysModuleIdx = std::max(0, static_cast<int>(m_sysmodules.size()) - 1);
    }
}

void MonolithCinemaUI::refreshSysmodules() {
    m_sysmodules = scanSysmodules();
    if (m_sysModuleIdx >= static_cast<int>(m_sysmodules.size())) {
        m_sysModuleIdx = std::max(0, static_cast<int>(m_sysmodules.size()) - 1);
    }
}

void MonolithCinemaUI::refreshFileManager() {
    m_fmEntries = listSdDirectory(m_fmPath);
    if (m_fmIdx >= static_cast<int>(m_fmEntries.size())) {
        m_fmIdx = std::max(0, static_cast<int>(m_fmEntries.size()) - 1);
    }
}

void MonolithCinemaUI::closeFileViewer() {
    m_fileViewerOpen = false;
    m_fileViewerIsImage = false;
    m_fileViewerLines.clear();
    m_fileViewerScroll = 0;
    if (m_fileViewerTex) {
        SDL_DestroyTexture(m_fileViewerTex);
        m_fileViewerTex = nullptr;
        m_fileViewerTexW = 0;
        m_fileViewerTexH = 0;
    }
}

void MonolithCinemaUI::openFileManagerEntry(int idx, bool& running) {
    if (idx < 0 || idx >= static_cast<int>(m_fmEntries.size())) return;
    const auto entry = m_fmEntries[idx];
    if (entry.isDir) {
        m_fmPath = entry.fullPath;
        m_fmIdx = 0;
        refreshFileManager();
        m_sound.play(SfxId::Tab);
        return;
    }
    if (isInstallablePackageFile(entry.name)) {
        std::string cleanTitle = entry.name;
        size_t dot = cleanTitle.find_last_of('.');
        if (dot != std::string::npos) cleanTitle = cleanTitle.substr(0, dot);
        m_installer.enqueueLocalFile(cleanTitle, entry.fullPath, entry.sizeBytes, m_cfg.installToNand, false);
        m_page = PageId::Install;
        m_sound.play(SfxId::Launch);
        showToast("Installing " + cleanTitle + " from SD Card...", COL_CYAN, 4.5);
        return;
    }
    if (isNroFile(entry.name)) {
        m_sound.play(SfxId::Launch);
        dispatchHomebrewLaunch(entry.fullPath, m_rHeld, running);
        return;
    }
    if (isImageViewableFile(entry.name)) {
        closeFileViewer();
        SDL_Surface* surf = IMG_Load(entry.fullPath.c_str());
        if (!surf) {
            m_sound.play(SfxId::Warn);
            showToast("Could not decode image: " + entry.name, COL_CRIMSON);
            return;
        }
        m_fileViewerTex = SDL_CreateTextureFromSurface(m_renderer, surf);
        m_fileViewerTexW = surf->w;
        m_fileViewerTexH = surf->h;
        SDL_FreeSurface(surf);
        if (!m_fileViewerTex) {
            m_sound.play(SfxId::Warn);
            showToast("Failed to create image texture.", COL_CRIMSON);
            return;
        }
        m_fileViewerTitle = entry.name + "  (" + std::to_string(m_fileViewerTexW) + "x" + std::to_string(m_fileViewerTexH) + ")";
        m_fileViewerIsImage = true;
        m_fileViewerOpen = true;
        m_sound.play(SfxId::Select);
        return;
    }
    if (isTextViewableFile(entry.name)) {
        closeFileViewer();
        m_fileViewerLines = readTextFileLines(entry.fullPath);
        if (m_fileViewerLines.empty()) m_fileViewerLines.push_back("(Empty file)");
        m_fileViewerTitle = entry.name + "  (" + formatByteSize(entry.sizeBytes) + ")";
        m_fileViewerIsImage = false;
        m_fileViewerScroll = 0;
        m_fileViewerOpen = true;
        m_sound.play(SfxId::Select);
        return;
    }
    showToast(entry.name + " (" + formatByteSize(entry.sizeBytes) + ") — Y: Copy • X: Cut • -: Delete", COL_MUTED);
}

void MonolithCinemaUI::toggleSysmoduleLive(int idx) {
    if (idx < 0 || idx >= static_cast<int>(m_sysmodules.size())) return;
    auto mod = m_sysmodules[idx];
    if (mod.requiresReboot) {
        // Reboot-required sysmodules (like MissionControl) toggle boot2.flag instead of hot-spawning
        bool nextBoot = !mod.bootEnabled;
        if (setSysmoduleBootFlag(mod.folderName, nextBoot)) {
            m_sound.play(SfxId::Select);
            refreshSysmodules();
            showToast(mod.name + (nextBoot ? ": Auto-boot ON (reboot to start)" : ": Auto-boot OFF (reboot to disable)"), COL_GOLD, 4.5);
        } else {
            m_sound.play(SfxId::Warn);
            showToast("Failed to update boot flag for " + mod.name, COL_CRIMSON);
        }
        return;
    }

    if (mod.running) {
        Result rc = stopSysmodule(mod.programId);
        if (R_FAILED(rc) && mod.altProgramId != 0) rc = stopSysmodule(mod.altProgramId);
        refreshSysmodules();
        if (R_SUCCEEDED(rc)) {
            m_sound.play(SfxId::Back);
            showToast("Stopped sysmodule: " + mod.name, COL_GOLD);
        } else {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "0x%08X", rc);
            m_sound.play(SfxId::Warn);
            showToast("Could not stop " + mod.name + " (" + buf + ")", COL_CRIMSON);
        }
    } else {
        Result rc = startSysmodule(mod.programId);
        refreshSysmodules();
        if (R_SUCCEEDED(rc)) {
            m_sound.play(SfxId::Select);
            showToast("Started sysmodule: " + mod.name, COL_EMERALD);
        } else {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "0x%08X", rc);
            m_sound.play(SfxId::Warn);
            showToast("Could not start " + mod.name + " (" + buf + ")", COL_CRIMSON);
        }
    }
}

void MonolithCinemaUI::toggleSysmoduleBoot(int idx) {
    if (idx < 0 || idx >= static_cast<int>(m_sysmodules.size())) return;
    const auto& mod = m_sysmodules[idx];
    bool nextBoot = !mod.bootEnabled;
    if (setSysmoduleBootFlag(mod.folderName, nextBoot)) {
        m_sound.play(SfxId::Select);
        refreshSysmodules();
        showToast(mod.name + " auto-boot at startup: " + (nextBoot ? "ON" : "OFF"),
                  nextBoot ? COL_EMERALD : COL_GOLD);
    } else {
        m_sound.play(SfxId::Warn);
        showToast("Failed to write boot2.flag for " + mod.name, COL_CRIMSON);
    }
}

std::vector<SaveDataEntry> MonolithCinemaUI::getFilteredSaveEntries() const {
    if (m_sysSaveFilter == 0) return m_saveEntries;
    std::vector<SaveDataEntry> out;
    for (const auto& s : m_saveEntries) {
        if (m_sysSaveFilter == 1 && s.saveDataType == FsSaveDataType_Account) out.push_back(s);
        else if (m_sysSaveFilter == 2 && s.saveDataType != FsSaveDataType_Account) out.push_back(s);
    }
    return out;
}

void MonolithCinemaUI::openDataConfirm(int actionKind, u64 titleId, int saveIdx,
                                       const std::string& title, const std::string& body,
                                       const std::string& btnLabel) {
    m_dataConfirmKind = actionKind;
    m_dataConfirmTid = titleId;
    m_dataConfirmBtn = 0;
    m_dataConfirmTitle = title;
    m_dataConfirmBody = body;
    m_dataConfirmBtnLabel = btnLabel;
    m_dataConfirmSave = {};
    if (actionKind == 3) {
        auto filt = getFilteredSaveEntries();
        if (saveIdx >= 0 && saveIdx < static_cast<int>(filt.size())) {
            m_dataConfirmSave = filt[saveIdx];
        } else {
            return;
        }
    }
    m_dataConfirmOpen = true;
    m_sound.play(SfxId::Warn);
}

void MonolithCinemaUI::executeDataConfirmAction() {
    m_dataConfirmOpen = false;
    if (m_dataConfirmKind == 1 && m_dataConfirmTid != 0) {
        if (m_runningTitleId == m_dataConfirmTid) {
            showToast("Close this software first before deleting it.", COL_CRIMSON);
            return;
        }
        Result rc = deleteSoftwareCompletely(m_dataConfirmTid);
        if (R_SUCCEEDED(rc)) {
            reloadInstalledGames();
            refreshStorageAndSaves(true);
            showToast("Software deleted (save data kept).", COL_EMERALD);
        } else {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "Delete failed (0x%08X)", rc);
            showToast(buf, COL_CRIMSON);
        }
    } else if (m_dataConfirmKind == 2 && m_dataConfirmTid != 0) {
        if (m_runningTitleId == m_dataConfirmTid) {
            showToast("Close this software first before archiving it.", COL_CRIMSON);
            return;
        }
        Result rc = archiveSoftware(m_dataConfirmTid);
        if (R_SUCCEEDED(rc)) {
            reloadInstalledGames();
            refreshStorageAndSaves(true);
            showToast("Software archived — storage freed.", COL_EMERALD);
        } else {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "Archive failed (0x%08X)", rc);
            showToast(buf, COL_CRIMSON);
        }
    } else if (m_dataConfirmKind == 3 && m_dataConfirmSave.saveDataId != 0) {
        if (m_runningTitleId != 0 && m_runningTitleId == m_dataConfirmSave.applicationId) {
            showToast("Close this software first before deleting its save.", COL_CRIMSON);
            return;
        }
        Result rc = deleteSaveDataEntry(m_dataConfirmSave);
        if (R_SUCCEEDED(rc)) {
            refreshStorageAndSaves(true);
            showToast("Save data permanently deleted.", COL_EMERALD);
        } else {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "Save delete failed (0x%08X)", rc);
            showToast(buf, COL_CRIMSON);
        }
    } else if (m_dataConfirmKind == 4 && !m_fmDeletePath.empty()) {
        if (deleteSdPathRecursive(m_fmDeletePath)) {
            if (m_fmClipPath == m_fmDeletePath) { m_fmClipPath.clear(); m_fmClipName.clear(); }
            refreshFileManager();
            showToast("Deleted from SD Card.", COL_EMERALD);
        } else {
            showToast("Failed to delete item.", COL_CRIMSON);
        }
        m_fmDeletePath.clear();
    }
}

void MonolithCinemaUI::renderSystemPage() {
    refreshStorageAndSaves(false);

    // Left Category Sidebar (Switch System Settings layout, Monolith Cinema frosted glass!)
    const char* categories[] = {
        "Software & Data",
        "Save Data",
        "Display & Audio",
        "Sleep & Battery",
        "Network & Applets",
        "Console & Power",
        "Sysmodules",
        "File Manager"
    };
    const char* catSubs[] = {
        "Games, Sizes & Uninstall",
        "Manage & Delete Saves",
        "Screen, TV & Sound",
        "Auto-Sleep & Clock",
        "Wi-Fi, BT, NFC & FTP",
        "Info, PC Server & Power",
        "Background Services",
        "Browse & Edit SD Card"
    };

    int sideX = 44, sideY = 90, sideW = 246, sideH = 568;
    m_gfx.drawRoundedBox(sideX, sideY, sideW, sideH, 18, COL_CARD, COL_BORDER, 1);
    drawText("SYSTEM SETTINGS", sideX + 18, sideY + 12, m_fontMicro, COL_GOLD);

    int cy = sideY + 38;
    for (int i = 0; i < 8; ++i) {
        bool selected = (m_sysCategory == i);
        bool focused  = selected && !m_sysInPane;
        SDL_Color bg = focused ? SDL_Color{245, 158, 11, 46}
                               : (selected ? SDL_Color{255, 255, 255, 26} : SDL_Color{255, 255, 255, 8});
        SDL_Color bd = focused ? COL_GOLD : (selected ? COL_WHITE : COL_BORDER_SOFT);
        m_gfx.drawRoundedBox(sideX + 12, cy, sideW - 24, 58, 12, bg, bd, selected ? 2 : 1,
                             focused ? COL_GOLD_GLOW : SDL_Color{0, 0, 0, 0}, focused ? 8 : 0);
        drawText(categories[i], sideX + 22, cy + 9, m_fontSmall, selected ? COL_WHITE : COL_MUTED, sideW - 40);
        drawText(catSubs[i], sideX + 22, cy + 32, m_fontMicro, focused ? COL_GOLD : COL_DIM, sideW - 40);
        m_hitRects.push_back({{sideX + 12, cy, sideW - 24, 58}, TouchTarget::SysCategory, i});
        cy += 65;
    }

    // Right Content Pane
    int px = sideX + sideW + 20;
    int py = 90;
    int pw = SCREEN_W - px - 44;
    int ph = 568;
    m_gfx.drawRoundedBox(px, py, pw, ph, 18, COL_CARD, COL_BORDER, 1);

    // Category 0: Software & Data Management
    if (m_sysCategory == 0) {
        drawText("Software & Data Management", px + 24, py + 16, m_fontTitle, COL_WHITE);
        drawText("A: Delete Software  •  X: Archive  •  Y: Cleanup & Refresh", px + 24, py + 44, m_fontMicro, COL_CYAN);

        // Cleanup & Refresh pill in top-right
        int clW = 148;
        int clX = px + pw - 24 - clW;
        m_gfx.drawRoundedBox(clX, py + 18, clW, 30, 15, {56, 189, 248, 28}, {56, 189, 248, 125}, 1);
        drawText("Y: Cleanup / Refresh", clX + 12, py + 26, m_fontMicro, COL_CYAN);
        m_hitRects.push_back({{clX - 4, py + 14, clW + 8, 38}, TouchTarget::SysSoftwareCleanup, 0});

        // Storage capacity bars (SD + Console NAND side by side)
        int barW = (pw - 68) / 2;
        char sdBuf[64], nandBuf[64];
        std::snprintf(sdBuf, sizeof(sdBuf), "microSD Card: %.1f GB free / %.1f GB", m_sys.sdFreeGB, m_sys.sdTotalGB);
        std::snprintf(nandBuf, sizeof(nandBuf), "Console NAND: %.1f GB free / %.1f GB", m_sys.nandFreeGB, m_sys.nandTotalGB);

        drawText(sdBuf, px + 24, py + 72, m_fontMicro, COL_MUTED);
        m_gfx.drawRoundedBox(px + 24, py + 90, barW, 10, 5, {255, 255, 255, 28});
        float sdRatio = (m_sys.sdTotalGB > 0.1) ? static_cast<float>(1.0 - m_sys.sdFreeGB / m_sys.sdTotalGB) : 0.0f;
        m_gfx.drawRoundedBox(px + 24, py + 90, std::max(10, static_cast<int>(barW * std::clamp(sdRatio, 0.0f, 1.0f))), 10, 5, COL_GOLD);

        int bx2 = px + 24 + barW + 20;
        drawText(nandBuf, bx2, py + 72, m_fontMicro, COL_MUTED);
        m_gfx.drawRoundedBox(bx2, py + 90, barW, 10, 5, {255, 255, 255, 28});
        float nandRatio = (m_sys.nandTotalGB > 0.1) ? static_cast<float>(1.0 - m_sys.nandFreeGB / m_sys.nandTotalGB) : 0.0f;
        m_gfx.drawRoundedBox(bx2, py + 90, std::max(10, static_cast<int>(barW * std::clamp(nandRatio, 0.0f, 1.0f))), 10, 5, COL_CYAN);

        if (m_softwareStorage.empty()) {
            drawText("No installed software found.", px + 24, py + 132, m_fontBody, COL_MUTED);
            return;
        }

        if (m_sysSoftwareIdx >= static_cast<int>(m_softwareStorage.size())) {
            m_sysSoftwareIdx = static_cast<int>(m_softwareStorage.size()) - 1;
        }
        int visible = 6;
        int startIdx = std::max(0, std::min(m_sysSoftwareIdx - 3, static_cast<int>(m_softwareStorage.size()) - visible));
        int ry = py + 116;
        for (int i = startIdx; i < static_cast<int>(m_softwareStorage.size()) && i < startIdx + visible; ++i) {
            const auto& sw = m_softwareStorage[i];
            bool focused = (m_sysInPane && i == m_sysSoftwareIdx);
            bool isRunning = (m_runningTitleId != 0 && sw.titleId == m_runningTitleId);

            m_gfx.drawRoundedBox(px + 24, ry, pw - 48, 64, 14,
                                 focused ? SDL_Color{255, 255, 255, 30} : SDL_Color{255, 255, 255, 10},
                                 focused ? COL_GOLD : COL_BORDER_SOFT, focused ? 2 : 1,
                                 focused ? COL_GOLD_GLOW : SDL_Color{0, 0, 0, 0}, focused ? 10 : 0);

            drawText(sw.name, px + 38, ry + 10, m_fontBody, COL_WHITE, pw - 330);
            std::string sub = sw.storageLocation + "  •  " + formatByteSize(sw.sizeBytes);
            if (!sw.displayVersion.empty()) sub += "  •  v" + sw.displayVersion;
            if (isRunning) sub += "  •  RUNNING";
            drawText(sub, px + 38, ry + 37, m_fontMicro, isRunning ? COL_EMERALD : COL_MUTED, pw - 330);

            // Tappable Archive & Delete action pills on the right
            int delW = 84, arcW = 84;
            int delX = px + pw - 36 - delW;
            int arcX = delX - 10 - arcW;
            m_gfx.drawRoundedBox(arcX, ry + 17, arcW, 30, 15, {245, 158, 11, 30}, {245, 158, 11, 130}, 1);
            drawText("Archive", arcX + 16, ry + 24, m_fontMicro, COL_GOLD);
            m_hitRects.push_back({{arcX, ry + 12, arcW, 40}, TouchTarget::SysSoftwareArchive, i});

            m_gfx.drawRoundedBox(delX, ry + 17, delW, 30, 15, {239, 68, 68, 36}, {239, 68, 68, 150}, 1);
            drawText("Delete", delX + 20, ry + 24, m_fontMicro, COL_CRIMSON);
            m_hitRects.push_back({{delX, ry + 12, delW, 40}, TouchTarget::SysSoftwareDelete, i});

            m_hitRects.push_back({{px + 24, ry, arcX - (px + 30), 64}, TouchTarget::SysSoftwareRow, i});
            ry += 72;
        }
        return;
    }

    // Category 1: Save Data Management
    if (m_sysCategory == 1) {
        drawText("Save Data Management", px + 24, py + 16, m_fontTitle, COL_WHITE);
        drawText("A: Delete Selected Save  •  X: Switch Filter  •  Y: Refresh", px + 24, py + 44, m_fontMicro, COL_CYAN);

        const char* saveFilters[] = {"All Saves", "User Saves", "Device / Cache / BCAT"};
        int fx = px + 24, fy = py + 70;
        for (int i = 0; i < 3; ++i) {
            bool sel = (m_sysSaveFilter == i);
            int fw = measureText(saveFilters[i], m_fontMicro) + 28;
            m_gfx.drawRoundedBox(fx, fy, fw, 28, 14, sel ? COL_WHITE : SDL_Color{255, 255, 255, 14}, COL_BORDER_SOFT, 1);
            drawText(saveFilters[i], fx + 14, fy + 7, m_fontMicro, sel ? COL_BLACK : COL_MUTED);
            m_hitRects.push_back({{fx, fy - 4, fw, 36}, TouchTarget::SysSaveFilter, i});
            fx += fw + 10;
        }

        auto filt = getFilteredSaveEntries();
        char cntBuf[48];
        std::snprintf(cntBuf, sizeof(cntBuf), "%zu save container(s)", filt.size());
        drawText(cntBuf, px + pw - 24 - measureText(cntBuf, m_fontMicro), fy + 7, m_fontMicro, COL_DIM);

        if (filt.empty()) {
            drawText("No save data found in this filter.", px + 24, py + 132, m_fontBody, COL_MUTED);
            return;
        }

        if (m_sysSaveIdx >= static_cast<int>(filt.size())) {
            m_sysSaveIdx = static_cast<int>(filt.size()) - 1;
        }
        int visible = 6;
        int startIdx = std::max(0, std::min(m_sysSaveIdx - 3, static_cast<int>(filt.size()) - visible));
        int ry = py + 114;
        for (int i = startIdx; i < static_cast<int>(filt.size()) && i < startIdx + visible; ++i) {
            const auto& sv = filt[i];
            bool focused = (m_sysInPane && i == m_sysSaveIdx);

            m_gfx.drawRoundedBox(px + 24, ry, pw - 48, 64, 14,
                                 focused ? SDL_Color{255, 255, 255, 30} : SDL_Color{255, 255, 255, 10},
                                 focused ? COL_GOLD : COL_BORDER_SOFT, focused ? 2 : 1,
                                 focused ? COL_GOLD_GLOW : SDL_Color{0, 0, 0, 0}, focused ? 10 : 0);

            drawText(sv.gameName, px + 38, ry + 10, m_fontBody, COL_WHITE, pw - 245);
            std::string sub = sv.ownerLabel + "  •  " + sv.typeLabel + "  •  " + formatByteSize(sv.sizeBytes);
            drawText(sub, px + 38, ry + 37, m_fontMicro, sv.saveDataType == FsSaveDataType_Account ? COL_CYAN : COL_GOLD, pw - 245);

            int delW = 104;
            int delX = px + pw - 36 - delW;
            m_gfx.drawRoundedBox(delX, ry + 17, delW, 30, 15, {239, 68, 68, 36}, {239, 68, 68, 150}, 1);
            drawText("Delete Save", delX + 14, ry + 24, m_fontMicro, COL_CRIMSON);
            m_hitRects.push_back({{delX, ry + 12, delW, 40}, TouchTarget::SysSaveDelete, i});
            m_hitRects.push_back({{px + 24, ry, delX - (px + 30), 64}, TouchTarget::SysSaveRow, i});
            ry += 72;
        }
        return;
    }

    // Category 6: Atmosphere Background Sysmodules Manager
    if (m_sysCategory == 6) {
        drawText("Background Sysmodules", px + 24, py + 16, m_fontTitle, COL_WHITE);
        drawText("A: Start / Stop Live  •  X: Toggle Auto-Boot (boot2.flag)  •  Y: Refresh", px + 24, py + 44, m_fontMicro, COL_CYAN);

        int rfW = 112;
        int rfX = px + pw - 24 - rfW;
        m_gfx.drawRoundedBox(rfX, py + 18, rfW, 30, 15, {56, 189, 248, 28}, {56, 189, 248, 125}, 1);
        drawText("Y: Refresh", rfX + 22, py + 26, m_fontMicro, COL_CYAN);
        m_hitRects.push_back({{rfX - 4, py + 14, rfW + 8, 38}, TouchTarget::SysModuleRefresh, 0});

        if (m_sysmodules.empty()) {
            drawText("No Atmosphere sysmodules detected in /atmosphere/contents/.", px + 24, py + 110, m_fontBody, COL_MUTED);
            drawText("Install background sysmodules (such as sys-ftpd-light, MissionControl, or sys-clk) to manage them here.",
                     px + 24, py + 140, m_fontSmall, COL_DIM, pw - 48);
            return;
        }

        if (m_sysModuleIdx >= static_cast<int>(m_sysmodules.size())) {
            m_sysModuleIdx = static_cast<int>(m_sysmodules.size()) - 1;
        }
        int visible = 6;
        int startIdx = std::max(0, std::min(m_sysModuleIdx - 3, static_cast<int>(m_sysmodules.size()) - visible));
        int ry = py + 86;
        for (int i = startIdx; i < static_cast<int>(m_sysmodules.size()) && i < startIdx + visible; ++i) {
            const auto& mod = m_sysmodules[i];
            bool focused = (m_sysInPane && i == m_sysModuleIdx);

            m_gfx.drawRoundedBox(px + 24, ry, pw - 48, 68, 14,
                                 focused ? SDL_Color{255, 255, 255, 30} : SDL_Color{255, 255, 255, 10},
                                 focused ? COL_GOLD : COL_BORDER_SOFT, focused ? 2 : 1,
                                 focused ? COL_GOLD_GLOW : SDL_Color{0, 0, 0, 0}, focused ? 10 : 0);

            std::string title = mod.name;
            if (!mod.version.empty()) title += "  v" + mod.version;
            drawText(title, px + 38, ry + 11, m_fontBody, COL_WHITE, pw - 330);

            std::string sub = "TID " + mod.folderName;
            if (mod.requiresReboot) sub += "  •  Requires reboot to apply";
            drawText(sub, px + 38, ry + 39, m_fontMicro, mod.requiresReboot ? COL_GOLD : COL_MUTED, pw - 330);

            // Right-side tappable Boot & Live status pills
            int liveW = 112, bootW = 104;
            int liveX = px + pw - 36 - liveW;
            int bootX = liveX - 10 - bootW;

            SDL_Color bootBg = mod.bootEnabled ? SDL_Color{56, 189, 248, 36} : SDL_Color{255, 255, 255, 12};
            SDL_Color bootBd = mod.bootEnabled ? SDL_Color{56, 189, 248, 150} : COL_BORDER_SOFT;
            m_gfx.drawRoundedBox(bootX, ry + 19, bootW, 30, 15, bootBg, bootBd, 1);
            drawText(mod.bootEnabled ? "BOOT: ON" : "BOOT: OFF", bootX + 18, ry + 26, m_fontMicro,
                     mod.bootEnabled ? COL_CYAN : COL_DIM);
            m_hitRects.push_back({{bootX, ry + 14, bootW, 40}, TouchTarget::SysModuleToggleBoot, i});

            SDL_Color liveBg = mod.running ? SDL_Color{16, 185, 129, 44} : SDL_Color{255, 255, 255, 12};
            SDL_Color liveBd = mod.running ? COL_EMERALD : COL_BORDER_SOFT;
            m_gfx.drawRoundedBox(liveX, ry + 19, liveW, 30, 15, liveBg, liveBd, 1);
            drawText(mod.running ? "● RUNNING" : "○ STOPPED", liveX + 16, ry + 26, m_fontMicro,
                     mod.running ? COL_EMERALD : COL_MUTED);
            m_hitRects.push_back({{liveX, ry + 14, liveW, 40}, TouchTarget::SysModuleToggleLive, i});

            m_hitRects.push_back({{px + 24, ry, bootX - (px + 30), 68}, TouchTarget::SysModuleRow, i});
            ry += 76;
        }
        return;
    }

    // Category 7: Built-In SD Card File Manager (NX-Shell replacement!)
    if (m_sysCategory == 7) {
        if (m_fmEntries.empty()) refreshFileManager();

        drawText("SD Card File Manager", px + 24, py + 14, m_fontTitle, COL_WHITE);
        drawText(m_fmPath, px + 24, py + 43, m_fontSmall, COL_CYAN, pw - 360);

        // Top-right toolbar pills: + Folder, Paste (when clipboard set), Refresh
        int rfW = 84;
        int rfX = px + pw - 24 - rfW;
        m_gfx.drawRoundedBox(rfX, py + 16, rfW, 28, 14, {56, 189, 248, 28}, {56, 189, 248, 130}, 1);
        drawText("Refresh", rfX + 16, py + 23, m_fontMicro, COL_CYAN);
        m_hitRects.push_back({{rfX - 2, py + 12, rfW + 4, 36}, TouchTarget::FmRefresh, 0});

        int nfW = 94;
        int nfX = rfX - 8 - nfW;
        m_gfx.drawRoundedBox(nfX, py + 16, nfW, 28, 14, {245, 158, 11, 28}, {245, 158, 11, 130}, 1);
        drawText("+ Folder", nfX + 16, py + 23, m_fontMicro, COL_GOLD);
        m_hitRects.push_back({{nfX - 2, py + 12, nfW + 4, 36}, TouchTarget::FmNewFolder, 0});

        if (!m_fmClipPath.empty()) {
            int psW = 104;
            int psX = nfX - 8 - psW;
            m_gfx.drawRoundedBox(psX, py + 16, psW, 28, 14, {16, 185, 129, 38}, COL_EMERALD, 1);
            drawText("+: Paste", psX + 22, py + 23, m_fontMicro, COL_EMERALD);
            m_hitRects.push_back({{psX - 2, py + 12, psW + 4, 36}, TouchTarget::FmPaste, 0});
        }

        // Hint / Clipboard bar
        std::string hintStr = m_fmClipPath.empty()
            ? "A: Open / Install / View  •  B: Up  •  Y: Copy  •  X: Cut  •  -: Delete"
            : (std::string("Clipboard [") + (m_fmClipIsCut ? "MOVE" : "COPY") + "]: " + m_fmClipName + "   (Press + or tap Paste here)");
        drawText(hintStr, px + 24, py + 68, m_fontMicro, m_fmClipPath.empty() ? COL_DIM : COL_EMERALD, pw - 48);

        if (m_fmEntries.empty()) {
            drawText("Folder is empty.", px + 24, py + 112, m_fontBody, COL_MUTED);
            return;
        }

        if (m_fmIdx >= static_cast<int>(m_fmEntries.size())) {
            m_fmIdx = static_cast<int>(m_fmEntries.size()) - 1;
        }
        int visible = 7;
        int startIdx = std::max(0, std::min(m_fmIdx - 3, static_cast<int>(m_fmEntries.size()) - visible));
        int ry = py + 94;
        for (int i = startIdx; i < static_cast<int>(m_fmEntries.size()) && i < startIdx + visible; ++i) {
            const auto& fe = m_fmEntries[i];
            bool focused = (m_sysInPane && i == m_fmIdx);
            bool isParent = (fe.name == "..");

            m_gfx.drawRoundedBox(px + 24, ry, pw - 48, 58, 12,
                                 focused ? SDL_Color{255, 255, 255, 30} : SDL_Color{255, 255, 255, 10},
                                 focused ? COL_GOLD : COL_BORDER_SOFT, focused ? 2 : 1,
                                 focused ? COL_GOLD_GLOW : SDL_Color{0, 0, 0, 0}, focused ? 8 : 0);

            // Type badge pill
            const char* tag = "FILE";
            SDL_Color tagCol = COL_MUTED;
            if (isParent) { tag = "UP"; tagCol = COL_CYAN; }
            else if (fe.isDir) { tag = "DIR"; tagCol = COL_GOLD; }
            else if (isInstallablePackageFile(fe.name)) { tag = "PKG"; tagCol = COL_CYAN; }
            else if (isNroFile(fe.name)) { tag = "APP"; tagCol = COL_EMERALD; }
            else if (isTextViewableFile(fe.name)) { tag = "TXT"; tagCol = COL_WHITE; }
            else if (isImageViewableFile(fe.name)) { tag = "IMG"; tagCol = SDL_Color{167, 139, 250, 255}; }

            m_gfx.drawRoundedBox(px + 34, ry + 15, 44, 26, 8, {tagCol.r, tagCol.g, tagCol.b, 32}, {tagCol.r, tagCol.g, tagCol.b, 140}, 1);
            drawText(tag, px + 34 + (44 - measureText(tag, m_fontMicro)) / 2, ry + 21, m_fontMicro, tagCol);

            std::string displayName = isParent ? "..  (Parent Folder)" : fe.name;
            drawText(displayName, px + 90, ry + 10, m_fontSmall, COL_WHITE, pw - 340);

            std::string subTxt = isParent ? parentSdPath(m_fmPath)
                                          : (fe.isDir ? "Folder" : formatByteSize(fe.sizeBytes));
            if (!fe.isDir) {
                if (isInstallablePackageFile(fe.name)) subTxt += "  •  A: Install";
                else if (isNroFile(fe.name))           subTxt += "  •  A: Launch";
                else if (isTextViewableFile(fe.name))  subTxt += "  •  A: View Text";
                else if (isImageViewableFile(fe.name)) subTxt += "  •  A: View Image";
            }
            drawText(subTxt, px + 90, ry + 33, m_fontMicro, COL_MUTED, pw - 340);

            if (!isParent) {
                int delW = 72, renW = 78;
                int delX = px + pw - 36 - delW;
                int renX = delX - 8 - renW;
                m_gfx.drawRoundedBox(renX, ry + 15, renW, 28, 14, {245, 158, 11, 28}, {245, 158, 11, 130}, 1);
                drawText("Rename", renX + 14, ry + 22, m_fontMicro, COL_GOLD);
                m_hitRects.push_back({{renX, ry + 10, renW, 38}, TouchTarget::FmRename, i});

                m_gfx.drawRoundedBox(delX, ry + 15, delW, 28, 14, {239, 68, 68, 36}, {239, 68, 68, 155}, 1);
                drawText("Delete", delX + 15, ry + 22, m_fontMicro, COL_CRIMSON);
                m_hitRects.push_back({{delX, ry + 10, delW, 38}, TouchTarget::FmDelete, i});

                m_hitRects.push_back({{px + 24, ry, renX - (px + 30), 58}, TouchTarget::FmRow, i});
            } else {
                m_hitRects.push_back({{px + 24, ry, pw - 48, 58}, TouchTarget::FmRow, i});
            }
            ry += 65;
        }
        return;
    }

    // Categories 2..5: Structured 2-column Monolith Cinema Settings cards
    struct SettingCard {
        std::string title;
        std::string value;
        std::string desc;
        SDL_Color accent = COL_CYAN;
        bool destructive = false;
    };
    std::vector<SettingCard> cards;
    std::string headerTitle;
    std::string headerSub;

    if (m_sysCategory == 2) {
        headerTitle = "Display, TV Output & Audio";
        headerSub   = "Press A to toggle/cycle  •  X on Brightness to dim";
        const char* tvRes[] = {"Auto", "1080p", "720p"};
        const char* tvRgb[] = {"Auto", "Full Range", "Limited Range"};
        cards = {
            {"Screen Brightness", std::to_string(static_cast<int>(m_sys.brightness * 100)) + "%", "A: +10% brighter  •  X: -10% dimmer", COL_GOLD, false},
            {"Auto-Brightness", m_sys.autoBrightness ? "On" : "Off", "Adjust display brightness via ambient sensor", m_sys.autoBrightness ? COL_EMERALD : COL_DIM, false},
            {"TV Output Resolution", tvRes[std::clamp(m_sys.tvResolution, 0, 2)], "HDMI resolution when docked to a TV", COL_CYAN, false},
            {"TV RGB Range", tvRgb[std::clamp(m_sys.tvRgbRange, 0, 2)], "HDMI color range for docked display", COL_CYAN, false},
            {"Match TV Power State", m_sys.tvMatchPower ? "On" : "Off", "Wake/sleep TV automatically over HDMI CEC", m_sys.tvMatchPower ? COL_EMERALD : COL_DIM, false},
            {"Screen Burn-In Reduction", m_sys.tvBurnInReduction ? "On" : "Off", "Dim screen automatically after 5 min idle", m_sys.tvBurnInReduction ? COL_EMERALD : COL_DIM, false},
            {"Touch-Screen Sensitivity", m_sys.touchSensitivity == 0 ? "Stylus" : "Standard", "Optimize touch panel for finger or stylus", COL_CYAN, false},
            {"Auto-Mute Speakers", m_sys.speakerAutoMute ? "On" : "Off", "Mute speakers when headphones disconnect", m_sys.speakerAutoMute ? COL_EMERALD : COL_DIM, false},
            {"UI Sound Effects", m_cfg.sfxEnabled ? "On" : "Off", "Cinema navigation chimes (override in /monolith/sfx/)", m_cfg.sfxEnabled ? COL_EMERALD : COL_DIM, false},
            {"Background Music", m_cfg.bgmEnabled ? "On" : "Off", "Console lounge BGM (custom /monolith/sfx/bgm.wav)", m_cfg.bgmEnabled ? COL_EMERALD : COL_DIM, false}
        };
    } else if (m_sysCategory == 3) {
        headerTitle = "Sleep Mode, Battery & Clock";
        headerSub   = "Configure Horizon OS power-saving & idle behavior";
        const char* handSleep[] = {"1 min", "3 min", "5 min", "10 min", "30 min", "Never"};
        const char* dockSleep[] = {"1 hour", "2 hours", "3 hours", "6 hours", "12 hours", "Never"};
        cards = {
            {"Auto-Sleep (Handheld)", handSleep[std::clamp(m_sys.handheldSleepPlan, 0, 5)], "Idle timeout before sleep in handheld mode", COL_GOLD, false},
            {"Auto-Sleep (TV / Docked)", dockSleep[std::clamp(m_sys.dockedSleepPlan, 0, 5)], "Idle timeout before sleep while docked", COL_GOLD, false},
            {"Sleep While Playing Media", m_sys.sleepWhileMedia ? "On" : "Off", "Allow auto-sleep during media playback", m_sys.sleepWhileMedia ? COL_EMERALD : COL_DIM, false},
            {"Wake When AC Disconnected", m_sys.wakeOnPowerChange ? "On" : "Off", "Wake console when charger is unplugged", m_sys.wakeOnPowerChange ? COL_EMERALD : COL_DIM, false},
            {"Console Battery (%)", m_sys.showBatteryPercent ? "Shown" : "Hidden", "Display exact battery percentage on HUD", m_sys.showBatteryPercent ? COL_EMERALD : COL_DIM, false},
            {"Synchronize Clock via Internet", m_sys.clockAutoSync ? "On" : "Off", "Keep date & time synced automatically", m_sys.clockAutoSync ? COL_EMERALD : COL_DIM, false}
        };
    } else if (m_sysCategory == 4) {
        headerTitle = "Network, Wireless & Switch Applets";
        headerSub   = "Manage radios, controllers, album captures & user profiles";
        cards = {
            {"Wi-Fi Network Setup", m_sys.wifiConnected ? m_sys.ipAddress : "Disconnected", "Open Nintendo Switch Wi-Fi picker applet", m_sys.wifiConnected ? COL_EMERALD : COL_GOLD, false},
            {"Wi-Fi Wireless Radio", m_sys.wifiRadioOn ? "Enabled" : "Disabled", "Toggle system wireless LAN radio", m_sys.wifiRadioOn ? COL_EMERALD : COL_DIM, false},
            {"Bluetooth", m_sys.bluetoothOn ? "Enabled" : "Disabled", "Toggle Bluetooth wireless controllers & audio", m_sys.bluetoothOn ? COL_EMERALD : COL_DIM, false},
            {"NFC (amiibo)", m_sys.nfcOn ? "Enabled" : "Disabled", "Toggle Joy-Con / Pro Controller NFC reader", m_sys.nfcOn ? COL_EMERALD : COL_DIM, false},
            {"Controllers & Grip", "Open Applet", "Pair or reorder Joy-Con & Pro Controllers", COL_CYAN, false},
            {"Album & Captures", "Open Applet", "Browse screenshots and gameplay clips", COL_CYAN, false},
            {"Screenshot Save Location", m_sys.albumOnSd ? "microSD Card" : "Console Storage", "Where captures & videos are saved by default", COL_GOLD, false},
            {"User Profile (MyPage)", "Open Applet", "Manage Nintendo Switch user profiles & icons", COL_CYAN, false},
            {"Built-in FTP Server", m_ftpServer.isRunning() ? (m_sys.ipAddress + ":" + std::to_string(m_cfg.ftpPort)) : "Off", "Toggle SD card FTP server (port " + std::to_string(m_cfg.ftpPort) + ")", m_ftpServer.isRunning() ? COL_EMERALD : COL_DIM, false}
        };
    } else {
        headerTitle = "Console Info, Launcher & Power";
        headerSub   = m_sys.consoleModel + "  •  Horizon OS " + m_sys.firmwareVersion +
                      (m_sys.serialNumber.empty() ? "" : ("  •  S/N " + m_sys.serialNumber));
        cards = {
            {"Console Nickname", m_sys.consoleNickname, "Press A to rename this Nintendo Switch", COL_CYAN, false},
            {"Home Network PC Server", m_cfg.pcServerUrl, "Press A to edit your LAN game server IP", COL_CYAN, false},
            {"Default Install Target", m_cfg.installToNand ? "Console Storage" : "microSD Card", "Destination for Wi-Fi / LAN game installs", COL_GOLD, false},
            {"Sleep Mode", "Standby", "Put Switch into low-power sleep mode", COL_EMERALD, true},
            {"Reboot to Hekate", "Payload", "Restart straight into Hekate bootloader", COL_GOLD, true},
            {"Restart Switch", "Reboot", "Reboot console back into Horizon OS", COL_GOLD, true},
            {"Power Off (Shutdown)", "Turn Off", "Completely shut down the Nintendo Switch", COL_CRIMSON, true}
        };
    }

    drawText(headerTitle, px + 24, py + 16, m_fontTitle, COL_WHITE);
    drawText(headerSub, px + 24, py + 45, m_fontMicro, COL_CYAN, pw - 48);

    if (m_sysIdx >= static_cast<int>(cards.size())) m_sysIdx = std::max(0, static_cast<int>(cards.size()) - 1);

    int startX = px + 24, startY = py + 78;
    int gapX = 16;
    int gapY = (cards.size() > 8) ? 10 : 14;
    int colW = (pw - 48 - gapX) / 2;
    int rowH = (cards.size() > 8) ? 84 : 104;

    for (int i = 0; i < static_cast<int>(cards.size()); ++i) {
        int col = i % 2;
        int row = i / 2;
        int x = startX + col * (colW + gapX);
        int y = startY + row * (rowH + gapY);
        bool focused = (m_sysInPane && i == m_sysIdx);

        SDL_Color bg = focused ? (cards[i].destructive ? SDL_Color{239, 68, 68, 42} : SDL_Color{245, 158, 11, 40})
                               : SDL_Color{255, 255, 255, 11};
        SDL_Color bd = focused ? (cards[i].destructive ? COL_CRIMSON : COL_GOLD) : COL_BORDER_SOFT;

        m_gfx.drawRoundedBox(x, y, colW, rowH, 15, bg, bd, focused ? 2 : 1,
                             focused ? (cards[i].destructive ? COL_CRIMSON_GLOW : COL_GOLD_GLOW) : SDL_Color{0, 0, 0, 0},
                             focused ? 12 : 0);

        drawText(cards[i].title, x + 18, y + 14, m_fontBody, COL_WHITE, colW - 140);

        // Crisp value pill in top-right of card
        int vw = std::min(165, measureText(cards[i].value, m_fontMicro) + 22);
        int vx = x + colW - 14 - vw;
        m_gfx.drawRoundedBox(vx, y + 12, vw, 26, 13,
                             {cards[i].accent.r, cards[i].accent.g, cards[i].accent.b, 34},
                             {cards[i].accent.r, cards[i].accent.g, cards[i].accent.b, 145}, 1);
        drawText(cards[i].value, vx + 11, y + 18, m_fontMicro, cards[i].accent, vw - 20);

        drawWrappedText(cards[i].desc, x + 18, y + (rowH < 96 ? 44 : 50), m_fontSmall, COL_MUTED, colW - 36, rowH < 96 ? 1 : 2, 20, false);
        m_hitRects.push_back({{x, y, colW, rowH}, TouchTarget::SystemCard, i});
    }
}

void MonolithCinemaUI::renderFooterAndToast() {
    m_gfx.drawRoundedBox(0, SCREEN_H - 38, SCREEN_W, 38, 0, {5, 7, 12, 235});
    const char* footerHint = (m_runningTitleId != 0)
        ? "A: Resume / Select   •   X: Close Software   •   HOME: Resume   •   L / R: Switch Tab   •   -: Install Tab"
        : "A: Select   •   B: Back   •   L / R: Switch Tab   •   Y: Refresh Art & Info   •   -: Install Tab";
    drawText(footerHint, 44, SCREEN_H - 26, m_fontMicro, m_runningTitleId != 0 ? COL_MUTED : COL_DIM);

    if (m_metaClient.isSyncing()) {
        std::string syncTxt = "Syncing game art & info (" + std::to_string(m_metaClient.syncedCount()) + "/" + std::to_string(m_metaClient.totalToSync()) + ")...";
        int sw = measureText(syncTxt, m_fontMicro);
        drawText(syncTxt, SCREEN_W - 44 - sw, SCREEN_H - 26, m_fontMicro, COL_CYAN);
    }

    if (m_toastTimer > 0.0 && !m_toastMsg.empty()) {
        int tw = measureText(m_toastMsg, m_fontSmall) + 52;
        int tx = SCREEN_W - 38 - tw;
        int ty = SCREEN_H - 96;
        m_gfx.drawRoundedBox(tx, ty, tw, 44, 14, {12, 16, 26, 246}, m_toastColor, 2,
                             {m_toastColor.r, m_toastColor.g, m_toastColor.b, 95}, 12);
        m_gfx.drawGlowDot(tx + 20, ty + 22, 5, m_toastColor);
        drawText(m_toastMsg, tx + 34, ty + 13, m_fontSmall, COL_WHITE);
    }
}

void MonolithCinemaUI::renderUserPickerModal() {
    if (!m_userPickerOpen || m_users.empty() || m_pendingGameIdx < 0 || m_pendingGameIdx >= static_cast<int>(m_games.size())) {
        return;
    }

    // Replace hit targets so background elements cannot be clicked while modal is open
    m_hitRects.clear();

    // Dim the backdrop smoothly
    SDL_SetRenderDrawColor(m_renderer, 4, 6, 12, 212);
    SDL_Rect full {0, 0, SCREEN_W, SCREEN_H};
    SDL_RenderFillRect(m_renderer, &full);
    m_hitRects.push_back({full, TouchTarget::UserPickerCancel, 0});

    int count = static_cast<int>(m_users.size());
    int cols = std::min(count, 4);
    int rows = (count + cols - 1) / cols;

    int cardW = 166;
    int cardH = (rows == 1) ? 196 : 168;
    int avatarSz = (rows == 1) ? 124 : 102;
    int gapX = 22;
    int gapY = 16;

    int gridW = cols * cardW + (cols - 1) * gapX;
    int gridH = rows * cardH + (rows - 1) * gapY;

    int modalW = std::max(640, gridW + 88);
    int headerH = 92;
    int footerH = 48;
    int modalH = headerH + gridH + footerH + 34;
    int modalX = (SCREEN_W - modalW) / 2;
    int modalY = (SCREEN_H - modalH) / 2;

    // Frosted Cinema dialog panel
    m_gfx.drawRoundedBox(modalX, modalY, modalW, modalH, 24,
                         {11, 15, 26, 250}, {255, 255, 255, 42}, 2,
                         {0, 0, 0, 195}, 18);
    // Block tap-outside dismissal when tapping inside dialog padding
    m_hitRects.push_back({{modalX, modalY, modalW, modalH}, TouchTarget::UserPickerBackdrop, 0});

    // Header: Game thumbnail + "Select a User" + Game title + Cancel pill
    auto& game = m_games[m_pendingGameIdx];
    ensureGameTextures(game);
    SDL_Texture* thumb = game.boxArtTex ? game.boxArtTex : game.cardTex;
    if (thumb) {
        SDL_Rect tdst {modalX + 32, modalY + 20, 56, 56};
        SDL_RenderCopy(m_renderer, thumb, nullptr, &tdst);
    }

    drawText("Select a User", modalX + 104, modalY + 21, m_fontTitle, COL_WHITE, modalW - 260, true);
    drawText(game.name, modalX + 104, modalY + 51, m_fontSmall, COL_CYAN, modalW - 260);

    int cancelW = 112, cancelH = 36;
    int cancelX = modalX + modalW - 32 - cancelW;
    int cancelY = modalY + 28;
    m_gfx.drawRoundedBox(cancelX, cancelY, cancelW, cancelH, 18,
                         {255, 255, 255, 16}, {255, 255, 255, 38}, 1);
    std::string cancelTxt = "B  Cancel";
    drawText(cancelTxt, cancelX + (cancelW - measureText(cancelTxt, m_fontSmall)) / 2, cancelY + 9, m_fontSmall, COL_MUTED);
    m_hitRects.push_back({{cancelX - 6, cancelY - 6, cancelW + 12, cancelH + 12}, TouchTarget::UserPickerCancel, 1});

    // Subtle divider line
    SDL_SetRenderDrawColor(m_renderer, 255, 255, 255, 22);
    SDL_Rect div {modalX + 32, modalY + headerH, modalW - 64, 1};
    SDL_RenderFillRect(m_renderer, &div);

    // User profile grid (centered per row)
    int gridStartY = modalY + headerH + 18;
    for (int i = 0; i < count; ++i) {
        int r = i / cols;
        int c = i % cols;
        int itemsInRow = (r == rows - 1) ? (count - r * cols) : cols;
        int rowW = itemsInRow * cardW + (itemsInRow - 1) * gapX;
        int rowStartX = modalX + (modalW - rowW) / 2;

        int cx = rowStartX + c * (cardW + gapX);
        int cy = gridStartY + r * (cardH + gapY);
        bool focused = (i == m_userPickerIdx);

        auto& u = m_users[i];
        ensureUserTexture(u);

        SDL_Color cardFill = focused ? SDL_Color{245, 158, 11, 34} : SDL_Color{255, 255, 255, 10};
        SDL_Color cardBord = focused ? COL_GOLD : SDL_Color{255, 255, 255, 26};
        m_gfx.drawRoundedBox(cx, cy, cardW, cardH, 20, cardFill, cardBord, focused ? 2 : 1,
                             focused ? COL_GOLD_GLOW : SDL_Color{0, 0, 0, 0}, focused ? 14 : 0);

        int avX = cx + (cardW - avatarSz) / 2;
        int avY = cy + 16;
        if (u.avatarTex) {
            SDL_Rect adst {avX, avY, avatarSz, avatarSz};
            SDL_RenderCopy(m_renderer, u.avatarTex, nullptr, &adst);
        }

        // Crisp focus halo around the avatar
        if (focused) {
            m_gfx.drawFocusHalo(avX - 2, avY - 2, avatarSz + 4, avatarSz + 4, 24, COL_WHITE, 3, COL_GOLD_GLOW, 10);
        }

        // Nickname centered below avatar
        int nameY = avY + avatarSz + 12;
        TTF_Font* nf = focused ? m_fontBody : m_fontSmall;
        int maxNameW = cardW - 18;
        int nw = std::min(maxNameW, measureText(u.nickname, nf));
        drawText(u.nickname, cx + (cardW - nw) / 2, nameY, nf, focused ? COL_WHITE : COL_MUTED, maxNameW, focused);

        // Subtle emerald indicator dot on the most recently used profile
        if (i == m_lastUserIdx) {
            m_gfx.drawGlowDot(avX + avatarSz - 10, avY + 10, 6, COL_EMERALD);
        }

        m_hitRects.push_back({{cx, cy, cardW, cardH}, TouchTarget::UserPickerCard, i});
    }

    // Bottom hint strip
    int footY = modalY + modalH - footerH + 12;
    const auto& sel = m_users[std::clamp(m_userPickerIdx, 0, count - 1)];
    std::string hint = "A: Start as " + sel.nickname + "   •   Left / Right: Choose User   •   B: Cancel";
    int hw = measureText(hint, m_fontSmall);
    drawText(hint, modalX + (modalW - hw) / 2, footY, m_fontSmall, COL_MUTED);
}

void MonolithCinemaUI::renderCloseConfirmModal() {
    if (!m_closeConfirmOpen || m_runningTitleId == 0) return;

    // Replace hit targets so background UI cannot be tapped while modal is open
    m_hitRects.clear();

    SDL_SetRenderDrawColor(m_renderer, 4, 6, 12, 212);
    SDL_Rect full {0, 0, SCREEN_W, SCREEN_H};
    SDL_RenderFillRect(m_renderer, &full);
    m_hitRects.push_back({full, TouchTarget::CloseConfirmCancel, 0});

    int modalW = 560;
    int modalH = 266;
    int modalX = (SCREEN_W - modalW) / 2;
    int modalY = (SCREEN_H - modalH) / 2;

    m_gfx.drawRoundedBox(modalX, modalY, modalW, modalH, 24,
                         {11, 15, 26, 250}, {239, 68, 68, 90}, 2,
                         {0, 0, 0, 200}, 18);
    m_hitRects.push_back({{modalX, modalY, modalW, modalH}, TouchTarget::CloseConfirmBackdrop, 0});

    int runIdx = findRunningGameIndex();
    std::string appName = (runIdx >= 0) ? m_games[runIdx].name : "Current Software";
    int textX = modalX + 34;
    if (runIdx >= 0) {
        auto& game = m_games[runIdx];
        ensureGameTextures(game);
        SDL_Texture* thumb = game.boxArtTex ? game.boxArtTex : game.cardTex;
        if (thumb) {
            SDL_Rect tdst {modalX + 34, modalY + 32, 72, 72};
            SDL_RenderCopy(m_renderer, thumb, nullptr, &tdst);
            textX = modalX + 124;
        }
    }

    drawText("Close Software?", textX, modalY + 36, m_fontTitle, COL_WHITE, modalW - (textX - modalX) - 34, true);
    drawText(appName, textX, modalY + 68, m_fontBody, COL_EMERALD, modalW - (textX - modalX) - 34);
    drawText("Any unsaved progress in this software will be lost.", modalX + 34, modalY + 128, m_fontSmall, COL_MUTED, modalW - 68);

    // Action buttons: Close Software (0) | Cancel (1)
    int btnY = modalY + 178;
    int btnH = 48;
    int closeW = 240;
    int cancelW = 196;
    int gap = 20;
    int totalBtnW = closeW + gap + cancelW;
    int bx = modalX + (modalW - totalBtnW) / 2;

    bool closeFoc = (m_closeConfirmBtn == 0);
    bool cancelFoc = (m_closeConfirmBtn == 1);

    m_gfx.drawRoundedBox(bx, btnY, closeW, btnH, 24,
                         closeFoc ? COL_CRIMSON : SDL_Color{239, 68, 68, 38},
                         closeFoc ? COL_WHITE : SDL_Color{239, 68, 68, 150}, closeFoc ? 2 : 1,
                         closeFoc ? COL_CRIMSON_GLOW : SDL_Color{0, 0, 0, 0}, closeFoc ? 14 : 0);
    std::string cTxt = "✕  Close Software";
    drawText(cTxt, bx + (closeW - measureText(cTxt, m_fontBody)) / 2, btnY + 13, m_fontBody, COL_WHITE);
    m_hitRects.push_back({{bx, btnY, closeW, btnH}, TouchTarget::CloseConfirmAction, 0});

    int cx = bx + closeW + gap;
    m_gfx.drawRoundedBox(cx, btnY, cancelW, btnH, 24,
                         cancelFoc ? SDL_Color{255, 255, 255, 58} : COL_GLASS,
                         cancelFoc ? COL_WHITE : COL_BORDER, cancelFoc ? 2 : 1,
                         cancelFoc ? COL_WHITE_GLOW : SDL_Color{0, 0, 0, 0}, cancelFoc ? 12 : 0);
    std::string kTxt = "Cancel";
    drawText(kTxt, cx + (cancelW - measureText(kTxt, m_fontBody)) / 2, btnY + 13, m_fontBody, COL_WHITE);
    m_hitRects.push_back({{cx, btnY, cancelW, btnH}, TouchTarget::CloseConfirmCancel, 1});
}

void MonolithCinemaUI::renderDataConfirmModal() {
    if (!m_dataConfirmOpen) return;

    m_hitRects.clear();

    SDL_SetRenderDrawColor(m_renderer, 4, 6, 12, 214);
    SDL_Rect full {0, 0, SCREEN_W, SCREEN_H};
    SDL_RenderFillRect(m_renderer, &full);
    m_hitRects.push_back({full, TouchTarget::DataConfirmCancel, 0});

    int modalW = 600;
    int modalH = 264;
    int modalX = (SCREEN_W - modalW) / 2;
    int modalY = (SCREEN_H - modalH) / 2;

    m_gfx.drawRoundedBox(modalX, modalY, modalW, modalH, 24,
                         {11, 15, 26, 250}, {239, 68, 68, 110}, 2,
                         {0, 0, 0, 200}, 18);
    m_hitRects.push_back({{modalX, modalY, modalW, modalH}, TouchTarget::DataConfirmBackdrop, 0});

    drawText(m_dataConfirmTitle, modalX + 36, modalY + 34, m_fontTitle, COL_WHITE, modalW - 72, true);
    drawWrappedText(m_dataConfirmBody, modalX + 36, modalY + 78, m_fontBodyReg, COL_MUTED, modalW - 72, 3, 24, false);

    int btnY = modalY + 178;
    int btnH = 48;
    int actW = 248;
    int cancelW = 196;
    int gap = 20;
    int bx = modalX + (modalW - (actW + gap + cancelW)) / 2;

    bool actFoc = (m_dataConfirmBtn == 0);
    bool canFoc = (m_dataConfirmBtn == 1);

    m_gfx.drawRoundedBox(bx, btnY, actW, btnH, 24,
                         actFoc ? COL_CRIMSON : SDL_Color{239, 68, 68, 40},
                         actFoc ? COL_WHITE : SDL_Color{239, 68, 68, 160}, actFoc ? 2 : 1,
                         actFoc ? COL_CRIMSON_GLOW : SDL_Color{0, 0, 0, 0}, actFoc ? 14 : 0);
    drawText(m_dataConfirmBtnLabel, bx + (actW - measureText(m_dataConfirmBtnLabel, m_fontBody)) / 2, btnY + 13, m_fontBody, COL_WHITE);
    m_hitRects.push_back({{bx, btnY, actW, btnH}, TouchTarget::DataConfirmAction, 0});

    int cx = bx + actW + gap;
    m_gfx.drawRoundedBox(cx, btnY, cancelW, btnH, 24,
                         canFoc ? SDL_Color{255, 255, 255, 58} : COL_GLASS,
                         canFoc ? COL_WHITE : COL_BORDER, canFoc ? 2 : 1,
                         canFoc ? COL_WHITE_GLOW : SDL_Color{0, 0, 0, 0}, canFoc ? 12 : 0);
    std::string kTxt = "Cancel";
    drawText(kTxt, cx + (cancelW - measureText(kTxt, m_fontBody)) / 2, btnY + 13, m_fontBody, COL_WHITE);
    m_hitRects.push_back({{cx, btnY, cancelW, btnH}, TouchTarget::DataConfirmCancel, 1});
}

void MonolithCinemaUI::renderErrorModal() {
    if (!m_errorModalOpen) return;

    m_hitRects.clear();

    SDL_SetRenderDrawColor(m_renderer, 4, 6, 12, 220);
    SDL_Rect full {0, 0, SCREEN_W, SCREEN_H};
    SDL_RenderFillRect(m_renderer, &full);
    m_hitRects.push_back({full, TouchTarget::ErrorModalDismiss, 0});

    int modalW = 680;
    int modalH = 310;
    int modalX = (SCREEN_W - modalW) / 2;
    int modalY = (SCREEN_H - modalH) / 2;

    m_gfx.drawRoundedBox(modalX, modalY, modalW, modalH, 24,
                         {14, 15, 24, 252}, {239, 68, 68, 165}, 2,
                         {239, 68, 68, 70}, 20);
    m_hitRects.push_back({{modalX, modalY, modalW, modalH}, TouchTarget::ErrorModalBackdrop, 0});

    // Optional game thumbnail
    int textX = modalX + 34;
    if (m_errorModalGameIdx >= 0 && m_errorModalGameIdx < static_cast<int>(m_games.size())) {
        auto& g = m_games[m_errorModalGameIdx];
        ensureGameTextures(g);
        SDL_Texture* thumb = g.boxArtTex ? g.boxArtTex : g.cardTex;
        if (thumb) {
            SDL_Rect tdst {modalX + 32, modalY + 28, 68, 68};
            SDL_RenderCopy(m_renderer, thumb, nullptr, &tdst);
            textX = modalX + 116;
        }
    }

    drawText("Unable to Launch Software", textX, modalY + 26, m_fontTitle, COL_CRIMSON, modalX + modalW - textX - 32, true);
    drawText(m_errorModalTitle, textX, modalY + 56, m_fontBody, COL_WHITE, modalX + modalW - textX - 32);

    // Highlighted Error Code pill
    int codeW = std::min(modalW - 68, measureText(m_errorModalCode, m_fontSmall) + 32);
    m_gfx.drawRoundedBox(modalX + 34, modalY + 110, codeW, 32, 16,
                         {239, 68, 68, 38}, {239, 68, 68, 160}, 1);
    drawText(m_errorModalCode, modalX + 50, modalY + 117, m_fontSmall, COL_WHITE, codeW - 24);

    // Multi-line plain-English explanation
    drawWrappedText(m_errorModalBody, modalX + 34, modalY + 154, m_fontBodyReg, COL_MUTED, modalW - 68, 3, 24, false);

    // Centered OK button
    int okW = 200, okH = 46;
    int okX = modalX + (modalW - okW) / 2;
    int okY = modalY + modalH - 66;
    m_gfx.drawRoundedBox(okX, okY, okW, okH, 23,
                         COL_CRIMSON, COL_WHITE, 2, COL_CRIMSON_GLOW, 14);
    std::string okTxt = "OK  (A / B)";
    drawText(okTxt, okX + (okW - measureText(okTxt, m_fontBody)) / 2, okY + 12, m_fontBody, COL_WHITE);
    m_hitRects.push_back({{okX, okY, okW, okH}, TouchTarget::ErrorModalDismiss, 0});
}

void MonolithCinemaUI::renderFileViewerModal() {
    if (!m_fileViewerOpen) return;

    m_hitRects.clear();

    SDL_SetRenderDrawColor(m_renderer, 4, 6, 12, 232);
    SDL_Rect full {0, 0, SCREEN_W, SCREEN_H};
    SDL_RenderFillRect(m_renderer, &full);
    m_hitRects.push_back({full, TouchTarget::FileViewerClose, 0});

    int mw = 1140, mh = 620;
    int mx = (SCREEN_W - mw) / 2;
    int my = (SCREEN_H - mh) / 2;

    m_gfx.drawRoundedBox(mx, my, mw, mh, 20, {10, 14, 24, 252}, COL_BORDER, 2, {0, 0, 0, 210}, 18);

    // Header bar
    drawText(m_fileViewerTitle, mx + 26, my + 18, m_fontTitle, COL_WHITE, mw - 220);
    int clW = 144;
    int clX = mx + mw - 24 - clW;
    m_gfx.drawRoundedBox(clX, my + 16, clW, 34, 17, {239, 68, 68, 38}, {239, 68, 68, 160}, 1);
    drawText("B / Tap: Close", clX + 20, my + 24, m_fontMicro, COL_WHITE);
    m_hitRects.push_back({{clX - 4, my + 12, clW + 8, 42}, TouchTarget::FileViewerClose, 0});

    if (m_fileViewerIsImage && m_fileViewerTex && m_fileViewerTexW > 0 && m_fileViewerTexH > 0) {
        int maxW = mw - 60, maxH = mh - 96;
        float scale = std::min(static_cast<float>(maxW) / m_fileViewerTexW,
                               static_cast<float>(maxH) / m_fileViewerTexH);
        int dw = std::max(1, static_cast<int>(m_fileViewerTexW * scale));
        int dh = std::max(1, static_cast<int>(m_fileViewerTexH * scale));
        SDL_Rect dst { mx + (mw - dw) / 2, my + 68 + (maxH - dh) / 2, dw, dh };
        SDL_RenderCopy(m_renderer, m_fileViewerTex, nullptr, &dst);
    } else {
        int visibleLines = 23;
        int maxScroll = std::max(0, static_cast<int>(m_fileViewerLines.size()) - visibleLines);
        m_fileViewerScroll = std::clamp(m_fileViewerScroll, 0, maxScroll);
        int ly = my + 68;
        for (int i = m_fileViewerScroll; i < static_cast<int>(m_fileViewerLines.size()) && i < m_fileViewerScroll + visibleLines; ++i) {
            drawText(m_fileViewerLines[i], mx + 26, ly, m_fontSmall, COL_MUTED, mw - 52);
            ly += 22;
        }
        char scBuf[128];
        std::snprintf(scBuf, sizeof(scBuf), "Lines %d-%d of %zu   •   Up/Down or L/R to scroll",
                      m_fileViewerScroll + 1,
                      std::min(static_cast<int>(m_fileViewerLines.size()), m_fileViewerScroll + visibleLines),
                      m_fileViewerLines.size());
        drawText(scBuf, mx + 26, my + mh - 28, m_fontMicro, COL_CYAN);
    }
}

void MonolithCinemaUI::render() {
    m_hitRects.clear();
    SDL_SetRenderDrawColor(m_renderer, COL_BG.r, COL_BG.g, COL_BG.b, 255);
    SDL_RenderClear(m_renderer);

    renderBackdrop();
    renderHero();
    renderTopBar();

    switch (m_page) {
        case PageId::Home:     renderHomeShelves(); break;
        case PageId::Games:    renderGamesShelves(); break;
        case PageId::Homebrew: renderHomebrewShelves(); break;
        case PageId::Install:  renderInstallPage(); break;
        case PageId::System:   renderSystemPage(); break;
    }

    renderFooterAndToast();
    if (m_fileViewerOpen) {
        renderFileViewerModal();
    } else if (m_errorModalOpen) {
        renderErrorModal();
    } else if (m_userPickerOpen) {
        renderUserPickerModal();
    } else if (m_closeConfirmOpen) {
        renderCloseConfirmModal();
    } else if (m_dataConfirmOpen) {
        renderDataConfirmModal();
    }
    SDL_RenderPresent(m_renderer);
}

void MonolithCinemaUI::handleInput(PadState& pad, bool& running) {
    padUpdate(&pad);
    u64 kDown = padGetButtonsDown(&pad);
    u64 kHeld = padGetButtons(&pad);
    u64 kUp   = padGetButtonsUp(&pad);
    m_rHeld   = (kHeld & HidNpadButton_R) != 0;

    // Built-in File Viewer modal (text/log/image) intercepts input while open
    if (m_fileViewerOpen) {
        m_rTabPending = false;
        if (kDown & (HidNpadButton_B | HidNpadButton_Plus | HidNpadButton_Minus)) {
            closeFileViewer();
            m_sound.play(SfxId::Back);
            return;
        }
        if (m_fileViewerIsImage && (kDown & HidNpadButton_A)) {
            closeFileViewer();
            m_sound.play(SfxId::Back);
            return;
        }
        if (!m_fileViewerIsImage) {
            if (kDown & (HidNpadButton_Up | HidNpadButton_StickLUp))     m_fileViewerScroll = std::max(0, m_fileViewerScroll - 3);
            if (kDown & (HidNpadButton_Down | HidNpadButton_StickLDown)) m_fileViewerScroll += 3;
            if (kDown & HidNpadButton_L)                                 m_fileViewerScroll = std::max(0, m_fileViewerScroll - 15);
            if (kDown & HidNpadButton_R)                                 m_fileViewerScroll += 15;
        }
        return;
    }

    // Game launch/exit Error Alert modal intercepts input until dismissed
    if (m_errorModalOpen) {
        m_rTabPending = false;
        if (kDown & (HidNpadButton_A | HidNpadButton_B | HidNpadButton_Plus | HidNpadButton_Minus)) {
            m_errorModalOpen = false;
            m_sound.play(SfxId::Back);
        }
        return;
    }

    // Modal "Delete / Archive" data confirmation intercepts all controller input while open
    if (m_dataConfirmOpen) {
        m_rTabPending = false;
        if ((kDown & ~HidNpadButton_R) == 0) return;

        bool left  = (kDown & (HidNpadButton_Left | HidNpadButton_StickLLeft)) != 0;
        bool right = (kDown & (HidNpadButton_Right | HidNpadButton_StickLRight)) != 0;
        bool btnA  = (kDown & HidNpadButton_A) != 0;
        bool btnB  = (kDown & HidNpadButton_B) != 0;

        if (btnB) {
            m_dataConfirmOpen = false;
            m_sound.play(SfxId::Back);
            return;
        }
        if (left)  { m_dataConfirmBtn = 0; m_sound.play(SfxId::Move); }
        if (right) { m_dataConfirmBtn = 1; m_sound.play(SfxId::Move); }
        if (btnA) {
            if (m_dataConfirmBtn == 0) { m_sound.play(SfxId::Select); executeDataConfirmAction(); }
            else { m_sound.play(SfxId::Back); m_dataConfirmOpen = false; }
        }
        return;
    }

    // Modal "Close Software?" intercepts all controller input while open
    if (m_closeConfirmOpen) {
        m_rTabPending = false;
        if ((kDown & ~HidNpadButton_R) == 0) return;

        bool left  = (kDown & (HidNpadButton_Left | HidNpadButton_StickLLeft)) != 0;
        bool right = (kDown & (HidNpadButton_Right | HidNpadButton_StickLRight)) != 0;
        bool btnA  = (kDown & HidNpadButton_A) != 0;
        bool btnB  = (kDown & HidNpadButton_B) != 0;

        if (btnB) {
            m_closeConfirmOpen = false;
            m_sound.play(SfxId::Back);
            return;
        }
        if (left)  { m_closeConfirmBtn = 0; m_sound.play(SfxId::Move); }
        if (right) { m_closeConfirmBtn = 1; m_sound.play(SfxId::Move); }
        if (btnA) {
            m_closeConfirmOpen = false;
            if (m_closeConfirmBtn == 0 && m_runningTitleId != 0) {
                m_sound.play(SfxId::Select);
                dispatchMenuCommand(MenuActionKind::TerminateGame, m_runningTitleId, running);
            } else {
                m_sound.play(SfxId::Back);
            }
        }
        return;
    }

    // Modal User Selection Screen intercepts all controller input while open
    if (m_userPickerOpen) {
        m_rTabPending = false;
        if ((kDown & ~HidNpadButton_R) == 0) return;

        bool up    = (kDown & (HidNpadButton_Up | HidNpadButton_StickLUp)) != 0;
        bool down  = (kDown & (HidNpadButton_Down | HidNpadButton_StickLDown)) != 0;
        bool left  = (kDown & (HidNpadButton_Left | HidNpadButton_StickLLeft)) != 0;
        bool right = (kDown & (HidNpadButton_Right | HidNpadButton_StickLRight)) != 0;
        bool btnA  = (kDown & HidNpadButton_A) != 0;
        bool btnB  = (kDown & HidNpadButton_B) != 0;

        int n = static_cast<int>(m_users.size());
        if (btnB || n <= 0) {
            m_userPickerOpen = false;
            m_sound.play(SfxId::Back);
            return;
        }
        if (left)  { m_userPickerIdx = (m_userPickerIdx - 1 + n) % n; m_sound.play(SfxId::Move); }
        if (right) { m_userPickerIdx = (m_userPickerIdx + 1) % n; m_sound.play(SfxId::Move); }
        if (up && n > 4)   { m_userPickerIdx = std::max(0, m_userPickerIdx - 4); m_sound.play(SfxId::Move); }
        if (down && n > 4) { m_userPickerIdx = std::min(n - 1, m_userPickerIdx + 4); m_sound.play(SfxId::Move); }
        if (btnA) {
            confirmUserPickerLaunch(m_userPickerIdx, m_rHeld, running);
        }
        return;
    }

    // Switch tab on R *release* (tap) so holding R + pressing A launches Full-RAM hbmenu / homebrew!
    if (kDown & HidNpadButton_R) {
        m_rTabPending = true;
    }
    if ((kDown & ~HidNpadButton_R) != 0 && m_rHeld) {
        m_rTabPending = false;
    }
    if (kUp & HidNpadButton_R) {
        if (m_rTabPending) {
            m_rTabPending = false;
            m_autoCycleSec = 0.0;
            m_manualGameScroll = false;
            m_manualGamesPageScroll = false;
            m_manualHbScroll = false;
            int p = (static_cast<int>(m_page) + 1) % 5;
            m_page = static_cast<PageId>(p);
            m_focusRow = 1;
            m_heroShowsHomebrew = (m_page == PageId::Homebrew);
            m_sound.play(SfxId::Tab);
            return;
        }
        m_rTabPending = false;
    }

    if ((kDown & ~HidNpadButton_R) == 0) return;

    m_autoCycleSec = 0.0;
    m_manualGameScroll = false;
    m_manualGamesPageScroll = false;
    m_manualHbScroll = false;

#ifndef MONOLITH_MENU_APPLET
    if ((kDown & HidNpadButton_Plus) && (kDown & HidNpadButton_Minus)) {
        running = false;
        return;
    }
#endif

    if (kDown & HidNpadButton_L) {
        int p = (static_cast<int>(m_page) + 4) % 5;
        m_page = static_cast<PageId>(p);
        m_focusRow = 1;
        m_heroShowsHomebrew = (m_page == PageId::Homebrew);
        m_sound.play(SfxId::Tab);
        return;
    }
    if (kDown & HidNpadButton_Minus) {
        if (m_page == PageId::System && m_sysCategory == 7 && m_sysInPane &&
            m_fmIdx >= 0 && m_fmIdx < static_cast<int>(m_fmEntries.size()) &&
            m_fmEntries[m_fmIdx].name != "..") {
            const auto& fe = m_fmEntries[m_fmIdx];
            m_fmDeletePath = fe.fullPath;
            openDataConfirm(4, 0, -1,
                            fe.isDir ? "Delete Folder?" : "Delete File?",
                            "Permanently delete \"" + fe.name + "\" from your microSD card? This cannot be undone.",
                            "✕  Delete");
            return;
        }
        if (m_page == PageId::Install) {
            if (m_installer.hasActiveOrQueuedJobs()) {
                m_installer.cancelAllJobs();
                m_sound.play(SfxId::Warn);
                showToast("Cancelling active install...", COL_CRIMSON);
            } else if (!m_installer.getJobsSnapshot().empty()) {
                m_installer.clearFinishedJobs();
                m_sound.play(SfxId::Back);
                showToast("Cleared install queue.", COL_CYAN);
            }
            return;
        }
        m_page = PageId::Install;
        m_lanCatalog.refreshAsync(m_cfg.pcServerUrl, m_inventory);
        m_sound.play(SfxId::Tab);
        return;
    }

    bool up    = (kDown & (HidNpadButton_Up | HidNpadButton_StickLUp)) != 0;
    bool down  = (kDown & (HidNpadButton_Down | HidNpadButton_StickLDown)) != 0;
    bool left  = (kDown & (HidNpadButton_Left | HidNpadButton_StickLLeft)) != 0;
    bool right = (kDown & (HidNpadButton_Right | HidNpadButton_StickLRight)) != 0;
    bool btnA  = (kDown & HidNpadButton_A) != 0;
    bool btnB  = (kDown & HidNpadButton_B) != 0;
    bool btnX  = (kDown & HidNpadButton_X) != 0;
    bool btnY  = (kDown & HidNpadButton_Y) != 0;
    bool btnPlus = (kDown & HidNpadButton_Plus) != 0;

    if (btnB && m_page != PageId::Home) {
        m_sound.play(SfxId::Back);
        if (m_page == PageId::System && m_sysInPane) {
            if (m_sysCategory == 7 && m_fmPath != "sdmc:/") {
                m_fmPath = parentSdPath(m_fmPath);
                m_fmIdx = 0;
                refreshFileManager();
                return;
            }
            m_sysInPane = false;
            return;
        }
        m_page = PageId::Home;
        m_focusRow = 1;
        m_heroShowsHomebrew = false;
        return;
    }

    if (btnX && m_runningTitleId != 0 && (m_page == PageId::Home || m_page == PageId::Games)) {
        m_closeConfirmBtn = 0;
        m_closeConfirmOpen = true;
        m_sound.play(SfxId::Warn);
        return;
    }

    if (btnY && (m_page == PageId::Home || m_page == PageId::Games)) {
        m_sound.play(SfxId::Select);
        m_metaClient.syncAsync(m_cfg.pcServerUrl, m_games, true);
        showToast("Syncing game descriptions & HD box art...", COL_CYAN);
        return;
    }

    if (up || down || left || right) {
        m_sound.play(SfxId::Move);
    }

    if (m_page == PageId::Home) {
        if (up)   m_focusRow = std::max(0, m_focusRow - 1);
        if (down) m_focusRow = std::min(2, m_focusRow + 1);
        if (m_focusRow == 1) m_heroShowsHomebrew = false;
        if (m_focusRow == 2 && !m_homebrew.empty()) m_heroShowsHomebrew = true;

        if (m_focusRow == 0) {
            bool runThis = isSelectedGameRunning();
            int maxHeroBtn = runThis ? 1 : 0;
            if (m_heroBtnIdx > maxHeroBtn) m_heroBtnIdx = maxHeroBtn;
            if (left)  m_heroBtnIdx = std::max(0, m_heroBtnIdx - 1);
            if (right) m_heroBtnIdx = std::min(maxHeroBtn, m_heroBtnIdx + 1);
            if (btnA) {
                if (m_heroShowsHomebrew && !m_homebrew.empty()) {
                    dispatchHomebrewLaunch(m_homebrew[m_hbIdx].nroPath, m_rHeld, running);
                } else if (!m_games.empty()) {
                    int hIdx = m_heroGameIdx % static_cast<int>(m_games.size());
                    if (m_heroBtnIdx == 0) {
                        requestLaunchGame(hIdx, m_rHeld, running);
                    } else if (runThis && m_heroBtnIdx == 1) {
                        m_closeConfirmBtn = 0;
                        m_closeConfirmOpen = true;
                    }
                }
            }
        } else if (m_focusRow == 1 && !m_games.empty()) {
            if (left)  { m_gameIdx = (m_gameIdx - 1 + static_cast<int>(m_games.size())) % static_cast<int>(m_games.size()); m_heroGameIdx = m_gameIdx; }
            if (right) { m_gameIdx = (m_gameIdx + 1) % static_cast<int>(m_games.size()); m_heroGameIdx = m_gameIdx; }
            if (btnA)  { m_heroGameIdx = m_gameIdx; requestLaunchGame(m_gameIdx, m_rHeld, running); }
        } else if (m_focusRow == 2 && !m_homebrew.empty()) {
            if (left)  m_hbIdx = (m_hbIdx - 1 + static_cast<int>(m_homebrew.size())) % static_cast<int>(m_homebrew.size());
            if (right) m_hbIdx = (m_hbIdx + 1) % static_cast<int>(m_homebrew.size());
            if (btnA)  dispatchHomebrewLaunch(m_homebrew[m_hbIdx].nroPath, m_rHeld, running);
        }
    } else if (m_page == PageId::Games) {
        if (up)   m_focusRow = std::max(0, m_focusRow - 1);
        if (down) m_focusRow = std::min(1, m_focusRow + 1);
        if (m_focusRow == 1 && !m_games.empty()) {
            if (left)  { m_gameIdx = (m_gameIdx - 1 + static_cast<int>(m_games.size())) % static_cast<int>(m_games.size()); m_heroGameIdx = m_gameIdx; }
            if (right) { m_gameIdx = (m_gameIdx + 1) % static_cast<int>(m_games.size()); m_heroGameIdx = m_gameIdx; }
            if (btnA)  { m_heroGameIdx = m_gameIdx; requestLaunchGame(m_gameIdx, m_rHeld, running); }
        } else if (m_focusRow == 0 && !m_games.empty()) {
            bool runThis = isSelectedGameRunning();
            int maxHeroBtn = runThis ? 1 : 0;
            if (m_heroBtnIdx > maxHeroBtn) m_heroBtnIdx = maxHeroBtn;
            if (left)  m_heroBtnIdx = std::max(0, m_heroBtnIdx - 1);
            if (right) m_heroBtnIdx = std::min(maxHeroBtn, m_heroBtnIdx + 1);
            if (btnA) {
                int hIdx = m_heroGameIdx % static_cast<int>(m_games.size());
                if (m_heroBtnIdx == 0) {
                    requestLaunchGame(hIdx, m_rHeld, running);
                } else if (runThis && m_heroBtnIdx == 1) {
                    m_closeConfirmBtn = 0;
                    m_closeConfirmOpen = true;
                }
            }
        }
    } else if (m_page == PageId::Homebrew) {
        m_heroShowsHomebrew = true;
        if (!m_homebrew.empty()) {
            if (left)  m_hbIdx = (m_hbIdx - 1 + static_cast<int>(m_homebrew.size())) % static_cast<int>(m_homebrew.size());
            if (right) m_hbIdx = (m_hbIdx + 1) % static_cast<int>(m_homebrew.size());
            if (btnA)  dispatchHomebrewLaunch(m_homebrew[m_hbIdx].nroPath, m_rHeld, running);
        }
    } else if (m_page == PageId::Install) {
        if (btnPlus) {
            toggleFtpServer();
            return;
        }
        if (btnX) {
            editPcServerAddress();
            return;
        }
        if (btnY) {
            m_lanCatalog.refreshAsync(m_cfg.pcServerUrl, m_inventory);
            showToast("Refreshing Home Network games...", COL_CYAN);
            return;
        }
        if (left)  { m_lanFilterIdx = (m_lanFilterIdx + 3) % 4; m_lanIdx = 0; return; }
        if (right) { m_lanFilterIdx = (m_lanFilterIdx + 1) % 4; m_lanIdx = 0; return; }

        auto lanGames = getFilteredLanGames();
        if (!lanGames.empty()) {
            if (up)   m_lanIdx = std::max(0, m_lanIdx - 1);
            if (down) m_lanIdx = std::min(static_cast<int>(lanGames.size()) - 1, m_lanIdx + 1);
            if (btnA) {
                const auto& g = lanGames[m_lanIdx];
                if (g.state == LanInstallState::UpToDate) {
                    showToast(g.title + " is already up to date!", COL_EMERALD);
                } else {
                    int queued = m_installer.enqueueMissingLanContent(m_cfg.pcServerUrl, g, m_cfg.installToNand);
                    if (queued > 0) {
                        if (g.state == LanInstallState::UpdateAvailable) {
                            showToast("Installing " + std::to_string(queued) + " update/DLC item(s) for " + g.title, COL_CYAN);
                        } else {
                            showToast("Installing " + g.title + " over Wi-Fi...", COL_GOLD);
                        }
                    }
                }
            }
        }
    } else if (m_page == PageId::System) {
        refreshStorageAndSaves(false);
        if (!m_sysInPane) {
            if (up)    { m_sysCategory = (m_sysCategory + 7) % 8; m_sysIdx = 0; }
            if (down)  { m_sysCategory = (m_sysCategory + 1) % 8; m_sysIdx = 0; }
            if (right || btnA) {
                m_sysInPane = true;
                if (m_sysCategory == 7) refreshFileManager();
            }
            return;
        }

        if (m_sysCategory == 0) {
            if (left) { m_sysInPane = false; return; }
            if (btnY) {
                cleanupRedundantSoftware();
                reloadInstalledGames();
                refreshStorageAndSaves(true);
                showToast("Storage refreshed & redundant files cleaned.", COL_EMERALD);
                return;
            }
            if (!m_softwareStorage.empty()) {
                if (up)   m_sysSoftwareIdx = std::max(0, m_sysSoftwareIdx - 1);
                if (down) m_sysSoftwareIdx = std::min(static_cast<int>(m_softwareStorage.size()) - 1, m_sysSoftwareIdx + 1);
                const auto& sw = m_softwareStorage[m_sysSoftwareIdx];
                if (btnA) {
                    openDataConfirm(1, sw.titleId, -1,
                                    "Delete Software?",
                                    "Remove " + sw.name + " (" + formatByteSize(sw.sizeBytes) + ") from " + sw.storageLocation + "? Your save data will NOT be deleted.",
                                    "✕  Delete Software");
                } else if (btnX) {
                    openDataConfirm(2, sw.titleId, -1,
                                    "Archive Software?",
                                    "Free " + formatByteSize(sw.sizeBytes) + " by archiving " + sw.name + "? Its icon and save data will remain.",
                                    "Archive Software");
                }
            }
        } else if (m_sysCategory == 1) {
            if (left) { m_sysInPane = false; return; }
            if (btnX) {
                m_sysSaveFilter = (m_sysSaveFilter + 1) % 3;
                m_sysSaveIdx = 0;
                return;
            }
            if (btnY) {
                refreshStorageAndSaves(true);
                showToast("Save data list refreshed.", COL_CYAN);
                return;
            }
            auto filt = getFilteredSaveEntries();
            if (!filt.empty()) {
                if (up)   m_sysSaveIdx = std::max(0, m_sysSaveIdx - 1);
                if (down) m_sysSaveIdx = std::min(static_cast<int>(filt.size()) - 1, m_sysSaveIdx + 1);
                if (btnA) {
                    const auto& sv = filt[m_sysSaveIdx];
                    openDataConfirm(3, sv.applicationId, m_sysSaveIdx,
                                    "Delete Save Data?",
                                    "Permanently erase " + sv.typeLabel + " for " + sv.gameName + " (" + sv.ownerLabel + ", " + formatByteSize(sv.sizeBytes) + ")? This cannot be undone.",
                                    "✕  Delete Save Data");
                }
            }
        } else if (m_sysCategory == 6) {
            if (left) { m_sysInPane = false; return; }
            if (btnY) {
                refreshSysmodules();
                showToast("Sysmodule status refreshed.", COL_CYAN);
                return;
            }
            if (!m_sysmodules.empty()) {
                if (up)   m_sysModuleIdx = std::max(0, m_sysModuleIdx - 1);
                if (down) m_sysModuleIdx = std::min(static_cast<int>(m_sysmodules.size()) - 1, m_sysModuleIdx + 1);
                if (btnA) toggleSysmoduleLive(m_sysModuleIdx);
                else if (btnX) toggleSysmoduleBoot(m_sysModuleIdx);
            }
        } else if (m_sysCategory == 7) {
            if (left) { m_sysInPane = false; return; }
            if (btnPlus && !m_fmClipPath.empty()) {
                std::string err;
                bool ok = m_fmClipIsCut ? moveSdPath(m_fmClipPath, m_fmPath, err)
                                        : copySdPathRecursive(m_fmClipPath, m_fmPath, err);
                if (ok) {
                    m_sound.play(SfxId::Select);
                    showToast((m_fmClipIsCut ? "Moved " : "Copied ") + m_fmClipName + " here.", COL_EMERALD);
                    if (m_fmClipIsCut) { m_fmClipPath.clear(); m_fmClipName.clear(); }
                    refreshFileManager();
                } else {
                    m_sound.play(SfxId::Warn);
                    showToast(err.empty() ? "Paste failed" : err, COL_CRIMSON);
                }
                return;
            }
            if (!m_fmEntries.empty()) {
                if (up)   m_fmIdx = std::max(0, m_fmIdx - 1);
                if (down) m_fmIdx = std::min(static_cast<int>(m_fmEntries.size()) - 1, m_fmIdx + 1);
                const auto& fe = m_fmEntries[m_fmIdx];
                if (btnA) {
                    openFileManagerEntry(m_fmIdx, running);
                } else if (btnY && fe.name != "..") {
                    m_fmClipPath = fe.fullPath;
                    m_fmClipName = fe.name;
                    m_fmClipIsCut = false;
                    m_sound.play(SfxId::Select);
                    showToast("Copied to clipboard: " + fe.name + " (navigate & press + to paste)", COL_CYAN);
                } else if (btnX && fe.name != "..") {
                    m_fmClipPath = fe.fullPath;
                    m_fmClipName = fe.name;
                    m_fmClipIsCut = true;
                    m_sound.play(SfxId::Select);
                    showToast("Cut to clipboard: " + fe.name + " (navigate & press + to move)", COL_GOLD);
                }
            }
        } else {
            int count = (m_sysCategory == 2) ? 10 : (m_sysCategory == 3 ? 6 : (m_sysCategory == 4 ? 9 : 7));
            if (m_sysIdx >= count) m_sysIdx = count - 1;
            if (left) {
                if (m_sysIdx % 2 == 1) m_sysIdx--;
                else m_sysInPane = false;
            }
            if (right && (m_sysIdx % 2 == 0) && m_sysIdx + 1 < count) m_sysIdx++;
            if (up    && m_sysIdx >= 2) m_sysIdx -= 2;
            if (down  && m_sysIdx + 2 < count) m_sysIdx += 2;

            if (m_sysCategory == 2 && m_sysIdx == 0 && btnX) {
                adjustBrightness(-0.1f, &m_sys.brightness);
                showToast("Brightness: " + std::to_string(static_cast<int>(m_sys.brightness * 100)) + "%", COL_GOLD);
                return;
            }
            if (btnA) {
                triggerSystemCard(m_sysIdx, running);
            }
        }
    }
}

void MonolithCinemaUI::triggerSystemCard(int idx, bool& running) {
    m_sound.play(SfxId::Select);
    if (m_sysCategory == 2) {
        switch (idx) {
            case 0:
                adjustBrightness(0.1f, &m_sys.brightness);
                showToast("Brightness: " + std::to_string(static_cast<int>(m_sys.brightness * 100)) + "%", COL_GOLD);
                break;
            case 1:
                toggleAutoBrightness(&m_sys.autoBrightness);
                showToast(m_sys.autoBrightness ? "Auto-Brightness On" : "Auto-Brightness Off", COL_CYAN);
                break;
            case 2: {
                cycleTvResolution(&m_sys.tvResolution);
                const char* res[] = {"Auto", "1080p", "720p"};
                showToast(std::string("TV Resolution: ") + res[std::clamp(m_sys.tvResolution, 0, 2)], COL_CYAN);
                break;
            }
            case 3: {
                cycleTvRgbRange(&m_sys.tvRgbRange);
                const char* rgb[] = {"Auto", "Full Range", "Limited Range"};
                showToast(std::string("TV RGB Range: ") + rgb[std::clamp(m_sys.tvRgbRange, 0, 2)], COL_CYAN);
                break;
            }
            case 4:
                toggleTvMatchPower(&m_sys.tvMatchPower);
                showToast(m_sys.tvMatchPower ? "Match TV Power State On" : "Match TV Power State Off", COL_CYAN);
                break;
            case 5:
                toggleTvBurnInReduction(&m_sys.tvBurnInReduction);
                showToast(m_sys.tvBurnInReduction ? "Burn-In Reduction On" : "Burn-In Reduction Off", COL_CYAN);
                break;
            case 6:
                toggleTouchSensitivity(&m_sys.touchSensitivity);
                showToast(m_sys.touchSensitivity == 0 ? "Touch Sensitivity: Stylus" : "Touch Sensitivity: Standard", COL_CYAN);
                break;
            case 7:
                toggleSpeakerAutoMute(&m_sys.speakerAutoMute);
                showToast(m_sys.speakerAutoMute ? "Auto-Mute Speakers On" : "Auto-Mute Speakers Off", COL_CYAN);
                break;
            case 8:
                m_cfg.sfxEnabled = !m_cfg.sfxEnabled;
                m_sound.setSfxEnabled(m_cfg.sfxEnabled);
                saveConfig(m_cfg);
                if (m_cfg.sfxEnabled) m_sound.play(SfxId::Select);
                showToast(m_cfg.sfxEnabled ? "UI Sound Effects On" : "UI Sound Effects Off", COL_CYAN);
                break;
            case 9:
                m_cfg.bgmEnabled = !m_cfg.bgmEnabled;
                m_sound.setBgmEnabled(m_cfg.bgmEnabled);
                saveConfig(m_cfg);
                showToast(m_cfg.bgmEnabled ? "Background Ambience On" : "Background Ambience Off", COL_CYAN);
                break;
        }
    } else if (m_sysCategory == 3) {
        const char* handSleep[] = {"1 min", "3 min", "5 min", "10 min", "30 min", "Never"};
        const char* dockSleep[] = {"1 hour", "2 hours", "3 hours", "6 hours", "12 hours", "Never"};
        switch (idx) {
            case 0:
                cycleHandheldSleepPlan(&m_sys.handheldSleepPlan);
                showToast(std::string("Handheld Auto-Sleep: ") + handSleep[std::clamp(m_sys.handheldSleepPlan, 0, 5)], COL_GOLD);
                break;
            case 1:
                cycleDockedSleepPlan(&m_sys.dockedSleepPlan);
                showToast(std::string("Docked Auto-Sleep: ") + dockSleep[std::clamp(m_sys.dockedSleepPlan, 0, 5)], COL_GOLD);
                break;
            case 2:
                toggleSleepWhileMedia(&m_sys.sleepWhileMedia);
                showToast(m_sys.sleepWhileMedia ? "Sleep While Playing Media On" : "Sleep While Playing Media Off", COL_CYAN);
                break;
            case 3:
                toggleWakeOnPowerChange(&m_sys.wakeOnPowerChange);
                showToast(m_sys.wakeOnPowerChange ? "Wake on AC Change On" : "Wake on AC Change Off", COL_CYAN);
                break;
            case 4:
                toggleShowBatteryPercent(&m_sys.showBatteryPercent);
                showToast(m_sys.showBatteryPercent ? "Battery % Shown" : "Battery % Hidden", COL_CYAN);
                break;
            case 5:
                toggleClockAutoSync(&m_sys.clockAutoSync);
                showToast(m_sys.clockAutoSync ? "Internet Clock Sync On" : "Internet Clock Sync Off", COL_CYAN);
                break;
        }
    } else if (m_sysCategory == 4) {
        switch (idx) {
            case 0: dispatchMenuCommand(MenuActionKind::OpenWifi, 0, running); break;
            case 1:
                toggleWifiRadio(&m_sys.wifiRadioOn);
                showToast(m_sys.wifiRadioOn ? "Wi-Fi Radio Enabled" : "Wi-Fi Radio Disabled", COL_CYAN);
                break;
            case 2:
                toggleBluetooth(&m_sys.bluetoothOn);
                showToast(m_sys.bluetoothOn ? "Bluetooth Enabled" : "Bluetooth Disabled", COL_CYAN);
                break;
            case 3:
                toggleNfc(&m_sys.nfcOn);
                showToast(m_sys.nfcOn ? "NFC Enabled" : "NFC Disabled", COL_CYAN);
                break;
            case 4: dispatchMenuCommand(MenuActionKind::OpenControllers, 0, running); break;
            case 5: dispatchMenuCommand(MenuActionKind::OpenAlbum, 0, running); break;
            case 6:
                togglePrimaryAlbumStorage(&m_sys.albumOnSd);
                showToast(m_sys.albumOnSd ? "Screenshots save to microSD Card" : "Screenshots save to Console Storage", COL_GOLD);
                break;
            case 7: dispatchMenuCommand(MenuActionKind::OpenProfile, 0, running); break;
            case 8: toggleFtpServer(); break;
        }
    } else if (m_sysCategory == 5) {
        switch (idx) {
            case 0: {
                std::string newName;
                if (promptConsoleNickname(m_sys.consoleNickname, newName)) {
                    m_sys.consoleNickname = newName;
                    showToast("Console renamed to " + newName, COL_EMERALD);
                }
                break;
            }
            case 1: editPcServerAddress(); break;
            case 2:
                m_cfg.installToNand = !m_cfg.installToNand;
                saveConfig(m_cfg);
                showToast(m_cfg.installToNand ? "Install target: Console Storage" : "Install target: microSD Card", COL_CYAN);
                break;
            case 3: dispatchMenuCommand(MenuActionKind::Sleep, 0, running); break;
            case 4: showToast("Rebooting to Hekate...", COL_GOLD); dispatchMenuCommand(MenuActionKind::RebootHekate, 0, running); break;
            case 5: dispatchMenuCommand(MenuActionKind::Reboot, 0, running); break;
            case 6: dispatchMenuCommand(MenuActionKind::Shutdown, 0, running); break;
        }
    }
}

void MonolithCinemaUI::executeTouchTap(const TouchHitRect& hit, bool& running) {
    m_autoCycleSec = 0.0;

    switch (hit.target) {
        case TouchTarget::BrandLogo:
            m_page = PageId::Home;
            m_focusRow = 1;
            m_heroShowsHomebrew = false;
            break;

        case TouchTarget::NavTab:
            m_page = static_cast<PageId>(std::clamp(hit.index, 0, 4));
            m_focusRow = 1;
            m_heroShowsHomebrew = (m_page == PageId::Homebrew);
            m_sound.play(SfxId::Tab);
            if (m_page == PageId::Install) {
                m_lanCatalog.refreshAsync(m_cfg.pcServerUrl, m_inventory);
            }
            break;

        case TouchTarget::SettingsGear:
            m_sound.play(SfxId::Tab);
            if (hit.index == 0 && m_page == PageId::System) {
                m_page = PageId::Home;
                m_focusRow = 1;
                m_heroShowsHomebrew = false;
            } else {
                m_page = PageId::System;
                m_heroShowsHomebrew = false;
            }
            break;

        case TouchTarget::InstallStatusPill:
            m_page = PageId::Install;
            m_lanCatalog.refreshAsync(m_cfg.pcServerUrl, m_inventory);
            break;

        case TouchTarget::HeroPlay:
            if (m_heroShowsHomebrew && !m_homebrew.empty()) {
                m_rTabPending = false;
                dispatchHomebrewLaunch(m_homebrew[m_hbIdx % m_homebrew.size()].nroPath, m_rHeld, running);
            } else if (!m_games.empty()) {
                m_rTabPending = false;
                requestLaunchGame(m_heroGameIdx % static_cast<int>(m_games.size()), m_rHeld, running);
            }
            break;

        case TouchTarget::HeroCloseGame:
            if (m_runningTitleId != 0) {
                m_closeConfirmBtn = 0;
                m_closeConfirmOpen = true;
            }
            break;

        case TouchTarget::HeroBoxArt:
            if (!m_heroShowsHomebrew && !m_games.empty()) {
                m_rTabPending = false;
                requestLaunchGame(m_heroGameIdx % static_cast<int>(m_games.size()), m_rHeld, running);
            }
            break;

        case TouchTarget::GameCard:
            if (hit.index >= 0 && hit.index < static_cast<int>(m_games.size())) {
                bool alreadySelected = (!m_heroShowsHomebrew && m_gameIdx == hit.index && m_focusRow == 1);
                m_heroShowsHomebrew = false;
                m_focusRow = 1;
                m_gameIdx = hit.index;
                m_heroGameIdx = hit.index;
                if (alreadySelected) {
                    m_rTabPending = false;
                    requestLaunchGame(m_gameIdx, m_rHeld, running);
                }
            }
            break;

        case TouchTarget::HomebrewCard:
            if (hit.index >= 0 && hit.index < static_cast<int>(m_homebrew.size())) {
                bool alreadySelected = (m_heroShowsHomebrew && m_hbIdx == hit.index);
                m_heroShowsHomebrew = true;
                m_focusRow = (m_page == PageId::Homebrew) ? 1 : 2;
                m_hbIdx = hit.index;
                if (alreadySelected) {
                    m_rTabPending = false;
                    dispatchHomebrewLaunch(m_homebrew[m_hbIdx].nroPath, m_rHeld, running);
                }
            }
            break;

        case TouchTarget::LanFilter:
            m_lanFilterIdx = std::clamp(hit.index, 0, 3);
            m_lanIdx = 0;
            break;

        case TouchTarget::LanRefresh:
            m_lanCatalog.refreshAsync(m_cfg.pcServerUrl, m_inventory);
            showToast("Refreshing Home Network games...", COL_CYAN);
            break;

        case TouchTarget::LanEditIp:
            editPcServerAddress();
            break;

        case TouchTarget::InstallCancelAll:
            m_installer.cancelAllJobs();
            m_sound.play(SfxId::Warn);
            showToast("Cancelling active install...", COL_CRIMSON);
            break;

        case TouchTarget::InstallClearDone:
            m_installer.clearFinishedJobs();
            m_sound.play(SfxId::Back);
            showToast("Cleared install queue.", COL_CYAN);
            break;

        case TouchTarget::InstallToggleFtp:
            toggleFtpServer();
            break;

        case TouchTarget::LanGameRow: {
            auto lanGames = getFilteredLanGames();
            if (hit.index >= 0 && hit.index < static_cast<int>(lanGames.size())) {
                bool alreadyFocused = (m_lanIdx == hit.index);
                m_lanIdx = hit.index;
                if (alreadyFocused) {
                    const auto& g = lanGames[m_lanIdx];
                    if (g.state == LanInstallState::UpToDate) {
                        showToast(g.title + " is already up to date!", COL_EMERALD);
                    } else {
                        int queued = m_installer.enqueueMissingLanContent(m_cfg.pcServerUrl, g, m_cfg.installToNand);
                        if (queued > 0) {
                            showToast("Installing " + g.title + " over Wi-Fi...", COL_GOLD);
                        }
                    }
                } else {
                    showToast("Tap again to install " + lanGames[m_lanIdx].title, COL_CYAN);
                }
            }
            break;
        }

        case TouchTarget::SysCategory:
            m_sysCategory = std::clamp(hit.index, 0, 7);
            m_sysInPane = false;
            m_sysIdx = 0;
            m_powerConfirmIdx = -1;
            if (m_sysCategory == 7) refreshFileManager();
            m_sound.play(SfxId::Tab);
            break;

        case TouchTarget::SysSoftwareRow:
            if (hit.index >= 0 && hit.index < static_cast<int>(m_softwareStorage.size())) {
                m_sysInPane = true;
                m_sysSoftwareIdx = hit.index;
            }
            break;

        case TouchTarget::SysSoftwareDelete:
            if (hit.index >= 0 && hit.index < static_cast<int>(m_softwareStorage.size())) {
                m_sysInPane = true;
                m_sysSoftwareIdx = hit.index;
                const auto& sw = m_softwareStorage[hit.index];
                openDataConfirm(1, sw.titleId, -1,
                                "Delete Software?",
                                "Remove " + sw.name + " (" + formatByteSize(sw.sizeBytes) + ") from " + sw.storageLocation + "? Your save data will NOT be deleted.",
                                "✕  Delete Software");
            }
            break;

        case TouchTarget::SysSoftwareArchive:
            if (hit.index >= 0 && hit.index < static_cast<int>(m_softwareStorage.size())) {
                m_sysInPane = true;
                m_sysSoftwareIdx = hit.index;
                const auto& sw = m_softwareStorage[hit.index];
                openDataConfirm(2, sw.titleId, -1,
                                "Archive Software?",
                                "Free " + formatByteSize(sw.sizeBytes) + " by archiving " + sw.name + "? Its icon and save data will remain.",
                                "Archive Software");
            }
            break;

        case TouchTarget::SysSoftwareCleanup:
            cleanupRedundantSoftware();
            reloadInstalledGames();
            refreshStorageAndSaves(true);
            showToast("Storage refreshed & redundant files cleaned.", COL_EMERALD);
            break;

        case TouchTarget::SysSaveFilter:
            m_sysSaveFilter = std::clamp(hit.index, 0, 2);
            m_sysSaveIdx = 0;
            m_sysInPane = true;
            break;

        case TouchTarget::SysSaveRow: {
            auto filt = getFilteredSaveEntries();
            if (hit.index >= 0 && hit.index < static_cast<int>(filt.size())) {
                m_sysInPane = true;
                m_sysSaveIdx = hit.index;
            }
            break;
        }

        case TouchTarget::SysSaveDelete: {
            auto filt = getFilteredSaveEntries();
            if (hit.index >= 0 && hit.index < static_cast<int>(filt.size())) {
                m_sysInPane = true;
                m_sysSaveIdx = hit.index;
                const auto& sv = filt[hit.index];
                openDataConfirm(3, sv.applicationId, hit.index,
                                "Delete Save Data?",
                                "Permanently erase " + sv.typeLabel + " for " + sv.gameName + " (" + sv.ownerLabel + ", " + formatByteSize(sv.sizeBytes) + ")? This cannot be undone.",
                                "✕  Delete Save Data");
            }
            break;
        }

        case TouchTarget::SysModuleRow:
            if (hit.index >= 0 && hit.index < static_cast<int>(m_sysmodules.size())) {
                m_sysInPane = true;
                m_sysModuleIdx = hit.index;
            }
            break;

        case TouchTarget::SysModuleToggleLive:
            if (hit.index >= 0 && hit.index < static_cast<int>(m_sysmodules.size())) {
                m_sysInPane = true;
                m_sysModuleIdx = hit.index;
                toggleSysmoduleLive(hit.index);
            }
            break;

        case TouchTarget::SysModuleToggleBoot:
            if (hit.index >= 0 && hit.index < static_cast<int>(m_sysmodules.size())) {
                m_sysInPane = true;
                m_sysModuleIdx = hit.index;
                toggleSysmoduleBoot(hit.index);
            }
            break;

        case TouchTarget::SysModuleRefresh:
            refreshSysmodules();
            showToast("Sysmodule status refreshed.", COL_CYAN);
            break;

        case TouchTarget::FmRow:
            if (hit.index >= 0 && hit.index < static_cast<int>(m_fmEntries.size())) {
                bool same = (m_sysInPane && m_fmIdx == hit.index);
                m_sysInPane = true;
                m_fmIdx = hit.index;
                if (same || m_fmEntries[hit.index].isDir) {
                    openFileManagerEntry(hit.index, running);
                }
            }
            break;

        case TouchTarget::FmRename:
            if (hit.index >= 0 && hit.index < static_cast<int>(m_fmEntries.size()) && m_fmEntries[hit.index].name != "..") {
                const auto fe = m_fmEntries[hit.index];
                std::string newName;
                std::string subPrompt = "Enter new name for " + fe.name;
                if (promptFileManagerText("Rename Item", subPrompt.c_str(), fe.name, newName)) {
                    std::string outNew;
                    if (renameSdPath(fe.fullPath, newName, outNew)) {
                        m_sound.play(SfxId::Select);
                        refreshFileManager();
                        showToast("Renamed to " + newName, COL_EMERALD);
                    } else {
                        m_sound.play(SfxId::Warn);
                        showToast("Rename failed.", COL_CRIMSON);
                    }
                }
            }
            break;

        case TouchTarget::FmDelete:
            if (hit.index >= 0 && hit.index < static_cast<int>(m_fmEntries.size()) && m_fmEntries[hit.index].name != "..") {
                m_sysInPane = true;
                m_fmIdx = hit.index;
                const auto& fe = m_fmEntries[hit.index];
                m_fmDeletePath = fe.fullPath;
                openDataConfirm(4, 0, -1,
                                fe.isDir ? "Delete Folder?" : "Delete File?",
                                "Permanently delete \"" + fe.name + "\" from your microSD card? This cannot be undone.",
                                "✕  Delete");
            }
            break;

        case TouchTarget::FmNewFolder: {
            std::string folderName;
            std::string subPrompt = "Create folder inside " + m_fmPath;
            if (promptFileManagerText("New Folder", subPrompt.c_str(), "", folderName)) {
                if (createSdFolder(m_fmPath, folderName)) {
                    m_sound.play(SfxId::Select);
                    refreshFileManager();
                    showToast("Created folder: " + folderName, COL_EMERALD);
                } else {
                    m_sound.play(SfxId::Warn);
                    showToast("Could not create folder.", COL_CRIMSON);
                }
            }
            break;
        }

        case TouchTarget::FmPaste:
            if (!m_fmClipPath.empty()) {
                std::string err;
                bool ok = m_fmClipIsCut ? moveSdPath(m_fmClipPath, m_fmPath, err)
                                        : copySdPathRecursive(m_fmClipPath, m_fmPath, err);
                if (ok) {
                    m_sound.play(SfxId::Select);
                    showToast((m_fmClipIsCut ? "Moved " : "Copied ") + m_fmClipName + " here.", COL_EMERALD);
                    if (m_fmClipIsCut) { m_fmClipPath.clear(); m_fmClipName.clear(); }
                    refreshFileManager();
                } else {
                    m_sound.play(SfxId::Warn);
                    showToast(err.empty() ? "Paste failed" : err, COL_CRIMSON);
                }
            }
            break;

        case TouchTarget::FmRefresh:
            refreshFileManager();
            showToast("Directory refreshed.", COL_CYAN);
            break;

        case TouchTarget::FileViewerClose:
            closeFileViewer();
            m_sound.play(SfxId::Back);
            break;

        case TouchTarget::SystemCard:
            if (hit.index >= 0) {
                m_sysInPane = true;
                m_sysIdx = hit.index;
                // Double-tap guard on power actions in Console & Power category (idx 3..6)
                if (m_sysCategory == 5 && hit.index >= 3) {
                    if (m_powerConfirmIdx == hit.index && m_powerConfirmTimer > 0.0) {
                        m_powerConfirmIdx = -1;
                        m_powerConfirmTimer = 0.0;
                        triggerSystemCard(hit.index, running);
                    } else {
                        m_powerConfirmIdx = hit.index;
                        m_powerConfirmTimer = 3.0;
                        const char* names[] = {"Sleep Mode", "Reboot to Hekate", "Restart Switch", "Power Off"};
                        showToast(std::string("Tap again to confirm: ") + names[std::clamp(hit.index - 3, 0, 3)], COL_GOLD);
                    }
                } else {
                    m_powerConfirmIdx = -1;
                    triggerSystemCard(hit.index, running);
                }
            }
            break;

        case TouchTarget::DataConfirmAction:
            executeDataConfirmAction();
            break;

        case TouchTarget::DataConfirmCancel:
            m_dataConfirmOpen = false;
            break;

        case TouchTarget::DataConfirmBackdrop:
            break;

        case TouchTarget::ErrorModalDismiss:
            m_errorModalOpen = false;
            m_sound.play(SfxId::Back);
            break;

        case TouchTarget::ErrorModalBackdrop:
            break;

        case TouchTarget::UserPickerCard:
            if (m_userPickerOpen && hit.index >= 0 && hit.index < static_cast<int>(m_users.size())) {
                m_userPickerIdx = hit.index;
                confirmUserPickerLaunch(hit.index, m_rHeld, running);
            }
            break;

        case TouchTarget::UserPickerCancel:
            m_userPickerOpen = false;
            break;

        case TouchTarget::UserPickerBackdrop:
            break;

        case TouchTarget::CloseConfirmAction:
            m_closeConfirmOpen = false;
            if (m_runningTitleId != 0) {
                dispatchMenuCommand(MenuActionKind::TerminateGame, m_runningTitleId, running);
            }
            break;

        case TouchTarget::CloseConfirmCancel:
            m_closeConfirmOpen = false;
            break;

        case TouchTarget::CloseConfirmBackdrop:
            break;
    }
}

void MonolithCinemaUI::handleTouch(bool& running) {
    HidTouchScreenState state {};
    if (hidGetTouchScreenStates(&state, 1) == 0) return;

    if (state.count > 0) {
        int tx = static_cast<int>(state.touches[0].x);
        int ty = static_cast<int>(state.touches[0].y);
        m_autoCycleSec = 0.0;

        if (!m_touchDown) {
            m_touchDown = true;
            m_touchDragging = false;
            m_touchStartX = m_touchLastX = tx;
            m_touchStartY = m_touchLastY = ty;
            m_touchLanAccumY = 0.0f;

            // Determine scrollable shelf region for 1:1 finger dragging
            m_touchDragMode = 0;
            if (!m_fileViewerOpen && !m_errorModalOpen && !m_userPickerOpen && !m_closeConfirmOpen && !m_dataConfirmOpen) {
                if (m_page == PageId::Home) {
                    if (ty >= 330 && ty <= 488) m_touchDragMode = 1;      // Home Games shelf
                    else if (ty >= 520 && ty <= 645) m_touchDragMode = 2; // Home Homebrew shelf
                } else if (m_page == PageId::Games && ty >= 390 && ty <= 565) {
                    m_touchDragMode = 3;                                  // Games Library shelf
                } else if (m_page == PageId::Homebrew && ty >= 370 && ty <= 520) {
                    m_touchDragMode = 4;                                  // Homebrew Library shelf
                } else if (m_page == PageId::Install && tx >= 516 && ty >= 195) {
                    m_touchDragMode = 5;                                  // Install vertical list
                } else if (m_page == PageId::System && tx >= 310 && ty >= 170 &&
                           (m_sysCategory == 0 || m_sysCategory == 1 || m_sysCategory == 6 || m_sysCategory == 7)) {
                    m_touchDragMode = 6;                                  // Software / Save / Sysmodules / File Manager list
                }
            }
        } else {
            int dx = tx - m_touchLastX;
            int dy = ty - m_touchLastY;
            int totalMove = std::abs(tx - m_touchStartX) + std::abs(ty - m_touchStartY);

            if (!m_touchDragging && totalMove > 14 && m_touchDragMode != 0) {
                m_touchDragging = true;
            }

            if (m_touchDragging) {
                if (m_touchDragMode == 1) {
                    float maxScroll = std::max(0.0f, static_cast<float>(m_games.size()) * (232 + 16) - (SCREEN_W - 88));
                    m_gameScrollX = std::clamp(m_gameScrollX - static_cast<float>(dx), 0.0f, maxScroll);
                    m_manualGameScroll = true;
                } else if (m_touchDragMode == 2) {
                    float maxScroll = std::max(0.0f, static_cast<float>(m_homebrew.size()) * (192 + 14) - (SCREEN_W - 88));
                    m_hbScrollX = std::clamp(m_hbScrollX - static_cast<float>(dx), 0.0f, maxScroll);
                    m_manualHbScroll = true;
                } else if (m_touchDragMode == 3) {
                    float maxScroll = std::max(0.0f, static_cast<float>(m_games.size()) * (246 + 18) - (SCREEN_W - 88));
                    m_gamesPageScrollX = std::clamp(m_gamesPageScrollX - static_cast<float>(dx), 0.0f, maxScroll);
                    m_manualGamesPageScroll = true;
                } else if (m_touchDragMode == 4) {
                    float maxScroll = std::max(0.0f, static_cast<float>(m_homebrew.size()) * (224 + 16) - (SCREEN_W - 88));
                    m_hbScrollX = std::clamp(m_hbScrollX - static_cast<float>(dx), 0.0f, maxScroll);
                    m_manualHbScroll = true;
                } else if (m_touchDragMode == 5) {
                    m_touchLanAccumY += static_cast<float>(dy);
                    auto lanGames = getFilteredLanGames();
                    if (!lanGames.empty()) {
                        while (m_touchLanAccumY <= -56.0f) {
                            m_lanIdx = std::min(static_cast<int>(lanGames.size()) - 1, m_lanIdx + 1);
                            m_touchLanAccumY += 56.0f;
                        }
                        while (m_touchLanAccumY >= 56.0f) {
                            m_lanIdx = std::max(0, m_lanIdx - 1);
                            m_touchLanAccumY -= 56.0f;
                        }
                    }
                } else if (m_touchDragMode == 6) {
                    m_touchLanAccumY += static_cast<float>(dy);
                    int listMax = (m_sysCategory == 0) ? static_cast<int>(m_softwareStorage.size())
                                : (m_sysCategory == 1) ? static_cast<int>(getFilteredSaveEntries().size())
                                : (m_sysCategory == 6) ? static_cast<int>(m_sysmodules.size())
                                                       : static_cast<int>(m_fmEntries.size());
                    int& idxRef = (m_sysCategory == 0) ? m_sysSoftwareIdx
                                : (m_sysCategory == 1) ? m_sysSaveIdx
                                : (m_sysCategory == 6) ? m_sysModuleIdx : m_fmIdx;
                    if (listMax > 0) {
                        while (m_touchLanAccumY <= -56.0f) {
                            idxRef = std::min(listMax - 1, idxRef + 1);
                            m_touchLanAccumY += 56.0f;
                        }
                        while (m_touchLanAccumY >= 56.0f) {
                            idxRef = std::max(0, idxRef - 1);
                            m_touchLanAccumY -= 56.0f;
                        }
                    }
                }
            }

            m_touchLastX = tx;
            m_touchLastY = ty;
        }
    } else if (m_touchDown) {
        // Finger lifted: if it was a clean tap (not a scroll drag), hit-test top-most target!
        if (!m_touchDragging) {
            int tx = m_touchLastX;
            int ty = m_touchLastY;
            for (auto it = m_hitRects.rbegin(); it != m_hitRects.rend(); ++it) {
                const SDL_Rect& r = it->rect;
                if (tx >= r.x && tx < r.x + r.w && ty >= r.y && ty < r.y + r.h) {
                    executeTouchTap(*it, running);
                    break;
                }
            }
        }
        m_touchDown = false;
        m_touchDragging = false;
        m_touchDragMode = 0;
    }
}

void MonolithCinemaUI::updateAnimations(double dt) {
    if (m_toastTimer > 0.0) m_toastTimer = std::max(0.0, m_toastTimer - dt);
    if (m_powerConfirmTimer > 0.0) {
        m_powerConfirmTimer = std::max(0.0, m_powerConfirmTimer - dt);
        if (m_powerConfirmTimer == 0.0) m_powerConfirmIdx = -1;
    }

    // Smooth hero crossfade
    if (m_heroFade < 1.0f) {
        m_heroFade = std::min(1.0f, m_heroFade + static_cast<float>(dt * 2.8));
    }

    // Smooth horizontal shelf lerping (yields cleanly while user is touch-scrolling!)
    if (!m_manualGameScroll) {
        float targetGameX = static_cast<float>(std::max(0, m_gameIdx - 3) * (232 + 16));
        m_gameScrollX += (targetGameX - m_gameScrollX) * std::min(1.0f, static_cast<float>(dt * 12.0));
    }
    if (!m_manualGamesPageScroll) {
        float targetGP = static_cast<float>(std::max(0, m_gameIdx - 3) * (246 + 18));
        m_gamesPageScrollX += (targetGP - m_gamesPageScrollX) * std::min(1.0f, static_cast<float>(dt * 12.0));
    }
    if (!m_manualHbScroll) {
        int hbStride = (m_page == PageId::Homebrew) ? (224 + 16) : (192 + 14);
        float targetHbX = static_cast<float>(std::max(0, m_hbIdx - 4) * hbStride);
        m_hbScrollX += (targetHbX - m_hbScrollX) * std::min(1.0f, static_cast<float>(dt * 12.0));
    }

    // Keep Switch awake (no auto-sleep or screen dimming) while any install or FTP transfer is active!
    bool installBusy = m_installer.hasActiveOrQueuedJobs() || m_ftpServer.hasActiveTransfers();
    if (installBusy != m_installWakeLock) {
        m_installWakeLock = installBusy;
        appletSetAutoSleepDisabled(installBusy);
        appletSetMediaPlaybackState(installBusy);
        appletSetIdleTimeDetectionExtension(
            installBusy ? AppletIdleTimeDetectionExtension_Extended
                        : AppletIdleTimeDetectionExtension_None);
        if (installBusy) {
            appletReportUserIsActive();
            m_wakePingSec = 0.0;
        }
    } else if (m_installWakeLock) {
        m_wakePingSec += dt;
        if (m_wakePingSec >= 5.0) {
            m_wakePingSec = 0.0;
            appletReportUserIsActive();
        }
    }

    // Periodic system telemetry refresh
    m_sysPollSec += dt;
    if (m_sysPollSec >= 4.0) {
        m_sysPollSec = 0.0;
        m_sys = querySystemStatus();
    }

    // Apply newly downloaded game descriptions, genres, HD banners & box art live!
    auto metaUpdates = m_metaClient.consumeUpdates();
    if (!metaUpdates.empty()) {
        for (const auto& upd : metaUpdates) {
            for (auto& g : m_games) {
                if (g.titleIdHex != upd.titleIdHex) continue;
                if (!upd.description.empty()) {
                    g.description = upd.description;
                    g.hasRealMeta = true;
                }
                if (!upd.genre.empty()) g.genre = upd.genre;
                if (!upd.releaseYear.empty()) g.releaseYear = upd.releaseYear;
                if (upd.players > 0) g.players = upd.players;
                if (g.publisher.empty() && !upd.publisher.empty()) g.publisher = upd.publisher;

                bool artChanged = false;
                if (!upd.bannerPath.empty() && upd.bannerPath != g.customArtPath) {
                    g.customArtPath = upd.bannerPath;
                    artChanged = true;
                }
                if (!upd.boxArtPath.empty() && upd.boxArtPath != g.boxArtPath) {
                    g.boxArtPath = upd.boxArtPath;
                    artChanged = true;
                }
                if (artChanged) {
                    if (g.heroTex == m_curHeroTex) m_curHeroTex = nullptr;
                    if (g.heroTex == m_prevHeroTex) m_prevHeroTex = nullptr;
                    if (g.heroTex)   { SDL_DestroyTexture(g.heroTex);   g.heroTex = nullptr; }
                    if (g.cardTex)   { SDL_DestroyTexture(g.cardTex);   g.cardTex = nullptr; }
                    if (g.boxArtTex) { SDL_DestroyTexture(g.boxArtTex); g.boxArtTex = nullptr; }
                }
                break;
            }
        }
    }

    // Auto-refresh titles & PC update badges whenever a background install finishes
    if (m_installer.consumeTitlesChangedFlag()) {
        reloadInstalledGames();
        showToast("Install complete — ready to play!", COL_EMERALD);
    }

    // Smooth 30-second Hero showcase auto-cycle ONLY (never moves the game shelf selector!)
    if (!m_fileViewerOpen && !m_errorModalOpen && !m_userPickerOpen && !m_closeConfirmOpen && !m_dataConfirmOpen && m_runningTitleId == 0 &&
        (m_page == PageId::Home || m_page == PageId::Games) && !m_heroShowsHomebrew && m_games.size() > 1) {
        m_autoCycleSec += dt;
        if (m_autoCycleSec >= HERO_AUTO_CYCLE_SEC) {
            m_autoCycleSec = 0.0;
            m_heroGameIdx = (m_heroGameIdx + 1) % static_cast<int>(m_games.size());
        }
    }
}

void MonolithCinemaUI::runMainLoop() {
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    hidInitializeTouchScreen();

    auto prev = std::chrono::steady_clock::now();
    bool running = true;

    while (appletMainLoop() && running) {
        auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - prev).count();
        prev = now;

        handleInput(pad, running);
        handleTouch(running);
        updateAnimations(dt);
        render();
    }
}

} // namespace monolith
