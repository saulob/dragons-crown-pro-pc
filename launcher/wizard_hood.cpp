#include "wizard_hood.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string_view>
#include <png.h>

#include "crypto.h"
#include "game_translation.h"
#include "sprite_render.h"

namespace dcp {
extern const TranslationFile kWizardHoodArt[];

namespace {

constexpr int kTileWidth = 96, kTileHeight = 112;
constexpr int kGutter = 4;
constexpr float kLeft = -1.75f, kRight = 1.45f, kTop = -1.02f, kBottom = 1.82f;
constexpr std::array<float, 4> kProfileBounds{-1.48f, -.35f, 1.18f, 1.62f};
constexpr AtlasRect kProfileTile{2184, 3052, 2344, 3212};
constexpr std::string_view kGameplayFingerprint = "02b30863b96d5872893c5b11a7a4962a80c28456d1f098fa6a2303d3656ff19a";
constexpr AtlasRect kCrown{1324, 3260, 1460, 3448};
constexpr AtlasRect kLining{136, 3788, 216, 3932};
constexpr AtlasRect kRidingFace{732, 3884, 796, 3976};
constexpr AtlasRect kProfileFace{3924, 3756, 4004, 3860};
struct HoodSourceCopy {
    uint16_t source;
    AtlasRect rect;
};

constexpr HoodSourceCopy kLooseHoodCopies[] = {
    {207, {2720, 2700, 2920, 2816}}, // Loose lining, piece 552.
    {259, { 476, 1484,  544, 1656}}, // Rear flap, piece 551.
    { 71, {2560,  444, 2632,  548}}, // Back of the head, piece 3.
    {258, {1396, 1324, 1472, 1416}}, // Head, piece 4.
    {310, {1540, 2820, 1636, 2932}}, // Head, piece 24.
    {487, {2872, 1908, 2968, 2016}}, // Head, piece 28.
    {213, {4064,    4, 4084,   24}}, // Mouth layer, piece 26.
    {382, {1644, 2820, 1740, 2932}}, // Face of the entry to the slide, piece 19.
    {  6, {2976, 1908, 3052, 1996}}, // Face backing beneath the profile tile, piece 2.
};

enum class HoodDrawing { kDefault, kBack, kSlide, kStaffUp, kCrouch, kCrouchEntry, kTurningBack, kStaffDown };

struct HoodCut {
    uint32_t head;
    int x, y;
    float turn;
    float crown_x;
    float crown_y;
    float left;
    float right;
    float brow;
    float chin;
    HoodDrawing drawing = HoodDrawing::kDefault;
    int width = kTileWidth, height = kTileHeight;
};

constexpr HoodCut kCuts[] = {
    { 0, 2184, 3052,  .97f, -.34f, -.73f, -1.31f, 1.24f, -.10f, 1.32f},
    { 3, 2464,  572, -.38f,  .14f, -.64f,  -.76f, 1.36f,  .11f, 1.35f, HoodDrawing::kBack},
    { 4, 1420, 1084,  .90f, -.25f, -.80f, -1.25f, 1.24f, -.12f, 1.40f},
    {13, 1420, 1204,   0.f,  .43f, -.97f,  -.66f, 1.34f,  .05f, 1.17f},
    {14,  372, 1312, -.68f,  .75f, -.64f,  -.44f, 1.87f,  .11f, 1.44f},
    {16,  372, 1432, -.89f,  .64f, -.61f,  -.47f, 1.31f,  .01f, 1.43f},
    {17,  372, 1552,  .61f,  .34f, -.79f,  -.90f, 1.24f,  .36f, 1.28f},
    {19, 2732, 2240,  .30f,  .16f, -.66f,  -.80f, 1.26f,  .29f, 1.27f},
    {20, 3152, 2316,  .07f,  .37f, -.49f,  -.63f, 1.43f,  .29f, 1.30f},
    {22, 3724, 2332,  .98f, -.44f, -.92f, -1.56f, 1.28f, -.12f, 1.60f},
    {23, 2732, 2360,  .47f, -.14f, -.78f, -1.15f, 1.26f, -.16f, 1.32f},
    {24,  892, 2504,  .57f, -.01f, -.65f,  -.87f, 1.20f,  .00f, 1.38f},
    {28,  996, 2504,  .34f,  .21f, -.54f,  -.68f, 1.31f,  .12f, 1.31f, HoodDrawing::kSlide},
    {207, 3724, 2684,   0.f,  .30f, -.56f,  -.47f, 1.22f,  .00f, 1.27f},
};

constexpr HoodCut kStaffUp{4, 2036, 3924, .90f, -.25f, -.80f, -1.25f, 1.24f, -.12f, 1.40f, HoodDrawing::kStaffUp, 128, 160};
constexpr HoodCut kStaffForward = kStaffUp;
constexpr HoodCut kCrouch{24, 1612, 3948, .57f, -.01f, -.65f, -.87f, 1.20f, .00f, 1.38f, HoodDrawing::kCrouch, 128, 144};
constexpr HoodCut kCrouchEntry{24, 1132, 3432, .57f, -.01f, -.65f, -.87f, 1.20f, .00f, 1.38f, HoodDrawing::kCrouchEntry, 112, 160};
constexpr const HoodCut& kBack = kCuts[1];
constexpr HoodCut kTurningBack{3, 3300, 2840, -.38f, .14f, -.64f, -.76f, 1.36f, .11f, 1.35f, HoodDrawing::kTurningBack};
constexpr HoodCut kStaffDown{24, 1816, 3092, .57f, -.01f, -.65f, -.87f, 1.20f, .00f, 1.38f, HoodDrawing::kStaffDown, 204, 120};
constexpr const HoodCut& kSlide = kCuts[12];

AtlasRect TileRect(const HoodCut& cut) {
    if (cut.head == 0) return kProfileTile;
    return {cut.x, cut.y, cut.x + cut.width, cut.y + cut.height};
}

AtlasRect Pad(AtlasRect tile) {
    return {tile.x0 - kGutter, tile.y0 - kGutter, tile.x1 + kGutter, tile.y1 + kGutter};
}

AtlasRect PaddedTile(const HoodCut& cut) { return Pad(TileRect(cut)); }

bool CoveredByRaisedHood(uint32_t piece) {
    if (piece >= 200 && piece < 300) return true;
    // Loose hood flaps used during impact, knockdown, and the end of a run.
    constexpr std::array covered{0u, 12u, 30u, 31u, 500u, 501u, 502u, 506u, 511u, 516u, 517u, 518u,
                                 521u, 522u, 525u, 526u, 530u, 531u, 534u, 537u, 546u, 556u, 557u, 558u, 561u, 562u};
    return std::find(covered.begin(), covered.end(), piece) != covered.end();
}

bool Fingerprint(std::span<const uint8_t> bytes, std::string_view expected) {
    uint8_t digest[32];
    if (!crypto::Sha256(bytes.data(), bytes.size(), digest)) return false;
    constexpr std::string_view hex = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(digest); ++i)
        if (expected[i * 2] != hex[digest[i] >> 4] || expected[i * 2 + 1] != hex[digest[i] & 15]) return false;
    return true;
}

bool Visible(const Mbs& model, const MbsLayer& layer) {
    const MbsColorQuad& color = model.colors[layer.color];
    return layer.texture == 0 && layer.flags == 1 && (color.center.a || std::any_of(color.corners.begin(), color.corners.end(), [](MbsColor c) {
        return c.a != 0;
    }));
}

AtlasRect SourceRect(const MbsQuad& quad) {
    AtlasRect rect{kWizardAtlasSize, kWizardAtlasSize, 0, 0};
    for (const MbsPoint p : quad.corners) {
        rect.x0 = std::min(rect.x0, int(std::floor(p.x * kWizardAtlasSize)));
        rect.y0 = std::min(rect.y0, int(std::floor(p.y * kWizardAtlasSize)));
        rect.x1 = std::max(rect.x1, int(std::ceil(p.x * kWizardAtlasSize)));
        rect.y1 = std::max(rect.y1, int(std::ceil(p.y * kWizardAtlasSize)));
    }
    return rect;
}

bool Overlaps(AtlasRect a, AtlasRect b) {
    return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1;
}

MbsQuad TileQuad(AtlasRect rect) {
    const float l = float(rect.x0) / kWizardAtlasSize, r = float(rect.x1) / kWizardAtlasSize;
    const float t = float(rect.y0) / kWizardAtlasSize, b = float(rect.y1) / kWizardAtlasSize;
    return {{(l + r) / 2, (t + b) / 2}, {{{l, t}, {l, b}, {r, b}, {r, t}}}};
}

MbsPoint Place(const MbsQuad& head, float u, float v) {
    const auto mix = [](MbsPoint a, MbsPoint b, float t) {
        return MbsPoint{std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t)};
    };
    return mix(mix(head.corners[0], head.corners[3], u), mix(head.corners[1], head.corners[2], u), v);
}

