// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <vector>
#include "common/types.h"

namespace Shader {
struct HwFragmentRuntimeInfo;
}

namespace Shader::Backend::SPIRV {

enum class AuxShaderType : u32 {
    RectListTCS,
    QuadListTCS,
    PassthroughTES,
};

/// dcp: `spirv_version` is the profile's target, at most 1.5.
[[nodiscard]] std::vector<u32> EmitAuxilaryTessShader(AuxShaderType type,
                                                      const HwFragmentRuntimeInfo& fs_info,
                                                      u32 spirv_version = 0x00010500);

/// dcp: the opt-in geometry route for quad lists drawn as line-adjacency primitives.
[[nodiscard]] std::vector<u32> EmitQuadListGeometryShader(const HwFragmentRuntimeInfo& fs_info,
                                                          bool provoking_last,
                                                          u32 spirv_version = 0x00010500);

} // namespace Shader::Backend::SPIRV
