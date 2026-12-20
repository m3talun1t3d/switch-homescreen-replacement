#include "gfx.hpp"
#include "brand_logo_data.hpp"

#include <SDL2/SDL_image.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace monolith {

static inline float clamp01(float v) {
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

static inline float smoothstep(float e0, float e1, float x) {
    float t = clamp01((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

// Signed distance to a rounded box centered at origin with half-size (bx, by) and corner radius r
static inline float sdfRoundedBox(float px, float py, float bx, float by, float r) {
    float qx = std::fabs(px) - bx + r;
    float qy = std::fabs(py) - by + r;
    float ox = std::max(qx, 0.0f);
    float oy = std::max(qy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
}

static inline uint32_t packRGBA(Uint8 r, Uint8 g, Uint8 b, Uint8 a) {
    return (static_cast<uint32_t>(a) << 24) |
           (static_cast<uint32_t>(b) << 16) |
           (static_cast<uint32_t>(g) << 8)  |
           static_cast<uint32_t>(r);
}

static uint64_t hashBoxKey(int w, int h, int r, SDL_Color fill, SDL_Color border, int bw, SDL_Color glow, int gr, bool hollow) {
    uint64_t k = 1469598103934665603ULL;
    auto mix = [&](uint64_t v) { k ^= v; k *= 1099511628211ULL; };
    mix(static_cast<uint64_t>(w));
    mix(static_cast<uint64_t>(h));
    mix(static_cast<uint64_t>(r));
    mix(packRGBA(fill.r, fill.g, fill.b, fill.a));
    mix(packRGBA(border.r, border.g, border.b, border.a));
    mix(static_cast<uint64_t>(bw));
    mix(packRGBA(glow.r, glow.g, glow.b, glow.a));
    mix(static_cast<uint64_t>(gr));
    mix(hollow ? 1ULL : 0ULL);
    return k;
}

GfxEngine::~GfxEngine() {
    shutdown();
}

void GfxEngine::init(SDL_Renderer* renderer) {
    m_renderer = renderer;
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "2");
    buildHeroScrim();
    buildBrandLogo();
}

void GfxEngine::shutdown() {
    for (auto& kv : m_boxCache) {
        if (kv.second) SDL_DestroyTexture(kv.second);
    }
    m_boxCache.clear();
    if (m_scrimTex) { SDL_DestroyTexture(m_scrimTex); m_scrimTex = nullptr; }
    if (m_logoTex)  { SDL_DestroyTexture(m_logoTex);  m_logoTex = nullptr; }
}

void GfxEngine::buildHeroScrim() {
    // Render 320x180 smooth gradient texture (hardware-bilinearly upscaled to 1280x720 with zero banding!)
    const int W = 320, H = 180;
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, W, H, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!s) return;
    auto* px = static_cast<uint32_t*>(s->pixels);

    for (int y = 0; y < H; ++y) {
        float vy = static_cast<float>(y) / static_cast<float>(H - 1);

        // 1. Top header fade (matches CSS: 0.88 at 0%, 0.24 at 16%, 0 at 32%)
        float aTop = 0.0f;
        if (vy < 0.16f) aTop = 0.88f + (0.24f - 0.88f) * (vy / 0.16f);
        else if (vy < 0.32f) aTop = 0.24f * (1.0f - (vy - 0.16f) / 0.16f);

        // 3. Continuous vertical dissolve into solid #05070c (matches CSS stops exactly!)
        float aBot = 0.0f;
        if (vy < 0.24f)      aBot = 0.06f * (vy / 0.24f);
        else if (vy < 0.40f) aBot = 0.06f + (0.26f - 0.06f) * ((vy - 0.24f) / 0.16f);
        else if (vy < 0.54f) aBot = 0.26f + (0.60f - 0.26f) * ((vy - 0.40f) / 0.14f);
        else if (vy < 0.68f) aBot = 0.60f + (0.88f - 0.60f) * ((vy - 0.54f) / 0.14f);
        else if (vy < 0.81f) aBot = 0.88f + (1.00f - 0.88f) * ((vy - 0.68f) / 0.13f);
        else                 aBot = 1.00f;

        for (int x = 0; x < W; ++x) {
            float vx = static_cast<float>(x) / static_cast<float>(W - 1);

            // 2. Left typography shield (matches CSS: 0.96 at 0%, 0.80 at 42%, 0.20 at 75%, 0 at 100%)
            float aLeft = 0.0f;
            if (vx < 0.42f)      aLeft = 0.96f + (0.80f - 0.96f) * (vx / 0.42f);
            else if (vx < 0.75f) aLeft = 0.80f + (0.20f - 0.80f) * ((vx - 0.42f) / 0.33f);
            else                 aLeft = 0.20f * (1.0f - (vx - 0.75f) / 0.25f);

            // Porter-Duff source-over composition of the 3 dark #05070c scrim layers
            float alpha = 1.0f - (1.0f - aTop) * (1.0f - aLeft) * (1.0f - aBot);
            Uint8 aByte = static_cast<Uint8>(clamp01(alpha) * 255.0f + 0.5f);
            px[y * W + x] = packRGBA(5, 7, 12, aByte);
        }
    }

    m_scrimTex = SDL_CreateTextureFromSurface(m_renderer, s);
    if (m_scrimTex) SDL_SetTextureBlendMode(m_scrimTex, SDL_BLENDMODE_BLEND);
    SDL_FreeSurface(s);
}

void GfxEngine::buildBrandLogo() {
    SDL_RWops* rw = SDL_RWFromConstMem(BRAND_LOGO_PNG, static_cast<int>(BRAND_LOGO_PNG_SIZE));
    if (!rw) return;
    SDL_Surface* raw = IMG_Load_RW(rw, 1);
    if (!raw) return;

    // Fit cleanly into a 96x96 RGBA surface with warm amber-gold aura behind it
    const int S = 96;
    SDL_Surface* dst = SDL_CreateRGBSurfaceWithFormat(0, S, S, 32, SDL_PIXELFORMAT_ABGR8888);
    if (dst) {
        auto* dpx = static_cast<uint32_t*>(dst->pixels);
        float half = S * 0.5f;
        for (int y = 0; y < S; ++y) {
            for (int x = 0; x < S; ++x) {
                float dx = (x + 0.5f - half) / half;
                float dy = (y + 0.5f - half) / half;
                float dist = std::sqrt(dx * dx + dy * dy);
                float g = std::exp(-dist * dist * 3.4f) * 0.42f;
                dpx[y * S + x] = packRGBA(245, 158, 11, static_cast<Uint8>(clamp01(g) * 255.0f));
            }
        }
        // Preserve aspect ratio of logo_trans.png (crop transparent horizontal padding cleanly)
        SDL_Surface* conv = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_ABGR8888, 0);
        if (conv) {
            // Find tight non-transparent bounding box of the metallic emblem
            int minX = conv->w, minY = conv->h, maxX = 0, maxY = 0;
            auto* spx = static_cast<uint32_t*>(conv->pixels);
            for (int y = 0; y < conv->h; ++y) {
                for (int x = 0; x < conv->w; ++x) {
                    if ((spx[y * conv->w + x] >> 24) > 20) {
                        if (x < minX) minX = x;
                        if (x > maxX) maxX = x;
                        if (y < minY) minY = y;
                        if (y > maxY) maxY = y;
                    }
                }
            }
            SDL_Rect srcR {0, 0, conv->w, conv->h};
            if (maxX > minX && maxY > minY) {
                srcR = {minX, minY, maxX - minX + 1, maxY - minY + 1};
            }
            int pad = 10;
            int avail = S - pad * 2;
            float scale = std::min(static_cast<float>(avail) / srcR.w, static_cast<float>(avail) / srcR.h);
            int dw = static_cast<int>(srcR.w * scale);
            int dh = static_cast<int>(srcR.h * scale);
            SDL_Rect dstR {(S - dw) / 2, (S - dh) / 2, dw, dh};
            SDL_SetSurfaceBlendMode(conv, SDL_BLENDMODE_BLEND);
            SDL_BlitScaled(conv, &srcR, dst, &dstR);
            SDL_FreeSurface(conv);
        }
        m_logoTex = SDL_CreateTextureFromSurface(m_renderer, dst);
        if (m_logoTex) SDL_SetTextureBlendMode(m_logoTex, SDL_BLENDMODE_BLEND);
        SDL_FreeSurface(dst);
    }
    SDL_FreeSurface(raw);
}

SDL_Texture* GfxEngine::getOrCreateBox(int w, int h, int radius,
                                       SDL_Color fill, SDL_Color border, int borderW,
                                       SDL_Color glow, int glowRadius, bool hollow) {
    if (w <= 0 || h <= 0) return nullptr;
    uint64_t key = hashBoxKey(w, h, radius, fill, border, borderW, glow, glowRadius, hollow);
    auto it = m_boxCache.find(key);
    if (it != m_boxCache.end()) return it->second;

    if (m_boxCache.size() > 72) {
        for (auto& kv : m_boxCache) {
            if (kv.second) SDL_DestroyTexture(kv.second);
        }
        m_boxCache.clear();
    }

    int pad = std::max(0, glowRadius) + borderW + 2;
    int tw = w + pad * 2;
    int th = h + pad * 2;
    SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormat(0, tw, th, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!surf) return nullptr;

    auto* px = static_cast<uint32_t*>(surf->pixels);
    float bx = w * 0.5f;
    float by = h * 0.5f;
    float r  = std::min(static_cast<float>(radius), std::min(bx, by));
    float cx = tw * 0.5f;
    float cy = th * 0.5f;

    float fillAf   = fill.a / 255.0f;
    float borderAf = border.a / 255.0f;
    float glowAf   = glow.a / 255.0f;

    for (int y = 0; y < th; ++y) {
        float py = (y + 0.5f) - cy;
        for (int x = 0; x < tw; ++x) {
            float pxF = (x + 0.5f) - cx;
            float d = sdfRoundedBox(pxF, py, bx, by, r);

            float outR = 0.0f, outG = 0.0f, outB = 0.0f, outA = 0.0f;

            // 1. Soft outer glow (outside box)
            if (glowRadius > 0 && glowAf > 0.0f && d > -1.0f) {
                float t = clamp01(1.0f - std::max(0.0f, d) / static_cast<float>(glowRadius));
                float ga = t * t * glowAf;
                if (hollow && d < 0.0f) ga *= smoothstep(-1.0f, 0.0f, d);
                outR = glow.r; outG = glow.g; outB = glow.b; outA = ga;
            }

            // 2. Solid rounded fill (inside box)
            if (!hollow && fillAf > 0.0f && d < 1.0f) {
                float fa = smoothstep(0.75f, -0.75f, d) * fillAf;
                float inv = 1.0f - fa;
                float newA = fa + outA * inv;
                if (newA > 0.0001f) {
                    outR = (fill.r * fa + outR * outA * inv) / newA;
                    outG = (fill.g * fa + outG * outA * inv) / newA;
                    outB = (fill.b * fa + outB * outA * inv) / newA;
                    outA = newA;
                }
            }

            // 3. Crisp anti-aliased rounded border
            if (borderW > 0 && borderAf > 0.0f) {
                float outerEdge = static_cast<float>(borderW) * 0.5f;
                float innerEdge = -static_cast<float>(borderW) * 0.5f;
                if (hollow) {
                    // For focus halos around cards, grow outward so we never cover card art
                    outerEdge = static_cast<float>(borderW);
                    innerEdge = -0.5f;
                }
                float ba = smoothstep(outerEdge + 0.75f, outerEdge - 0.5f, d) *
                           smoothstep(innerEdge - 0.75f, innerEdge + 0.5f, d) * borderAf;
                if (ba > 0.001f) {
                    float inv = 1.0f - ba;
                    float newA = ba + outA * inv;
                    if (newA > 0.0001f) {
                        outR = (border.r * ba + outR * outA * inv) / newA;
                        outG = (border.g * ba + outG * outA * inv) / newA;
                        outB = (border.b * ba + outB * outA * inv) / newA;
                        outA = newA;
                    }
                }
            }

            px[y * tw + x] = packRGBA(
                static_cast<Uint8>(clamp01(outR / 255.0f) * 255.0f),
                static_cast<Uint8>(clamp01(outG / 255.0f) * 255.0f),
                static_cast<Uint8>(clamp01(outB / 255.0f) * 255.0f),
                static_cast<Uint8>(clamp01(outA) * 255.0f)
            );
        }
    }

    SDL_Texture* tex = SDL_CreateTextureFromSurface(m_renderer, surf);
    if (tex) SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    SDL_FreeSurface(surf);

    // Keep SDF box cache bounded so animated widths never grow VRAM unbounded
    if (m_boxCache.size() >= 256) {
        for (auto& kv : m_boxCache) {
            if (kv.second) SDL_DestroyTexture(kv.second);
        }
        m_boxCache.clear();
    }
    m_boxCache[key] = tex;
    return tex;
}

void GfxEngine::drawRoundedBox(int x, int y, int w, int h, int radius,
                               SDL_Color fill, SDL_Color border, int borderW,
                               SDL_Color glow, int glowRadius) {
    if (w <= 0 || h <= 0) return;
    // Fast-path: tiny/flat progress bars and full-width solid bars skip SDF generation & texture cache
    if (radius <= 2 && borderW == 0 && glowRadius == 0) {
        SDL_SetRenderDrawColor(m_renderer, fill.r, fill.g, fill.b, fill.a);
        SDL_Rect r {x, y, w, h};
        SDL_RenderFillRect(m_renderer, &r);
        return;
    }
    SDL_Texture* tex = getOrCreateBox(w, h, radius, fill, border, borderW, glow, glowRadius, false);
    if (!tex) return;
    int pad = std::max(0, glowRadius) + borderW + 2;
    SDL_Rect dst {x - pad, y - pad, w + pad * 2, h + pad * 2};
    SDL_RenderCopy(m_renderer, tex, nullptr, &dst);
}

void GfxEngine::drawFocusHalo(int x, int y, int w, int h, int radius,
                              SDL_Color ringColor, int ringW,
                              SDL_Color glowColor, int glowRadius) {
    SDL_Texture* tex = getOrCreateBox(w, h, radius, {0,0,0,0}, ringColor, ringW, glowColor, glowRadius, true);
    if (!tex) return;
    int pad = std::max(0, glowRadius) + ringW + 2;
    SDL_Rect dst {x - pad, y - pad, w + pad * 2, h + pad * 2};
    SDL_RenderCopy(m_renderer, tex, nullptr, &dst);
}

void GfxEngine::drawGlowDot(int cx, int cy, int radius, SDL_Color color) {
    drawRoundedBox(cx - radius, cy - radius, radius * 2, radius * 2, radius,
                   color, {0,0,0,0}, 0, {color.r, color.g, color.b, 180}, radius + 5);
}

void GfxEngine::drawHeroScrim() {
    if (!m_scrimTex) return;
    SDL_Rect full {0, 0, 1280, 720};
    SDL_RenderCopy(m_renderer, m_scrimTex, nullptr, &full);
}

void GfxEngine::drawBrandLogo(int x, int y, int size) {
    if (!m_logoTex) return;
    SDL_Rect dst {x, y, size, size};
    SDL_RenderCopy(m_renderer, m_logoTex, nullptr, &dst);
}

void GfxEngine::drawGearIcon(int cx, int cy, int size, SDL_Color color) {
    // Crisp gear drawn with cached ring + 8 teeth
    int rOuter = size / 3;
    int rInner = size / 6;
    drawFocusHalo(cx - rOuter, cy - rOuter, rOuter * 2, rOuter * 2, rOuter, color, 2, {0,0,0,0}, 0);
    drawRoundedBox(cx - rInner, cy - rInner, rInner * 2, rInner * 2, rInner, {0,0,0,0}, color, 2);
    for (int i = 0; i < 8; ++i) {
        float ang = static_cast<float>(i) * 3.14159265f / 4.0f;
        int tx = cx + static_cast<int>(std::cos(ang) * (rOuter + 2));
        int ty = cy + static_cast<int>(std::sin(ang) * (rOuter + 2));
        drawRoundedBox(tx - 2, ty - 2, 4, 4, 2, color);
    }
}

// Fast 2-pass separable box blur on small ABGR8888 surface for silky full-bleed ambient hero backdrops
static void boxBlurRGBA(uint32_t* px, int w, int h, int rad) {
    std::vector<uint32_t> tmp(static_cast<size_t>(w * h));
    for (int pass = 0; pass < 2; ++pass) {
        // Horizontal
        for (int y = 0; y < h; ++y) {
            int sr = 0, sg = 0, sb = 0, cnt = 0;
            for (int x = -rad; x <= rad; ++x) {
                int cx = std::clamp(x, 0, w - 1);
                uint32_t c = px[y * w + cx];
                sr += c & 0xFF; sg += (c >> 8) & 0xFF; sb += (c >> 16) & 0xFF; cnt++;
            }
            for (int x = 0; x < w; ++x) {
                tmp[y * w + x] = packRGBA(sr / cnt, sg / cnt, sb / cnt, 255);
                int xOut = std::clamp(x - rad, 0, w - 1);
                int xIn  = std::clamp(x + rad + 1, 0, w - 1);
                uint32_t cOut = px[y * w + xOut];
                uint32_t cIn  = px[y * w + xIn];
                sr += (cIn & 0xFF) - (cOut & 0xFF);
                sg += ((cIn >> 8) & 0xFF) - ((cOut >> 8) & 0xFF);
                sb += ((cIn >> 16) & 0xFF) - ((cOut >> 16) & 0xFF);
            }
        }
        // Vertical
        for (int x = 0; x < w; ++x) {
            int sr = 0, sg = 0, sb = 0, cnt = 0;
            for (int y = -rad; y <= rad; ++y) {
                int cy = std::clamp(y, 0, h - 1);
                uint32_t c = tmp[cy * w + x];
                sr += c & 0xFF; sg += (c >> 8) & 0xFF; sb += (c >> 16) & 0xFF; cnt++;
            }
            for (int y = 0; y < h; ++y) {
                px[y * w + x] = packRGBA(sr / cnt, sg / cnt, sb / cnt, 255);
                int yOut = std::clamp(y - rad, 0, h - 1);
                int yIn  = std::clamp(y + rad + 1, 0, h - 1);
                uint32_t cOut = tmp[yOut * w + x];
                uint32_t cIn  = tmp[yIn * w + x];
                sr += (cIn & 0xFF) - (cOut & 0xFF);
                sg += ((cIn >> 8) & 0xFF) - ((cOut >> 8) & 0xFF);
                sb += ((cIn >> 16) & 0xFF) - ((cOut >> 16) & 0xFF);
            }
        }
    }
}

SDL_Texture* GfxEngine::createHeroBackdrop(SDL_Surface* iconSurf, SDL_Surface* customArtSurf, SDL_Color accent) {
    if (customArtSurf) {
        // Aspect-fill widescreen HD banner cleanly into 1280x720 so it never stretches or wastes VRAM
        const int W = 1280, H = 720;
        SDL_Surface* conv = SDL_ConvertSurfaceFormat(customArtSurf, SDL_PIXELFORMAT_ABGR8888, 0);
        if (!conv) return SDL_CreateTextureFromSurface(m_renderer, customArtSurf);
        if (conv->w == W && conv->h == H) {
            SDL_Texture* tex = SDL_CreateTextureFromSurface(m_renderer, conv);
            SDL_FreeSurface(conv);
            return tex;
        }
        SDL_Surface* dst = SDL_CreateRGBSurfaceWithFormat(0, W, H, 32, SDL_PIXELFORMAT_ABGR8888);
        if (!dst) {
            SDL_Texture* tex = SDL_CreateTextureFromSurface(m_renderer, conv);
            SDL_FreeSurface(conv);
            return tex;
        }
        float srcAspect = static_cast<float>(conv->w) / static_cast<float>(conv->h);
        float dstAspect = static_cast<float>(W) / static_cast<float>(H);
        SDL_Rect crop {0, 0, conv->w, conv->h};
        if (srcAspect < dstAspect) {
            crop.h = static_cast<int>(conv->w / dstAspect);
            crop.y = std::max(0, (conv->h - crop.h) / 3);
        } else if (srcAspect > dstAspect) {
            crop.w = static_cast<int>(conv->h * dstAspect);
            crop.x = std::max(0, (conv->w - crop.w) / 2);
        }
        SDL_BlitScaled(conv, &crop, dst, nullptr);
        SDL_Texture* tex = SDL_CreateTextureFromSurface(m_renderer, dst);
        SDL_FreeSurface(dst);
        SDL_FreeSurface(conv);
        return tex;
    }

    // Build lush 640x360 blurred ambient full-bleed backdrop + crisp right-feathered key art showcase
    const int W = 640, H = 360;
    SDL_Surface* canvas = SDL_CreateRGBSurfaceWithFormat(0, W, H, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!canvas) return nullptr;
    auto* px = static_cast<uint32_t*>(canvas->pixels);

    if (iconSurf) {
        SDL_Surface* conv = SDL_ConvertSurfaceFormat(iconSurf, SDL_PIXELFORMAT_ABGR8888, 0);
        if (conv) {
            // 1. Scale icon to cover entire 16:9 canvas and heavily blur it into a cinematic ambient color wash
            SDL_Rect srcCover {0, conv->h / 6, conv->w, conv->h * 2 / 3};
            SDL_BlitScaled(conv, &srcCover, canvas, nullptr);
            boxBlurRGBA(px, W, H, 12);

            // Boost vibrancy subtly so dark backdrops stay rich and cinema-grade
            for (int i = 0; i < W * H; ++i) {
                uint32_t c = px[i];
                int r = std::min(255, static_cast<int>((c & 0xFF) * 1.12f));
                int g = std::min(255, static_cast<int>(((c >> 8) & 0xFF) * 1.12f));
                int b = std::min(255, static_cast<int>(((c >> 16) & 0xFF) * 1.12f));
                px[i] = packRGBA(r, g, b, 255);
            }

            // 2. Softly feather the crisp high-res game key art into the upper-right hero showcase zone
            const int artSize = 270;
            SDL_Surface* sharp = SDL_CreateRGBSurfaceWithFormat(0, artSize, artSize, 32, SDL_PIXELFORMAT_ABGR8888);
            if (sharp) {
                SDL_BlitScaled(conv, nullptr, sharp, nullptr);
                auto* spx = static_cast<uint32_t*>(sharp->pixels);
                int ox = W - artSize - 18;
                int oy = 12;
                float half = artSize * 0.5f;
                for (int y = 0; y < artSize; ++y) {
                    int dy = oy + y;
                    if (dy < 0 || dy >= H) continue;
                    for (int x = 0; x < artSize; ++x) {
                        int dx = ox + x;
                        if (dx < 0 || dx >= W) continue;
                        // Smooth radial + edge feather so artwork melts into the ambient backdrop seamlessly
                        float nx = (x - half) / half;
                        float ny = (y - half) / half;
                        float dist = std::sqrt(nx * nx + ny * ny);
                        float mask = smoothstep(1.02f, 0.55f, dist);
                        float leftFade = smoothstep(0.0f, 0.35f, static_cast<float>(x) / artSize);
                        float a = mask * leftFade * 0.92f;
                        uint32_t bg = px[dy * W + dx];
                        uint32_t fg = spx[y * artSize + x];
                        int r = static_cast<int>((fg & 0xFF) * a + (bg & 0xFF) * (1.0f - a));
                        int g = static_cast<int>(((fg >> 8) & 0xFF) * a + ((bg >> 8) & 0xFF) * (1.0f - a));
                        int b = static_cast<int>(((fg >> 16) & 0xFF) * a + ((bg >> 16) & 0xFF) * (1.0f - a));
                        px[dy * W + dx] = packRGBA(r, g, b, 255);
                    }
                }
                SDL_FreeSurface(sharp);
            }
            SDL_FreeSurface(conv);
        }
    } else {
        // Rich atmospheric radial gradient fallback using title accent
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                float dx = (x - W * 0.72f) / (W * 0.55f);
                float dy = (y - H * 0.30f) / (H * 0.65f);
                float g = std::exp(-(dx * dx + dy * dy) * 1.4f);
                Uint8 r = static_cast<Uint8>(std::min(255.0f, 8.0f + accent.r * g * 0.55f));
                Uint8 gr = static_cast<Uint8>(std::min(255.0f, 12.0f + accent.g * g * 0.55f));
                Uint8 b = static_cast<Uint8>(std::min(255.0f, 22.0f + accent.b * g * 0.55f));
                px[y * W + x] = packRGBA(r, gr, b, 255);
            }
        }
    }

    SDL_Texture* tex = SDL_CreateTextureFromSurface(m_renderer, canvas);
    SDL_FreeSurface(canvas);
    return tex;
}

