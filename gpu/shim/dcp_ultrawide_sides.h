// SPDX-License-Identifier: GPL-2.0-or-later
// The side areas of a target wider than 16:9, which the final presenter blacks out during a True Ultrawide fade, and the
// rows of a taller one that True Aspect Ratio leaves black.

#pragma once

#include <cmath>
#include <cstdint>

namespace DcpUltrawide {

struct Size {
    uint32_t width = 0, height = 0;
    bool operator==(const Size&) const = default;
};

/// [left, right) x [top, bottom); empty when nothing is inside.
struct Rect {
    uint32_t left = 0, top = 0, right = 0, bottom = 0;
    bool Empty() const {
        return right <= left || bottom <= top;
    }
};

/// The parts of a target wider than 16:9 outside its centred 16:9 area; both empty for other shapes.
struct SideAreas {
    Rect left, right;
};

/// The guest's True Ultrawide hooks want the sides of this frame blacked out.
bool SideMaskWanted();

inline SideAreas SidesOf(Size target) {
    const uint32_t centre = uint32_t(std::lround(target.height * 16.0 / 9.0));
    if (target.width <= centre + 1) {
        return {};
    }
    const uint32_t side = (target.width - centre) / 2;
    return {{0, 0, side, target.height}, {target.width - side, 0, target.width, target.height}};
}

/// The rows of the game's picture to show, fractions of its height from the top.
struct Rows {
    float top = 0.0f, bottom = 1.0f;
};

/// What the guest's True Aspect Ratio hooks asked for last.
Rows PresentedRows();

/// The parts of the picture above and below the rows to show; empty when nothing is hidden there.
struct RowAreas {
    Rect above, below;
};

inline RowAreas HiddenRows(Size target, Rows rows) {
    const auto line = [&](float share) {
        const float kept = share > 0.0f ? (share < 1.0f ? share : 1.0f) : 0.0f;
        return uint32_t(std::lround(float(target.height) * kept));
    };
    const uint32_t top = line(rows.top), bottom = line(rows.bottom);
    if (!target.width || bottom <= top) {
        return {};
    }
    return {{0, 0, target.width, top}, {0, bottom, target.width, target.height}};
}

} // namespace DcpUltrawide
