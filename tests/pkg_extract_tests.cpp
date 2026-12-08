// Package unpacking (launcher/pkg_extract.cpp, pkg_xts.h): the fused AES-XTS against the earlier per-byte algorithm and a
// per-block reference, and Package::Extract over a synthetic fake package (real RSA, CBC, HMAC and XTS layers made by
// this file) in both the pipelined and the sequential form: byte-identical output, stored and deflated blocks, files
// spanning several chunks, empty files, cancellation at every point, read and write failures, and the per-file
// statistics. The timings at the end are information, not assertions.
// Run: dcp-pkg-extract-tests

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#include "crypto.h"
#include "install_benchmark.h"
#include "pkg_extract.h"
#include "pkg_keys.h"
#include "pkg_xts.h"

namespace {

namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;
using dcp::crypto::AesKey;
using dcp::crypto::AesMode;
using Clock = std::chrono::steady_clock;

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("  FAIL %s\n", what.c_str());
    }
}

double SecondsSince(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed) : state(seed * 0x9E3779B97F4A7C15ull + 1) {}
    uint64_t Next() {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state;
    }
    Bytes Random(size_t size) {
        Bytes out(size);
        for (size_t i = 0; i < size; i += 8) {
            const uint64_t value = Next();
            std::memcpy(&out[i], &value, std::min<size_t>(8, size - i));
        }
        return out;
    }
};

