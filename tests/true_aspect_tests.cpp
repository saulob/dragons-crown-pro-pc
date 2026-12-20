// True Aspect Ratio: the production hooks run on a synthetic game image and pass banks of real target sizes, and the
// tests measure where the committed sets draw. Run with --require-images, missing local game data fails the suite.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string>
#include <vector>

#include "advanced_camera.h"
#include "camera_fixture.h"
#include "dcp_narrow_water_reader.h"
#include "dcp_pad_buttons.h"
#include "dcp_resolution.h"
#include "dcp_touchscreen.h"
#include "dcp_ultrawide_sides.h"
#include "guest_hook.h"
#include "pass_points.h"
#include "ultrawide_hooks.h"

namespace {

using namespace camera_fixture;

int g_checks = 0, g_failures = 0;
bool g_require_images = false;

void Check(bool ok, const char* what, int line) {
    ++g_checks;
    if (ok) return;
    if (++g_failures <= 60) std::printf("FAIL line %d: %s\n", line, what);
}
#define CHECK(condition) Check((condition), #condition, __LINE__)

struct Target {
    int width, height;
};

// Screens of 4:3, 16:10 and 5:4 handhelds and monitors, then shapes between and past them.
constexpr Target kNarrow[] = {{640, 480},   {800, 600},  {960, 720},   {1024, 768},  {1280, 960},  {1440, 1080},
                              {1600, 1200}, {1920, 1440}, {1280, 800},  {1920, 1200}, {2560, 1600}, {1280, 1024},
                              {1368, 1024}, {2160, 1620}, {2000, 1200}, {1080, 1080}, {1080, 1920}};
constexpr Target kListed[] = {{1280, 800}, {1280, 960}, {1280, 1024}};

float GrowthOf(Target target) {
    return float(target.height) * 16.0f / (float(target.width) * 9.0f);
}

constexpr uint32_t kPassesPerView = 0x2b, kPlayfield = 0x10, kFarLayer = 5, kHud = 0x26, kPointer = 0x28, kPixels = 0x29;
constexpr float kFarParallax = 0.5f;

int g_mode = ADVANCED_CAMERA_ORIGINAL, g_zoom = ADVANCED_CAMERA_ZOOM_DYNAMIC;
int Mode() { return g_mode; }
int Zoom() { return g_zoom; }

void ResetCamera(int mode, int zoom) {
    g_mode = mode, g_zoom = zoom;
    advanced_camera_reset();
    advanced_camera_set_settings_source(Mode, Zoom);
    advanced_camera_set_controller_vtable(0);
}

AdvancedCameraPoint Through(const uint8_t* matrix, float x, float y) {
    float m[16];
    std::memcpy(m, matrix, sizeof(m));
    return {x * m[0] + y * m[4] + m[12], x * m[1] + y * m[5] + m[13]};
}

bool Close(AdvancedCameraPoint a, AdvancedCameraPoint b, float distance) {
    return std::fabs(a.x - b.x) <= distance && std::fabs(a.y - b.y) <= distance;
}

// The game's passes of two views on a target of any size, as its view build and pass setup leave them: the 812 x 456
// world canvas, the 1280 x 720 screen canvas and the target's own pixels.
struct Bank {
    static constexpr size_t kPass = 0xb30, kCopied = 0x2a8, kCount = kPassesPerView * 2;
    Target target;
    Block memory{kCount * kPass};

    Bank(Target size, const AdvancedCameraView& view) : target(size) { Build(view); }

    uint8_t* Pass(uint32_t layer) { return memory.data() + layer * kPass; }
    uint8_t* Set(uint32_t layer) { return Pass(layer) + 0x2b0 + 0x2d0; }

    static void Multiply(const float a[16], const float b[16], float out[16]) {
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) {
                out[r * 4 + c] = 0;
                for (int k = 0; k < 4; ++k) out[r * 4 + c] += a[r * 4 + k] * b[k * 4 + c];
            }
    }

