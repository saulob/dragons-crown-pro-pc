// Trophy notifications: settings, queue, timing, layout, text, chime and drawing. Headless: no window, no audio device.
#include <SDL3/SDL.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <unistd.h>

#include "imgui.h"
#include "trophies/trophy_notice.h"
#include "trophies/trophy_notice_draw.h"
#include "trophies/trophy_sound.h"

namespace fs = std::filesystem;
using namespace dcp::trophies;
using namespace dcp::trophies::notice;

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* what, int line) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::printf("FAIL line %d: %s\n", line, what);
    }
}
#define CHECK(condition) Check((condition), #condition, __LINE__)

std::string ReadAll(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

void WriteAll(const fs::path& path, const std::string& data) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << data;
}

Notice Real(int id, Grade grade = Grade::kBronze, const char* np = "NPWR00001_00") {
    Notice notice;
    notice.id = id;
    notice.grade = grade;
    notice.name = "Trophy " + std::string(1, char('A' + id % 26));
    notice.np_comm_id = np;
    return notice;
}

void TestSettings() {
    const Settings defaults;
    CHECK(defaults.enabled && defaults.position == Position::kTopRight && defaults.duration_seconds == 5 &&
          defaults.size_percent == 100 && defaults.sound && defaults.volume_percent == 70);
    Settings parsed;
    for (const DefaultValue& d : kDefaults) {
        CHECK(IsSettingKey(d.key) && IsValidSetting(d.key, d.value) && ApplySetting(parsed, d.key, d.value));
    }
    CHECK(parsed.enabled == defaults.enabled && parsed.position == defaults.position &&
          parsed.duration_seconds == defaults.duration_seconds && parsed.size_percent == defaults.size_percent &&
          parsed.sound == defaults.sound && parsed.volume_percent == defaults.volume_percent);

    for (const PositionChoice& choice : kPositions) {
        CHECK(ParsePosition(choice.key) == choice.value && PositionKey(choice.value) == choice.key);
    }
    CHECK(!ParsePosition("middle") && !ParsePosition("") && !ParsePosition("TOP_RIGHT"));
    CHECK(ParseDuration("3") == 3 && ParseDuration("10") == 10 && !ParseDuration("2") && !ParseDuration("11") &&
          !ParseDuration("-5") && !ParseDuration("5.5") && !ParseDuration("") && !ParseDuration("99999"));
    CHECK(ParseSize("75") == 75 && ParseSize("150") == 150 && !ParseSize("80") && !ParseSize("200") && !ParseSize("abc"));
    CHECK(ParseVolume("0") == 0 && ParseVolume("100") == 100 && ParseVolume("70") == 70 && !ParseVolume("71") &&
          !ParseVolume("101") && !ParseVolume("-10"));
    CHECK(IsValidSetting(kEnabledKey, "off") && !IsValidSetting(kEnabledKey, "maybe") && IsValidSetting("vsync", "banana"));
    CHECK(!IsSettingKey("trophy_notification") && !ApplySetting(parsed, "vsync", "1"));

    Settings changed;
    CHECK(ApplySetting(changed, kPositionKey, "bottom_center") && changed.position == Position::kBottomCenter);
    CHECK(ApplySetting(changed, kDurationKey, "8") && changed.duration_seconds == 8);
    CHECK(ApplySetting(changed, kEnabledKey, "0") && !changed.enabled);
    // An invalid value falls back to the default, never to a clamped or partial value.
    CHECK(ApplySetting(changed, kPositionKey, "nowhere") && changed.position == Position::kTopRight);
    CHECK(ApplySetting(changed, kDurationKey, "60") && changed.duration_seconds == 5);
    CHECK(ApplySetting(changed, kSizeKey, "1000") && changed.size_percent == 100);
    CHECK(ApplySetting(changed, kVolumeKey, "250") && changed.volume_percent == 70);
    CHECK(ApplySetting(changed, kSoundKey, "") && changed.sound);
    Settings muted;
    muted.sound = false;
    CHECK(VolumeGain(muted) == 0.0f && VolumeGain(defaults) > 0.69f && VolumeGain(defaults) < 0.71f);
    muted.sound = true;
    muted.volume_percent = 0;
    CHECK(VolumeGain(muted) == 0.0f);
}

