// Advanced Camera: settings, the native-rule fit, easing, the set transform and its inverse, the pointer mapping, the
// per-tick state (defaults, cuts, Follow Player, local co-op, scripted and fixed screens), the pointer hook, the shared
// world hooks with True Ultrawide, and the controller lookup on the local game images when they are present.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string>
#include <vector>

#include "advanced_camera.h"
#include "guest_hook.h"
#include "ultrawide_hooks.h"

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const char* what, int line) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL line %d: %s\n", line, what);
    }
}
#define CHECK(condition) Check((condition), #condition, __LINE__)

bool Near(float a, float b, float tolerance = 1e-3f) {
    return std::fabs(a - b) <= tolerance * std::fmax(1.0f, std::fabs(b));
}

template <typename T>
void Put(void* base, size_t offset, T value) {
    std::memcpy(static_cast<uint8_t*>(base) + offset, &value, sizeof(value));
}

template <typename T>
T Get(const void* base, size_t offset) {
    T value;
    std::memcpy(&value, static_cast<const uint8_t*>(base) + offset, sizeof(value));
    return value;
}

// 8-aligned game memory that stays put for the whole run.
struct Block {
    std::vector<uint64_t> words;
    explicit Block(size_t bytes) : words(bytes / 8 + 1, 0) {}
    uint8_t* data() { return reinterpret_cast<uint8_t*>(words.data()); }
    uint64_t address() { return uint64_t(uintptr_t(data())); }
};

constexpr float kCap = 0.7f;
constexpr float kHeight = 456.0f / kCap, kWidth = 812.0f / kCap;

AdvancedCameraView NativeView(float x, float y, int32_t left, int32_t right) {
    AdvancedCameraView view{};
    view.centre = {x, y};
    view.left = x - kWidth * 0.5f, view.right = x + kWidth * 0.5f;
    view.top = y - kHeight * 0.5f, view.bottom = y + kHeight * 0.5f;
    view.bound_left = view.left, view.bound_right = view.right, view.bound_top = view.top, view.bound_bottom = view.bottom;
    view.limit_left = left, view.limit_right = right;
    view.stage_left = -10000000, view.stage_right = 10000000;
    view.zoom = view.zoom_cap = kCap;
    return view;
}

void TestSettings() {
    for (int mode = 0; mode < ADVANCED_CAMERA_MODE_COUNT; ++mode)
        CHECK(advanced_camera_mode_from_key(advanced_camera_mode_key(mode)) == mode);
    for (int zoom = 0; zoom < ADVANCED_CAMERA_ZOOM_COUNT; ++zoom)
        CHECK(advanced_camera_zoom_from_key(advanced_camera_zoom_key(zoom)) == zoom);
    CHECK(std::string(advanced_camera_mode_key(ADVANCED_CAMERA_FOLLOW_PLAYER)) == "follow_player");
    CHECK(advanced_camera_mode_from_key("follow") == -1 && advanced_camera_mode_from_key(nullptr) == -1);
    CHECK(advanced_camera_zoom_from_key("60") == -1 && advanced_camera_zoom_from_key("") == -1);
    CHECK(advanced_camera_mode_or_default(-1) == ADVANCED_CAMERA_ORIGINAL && advanced_camera_mode_or_default(7) == ADVANCED_CAMERA_ORIGINAL);
    CHECK(advanced_camera_zoom_or_default(-1) == ADVANCED_CAMERA_ZOOM_DYNAMIC);
    CHECK(advanced_camera_zoom_scale(ADVANCED_CAMERA_ZOOM_DYNAMIC) == 0.0f && advanced_camera_zoom_scale(ADVANCED_CAMERA_ZOOM_50) == 0.5f &&
          advanced_camera_zoom_scale(ADVANCED_CAMERA_ZOOM_85) == 0.85f && advanced_camera_zoom_scale(ADVANCED_CAMERA_ZOOM_125) == 1.25f);
    CHECK(std::string(ADVANCED_CAMERA_MODE_KEY) == "camera_mode" && std::string(ADVANCED_CAMERA_ZOOM_KEY) == "camera_zoom");
}

