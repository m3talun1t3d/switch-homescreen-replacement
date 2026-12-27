#pragma once

#include <SDL2/SDL.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

namespace monolith {

enum class SfxId : int {
    Move = 0,
    Tab,
    Select,
    Back,
    Launch,
    Favorite,
    Warn,
    Count
};

class SoundEngine {
public:
    SoundEngine() = default;
    ~SoundEngine();

    bool init(bool sfxEnabled, bool bgmEnabled);
    void shutdown();

    void play(SfxId id, float volume = 1.0f);
    void setSfxEnabled(bool enabled);
    void setBgmEnabled(bool enabled);
    bool isSfxEnabled() const { return m_sfxEnabled; }
    bool isBgmEnabled() const { return m_bgmEnabled; }
    bool isReady() const { return m_devId != 0; }

private:
    struct Voice {
        const int16_t* samples = nullptr; // Interleaved stereo S16
        size_t totalFrames = 0;
        size_t posFrame = 0;
        float gain = 1.0f;
        bool active = false;
    };

    static void audioCallback(void* userdata, Uint8* stream, int len);
    void mixAudio(int16_t* out, size_t frames);

    bool loadCustomWav(const char* path, std::vector<int16_t>& outStereo48k);
    void synthesizeBuiltInSfx();
    void synthesizeBuiltInAmbience(std::vector<int16_t>& outBgm);
    void bgmWorkerFunc();

    SDL_AudioDeviceID m_devId = 0;
    bool m_sfxEnabled = true;
    bool m_bgmEnabled = true;
    std::atomic<bool> m_stopping {false};
    std::thread m_bgmThread;

    std::array<std::vector<int16_t>, static_cast<int>(SfxId::Count)> m_sfx;
    std::vector<int16_t> m_bgm;
    size_t m_bgmPosFrame = 0;
    float m_bgmGainCur = 0.0f;
    float m_bgmGainTarget = 0.0f;

    static constexpr int MAX_VOICES = 8;
    std::array<Voice, MAX_VOICES> m_voices {};
};

} // namespace monolith
