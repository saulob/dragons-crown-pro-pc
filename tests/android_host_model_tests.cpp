// The desktop-testable parts of the Android GPU path: surface ownership, the waits that give up on a cooperative stop,
// the bookkeeping of the whole-allocation buffer arenas, the trophy sound without an audio output, the Vulkan driver
// choice and the gamepad mapping.
#define DCP_TROPHY_AUDIO 0

#include "android_gpu_record.h"
#include "dcp_background.h"
#include "dcp_touch_gesture.h"
#include "game_surface_model.h"
#include "pad_android_map.h"
#include "vulkan_driver_policy.h"
#include "runtime_wait.h"
#include "trophies/trophy_sound.h"
#include "video_core/buffer_cache/committed_arenas.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
#include <utility>

static int g_failures;

static void check(bool ok, const char* name) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) ++g_failures;
}

static std::atomic<int> g_stop;
static int stop_requested() { return g_stop.load(); }

static void request_stop_soon(std::thread& thread) {
    thread = std::thread([] {
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        g_stop = 1;
    });
}

static void surface_cases() {
    int first, second;
    DcpGameSurface::Model model;
    check(model.Hidden() && !model.Bind() && !model.Stale(), "no surface: hidden, nothing to bind");
    check(model.Publish(&first) && !model.Publish(&first), "publishing the same surface twice is one generation");
    check(model.Bind() == &first && !model.Stale() && !model.Hidden(), "the renderer binds the published surface");
    check(model.Publish(&second) && model.Stale(), "a replaced surface leaves the binding stale");
    model.Unbind();
    check(!model.Stale() && model.Bind() == &second, "after unbinding the new surface is bound");
    check(model.Publish(nullptr) && model.Stale() && model.Hidden(), "a destroyed surface is stale and hidden");
    model.Unbind();
    check(!model.Stale() && !model.Bind() && !model.Stale(), "nothing is bound without a surface");
    model.Publish(&first);
    model.visible = false;
    check(model.Hidden(), "a paused activity is hidden");
}