void TestReferenceAndFit() {
    AdvancedCameraView view = NativeView(2000.0f, 300.0f, -1000, 8000);
    CHECK(Near(advanced_camera_reference_height(&view), kHeight));
    view.zoom_cap = 0.0f;
    CHECK(Near(advanced_camera_reference_height(&view), kHeight));
    view.zoom = NAN;
    CHECK(advanced_camera_reference_height(&view) == 0.0f);
    view = NativeView(2000.0f, 300.0f, -1000, 8000);

    // 50% on a long stage: twice the height, centred on the region vertically as the game centres its own wider view.
    AdvancedCameraShot shot = advanced_camera_fit(&view, {2100.0f, 350.0f, kHeight * 2.0f});
    CHECK(Near(shot.height, kHeight * 2.0f) && Near(shot.x, 2100.0f) && Near(shot.y, 300.0f));
    // Never past the stage's limits.
    shot = advanced_camera_fit(&view, {-800.0f, 300.0f, kHeight * 2.0f});
    CHECK(Near(shot.x, -1000.0f + kWidth));
    // A small room holds the zoom: never wider than its limits, centred.
    view = NativeView(1000.0f, 300.0f, 380, 1720);
    shot = advanced_camera_fit(&view, {1000.0f, 300.0f, kHeight * 2.0f});
    CHECK(Near(shot.height * kWidth / kHeight, 1340.0f) && Near(shot.x, 1050.0f));
    // A one-screen stage is a fixed screen.
    view = NativeView(1000.0f, 300.0f, int32_t(1000 - kWidth / 2), int32_t(1000 + kWidth / 2));
    CHECK(advanced_camera_fixed_screen(&view));
    const AdvancedCameraView long_stage = NativeView(1000.0f, 300.0f, -1000, 8000);
    CHECK(!advanced_camera_fixed_screen(&long_stage));
    // No limits and no region: nothing holds it.
    view = NativeView(1000.0f, 300.0f, -10000000, 10000000);
    view.bound_top = -100000.0f, view.bound_bottom = 100000.0f;
    shot = advanced_camera_fit(&view, {5000.0f, -40.0f, kHeight * 2.0f});
    CHECK(Near(shot.x, 5000.0f) && Near(shot.y, -40.0f) && Near(shot.height, kHeight * 2.0f));
    // Closer than the region: kept inside it.
    view = NativeView(1000.0f, 300.0f, -1000, 8000);
    shot = advanced_camera_fit(&view, {1000.0f, 0.0f, kHeight * 0.8f});
    CHECK(Near(shot.y, view.bound_top + kHeight * 0.4f));
    // A combat lock narrows the region's limits to one screen; the stage goes on, so the zoom holds and it is no fixed
    // screen.
    view = NativeView(2000.0f, 300.0f, int32_t(2000 - kWidth / 2), int32_t(2000 + kWidth / 2));
    view.stage_left = -1000, view.stage_right = 8000;
    CHECK(!advanced_camera_fixed_screen(&view));
    shot = advanced_camera_fit(&view, {2000.0f, 300.0f, kHeight * 2.0f});
    CHECK(Near(shot.height, kHeight * 2.0f) && Near(shot.x, 2000.0f));
    // A stage of one screen is fixed whatever its region says.
    view.stage_left = int32_t(2000 - kWidth / 2), view.stage_right = int32_t(2000 + kWidth / 2);
    CHECK(advanced_camera_fixed_screen(&view));
}

void TestEase() {
    const float aspect = kWidth / kHeight;
    AdvancedCameraShot current{1000.0f, 300.0f, kHeight}, target{1010.0f, 300.0f, kHeight};
    // A small move inside the dead zone does not move the camera.
    CHECK(Near(advanced_camera_ease(current, target, aspect).x, 1000.0f));
    target = {1400.0f, 300.0f, kHeight * 1.5f};
    AdvancedCameraShot next = advanced_camera_ease(current, target, aspect);
    CHECK(next.x > 1000.0f && next.x < 1400.0f && next.height > kHeight && next.height < kHeight * 1.5f);
    for (int tick = 0; tick < 240; ++tick) next = advanced_camera_ease(next, target, aspect);
    CHECK(std::fabs(next.x - 1400.0f) <= 0.025f * next.height * aspect + 0.5f);
    CHECK(std::fabs(std::log(next.height / target.height)) <= 0.031f);
    // The lag stays bounded however far the target jumps.
    next = advanced_camera_ease(current, {9000.0f, 300.0f, kHeight}, aspect);
    CHECK(9000.0f - next.x <= 0.35f * kWidth + 1.0f);
}

