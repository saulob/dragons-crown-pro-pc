#include "executable_identity.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <system_error>
#include <utility>

#include "crypto.h"

namespace dcp {
namespace {

constexpr uint32_t kPtLoad = 1;
constexpr uint32_t kPtDynamic = 2;
constexpr uint32_t kPtTls = 7;
constexpr uint32_t kPtSceDynlibData = 0x61000000;
constexpr uint32_t kPtSceProcParam = 0x61000001;
constexpr uint32_t kPtSceRelro = 0x61000010;
constexpr uint32_t kPtSceVersion = 0x6fffff00;
constexpr uint32_t kPtSceComment = 0x6fffff01;

constexpr uint32_t kPfExecute = 1;
constexpr uint64_t kSelfBlocked = 0x800;
constexpr uint64_t kSelfEncrypted = 2;
constexpr uint64_t kSelfCompressed = 8;

constexpr uint64_t kMaxImage = 512ull << 20;
constexpr uint64_t kMaxTlsSize = 1024ull * 1024;
constexpr size_t kProgramHeaderSize = 56;
constexpr size_t kMaxProgramHeaders = 255;
constexpr size_t kMaxSelfSegments = 4096;

constexpr uint8_t kSelfMagic[4] = {'O', 0x15, '=', 0x1d};
constexpr uint8_t kElfIdent[7] = {0x7f, 'E', 'L', 'F', 2, 1, 1};

bool AddOk(uint64_t a, uint64_t b, uint64_t& out) {
    out = a + b;
    return out >= a;
}

bool SpanOk(size_t size, uint64_t offset, uint64_t length) {
    uint64_t end = 0;
    return AddOk(offset, length, end) && end <= size;
}

template <typename T>
bool ReadAt(std::span<const uint8_t> data, uint64_t offset, T& value) {
    if (!SpanOk(data.size(), offset, sizeof(T))) {
        return false;
    }
    std::memcpy(&value, data.data() + offset, sizeof(T));
    return true;
}

bool IsLoadable(const ElfProgramHeader& ph) {
    return ph.type == kPtLoad || ph.type == kPtSceRelro;
}

bool IsWrapperOnlyProgramHeader(uint32_t type) {
    return type == kPtSceVersion || type == kPtSceComment;
}

bool IsSupportedElfType(uint16_t elf_type) {
    return elf_type == 0xfe10 || elf_type == 0xfe00 || elf_type == 0xfe18 || elf_type == 2 || elf_type == 3;
}

std::string HexDigest(const uint8_t (&digest)[32]) {
    static const char kDigits[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(64);
    for (const uint8_t byte : digest) {
        hex += kDigits[byte >> 4];
        hex += kDigits[byte & 15];
    }
    return hex;
}

void UpdateLe16(crypto::Sha256Stream& stream, uint16_t value, bool& ok) {
    const uint8_t bytes[2] = {static_cast<uint8_t>(value & 0xff), static_cast<uint8_t>((value >> 8) & 0xff)};
    ok = ok && stream.Update(bytes, sizeof(bytes));
}

void UpdateLe32(crypto::Sha256Stream& stream, uint32_t value, bool& ok) {
    const uint8_t bytes[4] = {
        static_cast<uint8_t>(value & 0xff),
        static_cast<uint8_t>((value >> 8) & 0xff),
        static_cast<uint8_t>((value >> 16) & 0xff),
        static_cast<uint8_t>((value >> 24) & 0xff),
    };
    ok = ok && stream.Update(bytes, sizeof(bytes));
}

void UpdateLe64(crypto::Sha256Stream& stream, uint64_t value, bool& ok) {
    const uint8_t bytes[8] = {
        static_cast<uint8_t>(value & 0xff),         static_cast<uint8_t>((value >> 8) & 0xff),
        static_cast<uint8_t>((value >> 16) & 0xff), static_cast<uint8_t>((value >> 24) & 0xff),
        static_cast<uint8_t>((value >> 32) & 0xff), static_cast<uint8_t>((value >> 40) & 0xff),
        static_cast<uint8_t>((value >> 48) & 0xff), static_cast<uint8_t>((value >> 56) & 0xff),
    };
    ok = ok && stream.Update(bytes, sizeof(bytes));
}

ParsedExecutable FailParse(ExecutableStatus status, ExecutableFormat format, std::string error) {
    ParsedExecutable out;
    out.status = status;
    out.format = format;
    out.error = std::move(error);
    return out;
}

bool ParseElfHeaderAndPh(std::span<const uint8_t> data, uint64_t base, ExecutableFormat format, ParsedExecutable& out,
                         uint64_t& header_end) {
    if (!SpanOk(data.size(), base, 64)) {
        out = FailParse(ExecutableStatus::kMalformed, format, "truncated ELF header");
        return false;
    }
    if (std::memcmp(data.data() + base, kElfIdent, sizeof(kElfIdent)) != 0) {
        out = FailParse(ExecutableStatus::kUnsupportedFormat, format, "expected little-endian 64-bit ELF");
        return false;
    }
    uint64_t phoff = 0;
    uint16_t phentsize = 0, phnum = 0;
    if (!ReadAt(data, base + 16, out.elf_type) || !ReadAt(data, base + 18, out.machine) ||
        !ReadAt(data, base + 24, out.entry) || !ReadAt(data, base + 32, phoff) ||
        !ReadAt(data, base + 54, phentsize) || !ReadAt(data, base + 56, phnum)) {
        out = FailParse(ExecutableStatus::kMalformed, format, "truncated ELF header");
        return false;
    }
    if (out.machine != 62) {
        out = FailParse(ExecutableStatus::kUnsupportedFormat, format, "expected x86-64 ELF");
        return false;
    }
    if (!IsSupportedElfType(out.elf_type)) {
        out = FailParse(ExecutableStatus::kUnsupportedFormat, format, "unsupported ELF type");
        return false;
    }
    if (phentsize != kProgramHeaderSize || phnum == 0 || phnum > kMaxProgramHeaders) {
        out = FailParse(ExecutableStatus::kMalformed, format, "unsupported program headers");
        return false;
    }
    const uint64_t table_bytes = uint64_t{phnum} * kProgramHeaderSize;
    if (!AddOk(phoff, table_bytes, header_end) || header_end > kMaxImage) {
        out = FailParse(ExecutableStatus::kMalformed, format, "program header table overflow");
        return false;
    }
    uint64_t table_at = 0;
    if (!AddOk(base, phoff, table_at) || !SpanOk(data.size(), table_at, table_bytes)) {
        out = FailParse(ExecutableStatus::kMalformed, format, "truncated program header table");
        return false;
    }
    out.ph.clear();
    out.ph.reserve(phnum);
    for (uint16_t i = 0; i < phnum; ++i) {
        const uint64_t at = table_at + uint64_t{i} * kProgramHeaderSize;
        ElfProgramHeader h;
        ReadAt(data, at, h.type);
        ReadAt(data, at + 4, h.flags);
        ReadAt(data, at + 8, h.offset);
        ReadAt(data, at + 16, h.vaddr);
        ReadAt(data, at + 24, h.paddr);
        ReadAt(data, at + 32, h.filesz);
        ReadAt(data, at + 40, h.memsz);
        ReadAt(data, at + 48, h.align);
        out.ph.push_back(h);
    }
    return true;
}

const ElfProgramHeader* FindHeader(const ParsedExecutable& parsed, uint32_t type) {
    for (const ElfProgramHeader& h : parsed.ph) {
        if (h.type == type) {
            return &h;
        }
    }
    return nullptr;
}

bool ValidateForCanonical(const ParsedExecutable& parsed, std::string& error) {
    std::vector<std::pair<uint64_t, uint64_t>> load_ranges;
    bool has_exec_load = false;
    bool entry_in_exec = false;
    uint64_t image_extent = 0;

    for (const ElfProgramHeader& h : parsed.ph) {
        uint64_t file_end = 0;
        if (!AddOk(h.offset, h.filesz, file_end)) {
            error = "segment file range overflows";
            return false;
        }
        if (!IsWrapperOnlyProgramHeader(h.type) && h.filesz > 0 && file_end > parsed.elf.size()) {
            error = "segment file range exceeds ELF bounds";
            return false;
        }
        if (!IsLoadable(h)) {
            continue;
        }
        if (h.filesz > h.memsz) {
            error = "segment file size exceeds memory size";
            return false;
        }
        uint64_t mem_end = 0;
        if (!AddOk(h.vaddr, h.memsz, mem_end) || mem_end > kMaxImage) {
            error = "segment virtual range overflows or exceeds limit";
            return false;
        }
        image_extent = std::max(image_extent, mem_end);
        if (h.memsz > 0) {
            load_ranges.emplace_back(h.vaddr, mem_end);
        }
        if (h.type == kPtLoad && (h.flags & kPfExecute)) {
            has_exec_load = true;
            if (parsed.entry >= h.vaddr && parsed.entry - h.vaddr < h.filesz) {
                entry_in_exec = true;
            }
        }
    }
    if (load_ranges.empty() || !has_exec_load || image_extent == 0) {
        error = "missing executable load segment";
        return false;
    }
    std::sort(load_ranges.begin(), load_ranges.end());
    for (size_t i = 1; i < load_ranges.size(); ++i) {
        if (load_ranges[i - 1].second > load_ranges[i].first) {
            error = "overlapping loadable segments";
            return false;
        }
    }
    if (!entry_in_exec) {
        error = "entry point outside executable load segment";
        return false;
    }

    const auto in_loadable = [&](uint64_t addr, uint64_t len) {
        uint64_t end = 0;
        if (!AddOk(addr, len, end)) {
            return false;
        }
        return std::any_of(load_ranges.begin(), load_ranges.end(),
                           [&](const auto& r) { return r.first <= addr && end <= r.second; });
    };

    const ElfProgramHeader* procparam = FindHeader(parsed, kPtSceProcParam);
    if (!procparam || procparam->filesz < 24 || !in_loadable(procparam->vaddr, procparam->filesz)) {
        error = "missing or invalid PT_SCE_PROCPARAM";
        return false;
    }

    if (const ElfProgramHeader* tls = FindHeader(parsed, kPtTls)) {
        if (tls->filesz > tls->memsz || tls->memsz > kMaxTlsSize) {
            error = "invalid PT_TLS segment";
            return false;
        }
        if (tls->filesz > 0 && !in_loadable(tls->vaddr, tls->filesz)) {
            error = "PT_TLS outside loadable segments";
            return false;
        }
    }

    const ElfProgramHeader* dyn = FindHeader(parsed, kPtDynamic);
    if (!dyn || dyn->filesz < 16 || (dyn->filesz % 16) != 0) {
        error = "missing or invalid PT_DYNAMIC";
        return false;
    }
    std::map<uint64_t, uint64_t> tags;
    for (uint64_t at = 0; at < dyn->filesz; at += 16) {
        uint64_t tag = 0, val = 0;
        if (!ReadAt(parsed.elf, dyn->offset + at, tag) || !ReadAt(parsed.elf, dyn->offset + at + 8, val)) {
            error = "truncated PT_DYNAMIC";
            return false;
        }
        if (tag == 0) {
            break;
        }
        tags[tag] = val;
    }

    const ElfProgramHeader* dynlib = FindHeader(parsed, kPtSceDynlibData);
    if (!dynlib || dynlib->filesz == 0) {
        error = "missing or empty PT_SCE_DYNLIBDATA";
        return false;
    }
    const auto check_table = [&](uint64_t off_tag, uint64_t sz_tag, uint64_t stride, const char* name) {
        const auto off_it = tags.find(off_tag);
        const auto sz_it = tags.find(sz_tag);
        if (off_it == tags.end() || sz_it == tags.end()) {
            error = std::string("missing dynamic metadata: ") + name;
            return false;
        }
        if (stride > 1 && (sz_it->second % stride) != 0) {
            error = std::string("misaligned dynamic table: ") + name;
            return false;
        }
        if (!SpanOk(static_cast<size_t>(dynlib->filesz), off_it->second, sz_it->second)) {
            error = std::string("out-of-bounds dynamic table: ") + name;
            return false;
        }
        return true;
    };
    if (!check_table(0x61000035, 0x61000037, 1, "strtab") || !check_table(0x61000039, 0x6100003f, 24, "symtab") ||
        !check_table(0x61000029, 0x6100002d, 24, "jmprel") || !check_table(0x6100002f, 0x61000031, 24, "rela")) {
        return false;
    }
    return true;
}

} // namespace

ParsedExecutable ParsePlaintextExecutable(std::span<const uint8_t> data) {
    if (data.size() < 4) {
        return FailParse(ExecutableStatus::kUnsupportedFormat, ExecutableFormat::kUnknown, "file is too small");
    }
    if (data.size() > kMaxImage) {
        return FailParse(ExecutableStatus::kMalformed, ExecutableFormat::kUnknown, "image exceeds 512 MiB limit");
    }

    if (std::memcmp(data.data(), kElfIdent, 4) == 0) {
        ParsedExecutable out;
        out.format = ExecutableFormat::kElf;
        uint64_t header_end = 0;
        if (!ParseElfHeaderAndPh(data, 0, ExecutableFormat::kElf, out, header_end)) {
            return out;
        }
        for (size_t i = 0; i < out.ph.size(); ++i) {
            const ElfProgramHeader& p = out.ph[i];
            if (p.filesz == 0 || IsWrapperOnlyProgramHeader(p.type)) {
                continue;
            }
            if (!SpanOk(data.size(), p.offset, p.filesz)) {
                return FailParse(ExecutableStatus::kMalformed, ExecutableFormat::kElf,
                                 "segment " + std::to_string(i) + " exceeds file bounds");
            }
        }
        out.elf.assign(data.begin(), data.end());
        out.status = ExecutableStatus::kOk;
        return out;
    }

    if (std::memcmp(data.data(), kSelfMagic, 4) != 0) {
        return FailParse(ExecutableStatus::kUnsupportedFormat, ExecutableFormat::kUnknown,
                         "expected PS4 SELF or decrypted x86-64 ELF");
    }

    uint16_t count = 0;
    if (!ReadAt(data, 24, count) || count > kMaxSelfSegments) {
        return FailParse(ExecutableStatus::kMalformed, ExecutableFormat::kSelf, "invalid SELF segment count");
    }
    const uint64_t base = 32 + uint64_t{count} * 32;
    ParsedExecutable out;
    out.format = ExecutableFormat::kSelf;
    uint64_t header_end = 0;
    if (!ParseElfHeaderAndPh(data, base, ExecutableFormat::kSelf, out, header_end)) {
        return out;
    }

    uint64_t end = header_end;
    for (const ElfProgramHeader& p : out.ph) {
        uint64_t seg_end = 0;
        if (!AddOk(p.offset, p.filesz, seg_end)) {
            return FailParse(ExecutableStatus::kMalformed, ExecutableFormat::kSelf, "segment file range overflows");
        }
        if (seg_end > kMaxImage) {
            return FailParse(ExecutableStatus::kMalformed, ExecutableFormat::kSelf, "image exceeds 512 MiB limit");
        }
        end = std::max(end, seg_end);
    }
    if (!SpanOk(data.size(), base, header_end)) {
        return FailParse(ExecutableStatus::kMalformed, ExecutableFormat::kSelf, "truncated SELF ELF header");
    }
    out.elf.assign(static_cast<size_t>(end), 0);
    std::memcpy(out.elf.data(), data.data() + base, static_cast<size_t>(header_end));

    std::vector<std::pair<uint64_t, uint64_t>> covered{{0, header_end}};
    std::vector<bool> seen_ph(out.ph.size(), false);
    for (uint16_t i = 0; i < count; ++i) {
        const uint64_t at = 32 + uint64_t{i} * 32;
        uint64_t flags = 0, offset = 0, size = 0, memory = 0;
        if (!ReadAt(data, at, flags) || !ReadAt(data, at + 8, offset) || !ReadAt(data, at + 16, size) ||
            !ReadAt(data, at + 24, memory)) {
            return FailParse(ExecutableStatus::kMalformed, ExecutableFormat::kSelf, "truncated SELF segment table");
        }
        if (!(flags & kSelfBlocked)) {
            continue;
        }
        if (flags & kSelfEncrypted) {
            return FailParse(ExecutableStatus::kEncrypted, ExecutableFormat::kSelf,
                             "encrypted SELF segment is unsupported");
        }
        if (flags & kSelfCompressed) {
            return FailParse(ExecutableStatus::kUnsupportedFormat, ExecutableFormat::kSelf,
                             "compressed SELF segment is unsupported");
        }
        const uint64_t index = (flags >> 20) & 4095;
        if (index >= out.ph.size()) {
            return FailParse(ExecutableStatus::kMalformed, ExecutableFormat::kSelf, "invalid segment index");
        }
        if (seen_ph[static_cast<size_t>(index)]) {
            return FailParse(ExecutableStatus::kMalformed, ExecutableFormat::kSelf, "duplicate SELF segment mapping");
        }
        seen_ph[static_cast<size_t>(index)] = true;
        const ElfProgramHeader& p = out.ph[static_cast<size_t>(index)];
        if (size != p.filesz || size != memory) {
            return FailParse(ExecutableStatus::kUnsupportedFormat, ExecutableFormat::kSelf,
                             "unsupported blocked segment layout");
        }
        if (!SpanOk(data.size(), offset, size)) {
            return FailParse(ExecutableStatus::kMalformed, ExecutableFormat::kSelf,
                             "SELF segment exceeds file bounds");
        }
        if (size > 0) {
            std::memcpy(out.elf.data() + p.offset, data.data() + offset, static_cast<size_t>(size));
            covered.emplace_back(p.offset, p.offset + size);
        }
    }

    for (size_t i = 0; i < out.ph.size(); ++i) {
        const ElfProgramHeader& p = out.ph[i];
        if (p.filesz == 0 || IsWrapperOnlyProgramHeader(p.type)) {
            continue;
        }
        const bool present = std::any_of(covered.begin(), covered.end(), [&](const auto& range) {
            return range.first <= p.offset && p.offset + p.filesz <= range.second;
        });
        if (!present) {
            return FailParse(ExecutableStatus::kMalformed, ExecutableFormat::kSelf,
                             "required segment " + std::to_string(i) + " is unavailable");
        }
    }
    out.status = ExecutableStatus::kOk;
    return out;
}

CanonicalIdentity ComputeCanonicalIdentity(std::span<const uint8_t> data) {
    CanonicalIdentity result;
    const ParsedExecutable parsed = ParsePlaintextExecutable(data);
    result.format = parsed.format;
    if (parsed.status != ExecutableStatus::kOk) {
        result.status = parsed.status;
        result.error = parsed.error;
        return result;
    }
    if (!ValidateForCanonical(parsed, result.error)) {
        result.status = ExecutableStatus::kMalformed;
        return result;
    }

    uint32_t relevant_count = 0;
    for (const ElfProgramHeader& h : parsed.ph) {
        if (!IsWrapperOnlyProgramHeader(h.type)) {
            ++relevant_count;
        }
    }

    crypto::Sha256Stream stream;
    bool ok = stream.Update(kCanonicalAlgorithm, sizeof(kCanonicalAlgorithm));
    ok = ok && stream.Update(kElfIdent, sizeof(kElfIdent));
    UpdateLe16(stream, parsed.elf_type, ok);
    UpdateLe16(stream, parsed.machine, ok);
    UpdateLe64(stream, parsed.entry, ok);
    UpdateLe32(stream, relevant_count, ok);
    for (const ElfProgramHeader& h : parsed.ph) {
        if (IsWrapperOnlyProgramHeader(h.type)) {
            continue;
        }
        UpdateLe32(stream, h.type, ok);
        UpdateLe32(stream, h.flags, ok);
        UpdateLe64(stream, h.vaddr, ok);
        UpdateLe64(stream, h.filesz, ok);
        UpdateLe64(stream, h.memsz, ok);
        UpdateLe64(stream, h.align, ok);
        if (h.filesz > 0) {
            ok = ok && stream.Update(parsed.elf.data() + h.offset, static_cast<size_t>(h.filesz));
        }
    }
    uint8_t digest[32] = {};
    if (!ok || !stream.Finish(digest)) {
        result.status = ExecutableStatus::kReadError;
        result.error = "SHA-256 failed";
        return result;
    }
    result.status = ExecutableStatus::kOk;
    result.canonical_sha256 = HexDigest(digest);
    return result;
}

CanonicalIdentity ComputeCanonicalIdentity(const std::filesystem::path& path) {
    CanonicalIdentity result;
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) {
        result.status = ExecutableStatus::kReadError;
        result.error = "cannot stat executable";
        return result;
    }
    if (size == 0 || size > kMaxImage) {
        result.status = ExecutableStatus::kMalformed;
        result.error = size == 0 ? "executable is empty" : "image exceeds 512 MiB limit";
        return result;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        result.status = ExecutableStatus::kReadError;
        result.error = "cannot read executable";
        return result;
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)) ||
        static_cast<std::uintmax_t>(in.gcount()) != size) {
        result.status = ExecutableStatus::kReadError;
        result.error = "cannot read executable";
        return result;
    }
    return ComputeCanonicalIdentity(bytes);
}