static void arena_cases() {
    constexpr std::uint64_t MiB = 1ULL << 20, Page = 64 * MiB;
    // Guest pages 0..2 and who covers them now, as the buffer cache's address space.
    int owner[3] = {1, 2, 4};
    std::uint64_t base[8] = {0, 0 * Page, 1 * Page, 0, 2 * Page};
    VideoCore::ReplacedArenas<int> replaced;
    const auto current = [&](std::uint64_t address) {
        const int now = owner[address / Page];
        return std::pair<int, std::uint64_t>{now, base[now]};
    };

    int handle = 2;
    std::uint64_t offset = 4096;
    check(replaced.Epoch() == 0 && !replaced.Relocate(handle, offset, current) && handle == 2 && offset == 4096,
          "arenas: before a merge no binding moves");

    // Arenas 1 and 2 merge into 3, which then merges with 4 into 5.
    replaced.Add(1, base[1]);
    replaced.Add(2, base[2]);
    base[3] = 0;
    owner[0] = owner[1] = 3;
    check(replaced.Epoch() == 2, "arenas: a merge changes the epoch");
    handle = 2;
    offset = 4096;
    check(replaced.Relocate(handle, offset, current) && handle == 3 && offset == Page + 4096,
          "arenas: an earlier binding keeps its guest address in the replacement");

    replaced.Add(3, base[3]);
    replaced.Add(4, base[4]);
    base[5] = 0;
    owner[0] = owner[1] = owner[2] = 5;
    int first = 1, merged = 3, last = 4;
    std::uint64_t first_offset = 64, merged_offset = 64, last_offset = 128;
    replaced.Relocate(first, first_offset, current);
    replaced.Relocate(merged, merged_offset, current);
    replaced.Relocate(last, last_offset, current);
    check(first == 5 && merged == 5 && first_offset == 64 && merged_offset == 64,
          "arenas: aliased bindings of one address agree after a chain of merges");
    check(last == 5 && last_offset == 2 * Page + 128, "arenas: a binding of a later page moves by its base");

    int stream = 7;
    std::uint64_t stream_offset = 256;
    check(!replaced.Relocate(stream, stream_offset, current) && stream == 7 && stream_offset == 256,
          "arenas: other buffers are left alone");

    check(VideoCore::CommittedArenaBudget(0) == 256 * MiB && VideoCore::CommittedArenaBudget(512 * MiB) == 256 * MiB,
          "arenas: the budget has a floor");
    check(VideoCore::CommittedArenaBudget(2048 * MiB) == 512 * MiB, "arenas: a quarter of the device-local heap");
    check(VideoCore::CommittedArenaBudget(16384 * MiB) == 1024 * MiB, "arenas: the budget never exceeds 1 GiB");

    // Deferred GPU-tick retirement frees completed arenas and keeps Epoch monotonic.
    VideoCore::ReplacedArenas<int> retired;
    retired.Retire(10, 0 * Page, 64 * MiB, 5);
    retired.Retire(11, 1 * Page, 128 * MiB, 9);
    retired.Retire(12, 3 * Page, 64 * MiB, 14);
    check(retired.Epoch() == 3 && retired.RetiredCount() == 3 && retired.RetiredBytes() == 256 * MiB,
          "arenas: retirement tracks count, bytes, and epoch");
    check(retired.OldestRetiredTick().has_value() && *retired.OldestRetiredTick() == 5,
          "arenas: oldest retired tick identifies earliest GPU fence");
    std::uint64_t freed_bytes = 0;
    const std::size_t freed_first = retired.Collect(
        [](std::uint64_t tick) { return tick <= 9; },
        [&](int, std::uint64_t sz) { freed_bytes += sz; });
    check(freed_first == 2 && freed_bytes == 192 * MiB && retired.RetiredCount() == 1 &&
              retired.RetiredBytes() == 64 * MiB && retired.Epoch() == 3,
          "arenas: completed arenas are reclaimed while in-flight arenas stay alive and epoch is monotonic");
    check(retired.OldestRetiredTick().has_value() && *retired.OldestRetiredTick() == 14,
          "arenas: remaining oldest retired tick advances after collection");
    const std::size_t freed_rest = retired.Collect(
        [](std::uint64_t tick) { return tick <= 20; },
        [&](int, std::uint64_t sz) { freed_bytes += sz; });
    check(freed_rest == 1 && freed_bytes == 256 * MiB && retired.RetiredCount() == 0 &&
              retired.RetiredBytes() == 0 && !retired.OldestRetiredTick().has_value(),
          "arenas: full reclamation returns all retired budget");
}

// The lock is held by another thread until the end of the case.
struct Holder {
    std::atomic<bool> taken{false}, release{false};
    std::thread thread;
    template <class Lock, class Unlock> Holder(Lock lock, Unlock unlock) {
        thread = std::thread([this, lock, unlock] {
            lock();
            taken = true;
            while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            unlock();
        });
        while (!taken) std::this_thread::yield();
    }
    ~Holder() {
        release = true;
        thread.join();
    }
};

