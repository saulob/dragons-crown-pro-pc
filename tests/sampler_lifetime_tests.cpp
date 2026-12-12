// DCP-B6DQLU: sampler lifetime against the GPU. The texture cache collected samplers on LRU age alone (16 submissions)
// and destroyed them at once, while a submission the GPU had not finished could still read them. The collection
// (video_core/texture_cache/sampler_gc.h) now keeps in-flight samplers and destroys the others through a deferred
// operation. Production helper with stand-in samplers: no Vulkan device.
#include <algorithm>
#include <cstdio>
#include <deque>
#include <fstream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "common/lru_cache.h"
#include "video_core/texture_cache/sampler_gc.h"

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        ++g_checks;                                                                                \
        if (!(condition)) {                                                                        \
            ++g_failures;                                                                          \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                       \
        }                                                                                          \
    } while (0)

// Each draw that binds a sampler stamps it with the tick being recorded; destroying it before the GPU has completed
// that tick is the use-after-free vkDestroySampler forbids.
struct StandInSampler {
    size_t* destroyed_in_flight;
    size_t* destructions;
    const u64* gpu_done;
    u64 last_use;

    StandInSampler(size_t* in_flight, size_t* count, const u64* done, u64 tick)
        : destroyed_in_flight{in_flight}, destructions{count}, gpu_done{done}, last_use{tick} {}
    StandInSampler(const StandInSampler&) = delete;
    StandInSampler& operator=(const StandInSampler&) = delete;

    ~StandInSampler() {
        ++*destructions;
        *destroyed_in_flight += last_use > *gpu_done;
    }
};

struct SamplerCache {
    Common::LeastRecentlyUsedCache<u64, u64> lru;
    std::vector<std::shared_ptr<StandInSampler>> live;
    std::vector<size_t> lru_ids;
    std::deque<std::pair<u64, std::shared_ptr<StandInSampler>>> deferred;
    VideoCore::RetiredSamplers retired;
    u64 gpu_done = 0;
    u64 current_tick = 1;
    size_t destroyed_in_flight = 0;
    size_t destructions = 0;
    size_t created = 0;
    size_t live_count = 0;
    size_t waits = 0;

    // Every sampler object that exists on the device: the cache's and the ones awaiting their deferred destruction.
    size_t Allocated() const {
        return live_count + deferred.size();
    }

    u32 Create(u64 gc_tick) {
        const u32 id = static_cast<u32>(live.size());
        live.push_back(std::make_shared<StandInSampler>(&destroyed_in_flight, &destructions, &gpu_done, current_tick));
        lru_ids.push_back(lru.Insert(id, gc_tick));
        ++created;
        ++live_count;
        return id;
    }

    void Use(u32 id, u64 gc_tick) {
        live[id]->last_use = current_tick;
        lru.Touch(lru_ids[id], gc_tick);
    }

    // As TextureCache::GarbageCollectSamplers: the completed tick read once, in-flight samplers kept, the others
    // handed to a deferred operation stamped with the current tick.
    size_t Collect(u64 below_tick, size_t budget) {
        const u64 completed = gpu_done;
        return VideoCore::CollectSamplers(
            lru, below_tick, budget, [&](u64 id) { return live[id]->last_use > completed; },
            [this](u64 id) {
                lru.Free(lru_ids[id]);
                deferred.emplace_back(current_tick, std::move(live[id]));
                retired.Add(current_tick);
                --live_count;
            });
    }