// A layer pass's matrices as the view build and the pass setup make them: canvas 812 x 456, a 1920 x 1080 viewport.
void LayerPass(uint8_t* set, float cx, float cy, float parallax, float height) {
    std::memset(set, 0, 0x2a8);
    const float s = 456.0f / height;
    float view[16] = {s, 0, 0, 0, 0, s, 0, 0, 0, 0, 1, 0, -cx * parallax * s, -cy * parallax * s, 0, 1};
    float projection[16] = {2.0f / 812.0f, 0, 0, 0, 0, -2.0f / 456.0f, 0, 0, 0, 0, 1.0f / 1500.0f, 0, 0, 0, 0, 1};
    float viewport[16] = {960.0f, 0, 0, 0, 0, -540.0f, 0, 0, 0, 0, 1, 0, 960.0f, 540.0f, 0, 1};
    auto multiply = [](const float a[16], const float b[16], float out[16]) {
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) {
                out[r * 4 + c] = 0;
                for (int k = 0; k < 4; ++k) out[r * 4 + c] += a[r * 4 + k] * b[k * 4 + c];
            }
    };
    float vp[16], forward[16];
    multiply(view, projection, vp);
    multiply(vp, viewport, forward);
    // The window-to-world inverse of this 2D affine forward (z ignored).
    const float det = forward[0] * forward[5] - forward[1] * forward[4];
    float inverse[16] = {forward[5] / det, -forward[1] / det, 0, 0, -forward[4] / det, forward[0] / det, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    inverse[12] = -(forward[12] * inverse[0] + forward[13] * inverse[4]);
    inverse[13] = -(forward[12] * inverse[1] + forward[13] * inverse[5]);
    std::memcpy(set + 0x100, projection, 64);
    std::memcpy(set + 0x140, view, 64);
    std::memcpy(set + 0x180, viewport, 64);
    std::memcpy(set + 0x1c0, vp, 64);
    std::memcpy(set + 0x200, forward, 64);
    std::memcpy(set + 0x240, inverse, 64);
}

AdvancedCameraPoint Through(const uint8_t* set, size_t offset, float x, float y) {
    const float* m = reinterpret_cast<const float*>(set + offset);
    return {x * m[0] + y * m[4] + m[12], x * m[1] + y * m[5] + m[13]};
}

void TestSetTransform() {
    Block block(0x300);
    uint8_t* set = block.data();
    for (const float parallax : {1.0f, 0.4f}) {
        LayerPass(set, 2000.0f, 300.0f, parallax, kHeight);
        const AdvancedCameraTransform transform{{150.0f, -20.0f}, 1.25f};
        advanced_camera_apply_set(set, &transform, parallax, parallax);
        // The presented centre (times the layer's parallax) is the middle of the screen, and the world is 1.25 times larger.
        const float px = (2000.0f + 150.0f) * parallax, py = (300.0f - 20.0f) * parallax;
        const AdvancedCameraPoint centre = Through(set, 0x1c0, px, py), side = Through(set, 0x1c0, px + 100.0f, py);
        CHECK(Near(centre.x, 0.0f, 1e-4f) && Near(centre.y, 0.0f, 1e-4f));
        CHECK(Near(side.x, 1.25f * 100.0f * (456.0f / kHeight) * 2.0f / 812.0f));
        const AdvancedCameraPoint window = Through(set, 0x200, px, py);
        CHECK(Near(window.x, 960.0f) && Near(window.y, 540.0f));
        const AdvancedCameraPoint back = Through(set, 0x240, Through(set, 0x200, px + 37.0f, py - 11.0f).x,
                                                 Through(set, 0x200, px + 37.0f, py - 11.0f).y);
        CHECK(Near(back.x, px + 37.0f) && Near(back.y, py - 11.0f));
    }
    // The identity changes nothing.
    LayerPass(set, 2000.0f, 300.0f, 1.0f, kHeight);
    std::vector<uint8_t> before(set, set + 0x2a8);
    const AdvancedCameraTransform identity{{0.0f, 0.0f}, 1.0f};
    advanced_camera_apply_set(set, &identity, 1.0f, 1.0f);
    CHECK(std::memcmp(before.data(), set, 0x2a8) == 0);
}

