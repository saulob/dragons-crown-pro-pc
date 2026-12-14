// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <sirit/sirit.h>
#include "common/types.h"

namespace Shader::Backend::SPIRV {

struct BdaPointerDesc {
    Sirit::Id u1, u32_type, u64_type;
    Sirit::Id page_table, page_table_element; // block of u64 addresses, one per page
    Sirit::Id fault_bits, fault_bits_element; // block of u32 words, one bit per page
    u32 page_shift;
};

/// u64 get_bda_pointer(u64 guest_address): the GPU address backing it, or 0. A missing page inside
/// the guest address space is reported in the fault bits.
Sirit::Id DefineBdaPointerFunction(Sirit::Module& module, const BdaPointerDesc& desc);

} // namespace Shader::Backend::SPIRV