    // TextureCache::GarbageCollectSamplers: deferred operations the GPU has passed are run first, the bands count the
    // retired samplers too, and near the limit the CPU waits for the oldest retirement the GPU has been given (a CPU
    // wait lets the GPU catch up; the tick being recorded cannot be waited for).
    void CollectLikeTextureCache(u64 gc_tick, u64 device_limit) {
        const VideoCore::SamplerGcThresholds limits{device_limit * 3 / 4, device_limit * 7 / 8, device_limit * 15 / 16};
        Retire();
        retired.Release(gpu_done);
        const auto allocated = [&] { return live_count + retired.Count(); };
        if (allocated() < limits.trigger) {
            return;
        }
        VideoCore::SamplerGcPlan plan = VideoCore::PlanSamplerGc(allocated(), limits, false, gc_tick);
        Collect(gc_tick - plan.ticks_to_destroy, plan.deletions);
        if (allocated() >= limits.critical) {
            plan = VideoCore::PlanSamplerGc(allocated(), limits, true, gc_tick);
            Collect(gc_tick - plan.ticks_to_destroy, plan.deletions);
        }
        const u64 wait_tick = retired.TickToReach(live_count, limits.critical, current_tick);
        if (wait_tick == 0) {
            return;
        }
        ++waits;
        gpu_done = std::max(gpu_done, wait_tick);
        Retire();
        retired.Release(wait_tick);
    }

    // The collection before DCP-B6DQLU: the same bands and budgets, age alone, destroyed at once.
    size_t CollectByAgeOnly(u64 below_tick, size_t budget) {
        size_t collected = 0;
        lru.ForEachItemBelow(below_tick, [&](u64 id) {
            if (collected == budget) {
                return true;
            }
            lru.Free(lru_ids[id]);
            live[id].reset();
            --live_count;
            ++collected;
            return false;
        });
        return collected;
    }

    // The earlier collections: bands from the cache's live samplers alone, a normal and, near the limit, an aggressive
    // pass, each with the age and budget PlanSamplerGc gives.
    template <typename Pass>
    void CollectBands(u64 gc_tick, u64 device_limit, Pass&& pass) {
        const VideoCore::SamplerGcThresholds limits{device_limit * 3 / 4, device_limit * 7 / 8, device_limit * 15 / 16};
        if (live_count < limits.trigger) {
            return;
        }
        VideoCore::SamplerGcPlan plan = VideoCore::PlanSamplerGc(live_count, limits, false, gc_tick);
        pass(*this, gc_tick - plan.ticks_to_destroy, plan.deletions);
        if (live_count >= limits.critical) {
            plan = VideoCore::PlanSamplerGc(live_count, limits, true, gc_tick);
            pass(*this, gc_tick - plan.ticks_to_destroy, plan.deletions);
        }
    }

    // The scheduler's pending operations: run once the GPU has reached their tick.
    void Retire() {
        while (!deferred.empty() && gpu_done >= deferred.front().first) {
            deferred.pop_front();
        }
    }
};

void SamplersOutliveTheirDraws() {
    SamplerCache cache;
    cache.current_tick = 50;
    for (int i = 0; i < 9; ++i) {
        cache.Create(0);
    }
    cache.current_tick = 100;
    const u32 in_flight = cache.Create(0);
    cache.gpu_done = 99;
    CHECK(cache.Collect(1000, 100) == 9);
    CHECK(cache.live[in_flight] != nullptr);
    cache.Retire();
    CHECK(cache.destroyed_in_flight == 0);
    cache.gpu_done = 100;
    CHECK(cache.Collect(2000, 100) == 1);
    CHECK(cache.live[in_flight] == nullptr);
    cache.Retire();
    CHECK(cache.destructions == 10 && cache.destroyed_in_flight == 0);
}

// A collected sampler a draw recorded into a later tick still holds is destroyed only after that tick.
void CollectedSamplersWaitForTheGpu() {
    SamplerCache cache;
    const u32 id = cache.Create(0);
    cache.current_tick = 5;
    cache.gpu_done = 1;
    CHECK(cache.Collect(10, 1) == 1);
    CHECK(cache.deferred.size() == 1 && cache.deferred.front().first == 5);
    for (cache.gpu_done = 1; cache.gpu_done < 5; ++cache.gpu_done) {
        cache.Retire();
        CHECK(cache.destructions == 0);
    }
    cache.Retire();
    CHECK(cache.destructions == 1);
    CHECK(cache.live[id] == nullptr && cache.deferred.empty());
}