void TestPointerAffine() {
    Block field_block(0x300), screen_block(0x300);
    uint8_t *field = field_block.data(), *screen = screen_block.data();
    LayerPass(field, 2000.0f, 300.0f, 1.0f, kHeight);
    // The pointer's screen pass: a 1280 x 720 canvas on the same viewport.
    std::memset(screen, 0, 0x2a8);
    float forward[16] = {1.5f, 0, 0, 0, 0, -1.5f, 0, 0, 0, 0, 1, 0, 960.0f, 540.0f, 0, 1};
    float inverse[16] = {1 / 1.5f, 0, 0, 0, 0, -1 / 1.5f, 0, 0, 0, 0, 1, 0, -640.0f, 360.0f, 0, 1};
    std::memcpy(screen + 0x200, forward, 64);
    std::memcpy(screen + 0x240, inverse, 64);
    const AdvancedCameraTransform transform{{120.0f, 30.0f}, 0.75f};
    const AdvancedCameraAffine affine = advanced_camera_pointer_affine(
        &transform, 1.0f, 1.0f, reinterpret_cast<const float*>(field + 0x200), reinterpret_cast<const float*>(field + 0x180),
        forward, inverse);
    // A world point drawn by the game's playfield at pointer p must be drawn by the presented playfield at affine(p).
    const float wx = 2250.0f, wy = 210.0f;
    const AdvancedCameraPoint logical_window = Through(field, 0x200, wx, wy);
    const AdvancedCameraPoint p = {(logical_window.x - 960.0f) / 1.5f, -(logical_window.y - 540.0f) / 1.5f};
    advanced_camera_apply_set(field, &transform, 1.0f, 1.0f);
    const AdvancedCameraPoint presented_window = Through(field, 0x200, wx, wy);
    const AdvancedCameraPoint expected = {(presented_window.x - 960.0f) / 1.5f, -(presented_window.y - 540.0f) / 1.5f};
    const AdvancedCameraPoint moved = {affine.a * p.x + affine.c * p.y + affine.e, affine.b * p.x + affine.d * p.y + affine.f};
    CHECK(Near(moved.x, expected.x, 1e-3f) && Near(moved.y, expected.y, 1e-3f));
    const AdvancedCameraTransform identity{{0.0f, 0.0f}, 1.0f};
    const AdvancedCameraAffine none = advanced_camera_pointer_affine(&identity, 1.0f, 1.0f, forward, forward, forward, inverse);
    CHECK(none.a == 1.0f && none.b == 0.0f && none.c == 0.0f && none.d == 1.0f && none.e == 0.0f && none.f == 0.0f);
}

// The game objects the per-tick state reads.
struct Game {
    Block camera{0x400}, stage{0x200}, map{0x400}, layers{0x100}, layer{0x400};
    Block units[3] = {Block(0x200), Block(0x200), Block(0x200)}, actors[3] = {Block(0xa00), Block(0xa00), Block(0xa00)};
    Block world{0x300}, director{0xa00}, controller{0xb00};
    uint64_t vtable = 0;

    Game() {
        Put<uint64_t>(camera.data(), 0x20, stage.address());
        Put<int32_t>(stage.data(), 0x74, 0);
        Put<uint64_t>(stage.data(), 0xb8, map.address());
        for (int i = 0; i < 16; ++i) Put<uint64_t>(layers.data(), size_t(i) * 8, layer.address());
        Put<uint64_t>(map.data(), 0x368, layers.address());
        Put<uint64_t>(map.data(), 0x370, layers.address() + 16 * 8);
        Put<float>(layer.data(), 0x348, 1.0f);
        Put<float>(layer.data(), 0x34c, 1.0f);
        for (int i = 0; i < 3; ++i) {
            Put<uint64_t>(units[i].data(), 0x1e0, actors[i].address());
            Put<int8_t>(actors[i].data(), 0x103, 0x10);
            Put<uint64_t>(actors[i].data(), 0x998, world.address());
        }
        Put<uint64_t>(world.data(), 0x220, director.address());
        Put<uint64_t>(director.data(), 0x9b8, controller.address());
        vtable = controller.address() + 0x10;
        Put<uint64_t>(controller.data(), 0, vtable);
        View(NativeView(2000.0f, 300.0f, -1000, 8000));
    }

