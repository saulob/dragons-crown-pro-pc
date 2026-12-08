// SPDX-License-Identifier: GPL-2.0-or-later
// Bookkeeping of the buffer cache's whole-allocation arenas, used where the device has no sparse buffers (dcp).

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace VideoCore {

/// How much the arenas may allocate: a quarter of the largest device-local heap, which a phone shares with the system,
/// between 256 MiB and 1 GiB.
constexpr std::uint64_t CommittedArenaBudget(std::uint64_t device_local_heap) {
    constexpr std::uint64_t MiB = 1ULL << 20;
    return std::clamp<std::uint64_t>(device_local_heap / 4, 256 * MiB, 1024 * MiB);
}

/// Arenas a merge replaced. A command may already have bound one before a later request of the same command merged it;
/// such a binding must move to the replacement before its descriptors are pushed, or shader writes through it are lost.
/// Replaced arenas remain tracked until GPU work recorded at `retire_tick` completes, then are reclaimed.
template <class Handle>
class ReplacedArenas {
public:
    void Add(Handle handle, std::uint64_t base) {
        Retire(handle, base, 0, 0);
    }

    void Retire(Handle handle, std::uint64_t base, std::uint64_t size, std::uint64_t retire_tick) {
        arenas.push_back({handle, base, size, retire_tick});
        retired_bytes += size;
        ++epoch;
    }

    /// Monotonically increases whenever an arena is replaced (even after older entries are reclaimed).
    std::size_t Epoch() const {
        return epoch;
    }

    std::uint64_t RetiredBytes() const {
        return retired_bytes;
    }

    std::size_t RetiredCount() const {
        return arenas.size();
    }

    std::optional<std::uint64_t> OldestRetiredTick() const {
        if (arenas.empty()) {
            return std::nullopt;
        }
        std::uint64_t oldest = arenas.front().retire_tick;
        for (const auto& arena : arenas) {
            oldest = std::min(oldest, arena.retire_tick);
        }
        return oldest;
    }

    /// Reclaims every retired arena whose GPU completion predicate returns true.
    template <class IsDone, class OnFree>
    std::size_t Collect(IsDone&& is_done, OnFree&& on_free) {
        std::size_t freed = 0;
        std::size_t write = 0;
        for (std::size_t i = 0; i < arenas.size(); ++i) {
            const Arena& arena = arenas[i];
            if (is_done(arena.retire_tick)) {
                retired_bytes = retired_bytes >= arena.size ? retired_bytes - arena.size : 0;
                on_free(arena.handle, arena.size);
                ++freed;
            } else {
                if (write != i) {
                    arenas[write] = arena;
                }
                ++write;
            }
        }
        arenas.resize(write);
        return freed;
    }

    /// `current(address)` gives the {handle, base} now covering a guest address. False when `handle` was not replaced.
    template <class Current>
    bool Relocate(Handle& handle, std::uint64_t& offset, Current&& current) const {
        for (const auto& arena : arenas) {
            if (arena.handle == handle) {
                const std::uint64_t address = arena.base + offset;
                const auto [now, base] = current(address);
                handle = now;
                offset = address - base;
                return true;
            }
        }
        return false;
    }

private:
    struct Arena {
        Handle handle;
        std::uint64_t base;
        std::uint64_t size;
        std::uint64_t retire_tick;
    };
    std::vector<Arena> arenas;
    std::size_t epoch = 0;
    std::uint64_t retired_bytes = 0;
};

} // namespace VideoCore