void CollectionKeepsItsBudgetAndOrder() {
    SamplerCache cache;
    for (u64 tick = 0; tick < 6; ++tick) {
        cache.Create(tick);
    }
    cache.current_tick = 2;
    cache.gpu_done = 10;
    CHECK(cache.Collect(100, 2) == 2);
    CHECK(cache.live[0] == nullptr && cache.live[1] == nullptr && cache.live[2] != nullptr);
    CHECK(cache.Collect(3, 100) == 2);
    CHECK(cache.live[2] == nullptr && cache.live[3] == nullptr && cache.live[4] != nullptr);
    CHECK(cache.Collect(100, 0) == 0);
    CHECK(cache.live_count == 2);
}

// The cache's handle moves into the deferred operation: one owner at a time, one destruction.
void RetiredSamplerHasOneOwner() {
    SamplerCache cache;
    const u32 id = cache.Create(0);
    std::weak_ptr<StandInSampler> watch = cache.live[id];
    cache.gpu_done = 1;
    CHECK(cache.Collect(5, 1) == 1);
    CHECK(cache.live[id] == nullptr && watch.use_count() == 1);
    const u32 again = cache.Create(6);
    CHECK(again != id && cache.live[again] != nullptr && !watch.expired());
    cache.Retire();
    CHECK(watch.expired() && cache.destructions == 1);
    CHECK(cache.Collect(5, 1) == 0);
}

struct LagOutcome {
    size_t destroyed_in_flight;
    size_t destructions;
    size_t created;
    size_t worst_allocated;
    size_t refused;
    size_t waits;
    size_t still_deferred;
    size_t live_after_drain;
    u64 retired_after_drain;
};

constexpr u64 kDeviceLimit = 4000;

// One collection per submission (gc_tick == the scheduler tick) against a 4000-sampler device limit. Every submission
// re-binds 64 hot samplers and binds `churn` samplers no later submission binds again (a sampler state that varies per
// draw). The GPU finishes the submission `lag` ticks late, or sooner after a CPU wait. A creation that would take the
// device past its limit is counted as refused: vkCreateSampler past maxSamplerAllocationCount is invalid and the
// texture cache asserts on its failure. Afterwards the GPU catches up and the deferred queue is run.
template <typename Policy>
LagOutcome RunLaggingGpu(size_t churn, u64 lag, Policy&& policy) {
    SamplerCache cache;
    std::vector<u32> hot;
    for (int i = 0; i < 64; ++i) {
        hot.push_back(cache.Create(0));
    }
    size_t worst = 0;
    size_t refused = 0;
    for (u64 gc_tick = 1; gc_tick <= 3000; ++gc_tick) {
        cache.current_tick = gc_tick;
        for (u32 id : hot) {
            cache.Use(id, gc_tick);
        }
        for (size_t i = 0; i < churn; ++i) {
            if (cache.Allocated() >= kDeviceLimit) {
                ++refused;
                continue;
            }
            cache.Create(gc_tick);
        }
        worst = std::max(worst, cache.Allocated());
        cache.gpu_done = std::max<u64>(cache.gpu_done, gc_tick > lag ? gc_tick - lag : 0);
        policy(cache, gc_tick);
        cache.Retire();
        worst = std::max(worst, cache.Allocated());
    }
    LagOutcome outcome{cache.destroyed_in_flight, 0, cache.created, worst, refused, cache.waits, 0, 0, 0};
    cache.gpu_done = cache.current_tick;
    cache.current_tick += 1;
    cache.Retire();
    cache.retired.Release(cache.gpu_done);
    outcome.still_deferred = cache.deferred.size();
    outcome.live_after_drain = cache.live_count;
    outcome.destructions = cache.destructions;
    outcome.retired_after_drain = cache.retired.Count();
    return outcome;
}