    void View(const AdvancedCameraView& view) {
        Put<AdvancedCameraPoint>(camera.data(), 0x70, view.centre);
        const float bounds[4] = {view.bound_left, view.bound_top, view.bound_right, view.bound_bottom};
        const float rect[4] = {view.left, view.top, view.right, view.bottom};
        std::memcpy(camera.data() + 0x88, bounds, sizeof(bounds));
        std::memcpy(camera.data() + 0x9c, rect, sizeof(rect));
        Put<float>(camera.data(), 0xc4, view.zoom);
        Put<float>(camera.data(), 0xc8, view.zoom_cap);
        Put<int32_t>(camera.data(), 0xe4, view.limit_left);
        Put<int32_t>(camera.data(), 0xe8, view.limit_right);
        Put<int32_t>(camera.data(), 0xec, view.stage_left);
        Put<int32_t>(camera.data(), 0xf0, view.stage_right);
    }

    void Actor(int i, float x, float y, float z) {
        const float position[3] = {x, y, z};
        std::memcpy(actors[i].data() + 0x3f0, position, sizeof(position));
    }

    // One simulation tick: the camera, the local players' units, then the commit's settle.
    void Tick(std::initializer_list<int> locals = {}) {
        advanced_camera_observe_camera(camera.data());
        int slot = 0;
        for (const int i : locals) advanced_camera_observe_unit(units[i].address(), slot++, 1);
        advanced_camera_settle();
    }
};

int g_mode = ADVANCED_CAMERA_ORIGINAL, g_zoom = ADVANCED_CAMERA_ZOOM_DYNAMIC;
int Mode() { return g_mode; }
int Zoom() { return g_zoom; }