std::array<float, 4> HoodBounds(const HoodCut& cut) {
    if (cut.head == 0) return kProfileBounds;
    if (cut.drawing == HoodDrawing::kStaffDown) return {-3.10f, -.88f, 1.53f, 2.17f};
    if (cut.drawing == HoodDrawing::kStaffUp) return {-1.52f, -.18f, 1.94f, 2.40f};
    if (cut.drawing == HoodDrawing::kCrouch) return {-1.65f, -.84f, 1.18f, 2.20f};
    if (cut.drawing == HoodDrawing::kCrouchEntry) return {-1.30f, -.79f, 1.14f, 2.21f};
    if (cut.drawing != HoodDrawing::kDefault) return {kLeft, kTop, 1.70f, 2.62f};
    // The sideways knockdown face sits ahead of the collar. Let the cloth reach back to it.
    return {kLeft, kTop, cut.head == 14 ? 2.0f : kRight, kBottom};
}

MbsQuad HoodQuad(const MbsQuad& head, const HoodCut& cut) {
    auto [left, top, right, bottom] = HoodBounds(cut);
    if (cut.drawing == HoodDrawing::kBack) {
        top += .13f;
        bottom += .28f;
    }
    if (cut.drawing == HoodDrawing::kTurningBack) {
        top += .26f;
        bottom += .54f;
    }
    const auto place = [&](float u, float v) {
        if (cut.drawing == HoodDrawing::kTurningBack) {
            // Keep the crown close to the head and fan the bottom out over the shoulders.
            const float spread = 1.15f + .75f * std::clamp((v - .20f) / 2.5f, 0.f, 1.f);
            u = .5f + (u - .5f) * spread;
        }
        const MbsPoint point = Place(head, u, v);
        if (&cut != &kStaffForward) return point;
        // Lean the brim forward for a horizontal cast, keeping the face attached to its native anchor.
        constexpr float cosine = .9781476f, sine = .2079117f;
        const float x = point.x - head.center.x, y = point.y - head.center.y;
        return MbsPoint{head.center.x + x * cosine - y * sine, head.center.y + x * sine + y * cosine};
    };
    return {place((left + right) / 2, (top + bottom) / 2),
            {place(left, top), place(left, bottom), place(right, bottom), place(right, top)}};
}

MbsQuad HairHead(const MbsQuad& hair, uint32_t piece, bool turning) {
    float l = .12f, t = .04f, r = .88f, b = .66f;
    if (piece == 236) { l = .34f; t = -.10f; r = 1.00f; b = .51f; }
    if (piece == 238) b = .57f;
    if (piece == 240) { l = .07f; r = .85f; b = .79f; }
    if (piece == 274) { l = -.20f; t = -.65f; r = .47f; b = .24f; }
    if (turning) { l = .39f; t = .04f; r = .87f; b = .68f; }
    return {Place(hair, (l + r) / 2, (t + b) / 2),
            {Place(hair, l, t), Place(hair, l, b), Place(hair, r, b), Place(hair, r, t)}};
}