constexpr auto kAgeOnly = [](SamplerCache& cache, u64 gc_tick) {
    cache.CollectBands(gc_tick, kDeviceLimit,
                       [](SamplerCache& c, u64 below, size_t budget) { c.CollectByAgeOnly(below, budget); });
};
// The first DCP-B6DQLU collection: completion-aware and deferred, but its bands saw only the cache's live samplers.
constexpr auto kLiveBands = [](SamplerCache& cache, u64 gc_tick) {
    cache.CollectBands(gc_tick, kDeviceLimit, [](SamplerCache& c, u64 below, size_t budget) { c.Collect(below, budget); });
};
constexpr auto kTextureCache = [](SamplerCache& cache, u64 gc_tick) { cache.CollectLikeTextureCache(gc_tick, kDeviceLimit); };

// The demand a collection can meet without passing the device limit: the samplers bound while the GPU lags fit below the
// critical band, and the churn does not exceed what one pass may retire there (20 + 40).
bool DemandFits(size_t churn, u64 lag) {
    return churn <= 60 && churn * (lag + 1) + 64 < kDeviceLimit * 15 / 16;
}

// The old collection destroys a sampler once it is 16 (80, 160 near the limit) submissions idle. That is unsafe only when
// the GPU is further behind than the idle time of the oldest sampler the pass reaches, so the oldest samplers must be
// young: the population has to be kept above the trigger by samplers bound within the last few dozen submissions.
void AgeAloneDestroysSamplersInUse() {
    std::printf("  churn/submit  GPU lag  age-only in use  collection in use  worst allocated  refused  waits\n");
    size_t reproduced = 0;
    size_t fitting = 0;
    for (const size_t churn : {size_t(8), size_t(24), size_t(64), size_t(128), size_t(256)}) {
        for (const u64 lag : {u64(4), u64(24), u64(100), u64(200)}) {
            const LagOutcome before = RunLaggingGpu(churn, lag, kAgeOnly);
            const LagOutcome after = RunLaggingGpu(churn, lag, kTextureCache);
            std::printf("  %12zu  %7llu  %15zu  %17zu  %15zu  %7zu  %5zu\n", churn, static_cast<unsigned long long>(lag),
                        before.destroyed_in_flight, after.destroyed_in_flight, after.worst_allocated, after.refused,
                        after.waits);
            reproduced += before.destroyed_in_flight > 0;
            CHECK(after.destroyed_in_flight == 0);
            CHECK(after.worst_allocated <= kDeviceLimit);
            if (DemandFits(churn, lag)) {
                ++fitting;
                CHECK(after.refused == 0);
            }
        }
    }
    CHECK(reproduced > 0);
    CHECK(fitting == 7);
}

// Samplers awaiting deferred destruction still count against maxSamplerAllocationCount. Bands that saw only the live
// samplers kept the live ones at the critical band while each pass's retirements piled up behind a GPU only 4 ticks late,
// and creation went past the device limit; counting them and waiting for submitted retirements keeps every demand that
// fits below it, with no wait while the GPU keeps up.
void RetiredSamplersCountAgainstTheDeviceLimit() {
    size_t regressions = 0;
    for (const size_t churn : {size_t(8), size_t(24)}) {
        for (const u64 lag : {u64(4), u64(24), u64(100), u64(200)}) {
            if (!DemandFits(churn, lag)) {
                continue;
            }
            const LagOutcome live_bands = RunLaggingGpu(churn, lag, kLiveBands);
            const LagOutcome fixed = RunLaggingGpu(churn, lag, kTextureCache);
            regressions += live_bands.refused > 0;
            CHECK(fixed.refused == 0);
            CHECK(fixed.worst_allocated < kDeviceLimit);
            CHECK(fixed.destroyed_in_flight == 0 && live_bands.destroyed_in_flight == 0);
        }
    }
    CHECK(RunLaggingGpu(24, 4, kLiveBands).refused > 0);
    CHECK(RunLaggingGpu(24, 4, kAgeOnly).refused == 0);
    CHECK(regressions >= 4);
    const LagOutcome ordinary = RunLaggingGpu(8, 24, kTextureCache);
    CHECK(ordinary.waits == 0 && ordinary.refused == 0);
}