void TestTicks() {
    Game game;
    advanced_camera_reset();
    advanced_camera_set_settings_source(Mode, Zoom);
    advanced_camera_set_controller_vtable(game.vtable);
    g_mode = ADVANCED_CAMERA_ORIGINAL, g_zoom = ADVANCED_CAMERA_ZOOM_DYNAMIC;

    // Original + Dynamic: the game's own camera, every set untouched.
    game.Tick();
    CHECK(advanced_camera_reason() == ADVANCED_CAMERA_DEFAULTS);
    CHECK(advanced_camera_transform_identity(advanced_camera_transform()));
    Block set_block(0x300);
    LayerPass(set_block.data(), 2000.0f, 300.0f, 1.0f, kHeight);
    std::vector<uint8_t> before(set_block.data(), set_block.data() + 0x2a8);
    CHECK(advanced_camera_commit(set_block.data(), 0x10) == 0 && std::memcmp(before.data(), set_block.data(), 0x2a8) == 0);
    float cx = 0, width = 0;
    CHECK(advanced_camera_presented(&cx, &width) == 0);

    // Switching live to 75% eases in from the game's view, then holds 75% of the single-player framing.
    g_zoom = ADVANCED_CAMERA_ZOOM_75;
    game.Tick();
    const float first = advanced_camera_transform()->scale;
    CHECK(first < 1.0f && first > 0.75f);
    for (int tick = 0; tick < 200; ++tick) game.Tick();
    CHECK(Near(advanced_camera_transform()->scale, 0.75f, 2e-3f) && advanced_camera_reason() == ADVANCED_CAMERA_ACTIVE);
    CHECK(advanced_camera_presented(&cx, &width) == 1 && Near(cx, 2000.0f) && Near(width, kWidth / 0.75f, 2e-3f));
    CHECK(advanced_camera_commit(set_block.data(), 0x10) == 1 && advanced_camera_commit(set_block.data(), 0x28) == 0);

    // A cut (the game's camera jumped) snaps to the new place at once.
    AdvancedCameraView moved = NativeView(6000.0f, 300.0f, -1000, 8000);
    game.View(moved);
    game.Tick();
    CHECK(Near(advanced_camera_transform()->offset.x, 0.0f) && Near(advanced_camera_transform()->scale, 0.75f, 2e-3f));

    // Follow Player: one local player, the centre goes to them.
    g_mode = ADVANCED_CAMERA_FOLLOW_PLAYER, g_zoom = ADVANCED_CAMERA_ZOOM_DYNAMIC;
    game.Actor(0, 6300.0f, 300.0f, 0.0f);
    for (int tick = 0; tick < 300; ++tick) game.Tick({0});
    CHECK(std::fabs(advanced_camera_transform()->offset.x - 300.0f) <= 0.025f * kWidth + 1.0f);
    // Two players on this PC share the screen: back to the game's centre.
    game.Actor(1, 5800.0f, 300.0f, 0.0f);
    for (int tick = 0; tick < 300; ++tick) game.Tick({0, 1});
    CHECK(std::fabs(advanced_camera_transform()->offset.x) <= 0.025f * kWidth + 1.0f);
    // A dead player is no target.
    Put<int8_t>(game.actors[0].data(), 0x103, int8_t(0x82));
    game.Tick({0});
    Put<int8_t>(game.actors[0].data(), 0x103, 0x10);

    // A script owns the camera: back to the game's own framing, quickly.
    g_mode = ADVANCED_CAMERA_STABLE, g_zoom = ADVANCED_CAMERA_ZOOM_50;
    for (int tick = 0; tick < 300; ++tick) game.Tick({0});
    CHECK(advanced_camera_reason() == ADVANCED_CAMERA_ACTIVE && Near(advanced_camera_transform()->scale, 0.5f, 2e-3f));
    Put<uint32_t>(game.controller.data(), 0xaf8, 4u);
    for (int tick = 0; tick < 120; ++tick) game.Tick({0});
    CHECK(advanced_camera_reason() == ADVANCED_CAMERA_SCRIPTED && Near(advanced_camera_transform()->scale, 1.0f, 1e-2f));
    Put<uint32_t>(game.controller.data(), 0xaf8, 0x18u); // speeds only: not a framing override
    for (int tick = 0; tick < 300; ++tick) game.Tick({0});
    CHECK(advanced_camera_reason() == ADVANCED_CAMERA_ACTIVE && Near(advanced_camera_transform()->scale, 0.5f, 2e-3f));

    // A one-screen stage and a missing view show the game's camera.
    game.View(NativeView(1000.0f, 300.0f, int32_t(1000 - kWidth / 2), int32_t(1000 + kWidth / 2)));
    game.Tick();
    CHECK(advanced_camera_reason() == ADVANCED_CAMERA_FIXED_SCREEN && advanced_camera_transform_identity(advanced_camera_transform()));
    advanced_camera_settle();
    CHECK(advanced_camera_reason() == ADVANCED_CAMERA_NO_VIEW && advanced_camera_transform_identity(advanced_camera_transform()));
    // Another view's camera (stage view index 1) is not the main view.
    Put<int32_t>(game.stage.data(), 0x74, 1);
    game.View(moved);
    game.Tick();
    CHECK(advanced_camera_reason() == ADVANCED_CAMERA_NO_VIEW);
    Put<int32_t>(game.stage.data(), 0x74, 0);

    // A closer view keeps the local player inside it.
    g_mode = ADVANCED_CAMERA_ORIGINAL, g_zoom = ADVANCED_CAMERA_ZOOM_125;
    game.Actor(0, 6000.0f + kWidth * 0.45f, 300.0f, 0.0f);
    for (int tick = 0; tick < 200; ++tick) game.Tick({0});
    const float half = kWidth / 1.25f * 0.5f, edge = 6000.0f + advanced_camera_transform()->offset.x + half;
    CHECK(6000.0f + kWidth * 0.45f <= edge - kWidth / 1.25f * 0.12f + 0.5f);
    advanced_camera_set_settings_source(nullptr, nullptr);
    advanced_camera_set_controller_vtable(0);
}