static void wait_cases() {
    pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
    std::thread stopper;

    g_stop = 0;
    pthread_mutex_lock(&mutex);
    struct timespec deadline = dcp_wait_slice(CLOCK_REALTIME);
    int e = 0;
    while (!e) e = dcp_cond_wait(&cond, &mutex, &deadline, CLOCK_REALTIME, stop_requested);
    check(e == ETIMEDOUT, "condition wait: the caller's deadline still times out");
    request_stop_soon(stopper);
    e = 0;
    while (!e) e = dcp_cond_wait(&cond, &mutex, nullptr, CLOCK_REALTIME, stop_requested);
    pthread_mutex_unlock(&mutex);
    stopper.join();
    check(e == ECANCELED, "condition wait: a stop ends an endless wait");

    g_stop = 0;
    check(dcp_mutex_lock(&mutex, stop_requested) == 0, "mutex: a free one is taken");
    pthread_mutex_unlock(&mutex);
    {
        Holder holder([&] { pthread_mutex_lock(&mutex); }, [&] { pthread_mutex_unlock(&mutex); });
        request_stop_soon(stopper);
        check(dcp_mutex_lock(&mutex, stop_requested) == ECANCELED, "mutex: a stop ends the wait for a held one");
        stopper.join();
    }
    check(dcp_mutex_lock(&mutex, nullptr) == 0, "mutex: without a predicate it is the plain lock");
    pthread_mutex_unlock(&mutex);

    pthread_rwlock_t rwlock = PTHREAD_RWLOCK_INITIALIZER;
    g_stop = 0;
    {
        Holder holder([&] { pthread_rwlock_wrlock(&rwlock); }, [&] { pthread_rwlock_unlock(&rwlock); });
        request_stop_soon(stopper);
        check(dcp_rwlock_lock(&rwlock, 1, stop_requested) == ECANCELED, "rwlock: a stop ends a writer's wait");
        stopper.join();
        check(dcp_rwlock_lock(&rwlock, 0, stop_requested) == ECANCELED, "rwlock: a reader sees an earlier stop");
    }
    g_stop = 0;
    check(dcp_rwlock_lock(&rwlock, 0, stop_requested) == 0, "rwlock: a free one is taken");
    pthread_rwlock_unlock(&rwlock);
}

// This test does not link SDL: the silent player must not call it.
static void trophy_sound_cases() {
    dcp::trophies::notice::SoundPlayer player(false);
    player.SetCustomFile("missing.wav");
    check(!player.Play(1.0f), "trophy sound: without an audio output nothing is reported as played");
    player.Close();
}