// The production tracker: batches per tick, released in order, and the oldest submitted tick that brings the device
// below the limit.
void RetiredSamplersTrackTheirTicks() {
    VideoCore::RetiredSamplers retired;
    CHECK(retired.TickToReach(10, 20, 100) == 0);
    for (const u64 tick : {u64(3), u64(4), u64(6)}) {
        for (int i = 0; i < 5; ++i) {
            retired.Add(tick);
        }
    }
    CHECK(retired.Count() == 15);
    CHECK(retired.TickToReach(4, 20, 7) == 0);
    CHECK(retired.TickToReach(10, 20, 7) == 4);
    CHECK(retired.TickToReach(10, 20, 4) == 3);
    CHECK(retired.TickToReach(10, 20, 3) == 0);
    CHECK(retired.TickToReach(30, 20, 7) == 6);
    retired.Add(5);
    retired.Release(5);
    CHECK(retired.Count() == 6);
    retired.Release(6);
    CHECK(retired.Count() == 0 && retired.TickToReach(30, 20, 7) == 0);
}

// Slow ordinary traffic keeps an old backlog the pass reaches first, so even a far-behind GPU is safe: the reason a
// plain slowdown does not reproduce the destruction.
void OrdinaryTrafficNeverReachesInFlightSamplers() {
    CHECK(RunLaggingGpu(8, 24, kAgeOnly).destroyed_in_flight == 0);
    CHECK(RunLaggingGpu(8, 24, kTextureCache).destroyed_in_flight == 0);
}

// When the GPU catches up, every collected sampler is destroyed exactly once and none stays queued or counted.
void DeferredSamplersAreReleasedWhenTheGpuCatchesUp() {
    for (const size_t churn : {size_t(24), size_t(128)}) {
        const LagOutcome after = RunLaggingGpu(churn, 100, kTextureCache);
        CHECK(after.still_deferred == 0 && after.retired_after_drain == 0);
        CHECK(after.destructions == after.created - after.live_after_drain);
        CHECK(after.destroyed_in_flight == 0);
    }
}

void SamplerStressStaysBoundedAndSafe() {
    SamplerCache cache;
    std::mt19937 random{3};
    std::vector<u32> hot;
    for (int i = 0; i < 64; ++i) {
        hot.push_back(cache.Create(0));
    }
    size_t worst = 0;
    for (u64 gc_tick = 1; gc_tick <= 6000; ++gc_tick) {
        cache.current_tick = gc_tick * 3;
        for (u32 id : hot) {
            cache.Use(id, gc_tick);
        }
        for (int i = 0; i < 8; ++i) {
            cache.current_tick = gc_tick * 3 - random() % 3;
            cache.Create(gc_tick);
        }
        cache.current_tick = gc_tick * 3;
        cache.gpu_done = gc_tick * 3 - 4;
        if (cache.live_count >= 3000) {
            cache.Collect(gc_tick - std::min<u64>(16, gc_tick), 40);
        }
        cache.Retire();
        worst = std::max(worst, cache.live_count);
    }
    std::printf("  samplers: %zu created, %zu live at most, %zu destroyed while in use\n", cache.created, worst,
                cache.destroyed_in_flight);
    CHECK(cache.destroyed_in_flight == 0);
    CHECK(worst < 4000);
    for (u32 id : hot) {
        CHECK(cache.live[id] != nullptr);
    }
}

// A lost device completes no further tick: nothing collected is destroyed while the GPU may still read it, and each
// sampler is still released once, when the queue is cleared at shutdown.
void StalledGpuReleasesNothingEarly() {
    SamplerCache cache;
    cache.current_tick = 3;
    const u32 id = cache.Create(0);
    const u32 in_use = cache.Create(0);
    cache.live[in_use]->last_use = 6;
    cache.current_tick = 7;
    cache.gpu_done = 3;
    CHECK(cache.Collect(10, 2) == 1);
    CHECK(cache.live[in_use] != nullptr);
    for (int i = 0; i < 100; ++i) {
        cache.Retire();
        CHECK(cache.Collect(10, 2) == 0);
    }
    CHECK(cache.destructions == 0 && cache.live[id] == nullptr && cache.deferred.size() == 1);
    cache.deferred.clear();
    CHECK(cache.destructions == 1 && cache.destroyed_in_flight == 0);
}