    void Build(const AdvancedCameraView& view) {
        const float w = float(target.width), h = float(target.height);
        const float window[16] = {w / 2, 0, 0, 0, 0, -h / 2, 0, 0, 0, 0, 1, 0, w / 2, h / 2, 0, 1};
        const float viewport[4] = {0, 0, w, h};
        for (uint32_t layer = 0; layer < kCount; ++layer) {
            const uint32_t id = layer % kPassesPerView;
            uint8_t* pass = Pass(layer);
            std::memset(pass, 0, kPass);
            pass[0xb20] = 1;
            float look[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
            float canvas[16] = {2 / 1280.0f, 0, 0, 0, 0, -2 / 720.0f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
            if (id == kPixels) {
                canvas[0] = 2 / w, canvas[5] = -2 / h, canvas[12] = -1, canvas[13] = 1;
            } else if (ultrawide_is_world_pass(id)) {
                canvas[0] = 2 / 812.0f, canvas[5] = -2 / 456.0f;
                if (id) {
                    const float scale = 456.0f / (view.bottom - view.top), parallax = id == kFarLayer ? kFarParallax : 1.0f;
                    look[0] = look[5] = scale;
                    look[12] = -view.centre.x * parallax * scale, look[13] = -view.centre.y * parallax * scale;
                }
            }
            float both[16], forward[16];
            Multiply(look, canvas, both);
            Multiply(both, window, forward);
            const float inverse[16] = {1 / forward[0], 0, 0, 0, 0, 1 / forward[5], 0, 0, 0, 0, 1, 0,
                                       -forward[12] / forward[0], -forward[13] / forward[5], 0, 1};
            std::memcpy(pass + 0x100, canvas, sizeof(canvas));
            std::memcpy(pass + 0x140, look, sizeof(look));
            std::memcpy(pass + 0x180, window, sizeof(window));
            std::memcpy(pass + 0x1c0, both, sizeof(both));
            std::memcpy(pass + 0x200, forward, sizeof(forward));
            std::memcpy(pass + 0x240, inverse, sizeof(inverse));
            std::memcpy(pass + 0x284, viewport, sizeof(viewport));
        }
    }

    // The frame commit: each pass is copied into its set, then the hook runs.
    void Commit() {
        for (uint32_t layer = 0; layer < kCount; ++layer) {
            std::memcpy(Set(layer), Pass(layer), kCopied);
            GuestRegs regs{};
            regs.rbx = memory.address();
            regs.r13 = uint64_t(layer) * kPass;
            ultrawide_commit_hook(&regs);
        }
    }

    // The target pixel where the executor puts a point of a pass.
    AdvancedCameraPoint Drawn(uint32_t layer, float x, float y) {
        const uint8_t* set = Set(layer);
        const AdvancedCameraPoint clip = Through(set + 0x1c0, x, y);
        float v[4];
        std::memcpy(v, set + 0x284, sizeof(v));
        return {v[0] + (clip.x + 1) * 0.5f * (v[2] - v[0]), v[1] + (1 - clip.y) * 0.5f * (v[3] - v[1])};
    }

    UltrawideRows Viewport(uint32_t layer) { return {Get<float>(Set(layer), 0x288), Get<float>(Set(layer), 0x290)}; }

    bool SetIsNative(uint32_t layer) { return std::memcmp(Set(layer), Pass(layer), kCopied) == 0; }

    std::vector<uint8_t> OwnPasses() {
        std::vector<uint8_t> own;
        for (uint32_t layer = 0; layer < kCount; ++layer) own.insert(own.end(), Pass(layer), Pass(layer) + kCopied);
        return own;
    }
};

const UltrawideRecord& Record() {
    return ultrawide_records[0];
}

// An image with the record's sites and the code its handlers rely on.
std::vector<uint8_t> SyntheticImage() {
    const UltrawideRecord& record = Record();
    std::vector<uint8_t> image(size_t(record.image.size) + ultrawide_hooks_stub_bytes(), 0);
    GuestHook hooks[ULTRAWIDE_HOOK_COUNT];
    ultrawide_record_hooks(&record, hooks);
    for (const GuestHook& hook : hooks) std::memcpy(image.data() + hook.offset, hook.original, hook.length);
    const auto bytes = [&](uint32_t at, std::initializer_list<uint8_t> values) {
        std::copy(values.begin(), values.end(), image.data() + at);
    };
    for (const uint32_t call : {record.widget_draw_call, record.map_draw_call, record.facility_draw_call}) {
        image[call] = 0xe8;
        Put<int32_t>(image.data(), call + 1, int32_t(record.model_draw) - int32_t(call) - 5);
    }
    image[record.model_draw + 0xe5] = 0xe8;
    bytes(record.worldmap_draw, {0x55, 0x48, 0x89, 0xe5});
    bytes(record.worldmap_draw + 0x270, {0x55, 0x48, 0x89, 0xe5});
    bytes(record.part_queue_call - 8, {0x48, 0x8d, 0xbc, 0x08, 0xb0, 0x02, 0x00, 0x00});
    bytes(record.queue + 0x57, {0x49, 0x8b, 0x8f, 0xb0, 0x02, 0x00, 0x00, 0x49, 0x8b, 0x97, 0xb8, 0x02, 0x00, 0x00});
    bytes(record.queue + 0x9b, {0x48, 0x8b, 0x44, 0x19, 0x10});
    bytes(record.queue + 0xa9, {0x48, 0x2b, 0x44, 0x19, 0x08});
    return image;
}

enum class Groups { kAll, kWorldOnly, kPartsMissing };

// The hooks in a game image, wired to the camera as the loader does it.
struct Installed {
    std::vector<uint8_t> image = SyntheticImage();

    explicit Installed(Groups groups = Groups::kAll) {
        static const UltrawideCameraBridge bridge = {
            advanced_camera_observe_camera, advanced_camera_settle,    advanced_camera_observe_bank,
            advanced_camera_commit,         advanced_camera_presented, advanced_camera_present_view_projection,
            advanced_camera_shape,          advanced_camera_rows};
        const GuestImageId id = Record().image;
        uint8_t* stubs = image.data() + id.size;
        const size_t room = ultrawide_hooks_stub_bytes();
        char detail[400] = "";
        ultrawide_hooks_forget();
        if (groups == Groups::kPartsMissing) image[Record().worldmap_draw] = 0x90;
        const int installed =
            groups == Groups::kWorldOnly
                ? ultrawide_hooks_install_world(image.data(), id.size, id.entry, stubs, room, detail, sizeof(detail))
                : ultrawide_hooks_install(image.data(), id.size, id.entry, stubs, room, 1.0, detail, sizeof(detail));
        CHECK(installed && ultrawide_hooks_world_ready());
        ultrawide_hooks_set_camera_bridge(&bridge);
    }
    ~Installed() {
        pass_points_publish(nullptr);
        advanced_camera_set_settings_source(nullptr, nullptr);
        ultrawide_hooks_forget();
    }
    Installed(const Installed&) = delete;
    Installed& operator=(const Installed&) = delete;

    uint64_t Address(uint32_t offset) const { return uint64_t(uintptr_t(image.data())) + offset; }
};

constexpr uint32_t kNoOwner = 0x1234;

// One model part at the part hook, with the model data of up to four polygons.
struct Part {
    static constexpr int kPolygons = 4;
    uint64_t model_frame[2] = {}, part_frame[2] = {};
    Block command{0x280}, part{0x100}, holder{0x160}, data{0x100}, polygons{kPolygons * 16}, keys{0x20};
    float positions[kPolygons][12] = {};

    Part(const Installed& hooks, uint32_t owner, uint32_t layer) {
        model_frame[1] = hooks.Address(owner);
        part_frame[0] = uint64_t(uintptr_t(model_frame));
        part_frame[1] = hooks.Address(Record().model_draw + 0xea);
        Put<int16_t>(part.data(), 0xc4, int16_t(layer));
        for (const int diagonal : {0x10, 0x24, 0x38, 0x4c}) Put<float>(command.data(), size_t(diagonal), 1.0f);
        Put<uint64_t>(command.data(), 0x60, holder.address());
        Put<uint64_t>(command.data(), 0x1b0, keys.address());
        Put<uint64_t>(holder.data(), 0x158, data.address());
        Put<uint64_t>(data.data(), 0xc0, uint64_t(uintptr_t(positions)));
        Put<uint64_t>(data.data(), 0xd0, polygons.address());
        for (uint16_t i = 0; i < kPolygons; ++i) Put<uint16_t>(polygons.data(), size_t(i) * 16 + 0xe, i);
        Put<uint16_t>(keys.data(), 0x16, uint16_t(kPolygons));
    }
    Part(const Part&) = delete;
    Part& operator=(const Part&) = delete;

    void Band(int polygon, float left, float top, float right, float bottom) {
        const float quad[12] = {left, top, right, top, right, bottom, left, top, right, bottom, left, bottom};
        std::memcpy(positions[polygon], quad, sizeof(quad));
    }
    void Bounds(float left, float top, float right, float bottom) {
        const float bounds[4] = {left, top, right, bottom};
        std::memcpy(command.data() + 0x1a0, bounds, sizeof(bounds));
    }
    float Top(int polygon) const { return positions[polygon][1]; }
    float Bottom(int polygon) const { return positions[polygon][11]; }

    void Draw() {
        GuestRegs regs{};
        regs.rsi = command.address();
        regs.r12 = holder.address();
        regs.r14 = part.address();
        regs.rbp = uint64_t(uintptr_t(part_frame));
        ultrawide_part_hook(&regs);
        CHECK(regs.skip == 0);
    }
};

// What a frame draws besides its passes.
struct Scene {
    bool view = true, playfield = true, route_map = false, town_map = false;
    int players = 0;
};

void Observe(Game& game, int players) {
    for (int i = 0; i < players; ++i) advanced_camera_observe_unit(game.units[i].address(), i, 1);
}

void RunFrame(const Installed& hooks, Game& game, Bank& bank, const Scene& scene) {
    if (scene.view) {
        GuestRegs regs{};
        regs.rdi = game.camera.address();
        ultrawide_camera_hook(&regs);
    }
    Observe(game, scene.players);
    const auto draw = [&](uint32_t owner, uint32_t layer) {
        Part part(hooks, owner, layer);
        part.Draw();
    };
    if (scene.playfield) draw(kNoOwner, kPlayfield);
    if (scene.route_map) draw(Record().worldmap_draw + 0x142, kHud);
    if (scene.town_map) draw(Record().map_draw_call + 5, kHud);
    bank.Commit();
}

// A long stage whose region is taller than the game's view.
AdvancedCameraView Roomy(float x, float y, float top, float bottom) {
    AdvancedCameraView view = NativeView(x, y, -1000, 8000);
    view.stage_left = -1000, view.stage_right = 8000;
    view.bound_left = -1000, view.bound_right = 8000;
    view.bound_top = top, view.bound_bottom = bottom;
    return view;
}

AdvancedCameraView OneScreen() {
    AdvancedCameraView view = NativeView(1000.0f, 300.0f, int32_t(1000 - kWidth / 2), int32_t(1000 + kWidth / 2));
    view.stage_left = view.limit_left, view.stage_right = view.limit_right;
    return view;
}

void AddFarLayer(Game& game, Block& layer) {
    Put<float>(layer.data(), 0x348, kFarParallax);
    Put<float>(layer.data(), 0x34c, kFarParallax);
    Put<uint64_t>(game.layers.data(), (kFarLayer - 1) * 8, layer.address());
}

// A square of a pass stays square and upright, and a circle round, at the target's pixels.
void CheckShape(Bank& bank, uint32_t layer, float x, float y) {
    const AdvancedCameraPoint at = bank.Drawn(layer, x, y);
    const AdvancedCameraPoint right = bank.Drawn(layer, x + 100, y), down = bank.Drawn(layer, x, y + 100);
    const float size = right.x - at.x;
    CHECK(size > 0 && std::fabs(right.y - at.y) < 0.05f && std::fabs(down.x - at.x) < 0.05f);
    CHECK(std::fabs(down.y - at.y - size) <= 2e-3f * size + 0.05f);
    float least = 1e9f, most = 0;
    for (int i = 0; i < 24; ++i) {
        const float angle = float(i) * 0.2617994f;
        const AdvancedCameraPoint edge = bank.Drawn(layer, x + 60 * std::cos(angle), y + 60 * std::sin(angle));
        const float radius = std::hypot(edge.x - at.x, edge.y - at.y);
        least = std::fmin(least, radius), most = std::fmax(most, radius);
    }
    CHECK(most - least <= 2e-3f * most + 0.05f);
}

// The game's point conversion through the hook; false when the hook leaves it to the game.
bool Converted(uint32_t dst, uint32_t src, AdvancedCameraPoint in, AdvancedCameraPoint* out) {
    const float from[2] = {in.x, in.y};
    float to[2] = {-12345.0f, 54321.0f};
    GuestRegs regs{};
    regs.rdi = uint64_t(uintptr_t(to));
    regs.rsi = dst;
    regs.rdx = src;
    regs.rcx = uint64_t(uintptr_t(from));
    pass_points_hook(&regs);
    if (!regs.skip) {
        CHECK(to[0] == -12345.0f && to[1] == 54321.0f);
        return false;
    }
    CHECK(regs.rax == uint64_t(uintptr_t(to)));
    if (out) *out = {to[0], to[1]};
    return true;
}

// The sizes and shapes the settings can give.
void TestTargets() {
    for (const DcpResolution& resolution : dcp_resolutions)
        for (const DcpAspectRatio& aspect : dcp_aspect_ratios) {
            const DcpResolution target = dcp_render_target(&resolution, &aspect);
            const double growth = dcp_true_aspect_growth(&aspect, &target);
            const bool narrow = aspect.width * 9 < aspect.height * 16;
            CHECK((dcp_true_aspect_applies(&aspect) != 0) == narrow);
            CHECK(int64_t(target.width) * target.height <= int64_t(3840) * 2160);
            if (!narrow) {
                CHECK(growth == 1.0);
                continue;
            }
            const double exact = double(aspect.height) * 16 / (double(aspect.width) * 9);
            CHECK(std::fabs(growth - double(target.height) * 16 / (double(target.width) * 9)) < 1e-9);
            CHECK(growth > 1.0 && std::fabs(growth / exact - 1) < 0.02 && target.width % 8 == 0);
            CHECK(!dcp_true_ultrawide_applies(&aspect));
        }
    const struct {
        int width, height;
        const char* key;
    } screens[] = {{640, 480, "4:3"},     {800, 600, "4:3"},    {960, 720, "4:3"},    {1024, 768, "4:3"},   {1280, 960, "4:3"},
                   {1440, 1080, "4:3"},   {1600, 1200, "4:3"},  {1920, 1440, "4:3"},  {1280, 800, "16:10"}, {1920, 1200, "16:10"},
                   {2560, 1600, "16:10"}, {1280, 1024, "5:4"},  {1920, 1080, "16:9"}, {1366, 768, "16:9"},  {3440, 1440, "21:9"},
                   {5120, 1440, "32:9"},  {0, 0, "16:9"},       {-5, 900, "16:9"}};
    for (const auto& screen : screens)
        CHECK(std::string(dcp_aspect_ratios[dcp_aspect_closest(screen.width, screen.height)].key) == screen.key);
}

// Every ratio and size: nothing is stretched, the width is the game's, and the extra height is more of the same world.
void TestShapes() {
    const Installed hooks;
    const AdvancedCameraView view = Roomy(2000.0f, 300.0f, -200.0f, 800.0f);
    Game game;
    Block far_layer{0x400};
    AddFarLayer(game, far_layer);
    game.View(view);
    for (const Target target : kNarrow) {
        const float growth = GrowthOf(target), w = float(target.width), h = float(target.height);
        ResetCamera(ADVANCED_CAMERA_ORIGINAL, ADVANCED_CAMERA_ZOOM_DYNAMIC);
        ultrawide_hooks_set_growth(growth);
        Bank bank(target, view);
        const std::vector<uint8_t> own = bank.OwnPasses();
        RunFrame(hooks, game, bank, {});
        CHECK(bank.OwnPasses() == own);
        CHECK(bank.SetIsNative(kPixels));

        for (const uint32_t layer : {kPlayfield, 0x01u, 0x1fu, 0x23u, 0x2au}) CheckShape(bank, layer, 2100, 350);
        CheckShape(bank, kFarLayer, 1000, 150);
        for (const uint32_t layer : {0x00u, 0x20u, 0x25u, kHud, 0x27u, kPointer}) CheckShape(bank, layer, -120, 40);

        CHECK(Close(bank.Drawn(kPlayfield, view.left, view.centre.y), {0, h / 2}, 0.1f));
        CHECK(Close(bank.Drawn(kPlayfield, view.right, view.centre.y), {w, h / 2}, 0.1f));
        const float half = w * 9 / 32;
        CHECK(Close(bank.Drawn(kHud, -640, -360), {0, h / 2 - half}, 0.1f));
        CHECK(Close(bank.Drawn(kHud, 640, 360), {w, h / 2 + half}, 0.1f));

        const float tall = kHeight * growth;
        const UltrawideRows rows = ultrawide_presented_rows();
        if (tall <= 1000.0f) {
            CHECK(rows.top <= 1e-4f && rows.bottom >= 1 - 1e-4f);
            CHECK(std::fabs(Through(bank.Set(kPlayfield) + 0x240, w / 2, 0).y - (300 - tall / 2)) < 0.1f);
            CHECK(std::fabs(Through(bank.Set(kPlayfield) + 0x240, w / 2, h).y - (300 + tall / 2)) < 0.1f);
        } else {
            CHECK(Near(rows.top, 0.5f - 500.0f / tall) && Near(rows.bottom, 0.5f + 500.0f / tall));
        }
        for (const uint32_t layer : {kPlayfield, kFarLayer, kHud, kPointer}) {
            const AdvancedCameraPoint window = Through(bank.Set(layer) + 0x200, 400, 120);
            CHECK(Close(bank.Drawn(layer, 400, 120), window, 0.2f));
            CHECK(Close(Through(bank.Set(layer) + 0x240, window.x, window.y), {400, 120}, 0.1f));
        }
    }
}

// 16:9 and the off setting change nothing: every set is the game's own copy, and no point conversion is replaced.
void TestOff() {
    const Installed hooks(Groups::kWorldOnly);
    const AdvancedCameraView view = Roomy(2000.0f, 300.0f, -200.0f, 800.0f);
    Game game;
    game.View(view);
    for (const Target target : {Target{1280, 720}, Target{1920, 1080}, Target{2520, 1080}, Target{1440, 1080}, Target{1280, 1024}}) {
        ResetCamera(ADVANCED_CAMERA_ORIGINAL, ADVANCED_CAMERA_ZOOM_DYNAMIC);
        ultrawide_hooks_set_growth(1.0f);
        Bank bank(target, view);
        for (int frame = 0; frame < 3; ++frame) RunFrame(hooks, game, bank, {});
        for (uint32_t layer = 0; layer < Bank::kCount; ++layer) CHECK(bank.SetIsNative(layer));
        CHECK(!Converted(kHud, kPlayfield, {2100, 300}, nullptr) && !Converted(kPlayfield, kPixels, {50, 60}, nullptr));
        const AdvancedCameraPoint a = bank.Drawn(kPlayfield, 2000, 300), b = bank.Drawn(kPlayfield, 2100, 400);
        const bool square = std::fabs((b.x - a.x) - (b.y - a.y)) < 0.01f * (b.x - a.x);
        CHECK(square == (target.width * 9 == target.height * 16));
    }
    ultrawide_hooks_set_growth(0.5f);
    Bank bank({1920, 1080}, view);
    RunFrame(hooks, game, bank, {});
    CHECK(bank.SetIsNative(kPlayfield) && bank.SetIsNative(kHud));
}

// Every pass of the frame is kept to the centred 16:9.
void CheckFramed(Bank& bank) {
    const float w = float(bank.target.width), h = float(bank.target.height), half = w * 9 / 32;
    const UltrawideRows centre = ultrawide_centre_rows(GrowthOf(bank.target)), shown = ultrawide_presented_rows();
    CHECK(shown.top == centre.top && shown.bottom == centre.bottom);
    for (uint32_t layer = 1; layer < Bank::kCount; ++layer) {
        const uint32_t id = layer % kPassesPerView;
        if (!id || id == kPixels) continue;
        const UltrawideRows viewport = bank.Viewport(layer);
        CHECK(viewport.top == std::round(h * centre.top) && viewport.bottom == std::round(h * centre.bottom));
    }
    CHECK(Close(bank.Drawn(kHud, -640, -360), {0, h / 2 - half}, 1.0f));
    CHECK(Close(bank.Drawn(kHud, 640, 360), {w, h / 2 + half}, 1.0f));
    CheckShape(bank, kHud, 100, 50);
    CHECK(bank.SetIsNative(kPixels));
}

void CheckOpen(Bank& bank) {
    const UltrawideRows rows = ultrawide_presented_rows(), hud = bank.Viewport(kHud);
    CHECK(rows.top <= 1e-4f && rows.bottom >= 1 - 1e-4f);
    CHECK(hud.top == 0 && hud.bottom == float(bank.target.height));
    // The second view is not the main camera's: it keeps the centred 16:9.
    CHECK(bank.Viewport(kPassesPerView + kPlayfield).top > 0);
}

// Which frames go past 16:9: gameplay and wide scenes do; menus, illustrations and maps stay a centred 16:9.
void TestScenes() {
    const AdvancedCameraView wide = Roomy(2000.0f, 300.0f, -200.0f, 800.0f);
    Game game;
    const auto frame = [&](const Installed& hooks, Target target, const AdvancedCameraView& view, const Scene& scene) {
        ResetCamera(ADVANCED_CAMERA_ORIGINAL, ADVANCED_CAMERA_ZOOM_DYNAMIC);
        ultrawide_hooks_set_growth(GrowthOf(target));
        game.View(view);
        Bank bank(target, view);
        RunFrame(hooks, game, bank, scene);
        return bank;
    };
    {
        const Installed hooks;
        for (const Target target : kListed) {
            Bank bank = frame(hooks, target, wide, {});
            CheckOpen(bank);
            bank = frame(hooks, target, wide, {.playfield = false});
            CheckOpen(bank);
            bank = frame(hooks, target, OneScreen(), {.playfield = false});
            CheckFramed(bank);
            CheckShape(bank, kPlayfield, 1000, 300);
            bank = frame(hooks, target, wide, {.view = false, .playfield = false});
            CheckFramed(bank);
            bank = frame(hooks, target, wide, {.route_map = true});
            CheckFramed(bank);
            bank = frame(hooks, target, wide, {.town_map = true});
            CheckFramed(bank);
            // A one-screen room where characters walk shows its own rows and no more.
            bank = frame(hooks, target, OneScreen(), {});
            CHECK(std::fabs(bank.Drawn(kPlayfield, 1000, OneScreen().bound_top).y - bank.Viewport(kPlayfield).top) <= 0.6f);
        }
        // A map shown for one frame does not stick.
        ResetCamera(ADVANCED_CAMERA_ORIGINAL, ADVANCED_CAMERA_ZOOM_DYNAMIC);
        ultrawide_hooks_set_growth(GrowthOf({1280, 960}));
        game.View(wide);
        Bank bank({1280, 960}, wide);
        RunFrame(hooks, game, bank, {.route_map = true});
        CheckFramed(bank);
        RunFrame(hooks, game, bank, {});
        CheckOpen(bank);
    }
    {
        // Without every hook group a map could not be told from gameplay: only the centred 16:9.
        const Installed hooks(Groups::kPartsMissing);
        Bank bank = frame(hooks, {1280, 960}, wide, {.playfield = false});
        CheckFramed(bank);
    }
    std::vector<uint8_t> image = SyntheticImage();
    const GuestImageId id = Record().image;
    CHECK(ultrawide_hooks_can_grow(image.data(), id.size, id.entry, nullptr));
    CHECK(!ultrawide_hooks_can_grow(image.data(), id.size - 1, id.entry, nullptr));
    image[Record().frame_commit + 4] ^= 1;
    CHECK(!ultrawide_hooks_can_grow(image.data(), id.size, id.entry, nullptr));
}

constexpr float kPlayers[4][3] = {{-300, 120, -40}, {250, -60, -30}, {100, 150, 0}, {-450, 0, 0}};

// A health bar or a name over each player, and the arrow under it, are drawn where the player is drawn (issue #105).
void CheckIndicators(Bank& bank, const AdvancedCameraView& view, int players) {
    for (int i = 0; i < players; ++i)
        for (const float lift : {-160.0f, 0.0f, 30.0f}) {
            const AdvancedCameraPoint world = {view.centre.x + kPlayers[i][0],
                                               view.centre.y + kPlayers[i][1] + kPlayers[i][2] + lift};
            const AdvancedCameraPoint drawn = bank.Drawn(kPlayfield, world.x, world.y);
            AdvancedCameraPoint canvas{}, back{}, pixel{};
            CHECK(Converted(kHud, kPlayfield, world, &canvas));
            CHECK(Close(bank.Drawn(kHud, canvas.x, canvas.y), drawn, 0.5f));
            CHECK(Converted(kPlayfield, kHud, canvas, &back) && Close(back, world, 0.5f));
            CHECK(Converted(kPixels, kPlayfield, world, &pixel) && Close(pixel, drawn, 0.5f));
        }
}

// One settled camera against the same camera at 16:9: the same shot plus rows of the region, never anything past it.
void CheckCamera(const Installed& hooks, Target target, float x, float y, float top, float bottom, int players) {
    const AdvancedCameraView view = Roomy(x, y, top, bottom);
    Game game;
    game.View(view);
    for (int i = 0; i < players; ++i) game.Actor(i, x + kPlayers[i][0], y + kPlayers[i][1], kPlayers[i][2]);
    const float growth = GrowthOf(target), w = float(target.width), h = float(target.height);
    const auto settle = [&](float shape, int ticks) {
        // A tick without a view is a scene change: the camera starts over.
        advanced_camera_shape(shape, 0, 0);
        advanced_camera_settle();
        for (int tick = 0; tick < ticks; ++tick) {
            advanced_camera_observe_camera(game.camera.data());
            Observe(game, players);
            advanced_camera_shape(shape, 1, 0);
            advanced_camera_settle();
        }
    };
    settle(1.0f, 40);
    const AdvancedCameraTransform base = *advanced_camera_transform();
    settle(growth, 39);
    ultrawide_hooks_set_growth(growth);
    Bank bank(target, view);
    Scene scene;
    scene.players = players;
    RunFrame(hooks, game, bank, scene);
    const AdvancedCameraTransform now = *advanced_camera_transform();

    const float shot = kHeight / base.scale, tall = shot * growth, centre = y + base.offset.y;
    CHECK(Near(now.scale, base.scale, 1e-5f) && std::fabs(now.offset.x - base.offset.x) < 1e-2f);
    CHECK(std::fabs(now.offset.y - base.offset.y) <= (tall - shot) / 2 + 0.01f);

    const uint8_t* inverse = bank.Set(kPlayfield) + 0x240;
    const UltrawideRows viewport = bank.Viewport(kPlayfield);
    const float seen_top = Through(inverse, 0, viewport.top).y, seen_bottom = Through(inverse, 0, viewport.bottom).y;
    const float slack = tall / h + 0.1f;
    CHECK(seen_top >= std::fmin(top, centre - shot / 2) - slack && seen_bottom <= std::fmax(bottom, centre + shot / 2) + slack);
    CHECK(seen_top <= centre - shot / 2 + slack && seen_bottom >= centre + shot / 2 - slack);
    CHECK(seen_bottom - seen_top >= std::fmin(tall, bottom - top) - 2 * slack);
    CHECK(Through(inverse, 0, 0).x >= -1000.5f && Through(inverse, w, 0).x <= 8000.5f);

    CheckShape(bank, kPlayfield, x, y);
    CHECK(Close(bank.Drawn(kPlayfield, x + now.offset.x, y + now.offset.y), {w / 2, h / 2}, 0.2f));
    for (int i = 0; i < players; ++i) {
        const AdvancedCameraPoint player = bank.Drawn(kPlayfield, x + kPlayers[i][0], y + kPlayers[i][1] + kPlayers[i][2]);
        CHECK(player.x >= 0 && player.x <= w && player.y >= viewport.top && player.y <= viewport.bottom);
    }
    CheckIndicators(bank, view, players);
}

// Every camera mode and zoom, at the stage's ends and middle and at its floor and ceiling, for one and four players.
void TestCameras() {
    const Installed hooks;
    const float half_width = kWidth / 2, half_height = kHeight / 2;
    const struct {
        float top, bottom;
    } regions[] = {{-200, 800}, {-700, 900}, {300 - half_height, 300 + half_height}};
    int combinations = 0;
    for (int mode = 0; mode < ADVANCED_CAMERA_MODE_COUNT; ++mode)
        for (int zoom = 0; zoom < ADVANCED_CAMERA_ZOOM_COUNT; ++zoom) {
            ResetCamera(mode, zoom);
            for (const Target target : kListed)
                for (const auto& region : regions)
                    for (const float x : {-1000 + half_width, 3000.0f, 8000 - half_width})
                        for (const float y : {region.top + half_height, (region.top + region.bottom) / 2, region.bottom - half_height})
                            for (const int players : {1, 4}) {
                                CheckCamera(hooks, target, x, y, region.top, region.bottom, players);
                                ++combinations;
                            }
        }
    std::printf("CAMERAS|%d combinations of mode, zoom, shape, region, place and players\n", combinations);
}

// Distant layers move by their own parallax and keep the centre of the view.
void TestLayers() {
    const Installed hooks;
    Game game;
    Block far_layer{0x400};
    AddFarLayer(game, far_layer);
    const AdvancedCameraView view = Roomy(2000.0f, 480.0f, -400.0f, 806.0f);
    game.View(view);
    for (const int zoom : {int(ADVANCED_CAMERA_ZOOM_DYNAMIC), int(ADVANCED_CAMERA_ZOOM_75), int(ADVANCED_CAMERA_ZOOM_125)}) {
        ResetCamera(ADVANCED_CAMERA_ORIGINAL, zoom);
        ultrawide_hooks_set_growth(GrowthOf({1440, 1080}));
        Bank bank({1440, 1080}, view);
        for (int frame = 0; frame < 120; ++frame) RunFrame(hooks, game, bank, {});
        const AdvancedCameraTransform now = *advanced_camera_transform();
        CHECK(now.offset.y < -20.0f);
        const float x = view.centre.x + now.offset.x, y = view.centre.y + now.offset.y;
        CHECK(Close(bank.Drawn(kPlayfield, x, y), {720, 540}, 0.2f));
        CHECK(Close(bank.Drawn(kFarLayer, x * kFarParallax, y * kFarParallax), {720, 540}, 0.2f));
        CHECK(Close(bank.Drawn(kFarLayer, x * kFarParallax + 100, y * kFarParallax), bank.Drawn(kPlayfield, x + 100, y), 0.3f));
        const UltrawideRows field = bank.Viewport(kPlayfield), distant = bank.Viewport(kFarLayer);
        CHECK(field.top == distant.top && field.bottom == distant.bottom);
    }
}

// The extra rows ease to a region's new height, keep the 16:9 picture inside all along, and snap on a cut.
void TestMotion() {
    const Installed hooks;
    Game game;
    const Target target{1280, 960};
    const float growth = GrowthOf(target), top = 300 - kHeight / 2, bottom = 300 + kHeight / 2;
    ResetCamera(ADVANCED_CAMERA_ORIGINAL, ADVANCED_CAMERA_ZOOM_DYNAMIC);
    ultrawide_hooks_set_growth(growth);
    AdvancedCameraView view = Roomy(2000.0f, 300.0f, top, bottom);
    game.View(view);
    Bank bank(target, view);
    RunFrame(hooks, game, bank, {});
    CHECK(std::fabs(advanced_camera_transform()->offset.y) < 0.01f);
    view.bound_top = top - 500;
    game.View(view);
    const float wanted = -kHeight * (growth - 1) / 2;
    float previous = 0;
    for (int frame = 0; frame < 60; ++frame) {
        RunFrame(hooks, game, bank, {});
        const float rise = advanced_camera_transform()->offset.y;
        CHECK(rise <= previous + 0.01f && previous - rise <= 0.2f * (previous - wanted) + 0.51f);
        CHECK(bank.Drawn(kPlayfield, 2000, top).y >= -0.5f && bank.Drawn(kPlayfield, 2000, bottom).y <= 960.5f);
        previous = rise;
    }
    CHECK(std::fabs(previous - wanted) < 0.6f);
    view = Roomy(6000.0f, 300.0f, top, bottom + 500);
    game.View(view);
    bank.Build(view);
    RunFrame(hooks, game, bank, {});
    CHECK(std::fabs(advanced_camera_transform()->offset.y + wanted) < 0.1f);
}

// The game's own conversion puts a bar off its owner once the drawn view moves; the hook puts it back.
void TestIndicators() {
    const Installed hooks;
    Game game;
    const AdvancedCameraView view = Roomy(3000.0f, 300.0f, -200.0f, 800.0f);
    game.View(view);
    const AdvancedCameraPoint world = {2600.0f, 120.0f};
    for (const Target target : {Target{1920, 1080}, Target{1280, 960}})
        for (const int zoom : {int(ADVANCED_CAMERA_ZOOM_50), int(ADVANCED_CAMERA_ZOOM_125)}) {
            ResetCamera(ADVANCED_CAMERA_ORIGINAL, zoom);
            ultrawide_hooks_set_growth(std::fmax(1.0f, GrowthOf(target)));
            Bank bank(target, view);
            for (int frame = 0; frame < 120; ++frame) RunFrame(hooks, game, bank, {});
            const AdvancedCameraPoint window = Through(bank.Pass(kPlayfield) + 0x200, world.x, world.y);
            const AdvancedCameraPoint native = Through(bank.Pass(kHud) + 0x240, window.x, window.y);
            const AdvancedCameraPoint drawn = bank.Drawn(kPlayfield, world.x, world.y);
            CHECK(!Close(bank.Drawn(kHud, native.x, native.y), drawn, 20.0f));
            AdvancedCameraPoint canvas{};
            CHECK(Converted(kHud, kPlayfield, world, &canvas));
            CHECK(Close(bank.Drawn(kHud, canvas.x, canvas.y), drawn, 0.5f));
        }
}

// What is under a pixel is what the game gets for it, at the corners and edges and on the shown rows only.
void CheckPixel(Bank& bank, float u, float v, bool framed) {
    const float w = float(bank.target.width), h = float(bank.target.height);
    const UltrawideRows rows = ultrawide_presented_rows();
    const DcpTouchArea whole = dcp_touch_area_from_pixels(0, 0, bank.target.width, bank.target.height, bank.target.width, bank.target.height);
    const AdvancedCameraPoint pixel = {u * w, v * h};
    const bool shown = v >= rows.top && v <= rows.bottom;
    CHECK((dcp_touch_on_rows(whole, v, rows.top, rows.bottom) != 0) == shown);
    AdvancedCameraPoint world{}, canvas{}, back{};
    CHECK(Converted(kPlayfield, kPixels, pixel, &world) && Converted(kHud, kPixels, pixel, &canvas));
    CHECK(Converted(kPixels, kHud, canvas, &back));
    const AdvancedCameraPoint on_world = bank.Drawn(kPlayfield, world.x, world.y), on_hud = bank.Drawn(kHud, canvas.x, canvas.y);
    CHECK(Close(on_world, on_hud, 0.6f) && Close(back, on_hud, 0.6f));
    if (shown || !framed) {
        CHECK(Close(on_world, pixel, 0.6f));
    } else {
        CHECK(on_world.y >= rows.top * h - 1 && on_world.y <= rows.bottom * h + 1);
    }
    uint16_t x = 0, y = 0;
    CHECK(dcp_touch_point(whole, u, v, &x, &y));
    const AdvancedCameraPoint touched = {float(x) * w / float(DCP_TOUCH_MAX_X), float(y) * h / float(DCP_TOUCH_MAX_Y)};
    CHECK(Close(touched, pixel, std::fmax(w / float(DCP_TOUCH_RES_X), h / float(DCP_TOUCH_RES_Y))));
}

void TestInput() {
    const Installed hooks;
    Game game;
    for (const Target target : kNarrow)
        for (const bool framed : {false, true}) {
            const AdvancedCameraView view = framed ? OneScreen() : Roomy(2000.0f, 420.0f, -2000.0f, 900.0f);
            Scene scene;
            scene.playfield = !framed;
            ResetCamera(ADVANCED_CAMERA_FOLLOW_PLAYER, framed ? ADVANCED_CAMERA_ZOOM_DYNAMIC : ADVANCED_CAMERA_ZOOM_85);
            ultrawide_hooks_set_growth(GrowthOf(target));
            game.View(view);
            Bank bank(target, view);
            for (int frame = 0; frame < 60; ++frame) RunFrame(hooks, game, bank, scene);
            for (const float u : {0.0f, 0.25f, 0.5f, 1.0f})
                for (const float v : {0.0f, 0.02f, 0.4f, 0.5f, 0.98f, 1.0f}) CheckPixel(bank, u, v, framed);
            // The fairy pointer stays over the world point the game has under it.
            const AdvancedCameraAffine map = advanced_camera_pointer_mapping();
            const AdvancedCameraPoint points[] = {{view.left + 20, view.top + 20}, {view.right - 20, view.bottom - 20}, view.centre};
            for (const AdvancedCameraPoint& world : points) {
                const AdvancedCameraPoint window = Through(bank.Pass(kPlayfield) + 0x200, world.x, world.y);
                const AdvancedCameraPoint at = Through(bank.Pass(kPointer) + 0x240, window.x, window.y);
                const AdvancedCameraPoint moved = {map.a * at.x + map.c * at.y + map.e, map.b * at.x + map.d * at.y + map.f};
                CHECK(Close(bank.Drawn(kPointer, moved.x, moved.y), bank.Drawn(kPlayfield, world.x, world.y), 0.5f));
            }
        }
    // A 4:3 picture inside a 16:9 window: the window's own bars and the picture's black rows both ignore a finger.
    const DcpTouchArea area = dcp_touch_area_from_pixels(240, 0, 1440, 1080, 1920, 1080);
    uint16_t x = 0, y = 0;
    CHECK(!dcp_touch_point(area, 0.05f, 0.5f, &x, &y) && dcp_touch_point(area, 0.5f, 0.5f, &x, &y));
    CHECK(dcp_touch_on_rows(area, 0.125f, 0.125f, 0.875f) && !dcp_touch_on_rows(area, 0.12f, 0.125f, 0.875f));
    CHECK(!dcp_touch_on_rows(area, 0.88f, 0.125f, 0.875f));
    const DcpTouchArea tall_window = dcp_touch_area_from_pixels(0, 100, 1000, 750, 1000, 950);
    CHECK(!dcp_touch_on_rows(tall_window, 0.0f, 0.0f, 1.0f) && dcp_touch_on_rows(tall_window, 0.5f, 0.0f, 1.0f));
}

// Four or two corners of a fill in the quad builders' vertex layout.
struct Fill {
    Block memory{4 * 0x20};
    int count;

    Fill(int corners, float left, float top, float right, float bottom) : count(corners) {
        const float quad[4][2] = {{left, top}, {right, top}, {left, bottom}, {right, bottom}};
        for (int i = 0; i < count; ++i) std::memcpy(memory.data() + i * 0x20, quad[count == 2 ? i * 3 : i], sizeof(quad[0]));
    }
    float X(int i) { return Get<float>(memory.data(), size_t(i) * 0x20); }
    float Y(int i) { return Get<float>(memory.data(), size_t(i) * 0x20 + 4); }

    // Whether the hook changed it.
    bool Submit(uint32_t layer, uint64_t texture = 0) {
        const std::vector<uint64_t> before = memory.words;
        GuestRegs regs{};
        regs.rdi = layer;
        regs.rdx = memory.address();
        regs.rcx = uint64_t(count);
        regs.r9 = texture;
        ultrawide_fill_hook(&regs);
        return memory.words != before;
    }
};

void LoadMenu(Part& menu) {
    menu.Bounds(-640, -360, 640, 360);
    menu.Band(0, -640, -360, 640, 360);
    menu.Band(1, -640, -360, 640, -300);
    menu.Band(2, -640, 290, 640, 360);
    menu.Band(3, -200, -360, 200, 360);
}

// Fades, flashes and the bars of menus reach the taller frame; everything that is not full width keeps its shape.
void TestOverlays() {
    const Installed hooks;
    Game game;
    const AdvancedCameraView view = Roomy(2000.0f, 300.0f, -2000.0f, 2600.0f);
    game.View(view);
    for (const Target target : kNarrow) {
        const float h = float(target.height), limit = 360 * GrowthOf(target);
        ResetCamera(ADVANCED_CAMERA_ORIGINAL, ADVANCED_CAMERA_ZOOM_DYNAMIC);
        ultrawide_hooks_set_growth(GrowthOf(target));
        Bank bank(target, view);
        RunFrame(hooks, game, bank, {});

        for (const int corners : {4, 2}) {
            Fill fade(corners, -640, -360, 640, 360);
            const int last = corners - 1;
            CHECK(fade.Submit(kPointer));
            CHECK(bank.Drawn(kPointer, 0, fade.Y(0)).y <= 0 && bank.Drawn(kPointer, 0, fade.Y(last)).y >= h);
            CHECK(fade.X(0) == -640 && fade.X(last) == 640);
            CHECK(!fade.Submit(kPointer));
        }
        CHECK(!Fill(4, -300, -360, 300, 360).Submit(kPointer));
        CHECK(!Fill(4, -640, -200, 640, 200).Submit(kPointer));
        CHECK(!Fill(4, -640, -360, 640, 360).Submit(kPointer, 0x1000));
        CHECK(!Fill(4, -640, -360, 640, 360).Submit(kPlayfield));

        // A menu's backing: full height, a top bar, a bottom bar and a centred box.
        Part menu(hooks, kNoOwner, kHud);
        const auto grown = [&] {
            return Near(menu.Top(0), -limit - 2) && Near(menu.Bottom(0), limit + 2) && Near(menu.Top(1), -limit - 2) &&
                   menu.Bottom(1) == -300 && menu.Top(2) == 290 && Near(menu.Bottom(2), limit + 2) && menu.Top(3) == -360 &&
                   menu.Bottom(3) == 360;
        };
        for (int load = 0; load < 2; ++load) {
            LoadMenu(menu);
            for (int draw = 0; draw < 2; ++draw) {
                menu.Draw();
                CHECK(grown());
            }
        }
        // While it opens the part is scaled: it is grown once it is at rest.
        LoadMenu(menu);
        Put<float>(menu.command.data(), 0x10, 0.8f);
        menu.Draw();
        CHECK(menu.Top(0) == -360 && menu.Bottom(2) == 360);
    }
    // In a framed frame the menu's art stays as it is.
    ResetCamera(ADVANCED_CAMERA_ORIGINAL, ADVANCED_CAMERA_ZOOM_DYNAMIC);
    ultrawide_hooks_set_growth(GrowthOf({1280, 960}));
    game.View(OneScreen());
    Bank bank({1280, 960}, OneScreen());
    RunFrame(hooks, game, bank, {.playfield = false});
    Part menu(hooks, kNoOwner, kHud);
    LoadMenu(menu);
    menu.Draw();
    CHECK(menu.Top(0) == -360 && menu.Bottom(0) == 360);
}

bool WaterPassSkipped(Target target) {
    DcpNarrowWaterReader::Draw draw;
    draw.ps = DcpNarrowWaterReader::kPixelShader;
    draw.vs = DcpNarrowWaterReader::kVertexShader;
    draw.format = DcpNarrowWaterReader::kSceneFormat;
    draw.width = target.width;
    draw.height = target.height;
    draw.partial = draw.depth = true;
    return DcpNarrowWaterReader::ShouldSkip(draw);
}

// The presenter blacks out exactly the rows no pass draws, and the water fix still covers every narrow target.
void TestPresentation() {
    const Installed hooks;
    Game game;
    const AdvancedCameraView view = Roomy(2000.0f, 300.0f, 290 - kHeight / 2, 310 + kHeight / 2);
    game.View(view);
    for (const Target target : kNarrow) {
        ResetCamera(ADVANCED_CAMERA_ORIGINAL, ADVANCED_CAMERA_ZOOM_DYNAMIC);
        ultrawide_hooks_set_growth(GrowthOf(target));
        Bank bank(target, view);
        RunFrame(hooks, game, bank, {});
        const uint32_t w = uint32_t(target.width), h = uint32_t(target.height);
        const UltrawideRows rows = ultrawide_presented_rows(), viewport = bank.Viewport(kPlayfield);
        const DcpUltrawide::RowAreas hidden = DcpUltrawide::HiddenRows({w, h}, {rows.top, rows.bottom});
        CHECK(hidden.above.top == 0 && float(hidden.above.bottom) == viewport.top && hidden.above.right == w);
        CHECK(float(hidden.below.top) == viewport.bottom && hidden.below.bottom == h && hidden.below.right == w);
        if (target.width >= 1280 && target.height >= 720) CHECK(WaterPassSkipped(target));
    }
    CHECK(!WaterPassSkipped({1920, 1080}) && !WaterPassSkipped({2520, 1080}) && !WaterPassSkipped({3840, 1080}));
}

// What gameplay and other machines read (the camera, the pass bank, world points and the pointer's pass) is the game's
// own at every ratio.
void TestMultiplayer() {
    const Installed hooks;
    Game game;
    const AdvancedCameraView view = Roomy(2000.0f, 300.0f, -200.0f, 800.0f);
    game.View(view);
    for (const Target target : {Target{1280, 720}, Target{1280, 800}, Target{1280, 960}, Target{1280, 1024}}) {
        ResetCamera(ADVANCED_CAMERA_FOLLOW_PLAYER, ADVANCED_CAMERA_ZOOM_75);
        ultrawide_hooks_set_growth(std::fmax(1.0f, GrowthOf(target)));
        Bank bank(target, view);
        const std::vector<uint64_t> camera = game.camera.words;
        const std::vector<uint8_t> own = bank.OwnPasses();
        for (int frame = 0; frame < 30; ++frame) RunFrame(hooks, game, bank, {});
        CHECK(game.camera.words == camera && bank.OwnPasses() == own);
        for (const uint32_t a : {kFarLayer, kPlayfield, 0x23u, 0x2au, kPointer})
            for (const uint32_t b : {kFarLayer, kPlayfield, 0x23u, 0x2au, kPointer}) CHECK(!Converted(a, b, {2100, 320}, nullptr));
        CHECK(!Converted(kHud, 0x25, {10, 20}, nullptr) && !Converted(kPixels, kPixels, {10, 20}, nullptr));
        CHECK(!Converted(0x40, kPlayfield, {10, 20}, nullptr) && !Converted(kHud, kPassesPerView, {10, 20}, nullptr));
    }
}

std::vector<uint8_t> ReadFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::filesystem::path Research() {
    return std::filesystem::path(DCP_SOURCE_DIR) / "build" / "research" / "archaeology";
}

// The point conversion in each local game executable, found from the pointer's draw as the loader finds it.
void TestExecutables() {
    static constexpr uint8_t pointer_draw[] = {0x8b, 0x45, 0xc8, 0x31, 0xff, 0x41, 0x89, 0x84, 0x24, 0xfc, 0x38, 0x00, 0x00};
    int seen = 0;
    for (const char* name : {"us100.img", "ru101.img", "jp100.img", "jp102.img", "jp103.img", "hk100.img"}) {
        std::vector<uint8_t> image = ReadFile(Research() / "img" / name);
        if (image.empty()) continue;
        ++seen;
        const auto site = std::search(image.begin(), image.end(), std::begin(pointer_draw), std::end(pointer_draw));
        CHECK(site != image.end());
        if (site == image.end()) continue;
        const uint32_t pointer = uint32_t(site - image.begin());
        const uint32_t function = pass_points_locate(image.data(), image.size(), pointer);
        CHECK(function != 0 && pass_points_locate(image.data(), image.size(), pointer + 1) == 0);
        if (!function) continue;
        const uint64_t size = image.size();
        const size_t room = pass_points_stub_bytes();
        image.resize(image.size() + room);
        const std::vector<uint8_t> clean = image;
        uint8_t* stubs = image.data() + size;
        CHECK(!pass_points_install(image.data(), size, 0x100, function, stubs, room - 1));
        image[function + 4] ^= 1;
        CHECK(!pass_points_install(image.data(), size, 0x100, function, stubs, room));
        image[function + 4] ^= 1;
        CHECK(image == clean);
        CHECK(pass_points_install(image.data(), size, 0x100, function, stubs, room) && image[function] == 0xe9);
        const size_t after = size_t(function) + 6;
        CHECK(std::memcmp(image.data(), clean.data(), function) == 0 &&
              std::memcmp(image.data() + after, clean.data() + after, size_t(size) - after) == 0);
        std::printf("LOCAL-IMAGE|%s|point conversion 0x%x\n", name, unsigned(function));
    }
    if (!seen) std::printf("NO_EXECUTABLE: the point conversion was not looked up in a real image\n");
    CHECK(!g_require_images || seen == 6);
}

// One camera region of a stage file: its ceiling (corners 0 and 1) and its floor (3 and 2).
struct Region {
    AdvancedCameraPoint corner[4];
    float Left() const { return std::fmin(corner[0].x, corner[3].x); }
    float Right() const { return std::fmax(corner[1].x, corner[2].x); }
    static float Line(AdvancedCameraPoint a, AdvancedCameraPoint b, float x) {
        return b.x == a.x ? a.y : a.y + (b.y - a.y) * (x - a.x) / (b.x - a.x);
    }
    float Ceiling(float x) const { return Line(corner[0], corner[1], x); }
    float Floor(float x) const { return Line(corner[3], corner[2], x); }
};

// A stage file's nodes: id, depth, type, flag and link count, links, a position, nineteen floats, a child list, then the
// payload. Type 0x16 is a region with its four corners.
struct StageFile {
    const std::vector<uint8_t>& bytes;

    int32_t Word(size_t at) const { return Get<int32_t>(bytes.data(), at); }
    size_t Position(size_t node) const { return node + 20 + 4 * size_t(Word(node + 16)); }

    bool IsNode(size_t at, int32_t last) const {
        if (at + 0x78 > bytes.size()) return false;
        const int32_t id = Word(at), depth = Word(at + 4), type = Word(at + 8), flag = Word(at + 12), links = Word(at + 16);
        if (id <= last || id >= last + 4000 || depth <= 0 || depth >= 24 || type < 1 || type >= 0x30 || flag < 0 || flag >= 8 ||
            links < 0 || links > 24)
            return false;
        const size_t position = Position(at);
        if (position + 12 + 0x50 > bytes.size()) return false;
        for (size_t i = 0; i < 3; ++i)
            if (Word(position + 4 * i) > 60000 || Word(position + 4 * i) < -60000) return false;
        for (size_t i = 0; i < 2; ++i) {
            const float scale = std::fabs(Get<float>(bytes.data(), position + 12 + 4 * i));
            if (!(scale > 1e-3f && scale < 100.0f)) return false;
        }
        const int32_t children = Word(position + 12 + 0x4c);
        return children >= 0 && children < 64;
    }

    std::vector<Region> Regions() const {
        std::vector<Region> regions;
        size_t at = 0x100;
        while (at + 0x78 < bytes.size() && !(IsNode(at, 0) && Word(at) < 20)) at += 4;
        while (at + 0x78 < bytes.size()) {
            const size_t position = Position(at), children = position + 12 + 0x4c;
            const size_t payload = children + 4 + 4 * size_t(Word(children));
            size_t next = payload;
            while (next + 0x78 <= bytes.size() && !IsNode(next, Word(at))) next += 4;
            if (next + 0x78 > bytes.size()) next = bytes.size();
            if (Word(at + 8) == 0x16 && payload + 48 <= next) {
                Region region{};
                for (size_t i = 0; i < 4; ++i)
                    region.corner[i] = {float(Word(payload + 16 + 8 * i) + Word(position)),
                                        float(Word(payload + 20 + 8 * i) + Word(position + 4))};
                regions.push_back(region);
            }
            at = next;
        }
        return regions;
    }
};

// A taller view of a real corridor: the 16:9 picture plus rows inside the corridor. Returns the share of the height used.
float CheckCorridor(const AdvancedCameraView& view, AdvancedCameraShot shot, float growth) {
    const AdvancedCameraRows rows = advanced_camera_grow(&view, shot, growth);
    const float tall = shot.height * growth, centre = shot.y + rows.rise;
    const float own_top = shot.y - shot.height / 2, own_bottom = shot.y + shot.height / 2;
    const float seen_top = std::fmax(centre - tall / 2, rows.top), seen_bottom = std::fmin(centre + tall / 2, rows.bottom);
    CHECK(seen_top >= std::fmin(view.bound_top, own_top) - 0.1f && seen_bottom <= std::fmax(view.bound_bottom, own_bottom) + 0.1f);
    CHECK(seen_top <= own_top + 0.1f && seen_bottom >= own_bottom - 0.1f);
    return (seen_bottom - seen_top) / tall;
}

// Every stage of the local game data at every narrow shape stays in the stage's own corridor.
void TestStages() {
    const std::filesystem::path folder = Research() / "res" / "base" / "stage";
    std::vector<std::filesystem::path> files;
    std::error_code error;
    for (std::filesystem::directory_iterator entry(folder, error), end; !error && entry != end; entry.increment(error))
        if (entry->path().extension() == ".bsb") files.push_back(entry->path());
    int wide = 0, single = 0;
    struct {
        const char* name;
        float growth;
        double filled;
        int views;
    } shapes[] = {{"16:10", 10.0f / 9.0f, 0, 0}, {"4:3", 4.0f / 3.0f, 0, 0}, {"5:4", 64.0f / 45.0f, 0, 0}};
    for (const std::filesystem::path& file : files) {
        const std::vector<uint8_t> bytes = ReadFile(file);
        const std::vector<Region> regions = StageFile{bytes}.Regions();
        if (regions.empty()) continue;
        float left = regions[0].Left(), right = regions[0].Right();
        for (const Region& region : regions) left = std::fmin(left, region.Left()), right = std::fmax(right, region.Right());
        const auto look = [&](float x, float y) {
            AdvancedCameraView view = NativeView(x, y, int32_t(left), int32_t(right));
            view.stage_left = int32_t(left), view.stage_right = int32_t(right);
            return view;
        };
        const AdvancedCameraView whole = look((left + right) / 2, 0);
        const bool one_screen = right - left <= kWidth + 2;
        CHECK((advanced_camera_fixed_screen(&whole) != 0) == one_screen);
        ++(one_screen ? single : wide);
        if (one_screen) continue;
        for (int place = 0; place < 7; ++place) {
            const float x = left + kWidth / 2 + (right - left - kWidth) * float(place) / 6;
            const auto at = std::find_if(regions.begin(), regions.end(), [&](const Region& r) { return r.Left() <= x && x <= r.Right(); });
            CHECK(at != regions.end());
            if (at == regions.end()) continue;
            const float top = at->Ceiling(x), bottom = at->Floor(x);
            CHECK(bottom - top > kHeight / 2);
            for (const float y : {top + kHeight / 2, bottom - kHeight / 2}) {
                AdvancedCameraView view = look(x, bottom - top < kHeight ? (top + bottom) / 2 : y);
                view.bound_top = top, view.bound_bottom = bottom;
                for (const float zoom : {1.0f, 0.5f, 1.25f}) {
                    const AdvancedCameraShot shot = advanced_camera_fit(&view, {x, view.centre.y, kHeight / zoom});
                    for (auto& shape : shapes) {
                        const float used = CheckCorridor(view, shot, shape.growth);
                        if (zoom == 1.0f) shape.filled += double(used), ++shape.views;
                    }
                }
            }
        }
    }
    std::printf("LOCAL-STAGES|%d wider than a screen|%d of one screen\n", wide, single);
    for (const auto& shape : shapes)
        if (shape.views) std::printf("LOCAL-STAGES|%s|%.1f%% of the height filled on average\n", shape.name, 100 * shape.filled / shape.views);
    if (files.empty()) std::printf("NO_STAGES: the stage limits were not checked on real data\n");
    CHECK(!g_require_images || (wide >= 300 && single > 0));
}

void Group(const char* name, void (*run)()) {
    const int before = g_failures;
    run();
    std::printf("GROUP|true-aspect-%s|%s\n", name, g_failures == before ? "PASS" : "FAIL");
}

} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) g_require_images |= std::strcmp(argv[i], "--require-images") == 0;
    Group("targets", TestTargets);
    Group("shapes", TestShapes);
    Group("off", TestOff);
    Group("scenes", TestScenes);
    Group("cameras", TestCameras);
    Group("layers", TestLayers);
    Group("motion", TestMotion);
    Group("indicators", TestIndicators);
    Group("input", TestInput);
    Group("overlays", TestOverlays);
    Group("presentation", TestPresentation);
    Group("multiplayer", TestMultiplayer);
    Group("executables", TestExecutables);
    Group("stages", TestStages);
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
