#include "sound.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>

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
    m_stopping.store(false);

    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        return false;
    }

    synthesizeBuiltInSfx();

    // Only check custom WAV overrides if sdmc:/monolith/sfx/ folder actually exists
    struct stat sfxDirSt {};
    if (stat("sdmc:/monolith/sfx", &sfxDirSt) == 0 && S_ISDIR(sfxDirSt.st_mode)) {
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

    // Load (from SD cache) or synthesize 24s BGM asynchronously so boot isn't delayed by ~1.2s!
    m_bgmThread = std::thread(&SoundEngine::bgmWorkerFunc, this);
    return true;
}

void SoundEngine::bgmWorkerFunc() {
    std::vector<int16_t> loaded;
    struct stat st {};
    if (stat("sdmc:/monolith/sfx/bgm.wav", &st) == 0) {
        loadCustomWav("sdmc:/monolith/sfx/bgm.wav", loaded);
    }

    static const char* BGM_CACHE = "sdmc:/monolith/cache/bgm_v1.pcm";
    const size_t expectedSamples = static_cast<size_t>(24 * SAMPLE_RATE) * 2;
    const size_t expectedBytes = expectedSamples * sizeof(int16_t);

    if (loaded.empty() && !m_stopping.load()) {
        if (FILE* f = std::fopen(BGM_CACHE, "rb")) {
            loaded.resize(expectedSamples);
            if (std::fread(loaded.data(), 1, expectedBytes, f) != expectedBytes) {
                loaded.clear();
            }
            std::fclose(f);
        }
    }

    if (loaded.empty() && !m_stopping.load()) {
        synthesizeBuiltInAmbience(loaded);
        if (!m_stopping.load() && loaded.size() == expectedSamples) {
            mkdir("sdmc:/monolith", 0777);
            mkdir("sdmc:/monolith/cache", 0777);
            std::string tmp = std::string(BGM_CACHE) + ".tmp";
            if (FILE* f = std::fopen(tmp.c_str(), "wb")) {
                bool ok = (std::fwrite(loaded.data(), 1, expectedBytes, f) == expectedBytes);
                std::fclose(f);
                if (ok) {
                    std::remove(BGM_CACHE);
                    std::rename(tmp.c_str(), BGM_CACHE);
                } else {
                    std::remove(tmp.c_str());
                }
            }
        }
    }

    if (!m_stopping.load() && m_devId != 0 && !loaded.empty()) {
        SDL_LockAudioDevice(m_devId);
        m_bgm = std::move(loaded);
        m_bgmPosFrame = 0;
        SDL_UnlockAudioDevice(m_devId);
    }
}

