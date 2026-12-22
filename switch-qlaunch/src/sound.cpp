#include "sound.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace monolith {

namespace {

constexpr int SAMPLE_RATE = 48000;
constexpr double TWO_PI = 6.28318530717958647692;

inline int16_t clampS16(float v) {
    v = std::clamp(v, -1.0f, 1.0f);
    return static_cast<int16_t>(v * 32767.0f);
}

// Smooth cosine fade-in / exponential decay envelope
inline double envAttackDecay(double t, double attackSec, double decayRate, double duration) {
    if (t < 0.0 || t >= duration) return 0.0;
    double env = std::exp(-t * decayRate);
    if (t < attackSec && attackSec > 0.0) {
        env *= 0.5 * (1.0 - std::cos((t / attackSec) * 3.141592653589793));
    }
    double tail = duration - t;
    if (tail < 0.006) {
        env *= (tail / 0.006);
    }
    return env;
}

} // namespace

SoundEngine::~SoundEngine() {
    shutdown();
}

bool SoundEngine::init(bool sfxEnabled, bool bgmEnabled) {
    m_sfxEnabled = sfxEnabled;
    m_bgmEnabled = bgmEnabled;
    m_bgmGainTarget = bgmEnabled ? 1.0f : 0.0f;
    m_bgmGainCur = 0.0f;

    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        return false;
    }

    synthesizeBuiltInSfx();
    synthesizeBuiltInAmbience();

    // Optional user overrides in sdmc:/monolith/sfx/*.wav (automatically converted to 48kHz stereo S16)
    static const char* sfxFiles[static_cast<int>(SfxId::Count)] = {
        "sdmc:/monolith/sfx/move.wav",
        "sdmc:/monolith/sfx/tab.wav",
        "sdmc:/monolith/sfx/select.wav",
        "sdmc:/monolith/sfx/back.wav",
        "sdmc:/monolith/sfx/launch.wav",
        "sdmc:/monolith/sfx/favorite.wav",
        "sdmc:/monolith/sfx/warn.wav"
    };
    for (int i = 0; i < static_cast<int>(SfxId::Count); ++i) {
        std::vector<int16_t> custom;
        if (loadCustomWav(sfxFiles[i], custom)) {
            m_sfx[i] = std::move(custom);
        }
    }
    {
        std::vector<int16_t> customBgm;
        if (loadCustomWav("sdmc:/monolith/sfx/bgm.wav", customBgm)) {
            m_bgm = std::move(customBgm);
        }
    }

    SDL_AudioSpec want {}, have {};
    want.freq     = SAMPLE_RATE;
    want.format   = AUDIO_S16SYS;
    want.channels = 2;
    want.samples  = 1024;
    want.callback = &SoundEngine::audioCallback;
    want.userdata = this;

    m_devId = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (m_devId == 0) {
        return false;
    }

    SDL_PauseAudioDevice(m_devId, 0);
    return true;
}

void SoundEngine::shutdown() {
    if (m_devId != 0) {
        SDL_PauseAudioDevice(m_devId, 1);
        SDL_CloseAudioDevice(m_devId);
        m_devId = 0;
    }
    for (auto& v : m_voices) v = {};
    for (auto& s : m_sfx) s.clear();
    m_bgm.clear();
    if (SDL_WasInit(SDL_INIT_AUDIO)) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
}

void SoundEngine::setSfxEnabled(bool enabled) {
    if (m_devId != 0) SDL_LockAudioDevice(m_devId);
    m_sfxEnabled = enabled;
    if (m_devId != 0) SDL_UnlockAudioDevice(m_devId);
}

void SoundEngine::setBgmEnabled(bool enabled) {
    if (m_devId != 0) SDL_LockAudioDevice(m_devId);
    m_bgmEnabled = enabled;
    m_bgmGainTarget = enabled ? 1.0f : 0.0f;
    if (m_devId != 0) SDL_UnlockAudioDevice(m_devId);
}

void SoundEngine::play(SfxId id, float volume) {
    if (m_devId == 0 || !m_sfxEnabled) return;
    int idx = static_cast<int>(id);
    if (idx < 0 || idx >= static_cast<int>(SfxId::Count)) return;
    const auto& buf = m_sfx[idx];
    if (buf.size() < 2) return;

    SDL_LockAudioDevice(m_devId);
    int slot = -1;
    size_t maxProgress = 0;
    int oldestSlot = 0;
    for (int i = 0; i < MAX_VOICES; ++i) {
        if (!m_voices[i].active) {
            slot = i;
            break;
        }
        if (m_voices[i].posFrame >= maxProgress) {
            maxProgress = m_voices[i].posFrame;
            oldestSlot = i;
        }
    }
    if (slot < 0) slot = oldestSlot;

    m_voices[slot].samples     = buf.data();
    m_voices[slot].totalFrames = buf.size() / 2;
    m_voices[slot].posFrame    = 0;
    m_voices[slot].gain        = std::clamp(volume, 0.0f, 1.5f);
    m_voices[slot].active      = true;
    SDL_UnlockAudioDevice(m_devId);
}

