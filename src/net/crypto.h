// Random bytes from the system and SHA-256 / HMAC-SHA-256, for the identity and the peer handshake.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace dcp::net {

using Digest = std::array<uint8_t, 32>;

// False only when the system generator fails.
bool random_bytes(void* out, size_t size);
uint64_t random_u64();

Digest sha256(const void* data, size_t size);

// Incremental SHA-256, for data that is hashed in pieces.
class Sha256Hasher {
public:
    void Update(const void* data, size_t size);
    Digest Finish();

private:
    void Compress();

    uint32_t h_[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t block_[64] = {};
    size_t used_ = 0;
    uint64_t total_ = 0;
};
Digest hmac_sha256(const void* key, size_t key_size, const void* data, size_t size);

} // namespace dcp::net