void TestPointerHook() {
    Game game;
    advanced_camera_reset();
    advanced_camera_set_settings_source(Mode, Zoom);
    g_mode = ADVANCED_CAMERA_ORIGINAL, g_zoom = ADVANCED_CAMERA_ZOOM_50;
    game.Tick();
    std::vector<uint8_t> bank(size_t(0x2b) * 0xb30, 0);
    LayerPass(bank.data() + 0x10 * 0xb30, 2000.0f, 300.0f, 1.0f, kHeight);
    float forward[16] = {1.5f, 0, 0, 0, 0, -1.5f, 0, 0, 0, 0, 1, 0, 960.0f, 540.0f, 0, 1};
    float inverse[16] = {1 / 1.5f, 0, 0, 0, 0, -1 / 1.5f, 0, 0, 0, 0, 1, 0, -640.0f, 360.0f, 0, 1};
    std::memcpy(bank.data() + 0x28 * 0xb30 + 0x200, forward, 64);
    std::memcpy(bank.data() + 0x28 * 0xb30 + 0x240, inverse, 64);
    advanced_camera_observe_bank(bank.data());
    Block frame(0x100);
    GuestRegs regs{};
    regs.rbp = frame.address() + 0x80;
    Put<float>(frame.data(), 0x80 - 0x38, 100.0f);
    Put<float>(frame.data(), 0x80 - 0x34, 50.0f);
    advanced_camera_pointer_hook(&regs);
    // At 50% around the same centre, the pointer's place halves its distance from the middle.
    CHECK(Near(Get<float>(frame.data(), 0x80 - 0x38), 50.0f, 1e-3f) && Near(Get<float>(frame.data(), 0x80 - 0x34), 25.0f, 1e-3f));
    g_zoom = ADVANCED_CAMERA_ZOOM_DYNAMIC;
    game.Tick();
    advanced_camera_observe_bank(bank.data());
    Put<float>(frame.data(), 0x80 - 0x38, 100.0f);
    advanced_camera_pointer_hook(&regs);
    CHECK(Get<float>(frame.data(), 0x80 - 0x38) == 100.0f);
    advanced_camera_set_settings_source(nullptr, nullptr);
}

void TestPointerInstall() {
    constexpr uint64_t kSize = 0x10000, kEntry = 0x100, kSite = 0x4000;
    std::vector<uint8_t> memory(kSize + 0x2000, 0);
    static const uint8_t read[] = {0x8b, 0x45, 0xc8, 0x31, 0xff};
    std::memcpy(memory.data() + kSite, read, sizeof(read));
    std::vector<uint8_t> original = memory;
    uint8_t* stubs = memory.data() + kSize;
    CHECK(advanced_camera_pointer_install(memory.data(), kSize, kEntry, kSite, stubs, 1) == 0);
    memory[kSite + 2] ^= 0x10;
    CHECK(advanced_camera_pointer_install(memory.data(), kSize, kEntry, kSite, stubs, advanced_camera_pointer_stub_bytes()) == 0);
    memory[kSite + 2] ^= 0x10;
    CHECK(std::memcmp(memory.data(), original.data(), kSize) == 0);
    CHECK(advanced_camera_pointer_install(memory.data(), kSize, kEntry, kSite, stubs, advanced_camera_pointer_stub_bytes()) == 1);
    CHECK(memory[kSite] == 0xe9);
}