std::vector<SegmentDigest> ComputeSegmentDigests(std::span<const uint8_t> data) {
    std::vector<SegmentDigest> digests;
    const ParsedExecutable parsed = ParsePlaintextExecutable(data);
    std::string error;
    if (parsed.status != ExecutableStatus::kOk || !ValidateForCanonical(parsed, error)) {
        return digests;
    }
    for (const ElfProgramHeader& h : parsed.ph) {
        if (IsWrapperOnlyProgramHeader(h.type) || h.filesz == 0) {
            continue;
        }
        crypto::Sha256Stream stream;
        uint8_t digest[32] = {};
        if (!stream.Update(parsed.elf.data() + h.offset, static_cast<size_t>(h.filesz)) || !stream.Finish(digest)) {
            return {};
        }
        digests.push_back({h.type, h.flags, h.vaddr, h.filesz, h.memsz, HexDigest(digest)});
    }
    return digests;
}

const char* ExecutableFormatName(ExecutableFormat format) {
    switch (format) {
    case ExecutableFormat::kSelf: return "PS4 SELF";
    case ExecutableFormat::kElf: return "decrypted ELF";
    case ExecutableFormat::kUnknown: return "unknown";
    }
    return "unknown";
}

const char* ExecutableStatusName(ExecutableStatus status) {
    switch (status) {
    case ExecutableStatus::kOk: return "ok";
    case ExecutableStatus::kReadError: return "read error";
    case ExecutableStatus::kUnsupportedFormat: return "unsupported format";
    case ExecutableStatus::kEncrypted: return "encrypted";
    case ExecutableStatus::kMalformed: return "malformed";
    }
    return "malformed";
}

} // namespace dcp