SDL_Texture* GfxEngine::createRoundedGameCard(SDL_Surface* srcSurf, SDL_Color accent, int w, int h, int radius) {
    SDL_Surface* card = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!card) return nullptr;
    auto* px = static_cast<uint32_t*>(card->pixels);

    if (srcSurf) {
        SDL_Surface* conv = SDL_ConvertSurfaceFormat(srcSurf, SDL_PIXELFORMAT_ABGR8888, 0);
        if (conv) {
            // Aspect-fill (object-fit: cover) centered slightly above middle so game title/art pops!
            float srcAspect = static_cast<float>(conv->w) / static_cast<float>(conv->h);
            float dstAspect = static_cast<float>(w) / static_cast<float>(h);
            SDL_Rect crop {0, 0, conv->w, conv->h};
            if (srcAspect < dstAspect) {
                crop.h = static_cast<int>(conv->w / dstAspect);
                crop.y = std::max(0, (conv->h - crop.h) / 3);
            } else {
                crop.w = static_cast<int>(conv->h * dstAspect);
                crop.x = std::max(0, (conv->w - crop.w) / 2);
            }
            SDL_BlitScaled(conv, &crop, card, nullptr);
            SDL_FreeSurface(conv);
        }
    } else {
        for (int y = 0; y < h; ++y) {
            float t = static_cast<float>(y) / h;
            Uint8 r = static_cast<Uint8>(accent.r * (0.45f - t * 0.3f));
            Uint8 g = static_cast<Uint8>(accent.g * (0.45f - t * 0.3f));
            Uint8 b = static_cast<Uint8>(accent.b * (0.45f - t * 0.3f));
            for (int x = 0; x < w; ++x) px[y * w + x] = packRGBA(r, g, b, 255);
        }
    }

    // Apply smooth bottom Cinema dark-fade gradient + subtle glass border + anti-aliased rounded corners
    float bx = w * 0.5f, by = h * 0.5f;
    float rF = static_cast<float>(radius);
    for (int y = 0; y < h; ++y) {
        float vy = static_cast<float>(y) / static_cast<float>(h - 1);
        float shade = (vy < 0.25f) ? 0.08f : (0.08f + 0.88f * smoothstep(0.25f, 1.0f, vy));
        float py = (y + 0.5f) - by;
        for (int x = 0; x < w; ++x) {
            float pxF = (x + 0.5f) - bx;
            float d = sdfRoundedBox(pxF, py, bx, by, rF);
            float mask = smoothstep(0.65f, -0.65f, d);
            if (mask <= 0.001f) {
                px[y * w + x] = 0;
                continue;
            }
            uint32_t c = px[y * w + x];
            float cr = (c & 0xFF) * (1.0f - shade) + 5.0f * shade;
            float cg = ((c >> 8) & 0xFF) * (1.0f - shade) + 7.0f * shade;
            float cb = ((c >> 16) & 0xFF) * (1.0f - shade) + 12.0f * shade;

            // Subtle 1px inner glass highlight border
            float borderMix = smoothstep(-2.0f, -0.8f, d) * 0.16f;
            cr = cr * (1.0f - borderMix) + 255.0f * borderMix;
            cg = cg * (1.0f - borderMix) + 255.0f * borderMix;
            cb = cb * (1.0f - borderMix) + 255.0f * borderMix;

            px[y * w + x] = packRGBA(
                static_cast<Uint8>(clamp01(cr / 255.0f) * 255.0f),
                static_cast<Uint8>(clamp01(cg / 255.0f) * 255.0f),
                static_cast<Uint8>(clamp01(cb / 255.0f) * 255.0f),
                static_cast<Uint8>(mask * 255.0f)
            );
        }
    }

    SDL_Texture* tex = SDL_CreateTextureFromSurface(m_renderer, card);
    if (tex) SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    SDL_FreeSurface(card);
    return tex;
}