// A directory made for one test below the system temporary directory, removed with the checks of AGENTS.md: never
// empty, never the temporary directory itself, always inside it and with this test's prefix.
class TempDir {
public:
    TempDir() {
        static int counter = 0;
#ifdef _WIN32
        const long pid = long(_getpid());
#else
        const long pid = long(getpid());
#endif
        root_ = fs::weakly_canonical(fs::temp_directory_path());
        path_ = root_ / ("dcp-pkg-extract-tests-" + std::to_string(pid) + "-" + std::to_string(++counter));
        std::error_code ec;
        fs::create_directories(path_, ec);
    }
    ~TempDir() {
        std::error_code ec;
        const fs::path resolved = fs::weakly_canonical(path_, ec);
        const bool inside = !ec && !root_.empty() && resolved != root_ && resolved.parent_path() == root_ &&
                            resolved.filename().string().rfind("dcp-pkg-extract-tests-", 0) == 0;
        if (inside) fs::remove_all(resolved, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    const fs::path& path() const { return path_; }

private:
    fs::path root_, path_;
};

// ---- RSA-2048 PKCS#1 v1.5 encryption with a public key (the package side of RsaDecryptPkcs1) ---------------------------

using Big = std::vector<uint32_t>; // little-endian limbs

Big FromBe(const uint8_t* bytes, size_t size) {
    Big out((size + 3) / 4, 0);
    for (size_t i = 0; i < size; ++i) out[i / 4] |= uint32_t(bytes[size - 1 - i]) << (8 * (i % 4));
    return out;
}

Bytes ToBe(const Big& value, size_t size) {
    Bytes out(size);
    for (size_t i = 0; i < size; ++i) out[size - 1 - i] = uint8_t(value[i / 4] >> (8 * (i % 4)));
    return out;
}

bool AtLeast(const Big& a, const Big& n) {
    for (size_t i = a.size(); i-- > 0;) {
        const uint32_t limb = i < n.size() ? n[i] : 0;
        if (a[i] != limb) return a[i] > limb;
    }
    return true;
}

void Subtract(Big& a, const Big& n) {
    int64_t borrow = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        const int64_t value = int64_t(a[i]) - (i < n.size() ? n[i] : 0) - borrow;
        a[i] = uint32_t(value);
        borrow = value < 0 ? 1 : 0;
    }
}

Big MulMod(const Big& a, const Big& b, const Big& n) {
    std::vector<uint32_t> product(a.size() + b.size(), 0);
    for (size_t i = 0; i < a.size(); ++i) {
        uint64_t carry = 0;
        for (size_t j = 0; j < b.size(); ++j) {
            const uint64_t value = uint64_t(a[i]) * b[j] + product[i + j] + carry;
            product[i + j] = uint32_t(value);
            carry = value >> 32;
        }
        product[i + b.size()] = uint32_t(carry);
    }
    Big remainder(n.size() + 1, 0);
    for (size_t bit = product.size() * 32; bit-- > 0;) {
        uint32_t carry = (product[bit / 32] >> (bit % 32)) & 1;
        for (uint32_t& limb : remainder) {
            const uint32_t next = limb >> 31;
            limb = limb << 1 | carry;
            carry = next;
        }
        if (AtLeast(remainder, n)) Subtract(remainder, n);
    }
    remainder.resize(n.size());
    return remainder;
}

// The 32-byte `message` as the cipher text a package carries, 256 bytes.
Bytes RsaEncrypt(const uint8_t (&modulus)[256], const Bytes& message, Rng& rng) {
    Bytes padded(256, 0);
    padded[1] = 2;
    const size_t padding = 256 - 3 - message.size();
    for (size_t i = 0; i < padding; ++i) {
        uint8_t value = 0;
        while (value == 0) value = uint8_t(rng.Next() >> 24);
        padded[2 + i] = value;
    }
    std::copy(message.begin(), message.end(), padded.begin() + 3 + padding);
    const Big n = FromBe(modulus, sizeof(modulus));
    const Big base = FromBe(padded.data(), padded.size());
    Big result = base;
    for (int i = 0; i < 16; ++i) result = MulMod(result, result, n); // base^65536
    result = MulMod(result, base, n);                               // base^65537
    return ToBe(result, 256);
}

// ---- AES-XTS: the earlier algorithm, a per-block reference, and an encryptor ---------------------------------------------

constexpr size_t kSector = 0x1000;

void Double(uint64_t& low, uint64_t& high) {
    const uint64_t carry = high >> 63;
    high = high << 1 | low >> 63;
    low = low << 1 ^ (carry ? 0x87 : 0);
}

// pkg_extract.cpp's ReadPfs before the pipeline: whole-buffer mask array, a byte loop for each XOR pass.
bool LegacyXtsDecrypt(AesKey& data_key, AesKey& tweak_key, uint64_t first_sector, Bytes& buffer) {
    const size_t length = buffer.size(), sectors = length / kSector;
    Bytes mask(length), tweaks(sectors * 16, 0);
    for (size_t s = 0; s < sectors; ++s) {
        const uint64_t sector = first_sector + s;
        std::memcpy(&tweaks[s * 16], &sector, sizeof(sector));
    }
    if (!tweak_key.Encrypt(tweaks.data(), tweaks.size())) return false;
    for (size_t s = 0; s < sectors; ++s) {
        uint64_t low, high;
        std::memcpy(&low, &tweaks[s * 16], 8);
        std::memcpy(&high, &tweaks[s * 16 + 8], 8);
        for (size_t block = 0; block < kSector; block += 16) {
            std::memcpy(&mask[s * kSector + block], &low, 8);
            std::memcpy(&mask[s * kSector + block + 8], &high, 8);
            Double(low, high);
        }
    }
    for (size_t i = 0; i < length; ++i) buffer[i] ^= mask[i];
    if (!data_key.Decrypt(buffer.data(), length)) return false;
    for (size_t i = 0; i < length; ++i) buffer[i] ^= mask[i];
    return true;
}

// The textbook formula, one 16-byte block per AES call.
Bytes ReferenceXts(AesKey& data_key, AesKey& tweak_key, uint64_t first_sector, const Bytes& input, bool decrypt) {
    Bytes out = input;
    for (size_t s = 0; s < input.size() / kSector; ++s) {
        uint8_t tweak[16] = {};
        const uint64_t sector = first_sector + s;
        std::memcpy(tweak, &sector, sizeof(sector));
        tweak_key.Encrypt(tweak, 16);
        uint64_t low, high;
        std::memcpy(&low, tweak, 8);
        std::memcpy(&high, tweak + 8, 8);
        for (size_t block = 0; block < kSector; block += 16) {
            uint8_t mask[16], data[16];
            std::memcpy(mask, &low, 8);
            std::memcpy(mask + 8, &high, 8);
            std::memcpy(data, &out[s * kSector + block], 16);
            for (int i = 0; i < 16; ++i) data[i] ^= mask[i];
            if (decrypt) data_key.Decrypt(data, 16);
            else data_key.Encrypt(data, 16);
            for (int i = 0; i < 16; ++i) data[i] ^= mask[i];
            std::memcpy(&out[s * kSector + block], data, 16);
            Double(low, high);
        }
    }
    return out;
}

void XtsEncrypt(AesKey& data_key, AesKey& tweak_key, uint64_t first_sector, Bytes& buffer) {
    const size_t length = buffer.size(), sectors = length / kSector;
    Bytes mask(length), tweaks(sectors * 16, 0);
    for (size_t s = 0; s < sectors; ++s) {
        const uint64_t sector = first_sector + s;
        std::memcpy(&tweaks[s * 16], &sector, sizeof(sector));
    }
    tweak_key.Encrypt(tweaks.data(), tweaks.size());
    for (size_t s = 0; s < sectors; ++s) {
        uint64_t low, high;
        std::memcpy(&low, &tweaks[s * 16], 8);
        std::memcpy(&high, &tweaks[s * 16 + 8], 8);
        for (size_t block = 0; block < kSector; block += 16) {
            std::memcpy(&mask[s * kSector + block], &low, 8);
            std::memcpy(&mask[s * kSector + block + 8], &high, 8);
            Double(low, high);
        }
    }
    for (size_t i = 0; i < length; ++i) buffer[i] ^= mask[i];
    data_key.Encrypt(buffer.data(), length);
    for (size_t i = 0; i < length; ++i) buffer[i] ^= mask[i];
}

void TestXts() {
    std::printf("AES-XTS\n");
    Rng rng(1);
    const Bytes key_bytes = rng.Random(32);
    AesKey data_key, tweak_key;
    Check(data_key.Init(AesMode::kEcb, key_bytes.data()) && tweak_key.Init(AesMode::kEcb, key_bytes.data() + 16), "XTS keys");

    for (const size_t sectors : {size_t(1), size_t(2), size_t(15), size_t(16), size_t(17), size_t(21), size_t(64)}) {
        const Bytes plain = rng.Random(sectors * kSector);
        const uint64_t first = 12345 + sectors;
        Bytes cipher = plain;
        XtsEncrypt(data_key, tweak_key, first, cipher);
        Check(cipher != plain, "XTS encryption changes the data (" + std::to_string(sectors) + " sectors)");

        Bytes fused = cipher, legacy = cipher, tweaks;
        Check(dcp::XtsDecrypt(data_key, tweak_key, first, fused.data(), fused.size(), tweaks), "XtsDecrypt succeeds");
        Check(LegacyXtsDecrypt(data_key, tweak_key, first, legacy), "the earlier algorithm succeeds");
        Check(fused == plain, "XtsDecrypt restores the data (" + std::to_string(sectors) + " sectors)");
        Check(fused == legacy, "XtsDecrypt equals the earlier algorithm (" + std::to_string(sectors) + " sectors)");
        if (sectors <= 17) {
            Check(ReferenceXts(data_key, tweak_key, first, cipher, true) == plain, "the per-block reference decrypts it");
            Check(ReferenceXts(data_key, tweak_key, first, plain, false) == cipher, "the per-block reference encrypts it");
        }
    }
    Bytes unaligned(kSector + 16), tweaks;
    Check(!dcp::XtsDecrypt(data_key, tweak_key, 0, unaligned.data(), unaligned.size(), tweaks), "a partial sector is refused");
    Check(dcp::XtsDecrypt(data_key, tweak_key, 0, unaligned.data(), 0, tweaks), "an empty range is accepted");

    // A high sector number and the tweak's carry across the 64-bit halves.
    Bytes big = rng.Random(4 * kSector), expected;
    expected = big;
    XtsEncrypt(data_key, tweak_key, 0xFFFFFFFFFFFFFFFEull, big);
    Check(dcp::XtsDecrypt(data_key, tweak_key, 0xFFFFFFFFFFFFFFFEull, big.data(), big.size(), tweaks) && big == expected,
          "sector numbers near 2^64 round-trip");
}

// ---- A synthetic fake package --------------------------------------------------------------------------------------------

struct FixtureFile {
    std::string path;
    Bytes data;
};

struct FixtureOptions {
    bool corrupt_deflate = false;
};

constexpr uint64_t kBlock = 0x10000;

void PutLe(Bytes& out, size_t at, uint64_t value, size_t size) {
    for (size_t i = 0; i < size; ++i) out[at + i] = uint8_t(value >> (8 * i));
}

void PutBe(Bytes& out, size_t at, uint64_t value, size_t size) {
    for (size_t i = 0; i < size; ++i) out[at + size - 1 - i] = uint8_t(value >> (8 * i));
}

size_t Align(size_t value, size_t to) {
    return (value + to - 1) / to * to;
}

struct Dirent {
    std::string name;
    uint32_t inode;
    int32_t type;
};

Bytes DirectoryBlock(const std::vector<Dirent>& entries) {
    Bytes block(kBlock, 0);
    size_t at = 0;
    for (const Dirent& entry : entries) {
        const size_t size = Align(16 + entry.name.size() + 1, 8);
        PutLe(block, at, entry.inode, 4);
        PutLe(block, at + 4, uint32_t(entry.type), 4);
        PutLe(block, at + 8, entry.name.size(), 4);
        PutLe(block, at + 12, size, 4);
        std::memcpy(&block[at + 16], entry.name.data(), entry.name.size());
        at += size;
    }
    return block;
}

Bytes MakeSfo() {
    return Bytes{'P', 'S', 'F', 0, 1, 1, 0, 0};
}

// Builds the package at `path`; the files' paths are relative with '/' separators.
void BuildPackage(const fs::path& path, const std::vector<FixtureFile>& files, const FixtureOptions& options = {}) {
    Rng rng(7);
    AesKey data_key, tweak_key;

    // The inner file system: inodes 0 (super-root) and 1 (uroot), the directories, then the files.
    std::set<std::string> directories;
    for (const FixtureFile& file : files) {
        for (size_t slash = file.path.find('/'); slash != std::string::npos; slash = file.path.find('/', slash + 1)) {
            directories.insert(file.path.substr(0, slash));
        }
    }
    std::vector<std::string> dir_list(directories.begin(), directories.end());
    std::map<std::string, uint32_t> inode_of;
    uint32_t next = 2;
    for (const std::string& dir : dir_list) inode_of[dir] = next++;
    for (const FixtureFile& file : files) inode_of[file.path] = next++;
    const uint32_t inode_count = next;

    struct Node {
        uint16_t mode;
        uint64_t size;
        uint32_t blocks, loc;
    };
    std::vector<Node> nodes(inode_count);
    const uint32_t first_directory_block = 2;
    const uint32_t directory_count = 2 + uint32_t(dir_list.size());
    uint32_t data_block = first_directory_block + directory_count;
    for (uint32_t i = 0; i < directory_count; ++i) nodes[i] = {0x41ED, kBlock, 1, first_directory_block + i};
    for (const FixtureFile& file : files) {
        const uint32_t blocks = uint32_t((file.data.size() + kBlock - 1) / kBlock);
        nodes[inode_of[file.path]] = {0x81A4, file.data.size(), blocks, blocks ? data_block : 0};
        data_block += blocks;
    }
    const uint32_t num_blocks = data_block;

    Bytes inner(size_t(num_blocks) * kBlock, 0);
    PutLe(inner, 8, 20130315, 8);
    PutLe(inner, 32, kBlock, 4);
    PutLe(inner, 40, num_blocks, 8);
    PutLe(inner, 48, inode_count, 8);
    PutLe(inner, 64, 1, 8);
    PutLe(inner, 72, 0, 8);
    for (uint32_t i = 0; i < inode_count; ++i) {
        const size_t at = kBlock + size_t(i) * 0xA8;
        PutLe(inner, at, nodes[i].mode, 2);
        PutLe(inner, at + 2, 1, 2);
        PutLe(inner, at + 8, nodes[i].size, 8);
        PutLe(inner, at + 16, nodes[i].size, 8);
        PutLe(inner, at + 96, nodes[i].blocks, 4);
        PutLe(inner, at + 100, nodes[i].loc, 4);
    }
    const auto children = [&](const std::string& prefix) {
        std::vector<Dirent> entries;
        for (const auto& [name, inode] : inode_of) {
            const size_t slash = name.rfind('/');
            const std::string parent = slash == std::string::npos ? "" : name.substr(0, slash);
            if (parent != prefix) continue;
            entries.push_back({slash == std::string::npos ? name : name.substr(slash + 1), inode,
                               inode < 2 + dir_list.size() ? 3 : 2});
        }
        return entries;
    };
    const auto place = [&](uint32_t block, const Bytes& data) { std::copy(data.begin(), data.end(), inner.begin() + size_t(block) * kBlock); };
    place(first_directory_block, DirectoryBlock({{"uroot", 1, 3}}));
    place(first_directory_block + 1, DirectoryBlock(children("")));
    for (size_t i = 0; i < dir_list.size(); ++i) place(first_directory_block + 2 + uint32_t(i), DirectoryBlock(children(dir_list[i])));
    for (const FixtureFile& file : files) {
        if (!file.data.empty()) place(nodes[inode_of[file.path]].loc, file.data);
    }

    // PFSC: a block map, then each block deflated when that makes it shorter than a block.
    const size_t map_offset = 0x400, map_bytes = (size_t(num_blocks) + 1) * 8;
    Bytes pfsc(map_offset + map_bytes, 0);
    PutLe(pfsc, 0, 0x43534650, 4);
    PutLe(pfsc, 4, 0, 4);
    PutLe(pfsc, 8, 6, 4);
    PutLe(pfsc, 12, kBlock, 4);
    PutLe(pfsc, 16, kBlock, 8);
    PutLe(pfsc, 24, map_offset, 8);
    PutLe(pfsc, 32, pfsc.size(), 8);
    PutLe(pfsc, 40, uint64_t(num_blocks) * kBlock, 8);
    bool corrupted = false;
    for (uint32_t b = 0; b < num_blocks; ++b) {
        PutLe(pfsc, map_offset + size_t(b) * 8, pfsc.size(), 8);
        const uint8_t* block = &inner[size_t(b) * kBlock];
        Bytes packed(compressBound(uLong(kBlock)));
        uLongf length = uLongf(packed.size());
        compress2(packed.data(), &length, block, uLong(kBlock), 1);
        if (length < kBlock) {
            packed.resize(length);
            if (options.corrupt_deflate && !corrupted && b > data_block / 2) {
                packed[2] = 0x07;
                corrupted = true;
            }
        } else {
            packed.assign(block, block + kBlock);
        }
        pfsc.insert(pfsc.end(), packed.begin(), packed.end());
    }
    PutLe(pfsc, map_offset + size_t(num_blocks) * 8, pfsc.size(), 8);

    // The outer image: a plain header area that holds the key seed, then the PFSC image under AES-XTS.
    const size_t pfsc_at = 0x20000;
    const Bytes ekpfs = rng.Random(32), seed = rng.Random(16);
    Bytes image(Align(pfsc_at + pfsc.size(), kBlock), 0);
    std::copy(seed.begin(), seed.end(), image.begin() + 0x370);
    std::copy(pfsc.begin(), pfsc.end(), image.begin() + pfsc_at);
    uint8_t input[20], digest[32];
    const uint32_t one = 1;
    std::memcpy(input, &one, 4);
    std::memcpy(input + 4, seed.data(), 16);
    dcp::crypto::HmacSha256(ekpfs.data(), ekpfs.size(), input, sizeof(input), digest);
    data_key.Init(AesMode::kEcb, digest + 16);
    tweak_key.Init(AesMode::kEcb, digest);
    Bytes encrypted(image.begin() + pfsc_at, image.end());
    XtsEncrypt(data_key, tweak_key, pfsc_at / kSector, encrypted);
    std::copy(encrypted.begin(), encrypted.end(), image.begin() + pfsc_at);

    // The package: header, entry table, the key entries, param.sfo, an icon, then the image.
    const Bytes dk3 = rng.Random(32);
    Bytes keys(2048, 0);
    const Bytes key3 = RsaEncrypt(dcp::pkg_keys::kPkgDerivedKey3KeysetModulus, dk3, rng);
    std::copy(key3.begin(), key3.end(), keys.begin() + 32 + 7 * 32 + 3 * 256);
    const Bytes sfo = MakeSfo(), icon = rng.Random(300);
    struct EntrySpec {
        uint32_t id, flags2;
        Bytes data;
    };
    std::vector<EntrySpec> specs{{0x10, 0, keys}, {0x20, 3u << 12, Bytes(256)}, {0x1000, 0, sfo}, {0x1200, 0, icon}};
    const size_t table_at = 0x1000;
    size_t at = Align(table_at + specs.size() * 32, 0x100);
    std::vector<size_t> offsets;
    for (const EntrySpec& spec : specs) {
        offsets.push_back(at);
        at = Align(at + spec.data.size(), 0x100);
    }
    const size_t pfs_at = Align(at, 0x10000);
    Bytes pkg(pfs_at + image.size(), 0);
    PutBe(pkg, 0, 0x7F434E54, 4);
    std::memcpy(&pkg[0x40], "UP0000-CUSA00000_00-TESTPACKAGE00000", 0x24);
    PutBe(pkg, 0x10, specs.size(), 4);
    PutBe(pkg, 0x18, table_at, 4);
    PutBe(pkg, 0x30, offsets[0], 8);
    PutBe(pkg, 0x38, pfs_at - offsets[0], 8);
    PutBe(pkg, 0x410, pfs_at, 8);
    PutBe(pkg, 0x418, image.size(), 8);
    PutBe(pkg, 0x430, pkg.size(), 8);
    PutBe(pkg, 0x43C, image.size() / 2, 4);
    for (size_t i = 0; i < specs.size(); ++i) {
        uint8_t* entry = &pkg[table_at + i * 32];
        Bytes raw(32, 0);
        PutBe(raw, 0, specs[i].id, 4);
        PutBe(raw, 12, specs[i].flags2, 4);
        PutBe(raw, 16, offsets[i], 4);
        PutBe(raw, 20, specs[i].data.size(), 4);
        std::memcpy(entry, raw.data(), 32);
        if (specs[i].id == 0x20) {
            uint8_t ivkey[32], material[64];
            std::memcpy(material, raw.data(), 32);
            std::memcpy(material + 32, dk3.data(), 32);
            dcp::crypto::Sha256(material, sizeof(material), ivkey);
            Bytes cipher = RsaEncrypt(dcp::pkg_keys::kFakeKeysetModulus, ekpfs, rng);
            AesKey cbc;
            cbc.Init(AesMode::kCbc, ivkey + 16);
            uint8_t iv[16];
            std::memcpy(iv, ivkey, 16);
            cbc.Encrypt(cipher.data(), cipher.size(), iv);
            specs[i].data = cipher;
        }
        std::copy(specs[i].data.begin(), specs[i].data.end(), pkg.begin() + offsets[i]);
    }
    std::copy(image.begin(), image.end(), pkg.begin() + pfs_at);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(pkg.data()), std::streamsize(pkg.size()));
}

