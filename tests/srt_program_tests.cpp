// SPDX-License-Identifier: GPL-2.0-or-later
// Headless tests of the portable SRT walker program (the non-x86 replacement of the JIT walker).
#include "shader_recompiler/ir/passes/srt_program.h"

#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace {

using Shader::Srt::Op;

int failures;

#define CHECK(condition)                                                                \
    do {                                                                                \
        if (!(condition)) {                                                             \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);   \
            ++failures;                                                                 \
        }                                                                               \
    } while (0)

constexpr std::uint32_t O(Op op) {
    return static_cast<std::uint32_t>(op);
}

std::vector<std::uint32_t> Program(std::uint32_t flat_dwords, std::initializer_list<std::uint32_t> body) {
    std::vector<std::uint32_t> program{0, flat_dwords};
    program.insert(program.end(), body);
    program[0] = static_cast<std::uint32_t>(program.size());
    return program;
}

// Guest memory of the test: one window at a 48-bit address; everything else is unreadable.
constexpr std::uint64_t kBase = 0x123400000000ull;
constexpr std::uint64_t kUserData = 0x777700000000ull;

struct Memory {
    std::uint8_t guest[256]{};
    std::uint32_t user_data[16]{};

    bool Read(std::uint64_t address, void* out, std::size_t size) const {
        if (address >= kBase && address + size <= kBase + sizeof(guest)) {
            std::memcpy(out, guest + (address - kBase), size);
            return true;
        }
        if (address >= kUserData && address + size <= kUserData + sizeof(user_data)) {
            std::memcpy(out, reinterpret_cast<const std::uint8_t*>(user_data) + (address - kUserData), size);
            return true;
        }
        return false;
    }
    void Put64(std::size_t offset, std::uint64_t value) { std::memcpy(guest + offset, &value, 8); }
    void Put32(std::size_t offset, std::uint32_t value) { std::memcpy(guest + offset, &value, 4); }
};

bool Run(const std::vector<std::uint32_t>& program, const Memory& memory, std::vector<std::uint32_t>& flat) {
    return Shader::Srt::Interpret(
        program.data(), program.size(), kUserData, [&](std::uint32_t i) { return flat[i]; },
        [&](std::uint32_t i, std::uint32_t value) { flat[i] = value; },
        [&](std::uint64_t address, void* out, std::size_t size) { return memory.Read(address, out, size); });
}

void TestPointerChain() {
    Memory memory;
    // user_data[2..3] -> table with a dword at 1 and a child pointer at dword 2, upper 16 bits set.
    const std::uint64_t table = kBase | 0xABCD000000000000ull;
    std::memcpy(&memory.user_data[2], &table, 8);
    memory.Put32(4, 0x11111111);
    memory.Put64(8, kBase + 64);
    memory.Put32(64 + 12, 0x22222222);
    std::vector<std::uint32_t> flat(20, 0xEEEEEEEE);
    const auto program = Program(20, {O(Op::Imm), 2, O(Op::Enter),
                                      O(Op::Imm), 1, O(Op::Copy), 16,
                                      O(Op::Imm), 2, O(Op::Enter),
                                      O(Op::Imm), 3, O(Op::Copy), 17,
                                      O(Op::Leave),
                                      O(Op::Imm), 1, O(Op::Copy), 18,
                                      O(Op::Leave)});
    CHECK(Shader::Srt::Validate(program.data(), program.size()));
    CHECK(Run(program, memory, flat));
    CHECK(flat[16] == 0x11111111);
    CHECK(flat[17] == 0x22222222);
    CHECK(flat[18] == 0x11111111);
    CHECK(flat[19] == 0xEEEEEEEE);
}

