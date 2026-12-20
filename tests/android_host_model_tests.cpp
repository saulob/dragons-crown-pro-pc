// The desktop-testable parts of the Android GPU path: surface ownership, the waits that give up on a cooperative stop,
// the bookkeeping of the whole-allocation buffer arenas, the trophy sound over a fake AAudio sink, the Vulkan driver
// choice and the gamepad mapping.

#include "android_driver_catalog.h"
#include "android_gpu_record.h"
#include "dcp_adpf_core.h"
#include "dcp_background.h"
#include "dcp_touch_gesture.h"
#include "dcp_resolution.h"
#include "game_surface.h"
#include "game_surface_model.h"
#include "pad_android_map.h"
#include "screen_aspect.h"
#include "vulkan_driver_load.h"
#include "vulkan_driver_policy.h"
#include "runtime_wait.h"
#include "trophies/trophy_sound_android.h"
#include "video_core/buffer_cache/committed_arenas.h"
#include "video_core/pipeline_cache_policy.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

static int g_failures;

static void check(bool ok, const char* name) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) ++g_failures;
}

struct ANativeWindow {
    int width, height, references = 0, measured = 0;
};
extern "C" void ANativeWindow_acquire(ANativeWindow* window) { ++window->references; }
extern "C" void ANativeWindow_release(ANativeWindow* window) { --window->references; }
extern "C" int ANativeWindow_getWidth(ANativeWindow* window) { return ++window->measured, window->width; }
extern "C" int ANativeWindow_getHeight(ANativeWindow* window) { return window->height; }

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

struct DcpAudioSink {
    int channels = 0, is_float = 0, ring_ms = 0, flushes = 0;
    bool open = false;
    std::vector<float> queued;
};
static DcpAudioSink g_sink;
static bool g_sink_refused, g_sink_paused;

extern "C" DcpAudioSink* dcp_aaudio_open_buffered(int channels, int is_float, int ring_ms, char* error, size_t size) {
    if (g_sink_refused) {
        std::snprintf(error, size, "refused");
        return nullptr;
    }
    g_sink = {channels, is_float, ring_ms, 0, true, {}};
    return &g_sink;
}
extern "C" void dcp_aaudio_close(DcpAudioSink* sink) { sink->open = false; }
extern "C" void dcp_aaudio_flush(DcpAudioSink* sink) {
    ++sink->flushes;
    sink->queued.clear();
}
extern "C" void dcp_aaudio_put(DcpAudioSink* sink, const void* data, size_t bytes) {
    if (g_sink_paused) return;
    const size_t room = size_t(48000) * size_t(sink->ring_ms) / 1000 * size_t(sink->channels);
    const size_t count = std::min(bytes / sizeof(float), room - sink->queued.size());
    const float* samples = static_cast<const float*>(data);
    sink->queued.insert(sink->queued.end(), samples, samples + count);
}
extern "C" int dcp_aaudio_playing(DcpAudioSink*) { return g_sink_paused ? 0 : 1; }

static std::vector<uint8_t> wav(uint32_t tag, uint32_t channels, uint32_t rate, uint32_t bits,
                                const std::vector<uint8_t>& samples) {
    std::vector<uint8_t> out;
    const auto text = [&](const char* s) { out.insert(out.end(), s, s + 4); };
    const auto number = [&](uint32_t v, int bytes) { for (int i = 0; i < bytes; ++i) out.push_back(uint8_t(v >> (8 * i))); };
    text("RIFF"), number(uint32_t(36 + samples.size()), 4), text("WAVE"), text("fmt "), number(16, 4), number(tag, 2);
    number(channels, 2), number(rate, 4), number(rate * channels * bits / 8, 4), number(channels * bits / 8, 2);
    number(bits, 2), text("data"), number(uint32_t(samples.size()), 4);
    out.insert(out.end(), samples.begin(), samples.end());
    return out;
}

static void trophy_sound_cases() {
    using namespace dcp::trophies::notice;
    const std::vector<float> chime = SynthesizeChime();
    {
        SoundPlayer player(false);
        player.SetCustomFile("missing.wav");
        check(!player.Play(0.0f) && !g_sink.open, "trophy sound: muted opens no stream");
        check(player.Play(0.5f) && g_sink.open && g_sink.channels == 1 && g_sink.is_float == 1 &&
                  g_sink.queued.size() == chime.size() && g_sink.queued[4000] == chime[4000] * 0.5f,
              "trophy sound: the whole chime plays at the chosen volume without a custom file");
        check(player.Play(1.0f) && g_sink.queued.size() == chime.size() && g_sink.queued[4000] == chime[4000],
              "trophy sound: the next trophy replaces the sound still playing");
        g_sink_paused = true;
        check(!player.Play(1.0f) && g_sink.queued.empty(), "trophy sound: nothing is reported as played in the background");
        g_sink_paused = false;
        player.Close();
        check(!g_sink.open, "trophy sound: the stream closes with the player");
        g_sink_refused = true;
        check(!player.Play(1.0f), "trophy sound: without an audio output nothing is reported as played");
        g_sink_refused = false;
        check(!player.Play(1.0f), "trophy sound: a refused stream is not retried for every trophy");
    }
    Sound sound;
    check(DecodeWav(wav(1, 2, 48000, 16, {0x00, 0x40, 0x00, 0xC0, 0x00, 0x20, 0x00, 0x00}), sound) && sound.channels == 2 &&
              sound.samples == std::vector<float>({0.5f, -0.5f, 0.25f, 0.0f}),
          "trophy sound: a stereo 16-bit WAV is read");
    check(DecodeWav(wav(1, 1, 24000, 8, {128, 192}), sound) && sound.samples == std::vector<float>({0.0f, 0.25f, 0.5f, 0.5f}),
          "trophy sound: another sample rate is converted to the sink's 48 kHz");
    check(DecodeWav(wav(1, 1, 48000, 24, {0x00, 0x00, 0x40}), sound) && sound.samples == std::vector<float>({0.5f}) &&
              DecodeWav(wav(3, 1, 48000, 32, {0x00, 0x00, 0x00, 0x3F}), sound) && sound.samples == std::vector<float>({0.5f}),
          "trophy sound: 24-bit and float WAV files are read");
    const std::vector<uint8_t> good = wav(1, 1, 48000, 16, {0x00, 0x40});
    bool survived = true;
    for (size_t size = 0; size + 2 < good.size(); ++size) {
        survived &= !DecodeWav(std::vector<uint8_t>(good.begin(), good.begin() + std::ptrdiff_t(size)), sound);
    }
    check(survived, "trophy sound: a WAV cut anywhere is refused");
    check(!DecodeWav(wav(1, 1, 8000, 8, std::vector<uint8_t>(80001, 128)), sound) &&
              !DecodeWav(wav(1, 1, 48000, 12, {0, 0}), sound) && !DecodeWav(wav(1, 0, 48000, 16, {0, 0}), sound),
          "trophy sound: more than 10 seconds and unknown formats are refused");
}

static DcpVulkanDriver::Package driver_package(const char* id, DcpVulkanDriver::Family family, int min_api,
                                               const char* generations = "") {
    DcpVulkanDriver::Package package;
    package.ready = true;
    package.id = id;
    package.name = id;
    package.family = family;
    package.min_api = min_api;
    package.generations = generations;
    return package;
}

