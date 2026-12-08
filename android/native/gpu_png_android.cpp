// SPDX-License-Identifier: GPL-2.0-or-later
// gpu/shim/dcp_png.h on Android: the platform's decoder (API 30) instead of libpng.
#include <android/bitmap.h>
#include <android/imagedecoder.h>

#include <cstdio>
#include <cstring>

#include "dcp_png.h"

namespace DcpPng {

namespace {
constexpr int kMaxSide = 4096; // as the libpng decoder
}

bool DecodeRgba(const unsigned char* data, size_t size, Image& out) {
    out = {};
    if (!data || !size || size > 64u << 20) {
        return false;
    }
    AImageDecoder* decoder = nullptr;
    if (AImageDecoder_createFromBuffer(data, size, &decoder) != ANDROID_IMAGE_DECODER_SUCCESS) {
        return false;
    }
    const AImageDecoderHeaderInfo* info = AImageDecoder_getHeaderInfo(decoder);
    const int width = AImageDecoderHeaderInfo_getWidth(info);
    const int height = AImageDecoderHeaderInfo_getHeight(info);
    bool ok = std::strcmp(AImageDecoderHeaderInfo_getMimeType(info), "image/png") == 0 && width > 0 && height > 0 &&
              width <= kMaxSide && height <= kMaxSide &&
              AImageDecoder_setAndroidBitmapFormat(decoder, ANDROID_BITMAP_FORMAT_RGBA_8888) ==
                  ANDROID_IMAGE_DECODER_SUCCESS &&
              AImageDecoder_setUnpremultipliedRequired(decoder, true) == ANDROID_IMAGE_DECODER_SUCCESS;
    if (ok) {
        const size_t stride = size_t(width) * 4;
        out.width = width;
        out.height = height;
        out.rgba.resize(stride * size_t(height));
        ok = AImageDecoder_decodeImage(decoder, out.rgba.data(), stride, out.rgba.size()) ==
             ANDROID_IMAGE_DECODER_SUCCESS;
    }
    AImageDecoder_delete(decoder);
    if (!ok) {
        out = {};
    }
    return ok;
}

bool LoadRgba(const char* path, Image& out) {
    out = {};
    FILE* file = path ? std::fopen(path, "rb") : nullptr;
    if (!file) {
        return false;
    }
    std::vector<unsigned char> bytes;
    unsigned char chunk[65536];
    size_t n;
    while ((n = std::fread(chunk, 1, sizeof(chunk), file)) > 0 && bytes.size() <= (64u << 20)) {
        bytes.insert(bytes.end(), chunk, chunk + n);
    }
    std::fclose(file);
    return DecodeRgba(bytes.data(), bytes.size(), out);
}

} // namespace DcpPng
