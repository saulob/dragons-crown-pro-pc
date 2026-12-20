// The Android side of trophy_sound.h: the chime through the AAudio sink the game's AudioOut uses, which also pauses it
// in the background, mutes it without audio focus and reopens it on a device change. Included only by trophy_sound.h
// and the host tests.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "aaudio_sink.h"
#include "trophies/trophy_notice.h"
#include "trophies/utf8_path.h"

namespace dcp::trophies::notice {

// The sink plays 48 kHz float, one or two channels; `samples` is already in that form.
struct Sound {
    int channels = 1;
    std::vector<float> samples;
};

inline Sound BuiltInSound() {
    return {1, SynthesizeChime(kChimeRate)};
}

// PCM 8/16/24/32-bit or 32-bit float WAV, at most 10 seconds; channels past the second are dropped.
inline bool DecodeWav(const std::vector<uint8_t>& file, Sound& out) {
    const auto u16 = [&](size_t at) { return uint32_t(file[at]) | uint32_t(file[at + 1]) << 8; };
    const auto u32 = [&](size_t at) { return u16(at) | u16(at + 2) << 16; };
    if (file.size() < 12 || std::memcmp(file.data(), "RIFF", 4) != 0 || std::memcmp(file.data() + 8, "WAVE", 4) != 0) {
        return false;
    }
    uint32_t tag = 0, channels = 0, rate = 0, bits = 0;
    size_t data = 0, length = 0;
    for (size_t at = 12; at + 8 <= file.size();) {
        const size_t size = u32(at + 4), body = at + 8;
        const size_t present = std::min(size, file.size() - body);
        if (std::memcmp(file.data() + at, "fmt ", 4) == 0 && present >= 16) {
            tag = u16(body);
            channels = u16(body + 2);
            rate = u32(body + 4);
            bits = u16(body + 14);
            if (tag == 0xFFFE && present >= 26) tag = u16(body + 24);
        } else if (std::memcmp(file.data() + at, "data", 4) == 0) {
            data = body;
            length = present;
        }
        at = body + size + (size & 1);
    }
    const bool integer = tag == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
    if ((!integer && !(tag == 3 && bits == 32)) || channels < 1 || channels > 8 || rate < 1000 || rate > 384000) {
        return false;
    }
    const size_t width = bits / 8, frames = length / (width * channels);
    if (!frames || frames > size_t(rate) * 10) {
        return false;
    }
    const auto sample = [&](size_t frame, uint32_t channel) {
        const size_t at = data + (frame * channels + channel) * width;
        if (tag == 3) {
            float value;
            std::memcpy(&value, file.data() + at, 4);
            return value >= -1.0f && value <= 1.0f ? value : 0.0f;
        }
        if (bits == 8) return (float(file[at]) - 128.0f) / 128.0f;
        uint32_t raw = 0;
        for (size_t i = 0; i < width; ++i) raw |= uint32_t(file[at + i]) << (32 - bits + 8 * i);
        return float(int32_t(raw)) / 2147483648.0f;
    };
    const uint32_t kept = std::min(channels, 2u);
    const size_t total = size_t(uint64_t(frames) * kChimeRate / rate);
    out.channels = int(kept);
    out.samples.resize(total * kept);
    for (size_t i = 0; i < total; ++i) {
        const double position = double(i) * rate / kChimeRate;
        const size_t at = std::min(size_t(position), frames - 1), next = std::min(at + 1, frames - 1);
        const float blend = float(position - double(at));
        for (uint32_t c = 0; c < kept; ++c) {
            out.samples[i * kept + c] = sample(at, c) + (sample(next, c) - sample(at, c)) * blend;
        }
    }
    return total > 0;
}

// A WAV the user placed as `path`: at most kMaxCustomSoundBytes. False when missing or unusable.
inline bool LoadCustomSound(const std::string& path_utf8, Sound& out) {
    std::error_code ec;
    const std::filesystem::path path = PathOfUtf8(path_utf8);
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec || size == 0 || size > kMaxCustomSoundBytes) {
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    std::vector<uint8_t> file(static_cast<size_t>(size));
    if (!in.read(reinterpret_cast<char*>(file.data()), std::streamsize(file.size()))) {
        return false;
    }
    return DecodeWav(file, out);
}

class SoundPlayer {
public:
    // Android has no audio subsystem to start: a stream opens in the launcher and the game alike.
    explicit SoundPlayer(bool) {}
    ~SoundPlayer() { Close(); }
    SoundPlayer(const SoundPlayer&) = delete;
    SoundPlayer& operator=(const SoundPlayer&) = delete;

    void SetCustomFile(std::string path_utf8) { custom_ = std::move(path_utf8); }

    // False when nothing plays: muted, no audio device or the app in the background. Never throws or blocks.
    bool Play(float gain) {
        if (gain <= 0.0f || !Open()) {
            return false;
        }
        std::vector<float> scaled(sound_.samples);
        for (float& value : scaled) value = std::clamp(value * gain, -1.0f, 1.0f);
        dcp_aaudio_flush(sink_);
        dcp_aaudio_put(sink_, scaled.data(), scaled.size() * sizeof(float));
        return dcp_aaudio_playing(sink_) != 0;
    }

    void Close() {
        if (sink_) {
            dcp_aaudio_close(sink_);
            sink_ = nullptr;
        }
        sound_ = {};
        failed_ = false;
    }

private:
    bool Open() {
        if (sink_) {
            return true;
        }
        const char* mode = std::getenv("DCP_AUDIO");
        if (failed_ || (mode && std::string_view(mode) == "none")) {
            return false;
        }
        if (custom_.empty() || !LoadCustomSound(custom_, sound_)) {
            sound_ = BuiltInSound();
        } else {
            std::printf("Trophies: notification sound %s\n", kCustomSoundFile);
        }
        const int length_ms = int(sound_.samples.size() / size_t(sound_.channels) * 1000 / kChimeRate) + 100;
        char error[192] = "";
        sink_ = dcp_aaudio_open_buffered(sound_.channels, 1, length_ms, error, sizeof(error));
        if (!sink_) {
            std::printf("Trophies: notification sound unavailable (%s)\n", error);
            failed_ = true;
            return false;
        }
        return true;
    }

    bool failed_ = false;
    std::string custom_;
    Sound sound_;
    DcpAudioSink* sink_ = nullptr;
};

} // namespace dcp::trophies::notice
