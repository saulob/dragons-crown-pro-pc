// Trophy unlock notifications: settings, queue, animation timeline, layout and the chime. No ImGui, SDL or file access,
// so the game overlay, the launcher preview and the tests share one model.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "trophies/trophy_data.h"

namespace dcp::trophies::notice {

inline constexpr char kEnabledKey[] = "trophy_notifications";
inline constexpr char kPositionKey[] = "trophy_notification_position";
inline constexpr char kDurationKey[] = "trophy_notification_duration";
inline constexpr char kSizeKey[] = "trophy_notification_size";
inline constexpr char kSoundKey[] = "trophy_notification_sound";
inline constexpr char kVolumeKey[] = "trophy_notification_volume";

inline constexpr char kEarnedText[] = "Trophy earned!";
// A user's own chime, next to dcp.ini; the built-in one plays when it is missing or unusable.
inline constexpr char kCustomSoundFile[] = "trophy_sound.wav";
inline constexpr std::uintmax_t kMaxCustomSoundBytes = 4u << 20;
inline constexpr std::uintmax_t kMaxIconBytes = 4u << 20;

enum class Position { kTopRight, kTopLeft, kTopCenter, kBottomRight, kBottomLeft, kBottomCenter };

struct PositionChoice {
    Position value;
    std::string_view key;
    std::string_view label;
};

inline constexpr PositionChoice kPositions[] = {
    {Position::kTopRight, "top_right", "Top Right"},       {Position::kTopLeft, "top_left", "Top Left"},
    {Position::kTopCenter, "top_center", "Top Center"},    {Position::kBottomRight, "bottom_right", "Bottom Right"},
    {Position::kBottomLeft, "bottom_left", "Bottom Left"}, {Position::kBottomCenter, "bottom_center", "Bottom Center"},
};

inline constexpr int kMinDurationSeconds = 3;
inline constexpr int kMaxDurationSeconds = 10;
inline constexpr int kSizes[] = {75, 100, 125, 150};
inline constexpr int kVolumeStep = 5;

struct Settings {
    bool enabled = true;
    Position position = Position::kTopRight;
    int duration_seconds = 5;
    int size_percent = 100;
    bool sound = true;
    int volume_percent = 70;
};

struct DefaultValue {
    std::string_view key;
    std::string_view value;
};

inline constexpr DefaultValue kDefaults[] = {
    {kEnabledKey, "1"}, {kPositionKey, "top_right"}, {kDurationKey, "5"},
    {kSizeKey, "100"},  {kSoundKey, "1"},            {kVolumeKey, "70"},
};

inline std::string_view PositionKey(Position position) {
    for (const PositionChoice& choice : kPositions) {
        if (choice.value == position) {
            return choice.key;
        }
    }
    return kPositions[0].key;
}

inline std::optional<Position> ParsePosition(std::string_view value) {
    for (const PositionChoice& choice : kPositions) {
        if (choice.key == value) {
            return choice.value;
        }
    }
    return std::nullopt;
}

inline std::optional<bool> ParseFlag(std::string_view value) {
    for (std::string_view on : {"1", "on", "yes", "true"}) {
        if (value == on) {
            return true;
        }
    }
    for (std::string_view off : {"0", "off", "no", "false"}) {
        if (value == off) {
            return false;
        }
    }
    return std::nullopt;
}

inline std::optional<int> ParseWhole(std::string_view value) {
    if (value.empty() || value.size() > 4) {
        return std::nullopt;
    }
    int result = 0;
    for (const char c : value) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        result = result * 10 + (c - '0');
    }
    return result;
}

inline std::optional<int> ParseDuration(std::string_view value) {
    const std::optional<int> seconds = ParseWhole(value);
    return seconds && *seconds >= kMinDurationSeconds && *seconds <= kMaxDurationSeconds ? seconds : std::nullopt;
}

inline std::optional<int> ParseSize(std::string_view value) {
    const std::optional<int> percent = ParseWhole(value);
    return percent && std::find(std::begin(kSizes), std::end(kSizes), *percent) != std::end(kSizes) ? percent
                                                                                                    : std::nullopt;
}

inline std::optional<int> ParseVolume(std::string_view value) {
    const std::optional<int> percent = ParseWhole(value);
    return percent && *percent <= 100 && *percent % kVolumeStep == 0 ? percent : std::nullopt;
}

