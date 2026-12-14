// The Online page's player lists, apart from the lobby link, so that headless tests draw them.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include <trg/launcher.h>

#include "online_view.h"

namespace dcp {

struct FriendActions {
    std::function<void(const std::string& account)> cancel, remove;
};
// Waiting requests, then friends, as rows of the page: no scroll of their own.
void DrawFriendRows(trg::Ui& ui, const std::vector<OnlinePlayer>& outgoing, const std::vector<OnlinePlayer>& friends,
                    const FriendActions& actions);

struct LobbyRowActions {
    std::function<void(const std::string& player)> add, decline;
};
void DrawLobbyRows(trg::Ui& ui, const std::vector<LobbyPlayer>& players, const LobbyRowActions& actions);

struct LobbyHeading {
    std::string title, updated; // updated is empty before the first read
    bool refreshing = false, enabled = false;
};
// The title with its Refresh button and when the list was read; true when the button was pressed.
bool DrawLobbyHeading(trg::Ui& ui, const LobbyHeading& heading);

} // namespace dcp
