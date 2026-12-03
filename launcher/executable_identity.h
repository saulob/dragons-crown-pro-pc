// Canonical executable identity for plaintext PS4 SELF and decrypted x86-64 ELF images.
// Validates headers, segments and PS4 dynamic metadata before hashing execution-relevant content.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace dcp {

enum class ExecutableFormat {
    kUnknown,
    kSelf,
    kElf,
};

enum class ExecutableMatchKind {
    kNone,
    kExactFileSha256,
    kCanonicalFingerprint,
};

enum class ExecutableStatus {
    kOk,
    kReadError,
    kUnsupportedFormat,
    kEncrypted,
    kMalformed,
};

struct ElfProgramHeader {
    uint32_t type = 0;
    uint32_t flags = 0;
    uint64_t offset = 0;
    uint64_t vaddr = 0;
    uint64_t paddr = 0;
    uint64_t filesz = 0;
    uint64_t memsz = 0;
    uint64_t align = 0;
};

struct ParsedExecutable {
    ExecutableStatus status = ExecutableStatus::kMalformed;
    ExecutableFormat format = ExecutableFormat::kUnknown;
    std::vector<uint8_t> elf;
    uint16_t elf_type = 0;
    uint16_t machine = 0;
    uint64_t entry = 0;
    std::vector<ElfProgramHeader> ph;
    std::string error;
};

struct SegmentDigest {
    uint32_t type = 0;
    uint32_t flags = 0;
    uint64_t vaddr = 0;
    uint64_t filesz = 0;
    uint64_t memsz = 0;
    std::string sha256;
};

inline constexpr char kCanonicalAlgorithm[] = "DCP-CANON-EXE-V1";

struct CanonicalIdentity {
    ExecutableStatus status = ExecutableStatus::kMalformed;
    ExecutableFormat format = ExecutableFormat::kUnknown;
    std::string canonical_sha256;
    std::string error;
};

// Parses a plaintext PS4 SELF or raw decrypted x86-64 ELF into a validated ELF image.
// Used by boot image construction (for both eboot.bin and bundled modules).
ParsedExecutable ParsePlaintextExecutable(std::span<const uint8_t> data);

// Strictly validates an executable (eboot.bin) and computes its deterministic canonical SHA-256.
// Fails closed on encrypted, compressed, malformed, truncated or invalid executables.
CanonicalIdentity ComputeCanonicalIdentity(std::span<const uint8_t> data);
CanonicalIdentity ComputeCanonicalIdentity(const std::filesystem::path& path);

// SHA-256 of each segment the canonical identity covers, in program header order; empty when the executable is invalid.
std::vector<SegmentDigest> ComputeSegmentDigests(std::span<const uint8_t> data);

const char* ExecutableFormatName(ExecutableFormat format);
const char* ExecutableStatusName(ExecutableStatus status);

} // namespace dcp
