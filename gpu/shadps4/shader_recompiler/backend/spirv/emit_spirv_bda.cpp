// SPDX-FileCopyrightText: Copyright 2025 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "shader_recompiler/backend/spirv/emit_spirv_bda.h"
#include "shader_recompiler/profile.h"

namespace Shader::Backend::SPIRV {

using Sirit::Id;

Id DefineBdaPointerFunction(Sirit::Module& module, const BdaPointerDesc& desc) {
    const Id u64_type = desc.u64_type;
    const Id u32_type = desc.u32_type;
    const auto constant64 = [&](u64 value) { return module.Constant(u64_type, value); };
    const auto constant32 = [&](u32 value) { return module.Constant(u32_type, value); };
    const Id null_address = constant64(0);

    const Id func = module.OpFunction(u64_type, spv::FunctionControlMask::MaskNone,
                                      module.TypeFunction(u64_type, u64_type));
    const Id pointer = module.OpFunctionParameter(u64_type);
    module.Name(func, "get_bda_pointer");
    module.AddLabel();

    // Both tables end at GuestAddressBits: anything above would index past them.
    const Id address = module.OpBitwiseAnd(u64_type, pointer,
                                           constant64((u64{1} << GuestPointerBits) - 1));
    const Id outside = module.OpUGreaterThanEqual(desc.u1, address,
                                                  constant64(u64{1} << GuestAddressBits));
    const Id reject_label = module.OpLabel();
    const Id lookup_label = module.OpLabel();
    module.OpSelectionMerge(lookup_label, spv::SelectionControlMask::MaskNone);
    module.OpBranchConditional(outside, reject_label, lookup_label);
    module.AddLabel(reject_label);
    module.OpReturnValue(null_address);
    module.AddLabel(lookup_label);

    const Id page = module.OpShiftRightLogical(u64_type, address, constant64(desc.page_shift));
    const Id page32 = module.OpUConvert(u32_type, page);
    const Id entry =
        module.OpAccessChain(desc.page_table_element, desc.page_table, constant32(0), page32);
    const Id bda = module.OpLoad(u64_type, entry);

    const Id fault_label = module.OpLabel();
    const Id available_label = module.OpLabel();
    const Id merge_label = module.OpLabel();
    const Id is_fault = module.OpIEqual(desc.u1, bda, null_address);
    module.OpSelectionMerge(merge_label, spv::SelectionControlMask::MaskNone);
    module.OpBranchConditional(is_fault, fault_label, available_label);

    module.AddLabel(fault_label);
    const Id word = module.OpShiftRightLogical(u32_type, page32, constant32(5));
    const Id bit = module.OpBitwiseAnd(u32_type, page32, constant32(31));
    const Id mask = module.OpShiftLeftLogical(u32_type, constant32(1), bit);
    const Id word_ptr =
        module.OpAccessChain(desc.fault_bits_element, desc.fault_bits, constant32(0), word);
    // Atomic: other invocations mark other pages of the same word at the same time.
    module.OpAtomicOr(u32_type, word_ptr, constant32(static_cast<u32>(spv::Scope::Device)),
                      constant32(0), mask);
    module.OpBranch(merge_label);

    module.AddLabel(available_label);
    const Id offset = module.OpBitwiseAnd(u64_type, address,
                                          constant64((u64{1} << desc.page_shift) - 1));
    const Id backed = module.OpIAdd(u64_type, bda, offset);
    module.OpBranch(merge_label);

    module.AddLabel(merge_label);
    const Id result = module.OpPhi(u64_type, backed, available_label, null_address, fault_label);
    module.OpReturnValue(result);
    module.OpFunctionEnd();
    return func;
}

} // namespace Shader::Backend::SPIRV