void SoundEngine::shutdown() {
    m_stopping.store(true);
    if (m_bgmThread.joinable()) {
        m_bgmThread.join();
    }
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

void SoundEngine::synthesizeBuiltInAmbience(std::vector<int16_t>& outBgm) {
    // Seamless 24-second Nintendo console-style chill lounge BGM (8 bars @ 80 BPM, Fmaj9 progression)
    // Layers: warm Rhodes electric piano chords + sparkling celesta melody + gentle plucked bass + circular stereo echo
    // Zero continuous low-frequency drone/hum — pure melodic console ambience!
    const double loopSec = 24.0;
    const double beatSec = 0.75; // 80 BPM -> 1 bar = 3.0s, 8 bars = 24.0s
    const size_t n = static_cast<size_t>(loopSec * SAMPLE_RATE);

    std::vector<float> bufL(n, 0.0f);
    std::vector<float> bufR(n, 0.0f);

    // Helper: warm Rhodes electric piano note (silky fundamental + soft bell tine transient, natural decay)
    auto addRhodes = [&](double startSec, double freq, double durSec, double vel, double pan) {
        const size_t startIdx = static_cast<size_t>(startSec * SAMPLE_RATE) % n;
        const size_t len = static_cast<size_t>(durSec * SAMPLE_RATE);
        const double gainL = vel * std::cos((pan * 0.5 + 0.5) * 1.57079632679);
        const double gainR = vel * std::sin((pan * 0.5 + 0.5) * 1.57079632679);
        for (size_t i = 0; i < len; ++i) {
            double t = static_cast<double>(i) / SAMPLE_RATE;
            double atk = (t < 0.016) ? (0.5 * (1.0 - std::cos((t / 0.016) * 3.141592653589793))) : 1.0;
            double rel = (durSec - t < 0.08) ? ((durSec - t) / 0.08) : 1.0;
            double envBody = atk * rel * std::exp(-t * 1.15);
            double envTine = atk * std::exp(-t * 14.0);
            double trem = 0.94 + 0.06 * std::sin(TWO_PI * 3.0 * t);

            double s = (std::sin(TWO_PI * freq * t) * 0.76
                      + std::sin(TWO_PI * freq * 2.0 * t) * 0.16 * std::exp(-t * 2.2)
                      + std::sin(TWO_PI * freq * 3.0 * t) * 0.05 * std::exp(-t * 4.5)) * envBody * trem
                      + std::sin(TWO_PI * freq * 7.0 * t) * 0.05 * envTine;

            size_t idx = (startIdx + i) % n;
            bufL[idx] += static_cast<float>(s * gainL);
            bufR[idx] += static_cast<float>(s * gainR);
        }
    };

    // Helper: crystal celesta / music-box console melody note
    auto addCelesta = [&](double startSec, double freq, double durSec, double vel, double pan) {
        const size_t startIdx = static_cast<size_t>(startSec * SAMPLE_RATE) % n;
        const size_t len = static_cast<size_t>(durSec * SAMPLE_RATE);
        const double gainL = vel * std::cos((pan * 0.5 + 0.5) * 1.57079632679);
        const double gainR = vel * std::sin((pan * 0.5 + 0.5) * 1.57079632679);
        for (size_t i = 0; i < len; ++i) {
            double t = static_cast<double>(i) / SAMPLE_RATE;
            double atk = (t < 0.006) ? (t / 0.006) : 1.0;
            double rel = (durSec - t < 0.05) ? ((durSec - t) / 0.05) : 1.0;
            double env1 = atk * rel * std::exp(-t * 2.6);
            double env2 = atk * std::exp(-t * 7.5);

            double s = std::sin(TWO_PI * freq * t) * 0.74 * env1
                     + std::sin(TWO_PI * freq * 2.0 * t) * 0.20 * env2
                     + std::sin(TWO_PI * freq * 3.0 * t) * 0.06 * std::exp(-t * 16.0);

            size_t idx = (startIdx + i) % n;
            bufL[idx] += static_cast<float>(s * gainL);
            bufR[idx] += static_cast<float>(s * gainR);
        }
    };

    // Helper: soft fingered plucked bass note (short musical decay, never a sustained hum!)
    auto addPluckBass = [&](double startSec, double freq, double durSec, double vel) {
        const size_t startIdx = static_cast<size_t>(startSec * SAMPLE_RATE) % n;
        const size_t len = static_cast<size_t>(durSec * SAMPLE_RATE);
        for (size_t i = 0; i < len; ++i) {
            double t = static_cast<double>(i) / SAMPLE_RATE;
            double atk = (t < 0.012) ? (t / 0.012) : 1.0;
            double rel = (durSec - t < 0.04) ? ((durSec - t) / 0.04) : 1.0;
            double env = atk * rel * std::exp(-t * 3.4);
            double s = (std::sin(TWO_PI * freq * t) * 0.62
                      + std::sin(TWO_PI * freq * 2.0 * t) * 0.30 * std::exp(-t * 4.5)
                      + std::sin(TWO_PI * freq * 3.0 * t) * 0.08 * std::exp(-t * 9.0)) * env * vel;
            size_t idx = (startIdx + i) % n;
            bufL[idx] += static_cast<float>(s);
            bufR[idx] += static_cast<float>(s);
        }
    };

    // 8-bar chill Nintendo lounge progression (Fmaj9 -> Em7 -> Dm9 -> Cmaj9 -> Bbmaj9 -> Am7 -> Gm9 -> C9sus4)
    struct BarChord {
        double bassHz;
        double tones[4];
    };
    const BarChord chords[8] = {
        { 174.61, { 349.23, 440.00, 523.25, 659.25 } }, // Bar 0: Fmaj9 (F4, A4, C5, E5)
        { 164.81, { 329.63, 392.00, 493.88, 587.33 } }, // Bar 1: Em7   (E4, G4, B4, D5)
        { 146.83, { 293.66, 349.23, 440.00, 523.25 } }, // Bar 2: Dm9   (D4, F4, A4, C5)
        { 130.81, { 261.63, 329.63, 392.00, 587.33 } }, // Bar 3: Cmaj9 (C4, E4, G4, D5)
        { 116.54, { 293.66, 349.23, 440.00, 523.25 } }, // Bar 4: Bbmaj9(D4, F4, A4, C5)
        { 110.00, { 261.63, 329.63, 392.00, 523.25 } }, // Bar 5: Am7   (C4, E4, G4, C5)
        { 196.00, { 293.66, 349.23, 440.00, 587.33 } }, // Bar 6: Gm9   (D4, F4, A4, D5)
        { 130.81, { 261.63, 329.63, 466.16, 587.33 } }  // Bar 7: C9    (C4, E4, Bb4, D5)
    };

    for (int bar = 0; bar < 8; ++bar) {
        double barStart = bar * 4.0 * beatSec;
        // Soft plucked bass on beat 1 and gentle bounce on beat 3.5
        addPluckBass(barStart,                    chords[bar].bassHz, 0.85, 0.14);
        addPluckBass(barStart + 2.5 * beatSec,    chords[bar].bassHz * 1.5, 0.55, 0.075);

        // Gently rolled Rhodes chord on beat 1
        for (int k = 0; k < 4; ++k) {
            double pan = -0.35 + 0.23 * k;
            addRhodes(barStart + k * 0.032, chords[bar].tones[k], 2.55, 0.105, pan);
        }
        // Soft rhythmic Rhodes echo voicing on beat 3
        addRhodes(barStart + 2.0 * beatSec,        chords[bar].tones[1], 1.35, 0.055, -0.20);
        addRhodes(barStart + 2.0 * beatSec + 0.02, chords[bar].tones[3], 1.35, 0.058,  0.25);
    }

    // Gentle, memorable celesta console melody (beat index in 0..32, freq Hz, duration sec, velocity, pan)
    struct MelodyNote {
        double beat;
        double hz;
        double dur;
        double vel;
        double pan;
    };
    const MelodyNote melody[] = {
        // Phrase 1 (Bars 1-2: Fmaj9 -> Em7)
        {  0.5, 1046.50, 1.10, 0.095,  0.22 }, // C6
        {  1.5, 1174.66, 0.85, 0.085, -0.18 }, // D6
        {  2.5, 1318.51, 1.40, 0.100,  0.28 }, // E6
        {  4.0,  987.77, 1.10, 0.085, -0.24 }, // B5
        {  5.5,  880.00, 0.95, 0.080,  0.15 }, // A5
        {  6.5,  783.99, 1.45, 0.085, -0.15 }, // G5

        // Phrase 2 (Bars 3-4: Dm9 -> Cmaj9)
        {  8.5,  880.00, 1.00, 0.090,  0.20 }, // A5
        {  9.5, 1046.50, 0.90, 0.095, -0.22 }, // C6
        { 10.5, 1174.66, 1.35, 0.095,  0.25 }, // D6
        { 12.0, 1046.50, 1.15, 0.085, -0.20 }, // C6
        { 13.5,  783.99, 1.55, 0.080,  0.18 }, // G5

        // Phrase 3 (Bars 5-6: Bbmaj9 -> Am7)
        { 16.5, 1046.50, 1.05, 0.092, -0.25 }, // C6
        { 17.5, 1174.66, 0.95, 0.090,  0.24 }, // D6
        { 18.5, 1396.91, 1.45, 0.095, -0.22 }, // F6
        { 20.0, 1318.51, 1.10, 0.088,  0.26 }, // E6
        { 21.5, 1046.50, 1.05, 0.082, -0.18 }, // C6
        { 22.5,  880.00, 1.35, 0.080,  0.16 }, // A5

        // Phrase 4 (Bars 7-8: Gm9 -> C9 resolving home into Fmaj9)
        { 24.5,  932.33, 1.05, 0.088,  0.22 }, // Bb5
        { 25.5,  880.00, 0.95, 0.084, -0.20 }, // A5
        { 26.5,  783.99, 1.35, 0.086,  0.24 }, // G5
        { 28.5,  880.00, 1.00, 0.088, -0.22 }, // A5
        { 29.5, 1046.50, 1.00, 0.092,  0.20 }, // C6
        { 30.5,  783.99, 1.35, 0.082, -0.15 }  // G5 (gentle cadence into Fmaj9)
    };
    for (const auto& m : melody) {
        addCelesta(m.beat * beatSec, m.hz, m.dur, m.vel, m.pan);
    }

    // Circular stereo ping-pong echo/reverb (two passes around the 24s ring -> seamless wrap!)
    const size_t delayL = static_cast<size_t>(0.375 * SAMPLE_RATE); // 8th-note left echo
    const size_t delayR = static_cast<size_t>(0.5625 * SAMPLE_RATE); // dotted-8th right echo
    std::vector<float> wetL(n, 0.0f);
    std::vector<float> wetR(n, 0.0f);
    float lpL = 0.0f, lpR = 0.0f;
    for (int pass = 0; pass < 2; ++pass) {
        for (size_t i = 0; i < n; ++i) {
            size_t srcL = (i + n - delayL) % n;
            size_t srcR = (i + n - delayR) % n;
            float inL = bufL[srcL] * 0.24f + wetR[srcL] * 0.26f;
            float inR = bufR[srcR] * 0.24f + wetL[srcR] * 0.26f;
            // Warm gentle low-pass damping on echoes
            lpL += 0.22f * (inL - lpL);
            lpR += 0.22f * (inR - lpR);
            wetL[i] = lpL;
            wetR[i] = lpR;
        }
    }

    // Mix dry + lush stereo reverb and normalize to gentle console background volume (~0.24 peak)
    float peak = 0.001f;
    for (size_t i = 0; i < n; ++i) {
        bufL[i] += wetL[i];
        bufR[i] += wetR[i];
        peak = std::max(peak, std::max(std::fabs(bufL[i]), std::fabs(bufR[i])));
    }
    const float scale = 0.24f / peak;

    outBgm.resize(n * 2);
    for (size_t i = 0; i < n; ++i) {
        outBgm[i * 2]     = clampS16(bufL[i] * scale);
        outBgm[i * 2 + 1] = clampS16(bufR[i] * scale);
    }
}

} // namespace monolith
