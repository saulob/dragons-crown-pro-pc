#pragma once

#include <algorithm>
#include <iterator>

#include <trg/launcher.h>

#include "options.h"

namespace dcp {

// The touch layout of the Android launcher: every page behind one of the four buttons of the bottom bar.
inline trg::MobileLayout MobileNavigation() {
    const auto at = [](PageId id) {
        return static_cast<int>(std::find(std::begin(kPageOrder), std::end(kPageOrder), id) - std::begin(kPageOrder));
    };
    trg::MobileLayout layout;
    layout.enabled = true;
    layout.tabs = {
        {"Home", {at(PageId::kHome)}},
        {"Play", {at(PageId::kPlay)}},
        {"Settings", {at(PageId::kDisplay), at(PageId::kGraphics), at(PageId::kGameplay), at(PageId::kControls)}},
        {"More",
         {at(PageId::kSave), at(PageId::kEditor), at(PageId::kOnline), at(PageId::kLeaderboards), at(PageId::kCheats),
          at(PageId::kTrophies), at(PageId::kBugReport), at(PageId::kAbout)},
         true}};
    return layout;
}

} // namespace dcp
