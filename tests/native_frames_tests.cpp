// Native high refresh rate (src/native_frames.h): the transform math, the per-tick schedule, a simulated game whose
// main thread queues model parts and whose render thread and workers run the hooked loop over the same guest
// structures, and the locator and installer on synthetic and local boot images. No window, no GPU, no game run.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "dcpgpu.h"
#include "guest_hook.h"
#include "native_frames.h"

namespace fs = std::filesystem;

namespace {

int g_checks = 0, g_failures = 0;

#define CHECK(condition)                                             \
    do {                                                             \
        ++g_checks;                                                  \
        if (!(condition)) {                                          \
            ++g_failures;                                            \
            std::printf("FAIL line %d: %s\n", __LINE__, #condition); \
        }                                                            \
    } while (0)

int g_allowed = NATIVE_FRAMES_MAX;
int g_vsync = 0;
uint64_t g_now = 1'000'000'000ull;
uint64_t g_slept = 0;
uint64_t g_overshoot = 0;

uint64_t FakeNow() { return g_now; }
// A yield (a sleep of 0) lets a little time pass; a coarse timer wakes `g_overshoot` late.
void FakeSleep(uint64_t ns) {
    g_now += ns ? ns + g_overshoot : 20000;
    g_slept += ns;
}

} // namespace

extern "C" int dcpgpu_native_frames_allowed(void) { return g_allowed; }
extern "C" int dcpgpu_vsync_enabled(void) { return g_vsync; }
extern "C" void dcpgpu_present_counts(DcpPresentCounts* out) { *out = DcpPresentCounts{}; }

namespace {

using Matrix = std::array<float, 16>;
constexpr double kTick = 1e9 / 59.94;

Matrix Identity() { return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; }

Matrix Model(float x, float y, float scale = 1.0f, float angle = 0.0f) {
    const float c = std::cos(angle) * scale, s = std::sin(angle) * scale;
    return {c, s, 0, 0, -s, c, 0, 0, 0, 0, 1, 0, x, y, 0, 1};
}

// The 812 x 456 world canvas around a camera at (cx, cy).
Matrix ViewProjection(float cx, float cy = 0.0f, float zoom = 1.0f) {
    const float a = zoom / 406.0f, b = zoom / 228.0f;
    return {a, 0, 0, 0, 0, b, 0, 0, 0, 0, 1.0f / 1500.0f, 0, -cx * a, -cy * b, 0, 1};
}

Matrix Multiply(const Matrix& a, const Matrix& b) {
    Matrix out;
    native_frames_multiply(a.data(), b.data(), out.data());
    return out;
}

bool Near(const Matrix& a, const Matrix& b, float tolerance = 1e-5f) {
    for (int i = 0; i < 16; ++i)
        if (std::fabs(a[i] - b[i]) > tolerance * std::max(1.0f, std::fabs(b[i]))) return false;
    return true;
}

Matrix Lerp(const Matrix& a, const Matrix& b, float t) {
    Matrix out;
    for (int i = 0; i < 16; ++i) out[i] = a[i] + (b[i] - a[i]) * t;
    return out;
}

void TestMatrices() {
    const Matrix vp = ViewProjection(120.0f, -30.0f, 1.25f);
    Matrix inverse;
    CHECK(native_frames_invert_affine(vp.data(), inverse.data()));
    CHECK(Near(Multiply(vp, inverse), Identity()));
    CHECK(Near(Multiply(inverse, vp), Identity()));
    Matrix singular = vp;
    singular[0] = 0;
    CHECK(!native_frames_invert_affine(singular.data(), inverse.data()));
    Matrix projective = vp;
    projective[11] = 1.0f;
    CHECK(!native_frames_invert_affine(projective.data(), inverse.data()));

    // The interpolated part matrix draws, through this tick's view projection, exactly at the blended screen transform.
    const Matrix vp_prev = ViewProjection(100.0f), vp_cur = ViewProjection(104.0f);
    const Matrix s_prev = Multiply(Model(10, 5), vp_prev), s_cur = Multiply(Model(14, 5), vp_cur);
    native_frames_invert_affine(vp_cur.data(), inverse.data());
    for (const float alpha : {0.25f, 0.5f, 0.75f}) {
        Matrix model;
        native_frames_interpolate(s_prev.data(), s_cur.data(), inverse.data(), alpha, model.data());
        CHECK(Near(Multiply(model, vp_cur), Lerp(s_prev, s_cur, alpha), 1e-4f));
    }
    Matrix model;
    native_frames_interpolate(s_prev.data(), s_cur.data(), inverse.data(), 1.0f, model.data());
    CHECK(Near(model, Model(14, 5), 1e-3f));
}

void TestSimilarity() {
    const Matrix vp = ViewProjection(0.0f);
    const Matrix a = Multiply(Model(0, 0), vp);
    CHECK(native_frames_similar(a.data(), Multiply(Model(6, -3), vp).data()));          // walking
    CHECK(native_frames_similar(a.data(), Multiply(Model(40, 0), vp).data()));          // a dash
    CHECK(!native_frames_similar(a.data(), Multiply(Model(200, 0), vp).data()));        // a teleport
    CHECK(!native_frames_similar(a.data(), Multiply(Model(0, 120), vp).data()));
    CHECK(native_frames_similar(a.data(), Multiply(Model(0, 0, 1.0f, 0.15f), vp).data())); // a limb swinging
    CHECK(!native_frames_similar(a.data(), Multiply(Model(0, 0, 1.0f, 1.2f), vp).data()));  // a new pose
    Matrix mirrored = Model(0, 0);
    mirrored[0] = -1.0f;
    CHECK(!native_frames_similar(a.data(), Multiply(mirrored, vp).data()));                // turning around
    CHECK(!native_frames_similar(a.data(), Multiply(Model(0, 0, 0.0f), vp).data()));       // hidden by a zero scale
    CHECK(!native_frames_similar(a.data(), Multiply(Model(0, 0, 2.0f), vp).data()));

    CHECK(!native_frames_camera_cut(ViewProjection(0).data(), ViewProjection(3).data()));
    CHECK(!native_frames_camera_cut(ViewProjection(0).data(), ViewProjection(0, 0, 1.03f).data()));
    CHECK(native_frames_camera_cut(ViewProjection(0).data(), ViewProjection(300).data()));
    CHECK(native_frames_camera_cut(ViewProjection(0).data(), ViewProjection(0, 0, 1.5f).data()));
}

void TestSchedule() {
    CHECK(native_frames_fit(2, kTick, 3e6) == 2);
    CHECK(native_frames_fit(2, kTick, 6.5e6) == 2);
    CHECK(native_frames_fit(2, kTick, 7.5e6) == 1);
    CHECK(native_frames_fit(4, kTick, 2e6) == 4);
    CHECK(native_frames_fit(4, kTick, 3e6) == 3);
    CHECK(native_frames_fit(4, kTick, 20e6) == 1);
    CHECK(native_frames_fit(1, kTick, 0) == 1);
    CHECK(native_frames_slot_ns(1000, kTick, 0, 2) == 1000);
    CHECK(native_frames_slot_ns(1000, kTick, 1, 2) == 1000 + uint64_t(kTick / 2));
    CHECK(native_frames_slot_ns(0, kTick, 3, 4) == uint64_t(kTick * 3 / 4));
}

// ---- a simulated game

constexpr int kPasses = 3, kBuckets = 2, kNodesPerBucket = 64;
constexpr uint64_t kPassSize = 0xb30, kSetSize = 0x2d0, kCommandSize = 0x280, kMutated = 0x19b;

struct Draw {
    int pass, bucket;
    uint64_t part;
    Matrix model;
    uint8_t look = 0;    // seeds the bytes outside the matrix: colours, UVs, sort keys
    bool hooked = true;  // false: a text or primitive node, which the part hook never sees
};

struct Drawn {
    bool interpolated_slot;
    std::vector<Matrix> screens;   // per pass, in draw order
    std::vector<uint64_t> parts;   // the part each screen belongs to
    std::vector<int> passes;
    uint8_t first_mutable = 0;
    uint8_t first_header = 0;
    uint64_t started = 0;
    int changed_nodes = 0;         // nodes drawn with bytes other than the game queued (matrices of parts aside)
};

struct Game {
    std::vector<uint8_t> ring = std::vector<uint8_t>(1 << 20);
    alignas(16) uint8_t ring_desc[0x40] = {};
    std::vector<uint8_t> passes = std::vector<uint8_t>(kPasses * kPassSize);
    alignas(16) uint8_t frame[0x300] = {};
    struct SetStore {
        alignas(16) uint8_t buckets[kBuckets][0x20];
        uint64_t nodes[kBuckets][kNodesPerBucket];
    } stores[kPasses][3] = {};
    uint64_t head = 0;
    std::map<uint64_t, uint64_t> node_part;
    std::map<uint64_t, std::pair<bool, std::vector<uint8_t>>> queued;  // node -> part hook saw it, bytes
    Matrix vps[kPasses];
    int np = 0, resets = 0, clears = 0, skipped_waits = 0;
    std::vector<Drawn> frames;
    uint64_t next_kick = 0;
    bool late = false;
    double tick_ns = kTick;      // the game's own tick, which may drift from 59.94 Hz
    uint64_t handoff_delay = 0;  // from the kick to the render thread taking the tick