inline bool IsSettingKey(std::string_view key) {
    return std::any_of(std::begin(kDefaults), std::end(kDefaults), [&](const DefaultValue& d) { return d.key == key; });
}

// False for a value of one of these keys that the game would not accept; true for any other key.
inline bool IsValidSetting(std::string_view key, std::string_view value) {
    if (key == kEnabledKey || key == kSoundKey) {
        return ParseFlag(value).has_value();
    }
    if (key == kPositionKey) {
        return ParsePosition(value).has_value();
    }
    if (key == kDurationKey) {
        return ParseDuration(value).has_value();
    }
    if (key == kSizeKey) {
        return ParseSize(value).has_value();
    }
    if (key == kVolumeKey) {
        return ParseVolume(value).has_value();
    }
    return true;
}

// An invalid value resets that setting to its default. False when the key is not a notification setting.
inline bool ApplySetting(Settings& settings, std::string_view key, std::string_view value) {
    const Settings defaults;
    if (key == kEnabledKey) {
        settings.enabled = ParseFlag(value).value_or(defaults.enabled);
    } else if (key == kSoundKey) {
        settings.sound = ParseFlag(value).value_or(defaults.sound);
    } else if (key == kPositionKey) {
        settings.position = ParsePosition(value).value_or(defaults.position);
    } else if (key == kDurationKey) {
        settings.duration_seconds = ParseDuration(value).value_or(defaults.duration_seconds);
    } else if (key == kSizeKey) {
        settings.size_percent = ParseSize(value).value_or(defaults.size_percent);
    } else if (key == kVolumeKey) {
        settings.volume_percent = ParseVolume(value).value_or(defaults.volume_percent);
    } else {
        return false;
    }
    return true;
}


inline constexpr int64_t kEnterMs = 420;
inline constexpr int64_t kExitMs = 420;
inline constexpr int64_t kGlowMs = 1100;

enum class Phase { kEnter, kHold, kExit, kDone };

struct Frame {
    Phase phase = Phase::kDone;
    float visibility = 0.0f; // eased: 0 hidden and slid out, 1 in place
    float glow = 0.0f;       // the entrance highlight, 0..1
    float sheen = -1.0f;     // position of the light sweep across the card, 0..1; negative when none
};

inline float Clamp01(float value) {
    return std::clamp(value, 0.0f, 1.0f);
}

inline float EaseOutCubic(float t) {
    const float u = 1.0f - Clamp01(t);
    return 1.0f - u * u * u;
}

inline float EaseInCubic(float t) {
    const float u = Clamp01(t);
    return u * u * u;
}

inline int64_t TotalMs(int duration_seconds) {
    return int64_t(std::clamp(duration_seconds, kMinDurationSeconds, kMaxDurationSeconds)) * 1000;
}

// `elapsed_ms` since the notice started; `total_ms` includes the entrance and the exit. A notice told to leave early
// (`leave_ms` >= 0, from `leave_visibility`) runs a shortened exit from where it was.
inline Frame FrameAt(int64_t elapsed_ms, int64_t total_ms, int64_t leave_ms = -1, float leave_visibility = 1.0f) {
    Frame frame;
    if (elapsed_ms < 0) {
        elapsed_ms = 0;
    }
    const auto glow_at = [](int64_t ms) {
        if (ms < kEnterMs) {
            return EaseOutCubic(float(ms) / float(kEnterMs));
        }
        return 1.0f - EaseOutCubic(float(ms - kEnterMs) / float(kGlowMs - kEnterMs));
    };
    if (leave_ms >= 0 && elapsed_ms >= leave_ms) {
        const float from = Clamp01(leave_visibility);
        const int64_t span = std::max<int64_t>(1, int64_t(float(kExitMs) * from));
        const int64_t into = elapsed_ms - leave_ms;
        if (into >= span || from <= 0.0f) {
            return frame;
        }
        frame.phase = Phase::kExit;
        frame.visibility = from * (1.0f - EaseInCubic(float(into) / float(span)));
        return frame;
    }
    const int64_t exit_start = std::max(kEnterMs, total_ms - kExitMs);
    if (elapsed_ms < kEnterMs) {
        frame.phase = Phase::kEnter;
        frame.visibility = EaseOutCubic(float(elapsed_ms) / float(kEnterMs));
    } else if (elapsed_ms < exit_start) {
        frame.phase = Phase::kHold;
        frame.visibility = 1.0f;
    } else if (elapsed_ms < exit_start + kExitMs) {
        frame.phase = Phase::kExit;
        frame.visibility = 1.0f - EaseInCubic(float(elapsed_ms - exit_start) / float(kExitMs));
    } else {
        return frame;
    }
    if (elapsed_ms < kGlowMs && frame.phase != Phase::kExit) {
        frame.glow = Clamp01(glow_at(elapsed_ms));
    }
    constexpr int64_t kSheenStart = kEnterMs / 2, kSheenMs = 900;
    if (elapsed_ms >= kSheenStart && elapsed_ms < kSheenStart + kSheenMs) {
        frame.sheen = float(elapsed_ms - kSheenStart) / float(kSheenMs);
    }
    return frame;
}


