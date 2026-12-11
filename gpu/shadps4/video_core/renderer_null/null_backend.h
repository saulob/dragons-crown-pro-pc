// SPDX-License-Identifier: GPL-2.0-or-later
// The headless test renderer: command buffers, fences and flips run for real, nothing is drawn.
// Buffer fills, copies and GDS run on the CPU like the OpenGL renderer; draws and dispatches are
// counted and skipped, so render targets and shader writes keep whatever the CPU left in them.
#pragma once

#include <atomic>
#include <memory>
#include <vector>
#include "video_core/renderer_backend.h"

namespace VideoCore {

struct NullStats {
    std::atomic<u64> draws{};
    std::atomic<u64> dispatches{};
    std::atomic<u64> flips{};
    std::atomic<u64> blank_flips{};
    std::atomic<u32> width{};
    std::atomic<u32> height{};
};

/// What the Null renderer saw since start, for the headless boot report.
const NullStats& NullRendererStats();

std::unique_ptr<PresenterBackend> CreateNullPresenter(AmdGpu::Liverpool* liverpool);

} // namespace VideoCore