SDL_Texture* GfxEngine::createRoundedBoxArt(SDL_Surface* srcSurf, SDL_Color accent, int w, int h, int radius) {
    SDL_Surface* box = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!box) return nullptr;
    auto* px = static_cast<uint32_t*>(box->pixels);

    if (srcSurf) {
        SDL_Surface* conv = SDL_ConvertSurfaceFormat(srcSurf, SDL_PIXELFORMAT_ABGR8888, 0);
        if (conv) {
            float srcAspect = static_cast<float>(conv->w) / static_cast<float>(conv->h);
            float dstAspect = static_cast<float>(w) / static_cast<float>(h);
            SDL_Rect crop {0, 0, conv->w, conv->h};
            if (srcAspect < dstAspect) {
                crop.h = static_cast<int>(conv->w / dstAspect);
                crop.y = std::max(0, (conv->h - crop.h) / 2);
            } else if (srcAspect > dstAspect) {
                crop.w = static_cast<int>(conv->h * dstAspect);
                crop.x = std::max(0, (conv->w - crop.w) / 2);
            }
            SDL_BlitScaled(conv, &crop, box, nullptr);
            SDL_FreeSurface(conv);
        }
    } else {
        for (int y = 0; y < h; ++y) {
            float t = static_cast<float>(y) / h;
            Uint8 r = static_cast<Uint8>(accent.r * (0.45f - t * 0.25f));
            Uint8 g = static_cast<Uint8>(accent.g * (0.45f - t * 0.25f));
            Uint8 b = static_cast<Uint8>(accent.b * (0.45f - t * 0.25f));
            for (int x = 0; x < w; ++x) px[y * w + x] = packRGBA(r, g, b, 255);
        }
    }

    float bx = w * 0.5f, by = h * 0.5f, rF = static_cast<float>(radius);
    for (int y = 0; y < h; ++y) {
        float py = (y + 0.5f) - by;
        for (int x = 0; x < w; ++x) {
            float pxF = (x + 0.5f) - bx;
            float d = sdfRoundedBox(pxF, py, bx, by, rF);
            float mask = smoothstep(0.65f, -0.65f, d);
            if (mask <= 0.001f) { px[y * w + x] = 0; continue; }
            uint32_t c = px[y * w + x];
            float cr = c & 0xFF, cg = (c >> 8) & 0xFF, cb = (c >> 16) & 0xFF;
            // Subtle crisp 1.5px glass rim around cover art
            float rim = smoothstep(-2.2f, -0.7f, d) * 0.26f;
            cr = cr * (1.0f - rim) + 255.0f * rim;
            cg = cg * (1.0f - rim) + 255.0f * rim;
            cb = cb * (1.0f - rim) + 255.0f * rim;
            px[y * w + x] = packRGBA(
                static_cast<Uint8>(clamp01(cr / 255.0f) * 255.0f),
                static_cast<Uint8>(clamp01(cg / 255.0f) * 255.0f),
                static_cast<Uint8>(clamp01(cb / 255.0f) * 255.0f),
                static_cast<Uint8>(mask * 255.0f)
            );
        }
    }

    SDL_Texture* tex = SDL_CreateTextureFromSurface(m_renderer, box);
    if (tex) SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    SDL_FreeSurface(box);
    return tex;
}

