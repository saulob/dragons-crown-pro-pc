// Focused tests for DCP-H8N3V6 canonical executable identity, ELF/SELF parsing,
// installer integration, cache invalidation, rollback, headless CLI, and real local binaries.
#include <chrono>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#include "boot_image.h"
#include "build_diagnostics.h"
#include "build_scan.h"
#include "dcp_launcher.h"
#include "executable_identity.h"
#include "game_files.h"
#include "game_install.h"
#include "game_profile.h"
#include "headless.h"
#include "utf8.h"

namespace fs = std::filesystem;
using namespace dcp;

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const char* expr, int line) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
    }
}
#define CHECK(expr) Check(static_cast<bool>(expr), #expr, __LINE__)

using Bytes = std::vector<uint8_t>;

template <typename T>
void Put(Bytes& buf, size_t offset, T value) {
    if (offset + sizeof(T) > buf.size()) {
        buf.resize(offset + sizeof(T), 0);
    }
    std::memcpy(buf.data() + offset, &value, sizeof(T));
}

void WriteBytes(const fs::path& path, const Bytes& data) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    CHECK(static_cast<bool>(out.flush()));
}

void WriteText(const fs::path& path, std::string_view text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    CHECK(static_cast<bool>(out.flush()));
}

Bytes ReadBytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(in), {});
}