struct Notice {
    int id = 0;
    Grade grade = Grade::kUnknown; // kUnknown: the trophy list is not readable; only the id is known
    std::string name;
    std::string np_comm_id;
    std::string icon; // UTF-8 path; empty for none
    bool synthetic = false; // a preview or test; never a real unlock
};

inline std::string DisplayName(const Notice& notice) {
    return notice.name.empty() ? "Trophy " + std::to_string(notice.id) : notice.name;
}

// The grade's English name, or empty when it is unknown (the card then names no grade). Header-only on purpose: the
// video core links none of the trophy sources.
inline const char* GradeLabel(Grade grade) {
    switch (grade) {
    case Grade::kPlatinum: return "Platinum";
    case Grade::kGold: return "Gold";
    case Grade::kSilver: return "Silver";
    case Grade::kBronze: return "Bronze";
    case Grade::kUnknown: break;
    }
    return "";
}

inline constexpr Grade kSampleGrades[] = {Grade::kBronze, Grade::kSilver, Grade::kGold, Grade::kPlatinum};

inline Notice SampleNotice(Grade grade, std::string icon = {}) {
    Notice notice;
    notice.id = -1;
    notice.grade = grade;
    notice.name = std::string(GradeLabel(grade)) + " Trophy (Preview)";
    notice.icon = std::move(icon);
    notice.synthetic = true;
    return notice;
}

// One notice on screen at a time, in arrival order. Owned by one thread (the presenter); the service's own queue is the
// hand-off from the game's unlock calls.
class Queue {
public:
    static constexpr size_t kMaxPending = 64;

    struct Step {
        bool started = false; // the active notice began this step: load its icon, play the sound
        const Notice* notice = nullptr;
        Frame frame;
    };

    // False when dropped: a real trophy already shown this session, or the queue is full.
    bool Push(Notice notice) {
        if (pending_.size() >= kMaxPending) {
            return false;
        }
        if (!notice.synthetic && !shown_.insert({notice.np_comm_id, notice.id}).second) {
            return false;
        }
        pending_.push_back(std::move(notice));
        return true;
    }

    // Disabling drops what waits and lets the notice on screen leave early. Durations apply from the next notice.
    Step Advance(int64_t now_ms, const Settings& settings) {
        Step step;
        if (!settings.enabled) {
            pending_.clear();
            Leave(now_ms);
        }
        if (!active_ && !pending_.empty()) {
            active_ = std::move(pending_.front());
            pending_.pop_front();
            start_ms_ = now_ms;
            total_ms_ = TotalMs(settings.duration_seconds);
            leave_ms_ = -1;
            step.started = true;
        }
        if (!active_) {
            return step;
        }
        step.frame = FrameAt(now_ms - start_ms_, total_ms_, leave_ms_, leave_visibility_);
        if (step.frame.phase == Phase::kDone) {
            active_.reset();
            return Advance(now_ms, settings);
        }
        step.notice = &*active_;
        return step;
    }

    bool Busy() const { return active_.has_value() || !pending_.empty(); }
    size_t Pending() const { return pending_.size(); }

private:
    void Leave(int64_t now_ms) {
        if (!active_ || leave_ms_ >= 0) {
            return;
        }
        const Frame now = FrameAt(now_ms - start_ms_, total_ms_);
        leave_ms_ = now_ms - start_ms_;
        leave_visibility_ = now.visibility;
    }

    std::deque<Notice> pending_;
    std::set<std::pair<std::string, int>> shown_;
    std::optional<Notice> active_;
    int64_t start_ms_ = 0;
    int64_t total_ms_ = 0;
    int64_t leave_ms_ = -1;
    float leave_visibility_ = 1.0f;
};