void SoundEngine::audioCallback(void* userdata, Uint8* stream, int len) {
    auto* self = static_cast<SoundEngine*>(userdata);
    if (!self || len <= 0) return;
    auto* out = reinterpret_cast<int16_t*>(stream);
    size_t frames = static_cast<size_t>(len) / (sizeof(int16_t) * 2);
    self->mixAudio(out, frames);
}

void SoundEngine::mixAudio(int16_t* out, size_t frames) {
    const size_t bgmTotalFrames = m_bgm.size() / 2;
    const float fadeStep = 1.0f / (SAMPLE_RATE * 0.45f); // 450 ms smooth ambience fade

    for (size_t f = 0; f < frames; ++f) {
        float mixL = 0.0f;
        float mixR = 0.0f;

        // Smooth ambient gain ramping
        if (m_bgmGainCur < m_bgmGainTarget) {
            m_bgmGainCur = std::min(m_bgmGainTarget, m_bgmGainCur + fadeStep);
        } else if (m_bgmGainCur > m_bgmGainTarget) {
            m_bgmGainCur = std::max(m_bgmGainTarget, m_bgmGainCur - fadeStep);
        }

        if (bgmTotalFrames > 0 && m_bgmGainCur > 0.0005f) {
            size_t bi = m_bgmPosFrame * 2;
            mixL += (static_cast<float>(m_bgm[bi])     / 32768.0f) * m_bgmGainCur;
            mixR += (static_cast<float>(m_bgm[bi + 1]) / 32768.0f) * m_bgmGainCur;
            m_bgmPosFrame++;
            if (m_bgmPosFrame >= bgmTotalFrames) m_bgmPosFrame = 0;
        }

        for (int v = 0; v < MAX_VOICES; ++v) {
            auto& voice = m_voices[v];
            if (!voice.active) continue;
            if (voice.posFrame >= voice.totalFrames) {
                voice.active = false;
                continue;
            }
            size_t vi = voice.posFrame * 2;
            mixL += (static_cast<float>(voice.samples[vi])     / 32768.0f) * voice.gain;
            mixR += (static_cast<float>(voice.samples[vi + 1]) / 32768.0f) * voice.gain;
            voice.posFrame++;
            if (voice.posFrame >= voice.totalFrames) {
                voice.active = false;
            }
        }

        // Soft limiter prevents any clipping even with overlapping chimes
        out[f * 2]     = clampS16(std::tanh(mixL));
        out[f * 2 + 1] = clampS16(std::tanh(mixR));
    }
}

bool SoundEngine::loadCustomWav(const char* path, std::vector<int16_t>& outStereo48k) {
    SDL_AudioSpec spec {};
    Uint8* wavBuf = nullptr;
    Uint32 wavLen = 0;
    if (!SDL_LoadWAV(path, &spec, &wavBuf, &wavLen)) {
        return false;
    }

    SDL_AudioCVT cvt {};
    if (SDL_BuildAudioCVT(&cvt, spec.format, spec.channels, spec.freq, AUDIO_S16SYS, 2, SAMPLE_RATE) < 0) {
        SDL_FreeWAV(wavBuf);
        return false;
    }

    std::vector<Uint8> work(static_cast<size_t>(wavLen) * static_cast<size_t>(std::max(1, cvt.len_mult)));
    std::memcpy(work.data(), wavBuf, wavLen);
    SDL_FreeWAV(wavBuf);

    cvt.buf = work.data();
    cvt.len = static_cast<int>(wavLen);
    if (cvt.needed && SDL_ConvertAudio(&cvt) != 0) {
        return false;
    }

    size_t outBytes = static_cast<size_t>(cvt.len_cvt);
    size_t sampleCount = (outBytes / sizeof(int16_t)) & ~static_cast<size_t>(1);
    if (sampleCount < 2) return false;

    outStereo48k.resize(sampleCount);
    std::memcpy(outStereo48k.data(), work.data(), sampleCount * sizeof(int16_t));
    return true;
}

