// The Online page's player lists, apart from the lobby link, so that headless tests draw them.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include <trg/launcher.h>

#include "online_view.h"
#include "page_icons.h"

namespace dcp {

// The textures of the project icons beside player names; without one a project draws its own fallback shape.
void SetClientIconSource(std::function<ImTextureID(const FileIconAsset& icon, int pixels)> source);

// The project's icon at the cursor, as tall as the line of text there, and the next item on the same line.
void DrawProjectIcon(trg::Ui& ui, ClientProject project);

struct FriendActions {
    std::function<void(const std::string& account)> cancel, remove;
};
// Waiting requests, then friends, as rows of the page: no scroll of their own.
void DrawFriendRows(trg::Ui& ui, const std::vector<OnlinePlayer>& outgoing, const std::vector<OnlinePlayer>& friends,
                    const FriendActions& actions);

struct LobbyRowActions {
    std::function<void(const std::string& player)> add, decline;
};
// With `filter`, a row of project buttons with their counts comes first and only the chosen project's rows follow.
void DrawLobbyRows(trg::Ui& ui, const std::vector<LobbyPlayer>& players, const LobbyRowActions& actions,
                   LobbyFilter* filter = nullptr);

struct LobbyHeading {
    std::string title, updated; // updated is empty before the first read
    bool refreshing = false, enabled = false;
};
// The title with its Refresh button and when the list was read; true when the button was pressed.
bool DrawLobbyHeading(trg::Ui& ui, const LobbyHeading& heading);

} // namespace dcp
