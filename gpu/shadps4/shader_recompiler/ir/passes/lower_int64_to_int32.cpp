// SPDX-FileCopyrightText: Copyright 2026 Dragon's Crown Pro PC Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <unordered_map>
#include <vector>

#include "common/logging/log.h"
#include "shader_recompiler/info.h"
#include "shader_recompiler/ir/basic_block.h"
#include "shader_recompiler/ir/ir_emitter.h"
#include "shader_recompiler/ir/passes/ir_passes.h"
#include "shader_recompiler/ir/program.h"
#include "shader_recompiler/profile.h"

namespace Shader::Optimization {
namespace {

std::pair<IR::U32, IR::U32> UnpackU64(IR::IREmitter& ir, const IR::Value& value) {
    if (value.IsImmediate()) {
        const u64 imm = value.U64();
        return {ir.Imm32(static_cast<u32>(imm)), ir.Imm32(static_cast<u32>(imm >> 32))};
    }
    if (IsBallotPair(value)) {
        return {ir.CompositeExtractPair(value, 0), ir.CompositeExtractPair(value, 1)};
    }
    return {IR::U32{ir.CompositeExtract(value, 0)}, IR::U32{ir.CompositeExtract(value, 1)}};
}

IR::Value PackU64(IR::IREmitter& ir, const IR::U32& lo, const IR::U32& hi) {
    return ir.CompositeConstruct(lo, hi);
}

IR::Value EmitShl64(IR::IREmitter& ir, const IR::U32& lo, const IR::U32& hi, const IR::U32& shift) {
    const IR::U32 s{ir.BitwiseAnd(shift, ir.Imm32(63u))};
    const IR::U1 is_zero{ir.IEqual(s, ir.Imm32(0u))};
    const IR::U1 ge32{ir.IGreaterThanEqual(s, ir.Imm32(32u), false)};
    const IR::U32 s_mod{ir.BitwiseAnd(s, ir.Imm32(31u))};
    const IR::U32 s_inv{ir.BitwiseAnd(ir.ISub(ir.Imm32(32u), s), ir.Imm32(31u))};

    const IR::U32 lo_small{ir.ShiftLeftLogical(lo, s_mod)};
    const IR::U32 hi_small{
        ir.BitwiseOr(ir.ShiftLeftLogical(hi, s_mod), ir.ShiftRightLogical(lo, s_inv))};
    const IR::U32 hi_big{ir.ShiftLeftLogical(lo, s_mod)};

    const IR::U32 res_lo{ir.Select(ge32, ir.Imm32(0u), lo_small)};
    const IR::U32 res_hi{ir.Select(is_zero, hi, ir.Select(ge32, hi_big, hi_small))};
    return PackU64(ir, res_lo, res_hi);
}

IR::Value EmitShr64(IR::IREmitter& ir, const IR::U32& lo, const IR::U32& hi, const IR::U32& shift,
                    bool is_arithmetic) {
    const IR::U32 s{ir.BitwiseAnd(shift, ir.Imm32(63u))};
    const IR::U1 is_zero{ir.IEqual(s, ir.Imm32(0u))};
    const IR::U1 ge32{ir.IGreaterThanEqual(s, ir.Imm32(32u), false)};
    const IR::U32 s_mod{ir.BitwiseAnd(s, ir.Imm32(31u))};
    const IR::U32 s_inv{ir.BitwiseAnd(ir.ISub(ir.Imm32(32u), s), ir.Imm32(31u))};

    const IR::U32 lo_small{
        ir.BitwiseOr(ir.ShiftRightLogical(lo, s_mod), ir.ShiftLeftLogical(hi, s_inv))};
    const IR::U32 hi_small{is_arithmetic ? IR::U32{ir.ShiftRightArithmetic(hi, s_mod)}
                                         : IR::U32{ir.ShiftRightLogical(hi, s_mod)}};
    const IR::U32 lo_big{is_arithmetic ? IR::U32{ir.ShiftRightArithmetic(hi, s_mod)}
                                       : IR::U32{ir.ShiftRightLogical(hi, s_mod)}};
    const IR::U32 hi_big{is_arithmetic ? IR::U32{ir.ShiftRightArithmetic(hi, ir.Imm32(31u))}
                                       : ir.Imm32(0u)};

    const IR::U32 res_lo{ir.Select(is_zero, lo, ir.Select(ge32, lo_big, lo_small))};
    const IR::U32 res_hi{ir.Select(ge32, hi_big, hi_small)};
    return PackU64(ir, res_lo, res_hi);
}

IR::Value EmitAdd64(IR::IREmitter& ir, const IR::U32& a_lo, const IR::U32& a_hi,
                    const IR::U32& b_lo, const IR::U32& b_hi) {
    const IR::U32 sum_lo{ir.IAdd(a_lo, b_lo)};
    const IR::U32 carry{ir.Select(ir.ILessThan(sum_lo, a_lo, false), ir.Imm32(1u), ir.Imm32(0u))};
    const IR::U32 sum_hi{ir.IAdd(ir.IAdd(a_hi, b_hi), carry)};
    return PackU64(ir, sum_lo, sum_hi);
}

IR::Value EmitSub64(IR::IREmitter& ir, const IR::U32& a_lo, const IR::U32& a_hi,
                    const IR::U32& b_lo, const IR::U32& b_hi) {
    const IR::U32 diff_lo{ir.ISub(a_lo, b_lo)};
    const IR::U32 borrow{ir.Select(ir.ILessThan(a_lo, b_lo, false), ir.Imm32(1u), ir.Imm32(0u))};
    const IR::U32 diff_hi{ir.ISub(ir.ISub(a_hi, b_hi), borrow)};
    return PackU64(ir, diff_lo, diff_hi);
}

IR::Value EmitBitFieldInsert64(IR::IREmitter& ir, const IR::Value& base_val,
                               const IR::Value& insert_val, const IR::U32& offset,
                               const IR::U32& count) {
    const auto [b_lo, b_hi] = UnpackU64(ir, base_val);
    const auto [i_lo, i_hi] = UnpackU64(ir, insert_val);

    // Build 64-bit mask: count >= 64 ? ~0ull : ((1ull << count) - 1ull), then shift by offset.
    const IR::U1 count_ge64{ir.IGreaterThanEqual(count, ir.Imm32(64u), false)};
    const IR::Value one_shl{EmitShl64(ir, ir.Imm32(1u), ir.Imm32(0u), count)};
    const auto [s_lo, s_hi] = UnpackU64(ir, one_shl);
    const IR::Value raw_mask{EmitSub64(ir, s_lo, s_hi, ir.Imm32(1u), ir.Imm32(0u))};
    const auto [rm_lo, rm_hi] = UnpackU64(ir, raw_mask);
    const IR::U32 full_lo{ir.Select(count_ge64, ir.Imm32(~0u), rm_lo)};
    const IR::U32 full_hi{ir.Select(count_ge64, ir.Imm32(~0u), rm_hi)};

    const IR::Value shifted_mask{EmitShl64(ir, full_lo, full_hi, offset)};
    const auto [m_lo, m_hi] = UnpackU64(ir, shifted_mask);

    const IR::Value shifted_ins{EmitShl64(ir, i_lo, i_hi, offset)};
    const auto [si_lo, si_hi] = UnpackU64(ir, shifted_ins);

    const IR::U32 res_lo{
        ir.BitwiseOr(ir.BitwiseAnd(b_lo, ir.BitwiseNot(m_lo)), ir.BitwiseAnd(si_lo, m_lo))};
    const IR::U32 res_hi{
        ir.BitwiseOr(ir.BitwiseAnd(b_hi, ir.BitwiseNot(m_hi)), ir.BitwiseAnd(si_hi, m_hi))};
    return PackU64(ir, res_lo, res_hi);
}

} // namespace

void LowerInt64ToInt32(IR::Program& program, const Profile& profile) {
    if (profile.support_int64) {
        return;
    }

    // Pass 1: convert U64 Phi nodes to U32x2 before rewriting consumers so loop back-edges match.
    for (IR::Block* const block : program.blocks) {
        for (IR::Inst& inst : block->Instructions()) {
            if (inst.GetOpcode() != IR::Opcode::Phi) {
                break;
            }
            if (inst.Flags<IR::Type>() != IR::Type::U64) {
                continue;
            }
            inst.SetFlags(IR::Type::U32x2);
            const size_t num_args = inst.NumArgs();
            for (size_t i = 0; i < num_args; ++i) {
                const IR::Value arg = inst.Arg(i);
                if (!arg.IsImmediate()) {
                    continue;
                }
                IR::Block* const pred = inst.PhiBlock(i);
                IR::IREmitter pred_ir{*pred, pred->end()};
                const u64 imm = arg.U64();
                inst.SetArg(i, pred_ir.CompositeConstruct(pred_ir.Imm32(static_cast<u32>(imm)),
                                                          pred_ir.Imm32(static_cast<u32>(imm >> 32))));
            }
        }
    }

    std::vector<u32> lowered_u64_buffers;
    bool has_u64_buffer_atomic = false;

    // Pass 2: lower all 64-bit integer operations into 32-bit pairs (U32x2).
    for (auto block_it = program.post_order_blocks.rbegin();
         block_it != program.post_order_blocks.rend(); ++block_it) {
        IR::Block* const block = *block_it;
        for (auto it = block->begin(); it != block->end();) {
            const auto cur_it = it;
            IR::Inst& inst = *it;
            ++it;

            IR::IREmitter ir{*block, cur_it};
            const auto op = inst.GetOpcode();

            switch (op) {
            case IR::Opcode::PackUint2x32:
                inst.ReplaceUsesWithAndRemove(inst.Arg(0));
                break;
            case IR::Opcode::UnpackUint2x32: {
                const IR::Value arg = inst.Arg(0);
                if (arg.IsImmediate()) {
                    const auto [lo, hi] = UnpackU64(ir, arg);
                    inst.ReplaceUsesWithAndRemove(PackU64(ir, lo, hi));
                } else {
                    inst.ReplaceUsesWithAndRemove(arg);
                }
                break;
            }
            case IR::Opcode::UndefU64:
                inst.ReplaceUsesWithAndRemove(PackU64(ir, ir.Imm32(0u), ir.Imm32(0u)));
                break;
            case IR::Opcode::ConvertU64U32:
                inst.ReplaceUsesWithAndRemove(PackU64(ir, IR::U32{inst.Arg(0)}, ir.Imm32(0u)));
                break;
            case IR::Opcode::SelectU64: {
                const IR::U1 cond{inst.Arg(0)};
                const auto [t_lo, t_hi] = UnpackU64(ir, inst.Arg(1));
                const auto [f_lo, f_hi] = UnpackU64(ir, inst.Arg(2));
                const IR::U32 lo{ir.Select(cond, t_lo, f_lo)};
                const IR::U32 hi{ir.Select(cond, t_hi, f_hi)};
                inst.ReplaceUsesWithAndRemove(PackU64(ir, lo, hi));
                break;
            }
            case IR::Opcode::IAdd64: {
                const auto [a_lo, a_hi] = UnpackU64(ir, inst.Arg(0));
                const auto [b_lo, b_hi] = UnpackU64(ir, inst.Arg(1));
                inst.ReplaceUsesWithAndRemove(EmitAdd64(ir, a_lo, a_hi, b_lo, b_hi));
                break;
            }
            case IR::Opcode::ISub64: {
                const auto [a_lo, a_hi] = UnpackU64(ir, inst.Arg(0));
                const auto [b_lo, b_hi] = UnpackU64(ir, inst.Arg(1));
                inst.ReplaceUsesWithAndRemove(EmitSub64(ir, a_lo, a_hi, b_lo, b_hi));
                break;
            }
            case IR::Opcode::INeg64: {
                const auto [a_lo, a_hi] = UnpackU64(ir, inst.Arg(0));
                const IR::U32 neg_lo{ir.INeg(a_lo)};
                const IR::U32 borrow{
                    ir.Select(ir.INotEqual(a_lo, ir.Imm32(0u)), ir.Imm32(1u), ir.Imm32(0u))};
                const IR::U32 neg_hi{ir.ISub(ir.INeg(a_hi), borrow)};
                inst.ReplaceUsesWithAndRemove(PackU64(ir, neg_lo, neg_hi));
                break;
            }
            case IR::Opcode::IMul64: {
                const auto [a_lo, a_hi] = UnpackU64(ir, inst.Arg(0));
                const auto [b_lo, b_hi] = UnpackU64(ir, inst.Arg(1));
                const IR::U32 lo{ir.IMul(a_lo, b_lo)};
                const IR::U32 hi_mul{ir.IMulHi(a_lo, b_lo, false)};
                const IR::U32 cross{ir.IAdd(ir.IMul(a_lo, b_hi), ir.IMul(a_hi, b_lo))};
                inst.ReplaceUsesWithAndRemove(PackU64(ir, lo, ir.IAdd(hi_mul, cross)));
                break;
            }
            case IR::Opcode::ShiftLeftLogical64: {
                const auto [lo, hi] = UnpackU64(ir, inst.Arg(0));
                inst.ReplaceUsesWithAndRemove(EmitShl64(ir, lo, hi, IR::U32{inst.Arg(1)}));
                break;
            }
            case IR::Opcode::ShiftRightLogical64: {
                const auto [lo, hi] = UnpackU64(ir, inst.Arg(0));
                inst.ReplaceUsesWithAndRemove(EmitShr64(ir, lo, hi, IR::U32{inst.Arg(1)}, false));
                break;
            }
            case IR::Opcode::ShiftRightArithmetic64: {
                const auto [lo, hi] = UnpackU64(ir, inst.Arg(0));
                inst.ReplaceUsesWithAndRemove(EmitShr64(ir, lo, hi, IR::U32{inst.Arg(1)}, true));
                break;
            }
            case IR::Opcode::BitwiseAnd64: {
                const auto [a_lo, a_hi] = UnpackU64(ir, inst.Arg(0));
                const auto [b_lo, b_hi] = UnpackU64(ir, inst.Arg(1));
                inst.ReplaceUsesWithAndRemove(
                    PackU64(ir, ir.BitwiseAnd(a_lo, b_lo), ir.BitwiseAnd(a_hi, b_hi)));
                break;
            }
            case IR::Opcode::BitwiseOr64: {
                const auto [a_lo, a_hi] = UnpackU64(ir, inst.Arg(0));
                const auto [b_lo, b_hi] = UnpackU64(ir, inst.Arg(1));
                inst.ReplaceUsesWithAndRemove(
                    PackU64(ir, ir.BitwiseOr(a_lo, b_lo), ir.BitwiseOr(a_hi, b_hi)));
                break;
            }
            case IR::Opcode::BitwiseXor64: {
                const auto [a_lo, a_hi] = UnpackU64(ir, inst.Arg(0));
                const auto [b_lo, b_hi] = UnpackU64(ir, inst.Arg(1));
                inst.ReplaceUsesWithAndRemove(
                    PackU64(ir, ir.BitwiseXor(a_lo, b_lo), ir.BitwiseXor(a_hi, b_hi)));
                break;
            }
            case IR::Opcode::BitwiseNot64: {
                const auto [lo, hi] = UnpackU64(ir, inst.Arg(0));
                inst.ReplaceUsesWithAndRemove(PackU64(ir, ir.BitwiseNot(lo), ir.BitwiseNot(hi)));
                break;
            }
            case IR::Opcode::BitFieldInsert64:
                inst.ReplaceUsesWithAndRemove(EmitBitFieldInsert64(
                    ir, inst.Arg(0), inst.Arg(1), IR::U32{inst.Arg(2)}, IR::U32{inst.Arg(3)}));
                break;
            case IR::Opcode::BitCount64: {
                const auto [lo, hi] = UnpackU64(ir, inst.Arg(0));
                inst.ReplaceUsesWithAndRemove(ir.IAdd(ir.BitCount(lo), ir.BitCount(hi)));
                break;
            }
            case IR::Opcode::FindUMsb64: {
                const auto [lo, hi] = UnpackU64(ir, inst.Arg(0));
                const IR::U1 hi_nz{ir.INotEqual(hi, ir.Imm32(0u))};
                const IR::U32 hi_msb{ir.IAdd(ir.FindUMsb(hi), ir.Imm32(32u))};
                const IR::U32 lo_msb{ir.FindUMsb(lo)};
                inst.ReplaceUsesWithAndRemove(ir.Select(hi_nz, hi_msb, lo_msb));
                break;
            }
            case IR::Opcode::FindILsb64: {
                const auto [lo, hi] = UnpackU64(ir, inst.Arg(0));
                const IR::U1 lo_nz{ir.INotEqual(lo, ir.Imm32(0u))};
                const IR::U1 hi_nz{ir.INotEqual(hi, ir.Imm32(0u))};
                const IR::U32 hi_lsb{
                    ir.Select(hi_nz, ir.IAdd(ir.FindILsb(hi), ir.Imm32(32u)), ir.Imm32(~0u))};
                inst.ReplaceUsesWithAndRemove(ir.Select(lo_nz, ir.FindILsb(lo), hi_lsb));
                break;
            }
            case IR::Opcode::IEqual64: {
                const auto [a_lo, a_hi] = UnpackU64(ir, inst.Arg(0));
                const auto [b_lo, b_hi] = UnpackU64(ir, inst.Arg(1));
                inst.ReplaceUsesWithAndRemove(
                    ir.LogicalAnd(ir.IEqual(a_lo, b_lo), ir.IEqual(a_hi, b_hi)));
                break;
            }
            case IR::Opcode::INotEqual64: {
                const auto [a_lo, a_hi] = UnpackU64(ir, inst.Arg(0));
                const auto [b_lo, b_hi] = UnpackU64(ir, inst.Arg(1));
                inst.ReplaceUsesWithAndRemove(
                    ir.LogicalOr(ir.INotEqual(a_lo, b_lo), ir.INotEqual(a_hi, b_hi)));
                break;
            }
            case IR::Opcode::ULessThan64:
            case IR::Opcode::SLessThan64: {
                const bool is_signed = op == IR::Opcode::SLessThan64;
                const auto [a_lo, a_hi] = UnpackU64(ir, inst.Arg(0));
                const auto [b_lo, b_hi] = UnpackU64(ir, inst.Arg(1));
                inst.ReplaceUsesWithAndRemove(ir.LogicalOr(
                    ir.ILessThan(a_hi, b_hi, is_signed),
                    ir.LogicalAnd(ir.IEqual(a_hi, b_hi), ir.ILessThan(a_lo, b_lo, false))));
                break;
            }
            case IR::Opcode::ULessThanEqual64:
            case IR::Opcode::SLessThanEqual64: {
                const bool is_signed = op == IR::Opcode::SLessThanEqual64;
                const auto [a_lo, a_hi] = UnpackU64(ir, inst.Arg(0));
                const auto [b_lo, b_hi] = UnpackU64(ir, inst.Arg(1));
                inst.ReplaceUsesWithAndRemove(ir.LogicalOr(
                    ir.ILessThan(a_hi, b_hi, is_signed),
                    ir.LogicalAnd(ir.IEqual(a_hi, b_hi), ir.ILessThanEqual(a_lo, b_lo, false))));
                break;
            }
            case IR::Opcode::UGreaterThan64:
            case IR::Opcode::SGreaterThan64: {
                const bool is_signed = op == IR::Opcode::SGreaterThan64;
                const auto [a_lo, a_hi] = UnpackU64(ir, inst.Arg(0));
                const auto [b_lo, b_hi] = UnpackU64(ir, inst.Arg(1));
                inst.ReplaceUsesWithAndRemove(ir.LogicalOr(
                    ir.IGreaterThan(a_hi, b_hi, is_signed),
                    ir.LogicalAnd(ir.IEqual(a_hi, b_hi), ir.IGreaterThan(a_lo, b_lo, false))));
                break;
            }
            case IR::Opcode::UGreaterThanEqual64:
            case IR::Opcode::SGreaterThanEqual64: {
                const bool is_signed = op == IR::Opcode::SGreaterThanEqual64;
                const auto [a_lo, a_hi] = UnpackU64(ir, inst.Arg(0));
                const auto [b_lo, b_hi] = UnpackU64(ir, inst.Arg(1));
                inst.ReplaceUsesWithAndRemove(ir.LogicalOr(
                    ir.IGreaterThan(a_hi, b_hi, is_signed),
                    ir.LogicalAnd(ir.IEqual(a_hi, b_hi), ir.IGreaterThanEqual(a_lo, b_lo, false))));
                break;
            }
            case IR::Opcode::LoadBufferU64: {
                const IR::Value handle = inst.Arg(0);
                const IR::U32 addr32{ir.ShiftLeftLogical(IR::U32{inst.Arg(1)}, ir.Imm32(1u))};
                const IR::Value loaded =
                    ir.LoadBufferU32(2, handle, addr32, inst.Flags<IR::BufferInstInfo>());
                if (handle.IsImmediate()) {
                    lowered_u64_buffers.push_back(handle.U32());
                }
                inst.ReplaceUsesWithAndRemove(loaded);
                break;
            }
            case IR::Opcode::StoreBufferU64: {
                const IR::Value handle = inst.Arg(0);
                const IR::U32 addr32{ir.ShiftLeftLogical(IR::U32{inst.Arg(1)}, ir.Imm32(1u))};
                const auto [lo, hi] = UnpackU64(ir, inst.Arg(2));
                ir.StoreBufferU32(2, handle, addr32, PackU64(ir, lo, hi),
                                  inst.Flags<IR::BufferInstInfo>());
                if (handle.IsImmediate()) {
                    lowered_u64_buffers.push_back(handle.U32());
                }
                inst.Invalidate();
                break;
            }
            case IR::Opcode::LoadSharedU64: {
                const IR::U32 offset{inst.Arg(0)};
                const IR::U32 lo{ir.LoadShared(32, false, offset)};
                const IR::U32 hi{ir.LoadShared(32, false, ir.IAdd(offset, ir.Imm32(4u)))};
                inst.ReplaceUsesWithAndRemove(PackU64(ir, lo, hi));
                break;
            }
            case IR::Opcode::WriteSharedU64: {
                const IR::U32 offset{inst.Arg(0)};
                const auto [lo, hi] = UnpackU64(ir, inst.Arg(1));
                ir.WriteShared(32, lo, offset);
                ir.WriteShared(32, hi, ir.IAdd(offset, ir.Imm32(4u)));
                inst.Invalidate();
                break;
            }
            case IR::Opcode::BallotFindLsb:
            case IR::Opcode::InverseBallot: {
                if (inst.Arg(0).IsImmediate()) {
                    const auto [lo, hi] = UnpackU64(ir, inst.Arg(0));
                    inst.SetArg(0, PackU64(ir, lo, hi));
                }
                break;
            }
            case IR::Opcode::Memtime:
                if (profile.supports_shader_subgroup_clock) {
                    LOG_WARNING(Render_Recompiler,
                                "Shader {:#x} uses Memtime without shaderInt64; returning constant",
                                program.info.pgm_hash);
                }
                inst.ReplaceUsesWithAndRemove(PackU64(ir, ir.Imm32(1u), ir.Imm32(0u)));
                break;
            case IR::Opcode::BufferAtomicIAdd64:
            case IR::Opcode::BufferAtomicSMin64:
            case IR::Opcode::BufferAtomicUMin64:
            case IR::Opcode::BufferAtomicSMax64:
            case IR::Opcode::BufferAtomicUMax64:
                has_u64_buffer_atomic = true;
                LOG_ERROR(Render_Recompiler,
                          "Shader {:#x} uses {} which cannot be lowered without shaderInt64",
                          program.info.pgm_hash, op);
                break;
            case IR::Opcode::SharedAtomicIAdd64:
            case IR::Opcode::SharedAtomicISub64:
            case IR::Opcode::SharedAtomicSMin64:
            case IR::Opcode::SharedAtomicUMin64:
            case IR::Opcode::SharedAtomicSMax64:
            case IR::Opcode::SharedAtomicUMax64:
            case IR::Opcode::SharedAtomicInc64:
            case IR::Opcode::SharedAtomicDec64:
            case IR::Opcode::SharedAtomicAnd64:
            case IR::Opcode::SharedAtomicOr64:
            case IR::Opcode::SharedAtomicXor64:
            case IR::Opcode::SharedAtomicCmpSwap64:
                LOG_ERROR(Render_Recompiler,
                          "Shader {:#x} uses {} which cannot be lowered without shaderInt64",
                          program.info.pgm_hash, op);
                break;
            default:
                break;
            }
        }
    }

    if (!has_u64_buffer_atomic) {
        for (const u32 idx : lowered_u64_buffers) {
            if (idx < program.info.buffers.size()) {
                auto& used = program.info.buffers[idx].used_types;
                used = static_cast<IR::Type>(static_cast<u32>(used) &
                                             ~static_cast<u32>(IR::Type::U64));
                used |= IR::Type::U32;
            }
        }
    }
}

} // namespace Shader::Optimization