static void driver_cases() {
    using namespace DcpVulkanDriver;
    check(ParseRequest("turnip") == Request::Turnip && ParseRequest("system") == Request::System &&
              ParseRequest("vendor") == Request::System && ParseRequest("") == Request::Auto &&
              ParseRequest("bogus") == Request::Auto,
          "driver: request keys");
    // Motorola Edge 30: Snapdragon 778G+, Adreno 642L (KGSL chip id of the A635 family).
    constexpr std::uint32_t adreno642l = 0x06030500;
    check(ChipGeneration(adreno642l) == 6 && ChipGeneration(0x07030001) == 7 && ChipGeneration(0x43051401) == 7 &&
              ChipGeneration(0x44050001) == 8 && ChipGeneration(0x07000200) == 0 && ChipGeneration(0) == 0,
          "driver: Adreno generation from the KGSL chip id");
    Facts adreno;
    adreno.kgsl_device = true;
    adreno.chip_id = adreno642l;
    adreno.bundled = {true, "bundled", ""};
    adreno.bundled_generations = "67";
    adreno.hooks_ready = true;
    const Choice preferred = Choose(Request::Auto, adreno);
    check(preferred.source == Source::Bundled && preferred.Turnip(), "driver: Auto uses the bundled Turnip on Adreno 642L");
    Facts seven = adreno;
    seven.chip_id = 0x43050a01;
    check(Choose(Request::Auto, seven).source == Source::Bundled, "driver: Auto uses the bundled Turnip on Adreno 7xx");
    Facts eight = adreno;
    eight.chip_id = 0x44050001;
    check(!Choose(Request::Auto, eight).Turnip() && Choose(Request::Turnip, eight).refused,
          "driver: a generation the bundled package is not enabled for is not loaded");
    Facts imported = adreno;
    imported.imported = {true, "mine", ""};
    imported.imported_present = true;
    check(Choose(Request::Auto, imported).source == Source::Bundled, "driver: Auto ignores an imported package");
    check(Choose(Request::Turnip, imported).source == Source::Imported, "driver: Turnip uses the imported package");
    eight.imported = {true, "mine", ""};
    eight.imported_present = true;
    check(Choose(Request::Turnip, eight).source == Source::Imported, "driver: an imported package covers other Adreno");
    Facts broken = imported;
    broken.imported = {false, "mine", "changed after installation"};
    check(Choose(Request::Turnip, broken).refused, "driver: a broken import is refused, not replaced silently");
    check(Choose(Request::Turnip, adreno).source == Source::Bundled, "driver: Turnip without an import uses the bundled one");
    const Choice vendor = Choose(Request::System, adreno);
    check(!vendor.Turnip() && !vendor.refused, "driver: the explicit system option is honoured on Adreno");
    Facts mali = adreno;
    mali.kgsl_device = false;
    mali.chip_id = 0;
    const Choice mali_auto = Choose(Request::Auto, mali);
    check(!mali_auto.Turnip() && !mali_auto.refused, "driver: Auto never loads Turnip without KGSL (Mali)");
    const Choice mali_turnip = Choose(Request::Turnip, mali);
    check(!mali_turnip.Turnip() && mali_turnip.refused && mali_turnip.reason.find("KGSL") != std::string::npos,
          "driver: Turnip requested on Mali is refused with the reason, no fallback");
    Facts old_android = adreno;
    old_android.bundled = {false, "", "Turnip needs Android API 34"};
    check(!Choose(Request::Auto, old_android).Turnip() &&
              Choose(Request::Auto, old_android).reason.find("API 34") != std::string::npos,
          "driver: Auto says why the bundled package is unavailable");
    Facts no_hooks = adreno;
    no_hooks.hooks_ready = false;
    check(Choose(Request::Turnip, no_hooks).refused && !Choose(Request::Auto, no_hooks).Turnip(),
          "driver: Turnip without the libadrenotools hooks is never loaded");
    check(LoadedDriverError(true, 1, kTurnipDriverId).empty(), "driver: Turnip answering is accepted");
    check(!LoadedDriverError(true, 1, 8).empty(), "driver: the vendor driver behind a Turnip load is detected");
    check(!LoadedDriverError(true, 0, 0).empty() && !LoadedDriverError(false, 0, 0).empty(),
          "driver: a driver without a device for this GPU is rejected");
    check(std::string(Compatibility(adreno)).find("bundled Turnip (not validated") != std::string::npos &&
              std::string(Compatibility(mali)).rfind("experimental", 0) == 0,
          "driver: compatibility wording");
    unsigned char elf[64] = {0x7f, 'E', 'L', 'F', 2, 1};
    elf[16] = 3;
    elf[18] = 183;
    check(CheckElf(elf, sizeof(elf)).empty(), "driver: an AArch64 shared object is accepted");
    elf[18] = 62;
    check(!CheckElf(elf, sizeof(elf)).empty(), "driver: an x86-64 library is rejected");
    elf[18] = 183;
    elf[4] = 1;
    check(!CheckElf(elf, sizeof(elf)).empty(), "driver: a 32-bit library is rejected");
    check(!CheckElf(elf, 10).empty(), "driver: a truncated file is rejected");
    check(SafeLibraryName("libvulkan_freedreno.so") && SafeLibraryName("vulkan.turnip.so") &&
              !SafeLibraryName("../libvulkan.so") && !SafeLibraryName("libx/y.so") && !SafeLibraryName(".hidden.so") &&
              !SafeLibraryName("libvulkan.so.1"),
          "driver: library names are plain *.so files");
}

