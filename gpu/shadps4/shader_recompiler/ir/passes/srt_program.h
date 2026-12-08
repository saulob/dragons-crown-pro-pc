// SPDX-License-Identifier: GPL-2.0-or-later
// dcp: the SRT walker as a portable program, for hosts that cannot run the x86 one that
// flatten_extended_userdata_pass.cpp generates. Layout: [word count, flat dwords, operations...].
#pragma once

#include <cstddef>
#include <cstdint>

namespace Shader::Srt {

// Imm, Load and Copy are followed by one operand word. Arithmetic is 32-bit and matches the x86 walker:
// shift and extract counts use their low five bits.
enum class Op : std::uint32_t {
    Imm,  // push operand
    Load, // push flat[operand]
    Add,
    Sub,
    Mul,
    Shl,
    Shr,
    And,
    Or,
    Xor,
    Not,
    UMin,
    UMax,
    Extract, // value, offset, count
    Enter,   // pop a dword offset: base = the 48-bit pointer stored at base + offset
    Leave,
    Copy, // pop a dword offset: flat[operand] = the dword at base + offset
    Count,
};

inline constexpr std::size_t kHeaderWords = 2;
inline constexpr std::size_t kMaxValues = 64;
inline constexpr std::size_t kMaxPointers = 32;

/// read(address, destination, bytes) returns false for unreadable memory, which then reads as zero.
/// False when the program is malformed; nothing past its declared flat size is ever touched.
template <typename Load, typename Store, typename Read>
bool Interpret(const std::uint32_t* program, std::size_t words, std::uint64_t root, Load&& load,
               Store&& store, Read&& read) {
    if (!program || words < kHeaderWords || program[0] != words) {
        return false;
    }
    const std::uint32_t flat_dwords = program[1];
    std::uint32_t values[kMaxValues];
    std::uint64_t pointers[kMaxPointers];
    std::size_t depth = 0, level = 0;
    std::uint64_t base = root;
    for (std::size_t at = kHeaderWords; at < words;) {
        const Op op = static_cast<Op>(program[at++]);
        const bool has_operand = op == Op::Imm || op == Op::Load || op == Op::Copy;
        if (op >= Op::Count || (has_operand && at >= words)) {
            return false;
        }
        const std::uint32_t operand = has_operand ? program[at++] : 0;
        const std::size_t needed = op == Op::Imm || op == Op::Load || op == Op::Leave ? 0
                                   : op == Op::Not || op == Op::Enter || op == Op::Copy ? 1
                                   : op == Op::Extract                                  ? 3
                                                                                        : 2;
        if (depth < needed || ((op == Op::Imm || op == Op::Load) && depth == kMaxValues)) {
            return false;
        }
        switch (op) {
        case Op::Imm:
            values[depth++] = operand;
            break;
        case Op::Load:
            if (operand >= flat_dwords) {
                return false;
            }
            values[depth++] = load(operand);
            break;
        case Op::Not:
            values[depth - 1] = ~values[depth - 1];
            break;
        case Op::Extract: {
            const std::uint32_t count = values[--depth];
            const std::uint32_t offset = values[--depth];
            values[depth - 1] = (values[depth - 1] >> (offset & 31)) &
                                ((std::uint32_t{1} << (count & 31)) - 1);
            break;
        }
        case Op::Enter: {
            if (level == kMaxPointers) {
                return false;
            }
            const std::uint32_t offset = values[--depth] << 2;
            std::uint64_t pointer = 0;
            if (!read(base + offset, &pointer, sizeof(pointer))) {
                pointer = 0;
            }
            pointers[level++] = base;
            base = pointer & 0xFFFFFFFFFFFFull;
            break;
        }
        case Op::Leave:
            if (!level) {
                return false;
            }
            base = pointers[--level];
            break;
        case Op::Copy: {
            if (operand >= flat_dwords) {
                return false;
            }
            const std::uint32_t offset = values[--depth] << 2;
            std::uint32_t value = 0;
            if (!read(base + offset, &value, sizeof(value))) {
                value = 0;
            }
            store(operand, value);
            break;
        }
        default: {
            const std::uint32_t b = values[--depth];
            std::uint32_t& a = values[depth - 1];
            switch (op) {
            case Op::Add:
                a += b;
                break;
            case Op::Sub:
                a -= b;
                break;
            case Op::Mul:
                a *= b;
                break;
            case Op::Shl:
                a <<= b & 31;
                break;
            case Op::Shr:
                a >>= b & 31;
                break;
            case Op::And:
                a &= b;
                break;
            case Op::Or:
                a |= b;
                break;
            case Op::Xor:
                a ^= b;
                break;
            case Op::UMin:
                a = a < b ? a : b;
                break;
            case Op::UMax:
                a = a > b ? a : b;
                break;
            default:
                return false;
            }
            break;
        }
        }
    }
    return depth == 0 && level == 0;
}

inline bool Validate(const std::uint32_t* program, std::size_t words) {
    return Interpret(
        program, words, 0, [](std::uint32_t) { return std::uint32_t{0}; },
        [](std::uint32_t, std::uint32_t) {},
        [](std::uint64_t, void*, std::size_t) { return false; });
}

} // namespace Shader::Srt