void SoundEngine::synthesizeBuiltInSfx() {
    // 1. Move: crisp, subtle Switch-inspired soft wooden-glass tick (42 ms)
    {
        const double dur = 0.042;
        const size_t n = static_cast<size_t>(dur * SAMPLE_RATE);
        auto& buf = m_sfx[static_cast<int>(SfxId::Move)];
        buf.resize(n * 2);
        for (size_t i = 0; i < n; ++i) {
            double t = static_cast<double>(i) / SAMPLE_RATE;
            double e = envAttackDecay(t, 0.0025, 82.0, dur);
            double s = (std::sin(TWO_PI * 740.0 * t) * 0.72 +
                        std::sin(TWO_PI * 1480.0 * t) * 0.22 +
                        std::sin(TWO_PI * 2220.0 * t) * 0.06) * e * 0.24;
            int16_t val = clampS16(static_cast<float>(s));
            buf[i * 2] = val;
            buf[i * 2 + 1] = val;
        }
    }

    // 2. Tab: airy upward pitch-glide chime (85 ms)
    {
        const double dur = 0.085;
        const size_t n = static_cast<size_t>(dur * SAMPLE_RATE);
        auto& buf = m_sfx[static_cast<int>(SfxId::Tab)];
        buf.resize(n * 2);
        double phase = 0.0;
        for (size_t i = 0; i < n; ++i) {
            double t = static_cast<double>(i) / SAMPLE_RATE;
            double freq = 480.0 + 340.0 * (t / dur);
            phase += TWO_PI * freq / SAMPLE_RATE;
            double e = envAttackDecay(t, 0.004, 34.0, dur);
            double s = (std::sin(phase) * 0.78 + std::sin(phase * 2.0) * 0.18) * e * 0.26;
            buf[i * 2]     = clampS16(static_cast<float>(s * 0.96));
            buf[i * 2 + 1] = clampS16(static_cast<float>(s * 1.04));
        }
    }

    // 3. Select: warm crystalline two-note confirmation (135 ms, C6 -> G6)
    {
        const double dur = 0.135;
        const size_t n = static_cast<size_t>(dur * SAMPLE_RATE);
        auto& buf = m_sfx[static_cast<int>(SfxId::Select)];
        buf.resize(n * 2);
        for (size_t i = 0; i < n; ++i) {
            double t = static_cast<double>(i) / SAMPLE_RATE;
            double n1 = (std::sin(TWO_PI * 880.0 * t) * 0.75 + std::sin(TWO_PI * 1760.0 * t) * 0.20)
                        * envAttackDecay(t, 0.003, 30.0, 0.09);
            double t2 = t - 0.036;
            double n2 = (std::sin(TWO_PI * 1318.5 * t2) * 0.78 + std::sin(TWO_PI * 2637.0 * t2) * 0.18)
                        * envAttackDecay(t2, 0.003, 24.0, dur - 0.036);
            double s = (n1 + n2 * 0.92) * 0.27;
            buf[i * 2]     = clampS16(static_cast<float>(s));
            buf[i * 2 + 1] = clampS16(static_cast<float>(s));
        }
    }

    // 4. Back: gentle descending soft click (80 ms, 560 Hz -> 360 Hz)
    {
        const double dur = 0.080;
        const size_t n = static_cast<size_t>(dur * SAMPLE_RATE);
        auto& buf = m_sfx[static_cast<int>(SfxId::Back)];
        buf.resize(n * 2);
        double phase = 0.0;
        for (size_t i = 0; i < n; ++i) {
            double t = static_cast<double>(i) / SAMPLE_RATE;
            double freq = 560.0 - 200.0 * (t / dur);
            phase += TWO_PI * freq / SAMPLE_RATE;
            double e = envAttackDecay(t, 0.003, 38.0, dur);
            double s = (std::sin(phase) * 0.85 + std::sin(phase * 2.0) * 0.12) * e * 0.25;
            int16_t val = clampS16(static_cast<float>(s));
            buf[i * 2] = val;
            buf[i * 2 + 1] = val;
        }
    }

    // 5. Launch: rich cinematic major-9th chord bloom (280 ms)
    {
        const double dur = 0.280;
        const size_t n = static_cast<size_t>(dur * SAMPLE_RATE);
        auto& buf = m_sfx[static_cast<int>(SfxId::Launch)];
        buf.resize(n * 2);
        const double freqs[4] = { 523.25, 659.25, 783.99, 1174.66 }; // C5, E5, G5, D6
        const double delays[4] = { 0.0, 0.018, 0.036, 0.058 };
        for (size_t i = 0; i < n; ++i) {
            double t = static_cast<double>(i) / SAMPLE_RATE;
            double sL = 0.0, sR = 0.0;
            for (int k = 0; k < 4; ++k) {
                double tk = t - delays[k];
                if (tk < 0.0) continue;
                double e = envAttackDecay(tk, 0.008, 9.5, dur - delays[k]);
                double w = (std::sin(TWO_PI * freqs[k] * tk) * 0.82 +
                            std::sin(TWO_PI * freqs[k] * 2.0 * tk) * 0.14) * e;
                double pan = (k % 2 == 0) ? 0.92 : 1.08;
                sL += w * pan;
                sR += w * (2.0 - pan);
            }
            buf[i * 2]     = clampS16(static_cast<float>(sL * 0.16));
            buf[i * 2 + 1] = clampS16(static_cast<float>(sR * 0.16));
        }
    }

    // 6. Favorite: bright ascending triad sparkle (150 ms)
    {
        const double dur = 0.150;
        const size_t n = static_cast<size_t>(dur * SAMPLE_RATE);
        auto& buf = m_sfx[static_cast<int>(SfxId::Favorite)];
        buf.resize(n * 2);
        const double freqs[3]  = { 783.99, 1174.66, 1567.98 }; // G5, D6, G6
        const double delays[3] = { 0.0, 0.032, 0.064 };
        for (size_t i = 0; i < n; ++i) {
            double t = static_cast<double>(i) / SAMPLE_RATE;
            double s = 0.0;
            for (int k = 0; k < 3; ++k) {
                double tk = t - delays[k];
                if (tk < 0.0) continue;
                s += std::sin(TWO_PI * freqs[k] * tk) * envAttackDecay(tk, 0.003, 22.0, dur - delays[k]);
            }
            int16_t val = clampS16(static_cast<float>(s * 0.20));
            buf[i * 2] = val;
            buf[i * 2 + 1] = val;
        }
    }

    // 7. Warn: subtle low double-tap for delete/close modals (135 ms)
    {
        const double dur = 0.135;
        const size_t n = static_cast<size_t>(dur * SAMPLE_RATE);
        auto& buf = m_sfx[static_cast<int>(SfxId::Warn)];
        buf.resize(n * 2);
        for (size_t i = 0; i < n; ++i) {
            double t = static_cast<double>(i) / SAMPLE_RATE;
            double n1 = std::sin(TWO_PI * 280.0 * t) * envAttackDecay(t, 0.004, 34.0, 0.06);
            double t2 = t - 0.055;
            double n2 = std::sin(TWO_PI * 210.0 * t2) * envAttackDecay(t2, 0.004, 28.0, dur - 0.055);
            int16_t val = clampS16(static_cast<float>((n1 + n2) * 0.28));
            buf[i * 2] = val;
            buf[i * 2 + 1] = val;
        }
    }
}