void TestTimeline() {
    const int64_t total = TotalMs(5);
    CHECK(total == 5000 && TotalMs(1) == 3000 && TotalMs(99) == 10000);
    CHECK(kEnterMs >= 350 && kEnterMs <= 500 && kExitMs >= 350 && kExitMs <= 500);
    Frame f = FrameAt(0, total);
    CHECK(f.phase == Phase::kEnter && f.visibility == 0.0f);
    f = FrameAt(kEnterMs / 2, total);
    CHECK(f.phase == Phase::kEnter && f.visibility > 0.5f && f.visibility < 1.0f && f.glow > 0.0f);
    f = FrameAt(kEnterMs, total);
    CHECK(f.phase == Phase::kHold && f.visibility == 1.0f);
    f = FrameAt(2500, total);
    CHECK(f.phase == Phase::kHold && f.visibility == 1.0f && f.glow == 0.0f && f.sheen < 0.0f);
    f = FrameAt(total - kExitMs, total);
    CHECK(f.phase == Phase::kExit && f.visibility == 1.0f);
    f = FrameAt(total - kExitMs / 2, total);
    CHECK(f.phase == Phase::kExit && f.visibility > 0.0f && f.visibility < 0.9f);
    CHECK(FrameAt(total, total).phase == Phase::kDone && FrameAt(total + 1, total).phase == Phase::kDone);
    CHECK(FrameAt(-50, total).phase == Phase::kEnter);

    float previous = -1.0f;
    bool rising = true;
    for (int64_t t = 0; t < kEnterMs; t += 7) {
        const float v = FrameAt(t, total).visibility;
        rising &= v >= previous;
        previous = v;
    }
    CHECK(rising);
    previous = 2.0f;
    bool falling = true;
    for (int64_t t = total - kExitMs; t < total; t += 7) {
        const float v = FrameAt(t, total).visibility;
        falling &= v <= previous;
        previous = v;
    }
    CHECK(falling);

    // Leaving early starts from where the card was, never jumps back to fully shown.
    const float mid_enter = FrameAt(100, total).visibility;
    const Frame leaving = FrameAt(101, total, 100, mid_enter);
    CHECK(leaving.phase == Phase::kExit && leaving.visibility <= mid_enter);
    CHECK(FrameAt(100 + kExitMs, total, 100, mid_enter).phase == Phase::kDone);
    CHECK(FrameAt(100, total, 100, 0.0f).phase == Phase::kDone);
}

// One notice run at a given frame rate: the times its phases change and when it ends.
struct Run {
    int64_t hold_at = -1, exit_at = -1, done_at = -1;
    int started = 0;
};

Run Simulate(double fps) {
    Queue queue;
    const Settings settings;
    queue.Push(Real(1));
    Run run;
    const double step = 1000.0 / fps;
    for (double t = 0; t < 7000; t += step) {
        const int64_t now = int64_t(t);
        const Queue::Step s = queue.Advance(now, settings);
        run.started += s.started ? 1 : 0;
        if (s.notice && s.frame.phase == Phase::kHold && run.hold_at < 0) run.hold_at = now;
        if (s.notice && s.frame.phase == Phase::kExit && run.exit_at < 0) run.exit_at = now;
        if (!s.notice && run.done_at < 0 && run.started) run.done_at = now;
    }
    return run;
}

void TestFrameRateIndependence() {
    for (const double fps : {30.0, 60.0, 90.0, 120.0, 144.0, 165.0, 240.0, 1000.0}) {
        const Run run = Simulate(fps);
        const double frame = 1000.0 / fps + 1.0;
        CHECK(run.started == 1);
        CHECK(run.hold_at >= kEnterMs && run.hold_at <= kEnterMs + frame);
        CHECK(run.exit_at >= 5000 - kExitMs && run.exit_at <= 5000 - kExitMs + frame);
        CHECK(run.done_at >= 5000 && run.done_at <= 5000 + frame);
    }
    // The time the game takes between frames never stretches a notice: a 2 s stall ends it on time.
    Queue queue;
    const Settings settings;
    queue.Push(Real(1));
    queue.Advance(0, settings);
    CHECK(queue.Advance(2000, settings).frame.phase == Phase::kHold);
    CHECK(queue.Advance(5000, settings).notice == nullptr && !queue.Busy());
}

