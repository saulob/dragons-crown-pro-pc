// The frame counter's panel, shared by the notices so both look the same. Corners are DcpSettings::overlay_corner
// values: 0 top left, 1 top right, 2 bottom left, 3 bottom right.
#pragma once

namespace DcpOverlayBox {

struct Rect {
    float x0, y0, x1, y1;
};

struct Box {
    Rect rect;
    float pad_x, pad_y, rounding;
};

inline constexpr float kBorderThickness = 1.0f;

// A phone is read at arm's length: Android draws the port's overlays larger and keeps panels further from the corners.
// menu_top is the share of the screen height a centred menu leaves free at the top: Android's on-screen controller
// keeps L1, R1, START and MENU there.
struct Sizing {
    float ui_scale, panel_scale, corner_margin, menu_top;
};
inline constexpr Sizing kDesktopSizing{1.0f, 1.0f, 0.0f, 0.0f};
inline constexpr Sizing kAndroidSizing{1.25f, 1.30f / 1.25f, 0.5f, 0.1f};
#ifdef __ANDROID__
inline constexpr Sizing kSizing = kAndroidSizing;
#else
inline constexpr Sizing kSizing = kDesktopSizing;
#endif

struct Insets {
    float left, top, right, bottom;
};

// Insets measured on a view of view_w x view_h, for a display of display_w x display_h.
constexpr Insets ScaleInsets(Insets in, float view_w, float view_h, float display_w, float display_h) {
    if (view_w <= 0.0f || view_h <= 0.0f) {
        return {};
    }
    const float sx = display_w / view_w, sy = display_h / view_h;
    return {in.left * sx, in.top * sy, in.right * sx, in.bottom * sy};
}

// `work` less the insets and `margin` on every side; never inverted.
constexpr Rect Inset(Rect work, Insets in, float margin) {
    Rect r{work.x0 + in.left + margin, work.y0 + in.top + margin, work.x1 - in.right - margin,
           work.y1 - in.bottom - margin};
    if (r.x1 < r.x0) {
        r.x0 = r.x1 = (work.x0 + work.x1) * 0.5f;
    }
    if (r.y1 < r.y0) {
        r.y0 = r.y1 = (work.y0 + work.y1) * 0.5f;
    }
    return r;
}

// `size` is the text size; the panel sits one text size in from the corner of `work`.
constexpr Box Place(int corner, float text_width, float text_height, float size, Rect work) {
    const float pad_x = size * 0.6f, pad_y = size * 0.3f;
    const float width = text_width + pad_x * 2, height = text_height + pad_y * 2;
    const bool right = corner == 1 || corner == 3, bottom = corner >= 2;
    const float x0 = right ? work.x1 - size - width : work.x0 + size;
    const float y0 = bottom ? work.y1 - size - height : work.y0 + size;
    return {{x0, y0, x0 + width, y0 + height}, pad_x, pad_y, size * 0.5f};
}

// A second panel in the same corner as `first`, next to it towards the middle of the screen.
constexpr Box StackAfter(const Box& first, int corner, float text_width, float text_height, float size, Rect work) {
    Box box = Place(corner, text_width, text_height, size, work);
    const float height = box.rect.y1 - box.rect.y0, gap = size * 0.4f;
    box.rect.y0 = corner >= 2 ? first.rect.y0 - gap - height : first.rect.y1 + gap;
    box.rect.y1 = box.rect.y0 + height;
    return box;
}

// A notice takes the top corner the frame counter leaves free.
constexpr int NoticeCorner(int fps_corner) {
    return fps_corner == 0 ? 1 : 0;
}

constexpr bool Overlap(Rect a, Rect b) {
    return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1;
}

} // namespace DcpOverlayBox