uint32_t AfterBackCollar(const Mbs& model, const MbsKey& key, uint32_t anchor) {
    uint32_t after = anchor;
    for (uint32_t i = anchor + 1; i < key.first_layer + key.layer_count; ++i) {
        const auto& layer = model.layers[i];
        if (layer.texture == 0 && layer.id >= 503 && layer.id <= 509) after = i;
    }
    return after;
}

bool ClearTileBorders(const Mbs& model) {
    for (const MbsLayer& layer : model.layers) {
        if (layer.texture != 0) continue;
        const AtlasRect source = SourceRect(model.sources[layer.source]);
        for (const HoodCut& cut : kCuts) {
            if (Overlaps(PaddedTile(cut), source)) return false;
        }
        if (Overlaps(PaddedTile(kStaffUp), source) || Overlaps(PaddedTile(kCrouch), source) ||
            Overlaps(PaddedTile(kCrouchEntry), source) || Overlaps(PaddedTile(kTurningBack), source) ||
            Overlaps(PaddedTile(kStaffDown), source)) return false;
        for (const HoodSourceCopy& copy : kLooseHoodCopies) {
            if (Overlaps(Pad(copy.rect), source)) return false;
        }
    }
    return true;
}

WizardHoodTile MakeTile(AtlasRect rect) {
    return {rect, std::vector<std::array<uint8_t, 4>>(size_t(rect.x1 - rect.x0) * size_t(rect.y1 - rect.y0))};
}

std::array<uint8_t, 4> Fabric(const WizardHoodTexel& sample, AtlasRect rect, float u, float v) {
    const float fx = std::clamp(u, 0.f, 1.f) * float(rect.x1 - rect.x0 - 1);
    const float fy = std::clamp(v, 0.f, 1.f) * float(rect.y1 - rect.y0 - 1);
    const int x = rect.x0 + int(fx), y = rect.y0 + int(fy);
    const auto a = sample(x, y), b = sample(std::min(x + 1, rect.x1 - 1), y);
    const auto c = sample(x, std::min(y + 1, rect.y1 - 1));
    const auto d = sample(std::min(x + 1, rect.x1 - 1), std::min(y + 1, rect.y1 - 1));
    std::array<uint8_t, 4> pixel{};
    for (size_t i = 0; i < pixel.size(); ++i) {
        const float top = std::lerp(float(a[i]), float(b[i]), fx - float(int(fx)));
        const float bottom = std::lerp(float(c[i]), float(d[i]), fx - float(int(fx)));
        pixel[i] = uint8_t(std::lround(std::lerp(top, bottom, fy - float(int(fy)))));
    }
    return pixel;
}

float Smooth(float low, float high, float value) {
    const float t = std::clamp((value - low) / (high - low), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

using HoodPixels = std::vector<std::array<uint8_t, 4>>;

const std::array<std::optional<HoodPixels>, 7>& ReferenceArt() {
    static const auto art = [] {
        constexpr std::array<std::string_view, 7> names{
            "back.png", "slide.png", "staff-up.png", "crouch.png", "crouch-entry.png", "turning-back.png",
            "staff-down.png",
        };
        constexpr std::array cuts{&kBack, &kSlide, &kStaffUp, &kCrouch, &kCrouchEntry, &kTurningBack, &kStaffDown};
        std::array<std::optional<HoodPixels>, names.size()> decoded;
        for (const TranslationFile* file = kWizardHoodArt; file->name; ++file) {
            const auto name = std::find(names.begin(), names.end(), file->name);
            if (name == names.end()) continue;
            const size_t index = size_t(name - names.begin());
            const HoodCut& cut = *cuts[index];
            png_image image{};
            image.version = PNG_IMAGE_VERSION;
            if (png_image_begin_read_from_memory(&image, file->data, file->size) &&
                image.width == uint32_t(cut.width) && image.height == uint32_t(cut.height)) {
                image.format = PNG_FORMAT_RGBA;
                auto& pixels = decoded[index];
                if (!png_image_finish_read(&image, nullptr, pixels.emplace(size_t(cut.width * cut.height)).data(), 0, nullptr))
                    pixels.reset();
            }
            png_image_free(&image);
        }
        return decoded;
    }();
    return art;
}

void PadHoodColors(WizardHoodTile& tile) {
    // The game filters straight-alpha BC7 texels. Give transparent edge texels the
    // adjacent cloth color so filtering cannot pull black into a moving silhouette.
    const int width = tile.rect.x1 - tile.rect.x0, height = tile.rect.y1 - tile.rect.y0;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            auto& pixel = tile.pixels[size_t(y * width + x)];
            if (pixel[3]) continue;
            int nearest = 5;
            for (int dy = -2; dy <= 2; ++dy) {
                for (int dx = -2; dx <= 2; ++dx) {
                    const int distance = dx * dx + dy * dy;
                    const int sx = x + dx, sy = y + dy;
                    if (distance >= nearest || sx < 0 || sx >= width || sy < 0 || sy >= height) continue;
                    const auto& neighbor = tile.pixels[size_t(sy * width + sx)];
                    if (neighbor[3] < 96) continue;
                    std::copy_n(neighbor.begin(), 3, pixel.begin());
                    nearest = distance;
                }
            }
        }
    }
}

struct HoodFaceWindow {
    float center_x, center_y, radius_x, radius_y;
    float left, top, width, height;
    float source_left, source_top, source_width, source_height;
};

std::optional<HoodFaceWindow> ReferenceFaceWindow(HoodDrawing drawing) {
    // Positions on the earlier reference sheet, before tightening the atlas crops.
    switch (drawing) {
    case HoodDrawing::kStaffUp: return HoodFaceWindow{64.2f, 51.f, 9.1f, 13.7f, 56.f, 40.f, 16.f, 23.f, .21f, .15f, .77f, .80f};
    case HoodDrawing::kCrouch: return HoodFaceWindow{58.5f, 49.8f, 9.3f, 13.7f, 50.f, 37.f, 17.f, 24.f, .20f, .10f, .79f, .88f};
    case HoodDrawing::kCrouchEntry: return HoodFaceWindow{60.2f, 50.5f, 9.3f, 12.f, 51.f, 39.f, 18.f, 22.f, .16f, .12f, .83f, .85f};
    case HoodDrawing::kStaffDown: return HoodFaceWindow{78.f, 51.f, 10.4f, 17.4f, 67.f, 34.f, 20.f, 32.f, 0.f, 0.f, 1.f, 1.f};
    default: return std::nullopt;
    }
}