static void driver_cases() {
    using namespace DcpVulkanDriver;
    check(ParseRequest("turnip") == Request::Turnip && ParseRequest("system") == Request::System &&
              ParseRequest("vendor") == Request::System && ParseRequest("turnip-legacy") == Request::TurnipLegacy &&
              ParseRequest("custom") == Request::Custom && ParseRequest("") == Request::Auto &&
              ParseRequest("bogus") == Request::Auto,
          "driver: request keys");
    check(ParseFamily("panvk") == Family::PanVK && ParseFamily("qualcomm") == Family::Qualcomm &&
              ParseFamily("other") == Family::Other && ParseFamily("") == Family::Turnip,
          "driver: family keys; records of 2.0.0 name no family and were Turnip");
    // Motorola Edge 30: Snapdragon 778G+, Adreno 642L (KGSL chip id of the A635 family).
    constexpr std::uint32_t adreno642l = 0x06030500;
    check(ChipGeneration(adreno642l) == 6 && ChipGeneration(0x07030001) == 7 && ChipGeneration(0x43051401) == 7 &&
              ChipGeneration(0x44050001) == 8 && ChipGeneration(0x07000200) == 0 && ChipGeneration(0) == 0,
          "driver: Adreno generation from the KGSL chip id");
    Facts adreno;
    adreno.kgsl_device = true;
    adreno.chip_id = adreno642l;
    adreno.api_level = 34;
    adreno.bundled = driver_package("bundled-1", Family::Turnip, 34, "67");
    adreno.hooks_ready = true;
    const Choice preferred = Choose(Request::Auto, adreno);
    check(preferred.source == Source::Bundled && preferred.Custom() && preferred.family == Family::Turnip,
          "driver: Auto uses the bundled Turnip on Adreno 642L (Android 14)");
    check(DriverKey(Source::Bundled, adreno) == "bundled:bundled-1" && DriverKey(Source::System, adreno) == "system",
          "driver: recovery keys name the source and the package id");
    Facts seven = adreno;
    seven.chip_id = 0x43050a01;
    seven.api_level = 35;
    check(Choose(Request::Auto, seven).source == Source::Bundled, "driver: Auto uses the bundled Turnip on Adreno 7xx (API 35)");
    Facts eight = adreno;
    eight.chip_id = 0x44050001;
    check(!Choose(Request::Auto, eight).Custom() && Choose(Request::Turnip, eight).refused,
          "driver: a generation the bundled package is not enabled for is not loaded");

    // Android 11, 12, 12L and 13: the bundled Turnip needs API 34; Auto keeps the system driver of 2.0.0 unless this
    // build bundles a Turnip Legacy whose minimum the device meets.
    for (const int api : {30, 31, 32, 33}) {
        Facts old = adreno;
        old.api_level = api;
        const Choice automatic = Choose(Request::Auto, old);
        check(!automatic.Custom() && !automatic.refused && automatic.reason.find("API 34") != std::string::npos,
              "driver: Auto on Android 11-13 without Turnip Legacy is the system driver, and says why");
        check(Choose(Request::Turnip, old).refused, "driver: the bundled Turnip requested below its minimum API is refused");
        check(Choose(Request::TurnipLegacy, old).refused, "driver: Turnip Legacy requested without one bundled is refused");
        old.legacy = driver_package("legacy-1", Family::Turnip, 30, "67");
        const Choice legacy = Choose(Request::Auto, old);
        check(legacy.source == Source::Legacy && legacy.family == Family::Turnip,
              "driver: Auto on Android 11-13 uses the bundled Turnip Legacy when one exists");
        check(Choose(Request::TurnipLegacy, old).source == Source::Legacy, "driver: Turnip Legacy can be chosen");
    }
    Facts newer = adreno;
    newer.legacy = driver_package("legacy-1", Family::Turnip, 30, "67");
    check(Choose(Request::Auto, newer).source == Source::Bundled, "driver: Auto prefers the current Turnip over Legacy");
    Facts legacy_too_new = adreno;
    legacy_too_new.api_level = 30;
    legacy_too_new.legacy = driver_package("legacy-1", Family::Turnip, 31, "67");
    check(!Choose(Request::Auto, legacy_too_new).Custom(), "driver: Turnip Legacy is skipped below its own minimum API");

    Facts custom = adreno;
    custom.custom = driver_package("mine-0123456789ab", Family::Turnip, 0);
    custom.custom_present = true;
    check(Choose(Request::Auto, custom).source == Source::Bundled, "driver: Auto never loads an imported package");
    check(Choose(Request::Custom, custom).source == Source::Custom, "driver: an imported Turnip loads when chosen");
    Facts custom_eight = eight;
    custom_eight.custom = custom.custom;
    custom_eight.custom_present = true;
    check(Choose(Request::Custom, custom_eight).source == Source::Custom, "driver: an imported Turnip covers other Adreno");
    Facts broken = custom;
    broken.custom.ready = false;
    broken.custom.error = "changed after installation";
    check(Choose(Request::Custom, broken).refused, "driver: a broken import is refused, not replaced silently");
    Facts none = adreno;
    check(Choose(Request::Custom, none).refused, "driver: the imported choice without a package is refused");
    Facts too_new = custom;
    too_new.custom.min_api = 35;
    check(Choose(Request::Custom, too_new).refused &&
              Choose(Request::Custom, too_new).reason.find("API 35") != std::string::npos,
          "driver: an import above the device's API is refused with the reason");
    const Choice vendor = Choose(Request::System, adreno);
    check(!vendor.Custom() && !vendor.refused, "driver: the explicit system option is honoured on Adreno");

    // Realme 10 (Helio G99, Mali-G57) and Retroid Pocket 4 Pro (Dimensity 1100, Mali-G77): mali_kbase, no KGSL.
    Facts mali;
    mali.mali_device = true;
    mali.api_level = 33;
    mali.bundled = driver_package("bundled-1", Family::Turnip, 34, "67");
    mali.hooks_ready = true;
    const Choice mali_auto = Choose(Request::Auto, mali);
    check(!mali_auto.Custom() && !mali_auto.refused, "driver: Auto never loads Turnip without KGSL (Mali)");
    const Choice mali_turnip = Choose(Request::Turnip, mali);
    check(mali_turnip.refused && mali_turnip.reason.find("KGSL") != std::string::npos,
          "driver: Turnip requested on Mali is refused with the reason, no fallback");
    Facts panvk = mali;
    panvk.custom = driver_package("PanVK-0123456789ab", Family::PanVK, 31);
    panvk.custom_present = true;
    check(Choose(Request::Auto, panvk).source == Source::System, "driver: Auto keeps the system driver on Mali with PanVK imported");
    const Choice panvk_chosen = Choose(Request::Custom, panvk);
    check(panvk_chosen.source == Source::Custom && panvk_chosen.family == Family::PanVK,
          "driver: an imported PanVK loads on Mali when chosen");
    Facts panvk_old = panvk;
    panvk_old.api_level = 30;
    check(Choose(Request::Custom, panvk_old).refused, "driver: PanVK with minApi 31 is refused on Android 11");
    Facts panvk_adreno = adreno;
    panvk_adreno.custom = panvk.custom;
    panvk_adreno.custom_present = true;
    check(Choose(Request::Custom, panvk_adreno).refused, "driver: PanVK is refused on Adreno");
    Facts turnip_mali = mali;
    turnip_mali.custom = custom.custom;
    turnip_mali.custom_present = true;
    check(Choose(Request::Custom, turnip_mali).refused, "driver: an imported Turnip is refused on Mali");
    Facts panfrost = mali;
    panfrost.mali_device = false;
    panfrost.drm_render_node = true;
    check(Incompatibility(panvk.custom, panfrost).empty(), "driver: PanVK accepts a Panfrost render node");
    Facts other_gpu;
    other_gpu.api_level = 34;
    other_gpu.hooks_ready = true;
    other_gpu.custom = driver_package("future-0123456789ab", Family::Other, 0);
    other_gpu.custom_present = true;
    check(Choose(Request::Custom, other_gpu).source == Source::Custom && !Choose(Request::Auto, other_gpu).Custom(),
          "driver: another GPU vendor is not blocked by name, and never chosen automatically");

    // Bundled drivers only chosen by hand: PanVK faux123 (API 29), JimVulkan (API 31), Kbase (API 29), Turnip faux123.
    check(ParseRequest("extra") == Request::Extra && std::string(RequestKey(Request::Extra)) == "extra" &&
              std::string(SourceKey(Source::Extra)) == "extra",
          "driver: the bundled-by-hand request key");
    for (const int api : {29, 31, 33, 34}) {
        Facts kbase = mali;
        kbase.api_level = api;
        kbase.extra = driver_package("panvk-kbase", Family::PanVK, 29);
        check(Choose(Request::Auto, kbase).source == Source::System, "driver: Auto never loads a bundled PanVK on Mali");
        const Choice chosen = Choose(Request::Extra, kbase);
        check(chosen.source == Source::Extra && chosen.family == Family::PanVK && !chosen.refused,
              "driver: a bundled PanVK loads on Mali when chosen, at every API from its minimum");
        check(DriverKey(Source::Extra, kbase) == "extra:panvk-kbase", "driver: the bundled-by-hand recovery key");
    }
    Facts jim = mali;
    jim.extra = driver_package("panvk-jimvulkan", Family::PanVK, 31);
    for (const int api : {29, 30}) {
        jim.api_level = api;
        const Choice refused = Choose(Request::Extra, jim);
        check(refused.refused && refused.reason.find("API 31") != std::string::npos,
              "driver: JimVulkan below API 31 is refused with the reason");
    }
    Facts extra_adreno = adreno;
    extra_adreno.extra = driver_package("panvk-faux123", Family::PanVK, 29);
    check(Choose(Request::Extra, extra_adreno).refused, "driver: a bundled PanVK is refused on Adreno");
    check(Choose(Request::Auto, extra_adreno).source == Source::Bundled,
          "driver: a bundled PanVK never changes Auto on Adreno");
    Facts faux_turnip = eight;
    faux_turnip.extra = driver_package("turnip-faux123", Family::Turnip, 30, "678");
    check(Choose(Request::Extra, faux_turnip).source == Source::Extra,
          "driver: Turnip faux123 covers the Adreno 8xx the bundled Turnip is not enabled for");
    check(Choose(Request::Extra, adreno).refused &&
              Choose(Request::Extra, adreno).reason.find("does not bundle") != std::string::npos,
          "driver: the chosen bundled driver missing from this build is refused, not replaced");
    Facts extra_failed = mali;
    extra_failed.extra = driver_package("panvk-kbase", Family::PanVK, 29);
    extra_failed.blocked = "extra:panvk-kbase\n";
    const Choice extra_recovered = Choose(Request::Extra, extra_failed);
    check(extra_recovered.recovery && extra_recovered.source == Source::System && !extra_recovered.refused,
          "driver: a bundled PanVK that failed starts on the system driver");
    Facts extra_other = extra_failed;
    extra_other.extra.id = "panvk-faux123";
    check(Choose(Request::Extra, extra_other).source == Source::Extra,
          "driver: the failure of one bundled driver does not block another");

    // Recovery: a driver that failed at an earlier start is skipped, the choice stays, nothing loops.
    Facts failed = custom;
    failed.blocked = "bundled:bundled-1\n";
    const Choice failed_auto = Choose(Request::Auto, failed);
    check(!failed_auto.Custom() && failed_auto.reason.find("failed at an earlier start") != std::string::npos,
          "driver: Auto skips the bundled Turnip after it failed");
    const Choice failed_turnip = Choose(Request::Turnip, failed);
    check(!failed_turnip.refused && failed_turnip.recovery && !failed_turnip.Custom() &&
              failed_turnip.reason.rfind("recovery:", 0) == 0,
          "driver: the failed explicit Turnip starts on the system driver and says so");
    Facts failed_custom = custom;
    failed_custom.blocked = "custom:mine-0123456789ab\r\n";
    const Choice recovered = Choose(Request::Custom, failed_custom);
    check(recovered.recovery && recovered.source == Source::Bundled,
          "driver: a failed import starts on the safe Auto driver");
    Facts all_failed = newer;
    all_failed.blocked = "bundled:bundled-1\nlegacy:legacy-1\nsystem\n";
    const Choice last = Choose(Request::Turnip, all_failed);
    check(last.recovery && last.source == Source::System && !last.refused,
          "driver: when every package failed the system driver remains; it is never blocked");
    check(!Blocked("bundled:bundled", failed) && Blocked("bundled:bundled-1", failed),
          "driver: blocked keys match whole lines only");
    Facts no_hooks = adreno;
    no_hooks.hooks_ready = false;
    check(Choose(Request::Turnip, no_hooks).refused && !Choose(Request::Auto, no_hooks).Custom(),
          "driver: no package is loaded without the libadrenotools hooks");

    check(LoadedDriverError(Family::Turnip, true, 1, kTurnipDriverId, true).empty(), "driver: Turnip answering is accepted");
    check(!LoadedDriverError(Family::Turnip, true, 1, kQualcommDriverId, true).empty(),
          "driver: the vendor driver behind a Turnip load is detected");
    check(LoadedDriverError(Family::PanVK, true, 1, kPanVKDriverId, true).empty() &&
              !LoadedDriverError(Family::PanVK, true, 1, 9, true).empty(),
          "driver: PanVK must answer with its own driver id, not the Arm one");
    check(!LoadedDriverError(Family::Other, true, 1, 9, false).empty() && LoadedDriverError(Family::Other, true, 1, 9, true).empty(),
          "driver: a package of unknown family must at least be mapped in the process");
    check(!LoadedDriverError(Family::Turnip, true, 0, 0, true).empty() &&
              !LoadedDriverError(Family::Turnip, false, 0, 0, true).empty(),
          "driver: a driver without a device for this GPU is rejected");
    const std::string maps = "7a000-7b000 r-xp 0 fd:01 12 /data/user/0/app/files/vulkan-driver/packages/x-1/libvulkan_panfrost.so\n"
                             "7c000-7d000 r-xp 0 fd:01 13 /vendor/lib64/hw/vulkan.mali.so\n";
    check(MapsName(maps, "/x-1/libvulkan_panfrost.so") && !MapsName(maps, "/x-1/libvulkan_panfrost") &&
              !MapsName(maps, "/y-1/libvulkan_panfrost.so") && !MapsName(maps, ""),
          "driver: the package library is found in the process maps by its whole path");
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


static DcpVulkanDriver::Facts mali_device(const char* gpu_name, int api = 33, std::size_t page = 4096) {
    DcpVulkanDriver::Facts facts;
    facts.mali_device = true;
    facts.api_level = api;
    facts.page_size = page;
    facts.hooks_ready = true;
    facts.gpu = {DcpVulkanDriver::kArmVendorId, 0, gpu_name};
    return facts;
}

static DcpVulkanDriver::Package panvk(const char* id, const char* models, int min_api, std::size_t page) {
    DcpVulkanDriver::Package package = driver_package(id, DcpVulkanDriver::Family::PanVK, min_api);
    package.models = models;
    package.page_size = page;
    return package;
}

// The three bundled PanVK descriptors' models, API minimum and page size (android/drivers/panvk-*.txt).
static const char kFauxModels[] = "G57 G77 G610 G615 G710";
static const char kJimModels[] = "G31 G51 G52 G71 G72 G76 G57 G68 G77 G78 G610 G615 G710 G715 G720 G925 G1-Ultra";
static const char kKbaseModels[] = "G72 G52 G57 G78 G710 G615 G715 G720 G925 G1-Ultra";

static void driver_fit_cases() {
    using namespace DcpVulkanDriver;
    check(MaliModel("Mali-G57 MC2") == "G57" && MaliModel("Mali-G715-Immortalis MC11") == "G715" &&
              MaliModel("Immortalis-G715 MC11") == "G715" && MaliModel("Mali-G610 (Panfrost)") == "G610" &&
              MaliModel("Mali-G1-Ultra MC12") == "G1-ULTRA" && MaliModel("Immortalis-G925 MC12") == "G925" &&
              MaliModel("mali-g77 mc9") == "G77" && MaliModel("Mali-T880 MP12") == "T880" &&
              MaliModel("Adreno (TM) 740").empty() && MaliModel("").empty() && MaliModel("Mali-").empty(),
          "fit: Mali model from Vulkan device names, Immortalis and lower-case aliases");
    check(DeclaresModel(kKbaseModels, "G1-ULTRA") && DeclaresModel("Immortalis-G720, Mali-G925", "G720") &&
              DeclaresModel("Immortalis-G720, Mali-G925", "G925") && !DeclaresModel(kFauxModels, "G71") &&
              !DeclaresModel(kFauxModels, "G7") && !DeclaresModel(kFauxModels, ""),
          "fit: declared model lists match whole tokens only");

    const Package faux = panvk("panvk-faux123", kFauxModels, 29, 4096);
    const Package jim = panvk("panvk-jimvulkan", kJimModels, 31, 16384);
    const Package kbase = panvk("panvk-kbase", kKbaseModels, 29, 16384);
    for (const char* gpu : {"Mali-G57 MC2", "Mali-G77 MC9", "Mali-G610 MC4", "Mali-G615 MC2", "Mali-G710 MC10"}) {
        check(ModelFit(faux, mali_device(gpu)).fit == Fit::Declared && Incompatibility(faux, mali_device(gpu)).empty(),
              "fit: PanVK faux123 declares G57, G77, G610, G615 and G710");
    }
    const Facts g715 = mali_device("Mali-G715-Immortalis MC11", 34);
    const ModelVerdict faux715 = ModelFit(faux, g715);
    check(faux715.fit == Fit::Unknown && faux715.why.find("G715") != std::string::npos && Incompatibility(faux, g715).empty(),
          "fit: G715 is not declared by PanVK faux123: unknown, still an experimental choice");
    check(ModelFit(jim, g715).fit == Fit::Declared && ModelFit(kbase, g715).fit == Fit::Declared,
          "fit: G715 is declared by PanVK JimVulkan and PanVK Kbase");
    check(ModelFit(kbase, mali_device("Immortalis-G720 MC12", 34)).fit == Fit::Declared &&
              ModelFit(jim, mali_device("Immortalis-G925 MC12", 35)).fit == Fit::Declared,
          "fit: Immortalis GPUs match their Mali model");
    check(ModelFit(kbase, mali_device("Mali-G610 MC6")).fit == Fit::Unknown &&
              ModelFit(jim, mali_device("Mali-G610 MC6")).fit == Fit::Declared,
          "fit: G610 is untested by PanVK Kbase's upstream (unknown) and listed by JimVulkan");

    const Facts unknown = mali_device("");
    const ModelVerdict none = ModelFit(kbase, unknown);
    check(none.fit == Fit::Unknown && none.why.find("not known yet") != std::string::npos && Incompatibility(kbase, unknown).empty(),
          "fit: before the first start the Mali model is unknown and said so, never declared");
    Facts other_vendor = mali_device("Mali-G57 MC2");
    other_vendor.gpu.vendor_id = 0x10de;
    check(ModelFit(kbase, other_vendor).fit == Fit::Unknown, "fit: a name from a non-Arm Vulkan vendor id is not trusted");
    const Facts midgard = mali_device("Mali-T880 MP12", 29);
    check(ModelFit(faux, midgard).fit == Fit::Incompatible && !Incompatibility(faux, midgard).empty() &&
              Blocker(Source::Extra, [&] { Facts f = midgard; f.extra = faux; return f; }()).find("Midgard") != std::string::npos,
          "fit: a Midgard GPU is incompatible with every PanVK, with the reason");
    Facts chosen = mali_device("Mali-G68 MC4");
    chosen.extra = jim;
    check(Choose(Request::Extra, chosen).Custom(), "fit: a declared PanVK chosen by hand loads");
    chosen.extra = kbase;
    check(Choose(Request::Extra, chosen).Custom() && ModelFit(kbase, chosen).fit == Fit::Unknown,
          "fit: an undeclared model keeps the experimental choice by hand");
    check(!Choose(Request::Auto, chosen).Custom(), "fit: Automatic never loads PanVK on Mali");

    // Android API: PanVK JimVulkan needs API 31 (Android 12).
    const Facts android11 = mali_device("Mali-G57 MC2", 30, 4096);
    check(!Incompatibility(jim, android11).empty() && Incompatibility(jim, android11).find("API 31") != std::string::npos &&
              Incompatibility(kbase, android11).empty(),
          "fit: compatibility by Android API");
    // Page size: PanVK faux123's LOAD segments are 4 KiB-aligned.
    const Facts pages16 = mali_device("Mali-G710 MC10", 34, 16384);
    check(Incompatibility(faux, pages16).find("4 KiB") != std::string::npos && Incompatibility(kbase, pages16).empty() &&
              Incompatibility(faux, mali_device("Mali-G710 MC10", 34, 4096)).empty(),
          "fit: PanVK faux123 is incompatible with 16 KiB pages, the 16 KiB-aligned ones are not");
    Facts chosen16 = pages16;
    chosen16.extra = faux;
    check(Choose(Request::Extra, chosen16).refused, "fit: a driver for 4 KiB pages is refused on a 16 KiB device");

    // Adreno: generations from the KGSL chip id, never from the GPU name.
    Facts adreno;
    adreno.kgsl_device = true;
    adreno.api_level = 34;
    adreno.page_size = 4096;
    adreno.gpu = {kQualcommVendorId, 0x43050a01, "Something else entirely"};
    Package turnip = driver_package("turnip", Family::Turnip, 34, "67");
    Package faux_turnip = driver_package("turnip-faux123", Family::Turnip, 30, "678");
    adreno.chip_id = 0x44050001;
    check(ModelFit(turnip, adreno).fit == Fit::Incompatible && ModelFit(faux_turnip, adreno).fit == Fit::Declared,
          "fit: Adreno 8xx is declared by Turnip faux123 only");
    adreno.chip_id = 0x06030500;
    check(ModelFit(turnip, adreno).fit == Fit::Declared, "fit: Adreno 6xx from the chip id, whatever the name says");
    adreno.chip_id = 0;
    check(ModelFit(turnip, adreno).fit == Fit::Unknown, "fit: an unread chip id is unknown");
    check(ModelFit(turnip, mali_device("Mali-G57 MC2")).fit == Fit::Unknown &&
              !Incompatibility(turnip, mali_device("Mali-G57 MC2")).empty(),
          "fit: Turnip on a Mali device is incompatible by family");

    // The launcher reads the GPU and each driver's models and page size from the app's catalog.
    const dcp::android_driver::Catalog catalog = dcp::android_driver::Parse(
        "selected\tauto\t\ngpu\t0x13b5\t0x00009093\tMali-G57 MC2\n"
        "extra\t0\t\tPanVK faux123 2.0.0\t2.0.0\t29\t\tsha\t\tpanvk-faux123\tpanvk\t1\tMali-G57\tG57 G77\t4096\n");
    check(catalog.gpu.vendor_id == kArmVendorId && catalog.gpu.device_id == 0x9093 && catalog.gpu.name == "Mali-G57 MC2" &&
              catalog.drivers.size() == 1 && catalog.drivers[0].models == "G57 G77" && catalog.drivers[0].page_size == 4096,
          "fit: the catalog carries the GPU of the last start, the models and the page size");
    dcp::android_driver::Device launcher_device;
    launcher_device.api_level = 33;
    launcher_device.mali = true;
    launcher_device.page_size = 4096;
    launcher_device.gpu = catalog.gpu;
    check(dcp::android_driver::Fit(catalog.drivers[0], launcher_device).fit == Fit::Declared &&
              dcp::android_driver::Incompatibility(catalog.drivers[0], launcher_device).empty(),
          "fit: the Drivers list shows a declared GPU");
    launcher_device.page_size = 16384;
    check(dcp::android_driver::Incompatibility(catalog.drivers[0], launcher_device).find("4 KiB") != std::string::npos,
          "fit: the Drivers list gives a 4 KiB driver as incompatible on 16 KiB pages, with the reason");

    // Automatic on Android 14 or newer falls back to Mesa Turnip Legacy when Mesa Turnip failed at an earlier start.
    Facts phone;
    phone.kgsl_device = true;
    phone.chip_id = 0x43050a01;
    phone.api_level = 34;
    phone.hooks_ready = true;
    phone.bundled = driver_package("turnip", Family::Turnip, 34, "67");
    phone.legacy = driver_package("turnip-legacy", Family::Turnip, 29, "67");
    phone.blocked = "bundled:turnip\n";
    const Choice fallback = Choose(Request::Auto, phone);
    check(fallback.source == Source::Legacy && fallback.reason.find("failed at an earlier start") != std::string::npos,
          "fit: Automatic uses Mesa Turnip Legacy on Android 14+ after Mesa Turnip failed");
    phone.blocked = "bundled:turnip\nlegacy:turnip-legacy\n";
    check(!Choose(Request::Auto, phone).Custom(), "fit: the system driver stays the safe choice when both Turnips failed");
    phone.blocked.clear();
    check(Choose(Request::System, phone).source == Source::System, "fit: the System Driver is always selectable");
}

// Stable Turnip v2 and the GPU memory mode: what each Adreno gets, and that nothing else is touched.
static void driver_memory_cases() {
    using namespace DcpVulkanDriver;
    check(AdrenoModel(0x44050000) == 830 && AdrenoModel(0x44050001) == 830 && AdrenoModel(0x44050a31) == 840 &&
              AdrenoModel(0x44030000) == 825 && AdrenoModel(0x44030a20) == 829 && AdrenoModel(0x44010200) == 812 &&
              AdrenoModel(0x07010000) == 710 && AdrenoModel(0x43020000) == 720 && AdrenoModel(0x43020100) == 722 &&
              AdrenoModel(0x43050a01) == 0 && AdrenoModel(0) == 0,
          "memory: Adreno models from the KGSL chip id");
    Facts phone;
    phone.kgsl_device = true;
    phone.chip_id = 0x44050001;
    phone.api_level = 36;
    phone.page_size = 4096;
    phone.hooks_ready = true;
    phone.bundled = driver_package("turnip", Family::Turnip, 34, "67");
    phone.extra = driver_package("turnip-stable-v2", Family::Turnip, 34, "678");
    phone.extra.memory_modes = "sysmem gmem";
    phone.extra.sysmem_gpus = "710 720 722 830";
    phone.extra.experimental_gpus = "710 720 722 812";
    phone.extra.page_size = 16384;
    const auto plan = [](const Facts& facts, Request request) {
        return PlanMemory(request, Choose(request, facts), facts);
    };

    check(!Choose(Request::Auto, phone).Custom(), "memory: Adreno 830 with no recommendation and no auto-gpus on the package keeps the System Driver");
    check(plan(phone, Request::Auto).mode.empty() && plan(phone, Request::System).mode.empty(),
          "memory: the System Driver is never given TU_DEBUG");
    check(plan(phone, Request::Extra).mode == "sysmem", "memory: Automatic mode is SYSMEM on Adreno 830");
    phone.memory_mode = "gmem";
    check(plan(phone, Request::Extra).mode == "sysmem", "memory: GMEM is refused where the driver cannot use it");
    phone.chip_id = 0x44050a31;
    check(plan(phone, Request::Extra).mode == "gmem", "memory: the player's GMEM applies on Adreno 840");
    phone.memory_mode.clear();
    check(plan(phone, Request::Extra).mode.empty(), "memory: Automatic mode leaves Adreno 840 to the driver");
    phone.memory_mode = "sysmem";
    check(plan(phone, Request::Extra).mode == "sysmem", "memory: the player's SYSMEM applies");

    phone.blocked = "extra:turnip-stable-v2\n";
    phone.chip_id = 0x44050001;
    const Choice recovery = Choose(Request::Extra, phone);
    check(recovery.recovery && !recovery.Custom() && PlanMemory(Request::Extra, recovery, phone).mode.empty(),
          "memory: the recovery after a failed driver carries no TU_DEBUG");
    phone.blocked.clear();

    Facts other = phone;
    other.chip_id = 0x43050a01;
    other.extra.memory_modes.clear();
    check(plan(other, Request::Extra).mode.empty(), "memory: a driver that declares no modes is left alone");
    other.extra = driver_package("panvk-kbase", Family::PanVK, 29);
    other.kgsl_device = false;
    other.mali_device = true;
    check(plan(other, Request::Extra).mode.empty(), "memory: PanVK never gets TU_DEBUG");
    Facts turnip = phone;
    turnip.chip_id = 0x43050a01;
    turnip.bundled.memory_modes = "sysmem gmem";
    turnip.memory_mode = "gmem";
    check(plan(turnip, Request::Turnip).mode == "gmem" && plan(turnip, Request::Auto).mode.empty(),
          "memory: a forced mode belongs to the driver the player chose, not to Automatic");

    check(MergeTuDebug("", "sysmem") == "sysmem" && MergeTuDebug("startup,nir", "sysmem") == "startup,nir,sysmem" &&
              MergeTuDebug("gmem, startup", "sysmem") == "startup,sysmem" &&
              MergeTuDebug("sysmem,noubwc", "gmem") == "noubwc,gmem" && MergeTuDebug("startup", "") == "startup",
          "memory: other TU_DEBUG flags are preserved and only the rendering mode is replaced");

    for (const std::uint32_t chip : {0x44010000u, 0x44030000u, 0x44030a20u, 0x44050001u, 0x44050a31u}) {
        Facts device = phone;
        device.chip_id = chip;
        check(ModelFit(device.extra, device).fit == Fit::Declared && Incompatibility(device.extra, device).empty(),
              "memory: Stable Turnip v2 declares Adreno 810, 825, 829, 830 and 840");
    }
    for (const std::uint32_t chip : {0x44010200u, 0x07010000u, 0x43020000u, 0x43020100u}) {
        Facts device = phone;
        device.chip_id = chip;
        check(ModelFit(device.extra, device).fit == Fit::Unknown && Incompatibility(device.extra, device).empty(),
              "memory: Adreno 812, 710, 720 and 722 are offered as experimental");
    }
    for (const std::uint32_t chip : {0x06030500u, 0x07030001u}) {
        Facts device = phone;
        device.chip_id = chip;
        check(ModelFit(device.extra, device).fit == Fit::Declared, "memory: Adreno 6xx and 7xx are declared");
    }
    Facts mali = phone;
    mali.kgsl_device = false;
    mali.mali_device = true;
    check(!Incompatibility(mali.extra, mali).empty() && Choose(Request::Extra, mali).refused,
          "memory: Stable Turnip v2 is never loaded on Mali");
    Facts old = phone;
    old.api_level = 33;
    check(Choose(Request::Extra, old).refused, "memory: Stable Turnip v2 needs Android API 34, not the 28 of meta.json");

    const dcp::android_driver::Catalog catalog = dcp::android_driver::Parse(
        "selected\textra\tturnip-stable-v2\nmemory\tsysmem\n"
        "extra\t1\tst-1\tStable Turnip v2 26.2.3\t26.2.3\t34\t678\tsha\t\tturnip-stable-v2\tturnip\t1\tAdreno\t\t16384\n"
        "traits\tturnip-stable-v2\tsysmem gmem\t710 720 722 830\t710 720 722 812\t830\twhitebelyash\n");
    dcp::android_driver::Device device;
    device.api_level = 36;
    device.kgsl = true;
    device.chip_id = 0x44050001;
    device.page_size = 4096;
    check(catalog.memory_mode == "sysmem" && catalog.drivers.size() == 1 && catalog.drivers[0].author == "whitebelyash" &&
              dcp::android_driver::MemoryEntry(catalog, device) == &catalog.drivers[0] &&
              dcp::android_driver::Suggested(catalog.drivers[0], device) &&
              dcp::android_driver::NamesGpu(catalog.drivers[0].sysmem_gpus, device),
          "memory: the launcher reads the modes, suggests the driver on Adreno 830 and requires SYSMEM there");
    device.chip_id = 0x44050a31;
    check(!dcp::android_driver::Suggested(catalog.drivers[0], device) &&
              !dcp::android_driver::NamesGpu(catalog.drivers[0].sysmem_gpus, device),
          "memory: Adreno 840 gets no suggestion and keeps GMEM available");
    device.api_level = 33;
    check(dcp::android_driver::MemoryEntry(catalog, device) == nullptr,
          "memory: an incompatible driver offers no memory mode");
    check(dcp::android_gpu::Parse("device=Adreno\ndriver_memory_mode=sysmem\n").driver_memory_mode == "sysmem",
          "memory: the GPU record keeps the requested mode");
}

static std::string cache_folder(const char* key, const char* version, const char* sha, std::uint32_t driver_id,
                                std::uint32_t driver_version = 0x6800000) {
    PipelineCachePolicy::DriverCacheIdentity identity;
    identity.driver_key = key;
    identity.package_version = version;
    identity.library_sha256 = sha;
    identity.vendor_id = 0x5143;
    identity.device_id = 0x43050a01;
    identity.driver_id = driver_id;
    identity.driver_version = driver_version;
    identity.device_name = "Adreno (TM) 740";
    identity.pipeline_cache_uuid = {1, 2, 3};
    return PipelineCachePolicy::DriverCacheNamespace(identity);
}

// The states DriverCatalog.java reports for a bundled driver, as the launcher and the policy read them.
static void driver_state_cases() {
    using namespace dcp::android_driver;
    const Catalog catalog = Parse(
        "selected\textra\tpanvk-kbase\n"
        "extra\t0\t\tWaiting\t1\t29\t\tsha\t\tpanvk-waiting\tpanvk\t1\tMali\tG57\t4096\n"
        "extra\t1\tKbase-0123456789ab\tExtracted\t1\t29\t\tsha\t\tpanvk-kbase\tpanvk\t1\tMali\tG57\t16384\n"
        "extra\t0\t\tCorrupted\t1\t29\t\tsha\tp.zip does not match its pinned SHA-256\tpanvk-bad\tpanvk\t1\tMali\tG57\t16384\n"
        "extra\t0\t\tMissing\t1\t29\t\tsha\tthis build does not carry m.zip\tpanvk-missing\tpanvk\t1\tMali\tG57\t16384\n"
        "failed\textra:Kbase-0123456789ab\tPanVK stopped the process\n");
    Device mali;
    mali.api_level = 33;
    mali.mali = true;
    mali.page_size = 4096;
    check(catalog.drivers.size() == 4 && !catalog.drivers[0].installed && Incompatibility(catalog.drivers[0], mali).empty(),
          "states: an integrated driver not yet extracted is offered");
    check(catalog.drivers[1].installed && Incompatibility(catalog.drivers[1], mali).empty() && catalog.Selected() == &catalog.drivers[1],
          "states: an extracted driver is offered");
    check(catalog.FailureOf(catalog.drivers[1].Key()) && !catalog.FailureOf(catalog.drivers[0].Key()),
          "states: a driver blocked after a failure shows it and stays selectable for Retry");
    check(Incompatibility(catalog.drivers[2], mali) == "p.zip does not match its pinned SHA-256" &&
              Incompatibility(catalog.drivers[3], mali) == "this build does not carry m.zip",
          "states: a corrupted package and a driver missing from the APK are not offered");
    Device pages16 = mali;
    pages16.page_size = 16384;
    check(!Incompatibility(catalog.drivers[0], pages16).empty() && Incompatibility(catalog.drivers[1], pages16).empty(),
          "states: an incompatible driver is not offered");

    DcpVulkanDriver::Facts facts;
    facts.mali_device = true;
    facts.api_level = 33;
    facts.hooks_ready = true;
    facts.extra = driver_package("panvk-bad", DcpVulkanDriver::Family::PanVK, 29);
    facts.extra.ready = false;
    facts.extra.error = "p.zip does not match its pinned SHA-256";
    const DcpVulkanDriver::Choice broken = DcpVulkanDriver::Choose(DcpVulkanDriver::Request::Extra, facts);
    check(broken.refused && broken.reason.find("pinned SHA-256") != std::string::npos,
          "states: a driver with a bad package is never loaded");
    facts.extra = driver_package("panvk-kbase", DcpVulkanDriver::Family::PanVK, 29);
    facts.blocked = "extra:panvk-kbase\n";
    const DcpVulkanDriver::Choice recovered = DcpVulkanDriver::Choose(DcpVulkanDriver::Request::Extra, facts);
    check(recovered.recovery && !recovered.Custom(), "states: a blocked driver starts on a safe one until retried");
}

static void driver_cache_cases() {
    using namespace DcpVulkanDriver;
    const std::string turnip = cache_folder("bundled:turnip", "26.3.1", "1598dca8", kTurnipDriverId);
    const std::string legacy = cache_folder("legacy:turnip-legacy", "26.3.1", "95b68b3c", kTurnipDriverId);
    const std::string faux = cache_folder("extra:turnip-faux123", "1.3.1", "c82ca60b", kTurnipDriverId);
    const std::string system = cache_folder("system", "", "", kQualcommDriverId);
    check(std::set<std::string>{turnip, legacy, faux, system}.size() == 4,
          "cache: the three Turnips and the system driver never share a cache, on the same GPU and driver id");
    check(turnip.rfind("-drv-bundled-turnip-", 0) == 0 && system.rfind("-drv-system-", 0) == 0 &&
              legacy.rfind("-drv-legacy-turnip-legacy-", 0) == 0,
          "cache: folders name the loaded driver");
    const std::string pfaux = cache_folder("extra:panvk-faux123", "2.0.0", "31fdc15e", kPanVKDriverId);
    const std::string pjim = cache_folder("extra:panvk-jimvulkan", "r10", "80acd461", kPanVKDriverId);
    const std::string pkbase = cache_folder("extra:panvk-kbase", "26.3.1", "62c2b3f9", kPanVKDriverId);
    check(std::set<std::string>{pfaux, pjim, pkbase}.size() == 3, "cache: the three PanVKs never share a cache");
    check(cache_folder("extra:panvk-kbase", "26.3.2", "62c2b3f9", kPanVKDriverId) != pkbase &&
              cache_folder("extra:panvk-kbase", "26.3.1", "aaaaaaaa", kPanVKDriverId) != pkbase &&
              cache_folder("extra:panvk-kbase", "26.3.1", "62c2b3f9", kPanVKDriverId, 0x6800001) != pkbase,
          "cache: another version, library or Vulkan driver version of the same driver is another cache");
    check(cache_folder("custom:PanVK-0123456789ab", "1.6.0", "0123", kPanVKDriverId) !=
              cache_folder("custom:PanVK-fedcba987654", "1.6.0", "0123", kPanVKDriverId),
          "cache: two imported drivers never share a cache");
    check(cache_folder("bundled:turnip", "26.3.1", "1598dca8", kTurnipDriverId) == turnip &&
              cache_folder("system", "", "", kQualcommDriverId) == system,
          "cache: the same driver reuses its cache at the next start");
    PipelineCachePolicy::DriverCacheIdentity uuid;
    uuid.driver_key = "system";
    const std::string zero = PipelineCachePolicy::DriverCacheNamespace(uuid);
    uuid.pipeline_cache_uuid[15] = 1;
    check(PipelineCachePolicy::DriverCacheNamespace(uuid) != zero, "cache: the pipeline cache UUID takes part");
    PipelineCachePolicy::DriverCacheIdentity unsafe;
    unsafe.driver_key = "custom:../x Y";
    const std::string folder = PipelineCachePolicy::DriverCacheNamespace(unsafe);
    check(folder.find('/') == std::string::npos && folder.find('.') == std::string::npos &&
              folder.find(' ') == std::string::npos && folder.rfind("-drv-custom----x-y-", 0) == 0,
          "cache: a package id never leaves the cache directory");

    // Cache after a fallback: the process keys its caches on the driver it really loaded, so an Auto start whose Turnip
    // did not load writes the system driver's cache, never Turnip's.
    Facts phone;
    phone.kgsl_device = true;
    phone.chip_id = 0x43050a01;
    phone.api_level = 34;
    phone.hooks_ready = true;
    phone.bundled = driver_package("turnip", Family::Turnip, 34, "67");
    Choice choice = Choose(Request::Auto, phone);
    check(choice.Custom() && DriverKey(choice.source, phone) == "bundled:turnip", "cache: Auto keys Turnip when it loads");
    choice.source = Source::System;
    check(DriverKey(choice.source, phone) == "system", "cache: after the fallback the key is the system driver's");
}

// Realme 10 (RMX3630, MT6789, Mali-G57 MC2, Android 14): DriverRecommendation.java names PanVK Faux123 for Auto.
static void driver_recommendation_cases() {
    using namespace DcpVulkanDriver;
    Facts realme;
    realme.mali_device = true;
    realme.api_level = 34;
    realme.page_size = 4096;
    realme.gpu = {kArmVendorId, 0x90930010, "Mali-G57 MC2"};
    realme.bundled = driver_package("turnip", Family::Turnip, 34, "67");
    realme.hooks_ready = true;
    realme.extra = driver_package("PanVK_faux123_universal_v2_0_0-8f22191c2068", Family::PanVK, 29);
    realme.extra.page_size = 4096;
    realme.extra.name = "PanVK faux123 universal 2.0.0";
    check(Choose(Request::Auto, realme).source == Source::System,
          "recommendation: without a recommendation Auto keeps the system driver on Mali");
    realme.recommendation = "realme RMX3630 with Android 14";
    const Choice preferred = Choose(Request::Auto, realme);
    check(preferred.source == Source::Extra && preferred.family == Family::PanVK && !preferred.recovery &&
              preferred.reason.find("recommended for this device: realme RMX3630") != std::string::npos,
          "recommendation: Auto loads the recommended bundled driver and says why");
    check(DriverKey(preferred.source, realme) == "extra:PanVK_faux123_universal_v2_0_0-8f22191c2068",
          "recommendation: its failures are keyed like a choice by hand, so recovery and caches stay per driver");
    check(!Choose(Request::System, realme).Custom(), "recommendation: the System Driver stays selectable by hand");
    Facts failed = realme;
    failed.blocked = "extra:PanVK_faux123_universal_v2_0_0-8f22191c2068\n";
    const Choice recovered = Choose(Request::Auto, failed);
    check(recovered.source == Source::System && recovered.reason.find("failed at an earlier start") != std::string::npos,
          "recommendation: a recommended driver that failed is skipped until it is retried");
    Facts large_pages = realme;
    large_pages.page_size = 16384;
    const Choice pages = Choose(Request::Auto, large_pages);
    check(pages.source == Source::System && pages.reason.find("4 KiB") != std::string::npos,
          "recommendation: a page size the driver cannot load on keeps the system driver");
    Facts missing = realme;
    missing.extra.ready = false;
    missing.extra.error = "this build does not carry P.zip";
    check(Choose(Request::Auto, missing).source == Source::System, "recommendation: an unavailable package is not loaded");
    Facts adreno = realme;
    adreno.mali_device = false;
    adreno.kgsl_device = true;
    adreno.chip_id = 0x06030500;
    adreno.recommendation.clear();
    check(Choose(Request::Auto, adreno).source == Source::Bundled, "recommendation: Adreno keeps bundled Turnip");
}

static void driver_catalog_cases() {
    using namespace dcp::android_driver;
    const std::string text =
        "selected\tcustom\tPanVK-0123456789ab\n"
        "soc\tMediatek MT6789\n"
        "bundled\t0\t\tMesa Turnip 26.3.1\t26.3.1\t34\t67\ta5f5b7b3\t\n"
        "legacy\t0\t\tMesa Turnip Legacy 25.0\t25.0\t30\t67\tbeef\t\n"
        "package\tPanVK-0123456789ab\tPanVK\t1.6.0\tJimVulkan\tpanvk\t31\t0123456789abcdef\tlibvulkan_panfrost.so\tMali\t\t\n"
        "package\tTurnip-fedcba987654\tTurnip\t26.0\tMesa\tturnip\t28\tfedcba9876543210\tvulkan.turnip.so\t\t\t\n"
        "last_good\tsystem\tSystem driver\n"
        "failed\tcustom:PanVK-0123456789ab\tPanVK stopped the process while it was being loaded\n";
    const Catalog catalog = Parse(text);
    check(catalog.known && catalog.request == "custom" && catalog.soc == "Mediatek MT6789" && catalog.drivers.size() == 4,
          "catalog: fields parsed");
    const Entry* selected = catalog.Selected();
    check(selected && selected->family == "panvk" && selected->Key() == "custom:PanVK-0123456789ab" &&
              std::string(selected->Request()) == "custom",
          "catalog: the selected import");
    check(catalog.FailureOf(selected->Key()) && !catalog.FailureOf("bundled:"), "catalog: failures by key");
    check(catalog.last_presented == "system" && catalog.ratings.empty() && catalog.RatingOf("system").empty(),
          "catalog: a development record's last_good is a presented frame, never a rating");
    const Catalog rated = Parse(
        "selected\tauto\t\n"
        "last_presented\textra:jim\tPanVK JimVulkan r10\n"
        "rated\textra:jim\tbad\n"
        "rated\textra:faux\tgood\n"
        "rated\tsystem\tperfect\n"
        "recommended\tpanvk-faux123\trealme RMX3630 with Android 14\n");
    check(rated.last_presented == "extra:jim" && rated.RatingOf("extra:jim") == "bad" &&
              rated.RatingOf("extra:faux") == "good" && rated.RatingOf("system").empty() &&
              rated.recommended_id == "panvk-faux123" && rated.recommended_why == "realme RMX3630 with Android 14",
          "catalog: presented frame, player ratings and the device recommendation are separate facts");
    check(ChoiceName(catalog) == "PanVK 1.6.0" && ChoiceName(Parse("selected\tauto\t\n")) == "Automatic (Recommended)" &&
              ChoiceName(Parse("selected\tsystem\t\n")) == "System Driver",
          "catalog: the choice in words");
    Device realme10;
    realme10.api_level = 33;
    realme10.mali = true;
    check(Incompatibility(*selected, realme10).empty(), "catalog: PanVK is compatible with a Mali device on Android 13");
    check(!Incompatibility(catalog.drivers[0], realme10).empty() && !Incompatibility(catalog.drivers[3], realme10).empty(),
          "catalog: Turnip drivers are incompatible with Mali");
    Device android11 = realme10;
    android11.api_level = 30;
    check(Incompatibility(*selected, android11).find("API 31") != std::string::npos, "catalog: minApi says why");
    Device adreno;
    adreno.api_level = 34;
    adreno.kgsl = true;
    adreno.chip_id = 0x06030500;
    check(!catalog.drivers[0].installed && Incompatibility(catalog.drivers[0], adreno).empty() &&
              Incompatibility(catalog.drivers[3], adreno).empty(),
          "catalog: a bundled driver not yet extracted is offered next to an import");
    check(Parse("selected\tturnip\t\nbundled\t1\tturnip-1\tMesa Turnip 26.3.1\t26.3.1\t34\t67\tab\t\n").Selected() != nullptr,
          "catalog: the bundled Turnip choice");

    const Catalog bundled = Parse(
        "selected\textra\tpanvk-kbase\n"
        "bundled\t0\t\tMesa Turnip 26.3.1\t26.3.1\t34\t67\ta5f5\t\tturnip\tturnip\t0\t\n"
        "legacy\t0\t\tMesa Turnip Legacy 26.3.1\t26.3.1\t29\t67\t9520\t\tturnip-legacy\tturnip\t0\t\n"
        "extra\t0\t\tTurnip faux123 1.3.1\t1.3.1\t30\t678\tc82c\t\tturnip-faux123\tturnip\t0\tAdreno 6xx, 7xx, 8xx\n"
        "extra\t0\t\tPanVK faux123 2.0.0\t2.0.0\t29\t\t31fd\t\tpanvk-faux123\tpanvk\t1\tMali-G57, G77\n"
        "extra\t1\tbundled-panvk-kbase\tPanVK Kbase 26.3.1\t26.3.1\t29\t\t62c2\t\tpanvk-kbase\tpanvk\t1\tMali v6-v14\n"
        "extra\t0\t\tPanVK JimVulkan r10\tr10\t31\t\t80ac\t\tpanvk-jimvulkan\tpanvk\t1\tMali-G57\n"
        "extra\t0\t\tNo id\t1\t29\t\tff\t\t\tpanvk\t1\t\n");
    check(bundled.drivers.size() == 6, "catalog: every bundled driver is listed; one without a stable id is dropped");
    const Entry* kbase = bundled.Selected();
    check(kbase && kbase->stable_id == "panvk-kbase" && kbase->experimental && kbase->family == "panvk" &&
              kbase->gpus == "Mali v6-v14" && kbase->Key() == "extra:bundled-panvk-kbase" &&
              std::string(kbase->Request()) == "extra" && kbase->RequestId() == "panvk-kbase",
          "catalog: the chosen bundled driver by its stable id");
    check(!bundled.drivers[0].experimental && bundled.drivers[0].stable_id == "turnip" &&
              bundled.drivers[0].RequestId().empty() && std::string(bundled.drivers[1].Request()) == "turnip-legacy",
          "catalog: Automatic's drivers need no id");
    check(ChoiceName(Parse("selected\textra\tgone\n")) == "Bundled driver", "catalog: a chosen bundled driver not listed");
    Device g57;
    g57.api_level = 33;
    g57.mali = true;
    Device g77_android11 = g57;
    g77_android11.api_level = 30;
    Device adreno13;
    adreno13.api_level = 33;
    adreno13.kgsl = true;
    adreno13.chip_id = 0x06030500;
    for (const Entry& entry : bundled.drivers) {
        const bool panvk = entry.family == "panvk";
        check(Relevant(entry, g57) == panvk && Relevant(entry, adreno13) == !panvk,
              "catalog: only the drivers for the device's GPU family are listed");
        check(Incompatibility(entry, panvk ? g57 : adreno13).empty() == (entry.min_api <= 33),
              "catalog: a bundled driver not yet extracted is still offered");
    }
    check(Incompatibility(bundled.drivers[5], g77_android11).find("API 31") != std::string::npos &&
              Incompatibility(bundled.drivers[4], g77_android11).empty(),
          "catalog: JimVulkan needs API 31, Kbase runs on Android 11");
    Device panfrost;
    panfrost.api_level = 34;
    panfrost.drm_render_node = true;
    Device unknown;
    unknown.api_level = 34;
    check(Relevant(bundled.drivers[3], panfrost) && !Relevant(bundled.drivers[3], unknown) &&
              !Relevant(bundled.drivers[0], unknown) && Relevant(catalog.drivers[2], adreno13),
          "catalog: PanVK needs a Mali device; imports are always listed");
    Entry broken_extra = bundled.drivers[3];
    broken_extra.error = "the library changed after extraction";
    check(Incompatibility(broken_extra, g57) == broken_extra.error, "catalog: a bundled driver's error is shown");

    const Next next = ParseNext("driver_key=custom:x\ndriver_family=panvk\ndriver_name=PanVK\ndriver_reason=custom selected\ndriver_recovery=1\n");
    check(next.key == "custom:x" && next.family == "panvk" && next.name == "PanVK" && next.recovery,
          "catalog: the next start's driver");
    check(!Parse("garbage\n\tline\n").known, "catalog: unknown text is not a catalog");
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

namespace adpf_mock {

struct Session {
    std::vector<int32_t> tids;
    int64_t target = 0;
    std::vector<int64_t> reports;
    bool closed = false;
};

struct Api final : dcp::adpf::Api {
    bool available = true, can_set_threads = true, fail_create = false, fail_report = false;
    std::vector<Session> sessions;
    int creates = 0, closes = 0, updates = 0, set_threads = 0;
    bool Available() const override { return available; }
    void* Create(const int32_t* tids, size_t count, int64_t target_ns) override {
        ++creates;
        if (fail_create) return nullptr;
        sessions.push_back({std::vector<int32_t>(tids, tids + count), target_ns, {}, false});
        return reinterpret_cast<void*>(sessions.size());
    }
    Session& Of(void* session) { return sessions[reinterpret_cast<size_t>(session) - 1]; }
    void Close(void* session) override {
        ++closes;
        Of(session).closed = true;
    }
    bool UpdateTarget(void* session, int64_t target_ns) override {
        ++updates;
        Of(session).target = target_ns;
        return true;
    }
    bool ReportActual(void* session, int64_t actual_ns) override {
        if (fail_report) return false;
        Of(session).reports.push_back(actual_ns);
        return true;
    }
    bool SetThreads(void* session, const int32_t* tids, size_t count) override {
        if (!can_set_threads) return false;
        ++set_threads;
        Of(session).tids.assign(tids, tids + count);
        return true;
    }
    int Open() const {
        int open = 0;
        for (const Session& session : sessions) open += !session.closed;
        return open;
    }
};

struct Clock final : dcp::adpf::Clock {
    std::map<int32_t, int64_t> cpu;
    int64_t ThreadCpuNs(int32_t tid) override {
        const auto it = cpu.find(tid);
        return it == cpu.end() ? -1 : it->second;
    }
};

int g_lines;
void CountLine(const char*) { ++g_lines; }

// Advances every thread by its per-frame work and flips `frames` times at `interval_ns`.
void Run(dcp::adpf::Controller& controller, Clock& clock, int64_t& now, int frames, int64_t interval_ns,
         const std::map<int32_t, int64_t>& work) {
    for (int i = 0; i < frames; ++i) {
        now += interval_ns;
        for (const auto& [tid, ns] : work)
            if (clock.cpu.count(tid)) clock.cpu[tid] += ns;
        controller.OnFlip(now);
    }
}

} // namespace adpf_mock

static void adpf_cases() {
    using namespace dcp::adpf;
    using adpf_mock::Run;
    constexpr int64_t ms = 1'000'000;
    const int64_t f60 = 16'683'350, f30 = 2 * f60, f120 = f60 / 2;

    {
        adpf_mock::Api api;
        adpf_mock::Clock clock;
        Controller off;
        off.Configure(&api, &clock, nullptr, false, 34);
        off.AddThread(Group::Frame, 10);
        clock.cpu[10] = 0;
        int64_t now = 0;
        Run(off, clock, now, 10, f60, {{10, 5 * ms}});
        check(!off.Active() && api.creates == 0, "adpf: Off never creates a session");

        Controller old_android;
        old_android.Configure(nullptr, &clock, nullptr, true, 30);
        old_android.AddThread(Group::Frame, 10);
        Run(old_android, clock, now, 10, f60, {{10, 5 * ms}});
        check(!old_android.Available() && !old_android.Active() && api.creates == 0,
              "adpf: Android 11/12 (no API) is unavailable and does nothing");

        api.available = false;
        Controller no_symbols;
        no_symbols.Configure(&api, &clock, nullptr, true, 34);
        check(!no_symbols.Available() && no_symbols.Describe().find("available=0") != std::string::npos,
              "adpf: a libandroid without APerformanceHint is unavailable");
    }

    adpf_mock::Api api;
    adpf_mock::Clock clock;
    Controller hints;
    adpf_mock::g_lines = 0;
    hints.Configure(&api, &clock, adpf_mock::CountLine, true, 34);
    hints.AddThread(Group::Tick, 1);
    hints.AddThread(Group::Frame, 2);
    hints.AddThread(Group::Frame, 3);
    hints.AddThread(Group::Frame, -5);
    clock.cpu = {{1, 0}, {2, 0}, {3, 0}};
    int64_t now = 1'000 * ms;
    Run(hints, clock, now, 3, f60, {{1, 6 * ms}, {2, 8 * ms}, {3, 3 * ms}});
    check(api.creates == 2 && hints.HasSession(Group::Tick) && hints.HasSession(Group::Frame) &&
              hints.ThreadCount(Group::Frame) == 2,
          "adpf: one tick and one frame session; invalid tids are ignored");
    check(api.sessions[0].target == kTickNs || api.sessions[1].target == kTickNs, "adpf: the tick session targets 59.94 Hz");
    const adpf_mock::Session& frame = api.sessions[api.sessions[0].tids.size() == 2 ? 0 : 1];
    check(!frame.reports.empty() && frame.reports.back() == 8 * ms,
          "adpf: frame work is the busiest thread's CPU time, not the sum");

    Run(hints, clock, now, 120, f60, {{1, 6 * ms}, {2, 8 * ms}, {3, 3 * ms}});
    check(api.creates == 2 && api.Open() == 2, "adpf: steady frames never recreate sessions");
    const int changes_at_60 = hints.TargetChanges();

    Run(hints, clock, now, 240, f30, {{1, 6 * ms}, {2, 8 * ms}, {3, 3 * ms}});
    check(hints.Target(Group::Frame) > 30 * ms && hints.Target(Group::Frame) <= kMaxTargetNs &&
              hints.Target(Group::Tick) == kTickNs,
          "adpf: 30 fps relaxes the frame target; the tick target stays");
    Run(hints, clock, now, 480, f120, {{1, 3 * ms}, {2, 4 * ms}, {3, 3 * ms}});
    check(hints.Target(Group::Frame) < 9 * ms && hints.Target(Group::Frame) >= kMinTargetNs,
          "adpf: 120 fps (native high refresh) tightens the frame target");
    const int64_t tick_report = api.sessions[api.sessions[0].tids.size() == 1 ? 0 : 1].reports.back();
    check(tick_report == 3 * ms * kTickNs / f120, "adpf: two frames per tick report the tick's whole work");
    check(hints.TargetChanges() > changes_at_60 && hints.TargetChanges() < 10,
          "adpf: target changes are few and rate limited");

    const size_t reports_before = frame.reports.size();
    now += 2'000 * ms; // loading screen or pause: no flips for two seconds
    hints.OnFlip(now);
    Run(hints, clock, now, 1, f60, {{2, 900 * ms}});
    check(api.sessions[api.sessions[0].tids.size() == 2 ? 0 : 1].reports.size() == reports_before,
          "adpf: a long gap reports nothing and resets the baselines");

    hints.SetBackground(true);
    check(api.Open() == 0 && !hints.Active(), "adpf: the background closes both sessions");
    Run(hints, clock, now, 30, f60, {{1, 6 * ms}, {2, 8 * ms}});
    check(api.creates == 2, "adpf: nothing opens in the background");
    hints.SetBackground(false);
    Run(hints, clock, now, 3, f60, {{1, 6 * ms}, {2, 8 * ms}});
    check(api.creates == 4 && api.Open() == 2, "adpf: returning to the foreground opens fresh sessions");

    hints.AddThread(Group::Frame, 4);
    clock.cpu[4] = 0;
    Run(hints, clock, now, 120, f60, {{1, 6 * ms}, {2, 8 * ms}, {4, 1 * ms}});
    check(api.set_threads == 1 && hints.ThreadCount(Group::Frame) == 3, "adpf: a late thread joins with setThreads");
    clock.cpu.erase(3);
    Run(hints, clock, now, 120, f60, {{1, 6 * ms}, {2, 8 * ms}, {4, 1 * ms}});
    check(hints.ThreadCount(Group::Frame) == 2 && api.set_threads == 2, "adpf: an exited thread leaves the session");

    api.can_set_threads = false;
    const int creates = api.creates;
    hints.RemoveThread(4);
    Run(hints, clock, now, 120, f60, {{1, 6 * ms}, {2, 8 * ms}});
    check(api.creates == creates + 1 && api.Open() == 2, "adpf: without setThreads (Android 13) the session is recreated");

    hints.AddThread(Group::Frame, 1);
    check(hints.ThreadCount(Group::Tick) == 0 && hints.ThreadCount(Group::Frame) == 2,
          "adpf: a reused tid belongs only to its latest group");
    hints.RemoveThread(Group::Frame, 1);
    hints.AddThread(Group::Tick, 1);

    hints.SetRequested(false);
    check(api.Open() == 0, "adpf: turning it off live closes the sessions");
    hints.SetRequested(true);
    Run(hints, clock, now, 3, f60, {{1, 6 * ms}, {2, 8 * ms}});
    check(api.Open() == 2, "adpf: turning it on live opens them again");

    hints.Shutdown();
    check(api.Open() == 0, "adpf: shutdown closes every session");
    check(adpf_mock::g_lines > 0 && adpf_mock::g_lines <= kMaxLoggedEvents + 1, "adpf: logging is bounded");

    hints.Configure(&api, &clock, nullptr, true, 34);
    check(hints.ThreadCount(Group::Tick) == 0 && hints.ThreadCount(Group::Frame) == 0 && hints.SessionsCreated() == 0,
          "adpf: a new run starts without the previous run's threads or sessions");

    {
        adpf_mock::Api failing;
        failing.fail_create = true;
        Controller broken;
        broken.Configure(&failing, &clock, nullptr, true, 34);
        broken.AddThread(Group::Frame, 2);
        Run(broken, clock, now, 50, f60, {{2, 8 * ms}});
        check(failing.creates == kMaxCreateFailures && !broken.HasSession(Group::Frame) && broken.Errors() == kMaxCreateFailures,
              "adpf: a failing createSession is retried a bounded number of times");
    }
    {
        adpf_mock::Api api33;
        Controller idle;
        idle.Configure(&api33, &clock, nullptr, true, 33);
        idle.AddThread(Group::Frame, 2);
        Run(idle, clock, now, 30, f60, {});
        check(api33.Open() == 1 && api33.sessions[0].reports.empty(), "adpf: a frame without work (VSync wait) reports nothing");
        for (size_t i = 0; i < kMaxThreadsPerGroup + 4; ++i) idle.AddThread(Group::Frame, 100 + static_cast<int32_t>(i));
        check(idle.ThreadCount(Group::Frame) == kMaxThreadsPerGroup, "adpf: a group holds a bounded number of threads");
    }
}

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

static void driver_ui_cases() {
    using namespace dcp::android_driver;
    const Catalog catalog = Parse(
        "selected\tcustom\tPanVK-aaaaaaaaaaaa\n"
        "bundled\t0\t\tMesa Turnip 26.3.1\t26.3.1\t34\t67\ta5f5\t\n"
        "extra\t0\t\tPanVK Faux123\t2.0.0\t29\t\t31fd\t\tpanvk-faux123\tpanvk\t1\tMali-G57\n"
        "package\tPanVK-aaaaaaaaaaaa\tPanVK Faux123\t1.1.9\tfaux123\tpanvk\t29\t0123456789abcdef\tlibvulkan_panfrost.so\t\t\t\n"
        "imported\tPanVK-aaaaaaaaaaaa\n");
    check(catalog.drivers.size() == 3 && catalog.drivers[0].Label() == "Mesa Turnip 26.3.1" &&
              catalog.drivers[1].Label() == "PanVK Faux123 2.0.0" && catalog.drivers[2].Label() == "PanVK Faux123 1.1.9",
          "ui: driver names carry their version once");
    check(catalog.drivers[1].Key() != catalog.drivers[2].Key() && catalog.Selected() == &catalog.drivers[2] &&
              catalog.imported_id == "PanVK-aaaaaaaaaaaa" && ChoiceName(catalog) == "PanVK Faux123 1.1.9",
          "ui: an imported version coexists with the bundled one");

    const Catalog automatic = Parse("selected\tauto\t\n");
    Next turnip, system_next;
    turnip.family = "turnip";
    turnip.name = "Mesa Turnip 26.3.1";
    system_next.family = "system";
    system_next.name = "System driver";
    check(PredictedDriver(automatic, turnip) == "Mesa Turnip 26.3.1" &&
              PredictedDriver(automatic, system_next) == "System Driver" && PredictedDriver(automatic, Next{}).empty() &&
              PredictedDriver(catalog, turnip).empty(),
          "ui: Automatic names the driver it is expected to load");
    Next recovery = system_next;
    recovery.recovery = true;
    check(DeviationOf(catalog, system_next) == Deviation::kCannotLoad &&
              DeviationOf(catalog, recovery) == Deviation::kRecovery &&
              DeviationOf(automatic, system_next) == Deviation::kNone &&
              DeviationOf(Parse("selected\tsystem\t\n"), system_next) == Deviation::kNone,
          "ui: a difference between chosen and loaded is told apart");

    Device mali;
    mali.mali = true;
    mali.gpu = {0x13b5, 0, "PanVK-G57 MC2"};
    check(DcpVulkanDriver::MaliModel(mali.gpu.name) == "G57", "ui: a PanVK device name still names the Mali model");
    IdentifyMali(mali, "Mali-G57 MC2");
    Device other = mali;
    IdentifyMali(other, "ANGLE");
    check(mali.gpu.name == "Mali-G57 MC2" && other.gpu.name == "Mali-G57 MC2" &&
              PhysicalGpu("Mali-G57 MC2", other) == "Mali-G57 MC2" && PhysicalGpu("", other) == "Mali-G57 MC2" &&
              PhysicalGpu("", Device{}).empty(),
          "ui: the phone GPU, not the name a Vulkan driver reports");

    namespace record = dcp::android_gpu;
    check(record::LastUsed(record::Parse("")).empty() && record::LastUsed(record::Parse("device=Mali-G57\nturnip=0\n")) == "System Driver" &&
              record::LastUsed(record::Parse("device=Adreno\nturnip=1\n")) == "Turnip (Mesa)" &&
              record::LastUsed(record::Parse("device=Mali-G57\nturnip=0\ndriver_family=panvk\ndriver_name=PanVK Faux123 2.0.0\n")) ==
                  "PanVK Faux123 2.0.0",
          "ui: the last used driver is the one the last game start loaded");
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
    check(std::string(android_gpu::ConfiguredLabel("turnip-legacy\n")) == "Turnip Legacy" &&
              std::string(android_gpu::ConfiguredLabel("custom\nid\nv2\n")) == "Imported" &&
              std::string(android_gpu::ConfiguredLabel("vendor\n")) == "System",
          "gpu record: 2.1.0 selections");

    const AndroidGpuRecord panvk = android_gpu::Parse(
        "device=Mali-G57 MC2\ndriver=panvk Mesa 26.0\nversion=Mesa 26.0\napi=1.1.0\nturnip=0\nprofile=vk11\n"
        "driver_key=custom:PanVK-0123456789ab\ndriver_source=custom\ndriver_family=panvk\ndriver_name=PanVK\n"
        "driver_request=custom\ndriver_reason=custom selected\nmissing=shaderInt64\nfallbacks=no tessellation\n");
    check(panvk.driver_family == "panvk" && panvk.profile == "vk11" && panvk.missing == "shaderInt64" &&
              android_gpu::RanOn(panvk) == "PanVK (panvk Mesa 26.0)",
          "gpu record: an imported PanVK run names the package");
    check(!android_gpu::SelectionDiffers(panvk, "custom\nPanVK-0123456789ab\nv2\n") &&
              android_gpu::SelectionDiffers(panvk, "system\n"),
          "gpu record: imported and system selections against a PanVK run");
}

// A bundled driver as its descriptor in android/drivers declares it (the values DriverPackage.Pin hands the policy).
static DcpVulkanDriver::Package bundled_descriptor(const char* file) {
    std::ifstream in(std::string(DCP_SOURCE_DIR) + "/android/drivers/" + file, std::ios::binary);
    DcpVulkanDriver::Package package;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream fields(line);
        std::string key, value;
        if (!(fields >> key) || key[0] == '#') continue;
        std::getline(fields >> std::ws, value);
        if (key == "id") package.id = value;
        else if (key == "name") package.name = value;
        else if (key == "family") package.family = DcpVulkanDriver::ParseFamily(value);
        else if (key == "min-api") package.min_api = std::stoi(value);
        else if (key == "page-size") package.page_size = std::stoul(value);
        else if (key == "generations") {
            for (const char c : value) {
                if (c != ' ') package.generations += c;
            }
        }
    }
    package.ready = !package.id.empty();
    return package;
}

// DCP-CGJH5E: Retroid Pocket 6 (QCS8550, Adreno 740 chip id 0x43050a01, KGSL, Android 13, 4 KiB pages). 2.0.0 had only
// the API 34 Turnip and fell back to the system driver; Automatic now loads Mesa Turnip Legacy.
static void retroid_pocket6_cases() {
    using namespace DcpVulkanDriver;
    Facts rp6;
    rp6.kgsl_device = true;
    rp6.chip_id = 0x43050a01;
    rp6.api_level = 33;
    rp6.page_size = 4096;
    rp6.hooks_ready = true;
    rp6.bundled = bundled_descriptor("turnip.txt");
    rp6.legacy = bundled_descriptor("turnip-legacy.txt");
    check(rp6.bundled.id == "turnip" && rp6.bundled.min_api == 34 && rp6.legacy.id == "turnip-legacy" &&
              rp6.legacy.min_api == 29 && rp6.legacy.generations == "67" && rp6.legacy.page_size == 16384,
          "rp6: the bundled descriptors are read");
    check(ChipGeneration(rp6.chip_id) == 7 && ModelFit(rp6.legacy, rp6).fit == Fit::Declared &&
              Incompatibility(rp6.legacy, rp6).empty(),
          "rp6: Adreno 740 (0x43050a01) is a declared GPU of Turnip Legacy");
    check(Incompatibility(rp6.bundled, rp6).find("needs Android API 34; this device has API 33") != std::string::npos,
          "rp6: Turnip (Mesa) is unavailable below its minimum API");
    const Choice automatic = Choose(Request::Auto, rp6);
    check(automatic.source == Source::Legacy && automatic.family == Family::Turnip && !automatic.recovery &&
              automatic.reason.find("Turnip Legacy (Mesa)") != std::string::npos &&
              automatic.reason.find("API 34") != std::string::npos,
          "rp6: Automatic loads Turnip Legacy (Mesa) and says why Turnip (Mesa) was skipped");
    check(DriverKey(automatic.source, rp6) == "legacy:turnip-legacy", "rp6: the recovery record names Turnip Legacy");
    check(Choose(Request::Turnip, rp6).refused, "rp6: Turnip (Mesa) chosen by hand is refused, not loaded");
    check(Choose(Request::System, rp6).source == Source::System && !Choose(Request::System, rp6).refused,
          "rp6: the system driver chosen by hand is kept");

    Facts no_legacy = rp6;
    no_legacy.legacy = {};
    const Choice system = Choose(Request::Auto, no_legacy);
    check(!system.Custom() && !system.refused && system.reason.find("API 34") != std::string::npos,
          "rp6: without Turnip Legacy, Automatic is the system driver (2.0.0)");
    Facts no_hooks = rp6;
    no_hooks.hooks_ready = false;
    check(!Choose(Request::Auto, no_hooks).Custom(), "rp6: without the libadrenotools hooks, the system driver");
    Facts big_pages = rp6;
    big_pages.page_size = 65536;
    check(!Choose(Request::Auto, big_pages).Custom(), "rp6: a page size Turnip Legacy cannot load on is not loaded");

    // A fatal stop before the first frame blocks the package (DriverHealth); the next start must not loop on it.
    Facts failed = rp6;
    failed.blocked = "legacy:turnip-legacy\n";
    const Choice after = Choose(Request::Auto, failed);
    check(!after.Custom() && after.reason.find("failed at an earlier start") != std::string::npos,
          "rp6: after Turnip Legacy failed, Automatic uses the system driver");
    const Choice kept = Choose(Request::TurnipLegacy, failed);
    check(kept.recovery && !kept.Custom() && !kept.refused, "rp6: Turnip Legacy chosen by hand recovers to the system driver");

    Facts android14 = rp6;
    android14.api_level = 34;
    check(Choose(Request::Auto, android14).source == Source::Bundled, "rp6: on API 34 Automatic keeps Turnip (Mesa)");
}

// DCP-PGWAAY: AYN Odin3 Portal (Snapdragon 8 Elite, Adreno 830 chip id 0x44050000, KGSL, Android 15). Mesa Turnip and
// Turnip Legacy are not enabled for Adreno 8xx, so Automatic keeps the system driver; Turnip Faux123 declares 8xx and
// is a choice by hand only.
static void odin3_portal_cases() {
    using namespace DcpVulkanDriver;
    Facts odin;
    odin.kgsl_device = true;
    odin.chip_id = 0x44050000;
    odin.api_level = 35;
    odin.page_size = 4096;
    odin.hooks_ready = true;
    odin.bundled = bundled_descriptor("turnip.txt");
    odin.legacy = bundled_descriptor("turnip-legacy.txt");
    odin.extra = bundled_descriptor("turnip-faux123.txt");
    check(odin.extra.id == "turnip-faux123" && odin.extra.family == Family::Turnip && odin.extra.min_api == 30 &&
              odin.extra.generations == "678" && odin.extra.page_size == 16384,
          "odin3: the Turnip Faux123 descriptor is read");
    check(ChipGeneration(odin.chip_id) == 8, "odin3: chip id 0x44050000 is Adreno 8xx");
    check(ModelFit(odin.extra, odin).fit == Fit::Declared && Incompatibility(odin.extra, odin).empty(),
          "odin3: Adreno 830 is a declared GPU of Turnip Faux123 on API 35");
    check(ModelFit(odin.bundled, odin).fit == Fit::Incompatible &&
              Incompatibility(odin.bundled, odin).find("not enabled for this Adreno GPU (chip id 0x44050000)") !=
                  std::string::npos &&
              ModelFit(odin.legacy, odin).fit == Fit::Incompatible,
          "odin3: Mesa Turnip and Turnip Legacy are not enabled for Adreno 8xx");

    const Choice automatic = Choose(Request::Auto, odin);
    check(!automatic.Custom() && !automatic.refused && automatic.reason.find("system driver") == 0 &&
              automatic.reason.find("0x44050000") != std::string::npos,
          "odin3: Automatic keeps the system driver and says why Turnip was skipped");
    check(DriverKey(automatic.source, odin) == "system", "odin3: the recovery record names the system driver");

    const Choice faux = Choose(Request::Extra, odin);
    check(faux.source == Source::Extra && faux.family == Family::Turnip && !faux.refused && !faux.recovery &&
              faux.reason.find("Turnip Faux123") != std::string::npos,
          "odin3: Turnip Faux123 chosen by hand is loaded");
    check(DriverKey(faux.source, odin) == "extra:turnip-faux123", "odin3: Faux123 has its own recovery key");
    check(Choose(Request::Turnip, odin).refused && Choose(Request::TurnipLegacy, odin).refused,
          "odin3: Mesa Turnip chosen by hand is refused, not loaded");
    const Choice system = Choose(Request::System, odin);
    check(system.source == Source::System && !system.refused, "odin3: the system driver stays an explicit choice");

    check(LoadedDriverError(Family::Turnip, true, 1, kTurnipDriverId, true).empty(),
          "odin3: a Turnip answer with the package mapped is accepted");
    check(LoadedDriverError(Family::Turnip, true, 1, kQualcommDriverId, true).find("another driver answered") !=
              std::string::npos,
          "odin3: the Qualcomm driver answering for Faux123 is reported as a failed load");

    Facts failed = odin;
    failed.blocked = "extra:turnip-faux123\n";
    const Choice after = Choose(Request::Extra, failed);
    check(after.recovery && !after.Custom() && !after.refused,
          "odin3: after Faux123 failed, the hand choice recovers to the system driver");

    Facts no_extra = odin;
    no_extra.extra = {};
    check(Choose(Request::Extra, no_extra).refused, "odin3: without the Faux123 package the hand choice is refused");
    Facts old_api = odin;
    old_api.api_level = 29;
    check(Incompatibility(odin.extra, old_api).find("needs Android API 30") != std::string::npos,
          "odin3: Faux123 is refused below its minimum API");
}

// A bundled driver exactly as VulkanDriverStore.fields hands its descriptor to the native policy.
static DcpVulkanDriver::Package production_package(const char* file) {
    std::ifstream in(std::string(DCP_SOURCE_DIR) + "/android/drivers/" + file, std::ios::binary);
    DcpVulkanDriver::Package package;
    std::string line, name, version;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream fields(line);
        std::string key, value;
        if (!(fields >> key) || key[0] == '#') continue;
        std::getline(fields >> std::ws, value);
        if (key == "id") package.id = value;
        else if (key == "name") name = value;
        else if (key == "version") package.version = value;
        else if (key == "family") package.family = DcpVulkanDriver::ParseFamily(value);
        else if (key == "min-api") package.min_api = std::stoi(value);
        else if (key == "page-size") package.page_size = std::stoul(value);
        else if (key == "library-sha256") package.library_sha256 = value;
        else if (key == "models") package.models = value;
        else if (key == "memory-modes") package.memory_modes = value;
        else if (key == "sysmem-gpus") package.sysmem_gpus = value;
        else if (key == "experimental-gpus") package.experimental_gpus = value;
        else if (key == "auto-gpus") package.auto_gpus = value;
        else if (key == "generations") {
            for (const char c : value) {
                if (c != ' ') package.generations += c;
            }
        }
    }
    package.name = name + " " + package.version;
    package.ready = !package.id.empty();
    return package;
}