static void virtual_pad_cases() {
    DcpVirtualInput input;
    dcp_virtual_input_reset(&input);
    DcpVirtualPad state = dcp_virtual_input_read(&input, 0);
    uint32_t buttons = BTN_SQUARE;
    uint8_t lx = 10, ly = 20, rx = 30, ry = 40, l2 = 90, r2 = 0;
    dcp_android_pad_merge(&state, &buttons, &lx, &ly, &rx, &ry, &l2, &r2);
    check(buttons == BTN_SQUARE && lx == 10 && ly == 20 && rx == 30 && ry == 40 && l2 == 90 && r2 == 0,
          "virtual pad: untouched controls leave the gamepad's input alone");

    DcpVirtualPad held = DCP_VIRTUAL_PAD_NEUTRAL;
    held.buttons = BTN_CROSS | BTN_R2;
    held.lx = 255;
    held.ly = 0;
    dcp_virtual_input_set(&input, &held, 1000);
    state = dcp_virtual_input_read(&input, 2000);
    dcp_android_pad_merge(&state, &buttons, &lx, &ly, &rx, &ry, &l2, &r2);
    check(buttons == (BTN_SQUARE | BTN_CROSS | BTN_R2), "virtual pad: buttons add to the gamepad's");
    check(lx == 255 && ly == 0 && rx == 30 && ry == 40, "virtual pad: only the held stick replaces the gamepad's");
    check(l2 == 90 && r2 == 255, "virtual pad: triggers take the larger value");

    const DcpVirtualPad neutral = DCP_VIRTUAL_PAD_NEUTRAL;
    for (int read = 0; read < DCP_VIRTUAL_PAD_TAP_READS; ++read) dcp_virtual_input_read(&input, 3000);
    dcp_virtual_input_set(&input, &neutral, 4000);
    state = dcp_virtual_input_read(&input, 5000);
    check(state.buttons == 0 && state.lx == -1 && state.r2 == 0, "virtual pad: releasing a read button is immediate");

    DcpVirtualPad tap = DCP_VIRTUAL_PAD_NEUTRAL;
    tap.buttons = BTN_CROSS;
    tap.touchpad = 2;
    dcp_virtual_input_set(&input, &tap, 10000);
    dcp_virtual_input_set(&input, &neutral, 11000);
    bool seen = true;
    for (int read = 0; read < DCP_VIRTUAL_PAD_TAP_READS; ++read) {
        state = dcp_virtual_input_read(&input, 12000);
        seen = seen && state.buttons == BTN_CROSS && state.touchpad == 2;
    }
    state = dcp_virtual_input_read(&input, 13000);
    check(seen && state.buttons == 0 && state.touchpad == 0,
          "virtual pad: a tap shorter than a frame reaches the game, then releases");

    dcp_virtual_input_set(&input, &tap, 20000);
    dcp_virtual_input_set(&input, &neutral, 21000);
    state = dcp_virtual_input_read(&input, 20000 + DCP_VIRTUAL_PAD_TAP_US + 1);
    check(state.buttons == 0 && state.touchpad == 0, "virtual pad: an old unread tap never fires");

    dcp_virtual_input_set(&input, &tap, 30000);
    dcp_virtual_input_reset(&input);
    state = dcp_virtual_input_read(&input, 31000);
    check(state.buttons == 0 && state.touchpad == 0, "virtual pad: a reset drops held and unread presses");
}