void CompositeHoodFace(std::array<uint8_t, 4>& pixel, const HoodFaceWindow& window, float x, float y,
                       AtlasRect face, const WizardHoodTexel& sample, const std::array<uint8_t, 4>& lining,
                       bool face_in_front) {
    if ((pixel[3] == 255 && !face_in_front) || face.x1 <= face.x0) return;
    const float dx = (x - window.center_x) / window.radius_x, dy = (y - window.center_y) / window.radius_y;
    const float opening = 1.f - Smooth(.88f, 1.12f, dx * dx + dy * dy);
    if (opening <= 0.f) return;
    const float u = window.source_left + (x - window.left) * window.source_width / window.width;
    const float v = window.source_top + (y - window.top) * window.source_height / window.height;
    const auto native = Fabric(sample, face, u, v);
    const float face_alpha = float(native[3]) / 255.f;
    // Follow the slanted lower edge of the brim in the downward-cast drawing.
    const float below_brim = Smooth(.0f, 1.4f, y - (40.f - .48f * (x - 77.f)));
    const float front = face_in_front ? opening * below_brim * face_alpha : 0.f;
    const float hood = float(pixel[3]) / 255.f;
    const float foreground = (1.f - front) * hood;
    const float behind = (1.f - front) * (1.f - hood) * opening;
    const float alpha = front + foreground + behind;
    for (size_t c = 0; c < 3; ++c) {
        const float skin = .93f * native[c];
        const float base = std::lerp(float(lining[c]), skin, face_in_front ? 0.f : face_alpha);
        pixel[c] = uint8_t(std::lround((front * skin + foreground * pixel[c] + behind * base) / alpha));
    }
    pixel[3] = uint8_t(std::lround(alpha * 255.f));
}

WizardHoodTile DrawReference(const HoodCut& cut, const Mbs& model, const WizardHoodTexel& sample) {
    const auto& pixels = ReferenceArt()[size_t(cut.drawing) - 1].value();
    WizardHoodTile tile = MakeTile(PaddedTile(cut));

    // The source sheet was painted in Black Sapphire. Retain its paint in that palette and
    // carry over the costume, skin, and hair tint offsets when the corresponding colors change.
    const auto cloth = sample(1398, 3325);
    const auto skin = sample(3964, 3812);
    const auto hair = sample(3093, 78);
    const auto face_layer = std::find_if(model.layers.begin(), model.layers.end(), [&](const MbsLayer& layer) {
        return layer.id == cut.head && Visible(model, layer);
    });
    const AtlasRect cast_face = face_layer != model.layers.end() ? SourceRect(model.sources[face_layer->source]) : AtlasRect{};
    const bool downward = cut.drawing == HoodDrawing::kStaffDown;
    const auto lining = sample(173, 3860);
    const auto window = ReferenceFaceWindow(cut.drawing);
    const auto [left, top, right, bottom] = HoodBounds(cut);
    for (int y = 0; y < cut.height; ++y) {
        for (int x = 0; x < cut.width; ++x) {
            auto pixel = pixels[size_t(y * cut.width + x)];
            if (!window && !pixel[3]) continue;
            const float r = pixel[0], g = pixel[1], b = pixel[2];
            const float face = window ? 0.f : Smooth(12.f, 32.f, r - b) * Smooth(65.f, 120.f, r);
            const float locks = cut.drawing == HoodDrawing::kBack || cut.drawing == HoodDrawing::kTurningBack ? 0.f :
                                Smooth(88.f, 147.f, std::min({r, g, b})) * (1.f - face);
            const float fabric = 1.f - face - locks;
            constexpr std::array base_cloth{71, 66, 83}, base_skin{183, 133, 87}, base_hair{212, 206, 192};
            for (size_t c = 0; c < 3; ++c) {
                const float shift = fabric * (cloth[c] - base_cloth[c]) +
                                    face * (skin[c] - base_skin[c]) + locks * (hair[c] - base_hair[c]);
                pixel[c] = uint8_t(std::clamp(std::lround(pixel[c] + shift), 0l, 255l));
            }
            pixel[3] = uint8_t(std::lround(pixel[3] * (fabric * cloth[3] + face * skin[3] + locks * hair[3]) / 255.f));
            if (window) {
                // Only the downward cast puts the native face in front of the painted locks.
                const float u = std::lerp(left, right, (float(x) + .5f) / cut.width);
                const float v = std::lerp(top, bottom, (float(y) + .5f) / cut.height);
                const float old_x = downward ? (u + 3.45f) * (96.f / 5.05f) : (u + 1.75f) * (96.f / 3.45f);
                const float old_y = downward ? (v + 1.f) * (112.f / 3.40f) : (v + 1.02f) * (112.f / 3.64f);
                CompositeHoodFace(pixel, *window, old_x - .5f, old_y - .5f, cast_face, sample, lining, downward);
            }
            tile.pixels[size_t((y + kGutter) * (cut.width + 2 * kGutter) + x + kGutter)] = pixel;
        }
    }
    if (cut.drawing != HoodDrawing::kSlide && cut.drawing != HoodDrawing::kBack) PadHoodColors(tile);
    return tile;
}