namespace {

struct FakeEnvironment final : DcpVulkanDriver::Environment {
    std::map<std::string, std::string> vars;
    std::map<std::string, std::string> properties;
    std::vector<std::string> events;
    bool refuse_set = false;

    std::optional<std::string> Get(const char* name) override {
        const auto found = vars.find(name);
        if (found == vars.end()) return std::nullopt;
        return found->second;
    }
    bool Set(const char* name, const std::string& value) override {
        if (refuse_set) return false;
        vars[name] = value;
        events.push_back(std::string("set ") + name + "=" + value);
        return true;
    }
    void Unset(const char* name) override {
        vars.erase(name);
        events.push_back(std::string("unset ") + name);
    }
    std::string Property(const char* name) override {
        const auto found = properties.find(name);
        return found == properties.end() ? std::string() : found->second;
    }
};

struct LoadTrace {
    std::string at_open;
    std::string at_verify;
    bool announced = false;
    bool announced_applied = false;
    std::vector<std::string> steps;
};

static DcpVulkanDriver::LoadOutcome<void*> traced_load(FakeEnvironment& env, const std::string& mode, LoadTrace& trace,
                                                       bool opens, const std::string& verdict) {
    static int library;
    const auto announce = [&](const DcpVulkanDriver::TurnipDebugFlags& flags) {
        trace.announced = true;
        trace.announced_applied = flags.Applied();
        trace.steps.push_back("announce");
    };
    const auto open = [&](std::string& error) -> void* {
        trace.steps.push_back("open");
        trace.at_open = env.vars.count("TU_DEBUG") ? env.vars["TU_DEBUG"] : "<unset>";
        if (!opens) error = "libadrenotools could not load the library";
        return opens ? &library : nullptr;
    };
    const auto verify = [&](void*) {
        trace.steps.push_back("verify");
        trace.at_verify = env.vars.count("TU_DEBUG") ? env.vars["TU_DEBUG"] : "<unset>";
        return verdict;
    };
    return DcpVulkanDriver::LoadWithMemoryMode<void*>(env, mode, announce, open, verify);
}

} // namespace