void TestQueue() {
    const Settings settings;
    {
        Queue queue;
        for (int id : {7, 3, 9}) {
            CHECK(queue.Push(Real(id)));
        }
        CHECK(queue.Pending() == 3);
        std::vector<int> order;
        std::vector<int64_t> shown_ms(10, 0);
        int starts = 0;
        for (int64_t now = 0; now < 20000; now += 16) {
            const Queue::Step s = queue.Advance(now, settings);
            if (s.started) {
                order.push_back(s.notice->id);
                ++starts;
            }
            if (s.notice) {
                shown_ms[size_t(s.notice->id)] += 16;
            }
        }
        CHECK((order == std::vector<int>{7, 3, 9}) && starts == 3);
        for (int id : {7, 3, 9}) {
            CHECK(shown_ms[size_t(id)] >= 4980 && shown_ms[size_t(id)] <= 5020);
        }
        CHECK(!queue.Busy());
    }
    {
        // A notice arriving during another waits: the first is never cut short.
        Queue queue;
        queue.Push(Real(1));
        queue.Advance(0, settings);
        queue.Push(Real(2));
        const Queue::Step mid = queue.Advance(1000, settings);
        CHECK(mid.notice && mid.notice->id == 1 && !mid.started);
        const Queue::Step next = queue.Advance(5000, settings);
        CHECK(next.notice && next.notice->id == 2 && next.started);
    }
    {
        // The last trophy, then the Platinum it completes, in that order.
        Queue queue;
        queue.Push(Real(4, Grade::kBronze));
        queue.Push(Real(0, Grade::kPlatinum));
        CHECK(queue.Advance(0, settings).notice->grade == Grade::kBronze);
        const Queue::Step platinum = queue.Advance(5000, settings);
        CHECK(platinum.started && platinum.notice->grade == Grade::kPlatinum);
    }
    {
        Queue queue;
        CHECK(queue.Push(Real(5)) && !queue.Push(Real(5)));
        CHECK(queue.Push(Real(5, Grade::kBronze, "NPWR00002_00")));
        queue.Advance(0, settings);
        queue.Advance(5000, settings);
        queue.Advance(10000, settings);
        CHECK(!queue.Push(Real(5)));
        CHECK(queue.Push(SampleNotice(Grade::kGold)) && queue.Push(SampleNotice(Grade::kGold)));
    }
    {
        // Samples are never remembered as shown: the real trophy with the same id still appears.
        Queue queue;
        Notice sample = SampleNotice(Grade::kBronze);
        sample.id = 3;
        sample.np_comm_id = "NPWR00001_00";
        CHECK(queue.Push(sample) && queue.Push(Real(3)));
        CHECK(sample.synthetic && !Real(3).synthetic);
    }
    {
        Queue queue;
        int accepted = 0;
        for (int i = 0; i < 100; ++i) {
            accepted += queue.Push(SampleNotice(Grade::kBronze)) ? 1 : 0;
        }
        CHECK(accepted == int(Queue::kMaxPending) && queue.Pending() == Queue::kMaxPending);
        Settings off;
        off.enabled = false;
        queue.Advance(0, off);
        CHECK(!queue.Busy());
    }
}

void TestDisabling() {
    Settings settings;
    Queue queue;
    queue.Push(Real(1));
    queue.Push(Real(2));
    queue.Push(Real(3));
    queue.Advance(0, settings);
    queue.Advance(1500, settings);
    settings.enabled = false;
    const Queue::Step leaving = queue.Advance(1600, settings);
    CHECK(leaving.notice && leaving.notice->id == 1 && leaving.frame.phase == Phase::kExit && queue.Pending() == 0);
    CHECK(queue.Advance(1600 + kExitMs, settings).notice == nullptr && !queue.Busy());
    // Notices that arrive while Off are dropped by the next step, not kept for later.
    queue.Push(Real(4));
    queue.Advance(3000, settings);
    settings.enabled = true;
    CHECK(queue.Advance(3100, settings).notice == nullptr && !queue.Busy());

    // Disabled during the entrance: the exit starts from the partly shown card.
    Queue entering;
    settings.enabled = true;
    entering.Push(Real(1));
    entering.Advance(0, settings);
    entering.Advance(100, settings);
    settings.enabled = false;
    const float at_leave = FrameAt(116, TotalMs(5)).visibility;
    const Queue::Step after = entering.Advance(116, settings);
    CHECK(after.notice && after.frame.phase == Phase::kExit && after.frame.visibility <= at_leave && at_leave < 1.0f);
    CHECK(entering.Advance(117, settings).frame.visibility < at_leave);
    CHECK(entering.Advance(116 + kExitMs, settings).notice == nullptr);
}