std::array<uint8_t, 4> HoodPixel(const HoodCut& cut, const WizardHoodTexel& sample, AtlasRect face, float x, float y) {
    const float t = (y - cut.crown_y) / (cut.chin - cut.crown_y + .18f);
    if (t <= 0 || t >= 1) return {};
    const bool rising = cut.head == 17;
    const bool teleport = cut.head == 23;
    const float shoulder = rising ? 1.f - .42f * Smooth(.56f, 1.f, t) : .86f + .14f * Smooth(.65f, .92f, t);
    const float full = std::sqrt(Smooth(0.f, .48f, t)) * shoulder;
    const float hem = 1.f - .23f * Smooth(.8f, 1.f, t);
    const float sweep = teleport ? .25f * (1.f - Smooth(.24f, .66f, t)) : 0.f;
    const float left = cut.crown_x - (cut.crown_x - cut.left) * full * hem - sweep;
    const float right = cut.crown_x + (cut.right - cut.crown_x) * std::min(1.f, full * 1.25f) * hem - sweep;
    const float edge = std::min({x - left, right - x, (cut.chin + .18f - y) * .8f});
    if (edge < -.015f) return {};

    const bool profile = std::abs(cut.turn) > .8f;
    const bool reverse = cut.turn < 0;
    const bool closed = cut.head == 3 || cut.head == 13 || cut.head == 207;
    float opening = -1.f;
    if (!closed && profile) {
        const float face_edge = .83f - .46f * Smooth(cut.brow, cut.chin, y);
        opening = std::min(y - cut.brow, (reverse ? 1.f - x : x) - face_edge);
    } else if (!closed) {
        const float vertical = (y - cut.brow) / (cut.chin - cut.brow);
        const bool jump = rising || cut.head == 19 || cut.head == 20;
        const float center = .54f + cut.turn * (rising ? .23f : .09f);
        const float aperture = jump ? .27f : teleport ? .46f : .32f;
        const float width = (aperture + .11f * std::abs(cut.turn)) *
                            (Smooth(0.f, .24f, vertical) * (1.f - .52f * Smooth(.69f, 1.f, vertical)));
        opening = std::min({y - cut.brow, cut.chin - y, width - std::abs(x - center)});
    }
    // Reveal the native face while keeping an opaque lining wherever the face quad has no paint.
    float face_alpha = 0.f;
    if (opening > -.013f && face.x1 > face.x0 && x >= 0.f && x < 1.f && y >= 0.f && y < 1.f) {
        face_alpha = Smooth(.65f, .98f, float(Fabric(sample, face, x, y)[3]) / 255.f);
    }
    const float reveal = face_alpha * Smooth(-.013f, .024f, opening);
    if (reveal >= 1.f) return {};

    const float panel = std::clamp((x - left) / std::max(.06f, right - left), 0.f, 1.f);
    const bool far_panel = !profile && !closed && panel > .64f;
    const float folds = reverse ? 1.f - panel : far_panel ? (1.f - panel) * 1.6f : panel;
    const float u = .36f + .58f * folds;
    const float v = .18f + .69f * t + .055f * (1.f - folds) * std::sin(t * 3.14159f);
    auto pixel = Fabric(sample, kCrown, u, v);
    const auto lining = Fabric(sample, kLining, .46f, .24f + .49f * t);
    const float seam = Smooth(-.105f, -.019f, opening);
    const float outline = 1.f - Smooth(.005f, .050f, edge);
    const float shade = (far_panel ? .88f : 1.f) * (1.f - .22f * Smooth(.70f, 1.f, t));
    for (size_t c = 0; c < 3; ++c) {
        const float cloth = std::lerp(float(pixel[c]) * shade, float(lining[c]), std::max(seam * .72f, outline * .70f));
        pixel[c] = uint8_t(std::clamp(std::lround(cloth), 0l, 255l));
    }
    pixel[3] = uint8_t(std::lround(255.f * Smooth(-.015f, .018f, edge) * (1.f - reveal)));
    return pixel;
}

WizardHoodTile DrawHood(const HoodCut& cut, const Mbs& model, const WizardHoodTexel& sample) {
    const auto head = std::find_if(model.layers.begin(), model.layers.end(), [&](const MbsLayer& layer) {
        return layer.id == cut.head && Visible(model, layer);
    });
    const AtlasRect face = head != model.layers.end() ? SourceRect(model.sources[head->source]) : AtlasRect{};
    WizardHoodTile tile = MakeTile(PaddedTile(cut));
    const auto [left, top, right, bottom] = HoodBounds(cut);
    for (int y = 1; y < kTileHeight - 1; ++y) {
        for (int x = 1; x < kTileWidth - 1; ++x) {
            const float u = std::lerp(left, right, (float(x) + .5f) / kTileWidth);
            const float v = std::lerp(top, bottom, (float(y) + .5f) / kTileHeight);
            tile.pixels[size_t((y + kGutter) * (kTileWidth + 2 * kGutter) + x + kGutter)] = HoodPixel(cut, sample, face, u, v);
        }
    }
    return tile;
}