std::vector<FixtureFile> StandardFiles() {
    Rng rng(3);
    FixtureFile eboot{"eboot.bin", rng.Random(4 * 1024 * 1024 + 123)};
    Bytes text(5 * 1024 * 1024 + 4567);
    for (size_t i = 0; i < text.size(); ++i) text[i] = uint8_t("Dragon's Crown "[i % 15] + (i / 100000));
    eboot.data.insert(eboot.data.end(), text.begin(), text.end());
    return {eboot,
            {"Image0/data.bin", rng.Random(0x10000 + 13)},
            {"Image0/Sub/empty.bin", {}},
            {"Image0/Sub/small.txt", {'h', 'e', 'l', 'l', 'o'}},
            {"readme.txt", Bytes(3 * kBlock, 'x')}};
}

Bytes ReadAll(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(in), {});
}

// Every file of the package present and equal, and nothing else but sce_sys.
bool TreeMatches(const fs::path& out, const std::vector<FixtureFile>& files, std::string& why) {
    std::set<fs::path> expected;
    for (const FixtureFile& file : files) {
        const fs::path path = out / file.path;
        expected.insert(path);
        std::error_code ec;
        if (!fs::is_regular_file(path, ec)) {
            why = "missing " + file.path;
            return false;
        }
        if (ReadAll(path) != file.data) {
            why = "different bytes in " + file.path;
            return false;
        }
    }
    for (const auto& entry : fs::recursive_directory_iterator(out)) {
        if (entry.is_regular_file() && !expected.count(entry.path()) &&
            entry.path().lexically_relative(out).begin()->string() != "sce_sys") {
            why = "extra file " + entry.path().string();
            return false;
        }
    }
    return true;
}