// True Ultrawide's world group, installed alone, drives the camera in its fixed order and draws the moved sets only.
void TestSharedWorldHooks() {
    const UltrawideRecord* record = &ultrawide_records[0];
    const size_t stub_room = ultrawide_hooks_stub_bytes();
    std::vector<uint8_t> memory(size_t(record->image.size) + stub_room, 0);
    GuestHook hooks[ULTRAWIDE_HOOK_COUNT];
    ultrawide_record_hooks(record, hooks);
    for (const GuestHook& hook : hooks) std::memcpy(memory.data() + hook.offset, hook.original, hook.length);
    const std::vector<uint8_t> clean = memory;
    char detail[400];
    ultrawide_hooks_forget();
    CHECK(ultrawide_hooks_install_world(memory.data(), record->image.size, record->image.entry, memory.data() + record->image.size,
                                        stub_room, detail, sizeof(detail)) == 1);
    CHECK(ultrawide_hooks_world_ready());
    // Only the camera view call and the frame commit were written.
    for (size_t h = 0; h < ULTRAWIDE_HOOK_COUNT; ++h) {
        const bool world = h >= ULTRAWIDE_FILL_HOOKS && h < ULTRAWIDE_FILL_HOOKS + ULTRAWIDE_WORLD_HOOKS;
        CHECK((std::memcmp(memory.data() + hooks[h].offset, clean.data() + hooks[h].offset, hooks[h].length) != 0) == world);
    }
    static const UltrawideCameraBridge bridge = {advanced_camera_observe_camera, advanced_camera_settle, advanced_camera_observe_bank,
                                                 advanced_camera_commit, advanced_camera_presented,
                                                 advanced_camera_present_view_projection};
    ultrawide_hooks_set_camera_bridge(&bridge);

    Game game;
    advanced_camera_reset();
    advanced_camera_set_settings_source(Mode, Zoom);
    g_mode = ADVANCED_CAMERA_ORIGINAL, g_zoom = ADVANCED_CAMERA_ZOOM_75;
    std::vector<uint8_t> passes(size_t(0x2b) * 0xb30, 0);
    for (int id = 0; id < 0x2b; ++id) {
        uint8_t* pass = passes.data() + size_t(id) * 0xb30;
        LayerPass(pass, 2000.0f, 300.0f, 1.0f, kHeight);
        pass[0xb20] = 1;
        std::memcpy(pass + 0x2b0 + 0x2d0, pass, 0x2a8);
    }
    GuestRegs camera{};
    camera.rdi = game.camera.address();
    ultrawide_camera_hook(&camera);
    for (int id = 0; id < 0x2b; ++id) {
        GuestRegs commit{};
        commit.rbx = uint64_t(uintptr_t(passes.data()));
        commit.r13 = uint64_t(id) * 0xb30;
        ultrawide_commit_hook(&commit);
    }
    const uint8_t* playfield = passes.data() + 0x10 * 0xb30;
    const AdvancedCameraPoint drawn = Through(playfield + 0x2b0 + 0x2d0, 0x1c0, 2100.0f, 300.0f);
    const AdvancedCameraPoint own = Through(playfield, 0x1c0, 2100.0f, 300.0f);
    CHECK(Near(drawn.x, own.x * 0.75f, 1e-4f));
    const uint8_t* screen = passes.data() + 0x28 * 0xb30;
    CHECK(std::memcmp(screen + 0x2b0 + 0x2d0, screen, 0x2a8) == 0);
    ultrawide_hooks_set_camera_bridge(nullptr);
    ultrawide_hooks_forget();
    advanced_camera_set_settings_source(nullptr, nullptr);
}

std::vector<uint8_t> ReadFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// The controller's vtable is found exactly once in each local game image (mapped images, image offsets as addresses).
void TestControllerOnLocalImages() {
    const std::filesystem::path folder = std::filesystem::path(DCP_SOURCE_DIR) / "build" / "research" / "archaeology" / "img";
    int seen = 0;
    for (const char* name : {"us100.img", "ru101.img", "jp100.img", "jp102.img", "jp103.img", "hk100.img"}) {
        const std::vector<uint8_t> image = ReadFile(folder / name);
        if (image.empty()) continue;
        ++seen;
        const uint64_t vtable = advanced_camera_locate_controller_vtable(image.data(), image.size());
        CHECK(vtable != 0);
        std::printf("LOCAL-IMAGE|%s|controller vtable 0x%llx\n", name, static_cast<unsigned long long>(vtable));
    }
    if (!seen) std::printf("NO_EXECUTABLE: the controller lookup was not run on a real image\n");
}

} // namespace

int main() {
    TestSettings();
    TestReferenceAndFit();
    TestEase();
    TestSetTransform();
    TestPointerAffine();
    TestTicks();
    TestPointerHook();
    TestPointerInstall();
    TestSharedWorldHooks();
    TestControllerOnLocalImages();
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
