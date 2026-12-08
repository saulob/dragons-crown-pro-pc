// The trophy chime through SDL3 on the default playback device, mixed by SDL beside the game's own streams. Owned and
// called by one thread; Play only queues samples and never waits.
#pragma once

// The Android package has no audio output yet and does not link SDL3.
#ifndef DCP_TROPHY_AUDIO
#ifdef __ANDROID__
#define DCP_TROPHY_AUDIO 0
#else
#define DCP_TROPHY_AUDIO 1
#endif
#endif

#include <SDL3/SDL.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "trophies/trophy_notice.h"

namespace dcp::trophies::notice {

inline std::filesystem::path PathOfUtf8(const std::string& utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

struct Sound {
    SDL_AudioSpec spec{};
    std::vector<uint8_t> data;
};

inline Sound BuiltInSound() {
    Sound sound;
    sound.spec = {SDL_AUDIO_F32, 1, kChimeRate};
    const std::vector<float> samples = SynthesizeChime();
    sound.data.resize(samples.size() * sizeof(float));
    std::memcpy(sound.data.data(), samples.data(), sound.data.size());
    return sound;
}

#if DCP_TROPHY_AUDIO

// A WAV the user placed as `path`: at most kMaxCustomSoundBytes and 10 seconds. False when missing or unusable.
inline bool LoadCustomSound(const std::string& path_utf8, Sound& out) {
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(PathOfUtf8(path_utf8), ec);
    if (ec || size == 0 || size > kMaxCustomSoundBytes) {
        return false;
    }
    SDL_AudioSpec spec{};
    Uint8* buffer = nullptr;
    Uint32 length = 0;
    if (!SDL_LoadWAV(path_utf8.c_str(), &spec, &buffer, &length)) {
        return false;
    }
    const int frame = SDL_AUDIO_FRAMESIZE(spec);
    const bool usable = frame > 0 && spec.freq > 0 && length > 0 && length / Uint32(frame) <= Uint32(spec.freq) * 10u;
    if (usable) {
        out.spec = spec;
        out.data.assign(buffer, buffer + length);
    }
    SDL_free(buffer);
    return usable;
}

class SoundPlayer {
public:
    // `may_init_audio`: the launcher starts SDL audio itself; the game only plays when its runtime already did (no
    // audio stays silent).
    explicit SoundPlayer(bool may_init_audio) : may_init_(may_init_audio) {}
    ~SoundPlayer() { Close(); }
    SoundPlayer(const SoundPlayer&) = delete;
    SoundPlayer& operator=(const SoundPlayer&) = delete;

    void SetCustomFile(std::string path_utf8) { custom_ = std::move(path_utf8); }

    // False when nothing plays: muted, no audio device or an SDL failure. Never throws or blocks.
    bool Play(float gain) {
        if (gain <= 0.0f || !Open()) {
            return false;
        }
        SDL_ClearAudioStream(stream_);
        SDL_SetAudioStreamGain(stream_, gain);
        return SDL_PutAudioStreamData(stream_, sound_.data.data(), int(sound_.data.size()));
    }

    void Close() {
        if (stream_) {
            SDL_DestroyAudioStream(stream_);
            stream_ = nullptr;
        }
        if (owns_audio_) {
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
            owns_audio_ = false;
        }
        sound_ = {};
        failed_ = false;
    }

private:
    bool Open() {
        if (stream_) {
            return true;
        }
        if (failed_) {
            return false;
        }
        if (!SDL_WasInit(SDL_INIT_AUDIO)) {
            if (!may_init_ || !SDL_InitSubSystem(SDL_INIT_AUDIO)) {
                failed_ = true;
                return false;
            }
            owns_audio_ = true;
        }
        if (custom_.empty() || !LoadCustomSound(custom_, sound_)) {
            sound_ = BuiltInSound();
        } else {
            std::printf("Trophies: notification sound %s\n", kCustomSoundFile);
        }
        stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &sound_.spec, nullptr, nullptr);
        if (!stream_) {
            std::printf("Trophies: notification sound unavailable (%s)\n", SDL_GetError());
            failed_ = true;
            return false;
        }
        SDL_ResumeAudioStreamDevice(stream_);
        return true;
    }

    bool may_init_;
    bool owns_audio_ = false;
    bool failed_ = false;
    std::string custom_;
    Sound sound_;
    SDL_AudioStream* stream_ = nullptr;
};

#else

class SoundPlayer {
public:
    explicit SoundPlayer(bool) {}
    void SetCustomFile(const std::string&) {}
    bool Play(float) { return false; }
    void Close() {}
};

#endif

} // namespace dcp::trophies::notice