void TestSettingChangeDuringNotice() {
    Settings settings;
    Queue queue;
    queue.Push(Real(1));
    queue.Push(Real(2));
    queue.Advance(0, settings);
    settings.duration_seconds = 10;
    settings.position = Position::kBottomLeft;
    settings.size_percent = 150;
    CHECK(queue.Advance(4999, settings).notice->id == 1);
    const Queue::Step second = queue.Advance(5000, settings);
    CHECK(second.started && second.notice->id == 2);
    CHECK(queue.Advance(5000 + 9000, settings).notice->id == 2);
    CHECK(queue.Advance(5000 + 10000, settings).notice == nullptr);
}

void TestLayout() {
    struct Screen {
        float w, h;
    };
    const Screen screens[] = {{1280, 720},  {1920, 1080}, {2560, 1440}, {3840, 2160}, {1920, 1200},
                              {2560, 1080}, {3440, 1440}, {5120, 1440}, {640, 360},   {800, 1280}};
    for (const Screen& screen : screens) {
        const Rect area{0, 0, screen.w, screen.h};
        for (const PositionChoice& choice : kPositions) {
            for (const int size : kSizes) {
                for (const float text : {0.0f, 180.0f, 5000.0f}) {
                    const Layout l = ComputeLayout(area, size, choice.value, text);
                    const bool inside = l.card.x0 >= area.x0 && l.card.y0 >= area.y0 && l.card.x1 <= area.x1 + 0.01f &&
                                        l.card.y1 <= area.y1 + 0.01f;
                    CHECK(inside);
                    CHECK(std::abs(l.icon.Width() - l.icon.Height()) < 0.01f);
                    CHECK(l.icon.x0 > l.card.x0 && l.icon.x1 < l.text_x && l.text_x < l.text_right && l.text_right < l.card.x1);
                    CHECK(l.icon.y0 > l.card.y0 && l.icon.y1 < l.card.y1);
                    CHECK(l.name_px >= l.label_px && l.label_px > 0.0f);
                    const bool top = IsTop(choice.value);
                    CHECK(top ? l.card.y0 < screen.h * 0.5f : l.card.y1 > screen.h * 0.5f);
                    if (IsCentered(choice.value)) {
                        CHECK(std::abs((l.card.x0 + l.card.x1) * 0.5f - screen.w * 0.5f) < 1.0f);
                        CHECK(l.slide_x == 0.0f && (top ? l.slide_y < 0.0f : l.slide_y > 0.0f));
                    } else {
                        CHECK(IsLeft(choice.value) ? l.card.x0 < screen.w * 0.5f : l.card.x1 > screen.w * 0.5f);
                        CHECK(l.slide_y == 0.0f && (IsLeft(choice.value) ? l.slide_x < 0.0f : l.slide_x > 0.0f));
                    }
                }
            }
        }
    }
    // The same card on any width: its proportions follow the height, so ultrawide never stretches it.
    const Layout normal = ComputeLayout({0, 0, 1920, 1080}, 100, Position::kTopRight, 200);
    const Layout wide = ComputeLayout({0, 0, 5120, 1080}, 100, Position::kTopRight, 200);
    CHECK(std::abs(normal.card.Width() - wide.card.Width()) < 0.01f && std::abs(normal.card.Height() - wide.card.Height()) < 0.01f);
    const Layout big = ComputeLayout({0, 0, 1920, 1080}, 150, Position::kTopRight, 200);
    const Layout small = ComputeLayout({0, 0, 1920, 1080}, 75, Position::kTopRight, 200);
    CHECK(std::abs(big.card.Height() / normal.card.Height() - 1.5f) < 0.01f &&
          std::abs(small.card.Height() / normal.card.Height() - 0.75f) < 0.01f);
    const Layout uhd = ComputeLayout({0, 0, 3840, 2160}, 100, Position::kTopRight, 200);
    CHECK(std::abs(uhd.card.Height() / normal.card.Height() - 2.0f) < 0.01f);

    // A frame counter in the same corner pushes the card below it; at the bottom, above it.
    const Rect fps{1700, 20, 1900, 60};
    const Layout below = ComputeLayout({0, 0, 1920, 1080}, 100, Position::kTopRight, 200, {fps});
    CHECK(!below.card.Overlaps(fps) && below.card.y0 >= fps.y1);
    const Rect bottom_fps{1700, 1020, 1900, 1060};
    const Layout above = ComputeLayout({0, 0, 1920, 1080}, 100, Position::kBottomRight, 200, {bottom_fps});
    CHECK(!above.card.Overlaps(bottom_fps) && above.card.y1 <= bottom_fps.y0);
    const Layout elsewhere = ComputeLayout({0, 0, 1920, 1080}, 100, Position::kTopLeft, 200, {fps});
    CHECK(elsewhere.card.y0 == ComputeLayout({0, 0, 1920, 1080}, 100, Position::kTopLeft, 200).card.y0);
    // A panel taller than the room left still leaves the card on screen.
    const Layout crowded = ComputeLayout({0, 0, 1280, 720}, 150, Position::kTopRight, 200, {Rect{0, 0, 1280, 700}});
    CHECK(crowded.card.y1 <= 720.01f && crowded.card.y0 >= 0.0f);
    // An offset area (the launcher's viewport) keeps the card inside it.
    const Layout offset = ComputeLayout({100, 50, 1100, 750}, 150, Position::kBottomLeft, 400);
    CHECK(offset.card.x0 >= 100 && offset.card.y1 <= 750.01f);
}

