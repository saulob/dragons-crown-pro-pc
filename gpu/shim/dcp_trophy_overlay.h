// SPDX-License-Identifier: GPL-2.0-or-later
// Trophy notifications in the game: the present thread takes the trophy service's notices, decodes the icon and plays
// the chime outside the overlay's ImGui lock, then draws the card inside the overlay frame. Purely local presentation.

#pragma once

#include <vector>

#include "trophies/trophy_notice.h"

namespace DcpTrophyOverlay {

/// Present thread, every presented frame, without the ImGui lock: takes new notices and advances the animation.
void Poll();
/// Present thread, ImGui lock held, before NewFrame: uploads the active icon and frees retired ones.
void PrepareTextures();
/// Present thread, inside the overlay frame. `avoid`: the overlay's other corner panels.
void Draw(float display_width, float display_height, const std::vector<dcp::trophies::notice::Rect>& avoid);
bool Visible();

/// Any thread: a synthetic notice (0 Bronze .. 3 Platinum, 4 all four in a row). Never touches trophy progress.
/// False when trophy notifications are Off.
bool RequestTest(int which);

} // namespace DcpTrophyOverlay
