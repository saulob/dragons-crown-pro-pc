// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

// The intervals between presented frames of this run, in fixed buckets: one relaxed increment per frame. The bounds
// match server/lobby/src/device_diagnostics.js FRAME_BUCKETS_MS.
namespace DcpFrameHistogram {

inline constexpr std::array<double, 13> kUpperMs = {8.4, 11.2, 16.8, 20.1, 25.1, 33.4, 41.8, 50.1, 66.8, 100.1, 250.0, 500.0, 1000.0};
inline constexpr std::size_t kBuckets = kUpperMs.size() + 1;

inline std::size_t BucketOf(double ms) {
    for (std::size_t i = 0; i < kUpperMs.size(); ++i) {
        if (ms <= kUpperMs[i]) return i;
    }
    return kUpperMs.size();
}

class Histogram {
public:
    void Add(double ms) { counts_[BucketOf(ms)].fetch_add(1, std::memory_order_relaxed); }

    // Copies up to `size` buckets; returns how many were copied.
    std::size_t Snapshot(std::uint64_t* out, std::size_t size) const {
        const std::size_t n = size < kBuckets ? size : kBuckets;
        for (std::size_t i = 0; i < n; ++i) out[i] = counts_[i].load(std::memory_order_relaxed);
        return n;
    }

private:
    std::array<std::atomic<std::uint64_t>, kBuckets> counts_{};
};

inline Histogram session;

} // namespace DcpFrameHistogram