std::string ReadText(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

std::string MakeSfo(const std::vector<std::pair<std::string, std::string>>& entries) {
    std::string keys, values;
    std::vector<uint32_t> key_off, val_off, val_len;
    for (const auto& [k, v] : entries) {
        key_off.push_back(static_cast<uint32_t>(keys.size()));
        keys += k + '\0';
        val_off.push_back(static_cast<uint32_t>(values.size()));
        const std::string padded = v + '\0';
        val_len.push_back(static_cast<uint32_t>(padded.size()));
        values += padded;
    }
    const uint32_t count = static_cast<uint32_t>(entries.size());
    const uint32_t key_table = 20 + count * 16;
    const uint32_t val_table = (key_table + static_cast<uint32_t>(keys.size()) + 3) & ~3u;
    std::string out(val_table + values.size(), '\0');
    const auto put16 = [&](size_t at, uint16_t v) { std::memcpy(out.data() + at, &v, 2); };
    const auto put32 = [&](size_t at, uint32_t v) { std::memcpy(out.data() + at, &v, 4); };
    std::memcpy(out.data(), "\0PSF", 4);
    put32(4, 0x00000101);
    put32(8, key_table);
    put32(12, val_table);
    put32(16, count);
    for (uint32_t i = 0; i < count; ++i) {
        const size_t at = 20 + i * 16;
        put16(at, static_cast<uint16_t>(key_off[i]));
        put16(at + 2, 0x0204);
        put32(at + 4, val_len[i]);
        put32(at + 8, val_len[i]);
        put32(at + 12, val_off[i]);
    }
    std::memcpy(out.data() + key_table, keys.data(), keys.size());
    std::memcpy(out.data() + val_table, values.data(), values.size());
    return out;
}

struct SyntheticExeSpec {
    uint16_t elf_type = 0xfe10;
    uint16_t machine = 62;
    uint64_t entry = 0x100;
    uint32_t code_flags = 5;
    uint64_t code_vaddr = 0x0;
    uint64_t code_memsz = 0x1000;
    uint64_t code_align = 0x4000;
    Bytes code = Bytes(0x200, 0x90);
    uint64_t relro_vaddr = 0x4000;
    uint64_t relro_memsz = 0x1000;
    Bytes relro = Bytes(0x100, 0x22);
    uint64_t data_vaddr = 0x8000;
    uint64_t data_memsz = 0x2000;
    Bytes data = Bytes(0x100, 0x33);
    uint64_t sdk_version = 0x04508000;
    uint64_t tls_memsz = 0x40;
    Bytes extra_dynlib = {};
    bool include_version_and_comment = false;
    uint64_t elf_offset_shift = 0;
    uint16_t self_header_size = 0x200;
    uint16_t self_meta_size = 0x80;
    uint64_t self_extra_pad = 0;
    uint64_t self_code_flags_extra = 0;
};

struct BuiltElf {
    Bytes elf;
    std::vector<ElfProgramHeader> ph;
};

BuiltElf BuildSyntheticElf(const SyntheticExeSpec& spec) {
    Bytes data = spec.data;
    if (data.size() < 0x50) {
        data.resize(0x50, 0);
    }
    // PT_SCE_PROCPARAM lives at start of data segment; sdk_version at +16.
    Put<uint64_t>(data, 0, 0x50);
    Put<uint64_t>(data, 8, 0x4942524full);
    Put<uint64_t>(data, 16, spec.sdk_version);

    // Minimal PT_SCE_DYNLIBDATA: strtab (1 byte '\0'), symtab (1 null symbol = 24 bytes), empty jmprel/rela.
    Bytes dynlib;
    dynlib.push_back(0); // strtab offset 0, size 1
    while (dynlib.size() < 8) dynlib.push_back(0);
    const uint64_t sym_off = dynlib.size();
    dynlib.resize(sym_off + 24, 0);
    const uint64_t rela_off = dynlib.size();
    if (!spec.extra_dynlib.empty()) {
        dynlib.insert(dynlib.end(), spec.extra_dynlib.begin(), spec.extra_dynlib.end());
    }

    Bytes dynamic;
    const auto add_tag = [&](uint64_t tag, uint64_t val) {
        const size_t at = dynamic.size();
        Put<uint64_t>(dynamic, at, tag);
        Put<uint64_t>(dynamic, at + 8, val);
    };
    add_tag(0x61000035, 0);        // STRTAB
    add_tag(0x61000037, 1);        // STRSZ
    add_tag(0x61000039, sym_off);  // SYMTAB
    add_tag(0x6100003f, 24);       // SYMTABSZ
    add_tag(0x61000029, rela_off); // JMPREL
    add_tag(0x6100002d, 0);        // PLTRELSZ
    add_tag(0x6100002f, rela_off); // RELA
    add_tag(0x61000031, 0);        // RELASZ
    add_tag(0, 0);

    const uint64_t dyn_in_dynlib = dynlib.size();
    dynlib.insert(dynlib.end(), dynamic.begin(), dynamic.end());

    const uint16_t phnum = spec.include_version_and_comment ? 9 : 7;
    const uint64_t phoff = 64;
    const uint64_t seg_start = 0x1000 + spec.elf_offset_shift;
    const uint64_t code_off = seg_start;
    const uint64_t relro_off = code_off + spec.code.size() + 0x100;
    const uint64_t data_off = relro_off + spec.relro.size() + 0x100;
    const uint64_t dynlib_off = data_off + data.size() + 0x100;
    const uint64_t dyn_off = dynlib_off + dyn_in_dynlib;
    const uint64_t ver_off = dynlib_off + dynlib.size();
    const uint64_t comment_off = ver_off + 0x20;

    std::vector<ElfProgramHeader> ph;
    ph.push_back({1, spec.code_flags, code_off, spec.code_vaddr, spec.code_vaddr, spec.code.size(), spec.code_memsz,
                  spec.code_align});
    ph.push_back({0x61000010, 4, relro_off, spec.relro_vaddr, spec.relro_vaddr, spec.relro.size(), spec.relro_memsz,
                  0x4000});
    ph.push_back({1, 6, data_off, spec.data_vaddr, spec.data_vaddr, data.size(), spec.data_memsz, 0x4000});
    ph.push_back({0x61000001, 4, data_off, spec.data_vaddr, spec.data_vaddr, 0x50, 0x50, 8});
    ph.push_back({2, 6, dyn_off, 0, 0, dynamic.size(), dynamic.size(), 8});
    ph.push_back({7, 4, 0, 0, 0, 0, spec.tls_memsz, 1});
    ph.push_back({0x61000000, 4, dynlib_off, 0, 0, dynlib.size(), 0, 16});
    if (spec.include_version_and_comment) {
        ph.push_back({0x6fffff00, 0, ver_off, 0, 0, 0x20, 0, 16});
        ph.push_back({0x6fffff01, 0, comment_off, 0, 0, 0x40, 0, 16});
    }

    const uint64_t total_size = spec.include_version_and_comment ? comment_off + 0x40 : ver_off;
    Bytes elf(static_cast<size_t>(total_size), 0);
    const uint8_t ident[7] = {0x7f, 'E', 'L', 'F', 2, 1, 1};
    std::memcpy(elf.data(), ident, sizeof(ident));
    Put<uint16_t>(elf, 16, spec.elf_type);
    Put<uint16_t>(elf, 18, spec.machine);
    Put<uint32_t>(elf, 20, 1);
    Put<uint64_t>(elf, 24, spec.entry);
    Put<uint64_t>(elf, 32, phoff);
    Put<uint16_t>(elf, 52, 64);
    Put<uint16_t>(elf, 54, 56);
    Put<uint16_t>(elf, 56, phnum);
    for (size_t i = 0; i < ph.size(); ++i) {
        const size_t at = static_cast<size_t>(phoff + i * 56);
        Put<uint32_t>(elf, at, ph[i].type);
        Put<uint32_t>(elf, at + 4, ph[i].flags);
        Put<uint64_t>(elf, at + 8, ph[i].offset);
        Put<uint64_t>(elf, at + 16, ph[i].vaddr);
        Put<uint64_t>(elf, at + 24, ph[i].paddr);
        Put<uint64_t>(elf, at + 32, ph[i].filesz);
        Put<uint64_t>(elf, at + 40, ph[i].memsz);
        Put<uint64_t>(elf, at + 48, ph[i].align);
    }
    std::memcpy(elf.data() + code_off, spec.code.data(), spec.code.size());
    std::memcpy(elf.data() + relro_off, spec.relro.data(), spec.relro.size());
    std::memcpy(elf.data() + data_off, data.data(), data.size());
    std::memcpy(elf.data() + dynlib_off, dynlib.data(), dynlib.size());
    if (spec.include_version_and_comment) {
        std::memset(elf.data() + ver_off, 0xaa, 0x20);
        std::memset(elf.data() + comment_off, 0xbb, 0x40);
    }
    return {std::move(elf), std::move(ph)};
}

Bytes WrapAsSelf(const BuiltElf& built, const SyntheticExeSpec& spec) {
    // Emit blocked SELF segments for ph[0] (code), ph[1] (relro), ph[2] (data), ph[6] (dynlibdata).
    const std::vector<size_t> blocked = {0, 1, 2, 6};
    const uint16_t seg_count = static_cast<uint16_t>(blocked.size());
    const uint64_t elf_base = 32 + uint64_t{seg_count} * 32;
    const uint64_t header_end = 64 + uint64_t{built.ph.size()} * 56;
    uint64_t data_cursor = elf_base + header_end + 0x80 + spec.self_extra_pad;

    Bytes out(static_cast<size_t>(data_cursor), 0);
    out[0] = 'O';
    out[1] = 0x15;
    out[2] = '=';
    out[3] = 0x1d;
    Put<uint16_t>(out, 0x10, spec.self_header_size);
    Put<uint16_t>(out, 0x12, spec.self_meta_size);
    Put<uint16_t>(out, 24, seg_count);
    std::memcpy(out.data() + elf_base, built.elf.data(), static_cast<size_t>(header_end));

    for (size_t i = 0; i < blocked.size(); ++i) {
        const size_t ph_index = blocked[i];
        const ElfProgramHeader& p = built.ph[ph_index];
        uint64_t flags = (uint64_t{ph_index} << 20) | 0x800 | 0x2004;
        if (ph_index == 0) {
            flags |= spec.self_code_flags_extra;
        }
        const uint64_t at = 32 + uint64_t{i} * 32;
        Put<uint64_t>(out, at, flags);
        Put<uint64_t>(out, at + 8, data_cursor);
        Put<uint64_t>(out, at + 16, p.filesz);
        Put<uint64_t>(out, at + 24, p.filesz);
        out.resize(static_cast<size_t>(data_cursor + p.filesz), 0);
        std::memcpy(out.data() + data_cursor, built.elf.data() + p.offset, static_cast<size_t>(p.filesz));
        data_cursor += p.filesz + 0x40;
    }
    return out;
}

Bytes BuildMinimalPrx() {
    SyntheticExeSpec spec;
    spec.elf_type = 0xfe18;
    spec.entry = 0;
    spec.code = Bytes(0x100, 0xc3);
    spec.tls_memsz = 0;
    const BuiltElf elf = BuildSyntheticElf(spec);
    return WrapAsSelf(elf, spec);
}

void PopulateGameFolder(const fs::path& dir, const GameBuild& build, const Bytes& eboot) {
    const PackageLayer& layer = FinishedLayer(build);
    WriteText(dir / "sce_sys" / "param.sfo",
              MakeSfo({{"TITLE", "Dragon's Crown Pro"},
                       {"TITLE_ID", build.title_id},
                       {"CONTENT_ID", build.content_id},
                       {"APP_VER", layer.app_ver},
                       {"VERSION", layer.sfo_version},
                       {"CATEGORY", layer.update ? "gp" : "gd"}}));
    WriteBytes(dir / "eboot.bin", eboot);
    WriteText(dir / "sce_discmap.plt", "discmap");
    WriteText(dir / "DRACRO.CPK", "cpk");
    if (build.regional_archive) {
        WriteText(dir / build.regional_archive, "regional");
    }
    const Bytes prx = BuildMinimalPrx();
    for (const char* mod : kBundledModules) {
        WriteBytes(dir / "sce_module" / mod, prx);
    }
}

fs::path IsolatedTempDir() {
    const fs::path tmp = fs::canonical(fs::temp_directory_path());
#ifdef _WIN32
    const int pid = _getpid();
#else
    const int pid = static_cast<int>(getpid());
#endif
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path root = tmp / ("dcp_exec_identity_tests_" + std::to_string(pid) + "_" + std::to_string(nonce));
    if (!fs::create_directory(root) || fs::canonical(root) != root) {
        throw std::runtime_error("Cannot create an isolated executable identity test directory");
    }
    return root;
}

void TestEquivalenceAndMutations() {
    const SyntheticExeSpec base_spec;
    const BuiltElf base_elf = BuildSyntheticElf(base_spec);
    const Bytes base_self = WrapAsSelf(base_elf, base_spec);

    const CanonicalIdentity elf_id = ComputeCanonicalIdentity(base_elf.elf);
    const CanonicalIdentity self_id = ComputeCanonicalIdentity(base_self);
    CHECK(elf_id.status == ExecutableStatus::kOk && elf_id.format == ExecutableFormat::kElf);
    CHECK(self_id.status == ExecutableStatus::kOk && self_id.format == ExecutableFormat::kSelf);
    CHECK(elf_id.canonical_sha256.size() == 64);
    CHECK(elf_id.canonical_sha256 == self_id.canonical_sha256);

    // Different outer SELF wrapper metadata, offsets, and version/comment segments must produce the same fingerprint.
    SyntheticExeSpec rewrapped_spec = base_spec;
    rewrapped_spec.include_version_and_comment = true;
    rewrapped_spec.elf_offset_shift = 0x2000;
    rewrapped_spec.self_header_size = 0x3ca0;
    rewrapped_spec.self_meta_size = 0x14d;
    rewrapped_spec.self_extra_pad = 0x300;
    const BuiltElf rewrapped_elf = BuildSyntheticElf(rewrapped_spec);
    const Bytes rewrapped_self = WrapAsSelf(rewrapped_elf, rewrapped_spec);
    CHECK(rewrapped_self != base_self);
    CHECK(ComputeCanonicalIdentity(rewrapped_self).canonical_sha256 == elf_id.canonical_sha256);
    CHECK(ComputeCanonicalIdentity(rewrapped_elf.elf).canonical_sha256 == elf_id.canonical_sha256);

    const std::vector<SegmentDigest> digests = ComputeSegmentDigests(base_elf.elf);
    CHECK(!digests.empty() && digests.size() == ComputeSegmentDigests(rewrapped_self).size());
    for (size_t i = 0; i < digests.size(); ++i) {
        CHECK(digests[i].sha256.size() == 64 && digests[i].sha256 == ComputeSegmentDigests(base_self)[i].sha256);
    }
    CHECK(ComputeSegmentDigests(Bytes(64, 0)).empty());

    // Every execution-relevant mutation MUST change the canonical fingerprint.
    const auto expect_diff = [&](const SyntheticExeSpec& mutated) {
        const BuiltElf me = BuildSyntheticElf(mutated);
        const Bytes ms = WrapAsSelf(me, mutated);
        const CanonicalIdentity id_e = ComputeCanonicalIdentity(me.elf);
        const CanonicalIdentity id_s = ComputeCanonicalIdentity(ms);
        CHECK(id_e.status == ExecutableStatus::kOk && id_s.status == ExecutableStatus::kOk);
        CHECK(id_e.canonical_sha256 == id_s.canonical_sha256);
        CHECK(id_e.canonical_sha256 != elf_id.canonical_sha256);
    };

    {
        SyntheticExeSpec s = base_spec;
        s.code[0x10] ^= 0xff; // changed executable code
        expect_diff(s);
    }
    {
        SyntheticExeSpec s = base_spec;
        s.relro[0x10] ^= 0xff; // changed read-only data
        expect_diff(s);
    }
    {
        SyntheticExeSpec s = base_spec;
        s.data[0x60] ^= 0xff; // changed writable data
        expect_diff(s);
    }
    {
        SyntheticExeSpec s = base_spec;
        s.entry = 0x104; // changed entry point
        expect_diff(s);
    }
    {
        SyntheticExeSpec s = base_spec;
        s.code_memsz = 0x2000; // changed mapping size
        expect_diff(s);
    }
    {
        SyntheticExeSpec s = base_spec;
        s.code_flags = 7; // changed segment permissions (rwx vs r-x)
        expect_diff(s);
    }
    {
        SyntheticExeSpec s = base_spec;
        s.code_align = 0x8000; // changed alignment
        expect_diff(s);
    }
    {
        SyntheticExeSpec s = base_spec;
        s.relro_vaddr = 0x5000; // changed vaddr
        expect_diff(s);
    }
    {
        SyntheticExeSpec s = base_spec;
        s.sdk_version = 0x05508000; // changed PT_SCE_PROCPARAM
        expect_diff(s);
    }
    {
        SyntheticExeSpec s = base_spec;
        s.tls_memsz = 0x80; // changed PT_TLS
        expect_diff(s);
    }
    {
        SyntheticExeSpec s = base_spec;
        s.extra_dynlib = {1, 2, 3, 4}; // changed PT_SCE_DYNLIBDATA
        expect_diff(s);
    }
    {
        SyntheticExeSpec s = base_spec;
        s.elf_type = 0xfe00; // changed ELF type
        expect_diff(s);
    }
}

void TestSecurityAndMalformedInputs() {
    const SyntheticExeSpec base_spec;
    const BuiltElf base_elf = BuildSyntheticElf(base_spec);
    const Bytes base_self = WrapAsSelf(base_elf, base_spec);

    // Encrypted and compressed SELF segments must be rejected.
    {
        SyntheticExeSpec enc = base_spec;
        enc.self_code_flags_extra = 2;
        const CanonicalIdentity id = ComputeCanonicalIdentity(WrapAsSelf(BuildSyntheticElf(enc), enc));
        CHECK(id.status == ExecutableStatus::kEncrypted);
        CHECK(id.canonical_sha256.empty());
    }
    {
        SyntheticExeSpec comp = base_spec;
        comp.self_code_flags_extra = 8;
        const CanonicalIdentity id = ComputeCanonicalIdentity(WrapAsSelf(BuildSyntheticElf(comp), comp));
        CHECK(id.status == ExecutableStatus::kUnsupportedFormat);
        CHECK(id.canonical_sha256.empty());
    }

    // Truncated ELF and SELF.
    for (size_t cut : {size_t{0}, size_t{3}, size_t{32}, size_t{64}, size_t{200}, base_elf.elf.size() - 1}) {
        const Bytes slice(base_elf.elf.begin(), base_elf.elf.begin() + static_cast<std::ptrdiff_t>(std::min(cut, base_elf.elf.size())));
        CHECK(ComputeCanonicalIdentity(slice).status != ExecutableStatus::kOk);
    }
    for (size_t cut : {size_t{4}, size_t{32}, size_t{100}, base_self.size() - 1}) {
        const Bytes slice(base_self.begin(), base_self.begin() + static_cast<std::ptrdiff_t>(std::min(cut, base_self.size())));
        CHECK(ComputeCanonicalIdentity(slice).status != ExecutableStatus::kOk);
    }

    // Bad magic, bad machine, unsupported ELF type.
    {
        Bytes bad = base_elf.elf;
        bad[0] = 'X';
        CHECK(ComputeCanonicalIdentity(bad).status == ExecutableStatus::kUnsupportedFormat);
    }
    {
        Bytes bad = base_elf.elf;
        Put<uint16_t>(bad, 18, 183); // AArch64
        CHECK(ComputeCanonicalIdentity(bad).status == ExecutableStatus::kUnsupportedFormat);
    }
    {
        Bytes bad = base_elf.elf;
        Put<uint16_t>(bad, 16, 1); // ET_REL
        CHECK(ComputeCanonicalIdentity(bad).status == ExecutableStatus::kUnsupportedFormat);
    }

    // Overlapping loadable segments.
    {
        SyntheticExeSpec overlap = base_spec;
        overlap.relro_vaddr = 0x800; // overlaps code [0, 0x1000)
        CHECK(ComputeCanonicalIdentity(BuildSyntheticElf(overlap).elf).status == ExecutableStatus::kMalformed);
    }

    // Entry point outside executable load segment.
    {
        SyntheticExeSpec bad_entry = base_spec;
        bad_entry.entry = 0x5000;
        CHECK(ComputeCanonicalIdentity(BuildSyntheticElf(bad_entry).elf).status == ExecutableStatus::kMalformed);
    }

    // Integer overflow in vaddr + memsz and offset + filesz.
    {
        Bytes bad = base_elf.elf;
        Put<uint64_t>(bad, 64 + 16, 0xfffffffffffff000ull);
        Put<uint64_t>(bad, 64 + 40, 0x2000);
        CHECK(ComputeCanonicalIdentity(bad).status == ExecutableStatus::kMalformed);
    }
    {
        Bytes bad = base_elf.elf;
        Put<uint64_t>(bad, 64 + 8, 0xfffffffffffff000ull);
        Put<uint64_t>(bad, 64 + 32, 0x2000);
        CHECK(ComputeCanonicalIdentity(bad).status == ExecutableStatus::kMalformed);
    }

    // Out-of-bounds SELF segment.
    {
        Bytes bad = base_self;
        Put<uint64_t>(bad, 32 + 8, bad.size() + 0x100);
        CHECK(ComputeCanonicalIdentity(bad).status == ExecutableStatus::kMalformed);
    }

    // Duplicate SELF segment mapping targeting the same ph index.
    {
        Bytes bad = base_self;
        const uint64_t seg0_flags = *reinterpret_cast<const uint64_t*>(bad.data() + 32);
        Put<uint64_t>(bad, 32 + 32, seg0_flags);
        CHECK(ComputeCanonicalIdentity(bad).status == ExecutableStatus::kMalformed);
    }
}

void TestInstallerCacheRollbackAndHeadless(const fs::path& root) {
    const SyntheticExeSpec spec;
    const BuiltElf raw_elf = BuildSyntheticElf(spec);
    const Bytes orig_self = WrapAsSelf(raw_elf, spec);
    SyntheticExeSpec alt_spec = spec;
    alt_spec.self_header_size = 0x3ca0;
    alt_spec.self_meta_size = 0x14d;
    alt_spec.self_extra_pad = 0x200;
    alt_spec.include_version_and_comment = true;
    const Bytes alt_self = WrapAsSelf(BuildSyntheticElf(alt_spec), alt_spec);

    const fs::path tmp_orig = root / "orig_eboot.bin";
    WriteBytes(tmp_orig, orig_self);
    const std::string orig_sha = Sha256Hex(tmp_orig);
    const std::string canon_sha = ComputeCanonicalIdentity(orig_self).canonical_sha256;
    CHECK(!orig_sha.empty() && !canon_sha.empty() && orig_sha != canon_sha);

    GameBuild custom = SupportedBuilds()[0];
    custom.eboot_sha256 = orig_sha.c_str();
    custom.eboot_canonical_sha256 = canon_sha.c_str();
    const GameBuild builds[1] = {custom};

    // 1. Existing exact-hash fast path + legacy image.json (no eboot_canonical_sha256) compatibility.
    {
        const fs::path src = root / "src_exact";
        PopulateGameFolder(src, custom, orig_self);
        const GameCheck tree = CheckGameTree(src, builds);
        CHECK(tree.state == GameFileState::kValid && tree.executable_match == ExecutableMatchKind::kExactFileSha256);

        const GameRoots roots{root / "exact_prepared", root / "exact_image"};
        const InstallResult res = InstallFromFolder(src, roots, {}, builds);
        CHECK(res.status == InstallStatus::kInstalled && res.build == &builds[0]);
        CHECK(res.executable_match == ExecutableMatchKind::kExactFileSha256);

        // Simulate a legacy image.json without eboot_canonical_sha256.
        const GamePaths bp = BuildPaths(roots, custom);
        WriteText(bp.image_dir / "image.json",
                  "{\n  \"title_id\": \"" + std::string(custom.title_id) + "\",\n  \"app_ver\": \"" +
                      std::string(FinishedLayer(custom).app_ver) + "\",\n  \"eboot_sha256\": \"" + orig_sha + "\"\n}\n");
        const GameCheck legacy = CheckGameFiles(bp, builds);
        CHECK(legacy.state == GameFileState::kValid && legacy.build == &builds[0]);
    }

    // 2. Equivalent repacked SELF and raw decrypted ELF installation, original eboot preservation, cache invalidation.
    for (const bool use_elf : {false, true}) {
        const std::string tag = use_elf ? "elf" : "alt_self";
        const Bytes& eboot = use_elf ? raw_elf.elf : alt_self;
        const fs::path src = root / ("src_" + tag);
        PopulateGameFolder(src, custom, eboot);
        const std::string actual_sha = Sha256Hex(src / "eboot.bin");
        CHECK(actual_sha != orig_sha);

        const GameCheck tree = CheckGameTree(src, builds);
        CHECK(tree.state == GameFileState::kValid);
        CHECK(tree.executable_match == ExecutableMatchKind::kCanonicalFingerprint);
        CHECK(tree.executable_format == (use_elf ? ExecutableFormat::kElf : ExecutableFormat::kSelf));
        CHECK(tree.eboot_sha256 == actual_sha);
        CHECK(tree.eboot_canonical_sha256 == canon_sha);

        const GameRoots roots{root / (tag + "_prepared"), root / (tag + "_image")};
        const InstallResult res = InstallFromFolder(src, roots, {}, builds);
        CHECK(res.status == InstallStatus::kInstalled && res.build == &builds[0]);
        CHECK(res.executable_match == ExecutableMatchKind::kCanonicalFingerprint);
        CHECK(res.eboot_sha256 == actual_sha && res.eboot_canonical_sha256 == canon_sha);

        // Original eboot.bin is preserved unmodified.
        const GamePaths bp = BuildPaths(roots, custom);
        CHECK(ReadBytes(bp.app0 / "eboot.bin") == eboot);
        // image.json records BOTH actual file SHA-256 and canonical SHA-256.
        const std::string report = ReadText(bp.image_dir / "image.json");
        CHECK(JsonString(report, "eboot_sha256") == actual_sha);
        CHECK(JsonString(report, "eboot_canonical_sha256") == canon_sha);

        // Cache invalidation: swapping eboot.bin to another valid wrapper must invalidate the stale boot image!
        const Bytes& other = use_elf ? alt_self : raw_elf.elf;
        WriteBytes(bp.app0 / "eboot.bin", other);
        CHECK(CheckGameFiles(bp, builds).state == GameFileState::kDifferentVersion);
        // Rebuilding boot image makes it valid again.
        CHECK(BuildBootImage(bp.app0, bp.image_dir).empty());
        CHECK(CheckGameFiles(bp, builds).state == GameFileState::kValid);

        // Rollback preservation: attempting to install a mutated executable with replace_active leaves existing install intact.
        SyntheticExeSpec bad_spec = spec;
        bad_spec.code[0] ^= 0x55;
        const fs::path bad_src = root / ("bad_" + tag);
        PopulateGameFolder(bad_src, custom, BuildSyntheticElf(bad_spec).elf);
        InstallHooks replace;
        replace.replace_active = true;
        const InstallResult failed = InstallFromFolder(bad_src, roots, replace, builds);
        CHECK(!failed.ok());
        CHECK(CheckGameFiles(bp, builds).state == GameFileState::kValid);
        CHECK(ReadBytes(bp.app0 / "eboot.bin") == other);
    }

    // 3. Incorrect regional metadata with matching canonical fingerprint must be rejected.
    {
        const fs::path wrong_region = root / "wrong_region";
        PopulateGameFolder(wrong_region, custom, raw_elf.elf);
        WriteText(wrong_region / "sce_sys" / "param.sfo",
                  MakeSfo({{"TITLE", "Dragon's Crown Pro"},
                           {"TITLE_ID", "CUSA07001"},
                           {"CONTENT_ID", custom.content_id},
                           {"APP_VER", FinishedLayer(custom).app_ver},
                           {"VERSION", FinishedLayer(custom).sfo_version},
                           {"CATEGORY", "gd"}}));
        CHECK(CheckGameTree(wrong_region, builds).state == GameFileState::kDifferentVersion);
    }

    // 4. Headless CLI (--install and --check-game) with raw decrypted ELF.
    {
        const fs::path src = root / "src_headless_elf";
        PopulateGameFolder(src, custom, raw_elf.elf);
        const GameRoots roots{root / "hl_prepared", root / "hl_image"};
        std::vector<std::string> out_lines, err_lines;
        const HeadlessOutput output{[&](std::string_view l) { out_lines.emplace_back(l); },
                                    [&](std::string_view l) { err_lines.emplace_back(l); }};
        const HeadlessPaths locate = [&](GamePaths& paths, std::string&) {
            paths = ActiveBuildPaths(roots, builds);
            return true;
        };
        const std::vector<std::string> install_args = {"--install", Utf8(src)};
        CHECK(RunHeadless(install_args, output, locate, builds) == kHeadlessOk);
        CHECK(err_lines.empty());
        CHECK(std::any_of(out_lines.begin(), out_lines.end(),
                          [&](const std::string& l) { return l.find(canon_sha) != std::string::npos; }));

        out_lines.clear();
        const std::vector<std::string> check_args = {"--check-game"};
        CHECK(RunHeadless(check_args, output, locate, builds) == kHeadlessOk);
        CHECK(std::any_of(out_lines.begin(), out_lines.end(),
                          [](const std::string& l) { return l == "Game files: ready"; }));
        CHECK(std::any_of(out_lines.begin(), out_lines.end(),
                          [&](const std::string& l) { return l.find("canonical match") != std::string::npos; }));
    }
}

void TestExtractedPartialUpdate(const fs::path& root) {
    std::array<GameBuild, 2> builds{SupportedBuilds()[2], SupportedBuilds()[3]};
    const GameRoots roots{root / "prepared", root / "image"};
    const fs::path base_source = root / "base";
    const fs::path update = root / "extracted-update";
    const fs::path sfo = update / "sce_sys" / "param.sfo";
    SyntheticExeSpec update_spec;
    update_spec.code.front() = 0xc3;
    const Bytes base_elf = BuildSyntheticElf({}).elf;
    const BuiltElf update_executable = BuildSyntheticElf(update_spec);
    const Bytes& update_elf = update_executable.elf;
    PopulateGameFolder(base_source, builds.front(), base_elf);
    WriteBytes(update / "eboot.bin", update_elf);
    WriteText(update / builds.back().regional_archive, "update archive");
    for (const char* name : builds.back().extra_files) {
        WriteText(update / name, "update file");
    }
    const auto update_metadata = [&](const char* category, const char* title_id, const char* version) {
        return MakeSfo({{"TITLE_ID", title_id}, {"CONTENT_ID", builds.back().content_id},
                        {"APP_VER", version}, {"VERSION", FinishedLayer(builds.back()).sfo_version},
                        {"CATEGORY", category}});
    };
    const std::string valid_sfo = update_metadata("gp", builds.back().title_id, FinishedLayer(builds.back()).app_ver);
    WriteText(sfo, valid_sfo);
    const fs::path update_self = root / "update.self";
    WriteBytes(update_self, WrapAsSelf(update_executable, update_spec));
    const std::string base_sha = Sha256Hex(base_source / "eboot.bin");
    const std::string update_sha = Sha256Hex(update_self);
    const std::string update_canonical = ComputeCanonicalIdentity(update_elf).canonical_sha256;
    builds.front().eboot_sha256 = base_sha.c_str();
    builds.front().eboot_canonical_sha256 = nullptr;
    builds.back().eboot_sha256 = update_sha.c_str();
    builds.back().eboot_canonical_sha256 = update_canonical.c_str();

    InstallHooks hooks;
    hooks.expected = PackageKind::kUpdate;
    CHECK(!fs::exists(update / "sce_module"));
    CHECK(!fs::exists(update / "DRACRO.CPK"));
    CHECK(InstallGame(update, roots, hooks, builds).status == InstallStatus::kUpdateNeedsBase);

    InstallHooks base_hooks;
    base_hooks.expected = PackageKind::kBase;
    CHECK(InstallGame(update, roots, base_hooks, builds).status == InstallStatus::kExpectedBasePackage);
    CHECK(InstallGame(base_source, roots, base_hooks, builds).ok());
    const GamePaths installed_base = BuildPaths(roots, builds.front());
    const std::string base_marker = ReadText(installed_base.app0 / kPreparedMarker);
    const std::string base_sfo = ReadText(installed_base.app0 / "sce_sys" / "param.sfo");

    WriteText(sfo, update_metadata("gp", "CUSA10454", FinishedLayer(builds.back()).app_ver));
    CHECK(!InstallGame(update, roots, hooks, builds).ok());
    WriteText(sfo, update_metadata("gp", builds.back().title_id, "01.99"));
    CHECK(!InstallGame(update, roots, hooks, builds).ok());
    WriteText(sfo, update_metadata("gd", builds.back().title_id, FinishedLayer(builds.back()).app_ver));
    CHECK(!InstallGame(update, roots, hooks, builds).ok());
    WriteText(sfo, valid_sfo);
    WriteBytes(update / "eboot.bin", base_elf);
    CHECK(!InstallGame(update, roots, hooks, builds).ok());
    WriteBytes(update / "eboot.bin", update_elf);

    const InstallResult result = InstallGame(update, roots, hooks, builds);
    if (!result.ok()) std::fprintf(stderr, "Partial update failed: %s\n", result.detail.c_str());
    CHECK(result.status == InstallStatus::kInstalled && result.build == &builds.back());
    CHECK(result.executable_match == ExecutableMatchKind::kCanonicalFingerprint);
    const GamePaths installed_update = BuildPaths(roots, builds.back());
    CHECK(CheckGameFiles(installed_update, builds, true).state == GameFileState::kValid);
    CHECK(LastPreparedBuild(roots, builds) == &builds.back());
    CHECK(ReadText(installed_update.app0 / "DRACRO.CPK") == "cpk");
    CHECK(ReadText(installed_update.app0 / builds.back().regional_archive) == "update archive");
    CHECK(ReadText(installed_base.app0 / kPreparedMarker) == base_marker);
    CHECK(ReadText(installed_base.app0 / "sce_sys" / "param.sfo") == base_sfo);
    CHECK(ReadBytes(installed_base.app0 / "eboot.bin") == base_elf);
    CHECK(ReadBytes(update / "eboot.bin") == update_elf && ReadText(sfo) == valid_sfo);
    CHECK(ReadText(update / builds.back().regional_archive) == "update archive");
    CHECK(InstalledUpdatesOf(roots, builds.front().title_id, builds).size() == 1);

    const fs::path complete = root / "complete";
    PopulateGameFolder(complete, builds.back(), update_elf);
    for (const char* name : builds.back().extra_files) {
        WriteText(complete / name, "complete game file");
    }
    WriteText(complete / "sce_sys" / "param.sfo",
              update_metadata("gd", builds.back().title_id, FinishedLayer(builds.back()).app_ver));
    const GameRoots complete_roots{root / "complete-prepared", root / "complete-image"};
    CHECK(InstallGame(complete, complete_roots, hooks, builds).status == InstallStatus::kExpectedUpdatePackage);
    CHECK(InstallGame(complete, complete_roots, base_hooks, builds).ok());
    const auto complete_builds = InstalledBuilds(complete_roots, builds);
    CHECK(complete_builds.size() == 1 && complete_builds.front().provenance == InstallProvenance::kCompletePackage);
}

std::vector<fs::path> LocalEbootCandidates(const fs::path& repo) {
    std::vector<fs::path> candidates;
    for (const char* parent : {"game/prepared", "game/extracted", "game/research", "build/research/archaeology/data"}) {
        std::error_code ec;
        for (fs::directory_iterator it(repo / parent, ec), end; !ec && it != end; it.increment(ec)) {
            const fs::path eboot = it->path() / "eboot.bin";
            if (fs::is_regular_file(eboot, ec)) {
                candidates.push_back(eboot);
            }
        }
    }
    return candidates;
}

void TestRealLocalBinaries() {
    const fs::path repo(DCP_SOURCE_DIR);
    std::map<std::string, std::string> verified;
    for (const fs::path& eboot : LocalEbootCandidates(repo)) {
        const std::string file_sha = Sha256Hex(eboot);
        const GameBuild* match = nullptr;
        for (const GameBuild& build : SupportedBuilds()) {
            if (file_sha == build.eboot_sha256) {
                match = &build;
            }
        }
        if (!match || verified.count(match->folder)) {
            continue;
        }
        CHECK(match->eboot_canonical_sha256 != nullptr);
        if (!match->eboot_canonical_sha256) {
            continue;
        }
        const CanonicalIdentity self_id = ComputeCanonicalIdentity(eboot);
        CHECK(self_id.status == ExecutableStatus::kOk && self_id.format == ExecutableFormat::kSelf);
        CHECK(self_id.canonical_sha256 == match->eboot_canonical_sha256);

        const Bytes raw = ReadBytes(eboot);
        const ParsedExecutable parsed = ParsePlaintextExecutable(raw);
        CHECK(parsed.status == ExecutableStatus::kOk);
        const CanonicalIdentity elf_id = ComputeCanonicalIdentity(parsed.elf);
        CHECK(elf_id.status == ExecutableStatus::kOk && elf_id.format == ExecutableFormat::kElf);
        CHECK(elf_id.canonical_sha256 == match->eboot_canonical_sha256);

        const scan::ExecutableInfo scan_info = scan::ParseExecutable(parsed.elf);
        CHECK(scan_info.valid && scan_info.mappable && scan_info.is_elf);
        verified[match->folder] = match->label;
    }
    std::printf("real local binaries verified: %zu\n", verified.size());
    for (const GameBuild& build : SupportedBuilds()) {
        std::printf("  %s: %s, canonical fallback %s\n", build.label,
                    verified.count(build.folder) ? "actual local binary verified" : "no local binary (synthetic fixtures only)",
                    build.eboot_canonical_sha256 ? "recorded" : "none (exact SHA-256 only)");
    }
}

} // namespace

int main(int argc, char** argv) {
    const fs::path root = IsolatedTempDir();
    TestExtractedPartialUpdate(root / "partial");
    if (argc != 2 || std::string_view(argv[1]) != "game-install") {
        TestEquivalenceAndMutations();
        TestSecurityAndMalformedInputs();
        TestInstallerCacheRollbackAndHeadless(root);
        TestRealLocalBinaries();
    }
    std::error_code ec;
    if (fs::canonical(root) != root || !root.filename().string().starts_with("dcp_exec_identity_tests_")) {
        std::fputs("Unexpected executable identity test directory. Cleanup stopped.\n", stderr);
        return 1;
    }
    fs::remove_all(root, ec);
    CHECK(!ec);
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