SDL_Texture* GfxEngine::createHomebrewTile(SDL_Surface* iconSurf, SDL_Color baseColor, int w, int h, int radius) {
    SDL_Surface* tile = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!tile) return nullptr;
    auto* px = static_cast<uint32_t*>(tile->pixels);

    float bx = w * 0.5f, by = h * 0.5f, rF = static_cast<float>(radius);

    // Diagonal rich developer gradient + soft top-right light orb (identical to monolith-cinema.html!)
    for (int y = 0; y < h; ++y) {
        float vy = static_cast<float>(y) / h;
        for (int x = 0; x < w; ++x) {
            float vx = static_cast<float>(x) / w;
            float t = clamp01(vx * 0.55f + vy * 0.65f);
            float cr = baseColor.r * (1.0f - t) + 7.0f * t;
            float cg = baseColor.g * (1.0f - t) + 10.0f * t;
            float cb = baseColor.b * (1.0f - t) + 18.0f * t;

            // Subtle orb glow in upper-right
            float ox = (x - w * 0.84f) / 48.0f;
            float oy = (y - h * 0.22f) / 48.0f;
            float orb = clamp01(1.0f - (ox * ox + oy * oy)) * 0.14f;
            cr = std::min(255.0f, cr + 255.0f * orb);
            cg = std::min(255.0f, cg + 255.0f * orb);
            cb = std::min(255.0f, cb + 255.0f * orb);

            px[y * w + x] = packRGBA(static_cast<Uint8>(cr), static_cast<Uint8>(cg), static_cast<Uint8>(cb), 255);
        }
    }

    // Blit real .nro icon inside a frosted rounded icon badge on the left
    if (iconSurf) {
        SDL_Surface* conv = SDL_ConvertSurfaceFormat(iconSurf, SDL_PIXELFORMAT_ABGR8888, 0);
        if (conv) {
            int icSize = h - 24;
            if (icSize > 52) icSize = 52;
            SDL_Rect dstR {14, 12, icSize, icSize};
            SDL_SetSurfaceBlendMode(conv, SDL_BLENDMODE_BLEND);
            SDL_BlitScaled(conv, nullptr, tile, &dstR);
            SDL_FreeSurface(conv);
        }
    }

    // Clip to anti-aliased rounded corners + subtle 1px glass border
    for (int y = 0; y < h; ++y) {
        float py = (y + 0.5f) - by;
        for (int x = 0; x < w; ++x) {
            float pxF = (x + 0.5f) - bx;
            float d = sdfRoundedBox(pxF, py, bx, by, rF);
            float mask = smoothstep(0.65f, -0.65f, d);
            if (mask <= 0.001f) { px[y * w + x] = 0; continue; }
            uint32_t c = px[y * w + x];
            float cr = c & 0xFF, cg = (c >> 8) & 0xFF, cb = (c >> 16) & 0xFF;
            float bm = smoothstep(-2.0f, -0.8f, d) * 0.16f;
            cr = cr * (1.0f - bm) + 255.0f * bm;
            cg = cg * (1.0f - bm) + 255.0f * bm;
            cb = cb * (1.0f - bm) + 255.0f * bm;
            px[y * w + x] = packRGBA(static_cast<Uint8>(cr), static_cast<Uint8>(cg), static_cast<Uint8>(cb), static_cast<Uint8>(mask * 255.0f));
        }
    }

    SDL_Texture* tex = SDL_CreateTextureFromSurface(m_renderer, tile);
    if (tex) SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    SDL_FreeSurface(tile);
    return tex;
}

} // namespace monolith
