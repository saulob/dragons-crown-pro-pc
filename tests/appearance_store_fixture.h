// A synthetic character_appearance.dat in the layout a Summer Collection launcher writes (store version 3): seven looks
// over three titles, hidden parts, part colours, four looks wearing the Summer costume and one keeping per-costume
// colours. It has the shape of the store that made the launcher without costumes refuse the whole file ("customization
// file version 3 is not supported") and show Base Color alone; every value in it is made up.
//
// It is encoded here byte by byte, apart from CustomStore, so reading it and writing it back checks the format itself.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace dcp::fixture {

struct SyntheticStore {
    std::vector<uint8_t> bytes;
    std::vector<size_t> records; // offset of each record, in file order
};

// Record by record (key: title|folder|DATA slot|character slot|class):
//  1 CUSA10454|SAVEDATA00|1|3|2  Elf, base 2: hood hidden
//  2 CUSA10454|SAVEDATA00|0|6|0  Fighter, base 1: crest_accent #2184C6, helmet and horns hidden, shield_accent #E07A10
//  3 CUSA07001|SAVEDATA00|1|2|4  Sorceress, base 3: hair #3C50D8
//  4 CUSA10209|SAVEDATA00|0|7|4  Sorceress, base 0: costume summer
//  5 CUSA10209|SAVEDATA00|0|8|0  Fighter, base 4: costume summer, its colours kept (variant 1, top #5AA03C)
//  6 CUSA10209|SAVEDATA00|0|9|1  Amazon, base 1: costume summer
//  7 CUSA10209|SAVEDATA00|0|10|2 Elf, base 2: costume summer
inline SyntheticStore SummerStoreV3() {
    SyntheticStore store;
    std::vector<uint8_t>& out = store.bytes;
    const auto u8 = [&](uint8_t value) { out.push_back(value); };
    const auto u32 = [&](uint32_t value) {
        for (int i = 0; i < 4; ++i) out.push_back(uint8_t(value >> (8 * i)));
    };
    const auto text = [&](std::string_view value) {
        out.push_back(uint8_t(value.size()));
        out.insert(out.end(), value.begin(), value.end());
    };
    // flags: 1 colour, 2 hidden; the colour bytes are written either way
    const auto part = [&](std::string_view key, uint8_t flags, uint8_t r, uint8_t g, uint8_t b) {
        text(key);
        out.insert(out.end(), {flags, r, g, b});
    };
    const auto record = [&](std::string_view key, uint8_t base, uint8_t parts) {
        store.records.push_back(out.size());
        text(key);
        u8(1); // enabled
        u8(base);
        u8(parts);
    };
    const auto original_outfit = [&] { text(""); u8(0); }; // version 3 tail: no costume, no kept colours

    out = {'D', 'C', 'C', 'A'};
    u32(3);
    u32(7);
    record("CUSA10454|SAVEDATA00|1|3|2", 2, 1);
    part("hood", 2, 0, 0, 0);
    original_outfit();
    record("CUSA10454|SAVEDATA00|0|6|0", 1, 4);
    part("crest_accent", 1, 0x21, 0x84, 0xc6);
    part("helmet", 2, 0, 0, 0);
    part("horns", 2, 0, 0, 0);
    part("shield_accent", 1, 0xe0, 0x7a, 0x10);
    original_outfit();
    record("CUSA07001|SAVEDATA00|1|2|4", 3, 1);
    part("hair", 1, 0x3c, 0x50, 0xd8);
    original_outfit();
    record("CUSA10209|SAVEDATA00|0|7|4", 0, 0);
    text("summer");
    u8(0);
    record("CUSA10209|SAVEDATA00|0|8|0", 4, 0);
    text("summer");
    u8(1);        // one costume's colours kept
    text("summer");
    u8(1);        // variant
    u8(1);        // parts
    part("top", 1, 0x5a, 0xa0, 0x3c);
    record("CUSA10209|SAVEDATA00|0|9|1", 1, 0);
    text("summer");
    u8(0);
    record("CUSA10209|SAVEDATA00|0|10|2", 2, 0);
    text("summer");
    u8(0);
    return store;
}

} // namespace dcp::fixture
