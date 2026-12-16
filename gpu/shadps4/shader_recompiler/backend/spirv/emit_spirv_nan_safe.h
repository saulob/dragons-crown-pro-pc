// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// GCN float min, max, min3, max3, med3 and the DX10 clamp modifier return the operand that is not NaN, where SPIR-V's
// FMin, FMax and FClamp leave the result undefined (Adreno passes the NaN on). From shadPS4 #5257; kept apart from
// EmitContext so the GPU tests run these exact instructions.
#pragma once

#include <sirit/sirit.h>

namespace Shader::Backend::SPIRV::NanSafe {

using Sirit::Id;

inline Id Min(Sirit::Module& m, Id type, Id a, Id b) {
    return m.OpNMin(type, a, b);
}

inline Id Max(Sirit::Module& m, Id type, Id a, Id b) {
    return m.OpNMax(type, a, b);
}

inline Id Min3(Sirit::Module& m, Id type, Id a, Id b, Id c) {
    return m.OpNMin(type, a, m.OpNMin(type, b, c));
}

inline Id Max3(Sirit::Module& m, Id type, Id a, Id b, Id c) {
    return m.OpNMax(type, a, m.OpNMax(type, b, c));
}

/// V_MED3_F32 is V_MIN3_F32 when any input is NaN.
inline Id Med3(Sirit::Module& m, Id type, Id bool_type, Id a, Id b, Id c) {
    const Id any_nan{m.OpLogicalOr(bool_type, m.OpIsNan(bool_type, a),
                                   m.OpLogicalOr(bool_type, m.OpIsNan(bool_type, b), m.OpIsNan(bool_type, c)))};
    const Id med3{m.OpFMax(type, m.OpFMin(type, a, b), m.OpFMin(type, m.OpFMax(type, a, b), c))};
    return m.OpSelect(type, any_nan, Min3(m, type, a, b, c), med3);
}

/// The clamp output modifier with DX10_CLAMP: NaN becomes 0. GLSL.std.450 NClamp, which this sirit lacks.
inline Id Saturate(Sirit::Module& m, Id type, Id zero, Id one, Id value) {
    return m.OpNMin(type, m.OpNMax(type, value, zero), one);
}

} // namespace Shader::Backend::SPIRV::NanSafe