// Issue #84: Adreno 830 (Galaxy Z Fold 7, POCO F7 Ultra, AYN Odin 3) draws solid triangles over translucent layers on
// the Qualcomm driver. Automatic loads Stable Turnip v2 in SYSMEM there and nowhere else; the production descriptors
// and the production policy decide.
static void adreno830_auto_turnip_cases() {
    using namespace DcpVulkanDriver;
    const Package stable = production_package("turnip-stable-v2.txt");
    const Package turnip = production_package("turnip.txt");
    const Package legacy = production_package("turnip-legacy.txt");
    check(stable.id == "turnip-stable-v2" && stable.version == "26.2.3" && stable.name == "Stable Turnip v2 26.2.3" &&
              stable.family == Family::Turnip && stable.min_api == 34 && stable.page_size == 16384 &&
              stable.generations == "678" && stable.memory_modes == "sysmem gmem" && stable.auto_gpus == "830" &&
              DeclaresModel(stable.sysmem_gpus, "830") && !DeclaresModel(stable.experimental_gpus, "830") &&
              stable.library_sha256 == "c2dc3ff00a1016bfc96e1513a7b0e21b92ea79d33fc8076b34e5fa70b0af8e9e",
          "issue84: the Stable Turnip v2 descriptor carries Mesa 26.2.3, API 34, SYSMEM and auto-gpus 830 only");
    for (const char* file : {"turnip.txt", "turnip-legacy.txt", "turnip-faux123.txt", "panvk-faux123.txt",
                             "panvk-jimvulkan.txt", "panvk-kbase.txt"}) {
        check(production_package(file).auto_gpus.empty(), "issue84: no other bundled driver is loaded by Automatic on a GPU model");
    }

    const auto phone = [&](std::uint32_t chip, int api) {
        Facts facts;
        facts.kgsl_device = true;
        facts.chip_id = chip;
        facts.api_level = api;
        facts.page_size = 4096;
        facts.hooks_ready = true;
        facts.bundled = turnip;
        facts.legacy = legacy;
        facts.extra = stable;
        return facts;
    };

    // Adreno 830 under Automatic on Android 14, 15, 16 and 17 (API 34 to 37), with no history and a 4 or 16 KiB page.
    for (const int api : {34, 35, 36, 37}) {
        for (const std::size_t page : {std::size_t(4096), std::size_t(16384)}) {
            Facts facts = phone(0x44050001, api);
            facts.page_size = page;
            const Choice choice = Choose(Request::Auto, facts);
            check(choice.source == Source::Extra && choice.family == Family::Turnip && !choice.recovery && !choice.refused &&
                      choice.reason.find("Stable Turnip v2 26.2.3") != std::string::npos &&
                      choice.reason.find("Adreno 830") != std::string::npos,
                  "issue84: Automatic loads Stable Turnip v2 on Adreno 830 and says why");
            const MemoryPlan plan = PlanMemory(Request::Auto, choice, facts);
            check(plan.mode == "sysmem" && plan.why.find("Adreno 830 needs SYSMEM") != std::string::npos,
                  "issue84: Automatic asks the driver for SYSMEM on Adreno 830");
            check(DriverKey(choice.source, facts) == "extra:turnip-stable-v2", "issue84: its recovery key is its own");
        }
    }
    for (const std::uint32_t chip : {0x44050000u, 0x44050001u, 0x44050002u}) {
        check(Choose(Request::Auto, phone(chip, 35)).source == Source::Extra, "issue84: every 0x440500xx chip id is Adreno 830");
    }
    for (const int api : {33, 31, 30, 29}) {
        const Choice choice = Choose(Request::Auto, phone(0x44050001, api));
        check(!choice.Custom() && choice.reason.find("API 34") != std::string::npos,
              "issue84: below Android 14 Automatic keeps the system driver and names the API");
    }

    // The GPU is read from the chip id; the Vulkan name of an earlier start only stands in when the kernel gave none.
    Facts by_name = phone(0, 35);
    by_name.gpu = {kQualcommVendorId, 0x44050001, "Adreno (TM) 830"};
    check(ResolveAdrenoModel(by_name) == 830 && Choose(Request::Auto, by_name).source == Source::Extra,
          "issue84: without a chip id the stored Vulkan name \"Adreno (TM) 830\" identifies the GPU");
    by_name.gpu.name = "Turnip Adreno (TM) 830";
    check(ResolveAdrenoModel(by_name) == 830, "issue84: the name a Turnip start stored identifies it too");
    by_name.gpu.name = "Adreno830";
    check(ResolveAdrenoModel(by_name) == 830, "issue84: the sysfs spelling Adreno830 identifies it");
    for (const char* name : {"Adreno (TM) 840", "Adreno (TM) 8300", "Adreno (TM) 83", "Adreno (TM) 830L", "XAdreno 830",
                             "Mali-G830", "Adreno (TM) 1830", "Adreno", "", "Qualcomm 830", "Adreno (TM) 899"}) {
        Facts other = by_name;
        other.gpu.name = name;
        check(ResolveAdrenoModel(other) != 830 && !Choose(Request::Auto, other).Custom(),
              "issue84: a name that is not exactly Adreno 830 never selects the driver");
    }
    Facts arm = by_name;
    arm.gpu = {kArmVendorId, 0x44050001, "Adreno (TM) 830"};
    Facts no_kgsl = by_name;
    no_kgsl.kgsl_device = false;
    Facts conflict = phone(0x44050a31, 35);
    conflict.gpu = {kQualcommVendorId, 0x44050001, "Adreno (TM) 830"};
    check(ResolveAdrenoModel(arm) == 0 && ResolveAdrenoModel(no_kgsl) == 0 && ResolveAdrenoModel(conflict) == 840 &&
              !Choose(Request::Auto, conflict).Custom(),
          "issue84: the name needs a Qualcomm vendor id and a KGSL device, and the chip id wins over it");
    Facts unknown = phone(0, 35);
    const Choice unidentified = Choose(Request::Auto, unknown);
    check(!unidentified.Custom() && unidentified.reason.find("not identified") != std::string::npos,
          "issue84: an unidentified GPU keeps the system driver");

    // The player's choice is never replaced.
    const Facts f830 = phone(0x44050001, 35);
    const Choice system = Choose(Request::System, f830);
    check(system.source == Source::System && !system.refused && PlanMemory(Request::System, system, f830).mode.empty(),
          "issue84: System Driver chosen by hand stays the system driver, without TU_DEBUG");
    const Choice manual = Choose(Request::Extra, f830);
    check(manual.source == Source::Extra && !manual.recovery && PlanMemory(Request::Extra, manual, f830).mode == "sysmem",
          "issue84: Stable Turnip v2 chosen by hand stays available and starts in SYSMEM");
    check(Choose(Request::Turnip, f830).refused && Choose(Request::TurnipLegacy, f830).refused,
          "issue84: the other Turnips chosen by hand are still refused on Adreno 830");
    Facts imported = f830;
    imported.custom = driver_package("mine-0123456789ab", Family::Turnip, 0);
    imported.custom_present = true;
    check(Choose(Request::Custom, imported).source == Source::Custom && Choose(Request::Auto, imported).source == Source::Extra,
          "issue84: an imported driver stays selectable and Automatic never loads it");

    // GMEM cannot be requested on Adreno 830 with this driver, from Automatic or by hand.
    Facts gmem = f830;
    gmem.memory_mode = "gmem";
    const Choice auto_gmem = Choose(Request::Auto, gmem);
    check(auto_gmem.source == Source::Extra && PlanMemory(Request::Auto, auto_gmem, gmem).mode == "sysmem",
          "issue84: a stored GMEM request does not reach Automatic on Adreno 830");
    const Choice hand_gmem = Choose(Request::Extra, gmem);
    const MemoryPlan refused = PlanMemory(Request::Extra, hand_gmem, gmem);
    check(refused.mode == "sysmem" && refused.why.find("GMEM is not supported on Adreno 830") != std::string::npos,
          "issue84: GMEM asked by hand on Adreno 830 is turned into SYSMEM");
    gmem.memory_mode = "sysmem";
    check(PlanMemory(Request::Extra, Choose(Request::Extra, gmem), gmem).mode == "sysmem", "issue84: SYSMEM asked by hand is SYSMEM");

    // Missing, invalid or failed drivers fall back safely, and a failed one is not tried again by itself.
    Facts missing = f830;
    missing.extra.ready = false;
    missing.extra.error = "this build does not carry stable-turnip-V2.zip";
    const Choice absent = Choose(Request::Auto, missing);
    check(!absent.Custom() && absent.reason.find("does not carry stable-turnip-V2.zip") != std::string::npos,
          "issue84: a driver the build does not carry keeps the system driver and says why");
    Facts invalid = f830;
    invalid.extra.ready = false;
    invalid.extra.error = "driver package Stable Turnip v2 26.2.3: " + CheckElf(reinterpret_cast<const unsigned char*>("PK\3\4"), 4);
    check(!Choose(Request::Auto, invalid).Custom() && invalid.extra.error.find("not an ELF file") != std::string::npos,
          "issue84: a library that is not an ELF file is not loaded");
    Facts no_hooks = f830;
    no_hooks.hooks_ready = false;
    no_hooks.hooks_error = "libadrenotools hook libhook_impl.so: No such file or directory";
    check(!Choose(Request::Auto, no_hooks).Custom() &&
              Choose(Request::Auto, no_hooks).reason.find("libhook_impl.so") != std::string::npos,
          "issue84: without the libadrenotools hooks Automatic keeps the system driver");
    check(LoadedDriverError(Family::Turnip, true, 1, kQualcommDriverId, true).find("another driver answered") != std::string::npos &&
              !LoadedDriverError(Family::Turnip, true, 1, kTurnipDriverId, false).empty() &&
              !LoadedDriverError(Family::Turnip, false, 0, 0, true).empty() &&
              LoadedDriverError(Family::Turnip, true, 1, kTurnipDriverId, true).empty(),
          "issue84: a load that the Qualcomm driver answered, or that is not mapped, or finds no device, fails");
    Facts crashed = f830;
    crashed.blocked = "extra:turnip-stable-v2\n";
    const Choice recovered = Choose(Request::Auto, crashed);
    check(!recovered.Custom() && !recovered.recovery && recovered.reason.find("failed at an earlier start") != std::string::npos &&
              PlanMemory(Request::Auto, recovered, crashed).mode.empty(),
          "issue84: after a failed start Automatic uses the system driver, without TU_DEBUG");
    for (int start = 0; start < 3; ++start) {
        check(!Choose(Request::Auto, crashed).Custom() && PlanMemory(Request::Auto, Choose(Request::Auto, crashed), crashed).mode.empty(),
              "issue84: the failed driver is not retried by itself on any later start");
    }
    const Choice hand_recovery = Choose(Request::Extra, crashed);
    check(hand_recovery.recovery && !hand_recovery.Custom() && PlanMemory(Request::Extra, hand_recovery, crashed).mode.empty(),
          "issue84: the same driver chosen by hand recovers to the system driver, without TU_DEBUG");
    crashed.blocked.clear();
    check(Choose(Request::Auto, crashed).source == Source::Extra, "issue84: the player's retry makes Automatic use it again");
    crashed.blocked = "bundled:turnip\nlegacy:turnip-legacy\n";
    check(Choose(Request::Auto, crashed).source == Source::Extra,
          "issue84: other drivers' failures do not affect it");

    // Every other GPU keeps what it had, even if the Java side wrongly offered the driver.
    struct Other {
        std::uint32_t chip;
        Source expected;
        const char* what;
    };
    for (const Other& other : {Other{0x06030500, Source::Bundled, "Adreno 642L"}, Other{0x43050a01, Source::Bundled, "Adreno 740"},
                               Other{0x07010000, Source::Bundled, "Adreno 710"}, Other{0x44010000, Source::System, "Adreno 810"},
                               Other{0x44010200, Source::System, "Adreno 812"}, Other{0x44030000, Source::System, "Adreno 825"},
                               Other{0x44030a00, Source::System, "Adreno 829"}, Other{0x44050a00, Source::System, "Adreno 840"},
                               Other{0x44060000, Source::System, "unknown Adreno 8xx"}}) {
        Facts quiet = phone(other.chip, 35);
        quiet.extra = {};
        Facts offered = phone(other.chip, 35);
        check(Choose(Request::Auto, quiet).source == other.expected && Choose(Request::Auto, offered).source == other.expected,
              other.what);
        check(PlanMemory(Request::Auto, Choose(Request::Auto, offered), offered).mode.empty(),
              "issue84: no TU_DEBUG is requested for another Adreno under Automatic");
    }
    Facts mali = phone(0, 35);
    mali.kgsl_device = false;
    mali.mali_device = true;
    mali.gpu = {kArmVendorId, 0x90930010, "Mali-G57 MC2"};
    check(!Choose(Request::Auto, mali).Custom() && Choose(Request::Extra, mali).refused,
          "issue84: Mali never gets Stable Turnip v2");
    Facts panvk = mali;
    panvk.extra = production_package("panvk-faux123.txt");
    panvk.recommendation = "realme RMX3630 with Android 14";
    panvk.page_size = 4096;
    check(Choose(Request::Auto, panvk).source == Source::Extra && Choose(Request::Auto, panvk).family == Family::PanVK &&
              PlanMemory(Request::Auto, Choose(Request::Auto, panvk), panvk).mode.empty(),
          "issue84: the PanVK Faux123 recommendation is unchanged and never gets TU_DEBUG");

    // The launcher tells the player which driver and memory mode Automatic loads next, and why it fell back.
    using dcp::android_driver::AutoUses;
    using dcp::android_driver::ParseNext;
    using dcp::android_driver::PredictedMemory;
    const dcp::android_driver::Catalog catalog = dcp::android_driver::Parse(
        "selected\tauto\t\n"
        "extra\t1\tst-1\tStable Turnip v2 26.2.3\t26.2.3\t34\t678\tsha\t\tturnip-stable-v2\tturnip\t1\tAdreno\t\t16384\n"
        "traits\tturnip-stable-v2\tsysmem gmem\t710 720 722 830\t710 720 722 812\t830\twhitebelyash\n");
    const dcp::android_driver::Entry& entry = catalog.drivers[0];
    const dcp::android_driver::Next next = ParseNext(
        "driver_key=extra:st-1\ndriver_source=extra\ndriver_family=turnip\ndriver_name=Stable Turnip v2 26.2.3\n"
        "driver_request=auto\ndriver_reason=Auto: bundled package Stable Turnip v2 26.2.3 (recommended for this device: "
        "Adreno 830)\ndriver_memory_mode=sysmem\n");
    check(AutoUses(catalog, next, entry) && std::string(PredictedMemory(catalog, next)) == "SYSMEM (System Memory)" &&
              dcp::android_driver::PredictedDriver(catalog, next) == "Stable Turnip v2 26.2.3" &&
              next.reason.find("Adreno 830") != std::string::npos,
          "issue84: the launcher names the driver, the memory mode and the reason Automatic loads next");
    dcp::android_driver::Device launcher_device;
    launcher_device.api_level = 35;
    launcher_device.kgsl = true;
    launcher_device.gpu = {kQualcommVendorId, 0x44050001, "Adreno (TM) 830"};
    check(dcp::android_driver::NamesGpu(entry.suggest_gpus, launcher_device) &&
              dcp::android_driver::Suggested(entry, launcher_device),
          "issue84: the launcher identifies the GPU by the stored Vulkan name when the chip id is unknown");
    const dcp::android_driver::Next recovery = ParseNext(
        "driver_key=system\ndriver_source=system\ndriver_family=system\ndriver_name=System driver\ndriver_request=auto\n"
        "driver_reason=system driver (recommended driver not used: Stable Turnip v2 26.2.3 failed at an earlier start)\n");
    check(!AutoUses(catalog, recovery, entry) && std::string(PredictedMemory(catalog, recovery)).empty() &&
              dcp::android_driver::PredictedDriver(catalog, recovery) == "System Driver",
          "issue84: after a failed start the launcher shows the system driver and no memory mode");
    dcp::android_driver::Catalog by_hand = catalog;
    by_hand.request = "extra";
    by_hand.selected_id = "turnip-stable-v2";
    check(!AutoUses(by_hand, next, entry) && std::string(PredictedMemory(by_hand, next)).empty(),
          "issue84: a driver chosen by hand is not described as Automatic's");
}