dcp::PackageResult OpenPackage(dcp::Package& package, const fs::path& path) {
    if (const dcp::PackageResult opened = package.Open(path); !opened.ok()) return opened;
    return package.LoadFiles();
}

// A hang is a failure that must not stall the suite.
template <class F>
auto Bounded(F&& work, const char* what) {
    auto done = std::async(std::launch::async, std::forward<F>(work));
    if (done.wait_for(std::chrono::seconds(90)) != std::future_status::ready) {
        std::printf("  FAIL %s did not finish in 90 s\n", what);
        std::fflush(stdout);
        std::_Exit(2);
    }
    return done.get();
}

void TestExtraction() {
    std::printf("Package::Extract\n");
    TempDir temp;
    const std::vector<FixtureFile> files = StandardFiles();
    const fs::path pkg = temp.path() / "game.pkg";
    BuildPackage(pkg, files);

    uint64_t total_bytes = 0;
    for (const FixtureFile& file : files) total_bytes += file.data.size();

    for (const bool pipelined : {true, false}) {
        const std::string mode = pipelined ? "pipelined" : "sequential";
        dcp::Package package;
        const dcp::PackageResult loaded = OpenPackage(package, pkg);
        Check(loaded.ok(), "the package opens and loads (" + loaded.detail + ")");
        if (!loaded.ok()) continue;
        Check(package.total_bytes() == total_bytes && package.file_count() == files.size(), "file count and total");
        Check(package.content_id() == "UP0000-CUSA00000_00-TESTPACKAGE00000", "content id");

        const fs::path out = temp.path() / ("out-" + mode);
        std::vector<std::string> started;
        std::vector<dcp::ExtractStats> finished;
        std::vector<uint64_t> totals;
        uint64_t last_done = 0, final_done = 0, final_total = 0;
        bool monotonic = true;
        dcp::ExtractMonitor monitor;
        dcp::ExtractOptions options;
        options.pipelined = pipelined;
        options.interval_seconds = 0;
        options.monitor = &monitor;
        options.file_done = [&](const dcp::ExtractStats& stats) { finished.push_back(stats); };
        options.interval = [&](const dcp::ExtractStats& stats) { totals.push_back(stats.unpacked_bytes); };
        const dcp::PackageResult result = Bounded(
            [&] {
                return package.Extract(
                    out,
                    [&](uint64_t done, uint64_t total) {
                        monotonic = monotonic && done >= last_done;
                        last_done = final_done = done;
                        final_total = total;
                        return true;
                    },
                    [&](const std::string& path) { started.push_back(path); }, options);
            },
            "Extract");
        Check(result.ok(), mode + " extraction succeeds: " + result.detail);
        std::string why;
        Check(TreeMatches(out, files, why), mode + " output is byte-identical: " + why);
        Check(ReadAll(out / "sce_sys" / "param.sfo") == MakeSfo(), mode + " writes the metadata entries");
        Check(fs::file_size(out / "sce_sys" / "icon0.png") == 300, mode + " writes the icon entry");
        Check(monotonic && final_done == total_bytes && final_total == total_bytes, mode + " progress reaches the total");
        Check(started.size() == files.size() && std::is_sorted(started.begin(), started.end()), mode + " announces every file in order");
        Check(finished.size() == files.size(), mode + " reports every file");
        for (const dcp::ExtractStats& stats : finished) {
            const auto file = std::find_if(files.begin(), files.end(), [&](const FixtureFile& f) { return f.path == stats.path; });
            Check(file != files.end() && stats.unpacked_bytes == file->data.size(), mode + " size of " + stats.path);
            const uint64_t chunks = (stats.unpacked_bytes + dcp::kExtractChunkBytes - 1) / dcp::kExtractChunkBytes;
            Check(stats.write_calls == chunks && stats.seconds >= 0, mode + " one write per chunk of " + stats.path);
            Check(stats.write_syscalls >= stats.write_calls, mode + " syscall count at least chunk count for " + stats.path);
            Check(stats.write_syscall_seconds >= 0 && stats.write_userspace_seconds >= 0 &&
                      stats.write_hash_seconds == 0 && stats.write_memcpy_seconds == 0 &&
                      stats.write_flush_sync_seconds >= 0 && stats.write_queue_wait_seconds >= 0 &&
                      stats.write_progress_seconds >= 0,
                  mode + " split write timings valid for " + stats.path);
            if (stats.path == "eboot.bin") {
                Check(stats.stored_blocks > 0 && stats.deflated_blocks > 0, mode + " eboot.bin has stored and deflated blocks");
                Check(stats.read_calls >= 3, mode + " eboot.bin is read in several chunks");
            }
        }
        Check(!totals.empty() && std::is_sorted(totals.begin(), totals.end()), mode + " interval totals only grow");
        Check(!monitor.running && monitor.pipelined == pipelined && monitor.written == total_bytes,
              mode + " monitor: stopped, mode and bytes written");
        Check(monitor.read.activity == dcp::ExtractMonitor::kDone && monitor.decode.activity == dcp::ExtractMonitor::kDone &&
                  monitor.write.activity == dcp::ExtractMonitor::kDone,
              mode + " monitor: every stage ends done");
        Check(monitor.read.chunks > 0 && monitor.read.chunks == monitor.decode.chunks && monitor.decode.chunks == monitor.write.chunks,
              mode + " monitor: every chunk read is decoded and written");
        Check(monitor.raw_queued == 0 && monitor.ready_queued == 0, mode + " monitor: the queues end empty");

        // The read paths that bypass the pipeline.
        Bytes content;
        Check(package.ReadFile("Image0/data.bin", 1 << 20, content).ok() && content == files[1].data, mode + " ReadFile");
        Check(package.ReadFile("Image0/data.bin", 10, content).code == dcp::PackageResult::kIncomplete, mode + " ReadFile refuses a larger file");
        Check(package.ReadFileRange("eboot.bin", kBlock - 5, 20, content).ok() &&
                  content == Bytes(files[0].data.begin() + kBlock - 5, files[0].data.begin() + kBlock + 15),
              mode + " ReadFileRange across a block boundary");
        Check(package.ReadFileRange("eboot.bin", 3 * 1024 * 1024, 2 * 1024 * 1024, content).ok() &&
                  content == Bytes(files[0].data.begin() + 3 * 1024 * 1024, files[0].data.begin() + 5 * 1024 * 1024),
              mode + " ReadFileRange across chunks");
    }
}