void TestText() {
    const auto bytes = [](const std::string& text) { return float(text.size()); };
    CHECK(FitText("Short", 10.0f, bytes) == "Short");
    const std::string fitted = FitText("A very long trophy name", 10.0f, bytes);
    CHECK(fitted.size() <= 10 && fitted.substr(fitted.size() - 3) == "\xE2\x80\xA6" && fitted.rfind("A very", 0) == 0);
    const std::string accents = "\xC3\x89\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9"; // seven two-byte letters
    const std::string cut = FitText(accents, 8.0f, bytes);
    const std::string body = cut.substr(0, cut.size() - 3);
    CHECK(body.size() % 2 == 0 && body.size() <= 5 + 1);
    CHECK(FitText("Anything", 0.0f, bytes) == "\xE2\x80\xA6");

    CHECK((DecodeUtf8("A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x8F\x86") == std::vector<char32_t>{U'A', 0xE9, 0x20AC, 0x1F3C6}));
    CHECK((DecodeUtf8("\xC3") == std::vector<char32_t>{0xFFFD}));
    CHECK((DecodeUtf8("\xFFok") == std::vector<char32_t>{0xFFFD, U'o', U'k'}));

    Notice notice = Real(12);
    notice.name = "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB7"; // Cyrillic
    const auto latin_only = [](char32_t cp) { return cp < 0x250; };
    CHECK(DrawableName(notice, latin_only) == "Trophy 12");
    CHECK(DrawableName(notice, [](char32_t) { return true; }) == notice.name);
    notice.name.clear();
    CHECK(DisplayName(notice) == "Trophy 12" && DrawableName(notice, latin_only) == "Trophy 12");
    notice.name = "Bad \xFF byte";
    CHECK(DrawableName(notice, [](char32_t) { return true; }) == "Trophy 12");

    const Notice sample = SampleNotice(Grade::kPlatinum, "icon.png");
    CHECK(sample.synthetic && sample.grade == Grade::kPlatinum && sample.icon == "icon.png" &&
          sample.name == "Platinum Trophy (Preview)" && sample.np_comm_id.empty());
    CHECK(std::string(GradeLabel(Grade::kUnknown)).empty() && std::string(GradeLabel(Grade::kSilver)) == "Silver");
}

void TestChime() {
    const std::vector<float> chime = SynthesizeChime();
    CHECK(chime.size() > size_t(kChimeRate) && chime.size() < size_t(kChimeRate) * 2);
    float peak = 0.0f;
    for (const float s : chime) {
        peak = std::max(peak, std::abs(s));
    }
    CHECK(peak > 0.1f && peak <= 1.0f && std::abs(chime.front()) < 0.01f && chime.back() == 0.0f);
    const Sound built_in = BuiltInSound();
    CHECK(built_in.spec.format == SDL_AUDIO_F32 && built_in.spec.channels == 1 && built_in.spec.freq == kChimeRate &&
          built_in.data.size() == chime.size() * sizeof(float));
}