// The rendering mode is in TU_DEBUG before the driver library opens, survives only a package that answered, and leaves
// every other flag alone.
static void turnip_load_order_cases() {
    FakeEnvironment clean;
    LoadTrace trace;
    auto loaded = traced_load(clean, "sysmem", trace, true, "");
    check(loaded.gipa && loaded.error.empty() && trace.steps == std::vector<std::string>{"announce", "open", "verify"} &&
              trace.at_open == "sysmem" && trace.at_verify == "sysmem" && clean.vars["TU_DEBUG"] == "sysmem" &&
              trace.announced_applied,
          "load order: TU_DEBUG=sysmem is set before the library opens and kept after the package answered");

    FakeEnvironment flags;
    flags.vars["TU_DEBUG"] = "startup,nir,gmem";
    LoadTrace kept;
    loaded = traced_load(flags, "sysmem", kept, true, "");
    check(loaded.gipa && kept.at_open == "startup,nir,sysmem" && flags.vars["TU_DEBUG"] == "startup,nir,sysmem",
          "load order: other TU_DEBUG flags stay and GMEM is replaced by SYSMEM");

    FakeEnvironment property;
    property.properties["debug.mesa.tu.debug"] = "noubwc";
    LoadTrace from_property;
    loaded = traced_load(property, "sysmem", from_property, true, "");
    check(loaded.gipa && from_property.at_open == "noubwc,sysmem",
          "load order: the system property Turnip falls back to is merged, not lost");

    FakeEnvironment opens_not;
    LoadTrace failed_open;
    loaded = traced_load(opens_not, "sysmem", failed_open, false, "");
    check(!loaded.gipa && loaded.error.find("could not load") != std::string::npos && failed_open.at_open == "sysmem" &&
              failed_open.steps == std::vector<std::string>{"announce", "open"} && !opens_not.vars.count("TU_DEBUG"),
          "load order: a library that does not open leaves no TU_DEBUG behind");

    FakeEnvironment restored;
    restored.vars["TU_DEBUG"] = "startup,gmem";
    LoadTrace wrong_driver;
    loaded = traced_load(restored, "sysmem", wrong_driver, true, "another driver answered (driver id 8, expected 18)");
    check(!loaded.gipa && loaded.error.find("another driver answered") != std::string::npos &&
              wrong_driver.at_verify == "startup,sysmem" && restored.vars["TU_DEBUG"] == "startup,gmem",
          "load order: a package the Qualcomm driver answered for restores the player's TU_DEBUG");

    FakeEnvironment empty_value;
    empty_value.vars["TU_DEBUG"] = "";
    LoadTrace empty_trace;
    loaded = traced_load(empty_value, "sysmem", empty_trace, true, "no Vulkan device");
    check(!loaded.gipa && empty_value.vars.count("TU_DEBUG") && empty_value.vars["TU_DEBUG"].empty(),
          "load order: a variable that was set to nothing is set to nothing again, not removed");

    FakeEnvironment system_after;
    LoadTrace fallback;
    loaded = traced_load(system_after, "sysmem", fallback, true, "vkCreateInstance failed on the loaded driver");
    check(!loaded.gipa && !system_after.vars.count("TU_DEBUG") && system_after.events.back() == "unset TU_DEBUG",
          "load order: the system driver that follows a failed package never sees TU_DEBUG");

    FakeEnvironment untouched;
    untouched.vars["TU_DEBUG"] = "startup";
    LoadTrace no_mode;
    loaded = traced_load(untouched, "", no_mode, true, "");
    check(loaded.gipa && untouched.events.empty() && untouched.vars["TU_DEBUG"] == "startup" && no_mode.at_open == "startup",
          "load order: without a rendering mode the environment is not touched");

    FakeEnvironment refused;
    refused.refuse_set = true;
    LoadTrace refused_trace;
    loaded = traced_load(refused, "sysmem", refused_trace, true, "");
    check(loaded.gipa && refused_trace.announced && !refused_trace.announced_applied && refused.events.empty(),
          "load order: a TU_DEBUG that could not be set is reported to the log, and nothing is undone that was not done");
}