struct Rect {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    float Width() const { return x1 - x0; }
    float Height() const { return y1 - y0; }
    bool Overlaps(const Rect& o) const { return x0 < o.x1 && o.x0 < x1 && y0 < o.y1 && o.y0 < y1; }
};

struct Layout {
    Rect card;        // where the card rests
    Rect icon;
    float unit = 1.0f; // pixels per design pixel (1080 lines at 100%)
    float rounding = 0.0f;
    float text_x = 0.0f, text_right = 0.0f;
    float label_px = 0.0f, name_px = 0.0f, grade_px = 0.0f;
    float label_y = 0.0f, name_y = 0.0f, grade_y = 0.0f;
    float slide_x = 0.0f, slide_y = 0.0f; // offset when fully hidden
};

inline bool IsTop(Position position) {
    return position == Position::kTopRight || position == Position::kTopLeft || position == Position::kTopCenter;
}

inline bool IsCentered(Position position) {
    return position == Position::kTopCenter || position == Position::kBottomCenter;
}

inline bool IsLeft(Position position) {
    return position == Position::kTopLeft || position == Position::kBottomLeft;
}

// `area` is the visible window in pixels; `text_width` the widest line at unit 1. Rects in `avoid` (the frame
// counter and other panels) push the card towards the middle of the screen. The card never leaves `area`.
inline Layout ComputeLayout(const Rect& area, int size_percent, Position position, float text_width,
                            const std::vector<Rect>& avoid = {}) {
    constexpr float kHeight = 92.0f, kIcon = 68.0f, kPad = 12.0f, kGap = 14.0f, kMargin = 24.0f;
    constexpr float kMinWidth = 340.0f, kMaxWidth = 520.0f;
    const float width_px = std::max(area.Width(), 1.0f), height_px = std::max(area.Height(), 1.0f);
    float unit = height_px / 1080.0f * float(std::clamp(size_percent, 50, 200)) / 100.0f;
    const float design_width = std::clamp(kPad + kIcon + kGap + std::max(text_width, 0.0f) + kPad * 1.5f, kMinWidth, kMaxWidth);
    // A narrow or short window shrinks the card rather than cutting it.
    unit = std::min({unit, (width_px - 2.0f * 8.0f) / (design_width + 2.0f * kMargin),
                     (height_px - 2.0f * 8.0f) / (kHeight + 2.0f * kMargin)});
    unit = std::max(unit, 0.05f);

    Layout layout;
    layout.unit = unit;
    const float w = design_width * unit, h = kHeight * unit, margin = kMargin * unit;
    float x0 = IsCentered(position) ? area.x0 + (width_px - w) * 0.5f
               : IsLeft(position)   ? area.x0 + margin
                                    : area.x1 - margin - w;
    float y0 = IsTop(position) ? area.y0 + margin : area.y1 - margin - h;
    Rect card{x0, y0, x0 + w, y0 + h};
    const float gap = 8.0f * unit;
    for (int pass = 0; pass < 4; ++pass) {
        bool moved = false;
        for (const Rect& other : avoid) {
            if (!card.Overlaps(other)) {
                continue;
            }
            const float y = IsTop(position) ? other.y1 + gap : other.y0 - gap - h;
            card = {card.x0, y, card.x1, y + h};
            moved = true;
        }
        if (!moved) {
            break;
        }
    }
    const float dy = std::clamp(card.y0, area.y0, std::max(area.y0, area.y1 - h)) - card.y0;
    const float dx = std::clamp(card.x0, area.x0, std::max(area.x0, area.x1 - w)) - card.x0;
    card = {card.x0 + dx, card.y0 + dy, card.x1 + dx, card.y1 + dy};
    layout.card = card;

    const float icon_y = card.y0 + (h - kIcon * unit) * 0.5f;
    layout.icon = {card.x0 + kPad * unit, icon_y, card.x0 + (kPad + kIcon) * unit, icon_y + kIcon * unit};
    layout.rounding = 10.0f * unit;
    layout.text_x = layout.icon.x1 + kGap * unit;
    layout.text_right = card.x1 - kPad * 1.5f * unit;
    layout.label_px = 15.0f * unit;
    layout.name_px = 22.0f * unit;
    layout.grade_px = 15.0f * unit;
    layout.label_y = card.y0 + 14.0f * unit;
    layout.name_y = card.y0 + 34.0f * unit;
    layout.grade_y = card.y0 + 63.0f * unit;
    constexpr float kSlide = 46.0f;
    if (IsCentered(position)) {
        layout.slide_y = (IsTop(position) ? -kSlide : kSlide) * unit;
    } else {
        layout.slide_x = (IsLeft(position) ? -kSlide : kSlide) * unit;
    }
    return layout;
}


