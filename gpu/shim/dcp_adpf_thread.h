// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#ifdef __ANDROID__
#include "dcp_adpf.h"
#endif

namespace DcpAdpf {

// Keeps the calling thread in the Android frame performance hint session while it lives; nothing elsewhere.
struct FrameThread {
#ifdef __ANDROID__
    FrameThread() { dcp_adpf_register_current_thread(DCP_ADPF_FRAME); }
    ~FrameThread() { dcp_adpf_unregister_current_thread(); }
#else
    FrameThread() = default;
#endif
    FrameThread(const FrameThread&) = delete;
    FrameThread& operator=(const FrameThread&) = delete;
};

inline void OnFlip() {
#ifdef __ANDROID__
    dcp_adpf_on_flip();
#endif
}

} // namespace DcpAdpf