WizardHoodTile DrawProfile(const HoodCut& cut, const Mbs& game, const FtxSurface& surface, const WizardHoodTexel& sample) {
    constexpr int kStandingIdle = 12, kRidingIdle = 1622;
    const auto layers = [&](size_t key) {
        return std::span(game.layers).subspan(game.keys[key].first_layer, game.keys[key].layer_count);
    };
    const auto face = [&](size_t key, uint32_t id) {
        const auto group = layers(key);
        return *std::find_if(group.begin(), group.end(), [&](const MbsLayer& l) { return l.texture == 0 && l.id == id; });
    };
    const MbsLayer standing_face = face(kStandingIdle, 0);
    const MbsQuad standing = game.destinations[standing_face.destination];
    const MbsQuad riding = game.destinations[face(kRidingIdle, 22).destination];
    const auto angle = [](MbsQuad q) {
        return std::atan2(q.corners[3].y - q.corners[0].y, q.corners[3].x - q.corners[0].x);
    };
    const float twist = (angle(standing) - angle(riding)) * .60f;
    const float c = std::cos(twist) * .95f, s = std::sin(twist) * .95f;
    const auto [left, top, right, bottom] = kProfileBounds;
    const float width = standing.corners[3].x - standing.corners[0].x;
    const float height = standing.corners[1].y - standing.corners[0].y;
    const int size = kProfileTile.x1 - kProfileTile.x0;
    const auto transform = [&](MbsPoint p) {
        const float x = p.x - riding.center.x, y = p.y - riding.center.y;
        const float u = (standing.center.x + x * c - y * s - standing.corners[0].x) / width;
        const float v = (standing.center.y + 2.7f + x * s + y * c - standing.corners[0].y) / height;
        return MbsPoint{(u - left) * float(size) / (right - left), (v - top) * float(size) / (bottom - top)};
    };

    Mbs profile;
    profile.sources = game.sources;
    profile.colors = game.colors;
    // Refit the native riding hood without baking the pale hair layers into the idle sprite.
    constexpr std::array pieces{575u, 574u, 22u, 573u};
    for (MbsLayer layer : layers(kRidingIdle)) {
        if (layer.texture != 0 || std::find(pieces.begin(), pieces.end(), layer.id) == pieces.end()) continue;
        MbsQuad quad = game.destinations[layer.destination];
        const auto fit = [&](MbsPoint point) {
            if (layer.id == 575) point.x = std::lerp(riding.center.x, point.x, .71f);
            return transform(point);
        };
        quad.center = fit(quad.center);
        for (MbsPoint& corner : quad.corners) corner = fit(corner);
        layer.destination = uint16_t(profile.destinations.size());
        profile.destinations.push_back(quad);
        profile.layers.push_back(layer);
    }
    profile.keys.push_back({{}, 0, uint16_t(profile.layers.size())});
    profile.frames.push_back({0, 0, 1});
    profile.tracks.push_back({0, 1});
    profile.animations.push_back({{}, "hood", 0, 1});
    SpriteRequest request;
    request.mbs = &profile;
    request.textures[0] = &surface;
    request.crop = {0.f, 0.f, float(size), float(size)};
    request.shade = [&](uint32_t, uint8_t, int x, int y, auto& texel) { texel = sample(x, y); };
    const SpriteImage drawn = RenderSprite(request);
    request.visible = [&](uint32_t index) { return profile.layers[index].id == 573; };
    const SpriteImage brim = RenderSprite(request);
    WizardHoodTile tile = MakeTile(PaddedTile(cut));
    for (int y = 0; y < drawn.height; ++y) {
        const size_t offset = size_t((y + kGutter) * (size + 2 * kGutter) + kGutter);
        for (int x = 0; x < drawn.width; ++x) {
            const size_t at = size_t(y * drawn.width + x) * 4;
            auto& pixel = tile.pixels[offset + size_t(x)];
            std::copy_n(drawn.rgba.data() + at, 4, pixel.begin());
            // Remove skin showing through the semi-transparent cloth at the brim, while
            // keeping the native face visible in the uncovered part of the opening.
            const float skin = Smooth(10.f, 25.f, float(pixel[0]) - pixel[2]);
            const float cloth = Smooth(.15f, .49f, float(brim.rgba[at + 3]) / 255.f);
            for (size_t c = 0; c < 3; ++c)
                pixel[c] = uint8_t(std::lround(std::lerp(float(pixel[c]), float(brim.rgba[at + c]), skin * cloth)));
        }
    }
    PadHoodColors(tile);
    return tile;
}

WizardHoodTile RidingWithoutHood(const WizardHoodTexel& sample) {
    WizardHoodTile tile = MakeTile(kRidingFace);
    const int width = tile.rect.x1 - tile.rect.x0, height = tile.rect.y1 - tile.rect.y0;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const float u = (float(x) + .5f) / float(width), v = (float(y) + .5f) / float(height);
            tile.pixels[size_t(y * width + x)] = Fabric(sample, kProfileFace, u, v);
        }
    }
    return tile;
}

} // namespace

std::optional<Mbs> WizardHoodDonor(std::span<const uint8_t> bytes) {
    return Fingerprint(bytes, kGameplayFingerprint) ? ParseMbs(bytes) : std::nullopt;
}

