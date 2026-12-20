// The game objects Advanced Camera and True Aspect Ratio read each tick, for their test suites.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

#include "advanced_camera.h"

namespace camera_fixture {

inline bool Near(float a, float b, float tolerance = 1e-3f) {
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

inline AdvancedCameraView NativeView(float x, float y, int32_t left, int32_t right) {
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

// The game objects the per-tick state reads.
struct Game {
    Block camera{0x400}, stage{0x200}, map{0x400}, layers{0x100}, layer{0x400};
    Block units[4] = {Block(0x200), Block(0x200), Block(0x200), Block(0x200)};
    Block actors[4] = {Block(0xa00), Block(0xa00), Block(0xa00), Block(0xa00)};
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
        for (int i = 0; i < 4; ++i) {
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

} // namespace camera_fixture
