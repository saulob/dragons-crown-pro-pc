// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <atomic>

namespace DcpBackground {

// Set by the Android activity while the game screen is not visible; the desktop never sets it.
inline std::atomic<bool> background{false};
// Returns true while the game must keep running in the background: an online session, or a save that is not settled.
inline std::atomic<int (*)()> must_run{nullptr};

inline bool Paused() {
    if (!background.load(std::memory_order_acquire)) {
        return false;
    }
    const auto keep = must_run.load(std::memory_order_acquire);
    return !(keep && keep() != 0);
}

} // namespace DcpBackground