    uint64_t Pass(int p) { return reinterpret_cast<uint64_t>(passes.data()) + p * kPassSize; }
    uint8_t& Index(int p) { return passes[p * kPassSize + 0xb20]; }
    uint64_t Set(int p, int s) { return Pass(p) + 0x2b0 + s * kSetSize; }
    uint64_t Job() { return reinterpret_cast<uint64_t>(frame) + 0x18; }

    static void Put64(uint64_t at, uint64_t v) { std::memcpy(reinterpret_cast<void*>(at), &v, 8); }
    static uint64_t Get64(uint64_t at) {
        uint64_t v;
        std::memcpy(&v, reinterpret_cast<void*>(at), 8);
        return v;
    }

    Game() {
        Put64(reinterpret_cast<uint64_t>(ring_desc) + 0x8, reinterpret_cast<uint64_t>(ring.data()));
        const uint32_t size = static_cast<uint32_t>(ring.size());
        std::memcpy(ring_desc + 0x18, &size, 4);
        Put64(Job() + 0x8, Pass(0));
        Put64(Job() + 0x10, Pass(kPasses));
        for (int p = 0; p < kPasses; ++p) {
            vps[p] = ViewProjection(0);
            for (int s = 0; s < 3; ++s) {
                auto& store = stores[p][s];
                Put64(Set(p, s) + 0x2b0, reinterpret_cast<uint64_t>(store.buckets[0]));
                Put64(Set(p, s) + 0x2b8, reinterpret_cast<uint64_t>(store.buckets[kBuckets]));
                for (int b = 0; b < kBuckets; ++b) {
                    Put64(reinterpret_cast<uint64_t>(store.buckets[b]) + 0x8, reinterpret_cast<uint64_t>(store.nodes[b]));
                    Put64(reinterpret_cast<uint64_t>(store.buckets[b]) + 0x10, reinterpret_cast<uint64_t>(store.nodes[b]));
                }
            }
        }
        const int32_t ticks = 1;
        std::memcpy(frame + 0x244, &ticks, 4);
    }

    uint64_t Alloc() {
        if (head + kCommandSize > ring.size()) head = 0;
        const uint64_t node = reinterpret_cast<uint64_t>(ring.data()) + head;
        head += kCommandSize;
        std::memset(reinterpret_cast<void*>(node), 0, kCommandSize);
        return node;
    }

    // The main thread's last tick of a frame: parts are queued into the sets being filled, then the commit hands
    // them over.
    void Tick(const std::vector<Draw>& draws) {
        const uint64_t base = reinterpret_cast<uint64_t>(ring.data());
        Put64(reinterpret_cast<uint64_t>(ring_desc) + 0x28, base + head);
        for (const Draw& draw : draws) {
            const int s = Index(draw.pass);
            const uint64_t node = Alloc();
            std::memcpy(reinterpret_cast<void*>(node + 0x10), draw.model.data(), 64);
            auto* bytes = reinterpret_cast<uint8_t*>(node);
            for (uint64_t i = 0; draw.look && i < kCommandSize; ++i)
                if ((i < 0x10 || i >= 0x50) && i != kMutated) bytes[i] = static_cast<uint8_t>(draw.look + i * 31);
            queued[node] = {draw.hooked, std::vector<uint8_t>(bytes, bytes + kCommandSize)};
            if (draw.hooked) {
                GuestRegs regs{};
                regs.rbx = node;
                regs.r14 = draw.part;
                native_frames_part_hook(&regs);
                CHECK(!regs.skip);
            }
            const uint64_t bucket = reinterpret_cast<uint64_t>(stores[draw.pass][s].buckets[draw.bucket]);
            const uint64_t end = Get64(bucket + 0x10);
            Put64(end, node);
            Put64(bucket + 0x10, end + 8);
            node_part[node] = draw.part;
        }
        Put64(reinterpret_cast<uint64_t>(ring_desc) + 0x20, base + head);
        for (int p = 0; p < kPasses; ++p) {
            const int s = Index(p);
            std::memcpy(reinterpret_cast<void*>(Set(p, s) + 0x1c0), vps[p].data(), 64);
            std::memset(reinterpret_cast<void*>(Set(p, s)), 0x11, 8);
            Index(p) = static_cast<uint8_t>((s + 1) % 3);
            ResetSet(p, (s + 1) % 3);
        }
        std::vector<uint8_t> before(frame, frame + sizeof(frame));
        const std::vector<uint8_t> passes_before = passes;
        GuestRegs regs{};
        regs.r14 = reinterpret_cast<uint64_t>(frame);
        regs.rsi = Job();
        native_frames_kick_hook(&regs);
        CHECK(!regs.skip);
        CHECK(std::equal(before.begin(), before.end(), frame));
        CHECK(passes_before == passes);
    }

    // Only a part's matrix may differ from what the game queued; a node no part hook saw is never touched.
    int Changed(uint64_t node) const {
        const auto found = queued.find(node);
        if (found == queued.end()) return 1;
        const auto* now = reinterpret_cast<const uint8_t*>(node);
        const auto& [hooked, bytes] = found->second;
        for (uint64_t i = 0; i < kCommandSize; ++i)
            if (!(hooked && i >= 0x10 && i < 0x50) && now[i] != bytes[i]) return 1;
        return 0;
    }

    void ResetSet(int p, int s) {
        for (int b = 0; b < kBuckets; ++b) {
            const uint64_t bucket = reinterpret_cast<uint64_t>(stores[p][s].buckets[b]);
            Put64(bucket + 0x10, Get64(bucket + 0x8));
        }
    }

    void Render(double render_ns) {
        Render([render_ns](uint64_t) { return render_ns; });
    }

    // The render thread from the wake for a tick to its next real wait; the workers draw, sort and mark the commands
    // and write the set header as the game's executor does. `cost` is a frame's draw time from its start.
    void Render(const std::function<double(uint64_t)>& cost) {
        for (;;) {
            GuestRegs begin{};
            begin.rbx = Job();
            native_frames_begin_hook(&begin);
            Drawn drawn;
            drawn.started = g_now;
            bool first = true;
            for (int p = 0; p < kPasses; ++p) {
                const int s = (Index(p) + 2) % 3;
                const uint64_t set = Set(p, s);
                if (first) drawn.first_header = *reinterpret_cast<uint8_t*>(set);
                *reinterpret_cast<uint8_t*>(set) = 0x77;
                Matrix vp;
                std::memcpy(vp.data(), reinterpret_cast<void*>(set + 0x1c0), 64);
                for (int b = 0; b < kBuckets; ++b) {
                    const uint64_t bucket = reinterpret_cast<uint64_t>(stores[p][s].buckets[b]);
                    const uint64_t nb = Get64(bucket + 0x8), ne = Get64(bucket + 0x10);
                    for (uint64_t at = nb; at < ne; at += 8) {
                        const uint64_t node = Get64(at);
                        Matrix m;
                        std::memcpy(m.data(), reinterpret_cast<void*>(node + 0x10), 64);
                        drawn.screens.push_back(Multiply(m, vp));
                        drawn.parts.push_back(node_part[node]);
                        drawn.passes.push_back(p);
                        drawn.changed_nodes += Changed(node);
                        uint8_t& mutable_byte = *reinterpret_cast<uint8_t*>(node + kMutated);
                        if (first) drawn.first_mutable = mutable_byte, first = false;
                        mutable_byte = 0xff;
                    }
                    std::reverse(reinterpret_cast<uint64_t*>(nb), reinterpret_cast<uint64_t*>(ne));
                }
                GuestRegs reset{};
                native_frames_reset_hook(&reset);
                if (!reset.skip) {
                    ResetSet(p, s);
                    ++resets;
                }
            }
            g_now += static_cast<uint64_t>(cost(drawn.started));
            GuestRegs np{};
            native_frames_np_hook(&np);
            np_count_frame(np.skip);
            frames.push_back(drawn);
            GuestRegs clear{};
            native_frames_clear_hook(&clear);
            GuestRegs wait{};
            native_frames_wait_hook(&wait);
            if (!clear.skip) {
                ++clears;
                CHECK(!wait.skip);
                break;
            }
            CHECK(wait.skip);
            ++skipped_waits;
        }
        late = late || g_now > next_kick;
    }

    void np_count_frame(uint64_t skipped) { np += skipped ? 0 : 1; }

    // One whole tick: the kick at its 59.94 Hz slot, the render thread, then the wait for the next one.
    void Run(const std::vector<Draw>& draws, double render_ns = 2e6) {
        Run(draws, [render_ns](uint64_t) { return render_ns; });
    }

