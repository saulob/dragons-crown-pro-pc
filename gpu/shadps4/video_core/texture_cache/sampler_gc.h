// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <cstddef>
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

} // namespace VideoCore
