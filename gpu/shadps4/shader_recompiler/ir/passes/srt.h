// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <boost/container/set.hpp>
#include <boost/container/small_vector.hpp>
#include "common/arch.h"
#include "common/types.h"

namespace Serialization {
struct Archive;
}

namespace Shader {

#ifdef ARCH_X86_64
using PFN_SrtWalker = void PS4_SYSV_ABI (*)(const u32* /*user_data*/, u32* /*flat_dst*/);
inline void* WalkerCode(PFN_SrtWalker walker) {
    return reinterpret_cast<void*>(walker);
}
#else
// dcp: an srt_program.h program run by an interpreter; same call and truth test as the pointer.
struct PFN_SrtWalker {
    u32* program = nullptr;
    explicit operator bool() const {
        return program != nullptr;
    }
    void operator()(const u32* user_data, u32* flat_dst) const;
};
inline void* WalkerCode(PFN_SrtWalker walker) {
    return walker.program;
}
#endif
PFN_SrtWalker RegisterWalkerCode(const u8* ptr, size_t size);

struct PersistentSrtInfo {
    // Special case when fetch shader uses step rates.
    struct SrtSharpReservation {
        u32 sgpr_base;
        u32 dword_offset;
        u32 num_dwords;
    };

    PFN_SrtWalker walker_func{};
    size_t walker_func_size{};
    u32 flattened_bufsize_dw = 16; // NumUserDataRegs

    void Serialize(Serialization::Archive& ar) const;
    bool Deserialize(Serialization::Archive& ar);
};

} // namespace Shader
