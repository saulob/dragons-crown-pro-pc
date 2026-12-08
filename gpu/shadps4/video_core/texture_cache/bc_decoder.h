// SPDX-FileCopyrightText: Copyright 2026 Dragon's Crown Pro PC Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace VideoCore {

/// True for BC1-BC7 block-compressed Vulkan formats supported by the software fallback decoder.
[[nodiscard]] bool IsBcFormat(vk::Format format) noexcept;

/// Uncompressed Vulkan format preserving channel layout, sRGB, signedness, and HDR precision.
[[nodiscard]] vk::Format UncompressedFallbackFormat(vk::Format bc_format) noexcept;

/// Bytes per compressed 4x4 block (8 for BC1/BC4, 16 for BC2/BC3/BC5/BC6H/BC7, 0 otherwise).
[[nodiscard]] u32 BcBlockBytes(vk::Format bc_format) noexcept;

/// Bytes per uncompressed pixel in UncompressedFallbackFormat(bc_format) (0 if not BC).
[[nodiscard]] u32 UncompressedBytesPerPixel(vk::Format bc_format) noexcept;

/// Raw endpoint fields of a two-subset BC6H block, ordered R(w,x,y,z), G(w,x,y,z), B(w,x,y,z), before the
/// delta transform; false for one-subset and reserved modes.
[[nodiscard]] bool UnpackBc6hTwoSubsetEndpoints(const u8* block, s32 out[12], u32* partition) noexcept;

/// Decompresses a 2D slice of linear BC1-BC7 blocks into tightly packed uncompressed pixels.
/// `src_row_blocks` is the row pitch in 4x4 blocks (0 means tightly packed ceil(width / 4)).
[[nodiscard]] bool DecompressBcImage2D(vk::Format bc_format, const u8* src, size_t src_bytes,
                                       u32 width, u32 height, u32 src_row_blocks, u8* dst,
                                       size_t dst_bytes) noexcept;

} // namespace VideoCore