std::string ReadSource(const char* path) {
    std::ifstream in(std::string(DCP_SOURCE_DIR) + "/" + path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

std::string Body(const std::string& text, const char* start, const char* end) {
    const size_t at = text.find(start);
    if (at == std::string::npos) {
        return {};
    }
    return text.substr(at, text.find(end, at) - at);
}

bool Has(const std::string& text, const char* part) {
    return text.find(part) != std::string::npos;
}

// The texture cache uses this collection, not a copy of it.
void TextureCacheUsesTheCollection() {
    const std::string source = ReadSource("gpu/shadps4/video_core/texture_cache/texture_cache.cpp");
    const std::string get = Body(source, "vk::Sampler TextureCache::GetSampler(", "void TextureCache::RegisterImage(");
    CHECK(Has(get, "it.value().last_use_tick = scheduler.CurrentTick();"));
    const std::string gc = Body(source, "void TextureCache::GarbageCollectSamplers() {", "void TextureCache::RunGarbageCollector() {");
    CHECK(Has(gc, "const u64 completed_tick = scheduler.GetWorkSemaphore()->KnownGpuTick();"));
    CHECK(Has(gc, "return samplers.at(hash).last_use_tick > completed_tick;"));
    CHECK(Has(gc, "scheduler.DeferOperation([doomed = std::make_shared<Sampler>(std::move(it.value()))] {});"));
    CHECK(Has(gc, "retired_samplers.Add(scheduler.CurrentTick());"));
    CHECK(Has(gc, "if (total_used_samplers + retired_samplers.Count() < trigger_gc_samplers) {"));
    CHECK(Has(gc, "scheduler.PopPendingOperations();\n    lock.lock();\n    retired_samplers.Release(completed_tick);"));
    CHECK(Has(gc, "PlanSamplerGc(allocated(), limits, false, gc_tick);"));
    CHECK(Has(gc, "PlanSamplerGc(allocated(), limits, true, gc_tick);"));
    CHECK(Has(gc, "CollectSamplers(sampler_lru_cache, gc_tick - plan.ticks_to_destroy, plan.deletions, in_flight, retire);"));
    CHECK(Has(gc, "retired_samplers.TickToReach(total_used_samplers, critical_gc_samplers, scheduler.CurrentTick());"));
    CHECK(Has(gc, "scheduler.Wait(wait_tick);\n    scheduler.PopPendingOperations();\n    lock.lock();\n    retired_samplers.Release(wait_tick);"));
    CHECK(!Has(gc, "ForEachItemBelow") && !Has(gc, "samplers.erase(hash);") && !Has(gc, "PlanSamplerGc(total_used_samplers"));
    CHECK(Has(ReadSource("gpu/shadps4/video_core/texture_cache/texture_cache.h"), "RetiredSamplers retired_samplers;"));
    CHECK(Has(ReadSource("gpu/shadps4/video_core/texture_cache/sampler.h"), "u64 last_use_tick{};"));
}

} // namespace

int main() {
    SamplersOutliveTheirDraws();
    CollectedSamplersWaitForTheGpu();
    CollectionKeepsItsBudgetAndOrder();
    RetiredSamplerHasOneOwner();
    AgeAloneDestroysSamplersInUse();
    RetiredSamplersCountAgainstTheDeviceLimit();
    RetiredSamplersTrackTheirTicks();
    OrdinaryTrafficNeverReachesInFlightSamplers();
    DeferredSamplersAreReleasedWhenTheGpuCatchesUp();
    SamplerStressStaysBoundedAndSafe();
    StalledGpuReleasesNothingEarly();
    TextureCacheUsesTheCollection();
    std::printf("sampler lifetime tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