// Automatic over the game's own surface (game_surface.cpp): the same source in every package, with the video core or without.
static void screen_aspect_cases() {
    const auto shape = [](const char* key) { return dcp_aspect_index(key); };
    const auto elapsed = [](const std::function<void()>& work) {
        const auto started = std::chrono::steady_clock::now();
        work();
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    };
    constexpr int kLong = 20000;
    const volatile int going = 0;
    DcpAndroidGameSettings manual{}, automatic{};
    automatic.aspect_auto = 1;
    int missing = -1;

    ANativeWindow unused{2560, 1600};
    check(dcp_game_surface_set(&unused) == 0, "screen aspect: a surface is published");
    for (int i = 0; i < DCP_ASPECT_COUNT; ++i) {
        manual.aspect_ratio = i;
        check(dcp_android_aspect(&manual, kLong, &going, &missing) == i && missing == 0, "screen aspect: a chosen shape is kept");
    }
    check(unused.measured == 0, "screen aspect: a chosen shape never asks the surface");
    check(dcp_game_surface_set(nullptr) == 0 && unused.references == 0, "screen aspect: the surface is released");
    manual.aspect_ratio = shape("16:10");
    check(elapsed([&] { dcp_android_aspect(&manual, kLong, &going, &missing); }) < 5000 && missing == 0,
          "screen aspect: a chosen shape does not wait without a surface");

    const struct { int width, height; const char* key; } screens[] = {
        {1920, 1080, "16:9"}, {1080, 1920, "16:9"}, {1920, 1200, "16:10"}, {1200, 1920, "16:10"}, {2048, 1536, "4:3"}, {0, 0, "16:9"},
    };
    for (const auto& screen : screens) {
        ANativeWindow window{screen.width, screen.height};
        dcp_game_surface_set(&window);
        const int got = dcp_android_aspect(&automatic, kLong, &going, &missing);
        check(got == shape(screen.key) && missing == 0 && window.measured > 0, "screen aspect: Automatic takes the surface's shape");
        dcp_game_surface_set(nullptr);
    }

    check(dcp_android_aspect(&automatic, 60, &going, &missing) == 0 && missing == 1, "screen aspect: no surface in time is 16:9");
    const volatile int cancelled = 1;
    check(elapsed([&] { missing = dcp_android_aspect(&automatic, kLong, &cancelled, &missing) == 0 && missing == 1; }) < 5000 && missing == 1,
          "screen aspect: a cancelled boot stops waiting");
    ANativeWindow late{1280, 800};
    std::thread activity([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        dcp_game_surface_set(&late);
    });
    const int waited = dcp_android_aspect(&automatic, kLong, &going, &missing);
    activity.join();
    check(waited == shape("16:10") && missing == 0, "screen aspect: a surface that arrives while waiting is used");
    dcp_game_surface_set(nullptr);
}

int main() {
    background_cases();
    adpf_cases();
    gpu_record_cases();
    touch_gesture_cases();
    trophy_sound_cases();
    driver_cases();
    driver_recommendation_cases();
    driver_catalog_cases();
    driver_ui_cases();
    driver_fit_cases();
    driver_memory_cases();
    driver_state_cases();
    driver_cache_cases();
    retroid_pocket6_cases();
    odin3_portal_cases();
    adreno830_auto_turnip_cases();
    turnip_load_order_cases();
    pad_cases();
    virtual_pad_cases();
    surface_cases();
    screen_aspect_cases();
    arena_cases();
    wait_cases();
    if (g_failures) {
        std::printf("FAIL  %d Android host model check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("PASS  Android host model tests\n");
    return 0;
}
