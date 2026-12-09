// SPDX-License-Identifier: GPL-2.0-or-later
// AES-XTS over the 0x1000-byte sectors of a package's outer PFS image, on top of crypto.h's AES-ECB.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "crypto.h"

namespace dcp {

constexpr uint64_t kXtsSectorSize = 0x1000;

// Decrypts `length` bytes (whole sectors) in place; the first sector is number `first_sector` (decryptPFS numbers
// them from the start of the image). `tweaks` is scratch for the encrypted sector numbers. The data is processed in
// slices small enough to stay in the CPU cache between the mask passes and the AES call.
inline bool XtsDecrypt(crypto::AesKey& data_key, crypto::AesKey& tweak_key, uint64_t first_sector, uint8_t* data,
                       size_t length, std::vector<uint8_t>& tweaks) {
    constexpr size_t kSliceSectors = 16;
    if (length % kXtsSectorSize != 0) {
        return false;
    }
    if (length == 0) {
        return true;
    }
    const size_t sectors = length / kXtsSectorSize;
    tweaks.assign(sectors * 16, 0);
    for (size_t s = 0; s < sectors; ++s) {
        const uint64_t number = first_sector + s;
        std::memcpy(&tweaks[s * 16], &number, sizeof(number));
    }
    if (!tweak_key.Encrypt(tweaks.data(), tweaks.size())) {
        return false;
    }

    // xtsMult: the tweak times x in GF(2^128), one 16-byte block after the other.
    const auto apply_masks = [&](size_t first, size_t count) {
        for (size_t s = first; s < first + count; ++s) {
            uint64_t low, high;
            std::memcpy(&low, &tweaks[s * 16], 8);
            std::memcpy(&high, &tweaks[s * 16 + 8], 8);
            uint8_t* block = data + s * kXtsSectorSize;
            for (size_t at = 0; at < kXtsSectorSize; at += 16) {
                uint64_t a, b;
                std::memcpy(&a, block + at, 8);
                std::memcpy(&b, block + at + 8, 8);
                a ^= low;
                b ^= high;
                std::memcpy(block + at, &a, 8);
                std::memcpy(block + at + 8, &b, 8);
                const uint64_t carry = high >> 63;
                high = high << 1 | low >> 63;
                low = low << 1 ^ (0x87 & (uint64_t(0) - carry));
            }
        }
    };
    for (size_t s = 0; s < sectors; s += kSliceSectors) {
        const size_t count = sectors - s < kSliceSectors ? sectors - s : kSliceSectors;
        apply_masks(s, count);
        if (!data_key.Decrypt(data + s * kXtsSectorSize, count * kXtsSectorSize)) {
            return false;
        }
        apply_masks(s, count);
    }
    return true;
}

} // namespace dcp
