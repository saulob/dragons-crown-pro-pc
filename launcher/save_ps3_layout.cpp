#include "save_ps3_layout.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <iterator>

#include "save_data.h"
#include "save_ps3.h"

namespace dcp {
namespace {

constexpr size_t kSlotBase = 0x50;
constexpr size_t kTrailerOffset = kDataSlotStride * kDataSlotCount + kSlotBase;
constexpr size_t kHeaderTableOffset = 8;

// Version, counts and the fixed values the Pro game writes in its own header. PS3 1.09 writes the same table (big-endian)
// for version 38; a version-36 file differs only in the first three words.
constexpr std::array<uint32_t, 18> kProHeaderTable = {38, 660, 979, 0x56, 0x3B, 1, 3, 7, 8, 3, 0x45, 1, 1, 0x42, 0x90, 1, 1, 1};
constexpr std::array<uint32_t, 3> kV36HeaderHead = {kPs3LayoutV36, 490, 532};

static_assert(kPs3RecordBase == kCharacterOffset + 0xD0);
static_assert(kPs3V38BlockBegin == kPs3RecordBase + 74 * kCharacterStride);
static_assert(kPs3V38BlockEnd == kPs3V38BlockBegin + 74 * 0x16A);
static_assert(kPs3RecordBase + kPs3RecordCount * kCharacterStride < kSlotBase + kDataSlotStride);

// Version 38, record fields: Pro's reader reads these four for that version (its flag +0x24 clear) and skips them for 36.
// They follow the difficulty byte at +0x21A9; version-36 files hold the 0xCC fill there.
struct RecordField {
    size_t offset;
    Ps3Kind kind;
};

constexpr RecordField kV38RecordFields[] = {{0x21AA, Ps3Kind::kByte}, {0x21AB, Ps3Kind::kByte}, {0x21C9, Ps3Kind::kByte}, {0x21CA, Ps3Kind::kU16}};
constexpr uint8_t kV36Fill = 0xCC;

struct TrailerField {
    size_t offset;
    Ps3Kind kind;
    size_t count;
};

constexpr TrailerField kTrailer[] = {
    {0x00, Ps3Kind::kByte, 59},
    {0x3B, Ps3Kind::kByte, 6},
    {0x44, Ps3Kind::kU32, 1},
    {0x48, Ps3Kind::kByte, 2},
};

constexpr Ps3LayoutNode Leaf(Ps3Kind kind, uint16_t padding = 0) { return {Ps3Op::kLeaf, kind, padding, 0}; }
constexpr Ps3LayoutNode Repeat(uint16_t count, uint16_t body) { return {Ps3Op::kRepeat, Ps3Kind::kByte, count, body}; }

constexpr Ps3LayoutNode kSlotProgram[] = {
    Repeat(4, 1),
    Leaf(Ps3Kind::kU32),
    Repeat(7, 1),
    Leaf(Ps3Kind::kU16),
    Repeat(11, 1),
    Leaf(Ps3Kind::kByte),
    Repeat(69, 1),
    Leaf(Ps3Kind::kBool),
    Leaf(Ps3Kind::kU16, 2),
    Repeat(7, 2),
    Leaf(Ps3Kind::kU32, 2),
    Leaf(Ps3Kind::kU16),
    Leaf(Ps3Kind::kU32, 2),
    Repeat(499, 8),
    Leaf(Ps3Kind::kItemBits),
    Repeat(2, 1),
    Leaf(Ps3Kind::kU32),
    Repeat(8, 1),
    Leaf(Ps3Kind::kByte),
    Repeat(8, 2),
    Leaf(Ps3Kind::kU16),
    Leaf(Ps3Kind::kU32, 2),
    Leaf(Ps3Kind::kItemBits),
    Repeat(2, 1),
    Leaf(Ps3Kind::kU32),
    Repeat(8, 1),
    Leaf(Ps3Kind::kByte),
    Repeat(78, 60),
    Repeat(5, 1),
    Leaf(Ps3Kind::kU32),
    Repeat(9, 1),
    Leaf(Ps3Kind::kU16),
    Repeat(4, 1),
    Leaf(Ps3Kind::kByte),
    Leaf(Ps3Kind::kU32, 2),
    Leaf(Ps3Kind::kU16),
    Repeat(66, 1),
    Leaf(Ps3Kind::kByte),
    Repeat(144, 1),
    Leaf(Ps3Kind::kBool),
    Repeat(8, 1),
    Leaf(Ps3Kind::kByte),
    Repeat(2, 1),
    Leaf(Ps3Kind::kU32),
    Repeat(34, 1),
    Leaf(Ps3Kind::kByte),
    Leaf(Ps3Kind::kByte, 2),
    Repeat(3, 5),
    Leaf(Ps3Kind::kByte),
    Leaf(Ps3Kind::kByte),
    Leaf(Ps3Kind::kByte),
    Leaf(Ps3Kind::kByte),
    Leaf(Ps3Kind::kByte),
    Repeat(8, 5),
    Leaf(Ps3Kind::kByte),
    Leaf(Ps3Kind::kByte),
    Leaf(Ps3Kind::kByte),
    Leaf(Ps3Kind::kByte),
    Leaf(Ps3Kind::kU16),
    Repeat(9, 17),
    Repeat(9, 8),
    Repeat(8, 2),
    Leaf(Ps3Kind::kU16),
    Leaf(Ps3Kind::kU32, 2),
    Leaf(Ps3Kind::kItemBits),
    Repeat(2, 1),
    Leaf(Ps3Kind::kU32),
    Repeat(8, 1),
    Leaf(Ps3Kind::kByte),
    Repeat(8, 2),
    Leaf(Ps3Kind::kU16),
    Leaf(Ps3Kind::kU32, 2),
    Leaf(Ps3Kind::kItemBits),
    Repeat(2, 1),
    Leaf(Ps3Kind::kU32),
    Repeat(20, 1),
    Leaf(Ps3Kind::kByte),
    Leaf(Ps3Kind::kU32),
    Repeat(240, 1),
    Leaf(Ps3Kind::kU16),
    Repeat(90, 1),
    Leaf(Ps3Kind::kByte),
    Leaf(Ps3Kind::kU32, 2),
    Repeat(5, 1),
    Leaf(Ps3Kind::kU32),
    Repeat(5, 1),
    Leaf(Ps3Kind::kByte),
    Leaf(Ps3Kind::kU32, 3),
    Repeat(9, 1),
    Leaf(Ps3Kind::kU32),
    Repeat(4, 1),
    Leaf(Ps3Kind::kBool),
    Repeat(3, 2),
    Leaf(Ps3Kind::kByte),
    Leaf(Ps3Kind::kByte),
    Repeat(4, 2),
    Leaf(Ps3Kind::kByte),
    Leaf(Ps3Kind::kU16, 1),
    Repeat(14, 1),
    Leaf(Ps3Kind::kByte),
    Leaf(Ps3Kind::kU16),
    Repeat(5, 1),
    Leaf(Ps3Kind::kByte),
    Leaf(Ps3Kind::kU32, 1),
    Repeat(2, 1),
    Leaf(Ps3Kind::kU32),
    Repeat(2, 1),
    Leaf(Ps3Kind::kByte),
    Leaf(Ps3Kind::kU16, 2),
    Repeat(7, 2),
    Leaf(Ps3Kind::kU32, 2),
    Leaf(Ps3Kind::kU16),
    Leaf(Ps3Kind::kU32, 2),
    Repeat(19, 8),
    Leaf(Ps3Kind::kItemBits),
    Repeat(2, 1),
    Leaf(Ps3Kind::kU32),
    Repeat(8, 1),
    Leaf(Ps3Kind::kByte),
    Repeat(8, 2),
    Leaf(Ps3Kind::kU16),
    Leaf(Ps3Kind::kU32, 2),
    Leaf(Ps3Kind::kItemBits),
    Repeat(2, 1),
    Leaf(Ps3Kind::kU32),
    Repeat(8, 1),
    Leaf(Ps3Kind::kByte),
};

uint32_t ReadBe32(std::span<const uint8_t> bytes, size_t at) {
    return uint32_t(bytes[at]) << 24 | uint32_t(bytes[at + 1]) << 16 | uint32_t(bytes[at + 2]) << 8 | bytes[at + 3];
}

void WriteLe32(std::span<uint8_t> bytes, size_t at, uint32_t value) {
    for (size_t i = 0; i < 4; ++i) bytes[at + i] = uint8_t(value >> (8 * i));
}

uint32_t ItemBitsToPro(uint32_t ps3) {
    const uint32_t occupant = ps3 >> 7;
    const uint32_t kind = (ps3 >> 3) & 0xF;
    const uint32_t flag_a = (ps3 >> 2) & 1;
    const uint32_t flag_b = (ps3 >> 1) & 1;
    const uint32_t flag_c = ps3 & 1;
    return occupant | kind << 25 | flag_a << 29 | flag_b << 30 | flag_c << 31;
}

void ConvertField(std::span<const uint8_t> from, std::span<uint8_t> to, size_t at, Ps3Kind kind) {
    switch (kind) {
    case Ps3Kind::kByte: to[at] = from[at]; break;
    case Ps3Kind::kBool: to[at] = from[at] != 0 ? 1 : 0; break;
    case Ps3Kind::kU16:
        to[at] = from[at + 1];
        to[at + 1] = from[at];
        break;
    case Ps3Kind::kU32: WriteLe32(to, at, ReadBe32(from, at)); break;
    case Ps3Kind::kItemBits: WriteLe32(to, at, ItemBitsToPro(ReadBe32(from, at))); break;
    }
}

template <class Visit>
size_t Run(size_t begin, size_t end, size_t offset, const Visit& visit) {
    while (begin < end) {
        const Ps3LayoutNode& node = kSlotProgram[begin];
        if (node.op == Ps3Op::kLeaf) {
            offset += node.value;
            visit(offset, node.kind);
            offset += Ps3KindWidth(node.kind);
            ++begin;
            continue;
        }
        const size_t body_begin = begin + 1;
        const size_t body_end = body_begin + node.body;
        for (uint16_t i = 0; i < node.value; ++i) offset = Run(body_begin, body_end, offset, visit);
        begin = body_end;
    }
    return offset;
}

bool InV38Block(size_t offset) { return offset >= kPs3V38BlockBegin && offset < kPs3V38BlockEnd; }

// Version 38: the version-36 program without its fields inside the block, merged in offset order with the record fields
// outside the block and with the block's 16-bit words. None of the three overlaps another.
template <class Visit>
void RunV38(const Visit& visit) {
    size_t record = 0, field = 0;
    bool block_done = false;
    const auto next_record_field = [&]() -> size_t {
        while (record < kPs3RecordCount) {
            const size_t at = kPs3RecordBase + record * kCharacterStride + kV38RecordFields[field].offset;
            if (!InV38Block(at)) return at;
            if (++field == std::size(kV38RecordFields)) field = 0, ++record;
        }
        return SIZE_MAX;
    };
    const auto insert_before = [&](size_t limit) {
        for (;;) {
            const size_t at = next_record_field();
            const size_t block = block_done ? SIZE_MAX : kPs3V38BlockBegin;
            if (std::min(at, block) >= limit) return;
            if (block < at) {
                for (size_t word = kPs3V38BlockBegin; word < kPs3V38BlockEnd; word += 2) visit(word, Ps3Kind::kU16);
                block_done = true;
                continue;
            }
            visit(at, kV38RecordFields[field].kind);
            if (++field == std::size(kV38RecordFields)) field = 0, ++record;
        }
    };
    Run(0, std::size(kSlotProgram), kSlotBase, [&](size_t offset, Ps3Kind kind) {
        if (InV38Block(offset)) return;
        insert_before(offset);
        visit(offset, kind);
    });
    insert_before(SIZE_MAX);
}

template <class Visit>
bool RunLayout(uint32_t version, const Visit& visit) {
    if (version == kPs3LayoutV36) {
        Run(0, std::size(kSlotProgram), kSlotBase, visit);
        return true;
    }
    if (version == kPs3LayoutV38) {
        RunV38(visit);
        return true;
    }
    return false;
}

bool HeaderMatches(std::span<const uint8_t> ps3, uint32_t version) {
    for (size_t i = 0; i < kProHeaderTable.size(); ++i) {
        const uint32_t expected = version == kPs3LayoutV36 && i < kV36HeaderHead.size() ? kV36HeaderHead[i] : kProHeaderTable[i];
        if (ReadBe32(ps3, kHeaderTableOffset + 4 * i) != expected) return false;
    }
    return true;
}

// A version-38 game writes its record fields in every record; a file in which every one of them still holds the
// version-36 fill is an older body under a version-38 header.
bool HasV38RecordFields(std::span<const uint8_t> ps3) {
    for (size_t slot = 0; slot < kDataSlotCount; ++slot) {
        for (size_t record = 0; record < kPs3RecordCount; ++record) {
            for (const RecordField& field : kV38RecordFields) {
                const size_t at = kPs3RecordBase + record * kCharacterStride + field.offset;
                if (InV38Block(at)) continue;
                for (size_t i = 0; i < Ps3KindWidth(field.kind); ++i) {
                    if (ps3[slot * kDataSlotStride + at + i] != kV36Fill) return true;
                }
            }
        }
    }
    return false;
}

} // namespace

size_t Ps3KindWidth(Ps3Kind kind) {
    switch (kind) {
    case Ps3Kind::kByte:
    case Ps3Kind::kBool: return 1;
    case Ps3Kind::kU16: return 2;
    case Ps3Kind::kU32:
    case Ps3Kind::kItemBits: return 4;
    }
    return 1;
}

std::span<const Ps3LayoutNode> Ps3SlotProgram() { return kSlotProgram; }

bool ForEachPs3SlotField(const std::function<void(size_t, Ps3Kind)>& visit, uint32_t layout_version) {
    return RunLayout(layout_version, visit);
}

const char* Ps3LayoutCheckKey(Ps3LayoutCheck check) {
    switch (check) {
    case Ps3LayoutCheck::kNotChecked: return "not-checked";
    case Ps3LayoutCheck::kSupported: return "supported";
    case Ps3LayoutCheck::kInvalidPlaintext: return "invalid-plaintext";
    case Ps3LayoutCheck::kUnsupportedVersion: return "unsupported-version";
    case Ps3LayoutCheck::kHeaderMismatch: return "header-mismatch";
    case Ps3LayoutCheck::kStructureMismatch: return "structure-mismatch";
    }
    return "unknown";
}

Ps3LayoutCheck CheckPs3Layout(std::span<const uint8_t> ps3) {
    if (!InspectPs3Plaintext(ps3).valid()) return Ps3LayoutCheck::kInvalidPlaintext;
    const uint32_t version = ReadBe32(ps3, kHeaderTableOffset);
    if (std::find(kPs3SupportedLayouts.begin(), kPs3SupportedLayouts.end(), version) == kPs3SupportedLayouts.end()) {
        return Ps3LayoutCheck::kUnsupportedVersion;
    }
    if (!HeaderMatches(ps3, version)) return Ps3LayoutCheck::kHeaderMismatch;
    if (version == kPs3LayoutV38 && !HasV38RecordFields(ps3)) return Ps3LayoutCheck::kStructureMismatch;
    return Ps3LayoutCheck::kSupported;
}

bool ConvertPs3ToPro(std::span<const uint8_t> ps3, std::vector<uint8_t>& out, Ps3ConvertReport& report) {
    report = {};
    out.clear();
    report.check = CheckPs3Layout(ps3);
    if (report.check != Ps3LayoutCheck::kInvalidPlaintext) report.source_version = ReadBe32(ps3, kHeaderTableOffset);
    if (report.check != Ps3LayoutCheck::kSupported) return false;

    std::vector<uint8_t> pro(kSaveFileSize, 0);
    std::memcpy(pro.data() + kSaveMagicOffset, "DCSD", 4);
    for (size_t i = 0; i < kProHeaderTable.size(); ++i) WriteLe32(pro, kHeaderTableOffset + 4 * i, kProHeaderTable[i]);

    size_t typed_bytes = 0;
    const auto convert_slot_field = [&](size_t offset, Ps3Kind kind) {
        ConvertField(ps3, pro, offset, kind);
        typed_bytes += Ps3KindWidth(kind);
        ++report.converted_fields;
    };
    for (size_t slot = 0; slot < kDataSlotCount; ++slot) {
        const size_t base = slot * kDataSlotStride;
        const auto shifted = [&](size_t offset, Ps3Kind kind) { convert_slot_field(base + offset, kind); };
        RunLayout(report.source_version, shifted);
    }
    for (const TrailerField& field : kTrailer) {
        for (size_t i = 0; i < field.count; ++i) convert_slot_field(kTrailerOffset + field.offset + i * Ps3KindWidth(field.kind), field.kind);
    }
    report.padding_bytes = kSaveFileSize - kSlotBase - typed_bytes;

    WriteLe32(pro, kSaveCrcOffset, SaveCrc32(pro));
    out = std::move(pro);
    report.converted = true;
    return true;
}

} // namespace dcp