    void Run(const std::vector<Draw>& draws, const std::function<double(uint64_t)>& cost) {
        if (!next_kick) next_kick = g_now;
        if (g_now < next_kick) g_now = next_kick;
        Tick(draws);
        next_kick += static_cast<uint64_t>(tick_ns);
        g_now += handoff_delay;
        Render(cost);
    }
};

// Synthetic presentation backpressure: frames are shown one per `present_ns` and at most `depth` wait to be shown; a
// frame drawn while that queue is full blocks inside its draw until the oldest is shown. Not a GPU measurement.
struct Presenter {
    double cpu_ns, present_ns;
    size_t depth;
    std::deque<uint64_t> shown_at;
    uint64_t last_shown = 0;

    Presenter(double cpu, double present, size_t queue) : cpu_ns(cpu), present_ns(present), depth(queue) {}

    double operator()(uint64_t start) {
        uint64_t submit = start + static_cast<uint64_t>(cpu_ns);
        while (!shown_at.empty() && shown_at.front() <= submit) shown_at.pop_front();
        if (shown_at.size() >= depth) {
            submit = shown_at.front();
            while (!shown_at.empty() && shown_at.front() <= submit) shown_at.pop_front();
        }
        last_shown = std::max(submit, last_shown) + static_cast<uint64_t>(present_ns);
        shown_at.push_back(last_shown);
        return static_cast<double>(submit - start);
    }
};

std::vector<Draw> Walkers(float x) {
    return {{0, 0, 0x1000, Model(x, 0)}, {0, 1, 0x2000, Model(-x, 10)}, {1, 0, 0x3000, Model(50, x)},
            {2, 0, 0x4000, Model(0, 0)}};
}

struct Window {
    uint64_t ticks = 0, renders = 0, interpolated = 0, late = 0, fallbacks = 0, step_downs = 0, step_ups = 0;
    uint64_t drawn[NATIVE_FRAMES_MAX] = {};
};

// What `ticks` ticks (300 are five seconds) drew under `cost`.
Window Measure(Game& game, int ticks, const std::function<double(uint64_t)>& cost) {
    NativeFramesStats a, b;
    native_frames_stats(&a);
    for (int t = 0; t < ticks; ++t) {
        game.Run(Walkers(float(t % 30)), cost);
        if (game.frames.size() > 64) game.frames.erase(game.frames.begin(), game.frames.end() - 8);
    }
    native_frames_stats(&b);
    Window w;
    w.ticks = b.ticks - a.ticks;
    w.renders = b.renders - a.renders;
    w.interpolated = b.interpolated - a.interpolated;
    w.late = b.late - a.late;
    w.fallbacks = b.fallback_budget - a.fallback_budget;
    w.step_downs = b.step_downs - a.step_downs;
    w.step_ups = b.step_ups - a.step_ups;
    for (int i = 0; i < NATIVE_FRAMES_MAX; ++i) w.drawn[i] = b.drawn[i] - a.drawn[i];
    return w;
}

Window Measure(Game& game, int ticks, double render_ns) {
    return Measure(game, ticks, [render_ns](uint64_t) { return render_ns; });
}

double Fps(const Window& w) { return w.ticks ? 59.94 * double(w.renders) / double(w.ticks) : 0.0; }

void Print(const char* name, const Window& w) {
    std::printf("synthetic %s: %.1f FPS, %llu late ticks, %llu budget fallbacks per %llu ticks\n", name, Fps(w),
                (unsigned long long)w.late, (unsigned long long)w.fallbacks, (unsigned long long)w.ticks);
}

void Prepare(Game& game, int frames = 2) {
    g_allowed = NATIVE_FRAMES_MAX;
    g_vsync = 0;
    g_overshoot = 0;
    native_frames_set_timing(FakeNow, FakeSleep);
    CHECK(native_frames_prepare(frames, reinterpret_cast<uint64_t>(game.ring_desc)));
}

const Drawn& FrameOf(const Game& game, size_t index) { return game.frames.at(index); }

Matrix ScreenOf(const Drawn& drawn, uint64_t part, int pass) {
    for (size_t i = 0; i < drawn.parts.size(); ++i)
        if (drawn.parts[i] == part && drawn.passes[i] == pass) return drawn.screens[i];
    return Identity();
}

void TestFirstTickDrawsOnce() {
    Game game;
    Prepare(game);
    game.Run(Walkers(0));
    CHECK(game.frames.size() == 1 && game.np == 1 && game.clears == 1 && game.skipped_waits == 0);
    CHECK(game.resets == kPasses);
    NativeFramesStats stats;
    native_frames_stats(&stats);
    CHECK(stats.kicks == 1 && stats.renders == 1 && stats.interpolated == 0 && stats.fallback_previous == 1);
}

void TestInterpolatedTick() {
    Game game;
    Prepare(game);
    game.Run(Walkers(0));
    const uint64_t kick = game.next_kick;
    game.Run(Walkers(8));
    CHECK(game.frames.size() == 3);
    const Drawn& mid = FrameOf(game, 1);
    const Drawn& own = FrameOf(game, 2);
    const Matrix vp = ViewProjection(0);
    // The interpolated frame draws every part halfway; the tick's own frame draws them as the game queued them.
    CHECK(Near(ScreenOf(mid, 0x1000, 0), Multiply(Model(4, 0), vp), 1e-4f));
    CHECK(Near(ScreenOf(mid, 0x2000, 0), Multiply(Model(-4, 10), vp), 1e-4f));
    CHECK(Near(ScreenOf(mid, 0x3000, 1), Multiply(Model(50, 4), vp), 1e-4f));
    CHECK(Near(ScreenOf(own, 0x1000, 0), Multiply(Model(8, 0), vp)));
    CHECK(Near(ScreenOf(own, 0x3000, 1), Multiply(Model(50, 8), vp)));
    // What the interpolated frame's draw changed is back for the tick's own frame: marks, draw order, set header.
    CHECK(own.first_mutable == 0 && own.first_header == 0x11);
    CHECK(own.parts == FrameOf(game, 1).parts);
    // NP callbacks and draw list resets happen once per tick, only in the tick's own frame; the event flag is cleared
    // and waited on once per tick.
    CHECK(game.np == 2 && game.resets == 2 * kPasses && game.clears == 2 && game.skipped_waits == 1);
    // The tick's own frame starts half a tick after the kick.
    CHECK(own.started + 1 >= kick + uint64_t(kTick / 2));
    CHECK(own.started <= kick + uint64_t(kTick / 2) + 100000);
    CHECK(!game.late);
}

void TestCameraScroll() {
    Game game;
    Prepare(game);
    const std::vector<Draw> scenery = {{0, 0, 0x9000, Model(300, -40)}};
    game.vps[0] = ViewProjection(100);
    game.Run(scenery);
    game.vps[0] = ViewProjection(106);
    game.Run(scenery);
    const Matrix expected = Lerp(Multiply(Model(300, -40), ViewProjection(100)), Multiply(Model(300, -40), ViewProjection(106)), 0.5f);
    CHECK(Near(ScreenOf(FrameOf(game, 1), 0x9000, 0), expected, 1e-4f));
    CHECK(Near(ScreenOf(FrameOf(game, 2), 0x9000, 0), Multiply(Model(300, -40), ViewProjection(106))));
    // A cut keeps the pass as the tick has it.
    game.vps[0] = ViewProjection(2000);
    game.Run(scenery);
    CHECK(Near(ScreenOf(FrameOf(game, 3), 0x9000, 0), Multiply(Model(300, -40), ViewProjection(2000))));
    NativeFramesStats stats;
    native_frames_stats(&stats);
    CHECK(stats.camera_cuts >= 1);
}

void TestIdentities() {
    Game game;
    Prepare(game);
    game.Run({{0, 0, 0x1000, Model(0, 0)}, {0, 0, 0x2000, Model(0, 0)}, {1, 0, 0x3000, Model(0, 0)}});
    // 0x2000 despawned, 0x5000 spawned, 0x1000 teleported, 0x3000 queued twice in one pass, 0x6000 a new part in the
    // previous part's place.
    game.Run({{0, 0, 0x1000, Model(300, 0)}, {0, 0, 0x5000, Model(4, 4)}, {1, 0, 0x3000, Model(4, 0)},
              {1, 1, 0x3000, Model(8, 0)}, {0, 1, 0x6000, Model(0, 0)}});
    const Drawn& mid = FrameOf(game, 1);
    const Matrix vp = ViewProjection(0);
    CHECK(Near(ScreenOf(mid, 0x1000, 0), Multiply(Model(300, 0), vp)));
    CHECK(Near(ScreenOf(mid, 0x5000, 0), Multiply(Model(4, 4), vp)));
    CHECK(Near(ScreenOf(mid, 0x3000, 1), Multiply(Model(4, 0), vp)));
    CHECK(Near(ScreenOf(mid, 0x6000, 0), Multiply(Model(0, 0), vp)));
    NativeFramesStats stats;
    native_frames_stats(&stats);
    CHECK(stats.parts_moved == 0 && stats.parts_rejected == 1 && stats.parts_held >= 4);
    // The same part in two passes moves in each with that pass's camera.
    Game two;
    Prepare(two);
    two.vps[1] = ViewProjection(0, 0, 2.0f);
    two.Run({{0, 0, 0x7000, Model(0, 0)}, {1, 0, 0x7000, Model(0, 0)}});
    two.Run({{0, 0, 0x7000, Model(10, 0)}, {1, 0, 0x7000, Model(10, 0)}});
    CHECK(Near(ScreenOf(FrameOf(two, 1), 0x7000, 0), Multiply(Model(5, 0), ViewProjection(0)), 1e-4f));
    CHECK(Near(ScreenOf(FrameOf(two, 1), 0x7000, 1), Multiply(Model(5, 0), ViewProjection(0, 0, 2.0f)), 1e-4f));
}

void TestSceneChangeAndPause() {
    Game game;
    Prepare(game);
    game.Run(Walkers(0));
    game.Run(Walkers(0)); // paused, hitstop or a menu: nothing moves, the frame is the same twice
    CHECK(Near(ScreenOf(FrameOf(game, 1), 0x1000, 0), ScreenOf(FrameOf(game, 2), 0x1000, 0)));
    std::vector<Draw> other;
    for (const Draw& d : Walkers(0)) other.push_back({d.pass, d.bucket, d.part + 0x100000, d.model});
    game.Run(other);
    NativeFramesStats before;
    native_frames_stats(&before);
    CHECK(before.parts_moved == 4); // the paused tick's four parts; the new scene's parts are only held
    // A long gap (loading) forgets the previous tick.
    g_now += static_cast<uint64_t>(10 * kTick);
    game.next_kick = g_now;
    game.Run(other);
    NativeFramesStats after;
    native_frames_stats(&after);
    CHECK(after.interpolated == before.interpolated);
}

void TestRingWrap() {
    Game game;
    Prepare(game);
    game.head = game.ring.size() - 2 * kCommandSize;
    game.Run(Walkers(0));
    game.head = game.ring.size() - 2 * kCommandSize;
    game.Run(Walkers(6));
    const Drawn& own = FrameOf(game, 2);
    CHECK(own.first_mutable == 0);
    CHECK(Near(ScreenOf(FrameOf(game, 1), 0x1000, 0), Multiply(Model(3, 0), ViewProjection(0)), 1e-4f));
}

void TestLongRunKeepsTheTickCadence() {
    Game game;
    Prepare(game);
    const int ticks = 36000; // ten minutes
    uint64_t worst_offset = 0;
    for (int t = 0; t < ticks; ++t) {
        game.Run(Walkers(static_cast<float>(t % 40)), 2.5e6);
        if (game.frames.size() > 400) {
            game.frames.erase(game.frames.begin(), game.frames.end() - 2);
        }
        const Drawn& own = game.frames.back();
        const uint64_t kick = game.next_kick - uint64_t(kTick);
        if (t > 0) worst_offset = std::max(worst_offset, own.started > kick + uint64_t(kTick / 2) ? own.started - kick - uint64_t(kTick / 2) : kick + uint64_t(kTick / 2) - own.started);
    }
    NativeFramesStats stats;
    native_frames_stats(&stats);
    CHECK(stats.kicks == uint64_t(ticks) && stats.ticks == uint64_t(ticks));
    CHECK(stats.renders == uint64_t(2 * ticks - 1));
    CHECK(stats.interpolated == uint64_t(ticks - 1));
    CHECK(game.np == ticks && game.clears == ticks && game.skipped_waits == ticks - 1);
    CHECK(stats.late == 0 && !game.late && stats.fallback_budget == 0);
    CHECK(worst_offset < 400000); // the tick's own frame stays at its half-tick slot, with no drift
}

void TestFourFramesPerTick() {
    Game game;
    Prepare(game, 4);
    game.Run(Walkers(0), 1.5e6);
    game.Run(Walkers(8), 1.5e6);
    CHECK(game.frames.size() == 5);
    for (int j = 0; j < 4; ++j) {
        const float x = 8.0f * float(j + 1) / 4.0f;
        CHECK(Near(ScreenOf(FrameOf(game, 1 + j), 0x1000, 0), Multiply(Model(x, 0), ViewProjection(0)), 1e-4f));
    }
    CHECK(game.np == 2 && game.skipped_waits == 3);
    for (int j = 1; j < 4; ++j) {
        const uint64_t step = FrameOf(game, 1 + j).started - FrameOf(game, j).started;
        CHECK(step + 400000 >= uint64_t(kTick / 4) && step <= uint64_t(kTick / 4) + 400000);
    }
}

// A menu: a cursor part jumps a row, an icon part changes sprite in place, texts are font nodes. At 1 to 4 draws per
// tick, and across changes of that count, every frame keeps the tick's own colours and keys and untouched texts.
void TestUiNodesKeepTheTicksBytes() {
    Game game;
    Prepare(game, 4);
    const auto screen = [](int tick) {
        const float row = float(tick % 2) * 3.0f;
        const auto look = static_cast<uint8_t>(0x20 * (tick + 1));
        return std::vector<Draw>{{0, 0, 0xa000, Model(0, row), look},
                                 {0, 0, 0xb000, Model(20, 0), uint8_t(look + 1)},
                                 {0, 1, 0xc000, Model(0, 0), uint8_t(look + 2), false},
                                 {0, 1, 0xc100, Model(0, 6), uint8_t(look + 3), false},
                                 {1, 0, 0xd000, Model(40, row), uint8_t(look + 4), false}};
    };
    const int allowed[] = {4, 4, 3, 2, 1, 2, 4, 4, 1, 4};
    for (int t = 0; t < int(sizeof(allowed) / sizeof(*allowed)); ++t) {
        g_allowed = allowed[t];
        const size_t first = game.frames.size();
        game.Run(screen(t), 1e6);
        const size_t drawn = game.frames.size() - first;
        // Only the first tick has no previous one to start from; a single-draw tick still keeps its transforms.
        CHECK(drawn == (t == 0 ? 1u : size_t(allowed[t])));
        for (size_t f = first; f < game.frames.size(); ++f) {
            CHECK(game.frames[f].changed_nodes == 0);
            CHECK(game.frames[f].parts.size() == 5);
        }
    }
    CHECK(!game.late);
    NativeFramesStats stats;
    native_frames_stats(&stats);
    CHECK(stats.parts_moved > 0 && stats.interpolated > 0);
}

void TestSlowMachineFallsBack() {
    Game game;
    Prepare(game);
    game.Run(Walkers(0), 9e6);
    game.Run(Walkers(4), 9e6);
    NativeFramesStats stats;
    native_frames_stats(&stats);
    CHECK(stats.fallback_budget >= 1);
    CHECK(game.frames.size() == 2 && game.np == 2);
    // A tick that ran late keeps drawing once for a while, then tries again when frames are fast.
    Game spike;
    Prepare(spike);
    spike.Run(Walkers(0), 2e6);
    spike.Run(Walkers(1), 14e6);
    NativeFramesStats after_spike;
    native_frames_stats(&after_spike);
    CHECK(after_spike.late == 1);
    for (int t = 0; t < 61; ++t) spike.Run(Walkers(float(t)), 1e6);
    NativeFramesStats recovered;
    native_frames_stats(&recovered);
    CHECK(recovered.fallback_budget >= 60);
    const size_t frames = spike.frames.size();
    for (int t = 0; t < 200; ++t) spike.Run(Walkers(float(t)), 1e6);
    CHECK(spike.frames.size() - frames > 300);
}

// Issue #102 (VSync off, Unlimited): draws are cheap (1.5 ms) but the presentation path sustains fewer than four frames
// per tick, so four-frame ticks run late after a few ticks of backlog. The count settles on the highest one the path
// sustains instead of falling to one frame.
void TestBackpressureSettles() {
    const struct {
        double present_ms, low_fps, high_fps;
        int frames;
    } cases[] = {{3.5, 239.0, 240.0, 4}, {5.0, 178.0, 182.0, 3}, {7.0, 119.0, 122.0, 2}, {10.0, 59.0, 62.0, 1}};
    for (const auto& c : cases) {
        Game game;
        Prepare(game, 4);
        Presenter presenter(1.5e6, c.present_ms * 1e6, 2);
        const auto cost = std::ref(presenter);
        const Window first = Measure(game, 300, cost);
        Measure(game, 1800, cost);
        const Window settled = Measure(game, 3600, cost);
        char name[64];
        std::snprintf(name, sizeof(name), "presenter %.1f ms, first 5 s", c.present_ms);
        Print(name, first);
        std::snprintf(name, sizeof(name), "presenter %.1f ms, settled minute", c.present_ms);
        Print(name, settled);
        CHECK(Fps(settled) >= c.low_fps && Fps(settled) <= c.high_fps);
        CHECK(settled.late <= 2);
        CHECK(settled.drawn[c.frames - 1] >= settled.ticks * 97 / 100);
        CHECK(first.late <= 4);
        if (c.frames > 1) CHECK(first.drawn[0] < 30 && Fps(first) > 100.0);
    }
}

// The settled count holds for ten minutes: a failing raise is retried ever more rarely, never every second.
void TestNoOscillation() {
    Game game;
    Prepare(game, 4);
    Presenter presenter(1.5e6, 7e6, 2);
    const Window w = Measure(game, 36000, std::ref(presenter));
    Print("presenter 7.0 ms, ten minutes", w);
    CHECK(Fps(w) >= 119.0 && Fps(w) <= 122.0);
    CHECK(w.late <= 16 && w.step_downs <= 16);
    CHECK(w.drawn[0] < 100);
}

// One frame drawn late (9 ms) in the third slot ends a four-frame tick late: one step down, and back after the retry.
void TestIsolatedSpike() {
    Game game;
    Prepare(game, 4);
    Measure(game, 30, 1e6);
    int frame = 0;
    game.Run(Walkers(1), [&frame](uint64_t) { return frame++ == 2 ? 9e6 : 1e6; });
    NativeFramesStats stats;
    native_frames_stats(&stats);
    CHECK(stats.late == 1 && stats.step_downs == 1);
    const Window held = Measure(game, 100, 1e6);
    CHECK(held.drawn[3] == 0 && held.drawn[2] > 50 && held.drawn[0] < 20);
    Measure(game, 100, 1e6);
    const Window back = Measure(game, 300, 1e6);
    CHECK(back.drawn[3] == 300 && back.late == 0);
    native_frames_stats(&stats);
    CHECK(stats.late == 1 && stats.step_downs == 1 && stats.step_ups == 1);
}

// A stall longer than the tick (a shader compile, a swapchain recreation) is late at any count: it does not lower the
// sustained count, and the draw time estimate brings the frames back as it decays.
void TestStallKeepsTheCount() {
    Game game;
    Prepare(game, 4);
    Measure(game, 30, 1e6);
    int frame = 0;
    game.Run(Walkers(1), [&frame](uint64_t) { return frame++ == 0 ? 30e6 : 1e6; });
    NativeFramesStats stats;
    native_frames_stats(&stats);
    CHECK(stats.late == 1 && stats.step_downs == 0);
    Measure(game, 120, 1e6);
    const Window back = Measure(game, 300, 1e6);
    CHECK(back.drawn[3] == 300 && back.late == 0);
}

// The first draw ever measured is a 500 ms hitch (shader compilation at start-up): the estimate it sets decays and the
// four frames return within seconds without a late tick.
void TestStartupHitchRecovers() {
    Game game;
    Prepare(game, 4);
    int frame = 0;
    game.Run(Walkers(0), [&frame](uint64_t) { return frame++ == 0 ? 500e6 : 1e6; });
    const Window hitch = Measure(game, 400, 1e6);
    Print("start-up hitch, next 400 ticks", hitch);
    const Window back = Measure(game, 300, 1e6);
    CHECK(back.drawn[3] == 300 && back.late == 0);
    CHECK(hitch.late <= 1 && hitch.step_downs <= 1);
}

// The fourth draw of every tick takes a whole tick, a stall only the highest count meets and the budget does not
// see: the estimate keeps the count at three or four, about a third of the ticks run late, and nothing falls to one
// frame or keeps changing the budget.
void TestPeriodicFullTickFrame() {
    Game game;
    Prepare(game, 4);
    int frame = 0;
    uint64_t kick = 0;
    const auto periodic = [&](uint64_t) {
        if (game.next_kick != kick) {
            kick = game.next_kick;
            frame = 0;
        }
        return frame++ == 3 ? 17e6 : 1e6;
    };
    Measure(game, 120, periodic);
    const Window w = Measure(game, 600, periodic);
    Print("a tick-long fourth frame in every tick", w);
    CHECK(w.ticks == 600 && w.drawn[0] == 0 && w.drawn[1] == 0);
    CHECK(w.late * 100 <= w.ticks * 40);
    CHECK(w.step_downs == 0 && w.step_ups == 0);
}

// Hardware that cannot draw a frame within a tick draws every tick once from the start; frames that turn that slow in
// play stop the extra frames after at most the tick that saw it.
void TestInsufficientHardware() {
    Game slow;
    Prepare(slow, 4);
    const Window always = Measure(slow, 600, 20e6);
    CHECK(always.drawn[0] == 600 && always.renders == 600 && always.step_downs == 0);
    Game turned;
    Prepare(turned, 4);
    Measure(turned, 300, 1.5e6);
    const Window w = Measure(turned, 600, 20e6);
    CHECK(w.drawn[0] >= 599 && w.renders <= 603);
}

// A spike in every 30th tick keeps the count where those ticks fit, without falling to one frame; when they stop, the
// count climbs back one frame at a time.
void TestRepeatedSpikes() {
    Game game;
    Prepare(game, 4);
    int tick = 0, frame = 0;
    uint64_t kick = 0;
    const auto spiky = [&](uint64_t) {
        if (game.next_kick != kick) {
            kick = game.next_kick;
            frame = 0;
            ++tick;
        }
        return tick % 30 == 0 && frame++ == 2 ? 9e6 : 1e6;
    };
    Measure(game, 600, spiky);
    const Window spiking = Measure(game, 1200, spiky);
    CHECK(spiking.drawn[1] > spiking.ticks * 80 / 100 && spiking.drawn[0] < 60);
    CHECK(spiking.late <= 6);
    const Window calm = Measure(game, 7200, 1e6);
    CHECK(calm.late == 0 && calm.step_ups >= 2);
    const Window after = Measure(game, 300, 1e6);
    CHECK(after.drawn[3] == 300);
}

// Twenty seconds of a presentation path that sustains only one frame per tick, then a fast one: the count climbs back
// to four within a minute and stays.
void TestRecoveryAfterOverload() {
    Game game;
    Prepare(game, 4);
    Presenter presenter(1.5e6, 10e6, 2);
    const Window overload = Measure(game, 1200, std::ref(presenter));
    CHECK(Fps(overload) < 70.0);
    presenter.present_ns = 3e6;
    int windows = 0;
    for (; windows < 12; ++windows)
        if (Fps(Measure(game, 300, std::ref(presenter))) > 239.0) break;
    CHECK(windows < 12);
    const Window after = Measure(game, 1800, std::ref(presenter));
    CHECK(after.drawn[3] == after.ticks && after.late == 0);
}

// VSync on bounds the frames to the display (two per tick at 144 Hz) and its present queue paces them; off allows four.
// Each change starts from the new target: nothing learned in the other mode is kept, and a swapchain recreation stall
// at the change does not count against the new mode.
void TestVsyncTransitions() {
    Game game;
    Prepare(game, 4);
    Presenter presenter(1.5e6, 7e6, 2);
    const auto cost = std::ref(presenter);
    Measure(game, 1800, cost);
    const auto toggle = [&](int vsync, int allowed, double present_ns) {
        g_vsync = vsync;
        g_allowed = allowed;
        presenter.present_ns = present_ns;
        int frame = 0;
        game.Run(Walkers(0), [&](uint64_t start) { return frame++ == 0 ? 40e6 : presenter(start); });
    };
    for (int cycle = 0; cycle < 6; ++cycle) {
        NativeFramesStats before;
        native_frames_stats(&before);
        toggle(1, 2, 1e9 / 144);
        const Window on = Measure(game, 300, cost);
        CHECK(on.drawn[1] >= 295 && on.late == 0 && Fps(on) > 119.0);
        toggle(0, 4, 7e6);
        const Window off = Measure(game, 300, cost);
        CHECK(Fps(off) > 110.0 && off.drawn[0] < 30 && off.late <= 4);
        NativeFramesStats after;
        native_frames_stats(&after);
        CHECK(after.late - before.late <= 6);
    }
    // VSync on at 240 Hz keeps four frames allowed; the change of present mode still drops what VSync off learned.
    Measure(game, 600, cost);
    toggle(1, 4, 1e9 / 240);
    Measure(game, 60, cost);
    const Window fifo = Measure(game, 300, cost);
    CHECK(fifo.drawn[3] == 300 && fifo.late == 0);
    // And VSync on at 60 Hz draws each tick once.
    toggle(1, 1, 1e9 / 60);
    const Window sixty = Measure(game, 300, cost);
    CHECK(sixty.drawn[0] == 300 && sixty.interpolated == 0);
}

// The frame rate settings as the scheduler sees them: 120, 144 and 165 ask for two frames, 240 and Unlimited four, a
// VSync display may allow fewer. 30, 60 and 90 never install the hooks (TestInstall, TestPrepareRefusals).
void TestFrameRateModes() {
    const struct {
        int setting_frames, allowed, expected;
    } modes[] = {{2, 4, 2}, {2, 2, 2}, {2, 1, 1}, {4, 4, 4}, {4, 2, 2}, {4, 1, 1}};
    for (const auto& mode : modes) {
        Game game;
        Prepare(game, mode.setting_frames);
        g_allowed = mode.allowed;
        Measure(game, 10, 1.5e6);
        const Window w = Measure(game, 600, 1.5e6);
        CHECK(w.drawn[mode.expected - 1] == 600 && w.late == 0);
        CHECK(w.renders == 600ull * uint64_t(mode.expected) && w.interpolated == 600ull * uint64_t(mode.expected - 1));
        CHECK(game.np == 610 && game.clears == 610);
    }
}

// The game's tick drifting from 59.94 Hz, a late handoff to the render thread and a coarse sleep keep four frames;
// a sleep three milliseconds late does not fit four and settles on three, not one.
void TestTimingDisturbances() {
    for (const double hz : {59.5, 60.4}) {
        Game game;
        Prepare(game, 4);
        game.tick_ns = 1e9 / hz;
        Measure(game, 300, 1.5e6);
        const Window w = Measure(game, 3600, 1.5e6);
        CHECK(w.drawn[3] == 3600 && w.late == 0);
    }
    Game delayed;
    Prepare(delayed, 4);
    delayed.handoff_delay = 4'000'000;
    const Window handoff = Measure(delayed, 1200, 1.5e6);
    CHECK(handoff.drawn[3] >= 1198 && handoff.late == 0);
    Game coarse;
    Prepare(coarse, 4);
    g_overshoot = 1'000'000;
    const Window one_ms = Measure(coarse, 1200, 1.5e6);
    CHECK(one_ms.drawn[3] >= 1198 && one_ms.late == 0);
    g_overshoot = 3'000'000;
    Measure(coarse, 600, 1.5e6);
    const Window three_ms = Measure(coarse, 3600, 1.5e6);
    CHECK(three_ms.drawn[2] >= 3500 && three_ms.drawn[0] < 20 && three_ms.late <= 4);
    g_overshoot = 0;
}

// Four frames per tick over ten minutes: every frame at its quarter-tick slot, no drift, no fallback.
void TestFourFramesKeepTheCadence() {
    Game game;
    Prepare(game, 4);
    uint64_t worst = 0;
    for (int t = 0; t < 36000; ++t) {
        game.Run(Walkers(static_cast<float>(t % 40)), 1.5e6);
        const uint64_t kick = game.next_kick - uint64_t(kTick);
        if (t > 0)
            for (int j = 0; j < 4; ++j) {
                const uint64_t slot = kick + uint64_t(kTick * j / 4), started = game.frames[game.frames.size() - 4 + j].started;
                worst = std::max(worst, started > slot ? started - slot : slot - started);
            }
        if (game.frames.size() > 400) game.frames.erase(game.frames.begin(), game.frames.end() - 8);
    }
    NativeFramesStats stats;
    native_frames_stats(&stats);
    CHECK(stats.late == 0 && stats.fallback_budget == 0 && stats.step_downs == 0);
    CHECK(stats.renders == 4ull * 36000 - 3 && stats.interpolated == 3ull * 35999);
    CHECK(game.np == 36000 && game.clears == 36000);
    CHECK(worst < 400000);
}

// A tick whose ring cannot be copied draws once, as the game does, and costs no step down.
void TestSnapshotFallback() {
    Game game;
    Prepare(game, 4);
    Measure(game, 5, 1e6);
    uint32_t size;
    std::memcpy(&size, game.ring_desc + 0x18, 4);
    const uint32_t broken = 0;
    std::memcpy(game.ring_desc + 0x18, &broken, 4);
    const Window w = Measure(game, 3, 1e6);
    std::memcpy(game.ring_desc + 0x18, &size, 4);
    CHECK(w.drawn[0] == 3 && w.step_downs == 0);
    NativeFramesStats stats;
    native_frames_stats(&stats);
    CHECK(stats.fallback_snapshot == 3);
    const Window back = Measure(game, 5, 1e6);
    CHECK(back.drawn[3] >= 4);
}

// What the frame count changes never touch: one kick per tick, NP callbacks, draw list resets and the event flag once
// per tick, and the tick's own frame drawn exactly as the game queued it.
void TestSimulationInvariants() {
    Game game;
    Prepare(game, 4);
    Presenter presenter(1.5e6, 7e6, 2);
    const int ticks = 1800;
    for (int t = 0; t < ticks; ++t) {
        const float x = float(t % 30);
        game.Run(Walkers(x), std::ref(presenter));
        const Drawn& own = game.frames.back();
        CHECK(Near(ScreenOf(own, 0x1000, 0), Multiply(Model(x, 0), ViewProjection(0))));
        CHECK(own.first_mutable == 0 && own.first_header == 0x11);
        if (game.frames.size() > 64) game.frames.erase(game.frames.begin(), game.frames.end() - 8);
    }
    NativeFramesStats stats;
    native_frames_stats(&stats);
    CHECK(stats.kicks == uint64_t(ticks) && stats.ticks == uint64_t(ticks));
    CHECK(game.np == ticks && game.clears == ticks && game.resets == ticks * kPasses);
    CHECK(stats.drawn[0] + stats.drawn[1] + stats.drawn[2] + stats.drawn[3] == uint64_t(ticks));
}

void TestDisplayBoundDrawsOnce() {
    Game game;
    Prepare(game);
    g_allowed = 1; // VSync on at 60 Hz, set while the game runs
    const uint64_t slept = g_slept;
    for (int t = 0; t < 20; ++t) game.Run(Walkers(float(t)));
    CHECK(game.frames.size() == 20 && game.np == 20 && game.skipped_waits == 0 && game.resets == 20 * kPasses);
    CHECK(g_slept == slept);
    g_allowed = NATIVE_FRAMES_MAX;
}

void TestPrepareRefusals() {
    CHECK(!native_frames_prepare(1, 0x1000));
    CHECK(!native_frames_prepare(NATIVE_FRAMES_MAX + 1, 0x1000));
    CHECK(!native_frames_prepare(2, 0));
}

// ---- the locator and the installer

using Bytes = std::vector<uint8_t>;

struct Layout {
    const char* key;
    uint64_t part, kick, render, worker, end_frame, ring;
};

constexpr Layout kLayouts[] = {
    {"CUSA10454-1.00", 0x5752ba, 0x5a20b6, 0x59cfee, 0x59c5da, 0x59a1e0, 0xe8e8a0},
    {"CUSA10454-1.01", 0x5752ba, 0x5a20b6, 0x59cfee, 0x59c5da, 0x59a1e0, 0xe8e8a0},
    {"CUSA07001-1.00", 0x57335a, 0x5a0146, 0x59b07e, 0x59a66a, 0x598280, 0xe8a560},
    {"CUSA07001-1.02", 0x57328a, 0x5a0096, 0x59afce, 0x59a5ba, 0x5981b0, 0xe8a560},
    {"CUSA07001-1.03", 0x57334a, 0x5a0146, 0x59b07e, 0x59a66a, 0x598270, 0xe8a560},
    {"CUSA10209-1.00", 0x5733ba, 0x5a01a6, 0x59b0de, 0x59a6ca, 0x5982e0, 0xed2600},
};

void Put(Bytes& image, uint64_t at, std::initializer_list<int> bytes) {
    for (const int b : bytes) image[at++] = static_cast<uint8_t>(b);
}

void Call(Bytes& image, uint64_t at, uint64_t target) {
    image[at] = 0xe8;
    const int32_t rel = static_cast<int32_t>(int64_t(target) - int64_t(at + 5));
    std::memcpy(&image[at + 1], &rel, 4);
}

void Rel(Bytes& image, uint64_t field, uint64_t end, uint64_t target) {
    const int32_t rel = static_cast<int32_t>(int64_t(target) - int64_t(end));
    std::memcpy(&image[field], &rel, 4);
}

// The sites' instructions as the US image has them, wired to stand-ins for what they call.
void Plant(Bytes& image, const Layout& l) {
    Put(image, l.part, {0xe8, 0, 0, 0, 0, 0x48, 0x8b, 0x78, 0x40, 0x41, 0x0f, 0xbf, 0xb6, 0xc4, 0x00, 0x00, 0x00, 0xe8, 0, 0,
                        0, 0, 0x48, 0x89, 0xde, 0x48, 0x85, 0xc0, 0x74, 0x39, 0x48, 0x8b, 0x55, 0xa0, 0x41, 0xf6, 0x84,
                        0x24, 0xba, 0x00, 0x00, 0x00, 0x20, 0x74, 0x09, 0x8b, 0x8a, 0xb8, 0x00, 0x00, 0x00, 0x89, 0x4e,
                        0x54, 0x0f, 0xb6, 0x88, 0x20, 0x0b, 0x00, 0x00, 0x8b, 0x92, 0xb4, 0x00, 0x00, 0x00, 0x48, 0x69,
                        0xc9, 0xd0, 0x02, 0x00, 0x00, 0x48, 0x8d, 0xbc, 0x08, 0xb0, 0x02, 0x00, 0x00, 0xe8, 0, 0, 0, 0});
    Put(image, l.kick, {0x49, 0x81, 0xc5, 0x30, 0x0b, 0x00, 0x00, 0x41, 0xff, 0xcc, 0x75, 0xae, 0x48, 0x8b, 0x7d, 0xc0,
                        0x48, 0x8b, 0x75, 0xc8, 0xe8, 0, 0, 0, 0, 0x4d, 0x89, 0xf7, 0x4c, 0x8b, 0x75, 0xb8, 0x48, 0x8d,
                        0x05, 0, 0, 0, 0, 0x48, 0x8b, 0x48, 0x20, 0x48, 0x8b, 0x70, 0x28, 0x48, 0x89, 0xca, 0x48, 0x89,
                        0x70, 0x30, 0x49, 0xc7, 0x87, 0xe8, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x48, 0x39, 0xce,
                        0x73, 0x05, 0x48, 0x29, 0xf2, 0xeb, 0x15, 0x48, 0x29, 0xf2, 0x73, 0x17, 0x48, 0x8b, 0x70, 0x08,
                        0x8b, 0x78, 0x18});
    Rel(image, l.kick + 0x23, l.kick + 0x27, l.ring);
    Put(image, l.kick + 0x96, {0x41, 0x83, 0xbf, 0x44, 0x02, 0x00, 0x00, 0x01});
    Put(image, l.render, {0xe8, 0, 0, 0, 0, 0x49, 0x8b, 0x9f, 0x58, 0x05, 0x00, 0x00, 0x31, 0xf6, 0x49, 0x89, 0xc5, 0x48,
                          0x89, 0xdf, 0xe8, 0, 0, 0, 0, 0xbe, 0x01, 0x00, 0x00, 0x00, 0xba, 0x01, 0x00, 0x00, 0x00, 0x31,
                          0xc9, 0x45, 0x31, 0xc0, 0x48, 0x89, 0xdf, 0xe8, 0, 0, 0, 0, 0x49, 0x8b, 0x9f, 0x40, 0x05, 0x00,
                          0x00, 0x48, 0x85, 0xdb, 0x74, 0xb6, 0x4c, 0x89, 0xef, 0xe8, 0, 0, 0, 0, 0x41, 0xc6, 0x85, 0x10,
                          0x2b, 0x01, 0x00, 0x01, 0x48, 0xb8, 0x7b, 0xae, 0x62, 0xd9, 0xf8, 0x66, 0x68, 0xed, 0xc5, 0xf8,
                          0x57, 0xc0, 0x4c, 0x8b, 0x73, 0x08, 0x4c, 0x8b, 0x5b, 0x10});
    Put(image, l.worker, {0xe8, 0, 0, 0, 0, 0x43, 0x0f, 0xb6, 0x84, 0x34, 0x20, 0x0b, 0x00, 0x00, 0x8d, 0x48, 0x02, 0x49,
                          0x0f, 0xaf, 0xcd, 0x48, 0xc1, 0xe9, 0x21, 0x8d, 0x0c, 0x49, 0xf7, 0xd9, 0x8d, 0x44, 0x08, 0x02,
                          0x48, 0x69, 0xc0, 0xd0, 0x02, 0x00, 0x00, 0x4c, 0x01, 0xe0, 0x49, 0x8d, 0xbc, 0x06, 0xb0, 0x02,
                          0x00, 0x00, 0xe8, 0, 0, 0, 0});
    Put(image, l.end_frame, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x48, 0x83, 0xec, 0x10, 0x4c, 0x8b, 0x35, 0, 0, 0,
                             0, 0x48, 0x89, 0xfb, 0x49, 0x8b, 0x06, 0x48, 0x89, 0x45, 0xe8, 0xe8, 0, 0, 0, 0, 0x48, 0x89,
                             0xdf, 0xe8, 0, 0, 0, 0});
    const uint64_t stubs = 0x63a000, reset = 0x597000;
    Put(image, stubs, {0xff, 0x25, 0, 0, 0, 0, 0xff, 0x25, 0, 0, 0, 0, 0xff, 0x25, 0, 0, 0, 0});
    Put(image, reset, {0x48, 0x8b, 0x87, 0xb0, 0x02, 0x00, 0x00, 0x48, 0x8b, 0x8f, 0xb8, 0x02, 0x00, 0x00});
    Call(image, l.render + 0x14, stubs);
    Call(image, l.render + 0x2b, stubs + 6);
    Call(image, l.end_frame + 0x1c, stubs + 12);
    Call(image, l.worker + 0x34, reset);
    Call(image, l.render - 0x19, l.end_frame);
    Call(image, l.part + 0x52, 0x597800);
}

constexpr uint64_t kImageSize = 0x1000000, kStubArea = 0x4000;

Bytes Synthetic(const Layout& layout) {
    Bytes memory(kImageSize + kStubArea, 0xcc);
    Plant(memory, layout);
    return memory;
}

void TestLocate() {
    for (const Layout& layout : kLayouts) {
        const Bytes image = Synthetic(layout);
        NativeFramesSites sites;
        char failure[192] = "";
        CHECK(native_frames_locate(image.data(), kImageSize, layout.key, &sites, failure, sizeof(failure)));
        CHECK(sites.part_queue == layout.part + 0x36 && sites.kick_call == layout.kick + 0x14 && sites.ring == layout.ring);
        CHECK(sites.clear_call == layout.render + 0x14 && sites.wait_call == layout.render + 0x2b &&
              sites.begin_call == layout.render + 0x3f);
        CHECK(sites.reset_call == layout.worker + 0x34 && sites.np_call == layout.end_frame + 0x1c);
    }
    const Bytes us = Synthetic(kLayouts[0]);
    NativeFramesSites sites;
    char failure[192] = "";
    CHECK(!native_frames_locate(us.data(), kImageSize, nullptr, &sites, failure, sizeof(failure)));
    CHECK(!native_frames_locate(us.data(), kImageSize, "CUSA99999-1.00", &sites, failure, sizeof(failure)));
    CHECK(std::string(failure) == "not a supported build");
    // A build without a local executable takes the windows where the signatures find them.
    CHECK(native_frames_locate(us.data(), kImageSize, "CUSA10487-1.03", &sites, failure, sizeof(failure)));
    CHECK(native_frames_locate(us.data(), kImageSize, "CUSA10209-1.02", &sites, failure, sizeof(failure)));
    // Another build's layout is refused where the table places the windows.
    CHECK(!native_frames_locate(us.data(), kImageSize, "CUSA07001-1.00", &sites, failure, sizeof(failure)));
    CHECK(std::string(failure).find("not where the build has it") != std::string::npos);
    // A second copy of a window, a call that is not an import, a reset that is not the reset, no tick count read.
    Bytes twice = us;
    std::copy(twice.begin() + 0x59c5da, twice.begin() + 0x59c5da + 0x39, twice.begin() + 0x700000);
    CHECK(!native_frames_locate(twice.data(), kImageSize, "CUSA10454-1.00", &sites, failure, sizeof(failure)));
    CHECK(std::string(failure) == "render worker found 2 times");
    Bytes not_import = us;
    not_import[0x63a000] = 0x90;
    CHECK(!native_frames_locate(not_import.data(), kImageSize, "CUSA10454-1.00", &sites, failure, sizeof(failure)));
    Bytes not_reset = us;
    not_reset[0x597003] = 0xb8;
    CHECK(!native_frames_locate(not_reset.data(), kImageSize, "CUSA10454-1.00", &sites, failure, sizeof(failure)));
    Bytes no_ticks = us;
    no_ticks[0x5a20b6 + 0x99] = 0x48;
    CHECK(!native_frames_locate(no_ticks.data(), kImageSize, "CUSA10454-1.00", &sites, failure, sizeof(failure)));
    Bytes other_end = us;
    Call(other_end, 0x59cfee - 0x19, 0x59a000);
    CHECK(!native_frames_locate(other_end.data(), kImageSize, "CUSA10454-1.00", &sites, failure, sizeof(failure)));
    Bytes changed = us;
    changed[0x5752ba + 0x0d] = 0xc6; // the part's pass is read from elsewhere
    CHECK(!native_frames_locate(changed.data(), kImageSize, "CUSA10454-1.00", &sites, failure, sizeof(failure)));
}

void TestInstall() {
    Bytes memory = Synthetic(kLayouts[0]);
    const Bytes original = memory;
    uint8_t* stubs = memory.data() + kImageSize;
    CHECK(native_frames_stub_bytes() == NATIVE_FRAMES_HOOKS * guest_hook_stub_size());
    CHECK(!native_frames_install(memory.data(), kImageSize, 0, "CUSA10454-1.00", 1, stubs, kStubArea));
    CHECK(memory == original);
    CHECK(native_frames_install(memory.data(), kImageSize, 0, "CUSA10454-1.00", 2, stubs, kStubArea));
    const uint64_t sites[] = {0x5752f0, 0x5a20ca, 0x59d002, 0x59d019, 0x59d02d, 0x59c60e, 0x59a1fc};
    for (const uint64_t site : sites) CHECK(memory[site] == 0xe9);
    // Only the seven sites changed in the image; the call after the part site (True Ultrawide's) is untouched.
    size_t changed = 0;
    for (uint64_t at = 0; at < kImageSize; ++at) changed += memory[at] != original[at];
    CHECK(changed <= 7 * 8 && changed >= 7);
    CHECK(std::equal(memory.begin() + 0x57530c, memory.begin() + 0x575311, original.begin() + 0x57530c));
    GuestHook neighbour = {"part queue call", 0x57530c, 5, {0}, native_frames_np_hook};
    std::memcpy(neighbour.original, memory.data() + 0x57530c, 5);
    size_t bad = 0;
    CHECK(guest_hooks_install(memory.data(), kImageSize, 0, nullptr, &neighbour, 1, stubs + native_frames_stub_bytes(),
                              kStubArea - native_frames_stub_bytes(), &bad) == GUEST_HOOK_OK);
    // A second install finds hooked bytes and writes nothing.
    const Bytes hooked = memory;
    CHECK(!native_frames_install(memory.data(), kImageSize, 0, "CUSA10454-1.00", 2, stubs, kStubArea));
    CHECK(memory == hooked);
    // All or nothing: a refused build, a broken relation or no room leaves the image as it was.
    Bytes broken = original;
    broken[0x63a006] = 0x90;
    const Bytes broken_before = broken;
    CHECK(!native_frames_install(broken.data(), kImageSize, 0, "CUSA10454-1.00", 2, broken.data() + kImageSize, kStubArea));
    CHECK(broken == broken_before);
    Bytes cramped = original;
    CHECK(!native_frames_install(cramped.data(), kImageSize, 0, "CUSA10454-1.00", 2, cramped.data() + kImageSize, 16));
    CHECK(cramped == original);
    Bytes unknown = original;
    CHECK(!native_frames_install(unknown.data(), kImageSize, 0, nullptr, 2, unknown.data() + kImageSize, kStubArea));
    CHECK(unknown == original);
}

bool ReadBootImage(const fs::path& path, Bytes* image) {
    std::ifstream in(path, std::ios::binary);
    auto read64 = [&in]() {
        uint64_t value = 0;
        in.read(reinterpret_cast<char*>(&value), 8);
        return value;
    };
    char magic[8] = {};
    in.read(magic, 8);
    if (!in || std::memcmp(magic, "DCPBOOT1", 8) != 0) return false;
    const uint64_t size = read64();
    read64();
    const uint64_t segments = read64(), relocations = read64(), imports = read64();
    read64();
    for (int i = 0; i < 5; ++i) read64();
    const uint64_t modules = read64();
    for (uint64_t i = 0; i < modules * 7; ++i) read64();
    const uint64_t bindings = read64();
    for (uint64_t i = 0; i < bindings * 3 + segments * 3; ++i) read64();
    in.seekg(static_cast<std::streamoff>(imports * 128 + relocations * 32), std::ios::cur);
    image->resize(size);
    in.read(reinterpret_cast<char*>(image->data()), static_cast<std::streamsize>(size));
    return static_cast<bool>(in);
}

// Every local boot image has its sites where the table says, wired as the locator requires.
void TestLocalImages() {
    const struct {
        const char* key;
        const char* folder;
        bool research;
    } images[] = {{"CUSA10454-1.00", "v1.03", false},          {"CUSA10454-1.01", "CUSA10454-1.01", true},
                  {"CUSA07001-1.00", "CUSA07001-1.00", false}, {"CUSA07001-1.02", "CUSA07001-1.02", false},
                  {"CUSA07001-1.03", "CUSA07001-1.03", false}, {"CUSA10209-1.00", "CUSA10209-1.00", false}};
    int checked = 0, skipped = 0;
    for (const auto& entry : images) {
        const fs::path root = entry.research ? fs::path(DCP_SOURCE_DIR) / "build" / "research" / "image"
                                             : fs::path(DCP_SOURCE_DIR) / "build" / "image";
        Bytes image;
        if (!ReadBootImage(root / entry.folder / "boot.bin", &image)) {
            ++skipped;
            continue;
        }
        ++checked;
        NativeFramesSites sites;
        char failure[192] = "";
        CHECK(native_frames_locate(image.data(), image.size(), entry.key, &sites, failure, sizeof(failure)));
        for (const Layout& layout : kLayouts) {
            if (std::string(layout.key) != entry.key) continue;
            CHECK(sites.part_queue == layout.part + 0x36 && sites.ring == layout.ring && sites.np_call == layout.end_frame + 0x1c);
        }
        if (failure[0]) std::printf("%s: %s\n", entry.key, failure);
    }
    std::printf("native frames: %d local boot images checked, %d not present (skipped)\n", checked, skipped);
}

// The 5-second summary is written without any environment variable or setting.
void TestTelemetryAlwaysOn() {
#ifdef _WIN32
    _putenv_s("DCP_FRAME_STATS", "");
#else
    unsetenv("DCP_FRAME_STATS");
#endif
    Game game;
    Prepare(game);
    for (int t = 0; t < 700; ++t) game.Run(Walkers(float(t % 30)));
    NativeFramesStats stats;
    native_frames_stats(&stats);
    CHECK(stats.reports >= 2 && stats.reports <= 3);
    std::ifstream file(std::string(DCP_SOURCE_DIR) + "/src/native_frames.c", std::ios::binary);
    const std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    CHECK(source.find("getenv") == std::string::npos && source.find("DCP_FRAME_STATS") == std::string::npos);
    for (const char* field : {"simulation_hz=", "scene_render_fps=", "interpolated_fps=", "guest_flip_fps=", "present_fps=",
                              "repeated_fps=", "frames_per_tick=", "render_ms_p95=", "late_ticks=", "budget_fallbacks=",
                              "snapshot_fallbacks=", "camera_cuts=", "tick_drift_ms=", "Native frames budget: target=",
                              "sustained=", "ticks_by_frames=", "render_estimate_ms=", "tick_ms_max=", "tick_budget_ms=",
                              "deadline_limited=", "render_limited=", "step_downs=", "step_ups=", "retry_s=",
                              "present_wait_ms="}) {
        CHECK(source.find(field) != std::string::npos);
    }
    // The original summary line is unchanged: the budget line comes after it.
    CHECK(source.find("\"tick_drift_ms=%+.2f\\n\"") < source.find("\"Native frames budget: target=%d"));
    CHECK(source.find("cooldown") == std::string::npos);
}

// The loader installs the hooks only for a supported build and a setting above one frame per tick, and the presenter
// switches to native frames only after the install.
void TestWiring() {
    std::ifstream file(std::string(DCP_SOURCE_DIR) + "/src/loader.c", std::ios::binary);
    const std::string loader((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto at = [&](const char* text) { return loader.find(text); };
    CHECK(at("const int native_frames_target=gpu_enabled ? dcpgpu_native_frames_target() : 1;") != std::string::npos);
    CHECK(at("if (known_build && native_frames_target>1 &&") < at("dcpgpu_native_frames_activate(native_frames_target);"));
    CHECK(at("native_frames_set_timing(native_frames_now,native_frames_sleep);") < at("native_frames_install("));
    CHECK(at("native_frames_install(") < at("install_true_ultrawide(true_ultrawide_requested"));
    CHECK(at("compat_sleep_ns(ns);") != std::string::npos);
}

} // namespace

int main() {
    TestMatrices();
    TestSimilarity();
    TestSchedule();
    TestPrepareRefusals();
    TestFirstTickDrawsOnce();
    TestInterpolatedTick();
    TestCameraScroll();
    TestIdentities();
    TestSceneChangeAndPause();
    TestRingWrap();
    TestFourFramesPerTick();
    TestUiNodesKeepTheTicksBytes();
    TestSlowMachineFallsBack();
    TestBackpressureSettles();
    TestNoOscillation();
    TestIsolatedSpike();
    TestStallKeepsTheCount();
    TestStartupHitchRecovers();
    TestPeriodicFullTickFrame();
    TestInsufficientHardware();
    TestRepeatedSpikes();
    TestRecoveryAfterOverload();
    TestVsyncTransitions();
    TestFrameRateModes();
    TestTimingDisturbances();
    TestFourFramesKeepTheCadence();
    TestSnapshotFallback();
    TestSimulationInvariants();
    TestDisplayBoundDrawsOnce();
    TestLongRunKeepsTheTickCadence();
    TestLocate();
    TestInstall();
    TestLocalImages();
    TestWiring();
    TestTelemetryAlwaysOn();
    if (g_failures) {
        std::printf("native frames tests: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("native frames tests passed (%d checks)\n", g_checks);
    return 0;
}