// Longest prefix of `text` (whole UTF-8 sequences) whose width with an ellipsis fits `max_width`.
inline std::string FitText(const std::string& text, float max_width, const std::function<float(const std::string&)>& width) {
    if (width(text) <= max_width) {
        return text;
    }
    static const std::string kEllipsis = "\xE2\x80\xA6";
    std::vector<size_t> cuts;
    for (size_t i = 1; i <= text.size(); ++i) {
        if (i == text.size() || (static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) {
            cuts.push_back(i);
        }
    }
    size_t lo = 0, hi = cuts.size();
    while (lo < hi) {
        const size_t mid = (lo + hi + 1) / 2;
        if (width(text.substr(0, cuts[mid - 1]) + kEllipsis) <= max_width) {
            lo = mid;
        } else {
            hi = mid - 1;
        }
    }
    return lo == 0 ? kEllipsis : text.substr(0, cuts[lo - 1]) + kEllipsis;
}

// Code points of UTF-8 text; a malformed sequence yields U+FFFD and moves on one byte.
inline std::vector<char32_t> DecodeUtf8(std::string_view text) {
    std::vector<char32_t> out;
    for (size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        const int length = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        bool ok = length > 0 && i + size_t(length) <= text.size();
        char32_t cp = length == 1 ? c : length == 2 ? c & 0x1F : length == 3 ? c & 0x0F : c & 0x07;
        for (int k = 1; ok && k < length; ++k) {
            const unsigned char next = static_cast<unsigned char>(text[i + size_t(k)]);
            ok = (next & 0xC0) == 0x80;
            cp = (cp << 6) | (next & 0x3F);
        }
        if (!ok) {
            out.push_back(0xFFFD);
            ++i;
            continue;
        }
        out.push_back(cp);
        i += size_t(length);
    }
    return out;
}

// The trophy's name when the font can draw every character of it, otherwise "Trophy <id>".
inline std::string DrawableName(const Notice& notice, const std::function<bool(char32_t)>& has_glyph) {
    const std::string name = DisplayName(notice);
    for (const char32_t cp : DecodeUtf8(name)) {
        if (cp == 0xFFFD || (cp >= 0x20 && !has_glyph(cp))) {
            return "Trophy " + std::to_string(notice.id);
        }
    }
    return name;
}


inline constexpr int kChimeRate = 48000;

// The built-in chime: an original synthesized bell arpeggio (G5, B5, D6, G6) with soft partials, mono float samples.
inline std::vector<float> SynthesizeChime(int rate = kChimeRate) {
    constexpr float kPi = 3.14159265358979f;
    constexpr float kNotes[] = {783.99f, 987.77f, 1174.66f, 1567.98f};
    constexpr float kStep = 0.085f, kLength = 1.35f;
    const size_t count = size_t(float(rate) * (kStep * 3.0f + kLength));
    std::vector<float> samples(count, 0.0f);
    for (size_t n = 0; n < std::size(kNotes); ++n) {
        const size_t start = size_t(float(rate) * kStep * float(n));
        const float level = n + 1 == std::size(kNotes) ? 0.30f : 0.22f;
        for (size_t i = 0; start + i < count; ++i) {
            const float t = float(i) / float(rate);
            const float attack = std::min(t / 0.004f, 1.0f);
            const float decay = std::exp(-t * 3.2f);
            const float f = kNotes[n];
            const float tone = std::sin(2 * kPi * f * t) + 0.32f * std::sin(2 * kPi * f * 2.0f * t) * std::exp(-t * 4.0f) +
                               0.12f * std::sin(2 * kPi * f * 3.01f * t) * std::exp(-t * 7.0f);
            samples[start + i] += level * attack * decay * tone;
        }
    }
    const size_t fade = size_t(float(rate) * 0.05f);
    for (size_t i = 0; i < fade && i < count; ++i) {
        samples[count - 1 - i] *= float(i) / float(fade);
    }
    for (float& s : samples) {
        s = std::clamp(s, -1.0f, 1.0f);
    }
    return samples;
}

inline float VolumeGain(const Settings& settings) {
    return settings.sound ? float(std::clamp(settings.volume_percent, 0, 100)) / 100.0f : 0.0f;
}

} // namespace dcp::trophies::notice
