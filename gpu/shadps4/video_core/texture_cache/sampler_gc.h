// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <cstddef>
#include <deque>
#include <utility>
#include "common/types.h"

namespace VideoCore {

struct SamplerGcThresholds {
    u64 trigger;
    u64 pressure;
    u64 critical;
};

struct SamplerGcPlan {
    u64 ticks_to_destroy;
    size_t deletions;
};

/// Age and budget of one pass: the nearer the device sampler limit, the more it may delete and the older a sampler must be.
inline SamplerGcPlan PlanSamplerGc(u64 live, const SamplerGcThresholds& limits, bool allow_aggressive,
                                   u64 gc_tick) {
    const bool pressured = live >= limits.pressure;
    const bool aggressive = allow_aggressive && live >= limits.critical;
    return {std::min<u64>(aggressive ? 160 : pressured ? 80 : 16, gc_tick),
            aggressive ? 40u : pressured ? 20u : 10u};
}

/// One collection over the samplers of `lru` last touched before `below_tick`, oldest first. A
/// sampler a recorded draw may still read (`in_flight(hash)`) stays; up to `budget` others go to
/// `retire(hash)`. Returns how many were retired.
template <typename Lru, typename InFlight, typename Retire>
size_t CollectSamplers(Lru& lru, u64 below_tick, size_t budget, InFlight&& in_flight,
                       Retire&& retire) {
    size_t retired = 0;
    lru.ForEachItemBelow(below_tick, [&](u64 hash) {
        if (retired == budget) {
            return true;
        }
        if (in_flight(hash)) {
            return false;
        }
        retire(hash);
        ++retired;
        return false;
    });
    return retired;
}

/// Collected samplers wait in the scheduler's deferred operations, tagged with a tick, and still count against the
/// device's sampler limit until that operation has run.
class RetiredSamplers {
public:
    /// One sampler whose deferred operation runs once the GPU has passed `tick` (or a later tick).
    void Add(u64 tick) {
        if (batches.empty() || batches.back().first < tick) {
            batches.emplace_back(tick, 0);
        }
        ++batches.back().second;
        ++count;
    }

    /// Forgets the samplers whose deferred operations have run: every operation tagged up to `done_tick`.
    void Release(u64 done_tick) {
        while (!batches.empty() && batches.front().first <= done_tick) {
            count -= batches.front().second;
            batches.pop_front();
        }
    }

    u64 Count() const {
        return count;
    }

    /// The oldest tick to wait for so that `live` and the samplers retired after it fall below `limit`, among the
    /// ticks before `open_tick`, the one still being recorded. 0 when no wait is needed or none can help.
    u64 TickToReach(u64 live, u64 limit, u64 open_tick) const {
        if (live + count < limit) {
            return 0;
        }
        u64 remaining = count;
        u64 tick = 0;
        for (const auto& [batch_tick, batch_count] : batches) {
            if (batch_tick >= open_tick) {
                break;
            }
            tick = batch_tick;
            remaining -= batch_count;
            if (live + remaining < limit) {
                break;
            }
        }
        return tick;
    }

private:
    std::deque<std::pair<u64, u64>> batches;
    u64 count = 0;
};

} // namespace VideoCore