void TestFailures() {
    std::printf("Cancellation and failures\n");
    TempDir temp;
    const std::vector<FixtureFile> files = StandardFiles();
    const fs::path pkg = temp.path() / "game.pkg";
    BuildPackage(pkg, files);

    for (const bool pipelined : {true, false}) {
        const std::string mode = pipelined ? "pipelined" : "sequential";
        dcp::ExtractOptions options;
        options.pipelined = pipelined;
        // Seven reports are made (three chunks of eboot.bin and one for each other file): cancelling at the first, in the
        // middle and at the last; the eighth never comes.
        for (const int cancel_at : {1, 2, 3, 5, 7, 8}) {
            dcp::Package package;
            if (!OpenPackage(package, pkg).ok()) {
                Check(false, "the package opens");
                continue;
            }
            const fs::path out = temp.path() / ("cancel-" + mode + std::to_string(cancel_at));
            int calls = 0;
            const dcp::PackageResult result = Bounded(
                [&] {
                    return package.Extract(out, [&](uint64_t, uint64_t) { return ++calls < cancel_at; }, {}, options);
                },
                "cancelled Extract");
            Check(result.code == dcp::PackageResult::kCancelled || (result.ok() && calls < cancel_at),
                  mode + " cancel at report " + std::to_string(cancel_at) + ": " + result.detail);
            Check(calls <= cancel_at, mode + " stops reporting after the cancellation");
        }

        // The same package extracted again afterwards: no state is left in the reader.
        {
            dcp::Package package;
            OpenPackage(package, pkg);
            const fs::path out = temp.path() / ("after-" + mode);
            const dcp::PackageResult first = package.Extract(out, [](uint64_t, uint64_t) { return false; }, {}, options);
            const dcp::PackageResult second = package.Extract(out, {}, {}, options);
            std::string why;
            Check(first.code == dcp::PackageResult::kCancelled && second.ok() && TreeMatches(out, files, why),
                  mode + " extracts completely after a cancellation: " + why);
        }

        // A block that does not inflate.
        {
            const fs::path bad = temp.path() / "bad.pkg";
            BuildPackage(bad, files, {true});
            dcp::Package package;
            Check(OpenPackage(package, bad).ok(), "the corrupted package still loads");
            const fs::path out = temp.path() / ("corrupt-" + mode);
            const dcp::PackageResult result = Bounded([&] { return package.Extract(out, {}, {}, options); }, "corrupt Extract");
            Check(result.code == dcp::PackageResult::kReadFailed, mode + " reports an unreadable block: " + result.detail);
        }

        // A file where a directory has to be created.
        {
            dcp::Package package;
            OpenPackage(package, pkg);
            const fs::path out = temp.path() / ("blocked-" + mode);
            fs::create_directories(out);
            std::ofstream(out / "Image0") << "in the way";
            const dcp::PackageResult result = Bounded([&] { return package.Extract(out, {}, {}, options); }, "blocked Extract");
            Check(result.code == dcp::PackageResult::kWriteFailed, mode + " reports a write failure: " + result.detail);
        }
    }

    // A writer that stalls is visible from outside: the reader fills every buffer and waits, the writer stays in writing.
    {
        dcp::Package package;
        OpenPackage(package, pkg);
        dcp::ExtractMonitor monitor;
        dcp::ExtractOptions options;
        options.monitor = &monitor;
        bool writer_seen = false, reader_waits = false;
        int calls = 0;
        const dcp::PackageResult result = Bounded(
            [&] {
                return package.Extract(
                    temp.path() / "stalled",
                    [&](uint64_t, uint64_t) {
                        if (++calls == 1) {
                            writer_seen = monitor.write.activity == dcp::ExtractMonitor::kWriting;
                            const auto until = Clock::now() + std::chrono::seconds(10);
                            while (!reader_waits && Clock::now() < until) {
                                reader_waits = monitor.read.activity == dcp::ExtractMonitor::kWaitingForBuffer &&
                                               monitor.raw_queued + monitor.ready_queued == dcp::kExtractSlotsInFlight - 1;
                                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                            }
                        }
                        return true;
                    },
                    {}, options);
            },
            "stalled Extract");
        Check(result.ok(), "the stalled extraction completes: " + result.detail);
        Check(writer_seen, "monitor: a blocked writer reports writing");
        Check(reader_waits, "monitor: the reader waits for a buffer with the others queued");
        Check(std::string(dcp::ExtractActivityName(dcp::ExtractMonitor::kWaitingForBuffer)) == "waiting for a free buffer" &&
                  std::string(dcp::ExtractActivityName(99)) == "unknown",
              "activity names");
    }

    // A package shorter than its header says is refused before any extraction.
    {
        Bytes data = ReadAll(pkg);
        data.resize(data.size() / 2);
        const fs::path cut = temp.path() / "cut.pkg";
        std::ofstream(cut, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
        dcp::Package package;
        Check(package.Open(cut).code == dcp::PackageResult::kIncomplete, "a truncated package is incomplete");
    }
}

void TestWriterAndPkgBenchmark() {
    std::printf("Writer correctness and PKG extraction benchmark\n");
    Rng rng(19);
    const Bytes payload = rng.Random(10000);

    // Partial/short writes and EINTR retries assemble byte-identical output.
    {
        Bytes written;
        const size_t pattern[] = {1, 7, 137, 4096};
        size_t step = 0;
        int eintr_count = 0;
        dcp::WriteChunkStats stats;
        int err = 0;
        const bool ok = dcp::WriteAllWith(
            payload.data(), payload.size(),
            [&](const uint8_t* ptr, size_t rem, int& out_err) -> int64_t {
                if ((step % 3) == 0 && eintr_count < 4) {
                    ++eintr_count;
                    out_err = EINTR;
                    return -1;
                }
                const size_t take = std::min(rem, pattern[step % 4]);
                ++step;
                written.insert(written.end(), ptr, ptr + take);
                return int64_t(take);
            },
            &stats, &err, true);
        Check(ok && written == payload, "WriteAllWith handles short/partial writes and EINTR retries");
        Check(stats.syscalls == step + size_t(eintr_count) && eintr_count == 4, "WriteAllWith counts retries and partial calls");
    }

    // Disk-full (ENOSPC) fails cleanly without retrying.
    {
        int calls = 0, err = 0;
        const bool ok = dcp::WriteAllWith(
            payload.data(), payload.size(),
            [&](const uint8_t*, size_t, int& out_err) -> int64_t {
                ++calls;
                out_err = ENOSPC;
                return -1;
            },
            nullptr, &err, true);
        Check(!ok && err == ENOSPC && calls == 1, "WriteAllWith stops immediately on ENOSPC");
    }

    // Zero-progress write returns failure instead of looping forever.
    {
        int calls = 0, err = 0;
        const bool ok = dcp::WriteAllWith(
            payload.data(), payload.size(),
            [&](const uint8_t*, size_t, int&) -> int64_t {
                ++calls;
                return 0;
            },
            nullptr, &err, true);
        Check(!ok && err == ENOSPC && calls == 1, "WriteAllWith treats zero-byte write as ENOSPC");
    }

    // Windows GetLastError() code 4 must not be mistaken for POSIX EINTR when retry_eintr is false.
    {
        int calls = 0, err = 0;
        const bool ok = dcp::WriteAllWith(
            payload.data(), payload.size(),
            [&](const uint8_t*, size_t, int& out_err) -> int64_t {
                ++calls;
                out_err = EINTR;
                return -1;
            },
            nullptr, &err, false);
        Check(!ok && err == EINTR && calls == 1, "WriteAllWith does not retry when retry_eintr is false");
    }

    // Direct InstallFileWriter round-trip, sync, close and unwritable path failure.
    TempDir temp;
    {
        const fs::path target = temp.path() / "direct.bin";
        dcp::InstallFileWriter writer;
        dcp::WriteChunkStats stats;
        std::string err;
        uint64_t flush_ns = 0, sync_ns = 0, close_ns = 0;
        Check(writer.Open(target, &err), "InstallFileWriter opens target: " + err);
        Check(writer.Write(payload.data(), payload.size(), &stats, &err), "InstallFileWriter writes payload: " + err);
        Check(writer.Flush(&flush_ns, &err), "InstallFileWriter flushes");
        Check(writer.Sync(&sync_ns, &err), "InstallFileWriter syncs: " + err);
        Check(writer.Close(&close_ns, &err), "InstallFileWriter closes: " + err);
        Check(stats.syscalls >= 1 && ReadAll(target) == payload, "InstallFileWriter output matches input");

        const fs::path blocked = target / "child.bin";
        Check(!writer.Open(blocked, &err) && !err.empty(), "InstallFileWriter reports failure on unwritable path");
    }

    // Bounded PKG extraction benchmark compares all 4 modes, verifies identical hashes and cleans up.
    {
        const std::vector<FixtureFile> files = StandardFiles();
        const fs::path pkg = temp.path() / "bench_modes.pkg";
        BuildPackage(pkg, files);
        const fs::path game_dir = temp.path() / "game";
        fs::create_directories(game_dir / "prepared");
        std::ofstream(game_dir / "prepared" / "sentinel.txt") << "keep";

        dcp::android::PkgBenchmarkRequest req;
        req.source = pkg;
        req.name = "bench_modes.pkg";
        req.game_dir = game_dir;
        req.max_bytes = 5ull << 20;
        const dcp::android::PkgBenchmarkResult result =
            Bounded([&] { return dcp::android::RunPkgExtractionBenchmark(req); }, "RunPkgExtractionBenchmark");
        Check(result.ok && !result.cancelled && result.outputs_identical, "PKG benchmark succeeds with identical outputs");
        Check(result.modes.size() == 4, "PKG benchmark runs all 4 modes");
        for (const auto& m : result.modes) {
            Check(m.ok && m.bytes == req.max_bytes && !m.files.empty(), "PKG benchmark mode ok: " + m.label);
        }
        Check(ReadAll(game_dir / "prepared" / "sentinel.txt") == Bytes{'k', 'e', 'e', 'p'},
              "PKG benchmark leaves existing game files untouched");
        bool leftover = false;
        for (const auto& entry : fs::directory_iterator(game_dir)) {
            if (entry.path().filename().string().rfind(".dcp-pkg-bench-", 0) == 0) leftover = true;
        }
        Check(!leftover, "PKG benchmark cleans up its temporary directory");

        // Cancelled benchmark exits cleanly with no leftover directory.
        req.cancelled = [] { return true; };
        const dcp::android::PkgBenchmarkResult cancelled = dcp::android::RunPkgExtractionBenchmark(req);
        Check(cancelled.cancelled && !cancelled.ok, "PKG benchmark supports cancellation");
        leftover = false;
        for (const auto& entry : fs::directory_iterator(game_dir)) {
            if (entry.path().filename().string().rfind(".dcp-pkg-bench-", 0) == 0) leftover = true;
        }
        Check(!leftover, "cancelled PKG benchmark cleans up its temporary directory");
    }
}

// ---- Information: how much the changes are worth on this machine ---------------------------------------------------------

void TestBenchmarks() {
    std::printf("Benchmarks (information only)\n");
    Rng rng(11);
    const Bytes key_bytes = rng.Random(32);
    AesKey data_key, tweak_key;
    data_key.Init(AesMode::kEcb, key_bytes.data());
    tweak_key.Init(AesMode::kEcb, key_bytes.data() + 16);

    const size_t xts_bytes = size_t(64) << 20;
    Bytes cipher = rng.Random(xts_bytes);
    Bytes legacy = cipher, fused = cipher, tweaks;
    auto start = Clock::now();
    LegacyXtsDecrypt(data_key, tweak_key, 0, legacy);
    const double legacy_seconds = SecondsSince(start);
    start = Clock::now();
    for (size_t at = 0; at < xts_bytes; at += size_t(4) << 20) {
        dcp::XtsDecrypt(data_key, tweak_key, at / kSector, fused.data() + at, size_t(4) << 20, tweaks);
    }
    const double fused_seconds = SecondsSince(start);
    Check(legacy == fused, "the benchmarked buffers decrypt identically");
    std::printf("  BENCH xts 64 MiB: earlier algorithm %.3f s (%.0f MiB/s), fused in 4 MiB chunks %.3f s (%.0f MiB/s)\n",
                legacy_seconds, 64 / legacy_seconds, fused_seconds, 64 / fused_seconds);

    const char* size_text = std::getenv("DCP_PKG_BENCH_MIB");
    const size_t mib = size_text ? size_t(std::max(4, std::atoi(size_text))) : 48;
    TempDir temp;
    Bytes mixed = rng.Random(mib << 19);
    Bytes text(mib << 19);
    for (size_t i = 0; i < text.size(); ++i) text[i] = uint8_t("compressible "[i % 13] + (i >> 16));
    mixed.insert(mixed.end(), text.begin(), text.end());
    const std::vector<FixtureFile> files{{"data.cpk", mixed}};
    const fs::path pkg = temp.path() / "bench.pkg";
    BuildPackage(pkg, files);
    for (const dcp::ExtractWriterMode writer_mode : {dcp::ExtractWriterMode::kBufferedStream, dcp::ExtractWriterMode::kDirect}) {
        for (const bool pipelined : {false, true}) {
            dcp::Package package;
            OpenPackage(package, pkg);
            dcp::ExtractOptions options;
            options.pipelined = pipelined;
            options.writer_mode = writer_mode;
            dcp::ExtractStats stats;
            options.file_done = [&](const dcp::ExtractStats& file) { stats = file; };
            const std::string tag = std::string(writer_mode == dcp::ExtractWriterMode::kDirect ? "direct-" : "stream-") +
                                    (pipelined ? "pipelined" : "sequential");
            const fs::path out = temp.path() / tag;
            start = Clock::now();
            const dcp::PackageResult result = package.Extract(out, {}, {}, options);
            const double seconds = SecondsSince(start);
            Check(result.ok() && ReadAll(out / "data.cpk") == mixed, "the benchmarked extraction is byte-identical");
            std::printf("  BENCH extract %zu MiB %-18s: %.3f s (%.0f MiB/s); read %.3f s, decrypt %.3f s, inflate %.3f s, "
                        "write %.3f s (syscall %.3f s / %llu calls, userspace %.3f s, flush/sync %.3f s, queue %.3f s)\n",
                        mib, tag.c_str(), seconds, double(mib) / seconds, stats.read_seconds, stats.decrypt_seconds,
                        stats.inflate_seconds, stats.write_seconds, stats.write_syscall_seconds,
                        static_cast<unsigned long long>(stats.write_syscalls), stats.write_userspace_seconds,
                        stats.write_flush_sync_seconds, stats.write_queue_wait_seconds);
        }
    }
}

} // namespace

int main() {
    TestXts();
    TestExtraction();
    TestFailures();
    TestWriterAndPkgBenchmark();
    TestBenchmarks();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