std::string WavBytes(int rate, int seconds_tenths) {
    const uint32_t frames = uint32_t(rate) * uint32_t(seconds_tenths) / 10u;
    const uint32_t data = frames * 2u;
    std::string out = "RIFF";
    const auto u32 = [&out](uint32_t v) { for (int i = 0; i < 4; ++i) out += char((v >> (8 * i)) & 0xFF); };
    const auto u16 = [&out](uint16_t v) { out += char(v & 0xFF); out += char(v >> 8); };
    u32(36 + data);
    out += "WAVEfmt ";
    u32(16);
    u16(1);
    u16(1);
    u32(uint32_t(rate));
    u32(uint32_t(rate) * 2u);
    u16(2);
    u16(16);
    out += "data";
    u32(data);
    out.append(data, '\0');
    return out;
}

void TestSound(const fs::path& base) {
    Sound sound;
    CHECK(!LoadCustomSound((base / "missing.wav").string(), sound) && sound.data.empty());
    WriteAll(base / "garbage.wav", "RIFF this is not a wave file");
    CHECK(!LoadCustomSound((base / "garbage.wav").string(), sound));
    WriteAll(base / "empty.wav", "");
    CHECK(!LoadCustomSound((base / "empty.wav").string(), sound));
    WriteAll(base / "chime.wav", WavBytes(22050, 3));
    CHECK(LoadCustomSound((base / "chime.wav").string(), sound) && sound.spec.freq == 22050 && sound.spec.channels == 1 &&
          sound.data.size() == 22050u * 3u / 10u * 2u);
    WriteAll(base / "long.wav", WavBytes(8000, 120));
    CHECK(!LoadCustomSound((base / "long.wav").string(), sound));

    // The game's player never starts SDL audio itself: without it (or with audio off) nothing plays and nothing fails.
    CHECK(!SDL_WasInit(SDL_INIT_AUDIO));
    {
        SoundPlayer player(false);
        player.SetCustomFile((base / "chime.wav").string());
        CHECK(!player.Play(0.7f) && !player.Play(0.0f));
        player.Close();
        CHECK(!player.Play(0.7f));
    }
    CHECK(!SDL_WasInit(SDL_INIT_AUDIO));
    SoundPlayer muted(true);
    CHECK(!muted.Play(0.0f) && !SDL_WasInit(SDL_INIT_AUDIO));
}

struct ImGuiRig {
    ImGuiContext* context = ImGui::CreateContext();
    ImGuiRig() {
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.DisplaySize = ImVec2(1920.0f, 1080.0f);
        io.DeltaTime = 1.0f / 60.0f;
        unsigned char* pixels = nullptr;
        int width = 0, height = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    }
    ~ImGuiRig() { ImGui::DestroyContext(context); }
};

void TestDrawing() {
    ImGuiRig rig;
    ImGui::NewFrame();
    ImFont* font = ImGui::GetFont();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const Rect area{0, 0, 1920, 1080};
    const Settings settings;
    const Frame shown = FrameAt(2000, 5000);
    const Frame entering = FrameAt(200, 5000);
    for (const Grade grade : {Grade::kBronze, Grade::kSilver, Grade::kGold, Grade::kPlatinum, Grade::kUnknown}) {
        Notice notice = Real(3, grade);
        const Card card = PrepareCard(font, area, settings, notice, kEarnedText, GradeLabel(grade));
        CHECK(card.grade_label.empty() == (grade == Grade::kUnknown));
        const int before = dl->VtxBuffer.Size;
        DrawCard(dl, font, card, shown, nullptr);
        CHECK(dl->VtxBuffer.Size > before);
        const int mid = dl->VtxBuffer.Size;
        DrawCard(dl, font, card, entering, nullptr);
        CHECK(dl->VtxBuffer.Size > mid);
    }
    const ImTextureRef fake_icon(ImTextureID(1));
    const Card with_icon = PrepareCard(font, area, settings, Real(1, Grade::kGold), kEarnedText, "Gold");
    const int cmd_before = dl->CmdBuffer.Size;
    DrawCard(dl, font, with_icon, shown, &fake_icon);
    CHECK(dl->CmdBuffer.Size > cmd_before);

    Notice long_name = Real(9, Grade::kGold);
    long_name.name = std::string(400, 'W');
    const Card fitted = PrepareCard(font, area, settings, long_name, kEarnedText, "Gold");
    const Layout& l = fitted.layout;
    CHECK(TextWidth(font, l.name_px, fitted.name) <= l.text_right - l.text_x + 0.5f);
    CHECK(fitted.name.size() < long_name.name.size() && fitted.name.substr(fitted.name.size() - 3) == "\xE2\x80\xA6");
    CHECK(l.card.x1 <= area.x1 && l.card.Width() <= 520.0f * l.unit + 0.5f);

    Notice japanese = Real(5, Grade::kSilver);
    japanese.name = "\xE3\x83\x88\xE3\x83\xAD\xE3\x83\x95\xE3\x82\xA3\xE3\x83\xBC";
    CHECK(PrepareCard(font, area, settings, japanese, kEarnedText, "Silver").name == "Trophy 5");

    const int hidden_before = dl->VtxBuffer.Size;
    DrawCard(dl, font, with_icon, FrameAt(5000, 5000), &fake_icon);
    CHECK(dl->VtxBuffer.Size == hidden_before);
    ImGui::Render();
    CHECK(Fade(IM_COL32(10, 20, 30, 200), 0.5f) == IM_COL32(10, 20, 30, 100) && Fade(IM_COL32_WHITE, 2.0f) == IM_COL32_WHITE);
}