std::optional<std::vector<uint8_t>> WizardModelWithHoods(std::span<const uint8_t> bytes, WizardHoodCoverage* coverage,
                                                        std::string* error) {
    const auto fail = [&](const char* message) -> std::optional<std::vector<uint8_t>> {
        if (error) *error = message;
        return std::nullopt;
    };
    if (coverage) *coverage = {};
    constexpr std::string_view select = "0ac29850d1a11568e6c67d5d7402aa048567583623d51cd65a4d3b5c28e0c94c";
    if (!Fingerprint(bytes, kGameplayFingerprint) && !Fingerprint(bytes, select)) return fail("unknown Wizard FMBS fingerprint");
    const auto model = ParseMbs(bytes, error);
    if (!model) return std::nullopt;
    if (!ClearTileBorders(*model)) return fail("Wizard hood tiles overlap the native artwork");
    if (std::any_of(ReferenceArt().begin(), ReferenceArt().end(), [](const auto& pixels) { return !pixels; }))
        return fail("Wizard hood artwork is missing");
    std::vector<const HoodCut*> reference(model->keys.size());
    for (const MbsAnimation& animation : model->animations) {
        const std::string_view name = animation.name;
        const HoodCut* drawing = nullptr;
        if (name == "N_ATTACK_UP" || name == "N_ATTACK_UP_R" || name.starts_with("M_ATTACK_B_")) drawing = &kStaffUp;
        if (name == "N_ATTACK" || name == "N_ATTACK_FULL" || name == "N_ATTACK_FULL_R" || name.starts_with("M_ATTACK_A_"))
            drawing = &kStaffForward;
        if (name == "N_ATTACK_SIT" || name == "N_ATTACK_SIT_R") drawing = &kCrouch;
        if (name == "N_ATTACK_DOWN" || name == "N_ATTACK_DOWN_R") drawing = &kStaffDown;
        if (name.ends_with("TURN_1") || name.ends_with("TURN_2")) drawing = &kTurningBack;
        if (name.ends_with("SLIDING_1") || name.ends_with("SLIDING_2")) drawing = &kSlide;
        if (!drawing) continue;
        for (size_t t = animation.first_track; t < size_t(animation.first_track) + animation.track_count; ++t) {
            const MbsTrack& track = model->tracks[t];
            for (size_t f = track.first_frame; f < size_t(track.first_frame) + track.frame_count; ++f) {
                const size_t key = model->frames[f].key;
                reference[key] = drawing == &kCrouch && (key == 269 || key == 270) ? &kCrouchEntry : drawing;
            }
        }
    }
    std::vector<MbsLayerOverlay> overlays;
    std::vector<std::pair<uint32_t, size_t>> loose_hood_layers;
    WizardHoodCoverage counted;
    for (size_t k = 0; k < model->keys.size(); ++k) {
        const MbsKey& key = model->keys[k];
        const HoodCut* cut = nullptr;
        uint32_t anchor = 0;
        bool native = false;
        bool body = false;
        std::optional<uint32_t> hair;
        for (uint32_t i = key.first_layer; i < key.first_layer + key.layer_count; ++i) {
            const MbsLayer& layer = model->layers[i];
            if (!Visible(*model, layer)) continue;
            native |= layer.id == 573;
            body |= layer.id >= 1000 && layer.id < 1200;
            if (layer.id == 206 || layer.id == 207 || layer.id == 236 || layer.id == 238 || layer.id == 240) hair = i;
            if (layer.id == 274 && !hair) hair = i;
            const auto choice = std::find_if(std::begin(kCuts), std::end(kCuts), [&](const HoodCut& candidate) {
                return candidate.head == (layer.id == 30 ? 0 : layer.id) && candidate.head != 207;
            });
            if (choice == std::end(kCuts)) continue;
            if (cut) return fail("Wizard key has multiple visible head anchors");
            cut = &*choice;
            anchor = i;
        }
        if (!cut && hair && (body || model->layers[*hair].id == 207)) {
            const MbsLayer& layer = model->layers[*hair];
            // The weapon variants can have a separate hair-only track during recovery. The body track already draws a hood.
            if (reference[k] == &kSlide && layer.id == 274) {
                ++counted.empty_keys;
                continue;
            }
            const bool turning = reference[k] == &kTurningBack && layer.id == 207;
            const bool recovering = reference[k] == &kSlide && layer.id == 207;
            const MbsQuad head = HairHead(model->destinations[layer.destination], layer.id, turning || recovering);
            const HoodCut& hair_cut = turning ? kTurningBack : recovering ? kBack : kCuts[std::size(kCuts) - 1];
            const uint32_t after = turning ? AfterBackCollar(*model, key, *hair) : *hair;
            // The rear hood spans turns anchored on skin (tinted) and on hair (white).
            // Use one cloth tint throughout the turn so the texture cannot change brightness between them.
            const uint16_t color = turning ? 0 : UINT16_MAX;
            overlays.push_back({after, kGeneratedWizardHood, TileQuad(TileRect(hair_cut)), HoodQuad(head, hair_cut), *hair, color});
            ++counted.generated_keys;
        } else if (!cut) {
            ++counted.empty_keys;
        } else if (native) {
            ++counted.native_keys;
        } else {
            if (reference[k] && (reference[k]->head == cut->head || (reference[k] == &kSlide && cut->head == 19)))
                cut = reference[k];
            if (model->name == "Wizard00.mbs" && (cut->drawing != HoodDrawing::kDefault || cut->head == 0)) {
                for (uint32_t i = key.first_layer; i < key.first_layer + key.layer_count; ++i) {
                    const MbsLayer& layer = model->layers[i];
                    if (layer.texture != 0) continue;
                    if (cut->head == 0 && layer.source != 6) continue;
                    const auto copy = std::find_if(std::begin(kLooseHoodCopies), std::end(kLooseHoodCopies),
                                                   [&](const HoodSourceCopy& candidate) { return candidate.source == layer.source; });
                    if (copy != std::end(kLooseHoodCopies)) loose_hood_layers.emplace_back(i, size_t(copy - kLooseHoodCopies));
                }
            }
            const MbsLayer& head = model->layers[anchor];
            uint32_t after = cut->drawing == HoodDrawing::kTurningBack ? AfterBackCollar(*model, key, anchor) : anchor;
            if (cut->drawing == HoodDrawing::kSlide) {
                // Put the painted locks in front of the sliding collar, with the glove and staff still above them.
                for (uint32_t i = anchor + 1; i < key.first_layer + key.layer_count; ++i) {
                    const auto& layer = model->layers[i];
                    if (layer.texture == 0 && (layer.id == 566 || layer.id == 567)) after = i;
                }
            }
            const uint16_t color = cut->drawing == HoodDrawing::kTurningBack ? 0 : UINT16_MAX;
            overlays.push_back({after, kGeneratedWizardHood, TileQuad(TileRect(*cut)),
                                HoodQuad(model->destinations[head.destination], *cut), anchor, color});
            ++counted.generated_keys;
        }
    }
    std::optional<std::vector<uint8_t>> with_copies;
    if (!loose_hood_layers.empty()) {
        std::array<MbsSourceCopy, std::size(kLooseHoodCopies)> copies;
        for (size_t i = 0; i < copies.size(); ++i) {
            const auto& copy = kLooseHoodCopies[i];
            const AtlasRect original = SourceRect(model->sources[copy.source]);
            copies[i] = {copy.source, float(copy.rect.x0 - original.x0) / kWizardAtlasSize,
                         float(copy.rect.y0 - original.y0) / kWizardAtlasSize};
        }
        with_copies = WithSourceCopies(bytes, copies, loose_hood_layers, error);
        if (!with_copies) return std::nullopt;
        bytes = *with_copies;
    }
    auto result = WithLayerOverlays(bytes, overlays, error);
    if (result && coverage) *coverage = counted;
    return result;
}

