// Conversion of a decrypted Dragon's Crown PS3 SAVE0.DAT (a big-endian struct image) to the Pro layout, for the PS3 layout
// versions 36 and 38. The version-36 slot layout is a compact program of fields and nested repeats. Version 38 is the same
// program with the two additions Pro's own stream reader makes for that version: four more fields in every character
// record, and the memory of records 74 to 77 read as 74 blocks of 16-bit words. Every byte neither names is alignment padding.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace dcp {

enum class Ps3Op : uint8_t { kLeaf, kRepeat };

// kItemBits is the 32-bit word of an item record that packs five bitfields (25, 4, 1, 1 and 1 bits); the PS3 compiler
// allocates them from the most significant bit, Pro from the least.
enum class Ps3Kind : uint8_t { kByte, kBool, kU16, kU32, kItemBits };

// A leaf skips `value` padding bytes and then holds one field. A repeat runs the next `body` nodes `value` times.
struct Ps3LayoutNode {
    Ps3Op op;
    Ps3Kind kind;
    uint16_t value;
    uint16_t body;
};

inline constexpr uint32_t kPs3LayoutV36 = 36;
inline constexpr uint32_t kPs3LayoutV38 = 38;
inline constexpr std::array<uint32_t, 2> kPs3SupportedLayouts = {kPs3LayoutV36, kPs3LayoutV38};

// The game's character records: 78 per DATA slot, 0x21D0 apart, 0xD0 into the record view the editors use. File offsets
// of DATA slot 0, as the slot program counts them.
inline constexpr size_t kPs3RecordBase = 0xA4D0;
inline constexpr size_t kPs3RecordCount = 78;
// Version 38 only: the 74 blocks of 0x16A bytes that replace records 74 to 77 (and the start of 77) in the slot image.
inline constexpr size_t kPs3V38BlockBegin = 0xA6AF0;
inline constexpr size_t kPs3V38BlockEnd = 0xAD394;

size_t Ps3KindWidth(Ps3Kind kind);
std::span<const Ps3LayoutNode> Ps3SlotProgram();

// Calls `visit(offset, kind)` for every field of one DATA slot of the layout version, in increasing offset order, offsets
// counted from the start of the file's slot 0. Returns false, visiting nothing, for a version it does not know.
bool ForEachPs3SlotField(const std::function<void(size_t offset, Ps3Kind kind)>& visit, uint32_t layout_version = kPs3LayoutV36);

// What a plaintext's layout is to the converter. kSupported is the only state ConvertPs3ToPro accepts.
enum class Ps3LayoutCheck : uint8_t {
    kNotChecked,
    kSupported,
    kInvalidPlaintext,   // size, magic or PS3 checksum
    kUnsupportedVersion, // a layout version other than 36 and 38
    kHeaderMismatch,     // a supported version whose 18-word header table is not that version's
    kStructureMismatch,  // version 38 whose character records hold none of the version-38 fields
};

// A short key for logs ("supported", "unsupported-version", ...).
const char* Ps3LayoutCheckKey(Ps3LayoutCheck check);

// Checks a PS3 plaintext against the layouts the converter knows: the checksum, the version, every word of the header
// table, and for version 38 that the character records were written by a version-38 game.
Ps3LayoutCheck CheckPs3Layout(std::span<const uint8_t> ps3);

struct Ps3ConvertReport {
    bool converted = false;
    Ps3LayoutCheck check = Ps3LayoutCheck::kNotChecked;
    uint32_t source_version = 0; // set once the plaintext is valid
    size_t converted_fields = 0;
    size_t padding_bytes = 0;
};

// Rebuilds the Pro file from the typed fields of a verified PS3 plaintext: fields are byte-reversed, item bitfields are
// re-packed, padding is zero, the header is the Pro header and the Pro CRC-32 is written. Only plaintexts CheckPs3Layout
// reports kSupported are converted.
bool ConvertPs3ToPro(std::span<const uint8_t> ps3, std::vector<uint8_t>& out, Ps3ConvertReport& report);

} // namespace dcp