std::uint32_t Evaluate(std::initializer_list<std::uint32_t> expression) {
    // Evaluates into a dword offset and copies from the table, whose dword n holds n.
    Memory memory;
    const std::uint64_t table = kBase;
    std::memcpy(&memory.user_data[0], &table, 8);
    for (std::uint32_t i = 0; i < 64; ++i) memory.Put32(i * 4, i);
    std::vector<std::uint32_t> body{O(Op::Imm), 0, O(Op::Enter)};
    body.insert(body.end(), expression);
    body.insert(body.end(), {O(Op::Copy), 16, O(Op::Leave)});
    std::vector<std::uint32_t> program{0, 17};
    program.insert(program.end(), body.begin(), body.end());
    program[0] = static_cast<std::uint32_t>(program.size());
    std::vector<std::uint32_t> flat(17, 0);
    flat[5] = 9; // an earlier load, read back by Op::Load
    CHECK(Run(program, memory, flat));
    return flat[16];
}

void TestArithmetic() {
    CHECK(Evaluate({O(Op::Imm), 7, O(Op::Imm), 5, O(Op::Add)}) == 12);
    CHECK(Evaluate({O(Op::Imm), 7, O(Op::Imm), 5, O(Op::Sub)}) == 2);
    CHECK(Evaluate({O(Op::Imm), 7, O(Op::Imm), 5, O(Op::Mul)}) == 35);
    CHECK(Evaluate({O(Op::Imm), 3, O(Op::Imm), 34, O(Op::Shl)}) == 12);
    CHECK(Evaluate({O(Op::Imm), 48, O(Op::Imm), 3, O(Op::Shr)}) == 6);
    CHECK(Evaluate({O(Op::Imm), 12, O(Op::Imm), 10, O(Op::And)}) == 8);
    CHECK(Evaluate({O(Op::Imm), 12, O(Op::Imm), 3, O(Op::Or)}) == 15);
    CHECK(Evaluate({O(Op::Imm), 12, O(Op::Imm), 10, O(Op::Xor)}) == 6);
    CHECK(Evaluate({O(Op::Imm), 0xFFFFFFF0u, O(Op::Not)}) == 15);
    CHECK(Evaluate({O(Op::Imm), 9, O(Op::Imm), 4, O(Op::UMin)}) == 4);
    CHECK(Evaluate({O(Op::Imm), 9, O(Op::Imm), 4, O(Op::UMax)}) == 9);
    CHECK(Evaluate({O(Op::Imm), 0xF50, O(Op::Imm), 4, O(Op::Imm), 4, O(Op::Extract)}) == 5);
    CHECK(Evaluate({O(Op::Load), 5, O(Op::Imm), 1, O(Op::Add)}) == 10);
}

void TestUnreadableMemory() {
    Memory memory; // user_data pointer stays null
    std::vector<std::uint32_t> flat(17, 0xEEEEEEEE);
    const auto program = Program(17, {O(Op::Imm), 0, O(Op::Enter), O(Op::Imm), 4, O(Op::Copy), 16, O(Op::Leave)});
    CHECK(Run(program, memory, flat));
    CHECK(flat[16] == 0);
}

void TestMalformedPrograms() {
    const auto rejects = [](const std::vector<std::uint32_t>& program) {
        return !Shader::Srt::Validate(program.data(), program.size());
    };
    CHECK(rejects(Program(17, {O(Op::Leave)})));
    CHECK(rejects(Program(17, {O(Op::Imm)})));
    CHECK(rejects(Program(17, {O(Op::Add)})));
    CHECK(rejects(Program(17, {O(Op::Imm), 0, O(Op::Copy), 17})));
    CHECK(rejects(Program(17, {O(Op::Load), 17, O(Op::Copy), 16})));
    CHECK(rejects(Program(17, {O(Op::Imm), 0, O(Op::Enter)})));
    CHECK(rejects(Program(17, {O(Op::Count)})));
    CHECK(rejects({3, 17}));
    std::vector<std::uint32_t> deep{0, 17};
    for (std::size_t i = 0; i <= Shader::Srt::kMaxValues; ++i) deep.insert(deep.end(), {O(Op::Imm), 1});
    deep[0] = static_cast<std::uint32_t>(deep.size());
    CHECK(rejects(deep));
}

} // namespace

int main() {
    TestPointerChain();
    TestArithmetic();
    TestUnreadableMemory();
    TestMalformedPrograms();
    if (failures) {
        std::fprintf(stderr, "SRT program tests: %d failure(s)\n", failures);
        return 1;
    }
    std::puts("SRT program tests: all passed");
    return 0;
}