bool Contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

void TestIntegration() {
    const fs::path source(DCP_SOURCE_DIR);
    const std::string overlay = ReadAll(source / "gpu" / "shim" / "dcp_overlay.cpp");
    const std::string trophy_overlay = ReadAll(source / "gpu" / "shim" / "dcp_trophy_overlay.cpp");
    const std::string notice_header = ReadAll(source / "src" / "trophies" / "trophy_notice.h");
    const std::string service = ReadAll(source / "src" / "trophies" / "trophy_service.cpp");
    const std::string page = ReadAll(source / "launcher" / "trophy_page.cpp");

    // Polled every presented frame before deciding whether to draw, so notices drain even with nothing on screen.
    const size_t begin = overlay.find("bool BeginPresent()");
    CHECK(begin != std::string::npos && overlay.find("DcpTrophyOverlay::Poll();", begin) < overlay.find("return Visible();", begin));
    CHECK(overlay.find("DcpTrophyOverlay::PrepareTextures();") < overlay.find("new_frame();\n    ImGui::NewFrame();"));
    CHECK(overlay.find("DcpTrophyOverlay::Draw(") < overlay.find("ImGui::Render();", overlay.find("void BuildFrame")));
    CHECK(Contains(overlay, "DcpTrophyOverlay::Visible());"));

    // Presentation only: never unlocks, saves or talks to the network; icons and sound stay off the unlock thread.
    for (const std::string* text : {&trophy_overlay, &page}) {
        CHECK(!Contains(*text, "trophy_runtime_unlock") && !Contains(*text, "UnlockTrophy") && !Contains(*text, ".Save(") &&
              !Contains(*text, "runtime_online"));
    }
    CHECK(Contains(trophy_overlay, "WantDestroyNextFrame = true") && Contains(trophy_overlay, "UnregisterUserTexture") &&
          Contains(trophy_overlay, "IM_DELETE(texture)"));
    for (const std::string* text : {&trophy_overlay, &notice_header}) {
        CHECK(!Contains(*text, "std::thread") && !Contains(*text, "sleep") && !Contains(*text, "Sleep(") &&
              !Contains(*text, "detach"));
    }
    CHECK(!Contains(service, "imgui") && !Contains(service, "SDL") && !Contains(service, "DecodeRgba"));
    CHECK(!Contains(notice_header, "#include \"imgui") && !Contains(notice_header, "#include <SDL"));
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const fs::path base = fs::temp_directory_path() / ("dcp_trophy_notice_tests_" + std::to_string(getpid()));
    if (base.filename().string().rfind("dcp_trophy_notice_tests_", 0) != 0 || base.parent_path() != fs::temp_directory_path()) {
        std::printf("refusing temporary folder %s\n", base.string().c_str());
        return 2;
    }
    fs::remove_all(base);
    fs::create_directories(base);

    TestSettings();
    TestTimeline();
    TestFrameRateIndependence();
    TestQueue();
    TestDisabling();
    TestSettingChangeDuringNotice();
    TestLayout();
    TestText();
    TestChime();
    TestSound(base);
    TestDrawing();
    TestIntegration();

    std::error_code ec;
    fs::remove_all(base, ec);
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