static void pad_cases() {
    check(dcp_android_pad_button(96) == BTN_CROSS && dcp_android_pad_button(97) == BTN_CIRCLE &&
              dcp_android_pad_button(99) == BTN_SQUARE && dcp_android_pad_button(100) == BTN_TRIANGLE,
          "pad: face buttons in the SDL gamepad layout");
    check(dcp_android_pad_button(102) == BTN_L1 && dcp_android_pad_button(103) == BTN_R1 &&
              dcp_android_pad_button(104) == BTN_L2 && dcp_android_pad_button(105) == BTN_R2 &&
              dcp_android_pad_button(106) == BTN_L3 && dcp_android_pad_button(107) == BTN_R3,
          "pad: shoulders, triggers and stick clicks");
    check(dcp_android_pad_button(108) == BTN_OPTIONS && dcp_android_pad_button(109) == BTN_TOUCHPAD,
          "pad: Start is Options, Select is the touchpad (as SDL Back on the desktop)");
    check(dcp_android_pad_button(19) == BTN_UP && dcp_android_pad_button(20) == BTN_DOWN &&
              dcp_android_pad_button(21) == BTN_LEFT && dcp_android_pad_button(22) == BTN_RIGHT,
          "pad: D-pad keys");
    check(dcp_android_pad_button(4) == 0 && dcp_android_pad_button(0) == 0, "pad: Android Back is no PS4 button");
    check(dcp_android_pad_stick(0.f) == 128 && dcp_android_pad_stick(0.05f) == 128 &&
              dcp_android_pad_stick(-0.1f) == 128,
          "pad: stick dead zone centres small deflections");
    check(dcp_android_pad_stick(1.f) == 255 && dcp_android_pad_stick(-1.f) == 0 && dcp_android_pad_stick(2.f) == 255 &&
              dcp_android_pad_stick(NAN) == 128,
          "pad: stick extremes, clamping and NaN");
    check(dcp_android_pad_stick(0.55f) > 128 && dcp_android_pad_stick(0.55f) < 255 && dcp_android_pad_stick(-0.55f) < 128,
          "pad: stick direction preserved past the dead zone");
    check(dcp_android_pad_trigger(0.f) == 0 && dcp_android_pad_trigger(1.f) == 255 && dcp_android_pad_trigger(-1.f) == 0,
          "pad: trigger range");
    check(dcp_android_pad_trigger_bits(31, 0) == BTN_L2 && dcp_android_pad_trigger_bits(30, 255) == BTN_R2,
          "pad: triggers press L2/R2 past the desktop threshold");
    check(dcp_android_pad_list_bits(0) == BTN_UP && dcp_android_pad_list_bits(255) == BTN_DOWN &&
              dcp_android_pad_list_bits(128) == 0,
          "pad: the left stick moves the save list");
    check(dcp_android_pad_hat(-1.f, 0.f) == BTN_LEFT && dcp_android_pad_hat(1.f, 1.f) == (BTN_RIGHT | BTN_DOWN) &&
              dcp_android_pad_hat(0.f, -1.f) == BTN_UP && dcp_android_pad_hat(0.f, 0.f) == 0,
          "pad: hat axes are the D-pad");
}

static void touch_gesture_cases() {
    using namespace DcpTouchGesture;
    check(TapDistance(1333.0f, 600.0f) == 12.0f && TapDistance(300.0f, 200.0f) == 8.0f, "tap distance is 2% of the short side, at least 8");

    Surroundings page;
    page.scroll_y = true;
    Decision down = Decide(2.0f, 30.0f, page);
    check(down.mode == Mode::kScroll && down.axes.y && !down.axes.x, "a vertical drag scrolls a scrollable page");
    check(Decide(30.0f, 2.0f, page).mode == Mode::kPointer, "a horizontal drag where only vertical scrolling exists is a pointer drag (sliders)");
    check(Decide(0.0f, 30.0f, Surroundings{}).mode == Mode::kPointer, "nothing scrollable: a drag is a pointer drag");

    Surroundings table = page;
    table.scroll_x = true;
    Decision diagonal = Decide(25.0f, 30.0f, table);
    check(diagonal.mode == Mode::kScroll && diagonal.axes.x && diagonal.axes.y, "a diagonal drag scrolls both axes when both can");
    Decision sideways = Decide(40.0f, 4.0f, table);
    check(sideways.mode == Mode::kScroll && sideways.axes.x && !sideways.axes.y, "a horizontal drag scrolls horizontally");

    Surroundings bar = page;
    bar.keeps_pointer = true;
    check(Decide(0.0f, 40.0f, bar).mode == Mode::kPointer, "a scrollbar or an edited text field keeps the pointer drag");

    Velocity velocity;
    velocity.Add(0.0f, 0.0f, 10.0);
    velocity.Add(0.0f, 20.0f, 10.016);
    velocity.Add(0.0f, 20.0f, 10.032);
    check(velocity.y > 800.0f && velocity.y < 1300.0f && velocity.Flings(10.05), "a steady drag has the finger's speed");
    check(!velocity.Flings(10.3), "a finger that rested before lifting does not coast");

    Fling fling;
    fling.Start(0.0f, 100.0f, Axes{false, true});
    check(!fling.active, "a slow release does not coast");
    fling.Start(0.0f, 2000.0f, Axes{false, true});
    check(fling.active && fling.y == 2000.0f && fling.x == 0.0f, "a fast release coasts on its axis");
    fling.Start(500.0f, 2000.0f, Axes{false, true});
    check(fling.x == 0.0f, "an axis the scroll did not use is dropped");
    fling.Start(0.0f, 99999.0f, Axes{false, true});
    check(fling.y == Fling::kMaxSpeed, "the speed is capped");
    float dx = 0.0f, dy = 0.0f, travelled = 0.0f;
    int frames = 0;
    fling.Start(0.0f, 2000.0f, Axes{false, true});
    while (fling.active && frames < 600) {
        fling.Step(1.0f / 60.0f, &dx, &dy);
        travelled += dy;
        ++frames;
    }
    check(!fling.active && frames > 20 && frames < 300, "a coast ends by itself");
    check(travelled > 400.0f && travelled < 700.0f, "and travels about speed over friction");

    fling.Start(0.0f, 2000.0f, Axes{false, true});
    check(fling.Visible(), "a fast coast takes the finger that stops it");
    int slow_frames = 0;
    while (fling.active && fling.Visible() && slow_frames < 600) {
        fling.Step(1.0f / 60.0f, &dx, &dy);
        ++slow_frames;
    }
    check(fling.active && !fling.Visible(), "a coast that looks stopped lets the next finger tap");
}