std::vector<WizardHoodTile> DrawWizardHoodTiles(const Mbs& model, HoodStyle style, const WizardHoodTexel& sample,
                                               bool model_has_generated_layers, const Mbs* donor, const FtxSurface* surface) {
    std::vector<WizardHoodTile> tiles;
    if (model_has_generated_layers) {
        const auto add = [&](const HoodCut& cut) {
            if (style != HoodStyle::kUp) tiles.push_back(MakeTile(PaddedTile(cut)));
            else if (cut.head == 0) tiles.push_back(DrawProfile(cut, *donor, *surface, sample));
            else if (cut.drawing != HoodDrawing::kDefault) tiles.push_back(DrawReference(cut, model, sample));
            else tiles.push_back(DrawHood(cut, model, sample));
        };
        if (model.name == "Wizard00_select.mbs") {
            add(kCuts[0]);
        } else {
            for (const HoodCut& cut : kCuts) add(cut);
            add(kStaffUp);
            add(kCrouch);
            add(kCrouchEntry);
            add(kTurningBack);
            add(kStaffDown);
            if (style == HoodStyle::kUp) {
                for (const HoodSourceCopy& copy : kLooseHoodCopies) tiles.push_back(MakeTile(Pad(copy.rect)));
            }
        }
    }
    if (style == HoodStyle::kUp) {
        std::vector<bool> visited(model.sources.size());
        for (const MbsLayer& layer : model.layers) {
            if (layer.texture != 0 || visited[layer.source]) continue;
            visited[layer.source] = true;
            if (CoveredByRaisedHood(layer.id)) {
                tiles.push_back(MakeTile(SourceRect(model.sources[layer.source])));
            }
        }
    }
    if (style == HoodStyle::kHidden) tiles.push_back(RidingWithoutHood(sample));
    return tiles;
}

const std::array<uint8_t, 4>* WizardHoodTexelAt(std::span<const WizardHoodTile> tiles, int x, int y) {
    for (const WizardHoodTile& tile : tiles) {
        if (tile.rect.Contains(x, y)) {
            return &tile.pixels[size_t(y - tile.rect.y0) * size_t(tile.rect.x1 - tile.rect.x0) + size_t(x - tile.rect.x0)];
        }
    }
    return nullptr;
}

bool IsWizardHoodTile(int x, int y) {
    return TileRect(kStaffUp).Contains(x, y) || TileRect(kCrouch).Contains(x, y) || TileRect(kCrouchEntry).Contains(x, y) ||
           TileRect(kTurningBack).Contains(x, y) || TileRect(kStaffDown).Contains(x, y) ||
           std::any_of(std::begin(kCuts), std::end(kCuts), [&](const HoodCut& cut) { return TileRect(cut).Contains(x, y); });
}

bool MatchesWizardHoodAtlas(std::span<const uint8_t> pack, int preset) {
    constexpr std::string_view hashes[] = {
        "426f1dfb99d90d26ff974c7e2a7420d98ae1bcf2708409a2f1d7dbd38f8c97bd",
        "4ab4f3dbf33012a21f4464ef37d1a4e275a1855fe108e18efccdd9d09306c1b5",
        "97f2929392597f6efae75c20dc478917c92a47e24fbfd1b63186ed93f5edfa27",
        "a919b54e7640757f56055ed27a08c859eeff31fc3c654b692f4d6a72531c696f",
        "1283f21d5ae74d2659734f936863b0e0433152c7bac9356f9ad585f790653540",
    };
    return preset >= 0 && size_t(preset) < std::size(hashes) && Fingerprint(pack, hashes[preset]);
}

bool WizardHoodAtlas(std::vector<uint8_t>& pack, const Mbs& native_model, HoodStyle style, bool model_has_generated_layers,
                     std::string* error) {
    const auto layout = FtxLayoutOf(pack, 0, error);
    if (!layout || layout->width != kWizardAtlasSize || layout->height != kWizardAtlasSize) {
        if (error) *error = "unknown Wizard FTX surface layout";
        return false;
    }
    std::optional<FtxSurface> surface;
    if (style != HoodStyle::kOriginal || model_has_generated_layers) surface = ReadFtxSurface(pack, 0, error);
    if ((style != HoodStyle::kOriginal || model_has_generated_layers) && !surface) return false;
    const auto tiles = DrawWizardHoodTiles(native_model, style, [&](int x, int y) { return surface->Texel(x, y); },
                                           model_has_generated_layers, &native_model, surface ? &*surface : nullptr);
    if (model_has_generated_layers && native_model.name == "Wizard00.mbs" && style != HoodStyle::kUp) {
        // Keep the source and its sampling border byte-identical for the Original texture.
        for (const HoodSourceCopy& copy : kLooseHoodCopies) {
            const AtlasRect source = Pad(SourceRect(native_model.sources[copy.source]));
            const AtlasRect dest = Pad(copy.rect);
            for (int y = 0; y < dest.y1 - dest.y0; y += 4) {
                for (int x = 0; x < dest.x1 - dest.x0; x += 4) {
                    const size_t from = FtxBlockOffset(*layout, (source.x0 + x) / 4, (source.y0 + y) / 4);
                    const size_t to = FtxBlockOffset(*layout, (dest.x0 + x) / 4, (dest.y0 + y) / 4);
                    std::memcpy(pack.data() + to, pack.data() + from, 16);
                }
            }
        }
    }
    for (const WizardHoodTile& tile : tiles) {
        const AtlasRect r = tile.rect;
        const auto at = [&](AtlasRect core) { return r.x0 == core.x0 - kGutter && r.y0 == core.y0 - kGutter; };
        const bool skin_seam = at(kProfileTile) || at(TileRect(kStaffUp)) || at(TileRect(kStaffDown)) ||
                               at(TileRect(kCrouch)) || at(TileRect(kCrouchEntry));
        if (r.x0 < 0 || r.y0 < 0 || r.x1 > layout->width || r.y1 > layout->height ||
            r.x0 % 4 || r.y0 % 4 || r.x1 % 4 || r.y1 % 4) {
            if (error) *error = "Wizard sprite does not align to the native BC7 blocks";
            return false;
        }
        for (int y = r.y0; y < r.y1; y += 4) {
            for (int x = r.x0; x < r.x1; x += 4) {
                uint8_t pixels[64];
                for (int row = 0; row < 4; ++row) {
                    const size_t at = size_t(y + row - r.y0) * size_t(r.x1 - r.x0) + size_t(x - r.x0);
                    std::memcpy(pixels + row * 16, tile.pixels.data() + at, 16);
                }
                EncodeBc7Block(pixels, pack.data() + FtxBlockOffset(*layout, x / 4, y / 4), skin_seam);
            }
        }
    }
    return true;
}

} // namespace dcp