void SoundEngine::synthesizeBuiltInAmbience() {
    // Seamless 12-second lush dark-cinema harmonic pad (exact integer cycles over 12.0s => zero loop click!)
    const double loopSec = 12.0;
    const size_t n = static_cast<size_t>(loopSec * SAMPLE_RATE);
    m_bgm.resize(n * 2);

    // Exact multiples of 1/12 Hz so every partial wraps seamlessly at t = 12.0s!
    auto quantFreq = [&](double hz) {
        return std::round(hz * loopSec) / loopSec;
    };
    const double fRoot = quantFreq(130.81); // C3
    const double f5th  = quantFreq(196.00); // G3
    const double f9th  = quantFreq(293.66); // D4
    const double f3rd  = quantFreq(329.63); // E4
    const double f7th  = quantFreq(493.88); // B4

    const double lfo1 = 1.0 / loopSec;      // 1 full gentle breath per 12s
    const double lfo2 = 2.0 / loopSec;      // 2 gentle shimmer swells per 12s

    for (size_t i = 0; i < n; ++i) {
        double t = static_cast<double>(i) / SAMPLE_RATE;
        double breath = 0.72 + 0.28 * std::sin(TWO_PI * lfo1 * t);
        double shimmerL = 0.65 + 0.35 * std::sin(TWO_PI * lfo2 * t);
        double shimmerR = 0.65 + 0.35 * std::cos(TWO_PI * lfo2 * t);

        double base = std::sin(TWO_PI * fRoot * t) * 0.42
                    + std::sin(TWO_PI * f5th  * t) * 0.28;
        double padL = (base + std::sin(TWO_PI * f9th * t) * 0.16 * shimmerL
                            + std::sin(TWO_PI * f3rd * t) * 0.10 * shimmerR
                            + std::sin(TWO_PI * f7th * t) * 0.05 * shimmerL) * breath * 0.075;
        double padR = (base + std::sin(TWO_PI * f9th * t) * 0.16 * shimmerR
                            + std::sin(TWO_PI * f3rd * t) * 0.10 * shimmerL
                            + std::sin(TWO_PI * f7th * t) * 0.05 * shimmerR) * breath * 0.075;

        m_bgm[i * 2]     = clampS16(static_cast<float>(padL));
        m_bgm[i * 2 + 1] = clampS16(static_cast<float>(padR));
    }
}

} // namespace monolith