static bool g_keep_running = false;
static int keep_running() { return g_keep_running ? 1 : 0; }

static void background_cases() {
    check(!DcpBackground::Paused(), "background: the foreground never pauses");
    DcpBackground::background.store(true);
    check(DcpBackground::Paused(), "background: offline without a probe pauses");
    DcpBackground::must_run.store(keep_running);
    check(DcpBackground::Paused(), "background: nothing blocking pauses");
    g_keep_running = true;
    check(!DcpBackground::Paused(), "background: an online session or a save in progress keeps it running");
    g_keep_running = false;
    DcpBackground::background.store(false);
    check(!DcpBackground::Paused(), "background: returning to the foreground resumes");
    DcpBackground::must_run.store(nullptr);
}

static void gpu_record_cases() {
    using namespace dcp;
    const AndroidGpuRecord none = android_gpu::Parse("");
    check(!none.known && android_gpu::RanOn(none).empty(), "gpu record: empty text claims nothing");
    check(!android_gpu::SelectionDiffers(none, "turnip\n"), "gpu record: no run means no mismatch");

    const AndroidGpuRecord turnip = android_gpu::Parse("device=Turnip Adreno (TM) 642L\ndriver=Mesa 26.3.1\napi=1.3.335\nturnip=1\n");
    check(turnip.known && turnip.turnip && turnip.api == "1.3.335", "gpu record: fields parsed");
    check(android_gpu::RanOn(turnip) == "Turnip (Mesa 26.3.1)", "gpu record: ran on Turnip");
    check(!android_gpu::SelectionDiffers(turnip, "turnip\n") && !android_gpu::SelectionDiffers(turnip, "auto\n"), "gpu record: Turnip matches turnip and auto");
    check(android_gpu::SelectionDiffers(turnip, "system\n"), "gpu record: system selection differs from a Turnip run");

    const AndroidGpuRecord system = android_gpu::Parse("device=Mali-G68\r\ndriver=v1.r44p0\r\napi=1.1.0\r\nturnip=0\r\n");
    check(system.known && !system.turnip && android_gpu::RanOn(system) == "System (v1.r44p0)", "gpu record: CRLF system run");
    check(android_gpu::SelectionDiffers(system, "turnip"), "gpu record: Turnip selection differs from a system run");
    check(std::string(android_gpu::ConfiguredLabel("garbage\n")) == "Auto" && std::string(android_gpu::ConfiguredLabel("")) == "Auto",
          "gpu record: unknown selection reads as Auto");
}

int main() {
    background_cases();
    gpu_record_cases();
    touch_gesture_cases();
    trophy_sound_cases();
    driver_cases();
    pad_cases();
    virtual_pad_cases();
    surface_cases();
    arena_cases();
    wait_cases();
    if (g_failures) {
        std::printf("FAIL  %d Android host model check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("PASS  Android host model tests\n");
    return 0;
}
