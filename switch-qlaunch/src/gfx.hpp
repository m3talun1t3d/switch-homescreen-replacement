#pragma once

#include <SDL2/SDL.h>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace monolith {

class GfxEngine {
public:
    GfxEngine() = default;
    ~GfxEngine();

    void init(SDL_Renderer* renderer);
    void shutdown();

    // Anti-aliased SDF rounded rectangle / pill with optional crisp border & soft outer glow (cached on GPU)
    void drawRoundedBox(int x, int y, int w, int h, int radius,
                        SDL_Color fill,
                        SDL_Color border = {0, 0, 0, 0}, int borderW = 0,
                        SDL_Color glow = {0, 0, 0, 0}, int glowRadius = 0);

    // Draws ONLY an anti-aliased rounded focus ring + outer glow around a card/image
    void drawFocusHalo(int x, int y, int w, int h, int radius,
                       SDL_Color ringColor, int ringW,
                       SDL_Color glowColor, int glowRadius);

    // Draws a glowing status dot (emerald/cyan)
    void drawGlowDot(int cx, int cy, int radius, SDL_Color color);

    // Draws the pixel-perfect 3-layer Monolith Cinema Hero Scrim (1280x720)
    void drawHeroScrim();

    // Draws the embedded metallic launcher emblem with warm amber-gold glow
    void drawBrandLogo(int x, int y, int size);

    // Draws a crisp vector-rendered Settings gear icon
    void drawGearIcon(int cx, int cy, int size, SDL_Color color);

    // Builds a lush full-bleed ambient hero backdrop from a game's icon or custom 16:9 art
    SDL_Texture* createHeroBackdrop(SDL_Surface* iconSurf, SDL_Surface* customArtSurf, SDL_Color accent);

    // Builds an anti-aliased rounded 16:9 cinema game card with edge-to-edge cover art + bottom dark fade
    SDL_Texture* createRoundedGameCard(SDL_Surface* srcSurf, SDL_Color accent, int w, int h, int radius);

    // Builds a vivid, crisp rounded box art cover (no bottom dark fade) for Hero showcase
    SDL_Texture* createRoundedBoxArt(SDL_Surface* srcSurf, SDL_Color accent, int w, int h, int radius);

    // Builds a vibrant diagonal-gradient rounded Homebrew tile with frosted icon badge
    SDL_Texture* createHomebrewTile(SDL_Surface* iconSurf, SDL_Color baseColor, int w, int h, int radius);

    // Thread-safe CPU surface builders (safe to call from background worker thread; upload on main thread)
    static SDL_Surface* buildHeroBackdropSurface(SDL_Surface* iconSurf, SDL_Surface* customArtSurf, SDL_Color accent);
    static SDL_Surface* buildRoundedGameCardSurface(SDL_Surface* srcSurf, SDL_Color accent, int w, int h, int radius);
    static SDL_Surface* buildRoundedBoxArtSurface(SDL_Surface* srcSurf, SDL_Color accent, int w, int h, int radius);
    static SDL_Surface* loadCachedSurfaceZst(const std::string& path, uint64_t expectedSig);
    static void saveCachedSurfaceZst(const std::string& path, SDL_Surface* surf, uint64_t sig);

private:
    SDL_Renderer* m_renderer = nullptr;
    SDL_Texture* m_scrimTex = nullptr;
    SDL_Texture* m_logoTex = nullptr;
    std::unordered_map<uint64_t, SDL_Texture*> m_boxCache;
    std::unordered_map<uint64_t, SDL_Texture*> m_nineSliceCache;

    void buildHeroScrim();
    void buildBrandLogo();
    SDL_Texture* renderSdfBoxTexture(int w, int h, int radius,
                                     SDL_Color fill, SDL_Color border, int borderW,
                                     SDL_Color glow, int glowRadius, bool hollow);
    SDL_Texture* getOrCreateBox(int w, int h, int radius,
                                SDL_Color fill, SDL_Color border, int borderW,
                                SDL_Color glow, int glowRadius, bool hollow);
    void drawBoxSmart(int x, int y, int w, int h, int radius,
                      SDL_Color fill, SDL_Color border, int borderW,
                      SDL_Color glow, int glowRadius, bool hollow);
};

} // namespace monolith
