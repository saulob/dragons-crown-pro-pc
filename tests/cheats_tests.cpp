// Cheat tests: the shared cheat list, the session layer, the in-game menu model, the rules the game hooks apply and
// the native hook layer. Logic and synthetic code only: no game files, no window.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include <immintrin.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <vector>
#include <sstream>
#include <string>

#include "imgui.h"

#include "cheat_hooks.h"
#include "dcp_cheat_menu.h"
#include "dcp_cheats.h"
#include "dcp_keys.h"
#include "guest_hook.h"
#include "runtime_cheats.h"

namespace fs = std::filesystem;
using namespace dcp::cheats;

namespace {

int FakeHumanSlot(int slot);
int MaskHumanSlot(int slot);
extern int g_human_mask;

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* what, int line) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::printf("FAIL line %d: %s\n", line, what);
    }
}
#define CHECK(condition) Check((condition), #condition, __LINE__)

std::string ReadSource(const char* relative) {
    std::ifstream in(fs::path(DCP_SOURCE_DIR) / relative, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// The F10 list's scrolling with uniform rows, as the overlay lays them out: content space, the view [scroll, scroll+view].
struct ListGeometry {
    int rows;
    float row_height, spacing, view;
    float Body() const { return MenuBodyHeight(size_t(rows), row_height, spacing); }
    float MaxScroll() const { return Body() > view ? Body() - view : 0.0f; }
    float Top(int row) const { return float(row) * (row_height + spacing); }
    float Bottom(int row) const { return Top(row) + row_height; }
    bool Shown(int row, float scroll) const { return Top(row) >= scroll && Bottom(row) <= scroll + view; }
    // One overlay frame: the rows are drawn at the current scroll, then the list says which scroll to keep.
    float Frame(MenuList& list, float scroll) const {
        const int row = list.selected;
        return list.Resolve(scroll, MaxScroll(), Top(row) - scroll, Bottom(row) - scroll, 0.0f, view);
    }
};

void TestMenuListScrolling() {
    const ListGeometry list25{25, 30.0f, 4.0f, 300.0f};
    CHECK(int(kMenuRows.size()) == list25.rows && MenuNeedsScrollbar(list25.Body(), list25.view));
    CHECK(list25.MaxScroll() == 846.0f - 300.0f);

    // Opening shows the first row at the top, wherever the list was left.
    MenuList list;
    list.selected = 17;
    list.Open();
    float scroll = list25.Frame(list, 400.0f);
    CHECK(list.selected == 0 && scroll == 0.0f && !list.reveal);

    // Down walks all 25 rows; the view follows only once the selection reaches its lower edge, and ends at the bottom.
    bool always_shown = true, followed_late = true;
    for (int step = 1; step < list25.rows; ++step) {
        const float before = scroll;
        list.Step(1, list25.rows);
        scroll = list25.Frame(list, scroll);
        always_shown = always_shown && list.selected == step && list25.Shown(step, scroll);
        followed_late = followed_late && (list25.Bottom(step) <= before + list25.view ? scroll == before : scroll > before);
    }
    CHECK(always_shown && followed_late);
    CHECK(list.selected == 24 && scroll == list25.MaxScroll());
    list.Step(1, list25.rows); // no wrap past the last row
    scroll = list25.Frame(list, scroll);
    CHECK(list.selected == 24 && scroll == list25.MaxScroll());

    // Up is the mirror image and ends at the first row with the view at the top.
    always_shown = true;
    for (int step = 23; step >= 0; --step) {
        list.Step(-1, list25.rows);
        scroll = list25.Frame(list, scroll);
        always_shown = always_shown && list.selected == step && list25.Shown(step, scroll);
    }
    CHECK(always_shown && list.selected == 0 && scroll == 0.0f);
    list.Step(-1, list25.rows);
    CHECK(list.selected == 0 && list25.Frame(list, scroll) == 0.0f);

    // The mouse wheel moves the view away from the selection and it stays there, frame after frame.
    scroll = 200.0f;
    bool stayed = true;
    for (int frame = 0; frame < 10; ++frame) {
        scroll = list25.Frame(list, scroll);
        stayed = stayed && scroll == 200.0f;
    }
    CHECK(stayed && list.selected == 0 && !list25.Shown(0, scroll));
    // The next controller or keyboard step moves from the selection and brings it back into view.
    list.Step(1, list25.rows);
    scroll = list25.Frame(list, scroll);
    CHECK(list.selected == 1 && list25.Shown(1, scroll) && scroll == list25.Top(1));

    // The scrollbar: top, middle and bottom positions are kept, the bottom shows the last row, the ends clamp.
    for (const float dragged : {0.0f, list25.MaxScroll() / 2.0f, list25.MaxScroll()}) {
        CHECK(list25.Frame(list, dragged) == dragged && list25.Frame(list, dragged) == dragged);
    }
    CHECK(list25.Shown(0, 0.0f) && list25.Shown(24, list25.MaxScroll()));
    CHECK(list25.Frame(list, -50.0f) == 0.0f && list25.Frame(list, 9999.0f) == list25.MaxScroll());

    // A click selects a visible row after scrolling and does not move the view.
    scroll = 400.0f;
    list.Click(15, list25.rows);
    CHECK(list.selected == 15 && list25.Shown(15, scroll) && list25.Frame(list, scroll) == 400.0f);
    list.Click(99, list25.rows);
    CHECK(list.selected == 24);
    list.Click(-3, list25.rows);
    CHECK(list.selected == 0);

    // Fewer rows or a taller view re-clamp the selection and the scroll.
    list.selected = 24;
    list.Clamp(10);
    CHECK(list.selected == 9);
    const ListGeometry list10{10, 30.0f, 4.0f, 300.0f};
    CHECK(list10.Frame(list, list25.MaxScroll()) == list10.MaxScroll());
    const ListGeometry tall{25, 30.0f, 4.0f, 2000.0f};
    CHECK(tall.MaxScroll() == 0.0f && tall.Frame(list, 300.0f) == 0.0f);
    list.Clamp(0);
    list.Step(1, 0);
    CHECK(list.selected == 0);
    CHECK(MenuClampScroll(5.0f, -1.0f) == 0.0f && MenuClampScroll(-1.0f, 10.0f) == 0.0f && MenuClampScroll(11.0f, 10.0f) == 10.0f);
}

void TestCheatList() {
    CHECK(kCheatCount == 14);
    CHECK(std::size(kCheats) == kCheatCount);
    CHECK(!kCheatDefault);
    struct Expected {
        Cheat cheat;
        const char* label;
        const char* description;
    };
    const Expected expected[] = {
        {Cheat::InfiniteHealth, "Infinite Health", "Freezes local human players' current health"},
        {Cheat::InfiniteAllyHealth, "Infinite Ally Health", "Freezes AI allies' current health"},
        {Cheat::InfiniteMana, "Infinite Mana", "Prevent mana from decreasing when casting spells"},
        {Cheat::InfiniteAllyMana, "Infinite Ally Mana",
         "Prevent AI allies' mana from decreasing when casting spells"},
        {Cheat::InfiniteLives, "Infinite Lives", "Prevent remaining lives from decreasing"},
        {Cheat::InfiniteDurability, "Infinite Durability", "Prevent equipped gear from losing durability"},
        {Cheat::InfiniteAllyDurability, "Infinite Ally Durability",
         "Prevent AI allies' equipped gear from losing durability"},
        {Cheat::InfiniteArrows, "Infinite Arrows", "Prevent the Elf's arrows from decreasing"},
        {Cheat::InfiniteSkillPoints, "Infinite Skill Points", "Prevent skill points from decreasing when spent"},
        {Cheat::InfiniteSkillUses, "Infinite Skill Uses",
         "Prevent equipped skill uses from decreasing when used"},
        {Cheat::InfiniteItems, "Infinite Items", "Prevent consumable items from decreasing when used"},
        {Cheat::InfiniteAllySkillUses, "Infinite Ally Skill Uses",
         "Prevent AI allies' equipped skill uses from decreasing when used"},
        {Cheat::InfiniteAllyItems, "Infinite Ally Items", "Prevent AI allies' consumable items from decreasing when used"},
        {Cheat::InfiniteGold, "Infinite Gold", "Prevent gold from decreasing when spent"},
    };
    for (size_t i = 0; i < kCheatCount; ++i) { // the final order, in the launcher page and in the F10 menu
        CHECK(kCheats[i].cheat == expected[i].cheat);
        CHECK(std::string(kCheats[i].label) == expected[i].label);
        CHECK(std::string(kCheats[i].description) == expected[i].description);
    }
    std::set<std::string> keys, labels;
    for (size_t i = 0; i < kCheatCount; ++i) {
        CHECK(Index(kCheats[i].cheat) == i); // the list is in enum order: rows, bits and states index by it
        CHECK(std::string(kCheats[i].key).rfind("cheat_", 0) == 0);
        keys.insert(kCheats[i].key);
        labels.insert(kCheats[i].label);
    }
    CHECK(keys.size() == kCheatCount && labels.size() == kCheatCount);
    CHECK(std::string(kLauncherPageSubtitle) == "Optional gameplay modifiers");
    CHECK(std::string(kLauncherHelp) ==
          "Press F10 while playing to open the Cheats menu. Changes made there apply only to the current session. Meant "
          "for offline and local play.");
    CHECK(Bit(Cheat::InfiniteHealth) == 1 && Bit(Cheat::InfiniteMana) == 4 && Bit(Cheat::InfiniteGold) == 8192);
    CHECK(std::string(kMovementSpeedKey) == "cheat_movement_speed");
    CHECK(std::string(kLegacyMovementSpeedKey) == "cheat_movement_speed_2x");
    CHECK(std::string(kInfiniteAllyHealthKey) == "cheat_infinite_ally_health");
    CHECK(std::string(kInfiniteAllyManaKey) == "cheat_infinite_ally_mana");
    CHECK(std::string(kInfiniteSkillUsesKey) == "cheat_infinite_skill_uses");
    CHECK(std::string(kInfiniteItemsKey) == "cheat_infinite_items");
    CHECK(std::string(kInfiniteAllySkillUsesKey) == "cheat_infinite_ally_skill_uses");
    CHECK(std::string(kInfiniteAllyItemsKey) == "cheat_infinite_ally_items");
    CHECK(std::string(kInfiniteAllyDurabilityKey) == "cheat_infinite_ally_durability");
    CHECK(EnabledCheatsText(0) == "none");
    CHECK(EnabledCheatsText(Bit(Cheat::InfiniteHealth)) == "Infinite Health");
    CHECK(EnabledCheatsText(Bit(Cheat::InfiniteHealth) | Bit(Cheat::InfiniteGold)) == "Infinite Health, Infinite Gold");
    CHECK(EnabledCheatsText(0xffffffffu) ==
          "Infinite Health, Infinite Ally Health, Infinite Mana, Infinite Ally Mana, Infinite Lives, Infinite "
          "Durability, Infinite Ally Durability, Infinite Arrows, Infinite Skill Points, Infinite Skill Uses, "
          "Infinite Items, Infinite Ally Skill Uses, Infinite Ally Items, Infinite Gold");
}

void TestSessionOverride() {
    SessionCheats session;
    for (const bool saved : {false, true}) {
        for (const CheatInfo& cheat : kCheats) {
            CHECK(session.Effective(cheat.cheat, saved) == saved); // follows the launcher until the menu changes it
        }
    }
    // The launcher's value starts each session; a menu change is an override of it, and toggling back drops it.
    session.Toggle(Cheat::InfiniteHealth, false);
    CHECK(session.Effective(Cheat::InfiniteHealth, false));
    CHECK(!session.Effective(Cheat::InfiniteMana, false));
    session.Toggle(Cheat::InfiniteHealth, false);
    CHECK(!session.Effective(Cheat::InfiniteHealth, false));
    CHECK(session.Effective(Cheat::InfiniteHealth, true)); // back to following the saved value

    session.Toggle(Cheat::InfiniteMana, true);
    CHECK(!session.Effective(Cheat::InfiniteMana, true)); // turned off for the session although saved On
    session.Set(Cheat::InfiniteMana, true, true);
    CHECK(session.Effective(Cheat::InfiniteMana, true));

    // The runtime layer: the saved mask is the start, the menu's toggle never changes it, a new start resets it.
    runtime_cheats_start(Bit(Cheat::InfiniteHealth), 1);
    CHECK(runtime_cheat_enabled(int(Cheat::InfiniteHealth)) == 1);
    CHECK(runtime_cheat_enabled(int(Cheat::InfiniteMana)) == 0);
    runtime_cheat_toggle(int(Cheat::InfiniteHealth));
    runtime_cheat_toggle(int(Cheat::InfiniteMana));
    CHECK(runtime_cheat_enabled(int(Cheat::InfiniteHealth)) == 0);
    CHECK(runtime_cheat_enabled(int(Cheat::InfiniteMana)) == 1);
    CHECK(runtime_cheat_enabled(-1) == 0 && runtime_cheat_enabled(int(kCheatCount)) == 0);
    runtime_cheat_toggle(99); // ignored
    runtime_cheats_start(Bit(Cheat::InfiniteHealth), 1); // the next game start: the saved values win again
    CHECK(runtime_cheat_enabled(int(Cheat::InfiniteHealth)) == 1);
    CHECK(runtime_cheat_enabled(int(Cheat::InfiniteMana)) == 0);
    const std::string overlay = ReadSource("gpu/shim/dcp_overlay.cpp");
    CHECK(overlay.find("runtime_cheat_toggle") != std::string::npos);
    CHECK(ReadSource("gpu/shim/dcp_settings.cpp").find("cheat") == std::string::npos); // the menu cannot save them
}

size_t Count(const std::string& text, const std::string& what) {
    size_t count = 0;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) {
        ++count;
    }
    return count;
}

// Online Play locks every cheat Off for the process: saved values, the menu key, toggles, refills and actions.
void TestOnlineLockout() {
    const int health = int(Cheat::InfiniteHealth), mana = int(Cheat::InfiniteMana);
    const unsigned all = (1u << kCheatCount) - 1;

    // Online Off: the menu opens and the cheats work as before.
    runtime_cheats_set_online(0);
    CHECK(runtime_cheats_online_locked() == 0);
    runtime_cheats_start(Bit(Cheat::InfiniteHealth) | Bit(Cheat::InfiniteMana), 5, 4);
    CHECK(runtime_cheat_enabled(health) == 1 && runtime_cheat_refills_pending() != 0);
    CHECK(runtime_cheat_experience_multiplier() == 5 && runtime_cheat_movement_speed() == 4);
    runtime_cheat_toggle(int(Cheat::InfiniteGold));
    CHECK(runtime_cheat_enabled(int(Cheat::InfiniteGold)) == 1);
    runtime_cheat_action(int(Action::AddGold));
    CHECK(runtime_cheat_action_pending(int(Action::AddGold)) == 1);
    CHECK(MenuKeyPress(false, false, false, false) == MenuKeyAction::Open);
    CHECK(MenuKeyPress(false, false, true, false) == MenuKeyAction::Close);
    CHECK(MenuKeyPress(false, false, false, true) == MenuKeyAction::None);

    // Online On clears what the session already had, and nothing can turn a cheat on again.
    runtime_cheats_set_online(1);
    CHECK(runtime_cheats_online_locked() == 1);
    for (const CheatInfo& info : kCheats) {
        CHECK(runtime_cheat_enabled(int(info.cheat)) == 0);
    }
    CHECK(runtime_cheat_refills_pending() == 0 && runtime_cheat_take_refill(mana) == 0);
    CHECK(runtime_cheat_action_pending(int(Action::AddGold)) == 0 && runtime_cheat_take_action(int(Action::AddGold)) == 0);
    runtime_cheat_toggle(health);
    runtime_cheat_action(int(Action::AddSkillPoints));
    CHECK(runtime_cheat_enabled(health) == 0 && runtime_cheat_action_pending(int(Action::AddSkillPoints)) == 0);
    CHECK(runtime_cheat_experience_cycle() == kExperienceMultiplierOff && runtime_cheat_movement_cycle() == kMovementSpeedOff);
    CHECK(runtime_cheat_experience_multiplier() == kExperienceMultiplierOff);
    CHECK(runtime_cheat_movement_speed() == kMovementSpeedOff);

    // Saved values (a hand-edited dcp.ini) are ignored at the start.
    runtime_cheats_start(all, 100, 4);
    for (const CheatInfo& info : kCheats) {
        CHECK(runtime_cheat_enabled(int(info.cheat)) == 0);
    }
    CHECK(runtime_cheat_refills_pending() == 0);
    CHECK(runtime_cheat_experience_multiplier() == kExperienceMultiplierOff);
    CHECK(runtime_cheat_movement_speed() == kMovementSpeedOff);

    // F10 shows the hint instead of the menu, once per press: a held key repeats and does nothing.
    CHECK(MenuKeyPress(false, true, false, false) == MenuKeyAction::OnlineHint);
    CHECK(MenuKeyPress(false, true, false, true) == MenuKeyAction::OnlineHint);
    CHECK(MenuKeyPress(true, true, false, false) == MenuKeyAction::None);
    CHECK(MenuKeyPress(true, false, false, false) == MenuKeyAction::None);
    CHECK(MenuKeyPress(true, false, true, false) == MenuKeyAction::None);
    int hints = 0;
    for (const bool repeat : {false, true, true, true, false, true}) {
        hints += MenuKeyPress(repeat, true, false, false) == MenuKeyAction::OnlineHint;
    }
    CHECK(hints == 2);

    // Online Off again: the next start follows the saved values and the menu opens.
    runtime_cheats_set_online(0);
    runtime_cheats_start(Bit(Cheat::InfiniteHealth), 1);
    CHECK(runtime_cheat_enabled(health) == 1);
    CHECK(MenuKeyPress(false, runtime_cheats_online_locked() != 0, false, false) == MenuKeyAction::Open);
    runtime_cheats_start(0, 1);

    // The Cheats menu key is the only cheat hotkey; the overlay opens the menu through MenuKeyPress alone and shows
    // the hint on its existing notice.
    CHECK(DCP_KEY_COUNT - DCP_KEY_FIRST_HOTKEY == 5 && DCP_KEY_HOTKEY_CHARACTER_HIGHLIGHT == DCP_KEY_HOTKEY_CHEATS + 4 && DCP_KEY_HOTKEY_WINDOW_MODE == DCP_KEY_HOTKEY_CHEATS + 1 &&
          DCP_KEY_HOTKEY_COMMS_WHEEL == DCP_KEY_HOTKEY_CHEATS + 2 && DCP_KEY_HOTKEY_EXIT_GAME == DCP_KEY_HOTKEY_CHEATS + 3);
    CHECK(std::string(kOnlineLockoutText) == "Cheats are disabled while Online Play is enabled");
    const std::string overlay = ReadSource("gpu/shim/dcp_overlay.cpp");
    CHECK(Count(overlay, "cheat_open = true;") == 1 && Count(overlay, "OpenCheatMenu()") == 2);
    CHECK(Count(overlay, "PressCheatMenuKey(") == 2 && Count(overlay, "runtime_cheat_toggle(") == 1);
    CHECK(overlay.find("MenuKeyPress(repeat, runtime_cheats_online_locked() != 0, cheat_open, busy)") != std::string::npos);
    CHECK(overlay.find("case dcp::cheats::MenuKeyAction::Open: OpenCheatMenu(); break;") != std::string::npos);
    CHECK(overlay.find("SetNotice(dcp::Tr(dcp::cheats::kOnlineLockoutText))") != std::string::npos);
    CHECK(overlay.find("if (down) {\n                PressCheatMenuKey(event.key.repeat);") != std::string::npos);
    CHECK(Count(overlay, "std::chrono::seconds(2)") == 1); // one notice mechanism

    // The game sets the lock from the effective Online Play setting (dcp.ini with DCP_ONLINE applied) before the
    // saved cheats are read, and then installs no cheat hooks. The skip offers are not part of it.
    const std::string loader = ReadSource("src/loader.c");
    const size_t configure = loader.find("runtime_online_configure(");
    const size_t lock = loader.find("runtime_cheats_set_online(runtime_online_play_enabled());");
    CHECK(configure != std::string::npos && lock != std::string::npos && configure < lock);
    CHECK(lock < loader.find("runtime_cheats_start(dcp_saved_cheats("));
    // The log line comes from the lock first on every build, never from the build's cheat support alone.
    CHECK(lock < loader.find("runtime_cheats_log_state(known_build && game_build.cheats);"));
    CHECK(loader.find("Cheats: enabled") == std::string::npos);
    CHECK(loader.find("if (runtime_cheats_hooks_wanted(known_build && game_build.cheats)) {") != std::string::npos);
    CHECK(loader.find("runtime_cheat_hooks_install(image,size,entry,") != std::string::npos);
    CHECK(loader.find("runtime_cheat_hooks_install_located(") != std::string::npos);
    const size_t skip = loader.find("skip_offers_install(");
    CHECK(skip != std::string::npos && loader.find("online_locked", skip) == std::string::npos);
    const std::string online = ReadSource("src/runtime_online.cpp");
    const size_t environment = online.find("net::apply_environment(s.config);");
    CHECK(environment != std::string::npos && environment < online.find("return online::g_settings.config.enabled ? 1 : 0;"));
    CHECK(ReadSource("src/runtime_cheats.cpp").find("Cheats: disabled for Online Play\\n") != std::string::npos);
}

void TestRefillTransitions() {
    const int health = int(Cheat::InfiniteHealth), mana = int(Cheat::InfiniteMana);

    // Infinite Health freezes the current HP: turning it On or Off never queues a refill.
    runtime_cheats_start(0, 1);
    runtime_cheat_toggle(health);
    CHECK(runtime_cheat_take_refill(health) == 0);
    runtime_cheat_toggle(health);
    CHECK(runtime_cheat_take_refill(health) == 0);
    runtime_cheats_start(Bit(Cheat::InfiniteHealth), 1);
    CHECK(runtime_cheat_take_refill(health) == 0);

    // Mana: Off -> On from the menu asks for one refill; nothing else does.
    runtime_cheats_start(0, 1);
    CHECK(runtime_cheat_take_refill(mana) == 0);
    runtime_cheat_toggle(mana);
    CHECK(runtime_cheat_take_refill(mana) == 1);
    CHECK(runtime_cheat_take_refill(mana) == 0); // taken: not again, and never every frame
    runtime_cheat_toggle(mana);                  // On -> Off: no refill, nothing pending
    CHECK(runtime_cheat_take_refill(mana) == 0);
    runtime_cheat_toggle(mana);
    runtime_cheat_toggle(mana); // turned Off again before the game thread took the request: cancelled
    CHECK(runtime_cheat_take_refill(mana) == 0);

    // The launcher's saved On asks once at the start, and a new start asks again.
    runtime_cheats_start(Bit(Cheat::InfiniteMana), 1);
    CHECK(runtime_cheat_take_refill(health) == 0);
    CHECK(runtime_cheat_take_refill(mana) == 1);
    CHECK(runtime_cheat_take_refill(mana) == 0);
    runtime_cheat_toggle(mana); // saved On, the menu turns it Off: nothing
    CHECK(runtime_cheat_take_refill(mana) == 0);
    runtime_cheat_toggle(mana); // and On again: a refill
    CHECK(runtime_cheat_take_refill(mana) == 1);
    runtime_cheats_start(Bit(Cheat::InfiniteMana), 1);
    CHECK(runtime_cheat_take_refill(mana) == 1);

    // Only Mana and Durability fill anything; the other cheats never queue a request.
    runtime_cheats_start(0xff, 1);
    for (const CheatInfo& info : kCheats) {
        CHECK(runtime_cheat_take_refill(int(info.cheat)) == (RefillsOnEnable(info.cheat) ? 1 : 0));
    }
    runtime_cheat_toggle(int(Cheat::InfiniteGold));
    runtime_cheat_toggle(int(Cheat::InfiniteGold));
    CHECK(runtime_cheat_take_refill(int(Cheat::InfiniteGold)) == 0);
    CHECK(runtime_cheat_take_refill(-1) == 0 && runtime_cheat_take_refill(int(kCheatCount)) == 0);

    // The session layer alone: toggling reports the new state.
    SessionCheats session;
    CHECK(session.Toggle(Cheat::InfiniteHealth, false));
    CHECK(!session.Toggle(Cheat::InfiniteHealth, false));
    runtime_cheats_start(0, 1);
}

void TestMenuModel() {
    CHECK(kMenuRows.size() == 25);
    CHECK(kMenuRows.size() == kCheatCount + kActionCount + 4);
    CHECK(std::string(kMenuTitle) == "CHEATS");
    CHECK(std::string(kMenuCloseHint) == "F10 Close");
    CHECK(std::string(kMenuNote) == "Not saved to the launcher");
    const char* const order[] = {"Infinite Health",        "Infinite Ally Health", "Fill Health",
                                 "Fill Ally Health",       "Set Low Health",      "Set Ally Low Health", "Infinite Mana",       "Infinite Ally Mana",  "Infinite Lives",
                                 "Infinite Durability",    "Infinite Ally Durability", "Infinite Arrows",
                                 "Infinite Skill Points",  "Add 100 Skill Points", "Infinite Skill Uses",
                                 "Infinite Items", "Infinite Ally Skill Uses", "Infinite Ally Items", "Infinite Gold",          "Add 1,000 Gold",      "Level Up (+1 Level)",
                                 "Movement Speed",         "Experience Multiplier", "Damage Taken",       "Damage Multiplier"};
    for (size_t i = 0; i < kMenuRows.size(); ++i) {
        CHECK(std::string(kMenuRows[i].label) == order[i]);
    }
    size_t next_cheat = 0;
    for (const MenuRow& row : kMenuRows) {
        if (row.kind == RowKind::Toggle) {
            CHECK(row.cheat == kCheats[next_cheat].cheat);
            CHECK(std::string(row.label) == kCheats[next_cheat].label); // one list: the menu repeats no label
            CHECK(row.verb == nullptr);
            ++next_cheat;
        }
    }
    CHECK(next_cheat == kCheatCount);
    const Action health_actions[] = {Action::FillHealth, Action::FillAllyHealth, Action::SetLowHealth,
                                     Action::SetAllyLowHealth};
    for (size_t i = 0; i < 4; ++i) {
        CHECK(kMenuRows[2 + i].kind == RowKind::Action && kMenuRows[2 + i].action == health_actions[i]);
        CHECK(kMenuRows[2 + i].verb == nullptr); // no value text beside them
    }
    CHECK(kMenuRows[10].kind == RowKind::Toggle && kMenuRows[10].cheat == Cheat::InfiniteAllyDurability);
    CHECK(kMenuRows[12].kind == RowKind::Toggle && kMenuRows[12].cheat == Cheat::InfiniteSkillPoints);
    CHECK(kMenuRows[13].kind == RowKind::Action && kMenuRows[13].action == Action::AddSkillPoints);
    CHECK(std::string(kMenuRows[13].verb) == "Add");
    CHECK(kMenuRows[14].kind == RowKind::Toggle && kMenuRows[14].cheat == Cheat::InfiniteSkillUses);
    CHECK(kMenuRows[15].kind == RowKind::Toggle && kMenuRows[15].cheat == Cheat::InfiniteItems);
    CHECK(kMenuRows[16].kind == RowKind::Toggle && kMenuRows[16].cheat == Cheat::InfiniteAllySkillUses);
    CHECK(kMenuRows[17].kind == RowKind::Toggle && kMenuRows[17].cheat == Cheat::InfiniteAllyItems);
    CHECK(kMenuRows[18].kind == RowKind::Toggle && kMenuRows[18].cheat == Cheat::InfiniteGold);
    CHECK(kMenuRows[19].kind == RowKind::Action && kMenuRows[19].action == Action::AddGold);
    CHECK(std::string(kMenuRows[19].verb) == "Add");
    CHECK(kMenuRows[20].kind == RowKind::Action && kMenuRows[20].action == Action::AddLevel);
    CHECK(std::string(kMenuRows[20].verb) == "Add");
    CHECK(kMenuRows[21].kind == RowKind::MovementSpeed && std::string(kMenuRows[21].label) == "Movement Speed");
    CHECK(kMenuRows[22].kind == RowKind::Experience && std::string(kMenuRows[22].label) == "Experience Multiplier");
    CHECK(kMenuRows[23].kind == RowKind::DamageTaken && std::string(kMenuRows[23].label) == "Damage Taken");
    CHECK(kMenuRows[24].kind == RowKind::DamageMultiplier && std::string(kMenuRows[24].label) == "Damage Multiplier");
    CHECK(std::string(kActions[0].label) == "Add 100 Skill Points" && kSkillPointsPerAdd == 100);
    CHECK(std::string(kActions[1].label) == "Add 1,000 Gold" && kGoldPerAdd == 1000);
    CHECK(std::string(kActions[2].label) == "Level Up (+1 Level)");
    CHECK(std::string(kActions[3].label) == "Fill Health" && std::string(kActions[4].label) == "Fill Ally Health");
    CHECK(std::string(kActions[5].label) == "Set Low Health" && std::string(kActions[6].label) == "Set Ally Low Health");
    for (const CheatInfo& info : kCheats) { // an action is no cheat: nothing saved, nothing in the launcher's list
        CHECK(std::string(info.key).find("add_gold") == std::string::npos);
        CHECK(std::string(info.key).find("add_skill_points") == std::string::npos);
        CHECK(std::string(info.label) != "Add 1,000 Gold");
        CHECK(std::string(info.label) != "Add 100 Skill Points");
    }

    // The menu opens only with F10 and closes with F10, Escape or B; the game's input waits for the release.
    CHECK(!InputReleased(true, 0.2, kReleaseTimeoutSeconds));
    CHECK(InputReleased(false, 0.0, kReleaseTimeoutSeconds));
    CHECK(InputReleased(true, 1.0, kReleaseTimeoutSeconds)); // a button never reported released times out
    CloseGate gate;
    CHECK(!gate.requested() && !gate.Step(false, 0.0)); // not closing: the menu stays
    gate.Request();
    CHECK(gate.requested());
    CHECK(!gate.Step(true, 5.0));  // the closing press is still held
    CHECK(!gate.Step(true, 5.5));
    CHECK(gate.Step(false, 5.6));  // released
    CloseGate stuck;
    stuck.Request();
    CHECK(!stuck.Step(true, 10.0));
    CHECK(stuck.Step(true, 11.0)); // never released: given up after a second

    // The panel follows the display's content scale a step down (0.75x), never under 1.25x, and shrinks to 45% of the
    // screen's width but not below 1x.
    CHECK(kMenuWidthEm >= 21.0f && kMenuWidthEm <= 22.0f);
    CHECK(MenuScale(1.0f, 1920, 18) == kMenuMinScale);
    CHECK(MenuScale(0.5f, 1920, 18) == kMenuMinScale);
    CHECK(MenuScale(1.5f, 1920, 18) == kMenuMinScale);
    CHECK(MenuScale(2.0f, 1920, 18) == 1.5f);
    CHECK(MenuScale(2.25f, 1280, 13.5f) == 2.25f * kMenuScaleStep);
    CHECK(MenuScale(3.0f, 3840, 18) == 2.25f);
    CHECK(MenuScale(5.0f, 3840, 18) == kMenuMaxScale * kMenuScaleStep);
    CHECK(MenuScale(2.25f, 800, 18) == 1.0f); // narrower than the menu's minimum: the 1.0 floor still fits
    CHECK(MenuScale(2.25f, 1000, 18) < 2.25f * kMenuScaleStep && MenuScale(2.25f, 1000, 18) > 1.0f);
    CHECK(MenuScale(2.0f, 200, 18) == 1.0f);
    CHECK(MenuBodyHeight(16, 20.0f, 4.0f) == 16.0f * 20.0f + 15.0f * 4.0f);
    CHECK(MenuBodyHeight(1, 20.0f, 4.0f) == 20.0f);
    CHECK(MenuBodyHeight(0, 20.0f, 4.0f) == 0.0f);
    CHECK(MenuNeedsScrollbar(100.0f, 50.0f));
    CHECK(!MenuNeedsScrollbar(50.0f, 50.0f));
    CHECK(!MenuNeedsScrollbar(51.0f, 50.0f));
    CHECK(MenuNeedsScrollbar(51.5f, 50.0f));

    // Navigation moves the visible part of the list only as far as the selected row needs.
    CHECK(MenuScrollToShowRow(100.0f, 120.0f, 80.0f, 200.0f) == 0.0f);  // already visible
    CHECK(MenuScrollToShowRow(80.0f, 100.0f, 80.0f, 200.0f) == 0.0f);   // first row at the top
    CHECK(MenuScrollToShowRow(180.0f, 200.0f, 80.0f, 200.0f) == 0.0f);  // last row at the bottom
    CHECK(MenuScrollToShowRow(60.0f, 90.0f, 80.0f, 200.0f) == -20.0f);  // above: reveal its top
    CHECK(MenuScrollToShowRow(190.0f, 220.0f, 80.0f, 200.0f) == 20.0f); // below: reveal its bottom
    for (const float dpi : {1.0f, 1.25f, 1.5f, 2.0f}) {
        CHECK(MenuScrollToShowRow(100.0f * dpi, 120.0f * dpi, 80.0f * dpi, 200.0f * dpi) == 0.0f);
        CHECK(MenuScrollToShowRow(60.0f * dpi, 90.0f * dpi, 80.0f * dpi, 200.0f * dpi) == -20.0f * dpi);
        CHECK(MenuScrollToShowRow(190.0f * dpi, 220.0f * dpi, 80.0f * dpi, 200.0f * dpi) == 20.0f * dpi);
    }
    TestMenuListScrolling();
    for (const float display : {2.0f, 2.5f, 3.0f}) { // smaller than the first oversized menu, larger than the tiny one
        CHECK(MenuScale(display, 3840, 18) < display && MenuScale(display, 3840, 18) > 1.0f);
    }
    for (const float display : {1.0f, 1.5f, 2.25f, 3.0f}) {
        for (const float width : {1280.0f, 1920.0f, 2560.0f, 3840.0f}) {
            const float em = 18.0f * width / 1920.0f;
            CHECK(kMenuWidthEm * em * MenuScale(display, width, em) <= kMenuMaxWidthShare * width + 0.01f);
        }
    }

    const std::string overlay = ReadSource("gpu/shim/dcp_overlay.cpp");
    CHECK(overlay.find("MenuScale(") != std::string::npos);
    CHECK(overlay.find("MenuBodyHeight(") != std::string::npos);
    CHECK(overlay.find("MenuNeedsScrollbar(") != std::string::npos);
    CHECK(overlay.find("cheat_list.Resolve(") != std::string::npos);
    CHECK(overlay.find("cheat_list.Step(") != std::string::npos && overlay.find("cheat_list.Click(") != std::string::npos);
    // No ImGui navigation: it would scroll the list from the left stick.
    const size_t menu_begin = overlay.find("void CheatMenu()");
    const size_t menu_end = overlay.find("void OpenCheatMenu()");
    CHECK(menu_begin != std::string::npos && menu_end != std::string::npos);
    const std::string menu = overlay.substr(menu_begin, menu_end - menu_begin);
    const size_t outer_no_nav = menu.find("ImGuiWindowFlags_NoNav;");
    CHECK(outer_no_nav != std::string::npos && menu.find("ImGuiWindowFlags_NoNav;", outer_no_nav + 1) != std::string::npos);
    CHECK(overlay.find("IsItemFocused") == std::string::npos && overlay.find("SetItemDefaultFocus") == std::string::npos);
    CHECK(overlay.find("std::max(-amount, 0.0f)") == std::string::npos); // no stick value inside the dead zone
    CHECK(overlay.find("needs_scrollbar ? ImGuiWindowFlags_AlwaysVerticalScrollbar : ImGuiWindowFlags_NoScrollbar") !=
          std::string::npos);
    const size_t child = overlay.find("BeginChild(\"##cheat_rows\"");
    CHECK(child != std::string::npos); // the rows scroll, header and footer stay
    CHECK(overlay.find("SetWindowFontScale(scale)", child) != std::string::npos); // the rows keep the menu scale
    CHECK(overlay.find("NavFlattened") == std::string::npos);                    // plain child: no beta nav flattening
    CHECK(overlay.find("FpsCounterBox(OverlayText()") != std::string::npos); // below the frame counter, not over it
    CHECK(ReadSource("gpu/shim/window.cpp").find("SetDisplayScale(SDL_GetWindowDisplayScale") != std::string::npos);
    CHECK(overlay.find("Get().menu_key") != std::string::npos);
    CHECK(overlay.find("ImGuiKey_GamepadFaceRight") != std::string::npos); // B closes
    CHECK(overlay.find("ImGuiKey_GamepadLStickUp") != std::string::npos);  // the left stick moves
    CHECK(overlay.find("kAccentRed") != std::string::npos); // the launcher's accent, not a colour of its own
}

// A unit, its owner and a damage-function frame in real memory, which the hook handlers read as the game's.
struct FakeGame {
    alignas(16) uint8_t unit[0x1000] = {};
    alignas(16) uint8_t owner[0x4000] = {};
    alignas(16) uint8_t frame[0x400] = {};

    FakeGame(bool human, int32_t slot) {
        Store<uint64_t>(unit + kUnitOwnerOffset, reinterpret_cast<uint64_t>(owner));
        Store<uint32_t>(owner + kOwnerCategoryOffset, human ? kHumanPlayerCategory : 0);
        Store<int32_t>(unit + kUnitPlayerSlotOffset, slot);
        Store<uint64_t>(frame + 0x100, reinterpret_cast<uint64_t>(unit)); // [rbp-0x200] with rbp = frame + 0x300
        Store<uint64_t>(owner + kOwnerUnitOffset, reinterpret_cast<uint64_t>(unit));
        Store<uint32_t>(owner + kOwnerClassOffset, kElfClass);
        Store<uint8_t>(unit + kUnitClassOffset, kElfClass);
    }
    void SetClass(uint32_t class_index) {
        Store<uint32_t>(owner + kOwnerClassOffset, class_index);
        Store<uint8_t>(unit + kUnitClassOffset, static_cast<uint8_t>(class_index));
    }

    template <typename T>
    static void Store(uint8_t* at, T value) {
        std::memcpy(at, &value, sizeof(value));
    }
    template <typename T>
    static T Load(const uint8_t* at) {
        T value;
        std::memcpy(&value, at, sizeof(value));
        return value;
    }
    uint64_t Unit() const { return reinterpret_cast<uint64_t>(unit); }
    uint64_t Owner() const { return reinterpret_cast<uint64_t>(owner); }

    GuestRegs DamageRegs(int32_t amount) const {
        GuestRegs regs{};
        regs.rbp = reinterpret_cast<uint64_t>(frame) + 0x300;
        regs.r15 = Owner();
        regs.rcx = static_cast<uint32_t>(amount);
        return regs;
    }
};

// Inside the first 64 KiB, which no process maps: a read through it ends the test process.
constexpr uint64_t kUnreadable = 0x10;

struct TestMemory {
    uint64_t U64(uint64_t a) const { uint64_t v; std::memcpy(&v, reinterpret_cast<void*>(a), 8); return v; }
    uint32_t U32(uint64_t a) const { uint32_t v; std::memcpy(&v, reinterpret_cast<void*>(a), 4); return v; }
    int32_t S32(uint64_t a) const { int32_t v; std::memcpy(&v, reinterpret_cast<void*>(a), 4); return v; }
};

void SetCheats(bool health, bool mana) {
    runtime_cheats_start((health ? Bit(Cheat::InfiniteHealth) : 0) | (mana ? Bit(Cheat::InfiniteMana) : 0), 1);
}

void TestRules() {
    // Which unit is Player 1: a human player's, in slot 0. Players 2 to 4 and everything else are not.
    FakeGame player1(true, 0), player2(true, 1), player4(true, 3), enemy(false, 0), npc(false, 4);
    CHECK(ClassifyUnit(TestMemory{}, player1.Unit()) == UnitKind::PlayerOne);
    CHECK(ClassifyUnit(TestMemory{}, player2.Unit()) == UnitKind::OtherPlayer);
    CHECK(ClassifyUnit(TestMemory{}, player4.Unit()) == UnitKind::OtherPlayer);
    CHECK(ClassifyUnit(TestMemory{}, enemy.Unit()) == UnitKind::Other); // slot 0 by default, but not a player
    CHECK(ClassifyUnit(TestMemory{}, npc.Unit()) == UnitKind::Other);
    CHECK(ClassifyUnit(TestMemory{}, 0) == UnitKind::Other);

    // AI allies are player-slot characters the game controls; humans, enemies and invalid actors are not.
    CHECK(IsAiAlly(0x8020009, 1, 5));  // the verified AI ally
    CHECK(IsAiAlly(0x8028009, 1, 5));  // the transient category form
    CHECK(IsAiAlly(0x8020009, 3, 0));  // another valid party slot
    CHECK(!IsAiAlly(0x8020009, 0, 5)); // Player 1's slot is not an ally target
    CHECK(!IsAiAlly(0x8020009, 1, 255)); // class 255 actors are not allies
    CHECK(!IsAiAlly(0x8020009, 4, 5)); // outside the party slots
    CHECK(!IsAiAlly(0x8020008, 1, 5)); // non-player category
    CHECK(!IsAiAlly(0x80a0028, 1, 5)); // another non-player category
    FakeGame orphan(true, 0);
    FakeGame::Store<uint64_t>(orphan.unit + kUnitOwnerOffset, 0);
    CHECK(ClassifyUnit(TestMemory{}, orphan.Unit()) == UnitKind::Other);

    // Infinite Health: a loss or a heal becomes zero for a party member; others and a disabled cheat are unchanged.
    for (const int32_t amount : {1, 40, 99999, -1, -250}) {
        CHECK(FrozenHealthDelta(true, true, amount) == 0);
        CHECK(FrozenHealthDelta(false, true, amount) == amount);
        CHECK(FrozenHealthDelta(true, false, amount) == amount);
    }
    CHECK(Hooks().size() > 0 && kActions[3].verb == nullptr && kActions[6].verb == nullptr);
    CHECK(LowHealth(1000) == 200 && LowHealth(537) == 107 && LowHealth(3) == 1 && LowHealth(1) == 1);
    CHECK(LowHealth(0) == 1 && LowHealth(INT32_MAX) == INT32_MAX / 5);

    // Infinite Mana: the consume flag becomes 0 for Player 1 only; recovery (positive deltas) always goes through.
    CHECK(ProtectedConsumeFlag(true, UnitKind::PlayerOne, 1) == 0);
    CHECK(ProtectedConsumeFlag(false, UnitKind::PlayerOne, 1) == 1);
    CHECK(ProtectedConsumeFlag(true, UnitKind::OtherPlayer, 1) == 1);
    CHECK(ProtectedConsumeFlag(true, UnitKind::Other, 1) == 1);
    CHECK(SuppressesManaDelta(true, UnitKind::PlayerOne, -1));
    CHECK(!SuppressesManaDelta(true, UnitKind::PlayerOne, 0));
    CHECK(!SuppressesManaDelta(true, UnitKind::PlayerOne, 7));
    CHECK(!SuppressesManaDelta(false, UnitKind::PlayerOne, -1));
    CHECK(!SuppressesManaDelta(true, UnitKind::OtherPlayer, -1));
    CHECK(!SuppressesManaDelta(true, UnitKind::Other, -1));
}

void TestHookHandlers() {
    FakeGame player1(true, 0), player2(true, 1), enemy(false, 0);

    // Infinite Health at the damage function.
    SetCheats(false, false);
    GuestRegs regs = player1.DamageRegs(50);
    HealthDamageHook(&regs);
    CHECK(regs.rcx == 50); // off: the game's own behavior
    SetCheats(true, false);
    regs = player1.DamageRegs(50);
    HealthDamageHook(&regs);
    CHECK(regs.rcx == 0);
    regs = player1.DamageRegs(-30);
    HealthDamageHook(&regs);
    CHECK(regs.rcx == 0); // a heal is frozen out too
    regs = player2.DamageRegs(50);
    HealthDamageHook(&regs);
    CHECK(regs.rcx == 50); // an AI ally needs Infinite Ally Health
    regs = enemy.DamageRegs(50);
    HealthDamageHook(&regs);
    CHECK(regs.rcx == 50); // an enemy
    regs = player1.DamageRegs(50);
    regs.r15 = 0x1234; // not this unit's owner: the frame is not what the hook expects
    HealthDamageHook(&regs);
    CHECK(regs.rcx == 50);
    regs = player1.DamageRegs(50);
    FakeGame::Store<uint64_t>(player1.frame + 0x100, 0);
    HealthDamageHook(&regs);
    CHECK(regs.rcx == 50);
    FakeGame::Store<uint64_t>(player1.frame + 0x100, player1.Unit());

    // The menu's toggle takes effect at once and never touches the saved value.
    runtime_cheat_toggle(int(Cheat::InfiniteHealth));
    regs = player1.DamageRegs(50);
    HealthDamageHook(&regs);
    CHECK(regs.rcx == 50);
    runtime_cheat_toggle(int(Cheat::InfiniteHealth));
    regs = player1.DamageRegs(50);
    HealthDamageHook(&regs);
    CHECK(regs.rcx == 0);

    // Infinite Mana at UseMP and AddMP; the health cheat alone changes neither.
    SetCheats(true, false);
    GuestRegs cast{};
    cast.rdi = player1.Unit();
    cast.rcx = 1;
    ManaCostHook(&cast);
    CHECK(cast.rcx == 1);
    GuestRegs drain{};
    drain.rdi = player1.Unit();
    drain.rsi = static_cast<uint32_t>(-1);
    ManaDrainHook(&drain);
    CHECK(drain.skip == 0);

    SetCheats(false, true);
    cast.rcx = 1;
    ManaCostHook(&cast);
    CHECK(cast.rcx == 0); // the cast succeeds and costs nothing
    cast.rdi = player2.Unit();
    cast.rcx = 1;
    ManaCostHook(&cast);
    CHECK(cast.rcx == 1);
    cast.rdi = enemy.Unit();
    cast.rcx = 1;
    ManaCostHook(&cast);
    CHECK(cast.rcx == 1);
    cast.rdi = 0;
    ManaCostHook(&cast);
    CHECK(cast.rcx == 1);
    ManaDrainHook(&drain);
    CHECK(drain.skip == 1); // the sustained drain returns early
    drain.skip = 0;
    drain.rsi = 5;
    ManaDrainHook(&drain);
    CHECK(drain.skip == 0); // recovery
    drain.rdi = player2.Unit();
    drain.rsi = static_cast<uint32_t>(-1);
    ManaDrainHook(&drain);
    CHECK(drain.skip == 0);
    SetCheats(false, false);

    // Infinite Health covers Player 1 and AI allies only: never humans, enemies or an unrelated frame.
    FakeGame ally(true, 1);
    ally.SetClass(kSorceressClass);
    FakeGame human2(true, 1);
    human2.SetClass(kSorceressClass);
    SetCheats(false, false);
    GuestRegs hit = ally.DamageRegs(50);
    HealthDamageHook(&hit);
    CHECK(hit.rcx == 50);
    runtime_cheats_start(Bit(Cheat::InfiniteAllyHealth), 1);
    hit = ally.DamageRegs(50);
    HealthDamageHook(&hit);
    CHECK(hit.rcx == 0);
    hit = player1.DamageRegs(50);
    HealthDamageHook(&hit);
    CHECK(hit.rcx == 50);
    hit = ally.DamageRegs(-30);
    HealthDamageHook(&hit);
    CHECK(hit.rcx == 0);
    hit = enemy.DamageRegs(50);
    HealthDamageHook(&hit);
    CHECK(hit.rcx == 50);
    runtime_cheats_set_slot_human(FakeHumanSlot); // a live local controller takes the slot away from AI
    hit = ally.DamageRegs(50);
    HealthDamageHook(&hit);
    CHECK(hit.rcx == 50);
    hit = human2.DamageRegs(50);
    HealthDamageHook(&hit);
    CHECK(hit.rcx == 50);
    runtime_cheats_set_slot_human(nullptr);

    // Infinite Ally Mana uses the same cast and drain hooks, with the ally filter.
    runtime_cheats_start(Bit(Cheat::InfiniteAllyMana), 1);
    GuestRegs ally_cast{};
    ally_cast.rdi = ally.Unit();
    ally_cast.rcx = 1;
    ManaCostHook(&ally_cast);
    CHECK(ally_cast.rcx == 0);
    ally_cast = {};
    ally_cast.rdi = player1.Unit();
    ally_cast.rcx = 1;
    ManaCostHook(&ally_cast);
    CHECK(ally_cast.rcx == 1);
    ally_cast = {};
    ally_cast.rdi = enemy.Unit();
    ally_cast.rcx = 1;
    ManaCostHook(&ally_cast);
    CHECK(ally_cast.rcx == 1);
    runtime_cheats_set_slot_human(FakeHumanSlot);
    ally_cast = {};
    ally_cast.rdi = human2.Unit();
    ally_cast.rcx = 1;
    ManaCostHook(&ally_cast);
    CHECK(ally_cast.rcx == 1);
    ally_cast = {};
    ally_cast.rdi = ally.Unit();
    ally_cast.rcx = 1;
    ManaCostHook(&ally_cast);
    CHECK(ally_cast.rcx == 1);
    runtime_cheats_set_slot_human(nullptr);
    GuestRegs ally_drain{};
    ally_drain.rdi = ally.Unit();
    ally_drain.rsi = static_cast<uint32_t>(-1);
    ManaDrainHook(&ally_drain);
    CHECK(ally_drain.skip == 1);
    runtime_cheats_set_slot_human(FakeHumanSlot);
    GuestRegs human_drain{};
    human_drain.rdi = human2.Unit();
    human_drain.rsi = static_cast<uint32_t>(-1);
    ManaDrainHook(&human_drain);
    CHECK(human_drain.skip == 0);
    runtime_cheats_set_slot_human(nullptr);
    GuestRegs enemy_drain{};
    enemy_drain.rdi = enemy.Unit();
    enemy_drain.rsi = static_cast<uint32_t>(-1);
    ManaDrainHook(&enemy_drain);
    CHECK(enemy_drain.skip == 0);
    runtime_cheats_start(Bit(Cheat::InfiniteMana) | Bit(Cheat::InfiniteAllyMana), 1);
    ally_cast = {};
    ally_cast.rdi = player1.Unit();
    ally_cast.rcx = 1;
    ManaCostHook(&ally_cast);
    CHECK(ally_cast.rcx == 0);
    ally_cast = {};
    ally_cast.rdi = ally.Unit();
    ally_cast.rcx = 1;
    ManaCostHook(&ally_cast);
    CHECK(ally_cast.rcx == 0);
    SetCheats(false, false);
}

// The hook table against an image made of nothing but the original bytes: checks, installation and refusals.
void TestArrowsAndSkillPoints() {
    // Rules.
    FakeGame elf1(true, 0), elf2(true, 1), enemy(false, 0);
    CHECK(ClassifyOwner(TestMemory{}, elf1.Owner()) == UnitKind::PlayerOne);
    CHECK(ClassifyOwner(TestMemory{}, elf2.Owner()) == UnitKind::OtherPlayer);
    CHECK(ClassifyOwner(TestMemory{}, enemy.Owner()) == UnitKind::Other);
    CHECK(ClassifyOwner(TestMemory{}, 0) == UnitKind::Other);
    FakeGame stale(true, 0);
    FakeGame::Store<uint64_t>(stale.unit + kUnitOwnerOffset, 0x1234); // the unit does not point back: not trusted
    CHECK(ClassifyOwner(TestMemory{}, stale.Owner()) == UnitKind::Other);
    CHECK(IsElf(TestMemory{}, elf1.Owner()));
    elf1.SetClass(4);
    CHECK(!IsElf(TestMemory{}, elf1.Owner()));
    elf1.SetClass(kElfClass);
    CHECK(ProtectedArrowAmount(true, UnitKind::PlayerOne, true, 1) == 0);
    CHECK(ProtectedArrowAmount(false, UnitKind::PlayerOne, true, 1) == 1);
    CHECK(ProtectedArrowAmount(true, UnitKind::PlayerOne, false, 1) == 1);
    CHECK(ProtectedArrowAmount(true, UnitKind::OtherPlayer, true, 1) == 1);
    CHECK(ProtectedArrowAmount(true, UnitKind::PlayerOne, true, -3) == -3); // anything but a shot is untouched
    CHECK(ProtectedSkillPoints(true, true, 30, 20) == 30); // spending
    CHECK(ProtectedSkillPoints(true, true, 30, 45) == 45); // earning
    CHECK(ProtectedSkillPoints(true, true, 30, 30) == 30);
    CHECK(ProtectedSkillPoints(false, true, 30, 20) == 20);
    CHECK(ProtectedSkillPoints(true, false, 30, 20) == 20); // not a local human player

    // Handlers.
    SetCheats(false, false);
    GuestRegs shot{};
    shot.rdi = elf1.Owner();
    shot.rsi = 1;
    ArrowHook(&shot);
    CHECK(shot.rsi == 1);
    runtime_cheats_start(Bit(Cheat::InfiniteArrows), 1);
    ArrowHook(&shot);
    CHECK(shot.rsi == 0 && shot.skip == 0); // the shot still goes out
    shot.rsi = 1;
    shot.rdi = elf2.Owner();
    ArrowHook(&shot);
    CHECK(shot.rsi == 1);
    shot.rdi = enemy.Owner();
    ArrowHook(&shot);
    CHECK(shot.rsi == 1);
    elf1.SetClass(5);
    shot.rdi = elf1.Owner();
    ArrowHook(&shot);
    CHECK(shot.rsi == 1); // not an Elf
    elf1.SetClass(kElfClass);

    uint8_t record[0x40] = {};
    int16_t before = 30;
    std::memcpy(record + 0x24, &before, 2);
    GuestRegs buy{};
    buy.r12 = 0;
    buy.r13 = 0xffffffffffff0000ull | 20; // 20 left after the purchase
    buy.r14 = reinterpret_cast<uint64_t>(record);
    runtime_cheats_start(0, 1);
    SkillPointsHook(&buy);
    CHECK(static_cast<uint16_t>(buy.r13) == 20);
    runtime_cheats_start(Bit(Cheat::InfiniteSkillPoints), 1);
    SkillPointsHook(&buy);
    CHECK(static_cast<uint16_t>(buy.r13) == 30 && (buy.r13 >> 16) == 0xffffffffffffull); // only the word changes
    buy.r13 = 45;
    SkillPointsHook(&buy);
    CHECK(static_cast<uint16_t>(buy.r13) == 45);
    buy.r13 = 20;
    buy.r12 = 1;
    SkillPointsHook(&buy);
    CHECK(static_cast<uint16_t>(buy.r13) == 20); // Player 2 pays
    runtime_cheats_set_slot_human(MaskHumanSlot);
    g_human_mask = 0x3;
    buy.r12 = 1;
    SkillPointsHook(&buy);
    CHECK(static_cast<uint16_t>(buy.r13) == 30); // a human Player 2 keeps their points
    buy.r13 = 20;
    buy.r12 = 2;
    SkillPointsHook(&buy);
    CHECK(static_cast<uint16_t>(buy.r13) == 20); // slot 2 has no human controller
    runtime_cheats_set_slot_human(nullptr);
    buy.r13 = 20;
    buy.r12 = 0;
    buy.r14 = 0;
    SkillPointsHook(&buy); // no record: nothing happens, nothing is read
    CHECK(static_cast<uint16_t>(buy.r13) == 20);
    runtime_cheats_start(0, 1);
}

// The game's fill function (0xe3be0) keeps the mana word at +0xb8 and its float maximum at +0x108.
constexpr uint32_t kFakeManaOffset = 0xb8;
constexpr uint32_t kFakeManaMaxOffset = 0x108;

struct FakeRefill {
    int calls = 0;
    uint64_t unit = 0;
    uint32_t health = 0, mana = 0, only_below_max = 0;
    bool dead = false;
    int32_t fill_hp = 0; // when set, a health fill stores it as the unit's HP
    uint32_t noise_offset = 0; // when set, every call also changes the byte at this unit offset, as a fill's other writes would
    uint32_t noise_hp_delta = 0; // when set, every call also changes the unit's HP by this amount
};
FakeRefill g_refill;
int64_t g_now_ms = 1000;
int64_t FakeNow() {
    return g_now_ms;
}

uint8_t GUEST_HOOK_ABI FakeIsDead(uint64_t) {
    return g_refill.dead ? 1 : 0;
}

void GUEST_HOOK_ABI FakeRefillFunction(uint64_t unit, uint32_t health, uint32_t mana, uint32_t only_below_max) {
    ++g_refill.calls;
    g_refill.unit = unit;
    g_refill.health = health;
    g_refill.mana = mana;
    g_refill.only_below_max = only_below_max;
    if (health != 0 && g_refill.fill_hp > 0) {
        FakeGame::Store<int32_t>(reinterpret_cast<uint8_t*>(unit) + kUnitHpOffset, g_refill.fill_hp);
    }
    if (mana != 0) {
        uint8_t* bytes = reinterpret_cast<uint8_t*>(unit);
        const int32_t maximum = static_cast<int32_t>(FakeGame::Load<float>(bytes + kFakeManaMaxOffset));
        if (only_below_max == 0 || FakeGame::Load<int16_t>(bytes + kFakeManaOffset) < maximum) {
            FakeGame::Store<int16_t>(bytes + kFakeManaOffset, static_cast<int16_t>(maximum > 0 ? maximum : 0));
        }
    }
    uint8_t* bytes = reinterpret_cast<uint8_t*>(unit);
    if (g_refill.noise_offset != 0) {
        ++bytes[g_refill.noise_offset];
    }
    if (g_refill.noise_hp_delta != 0) {
        FakeGame::Store<int32_t>(bytes + kUnitHpOffset,
                                 FakeGame::Load<int32_t>(bytes + kUnitHpOffset) + static_cast<int32_t>(g_refill.noise_hp_delta));
    }
}

GuestFunctions ManaFunctions(bool verified) {
    GuestFunctions functions;
    functions.is_dead = FakeIsDead;
    functions.refill = FakeRefillFunction;
    functions.mana_offset = verified ? kFakeManaOffset : 0;
    return functions;
}

GuestRegs TickRegs(const FakeGame& game) {
    GuestRegs regs{};
    regs.rdi = game.Unit();
    return regs;
}

const GuestHook* FindHook(const char* name) {
    for (const GuestHook& hook : Hooks()) {
        if (std::string(hook.name) == name) {
            return &hook;
        }
    }
    return nullptr;
}

void TestMovement() {
    CHECK(kMovementSpeedOff == 1);
    CHECK(MovementSpeedFromSaved("1") == 1 && MovementSpeedFromSaved("2") == 2);
    CHECK(MovementSpeedFromSaved("4") == 4);
    for (const char* saved : {"", "0", "3", "Off", "2x", "-5"}) {
        CHECK(MovementSpeedFromSaved(saved) == 1);
    }
    CHECK(ListedMovementSpeed(4) == 4 && ListedMovementSpeed(3) == 1);
    CHECK(MovementSpeedFromLegacy("0") == 1 && MovementSpeedFromLegacy("false") == 1);
    CHECK(MovementSpeedFromLegacy("1") == 2 && MovementSpeedFromLegacy("true") == 2);
    CHECK(MovementSpeedFromLegacy("on") == 2 && MovementSpeedFromLegacy("") == 1);
    CHECK(NextMovementSpeed(1) == 2 && NextMovementSpeed(2) == 4 && NextMovementSpeed(4) == 1);
    CHECK(std::string(MovementSpeedLabel(1)) == "Off" && std::string(MovementSpeedLabel(2)) == "2x" &&
          std::string(MovementSpeedLabel(4)) == "4x");

    CHECK(ScaledWalkMultiplier(1, UnitKind::PlayerOne, 1.0f) == 1.0f);
    CHECK(ScaledWalkMultiplier(2, UnitKind::PlayerOne, 1.0f) == 2.0f);
    CHECK(ScaledWalkMultiplier(4, UnitKind::PlayerOne, 1.0f) == 4.0f);
    CHECK(ScaledWalkMultiplier(2, UnitKind::PlayerOne, 1.5f) == 3.0f); // on top of a MOVE_UP buff
    CHECK(ScaledWalkMultiplier(3, UnitKind::PlayerOne, 1.0f) == 1.0f); // not a listed value: Off
    CHECK(ScaledWalkMultiplier(2, UnitKind::OtherPlayer, 1.0f) == 1.0f);
    CHECK(ScaledWalkMultiplier(2, UnitKind::Other, 1.0f) == 1.0f);

    FakeGame player1(true, 0), player2(true, 1), enemy(false, 0);
    const auto walk = [](const FakeGame& game, float multiplier) {
        // The unit sits at [rbp-0x80] and the multiplier at [rbp-0x48] of the walk function's frame.
        alignas(16) static uint8_t frame[0x200];
        std::memset(frame, 0, sizeof(frame));
        const uint64_t unit = game.Unit();
        std::memcpy(frame + 0x1c0 - 0x80, &unit, 8);
        std::memcpy(frame + 0x1c0 - 0x48, &multiplier, 4);
        GuestRegs regs{};
        regs.rbp = reinterpret_cast<uint64_t>(frame) + 0x1c0;
        MovementHook(&regs);
        float after;
        std::memcpy(&after, frame + 0x1c0 - 0x48, 4);
        return after;
    };
    runtime_cheats_start(0, 1, 1);
    CHECK(walk(player1, 1.0f) == 1.0f); // Off: the game's own movement
    runtime_cheats_start(0, 1, 2);
    CHECK(walk(player1, 1.0f) == 2.0f);
    CHECK(walk(player1, 1.5f) == 3.0f);
    CHECK(walk(player1, 1.0f) == 2.0f); // each frame starts from the game's own multiplier: scaled once
    CHECK(walk(player2, 1.0f) == 1.0f); // Players 2 to 4
    CHECK(walk(enemy, 1.0f) == 1.0f);   // enemies, NPC allies and everything that is not a human player

    runtime_cheats_start(0, 1, 4);
    CHECK(walk(player1, 1.0f) == 4.0f);
    CHECK(walk(player1, 1.5f) == 6.0f);
    CHECK(runtime_cheat_movement_cycle() == 1); // 4x -> Off
    CHECK(walk(player1, 1.0f) == 1.0f);
    CHECK(runtime_cheat_movement_cycle() == 2); // Off -> 2x
    CHECK(runtime_cheat_movement_cycle() == 4); // 2x -> 4x
    CHECK(runtime_cheat_movement_cycle() == 1); // 4x -> Off
    CHECK(runtime_cheat_movement_speed() == 1);

    // The menu changes only the session; the launcher's saved value starts the next session.
    runtime_cheats_start(0, 1, 2);
    CHECK(runtime_cheat_movement_cycle() == 4);
    runtime_cheats_start(0, 1, 2);
    CHECK(runtime_cheat_movement_speed() == 2);
    runtime_cheats_start(0, 1, 1);

    CHECK(ReadSource("gpu/shim/dcp_overlay.cpp").find("runtime_cheat_movement_cycle()") != std::string::npos);
    CHECK(ReadSource("launcher/launcher.cpp").find("kMovementSpeedChoices") != std::string::npos);
}

void TestLives() {
    // The respawn computes lp - 1; Player 1 hands it lp + 1 while the cheat is On.
    CHECK(ProtectedLivesInput(true, UnitKind::PlayerOne, 2) == 3);
    CHECK(ProtectedLivesInput(true, UnitKind::PlayerOne, 0) == 1);
    CHECK(ProtectedLivesInput(true, UnitKind::PlayerOne, -1) == 0);
    CHECK(ProtectedLivesInput(false, UnitKind::PlayerOne, 2) == 2);
    CHECK(ProtectedLivesInput(true, UnitKind::OtherPlayer, 2) == 2);
    CHECK(ProtectedLivesInput(true, UnitKind::Other, 2) == 2);

    FakeGame player1(true, 0), player2(true, 1);
    // What the displaced instructions then compute: `dec eax` leaves the old count, and a loss is only blocked for P1.
    const auto respawn = [](const FakeGame& game, int32_t lives) {
        GuestRegs regs{};
        regs.r13 = game.Unit();
        regs.rax = static_cast<uint32_t>(lives);
        LivesHook(&regs);
        return static_cast<int32_t>(regs.rax) - 1; // the dec eax
    };
    SetCheats(false, false);
    CHECK(respawn(player1, 2) == 1 && respawn(player1, 0) == -1);
    runtime_cheats_start(Bit(Cheat::InfiniteLives), 1);
    CHECK(respawn(player1, 2) == 2);
    CHECK(respawn(player1, 0) == 0); // the last life is not lost either: no continue prompt, no game over
    CHECK(respawn(player1, -1) == -1);
    CHECK(respawn(player2, 2) == 1); // Player 2 loses a life
    runtime_cheat_toggle(int(Cheat::InfiniteLives));
    CHECK(respawn(player1, 2) == 1); // Off: lives decrease again at once
    runtime_cheats_start(0, 1);
}

void TestGold() {
    CHECK(ProtectedGold(true, 500, 350) == 500); // spending
    CHECK(ProtectedGold(true, 500, 500) == 500);
    CHECK(ProtectedGold(true, 500, 900) == 900); // earning
    CHECK(ProtectedGold(true, 500, 0) == 500);
    CHECK(ProtectedGold(false, 500, 350) == 350);

    // Every spending path: the store's base and value registers differ, the rule is the same.
    struct Site {
        const char* name;
        uint64_t GuestRegs::*base;
        uint64_t GuestRegs::*value;
    };
    const Site sites[] = {
        {"gold shop", &GuestRegs::r12, &GuestRegs::rcx},      {"gold continue", &GuestRegs::rax, &GuestRegs::rcx},
        {"gold stable", &GuestRegs::r12, &GuestRegs::rax},    {"gold beggar", &GuestRegs::rdx, &GuestRegs::rcx},
        {"gold base", &GuestRegs::r13, &GuestRegs::rcx},      {"gold inn", &GuestRegs::r13, &GuestRegs::rax},
        {"gold inn 2", &GuestRegs::r14, &GuestRegs::rcx},     {"gold list", &GuestRegs::r14, &GuestRegs::rdx},
        {"gold list 2", &GuestRegs::r14, &GuestRegs::rsi},    {"gold equip", &GuestRegs::rdx, &GuestRegs::rax},
    };
    CHECK(std::size(sites) == 10);
    alignas(16) static uint8_t save[kGoldOffset + 64];
    for (const Site& site : sites) {
        const GuestHook* hook = FindHook(site.name);
        CHECK(hook != nullptr);
        if (!hook) {
            continue;
        }
        const auto store = [&](int32_t before, int32_t after) {
            std::memcpy(save + kGoldOffset, &before, 4);
            GuestRegs regs{};
            regs.*site.base = reinterpret_cast<uint64_t>(save);
            regs.*site.value = 0xdead00000000ull | static_cast<uint32_t>(after);
            hook->handler(&regs);
            return static_cast<int32_t>(regs.*site.value);
        };
        SetCheats(false, false);
        CHECK(store(500, 350) == 350); // Off: the purchase goes through
        runtime_cheats_start(Bit(Cheat::InfiniteGold), 1);
        CHECK(store(500, 350) == 500);
        CHECK(store(500, 0) == 500);
        CHECK(store(500, 900) == 900);
        CHECK(store(500, 500) == 500);
        runtime_cheat_toggle(int(Cheat::InfiniteGold)); // the menu turns it Off: spending resumes at once
        CHECK(store(500, 350) == 350);
        runtime_cheats_start(0, 1);
    }
}

struct FakeGold {
    int32_t gold = 0;
    int calls = 0;
    int32_t last_amount = 0;
    uint64_t context = 1;
};
FakeGold g_gold;

uint64_t GUEST_HOOK_ABI FakeGoldContext(uint64_t) {
    return g_gold.context;
}

int32_t GUEST_HOOK_ABI FakeGetGold(uint64_t) {
    return g_gold.gold;
}

// The game's AddGold: it adds the amount and clamps to its own range.
void GUEST_HOOK_ABI FakeAddGold(uint64_t, int32_t amount) {
    ++g_gold.calls;
    g_gold.last_amount = amount;
    int64_t sum = int64_t(g_gold.gold) + amount;
    sum = sum > kGoldMaximum ? kGoldMaximum : (sum < 0 ? 0 : sum);
    g_gold.gold = int32_t(sum);
}

void TestAddGold() {
    CHECK(GoldIncrease(100) == 1000 && GoldIncrease(5000) == 1000 && GoldIncrease(0) == 1000);
    CHECK(GoldIncrease(kGoldMaximum - 1000) == 1000);
    CHECK(GoldIncrease(kGoldMaximum - 999) == 999); // near the maximum: only what fits
    CHECK(GoldIncrease(kGoldMaximum - 1) == 1);
    CHECK(GoldIncrease(kGoldMaximum) == 0);
    CHECK(GoldIncrease(kGoldMaximum + 1) == 0 && GoldIncrease(INT32_MAX) == 0); // never past the maximum, no overflow
    CHECK(GoldIncrease(-5) == 1000 && GoldIncrease(INT32_MIN) == 1000);

    ActionRequests requests;
    CHECK(!requests.Pending(Action::AddGold) && !requests.Take(Action::AddGold));
    requests.Request(Action::AddGold);
    CHECK(requests.Pending(Action::AddGold));
    CHECK(requests.Take(Action::AddGold) && !requests.Take(Action::AddGold)); // one request, one run
    requests.Request(Action::AddGold);
    requests.Request(Action::AddGold);
    CHECK(requests.Take(Action::AddGold) && requests.Take(Action::AddGold) && !requests.Take(Action::AddGold));
    requests.Request(Action::AddGold);
    requests.Clear();
    CHECK(!requests.Pending(Action::AddGold));

    SetGuestFunctions({FakeIsDead, FakeRefillFunction, FakeGoldContext, FakeGetGold, FakeAddGold});
    FakeGame player1(true, 0), player2(true, 1), enemy(false, 0);
    runtime_cheats_start(0, 1);
    const int add = int(Action::AddGold);
    const auto tick = [](const FakeGame& game) {
        GuestRegs regs = TickRegs(game);
        PlayerTickHook(&regs);
    };
    const auto press = [&](int32_t before) {
        g_gold = {};
        g_gold.gold = before;
        runtime_cheat_action(add);
        tick(player1);
        return g_gold.gold;
    };

    CHECK(press(100) == 1100);
    CHECK(press(5000) == 6000);
    CHECK(press(0) == 1000);
    CHECK(press(kGoldMaximum - 500) == kGoldMaximum); // near the maximum: clamped
    CHECK(press(kGoldMaximum) == kGoldMaximum && g_gold.calls == 0); // at the maximum: the game is not asked
    CHECK(press(INT32_MAX) == INT32_MAX && g_gold.calls == 0);
    CHECK(press(kGoldMaximum - 1) == kGoldMaximum);

    // Two presses, two additions: 100 -> 1100 -> 2100.
    g_gold = {};
    g_gold.gold = 100;
    runtime_cheat_action(add);
    tick(player1);
    CHECK(g_gold.gold == 1100);
    runtime_cheat_action(add);
    tick(player1);
    CHECK(g_gold.gold == 2100 && g_gold.calls == 2 && g_gold.last_amount == 1000);

    // One press is one addition however many ticks follow it (a held button files one request, see the menu input test).
    g_gold = {};
    g_gold.gold = 100;
    runtime_cheat_action(add);
    for (int i = 0; i < 120; ++i) {
        tick(player1);
    }
    CHECK(g_gold.gold == 1100 && g_gold.calls == 1);
    CHECK(runtime_cheat_action_pending(add) == 0);

    // Presses made before the game thread ticks are all carried out, one per tick.
    g_gold = {};
    runtime_cheat_action(add);
    runtime_cheat_action(add);
    runtime_cheat_action(add);
    tick(player1);
    CHECK(g_gold.gold == 1000);
    tick(player1);
    tick(player1);
    tick(player1);
    CHECK(g_gold.gold == 3000 && g_gold.calls == 3);

    // Only Player 1's unit runs it; the request waits for it.
    g_gold = {};
    runtime_cheat_action(add);
    tick(player2);
    tick(enemy);
    CHECK(g_gold.calls == 0 && runtime_cheat_action_pending(add) == 1);
    tick(player1);
    CHECK(g_gold.gold == 1000 && runtime_cheat_action_pending(add) == 0);

    // No game object to add to (a null context) or no game functions: nothing runs, the request waits.
    g_gold = {};
    g_gold.context = 0;
    runtime_cheat_action(add);
    tick(player1);
    CHECK(g_gold.calls == 0 && runtime_cheat_action_pending(add) == 1);
    g_gold.context = 1;
    tick(player1);
    CHECK(g_gold.gold == 1000);
    SetGuestFunctions({nullptr, nullptr});
    g_gold = {};
    runtime_cheat_action(add);
    tick(player1);
    CHECK(g_gold.calls == 0 && runtime_cheat_action_pending(add) == 1);
    SetGuestFunctions({FakeIsDead, FakeRefillFunction, FakeGoldContext, FakeGetGold, FakeAddGold});

    // Leaving the menu drops what has not run; starting the game does too; invalid actions are ignored.
    runtime_cheat_clear_actions();
    CHECK(runtime_cheat_action_pending(add) == 0);
    runtime_cheat_action(add);
    runtime_cheats_start(0, 1);
    CHECK(runtime_cheat_action_pending(add) == 0 && runtime_cheat_take_action(add) == 0);
    runtime_cheat_action(-1);
    runtime_cheat_action(int(kActionCount));
    CHECK(runtime_cheat_action_pending(-1) == 0 && runtime_cheat_action_pending(int(kActionCount)) == 0);

    // It is an action, not a cheat: it leaves every toggle and every refill as it was, whatever the saved value.
    runtime_cheats_start(Bit(Cheat::InfiniteHealth), 1);
    const unsigned refills = runtime_cheat_refills_pending();
    g_gold = {};
    runtime_cheat_action(add);
    tick(player1);
    CHECK(g_gold.gold == 1000);
    for (const CheatInfo& info : kCheats) {
        CHECK((runtime_cheat_enabled(int(info.cheat)) != 0) == (info.cheat == Cheat::InfiniteHealth));
    }
    CHECK(runtime_cheat_refills_pending() == 0 && refills == 0); // Infinite Health queues no refill

    // Infinite Gold stays what it was: spending is kept, the added gold is a gain.
    runtime_cheats_start(Bit(Cheat::InfiniteGold), 1);
    CHECK(ProtectedGold(true, 1000, 2000) == 2000 && ProtectedGold(true, 1000, 400) == 1000);
    CHECK(runtime_cheat_action_pending(add) == 0);
    runtime_cheat_action(add);
    tick(player1);
    CHECK(g_gold.gold == 2000);
    runtime_cheats_start(0, 1);
    SetGuestFunctions({nullptr, nullptr});

    const std::string overlay = ReadSource("gpu/shim/dcp_overlay.cpp");
    const size_t action_branch = overlay.find("runtime_cheat_action(int(row.action))");
    CHECK(action_branch != std::string::npos);
    CHECK(overlay.substr(action_branch, 160).find("menu_close") == std::string::npos); // the menu stays open
    CHECK(overlay.find("runtime_cheat_clear_actions()") != std::string::npos);
    const std::string launcher = ReadSource("launcher/settings.cpp") + ReadSource("launcher/launcher.cpp");
    CHECK(launcher.find("add_gold") == std::string::npos && launcher.find("kActions") == std::string::npos);
}

alignas(16) uint8_t g_skill_record[0x40] = {};
uint64_t g_skill_record_address = 0;

uint64_t GUEST_HOOK_ABI FakeSaveRecord(uint64_t) {
    return g_skill_record_address;
}

int FakeHumanSlot(int slot) {
    return slot == 1;
}

int g_human_mask = 1;
int MaskHumanSlot(int slot) {
    return slot >= 0 && slot < 4 && (g_human_mask >> slot & 1);
}

int16_t SkillPoints() {
    int16_t value;
    std::memcpy(&value, g_skill_record + kSkillPointsOffset, sizeof(value));
    return value;
}

void SetSkillPoints(int16_t value) {
    std::memcpy(g_skill_record + kSkillPointsOffset, &value, sizeof(value));
}

void TestAddSkillPoints() {
    CHECK(kSkillPointsPerAdd == 100 && kSkillPointsMaximum == INT16_MAX);
    CHECK(SkillPointsIncrease(0) == 100 && SkillPointsAfterAdd(0) == 100);
    CHECK(SkillPointsIncrease(1) == 100 && SkillPointsAfterAdd(1) == 101);
    CHECK(SkillPointsIncrease(20) == 100 && SkillPointsAfterAdd(20) == 120);
    CHECK(SkillPointsIncrease(100) == 100 && SkillPointsAfterAdd(100) == 200);
    CHECK(SkillPointsIncrease(1000) == 100 && SkillPointsAfterAdd(1000) == 1100);
    CHECK(SkillPointsIncrease(kSkillPointsMaximum - 50) == 50);
    CHECK(SkillPointsAfterAdd(kSkillPointsMaximum - 50) == kSkillPointsMaximum);
    CHECK(SkillPointsIncrease(kSkillPointsMaximum) == 0);
    CHECK(SkillPointsAfterAdd(kSkillPointsMaximum) == kSkillPointsMaximum);
    CHECK(SkillPointsIncrease(INT32_MAX) == 0 && SkillPointsAfterAdd(INT32_MAX) == kSkillPointsMaximum);
    CHECK(SkillPointsIncrease(-5) == 100 && SkillPointsAfterAdd(-5) == 100);

    ActionRequests requests;
    requests.Request(Action::AddSkillPoints);
    CHECK(requests.Pending(Action::AddSkillPoints));
    CHECK(requests.Take(Action::AddSkillPoints) && !requests.Take(Action::AddSkillPoints));

    GuestFunctions functions;
    functions.gold_context = FakeGoldContext;
    functions.get_gold = FakeGetGold;
    functions.add_gold = FakeAddGold;
    functions.save_record = FakeSaveRecord;
    SetGuestFunctions(functions);
    g_skill_record_address = reinterpret_cast<uint64_t>(g_skill_record);

    FakeGame player1(true, 0), player2(true, 1), enemy(false, 0);
    runtime_cheats_start(0, 1, 1);
    const int action = int(Action::AddSkillPoints);
    const auto tick = [](const FakeGame& game) {
        GuestRegs regs = TickRegs(game);
        PlayerTickHook(&regs);
    };
    const auto press = [&](int16_t before) {
        SetSkillPoints(before);
        runtime_cheat_action(action);
        tick(player1);
        return SkillPoints();
    };

    CHECK(press(0) == 100);
    CHECK(press(1) == 101);
    CHECK(press(20) == 120);
    CHECK(press(100) == 200);
    CHECK(press(1000) == 1100);
    CHECK(press(kSkillPointsMaximum - 50) == kSkillPointsMaximum);
    CHECK(press(kSkillPointsMaximum) == kSkillPointsMaximum);
    CHECK(press(INT16_MAX) == kSkillPointsMaximum);

    // One press is one addition however many ticks follow it.
    SetSkillPoints(100);
    runtime_cheat_action(action);
    for (int i = 0; i < 120; ++i) {
        tick(player1);
    }
    CHECK(SkillPoints() == 200);
    CHECK(runtime_cheat_action_pending(action) == 0);

    // Two presses, two additions, one per tick.
    SetSkillPoints(0);
    runtime_cheat_action(action);
    runtime_cheat_action(action);
    tick(player1);
    CHECK(SkillPoints() == 100);
    tick(player1);
    CHECK(SkillPoints() == 200);
    tick(player1);
    CHECK(SkillPoints() == 200);

    // Only Player 1's unit runs it; the request waits for it.
    SetSkillPoints(20);
    runtime_cheat_action(action);
    tick(player2);
    tick(enemy);
    CHECK(SkillPoints() == 20 && runtime_cheat_action_pending(action) == 1);
    tick(player1);
    CHECK(SkillPoints() == 120 && runtime_cheat_action_pending(action) == 0);

    // No save record or no function: nothing runs, the request waits.
    SetSkillPoints(20);
    g_skill_record_address = 0;
    runtime_cheat_action(action);
    tick(player1);
    CHECK(SkillPoints() == 20 && runtime_cheat_action_pending(action) == 1);
    g_skill_record_address = reinterpret_cast<uint64_t>(g_skill_record);
    tick(player1);
    CHECK(SkillPoints() == 120);
    SetGuestFunctions(GuestFunctions{});
    SetSkillPoints(20);
    runtime_cheat_action(action);
    tick(player1);
    CHECK(SkillPoints() == 20 && runtime_cheat_action_pending(action) == 1);
    SetGuestFunctions(functions);
    runtime_cheat_clear_actions();

    // The unit's mirror follows the record, and the write is a signed int16.
    SetSkillPoints(1000);
    FakeGame::Store<int16_t>(player1.unit + kSkillPointsMirrorOffset, 0);
    runtime_cheat_action(action);
    tick(player1);
    CHECK(FakeGame::Load<int16_t>(player1.unit + kSkillPointsMirrorOffset) == 1100);

    // Add 100 Skill Points leaves gold alone; Add 1,000 Gold leaves skill points alone.
    g_gold = {};
    g_gold.gold = 5000;
    SetSkillPoints(100);
    runtime_cheat_action(action);
    tick(player1);
    CHECK(g_gold.calls == 0 && g_gold.gold == 5000 && SkillPoints() == 200);
    SetSkillPoints(200);
    runtime_cheat_action(int(Action::AddGold));
    tick(player1);
    CHECK(g_gold.gold == 6000 && SkillPoints() == 200);

    // Infinite Skill Points keeps its own behavior and does not interfere with the one-shot action.
    runtime_cheats_start(Bit(Cheat::InfiniteSkillPoints), 1, 4);
    SetSkillPoints(20);
    runtime_cheat_action(action);
    tick(player1);
    CHECK(SkillPoints() == 120);
    CHECK(ProtectedSkillPoints(true, true, 120, 20) == 120); // the purchase still keeps the points

    // Movement Speed and Experience Multiplier are unaffected by the action.
    CHECK(runtime_cheat_movement_speed() == 4 && runtime_cheat_experience_multiplier() == 1);
    runtime_cheats_start(0, 5, 1);
    SetSkillPoints(0);
    runtime_cheat_action(action);
    tick(player1);
    CHECK(SkillPoints() == 100 && runtime_cheat_movement_speed() == 1 &&
          runtime_cheat_experience_multiplier() == 5);

    for (const CheatInfo& info : kCheats) {
        CHECK(runtime_cheat_enabled(int(info.cheat)) == 0);
    }
    runtime_cheats_start(0, 1, 1);
    g_skill_record_address = 0;
    SetGuestFunctions(GuestFunctions{});
    SetSkillPoints(0);
    g_gold = {};
}

alignas(16) uint8_t g_level_record[0x40] = {};
alignas(16) uint8_t g_level_entries[256][0x2c] = {};
uint64_t g_level_record_address = 0;
int32_t g_max_level = 98;
int g_stats_calls = 0;

uint64_t GUEST_HOOK_ABI FakeLevelRecord(uint64_t) {
    return g_level_record_address;
}

int32_t GUEST_HOOK_ABI FakeRecordMode(uint64_t) {
    return 3;
}

uint8_t GUEST_HOOK_ABI FakeRecordStage(uint64_t) {
    return 0;
}

int32_t GUEST_HOOK_ABI FakeMaxLevel(int32_t, int32_t, int32_t) {
    return g_max_level;
}

uint64_t GUEST_HOOK_ABI FakeLevelEntry(int32_t, int32_t level) {
    return level >= 0 && level < 256 ? reinterpret_cast<uint64_t>(g_level_entries[level]) : 0;
}

int32_t GUEST_HOOK_ABI FakeLevelPattern(uint64_t) {
    return 0;
}

void GUEST_HOOK_ABI FakeSetLevel(uint64_t record, uint32_t level) {
    FakeGame::Store<uint8_t>(reinterpret_cast<uint8_t*>(record) + kRecordLevelOffset, static_cast<uint8_t>(level));
}

void GUEST_HOOK_ABI FakeWriteStats(uint64_t, int32_t, int32_t, int32_t, int32_t) {
    ++g_stats_calls;
}

void TestAddLevel() {
    for (int32_t level = 0; level < 256; ++level) {
        FakeGame::Store<int32_t>(g_level_entries[level] + kLevelXpOffset, level == 0 ? 0 : 100);
    }
    GuestFunctions functions;
    functions.save_record = FakeLevelRecord;
    functions.record_mode = FakeRecordMode;
    functions.record_stage = FakeRecordStage;
    functions.max_level = FakeMaxLevel;
    functions.level_entry = FakeLevelEntry;
    functions.level_pattern = FakeLevelPattern;
    functions.set_level = FakeSetLevel;
    functions.write_stats = FakeWriteStats;
    SetGuestFunctions(functions);
    g_level_record_address = reinterpret_cast<uint64_t>(g_level_record);

    FakeGame player1(true, 0), player2(true, 1), enemy(false, 0);
    runtime_cheats_start(0, 1, 1);
    const int action = int(Action::AddLevel);
    const auto tick = [](const FakeGame& game) {
        GuestRegs regs = TickRegs(game);
        PlayerTickHook(&regs);
    };
    const auto reset = [&](int level, int16_t skill_points, int32_t progress) {
        std::memset(g_level_record, 0, sizeof(g_level_record));
        FakeGame::Store<uint8_t>(g_level_record + kRecordLevelOffset, static_cast<uint8_t>(level));
        FakeGame::Store<uint8_t>(g_level_record + kRecordClassOffset, 0);
        FakeGame::Store<int16_t>(g_level_record + kSkillPointsOffset, skill_points);
        FakeGame::Store<int32_t>(g_level_record + kRecordXpProgressOffset, progress);
        FakeGame::Store<uint8_t>(player1.unit + kUnitLevelOffset, static_cast<uint8_t>(level));
        g_stats_calls = 0;
    };

    reset(12, 5, 0);
    runtime_cheat_action(action);
    tick(player1);
    CHECK(FakeGame::Load<uint8_t>(g_level_record + kRecordLevelOffset) == 13);
    CHECK(FakeGame::Load<int16_t>(g_level_record + kSkillPointsOffset) == 6);
    CHECK(FakeGame::Load<uint8_t>(player1.unit + kUnitLevelOffset) == 13);
    CHECK(FakeGame::Load<int16_t>(player1.unit + kSkillPointsMirrorOffset) == 6);
    CHECK(FakeGame::Load<int32_t>(g_level_record + kRecordXpProgressOffset) == 0);
    CHECK(FakeGame::Load<int32_t>(g_level_record + kRecordXpPoolOffset) == 0);
    CHECK(FakeGame::Load<int32_t>(player1.unit + kUnitXpOffset) == 0);
    CHECK(FakeGame::Load<int32_t>(player1.unit + kUnitXpProgressOffset) == 0);
    CHECK(g_stats_calls == 2);
    CHECK(runtime_cheat_action_pending(action) == 0);

    // One request is one level however many ticks follow it; two requests add two levels.
    reset(20, 0, 0);
    runtime_cheat_action(action);
    for (int i = 0; i < 30; ++i) {
        tick(player1);
    }
    CHECK(FakeGame::Load<uint8_t>(g_level_record + kRecordLevelOffset) == 21);
    runtime_cheat_action(action);
    runtime_cheat_action(action);
    tick(player1);
    tick(player1);
    CHECK(FakeGame::Load<uint8_t>(g_level_record + kRecordLevelOffset) == 23);

    // Carried progress beyond the threshold goes back to the pool; the bar starts at zero.
    reset(30, 0, 140);
    runtime_cheat_action(action);
    tick(player1);
    CHECK(FakeGame::Load<uint8_t>(g_level_record + kRecordLevelOffset) == 31);
    CHECK(FakeGame::Load<int32_t>(g_level_record + kRecordXpProgressOffset) == 0);
    CHECK(FakeGame::Load<int32_t>(g_level_record + kRecordXpPoolOffset) == 40);
    CHECK(FakeGame::Load<int32_t>(player1.unit + kUnitXpOffset) == 40);
    CHECK(FakeGame::Load<int32_t>(player1.unit + kUnitXpProgressOffset) == 0);

    // Only Player 1's unit runs it; the request waits for it.
    reset(40, 0, 0);
    runtime_cheat_action(action);
    tick(player2);
    tick(enemy);
    CHECK(FakeGame::Load<uint8_t>(g_level_record + kRecordLevelOffset) == 40);
    CHECK(runtime_cheat_action_pending(action) == 1);
    tick(player1);
    CHECK(FakeGame::Load<uint8_t>(g_level_record + kRecordLevelOffset) == 41);

    // At the current cap nothing advances and the request is consumed.
    g_max_level = 41;
    reset(41, 7, 0);
    runtime_cheat_action(action);
    tick(player1);
    CHECK(FakeGame::Load<uint8_t>(g_level_record + kRecordLevelOffset) == 41);
    CHECK(FakeGame::Load<int16_t>(g_level_record + kSkillPointsOffset) == 7);
    CHECK(runtime_cheat_action_pending(action) == 0);

    // No save record: the request waits.
    g_max_level = 98;
    reset(50, 0, 0);
    g_level_record_address = 0;
    runtime_cheat_action(action);
    tick(player1);
    CHECK(runtime_cheat_action_pending(action) == 1);
    g_level_record_address = reinterpret_cast<uint64_t>(g_level_record);
    tick(player1);
    CHECK(FakeGame::Load<uint8_t>(g_level_record + kRecordLevelOffset) == 51);

    // The action is not a cheat and does not change the other cheat state.
    runtime_cheats_start(Bit(Cheat::InfiniteHealth), 1, 1);
    reset(60, 0, 0);
    runtime_cheat_action(action);
    tick(player1);
    CHECK(FakeGame::Load<uint8_t>(g_level_record + kRecordLevelOffset) == 61);
    CHECK(runtime_cheat_enabled(int(Cheat::InfiniteHealth)) == 1);

    runtime_cheats_start(0, 1, 1);
    SetGuestFunctions(GuestFunctions{});
    g_level_record_address = 0;
    std::memset(g_level_record, 0, sizeof(g_level_record));
}

void TestSkillUses() {
    CHECK(PreservedSkillUse(true, UnitKind::PlayerOne, 5));
    CHECK(PreservedSkillUse(true, UnitKind::PlayerOne, 1));
    CHECK(!PreservedSkillUse(true, UnitKind::PlayerOne, 0));
    CHECK(!PreservedSkillUse(false, UnitKind::PlayerOne, 5));
    CHECK(!PreservedSkillUse(true, UnitKind::OtherPlayer, 5));
    CHECK(!PreservedSkillUse(true, UnitKind::Other, 5));

    FakeGame player1(true, 0), player2(true, 1), enemy(false, 0);
    alignas(16) uint8_t item[0x60] = {};
    const auto use = [&](const FakeGame& game, uint8_t uses) {
        FakeGame::Store<uint8_t>(item + kItemUsesOffset, uses);
        GuestRegs regs{};
        regs.rdi = reinterpret_cast<uint64_t>(item);
        regs.r12 = game.Owner();
        SkillUseHook(&regs);
        return regs.skip != 0;
    };

    runtime_cheats_start(0, 1);
    CHECK(!use(player1, 5));
    runtime_cheats_start(Bit(Cheat::InfiniteSkillUses), 1);
    CHECK(use(player1, 5));
    CHECK(FakeGame::Load<uint8_t>(item + kItemUsesOffset) == 5); // the hook only skips the decrement call
    CHECK(use(player1, 1));
    CHECK(!use(player1, 0)); // zero uses is left to the game's own empty handling
    CHECK(!use(player2, 5));
    CHECK(!use(enemy, 5));

    // The owner decides before the item is read: an owner no skill cheat covers never has its item touched, so an
    // unreadable one (a read would end the test process) changes nothing.
    FakeGame npc(false, 4);
    const auto use_at = [](uint64_t owner, uint64_t item_address) {
        GuestRegs regs{};
        regs.rdi = item_address;
        regs.r12 = owner;
        SkillUseHook(&regs);
        return regs.skip != 0;
    };
    for (const uint64_t unreadable : {kUnreadable, uint64_t{0x801d0027c}}) {
        CHECK(!use_at(player2.Owner(), unreadable)); // an AI ally
        CHECK(!use_at(enemy.Owner(), unreadable));
        CHECK(!use_at(npc.Owner(), unreadable));
    }
    runtime_cheats_set_slot_human(FakeHumanSlot);
    CHECK(use(player2, 5) && !use(player2, 0)); // a human Player 2 is covered by the normal cheat
    runtime_cheats_set_slot_human(nullptr);
    CHECK(!use_at(player1.Owner(), 0));
    runtime_cheats_start(0, 1);
    CHECK(!use_at(kUnreadable, kUnreadable)); // Off: nothing at all is read

    // Infinite Ally Skill Uses: an AI ally's item, not Player 1's or an enemy's.
    runtime_cheats_start(Bit(Cheat::InfiniteAllySkillUses), 1);
    CHECK(use(player2, 5) && use(player2, 1) && !use(player2, 0));
    CHECK(!use(player1, 5) && !use(enemy, 5));
    CHECK(!use_at(player1.Owner(), kUnreadable) && !use_at(enemy.Owner(), kUnreadable));
    runtime_cheats_set_slot_human(FakeHumanSlot);
    CHECK(!use(player2, 5));
    runtime_cheats_set_slot_human(nullptr);

    // The bag lookup's own indexing: records of kBagItemSize bytes, an unsigned slot below kEquipmentSlotLimit.
    static_assert(kItemUsesOffset < kBagItemSize);
    CHECK(kUnitEquipmentOffset + kEquipmentBagOffset == 0x6f8); // the [unit+0x6f8] the skill-item use function loads
    CHECK(BagItem(0x10000, 0) == 0x10000 && BagItem(0x10000, 9) == 0x10000 + 9 * kBagItemSize);
    CHECK(BagItem(0x10000, 10) == 0 && BagItem(0x10000, 0xffffffffu) == 0 && BagItem(0, 3) == 0);

    // At the bag lookup a kept record makes the lookup find nothing (rax 0, the call skipped); otherwise the game's
    // lookup runs untouched.
    alignas(16) uint8_t bag[kEquipmentSlotLimit * kBagItemSize] = {};
    struct Lookup {
        bool skipped;
        uint64_t rax;
    };
    const auto lookup = [&](uint64_t owner, uint64_t bag_address, uint64_t slot) {
        GuestRegs regs{};
        regs.rdi = bag_address;
        regs.rsi = slot;
        regs.r12 = owner;
        regs.rax = 0x1234;
        SkillUseMirrorHook(&regs);
        return Lookup{regs.skip != 0, regs.rax};
    };
    const uint64_t bag_address = reinterpret_cast<uint64_t>(bag);
    const auto set_bag_uses = [&](uint32_t slot, uint8_t uses) {
        FakeGame::Store<uint8_t>(bag + slot * kBagItemSize + kItemUsesOffset, uses);
    };
    runtime_cheats_start(Bit(Cheat::InfiniteSkillUses), 1);
    set_bag_uses(3, 5);
    Lookup kept = lookup(player1.Owner(), bag_address, 3);
    CHECK(kept.skipped && kept.rax == 0);
    CHECK(FakeGame::Load<uint8_t>(bag + 3 * kBagItemSize + kItemUsesOffset) == 5);
    kept = lookup(player1.Owner(), bag_address, 0xdeadbeef00000003ull); // the game passes esi: the upper half is not the slot
    CHECK(kept.skipped && kept.rax == 0);
    set_bag_uses(3, 1);
    CHECK(lookup(player1.Owner(), bag_address, 3).skipped);
    set_bag_uses(3, 0);
    Lookup left = lookup(player1.Owner(), bag_address, 3); // empty: the game's own handling
    CHECK(!left.skipped && left.rax == 0x1234);
    set_bag_uses(9, 2);
    CHECK(lookup(player1.Owner(), bag_address, 9).skipped);
    CHECK(!lookup(player1.Owner(), kUnreadable, 10).skipped);          // past the last record: nothing to read
    CHECK(!lookup(player1.Owner(), kUnreadable, 0xffffffffu).skipped); // a negative slot
    CHECK(!lookup(player1.Owner(), 0, 3).skipped);                     // no bag
    set_bag_uses(0, 5);
    CHECK(!lookup(player2.Owner(), bag_address, 0).skipped);
    CHECK(!lookup(enemy.Owner(), bag_address, 0).skipped);
    CHECK(!lookup(player2.Owner(), kUnreadable, 0).skipped); // owners the cheat does not cover: the bag is not read
    CHECK(!lookup(enemy.Owner(), kUnreadable, 0).skipped);
    CHECK(!lookup(npc.Owner(), kUnreadable, 0).skipped);
    runtime_cheats_start(Bit(Cheat::InfiniteAllySkillUses), 1);
    CHECK(lookup(player2.Owner(), bag_address, 0).skipped);
    CHECK(!lookup(player1.Owner(), bag_address, 0).skipped && !lookup(enemy.Owner(), bag_address, 0).skipped);
    runtime_cheats_start(0, 1);
    Lookup off = lookup(kUnreadable, kUnreadable, 0); // Off: nothing at all is read
    CHECK(!off.skipped && off.rax == 0x1234);

    runtime_cheats_start(0, 1);
    CHECK(!use(player1, 5));
    SetCheats(false, false);
}

void TestSkillItemWear() {
    // The skill effects the game's own test accepts, and the ones it does not.
    for (uint32_t effect = 0; effect < 0x400; ++effect) {
        const bool listed = effect >= 0x1d1 && effect <= 0x1f8 && ((0xe362e5f7ffull >> (effect - 0x1d1)) & 1) != 0;
        CHECK(IsSkillItem(kItemEffectCountMask, static_cast<uint16_t>(effect)) == listed);
        CHECK(!IsSkillItem(0, static_cast<uint16_t>(effect)));
    }
    CHECK(IsSkillItem(0x2e000000, 0x1d6) && IsSkillItem(0x2e000000, 0x1d7) && IsSkillItem(0x2e000000, 0x1d8));
    CHECK(!IsSkillItem(kItemEffectCountMask, 0xffff));
    CHECK(!IsSkillItem(kItemEffectCountMask, 0x1dc));

    FakeGame player1(true, 0), player2(true, 1), enemy(false, 0);
    alignas(16) uint8_t item[0x60] = {};
    const auto wear = [&](const FakeGame& game, uint16_t effect, uint32_t flags, uint8_t uses) {
        FakeGame::Store<uint16_t>(item, effect);
        FakeGame::Store<uint32_t>(item + kItemFlagsOffset, flags);
        FakeGame::Store<uint8_t>(item + kItemUsesOffset, uses);
        GuestRegs regs{};
        regs.rdi = reinterpret_cast<uint64_t>(item);
        regs.rbx = game.Unit() + kUnitEquipmentOffset;
        SkillItemWearHook(&regs);
        return regs.skip != 0;
    };

    runtime_cheats_start(0, 1);
    CHECK(!wear(player1, 0x1d7, kItemEffectCountMask, 5));
    runtime_cheats_start(Bit(Cheat::InfiniteSkillPoints), 1);
    CHECK(!wear(player1, 0x1d7, kItemEffectCountMask, 5)); // the other cheat does not cover it
    runtime_cheats_start(Bit(Cheat::InfiniteSkillUses), 1);
    CHECK(wear(player1, 0x1d7, kItemEffectCountMask, 5)); // Bomb Satchel
    CHECK(wear(player1, 0x1d6, kItemEffectCountMask, 255));
    CHECK(wear(player1, 0x1d8, kItemEffectCountMask, 1));
    CHECK(FakeGame::Load<uint8_t>(item + kItemUsesOffset) == 1); // only the decrement call is skipped
    CHECK(!wear(player1, 0x1d7, kItemEffectCountMask, 0));
    CHECK(!wear(player1, 0x1dc, kItemEffectCountMask, 5));       // not a skill effect
    CHECK(!wear(player1, 0x1d7, 0, 5));                          // no effects: not a skill item
    CHECK(!wear(player1, 0x0100, 0x40000000 | kItemEffectCountMask, 5)); // gear and consumables
    CHECK(!wear(player2, 0x1d7, kItemEffectCountMask, 5));
    CHECK(!wear(enemy, 0x1d7, kItemEffectCountMask, 5));

    GuestRegs none{};
    SkillItemWearHook(&none); // no item: nothing is read
    CHECK(none.skip == 0);

    // Infinite Items: the same sites for Player 1's non-skill items; skill items, allies and enemies are not covered.
    runtime_cheats_start(Bit(Cheat::InfiniteItems), 1);
    CHECK(wear(player1, 0x1dc, kItemEffectCountMask, 5)); // not a skill effect
    CHECK(wear(player1, 0x1d7, 0, 5));                    // no effects: not a skill item
    CHECK(!wear(player1, 0x1d7, kItemEffectCountMask, 5)); // a skill item
    CHECK(!wear(player1, 0x1dc, kItemEffectCountMask, 0)); // empty: the game's own handling
    CHECK(!wear(player2, 0x1dc, kItemEffectCountMask, 5)); // an AI ally
    CHECK(!wear(player2, 0x1d7, kItemEffectCountMask, 5));
    CHECK(!wear(enemy, 0x1dc, kItemEffectCountMask, 5));
    runtime_cheats_set_slot_human(FakeHumanSlot);
    CHECK(wear(player2, 0x1dc, kItemEffectCountMask, 5)); // a human Player 2: covered by the normal cheat
    runtime_cheats_set_slot_human(nullptr);

    // Infinite Ally Skill Uses: the same sites for an AI ally; Player 1 and enemies are not covered.
    runtime_cheats_start(Bit(Cheat::InfiniteAllySkillUses), 1);
    CHECK(wear(player2, 0x1d7, kItemEffectCountMask, 5));
    CHECK(!wear(player2, 0x1d7, kItemEffectCountMask, 0)); // empty: the game's own handling
    CHECK(!wear(player2, 0x1dc, kItemEffectCountMask, 5)); // not a skill item
    CHECK(!wear(player1, 0x1d7, kItemEffectCountMask, 5));
    CHECK(!wear(player1, 0x1dc, kItemEffectCountMask, 5));
    CHECK(!wear(enemy, 0x1d7, kItemEffectCountMask, 5));
    runtime_cheats_set_slot_human(FakeHumanSlot);
    CHECK(!wear(player2, 0x1d7, kItemEffectCountMask, 5)); // a human Player 2
    runtime_cheats_set_slot_human(nullptr);

    // Infinite Ally Items: an AI ally's non-skill items, and nothing the skill toggle covers.
    runtime_cheats_start(Bit(Cheat::InfiniteAllyItems), 1);
    CHECK(wear(player2, 0x1dc, kItemEffectCountMask, 5));
    CHECK(!wear(player2, 0x1dc, kItemEffectCountMask, 0)); // empty: the game's own handling
    CHECK(!wear(player2, 0x1d7, kItemEffectCountMask, 5)); // a skill item
    CHECK(!wear(player1, 0x1dc, kItemEffectCountMask, 5));
    CHECK(!wear(player1, 0x1d7, kItemEffectCountMask, 5));
    CHECK(!wear(enemy, 0x1dc, kItemEffectCountMask, 5));
    runtime_cheats_set_slot_human(FakeHumanSlot);
    CHECK(!wear(player2, 0x1dc, kItemEffectCountMask, 5)); // a human Player 2
    runtime_cheats_set_slot_human(nullptr);

    // All four together keep each unit to its own rule.
    runtime_cheats_start(Bit(Cheat::InfiniteSkillUses) | Bit(Cheat::InfiniteItems) |
                             Bit(Cheat::InfiniteAllySkillUses) | Bit(Cheat::InfiniteAllyItems),
                         1);
    CHECK(wear(player1, 0x1d7, kItemEffectCountMask, 5) && wear(player1, 0x1dc, kItemEffectCountMask, 5));
    CHECK(wear(player2, 0x1d7, kItemEffectCountMask, 5) && wear(player2, 0x1dc, kItemEffectCountMask, 5));
    CHECK(!wear(player1, 0x1dc, kItemEffectCountMask, 0) && !wear(player2, 0x1d7, kItemEffectCountMask, 0));
    CHECK(!wear(enemy, 0x1d7, kItemEffectCountMask, 5) && !wear(enemy, 0x1dc, kItemEffectCountMask, 5));
    runtime_cheats_set_slot_human(FakeHumanSlot);
    CHECK(wear(player2, 0x1d7, kItemEffectCountMask, 5) && wear(player2, 0x1dc, kItemEffectCountMask, 5));
    runtime_cheats_set_slot_human(nullptr);
    runtime_cheats_set_online(1);
    runtime_cheats_start(Bit(Cheat::InfiniteSkillUses) | Bit(Cheat::InfiniteItems) |
                             Bit(Cheat::InfiniteAllySkillUses) | Bit(Cheat::InfiniteAllyItems),
                         1);
    CHECK(!wear(player1, 0x1d7, kItemEffectCountMask, 5) && !wear(player1, 0x1dc, kItemEffectCountMask, 5));
    CHECK(!wear(player2, 0x1d7, kItemEffectCountMask, 5) && !wear(player2, 0x1dc, kItemEffectCountMask, 5));
    runtime_cheats_set_online(0);

    runtime_cheats_start(0, 1);
    CHECK(!wear(player1, 0x1dc, kItemEffectCountMask, 5)); // Infinite Items Off: the game's own handling
    CHECK(!wear(player1, 0x1d7, kItemEffectCountMask, 5));
    SetCheats(false, false);
}

void TestSkillBudget() {
    // Owned = bought levels + points held; allowed = level allowance + quest bonus.
    CHECK(SkillAllowance(true, 40, 3, 30, 5) == 40);  // within the budget
    CHECK(SkillAllowance(true, 40, 3, 38, 5) == 40);  // exactly at it
    CHECK(SkillAllowance(true, 40, 3, 50, 0) == 47);  // extra levels are covered
    CHECK(SkillAllowance(true, 40, 3, 30, 100) == 127);
    CHECK(SkillAllowance(false, 40, 3, 50, 0) == 40);
    CHECK(SkillAllowance(false, 40, 3, 30, 5) == 40);
    CHECK(SkillAllowance(true, 40, 3, 20, -5) == 40);

    uint8_t frame[0x100] = {};
    const auto check = [&](int32_t base, int32_t bonus, int32_t spent, int32_t available) {
        FakeGame::Store<int32_t>(frame + 0x80 - 0x5c, available);
        GuestRegs regs{};
        regs.rbp = reinterpret_cast<uint64_t>(frame) + 0x80;
        regs.r12 = static_cast<uint32_t>(base);
        regs.r13 = static_cast<uint32_t>(spent);
        regs.r14 = static_cast<uint32_t>(bonus);
        SkillBudgetHook(&regs);
        // The game's own comparison: (allowance + bonus) - (spent + available), negative means repair.
        const int32_t margin = static_cast<int32_t>(regs.r12) + bonus - (spent + available);
        CHECK(regs.r13 == static_cast<uint32_t>(spent) && regs.r14 == static_cast<uint32_t>(bonus));
        return margin;
    };

    runtime_cheats_start(0, 1);
    CHECK(check(40, 3, 50, 0) == -7); // vanilla: the check repairs
    CHECK(check(40, 3, 30, 100) == -87);
    runtime_cheats_start(Bit(Cheat::InfiniteSkillPoints), 1);
    CHECK(check(40, 3, 50, 0) == 0);
    CHECK(check(40, 3, 30, 100) == 0);
    CHECK(check(40, 3, 30, 5) == 8);   // a legal record is left as the game computed it
    CHECK(check(40, 3, 38, 5) == 0);
    runtime_cheats_start(Bit(Cheat::InfiniteSkillUses), 1);
    CHECK(check(40, 3, 50, 0) == -7); // the other cheat does not cover it
    SetCheats(false, false);
}

// The real ImGui navigation with the overlay's flags: one press of Enter, Space or A on a row is one activation,
// however long it stays held, and so is one click.
struct MenuInputRig {
    ImGuiContext* context = ImGui::CreateContext();

    MenuInputRig() {
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
        io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
        io.DisplaySize = ImVec2(800.0f, 600.0f);
        io.DeltaTime = 1.0f / 60.0f;
        unsigned char* pixels = nullptr;
        int width = 0, height = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    }
    ~MenuInputRig() { ImGui::DestroyContext(context); }

    // One frame of three rows drawn as the menu does; returns how many were activated.
    int Frame() {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(300.0f, 200.0f));
        int activated = 0;
        if (ImGui::Begin("##rig", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings)) {
            for (int i = 0; i < 3; ++i) {
                ImGui::PushID(i);
                activated += ImGui::Selectable("##row", false, ImGuiSelectableFlags_None, ImVec2(0.0f, 24.0f)) ? 1 : 0;
                if (i == 0) {
                    ImGui::SetItemDefaultFocus();
                }
                ImGui::PopID();
            }
        }
        ImGui::End();
        ImGui::Render();
        return activated;
    }

    int Frames(int count) {
        int activated = 0;
        for (int i = 0; i < count; ++i) {
            activated += Frame();
        }
        return activated;
    }

    int Hold(ImGuiKey key, int count) {
        ImGui::GetIO().AddKeyEvent(key, true);
        const int activated = Frames(count);
        ImGui::GetIO().AddKeyEvent(key, false);
        return activated + Frames(3);
    }
};

void TestMenuInput() {
    const std::string overlay = ReadSource("gpu/shim/dcp_overlay.cpp");
    CHECK(overlay.find("io.IniFilename = nullptr;") != std::string::npos);
    CHECK(overlay.find("io.LogFilename = nullptr;") != std::string::npos);
    const std::string host = ReadSource("launcher/host.cpp");
    CHECK(host.find("io.IniFilename = nullptr;") != std::string::npos);
    CHECK(host.find("io.LogFilename = nullptr;") != std::string::npos);

    const fs::path ini = fs::current_path() / "imgui.ini";
    std::error_code error;
    fs::remove(ini, error);
    {
        MenuInputRig rig;
        rig.Frames(1);
    }
    CHECK(!fs::exists(ini));

    for (const ImGuiKey key : {ImGuiKey_Enter, ImGuiKey_KeypadEnter, ImGuiKey_Space, ImGuiKey_GamepadFaceDown}) {
        MenuInputRig rig;
        rig.Frames(3);
        CHECK(rig.Hold(ImGuiKey_DownArrow, 2) == 0); // moving the selection activates nothing
        CHECK(rig.Hold(key, 120) == 1);              // two seconds held: one activation
        CHECK(rig.Hold(key, 2) == 1);                // a second press: another one
        CHECK(rig.Hold(key, 1) == 1);
        CHECK(rig.Frames(60) == 0);                  // nothing without a press
    }

    MenuInputRig rig;
    rig.Frames(3);
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(40.0f, 20.0f);
    rig.Frames(2);
    io.AddMouseButtonEvent(0, true);
    int clicked = rig.Frames(90);
    io.AddMouseButtonEvent(0, false);
    clicked += rig.Frames(3);
    CHECK(clicked == 1); // a click held for a while is one activation
}

void TestDurability() {
    CHECK(ProtectedDurabilityDelta(true, UnitKind::PlayerOne, -200) == 0);
    CHECK(ProtectedDurabilityDelta(true, UnitKind::PlayerOne, -3000) == 0);
    CHECK(ProtectedDurabilityDelta(true, UnitKind::PlayerOne, 500) == 500); // repair
    CHECK(ProtectedDurabilityDelta(true, UnitKind::PlayerOne, 0) == 0);
    CHECK(ProtectedDurabilityDelta(false, UnitKind::PlayerOne, -200) == -200);
    CHECK(ProtectedDurabilityDelta(true, UnitKind::OtherPlayer, -200) == -200);
    CHECK(ProtectedDurabilityDelta(true, UnitKind::Other, -200) == -200);
    CHECK(ProtectedAllyDurabilityDelta(true, true, -200) == 0);
    CHECK(ProtectedAllyDurabilityDelta(true, true, 500) == 500);
    CHECK(ProtectedAllyDurabilityDelta(false, true, -200) == -200);
    CHECK(ProtectedAllyDurabilityDelta(true, false, -200) == -200);

    FakeGame player1(true, 0), player2(true, 1), ally(true, 1), enemy(false, 0);
    ally.SetClass(kSorceressClass);
    auto wear = [](const FakeGame& game, int32_t delta) {
        // The handler reads the unit at [rbp-0x308] and the delta at [rbp-0x2fc] of the buff function's frame.
        alignas(16) static uint8_t frame[0x400];
        std::memset(frame, 0, sizeof(frame));
        const uint64_t unit = game.Unit();
        std::memcpy(frame + 0x400 - 0x308 - 0x40, &unit, 8);
        std::memcpy(frame + 0x400 - 0x2fc - 0x40, &delta, 4);
        GuestRegs regs{};
        regs.rbp = reinterpret_cast<uint64_t>(frame) + 0x400 - 0x40;
        DurabilityHook(&regs);
        int32_t after;
        std::memcpy(&after, frame + 0x400 - 0x2fc - 0x40, 4);
        return after;
    };
    SetCheats(false, false);
    CHECK(wear(player1, -1000) == -1000);
    runtime_cheats_start(Bit(Cheat::InfiniteDurability), 1);
    CHECK(wear(player1, -1000) == 0);
    CHECK(wear(player1, 700) == 700);
    CHECK(wear(player2, -1000) == -1000);
    CHECK(wear(ally, -1000) == -1000);
    CHECK(wear(enemy, -1000) == -1000);
    runtime_cheat_toggle(int(Cheat::InfiniteDurability)); // the menu turns it Off: wear comes back at once
    CHECK(wear(player1, -1000) == -1000);

    runtime_cheats_start(Bit(Cheat::InfiniteAllyDurability), 1);
    CHECK(wear(ally, -1000) == 0);
    CHECK(wear(ally, 700) == 700);
    CHECK(wear(player1, -1000) == -1000);
    runtime_cheats_set_slot_human(FakeHumanSlot); // a human Player 2 on slot 1
    CHECK(wear(player2, -1000) == -1000);
    CHECK(wear(ally, -1000) == -1000); // the same slot with a live human controller is no longer an ally
    runtime_cheats_set_slot_human(nullptr);
    CHECK(wear(enemy, -1000) == -1000);
    runtime_cheats_start(Bit(Cheat::InfiniteDurability) | Bit(Cheat::InfiniteAllyDurability), 1);
    CHECK(wear(player1, -1000) == 0);
    CHECK(wear(ally, -1000) == 0);
    runtime_cheats_start(0, 1);
}

int DurabilityWear(const FakeGame& game, int32_t delta) {
    alignas(16) static uint8_t frame[0x400];
    std::memset(frame, 0, sizeof(frame));
    const uint64_t unit = game.Unit();
    std::memcpy(frame + 0x400 - 0x308 - 0x40, &unit, 8);
    std::memcpy(frame + 0x400 - 0x2fc - 0x40, &delta, 4);
    GuestRegs regs{};
    regs.rbp = reinterpret_cast<uint64_t>(frame) + 0x400 - 0x40;
    DurabilityHook(&regs);
    int32_t after;
    std::memcpy(&after, frame + 0x400 - 0x2fc - 0x40, 4);
    return after;
}

void TestLocalMultiplayer() {
    FakeGame humans[4] = {FakeGame(true, 0), FakeGame(true, 1), FakeGame(true, 2), FakeGame(true, 3)};
    FakeGame enemy(false, 0), npc(false, 4);
    const auto kind_of = [](const FakeGame& game, int mask) {
        g_human_mask = mask;
        return ClassifyUnit(TestMemory{}, game.Unit(), [](int32_t slot) { return MaskHumanSlot(slot) != 0; });
    };

    CHECK(kind_of(humans[0], 0x1) == UnitKind::PlayerOne && IsLocalHuman(UnitKind::PlayerOne));
    for (int slot = 1; slot < 4; ++slot) {
        CHECK(kind_of(humans[slot], 0x1 | (1 << slot)) == UnitKind::HumanPlayer);
        CHECK(IsLocalHuman(kind_of(humans[slot], 0x1 | (1 << slot))));
        CHECK(kind_of(humans[slot], 0x1) == UnitKind::OtherPlayer);
        CHECK(!IsLocalHuman(kind_of(humans[slot], 0x1)));
        CHECK(kind_of(humans[slot], 0xf & ~(1 << slot)) == UnitKind::OtherPlayer);
    }
    CHECK(kind_of(enemy, 0xf) == UnitKind::Other && kind_of(npc, 0xf) == UnitKind::Other);
    CHECK(ClassifyUnit(TestMemory{}, 0, [](int32_t) { return true; }) == UnitKind::Other);
    CHECK(ClassifyOwner(TestMemory{}, humans[2].Owner(), [](int32_t) { return true; }) == UnitKind::HumanPlayer);
    CHECK(ClassifyOwner(TestMemory{}, humans[2].Owner()) == UnitKind::OtherPlayer);
    CHECK(!IsLocalHuman(UnitKind::Other) && !IsLocalHuman(UnitKind::OtherPlayer));

    for (const UnitKind human : {UnitKind::PlayerOne, UnitKind::HumanPlayer}) {
        CHECK(ProtectedConsumeFlag(true, human, 1) == 0);
        CHECK(SuppressesManaDelta(true, human, -1) && !SuppressesManaDelta(true, human, 1));
        CHECK(ProtectedDurabilityDelta(true, human, -200) == 0);
        CHECK(ProtectedDurabilityDelta(true, human, 500) == 500);
        CHECK(ProtectedDurabilityDelta(true, human, 0) == 0);
        CHECK(ProtectedDurabilityDelta(false, human, -200) == -200);
        CHECK(ProtectedLivesInput(true, human, 2) == 3);
        CHECK(ProtectedArrowAmount(true, human, true, 1) == 0);
        CHECK(ProtectedArrowAmount(true, human, false, 1) == 1);
        CHECK(HeldArrowCount(true, human, true, 3) == kInfiniteArrowCount);
        CHECK(PreservedSkillUse(true, human, 4) && !PreservedSkillUse(true, human, 0));
        CHECK(ScaledWalkMultiplier(2, human, 1.0f) == 2.0f);
        CHECK(ScaledDamageTaken(50, human, 100) == 50);
        CHECK(MultipliedDamage(10, human, 50) == 50);
    }
    CHECK(ProtectedDurabilityDelta(true, UnitKind::OtherPlayer, -200) == -200);
    CHECK(ScaledDamageTaken(50, UnitKind::OtherPlayer, 100) == 100);
    CHECK(ScaledWalkMultiplier(2, UnitKind::Other, 1.0f) == 1.0f);

    runtime_cheats_set_slot_human(MaskHumanSlot);
    g_human_mask = 0xf;
    runtime_cheats_start(Bit(Cheat::InfiniteDurability), 1);
    for (const FakeGame& human : humans) {
        CHECK(DurabilityWear(human, -1000) == 0);
        CHECK(DurabilityWear(human, 700) == 700);
        CHECK(DurabilityWear(human, 0) == 0);
    }
    CHECK(DurabilityWear(enemy, -1000) == -1000 && DurabilityWear(npc, -1000) == -1000);
    g_human_mask = 0x1;
    for (int slot = 1; slot < 4; ++slot) {
        CHECK(DurabilityWear(humans[slot], -1000) == -1000);
    }
    runtime_cheats_start(Bit(Cheat::InfiniteAllyDurability), 1);
    for (int slot = 1; slot < 4; ++slot) {
        CHECK(DurabilityWear(humans[slot], -1000) == 0);
    }
    CHECK(DurabilityWear(humans[0], -1000) == -1000);
    g_human_mask = 0xf;
    for (int slot = 1; slot < 4; ++slot) {
        CHECK(DurabilityWear(humans[slot], -1000) == -1000);
    }

    runtime_cheats_start(Bit(Cheat::InfiniteHealth), 1);
    for (FakeGame& human : humans) {
        GuestRegs hit = human.DamageRegs(50);
        HealthDamageHook(&hit);
        CHECK(hit.rcx == 0);
    }
    g_human_mask = 0x1;
    for (int slot = 1; slot < 4; ++slot) {
        GuestRegs hit = humans[slot].DamageRegs(50);
        HealthDamageHook(&hit);
        CHECK(hit.rcx == 50);
    }
    runtime_cheats_start(Bit(Cheat::InfiniteAllyHealth), 1);
    g_human_mask = 0xf;
    for (int slot = 1; slot < 4; ++slot) {
        GuestRegs hit = humans[slot].DamageRegs(50);
        HealthDamageHook(&hit);
        CHECK(hit.rcx == 50);
    }
    g_human_mask = 0x1;
    for (int slot = 1; slot < 4; ++slot) {
        GuestRegs hit = humans[slot].DamageRegs(50);
        HealthDamageHook(&hit);
        CHECK(hit.rcx == 0);
    }

    runtime_cheats_start(Bit(Cheat::InfiniteMana), 1);
    g_human_mask = 0xf;
    for (const FakeGame& human : humans) {
        GuestRegs cast{};
        cast.rdi = human.Unit();
        cast.rcx = 1;
        ManaCostHook(&cast);
        CHECK(cast.rcx == 0);
        GuestRegs drain{};
        drain.rdi = human.Unit();
        drain.rsi = static_cast<uint32_t>(-1);
        ManaDrainHook(&drain);
        CHECK(drain.skip == 1);
    }
    g_human_mask = 0x1;
    GuestRegs ally_cast{};
    ally_cast.rdi = humans[2].Unit();
    ally_cast.rcx = 1;
    ManaCostHook(&ally_cast);
    CHECK(ally_cast.rcx == 1);

    runtime_cheats_start(Bit(Cheat::InfiniteLives), 1);
    g_human_mask = 0xf;
    for (const FakeGame& human : humans) {
        GuestRegs respawn{};
        respawn.r13 = human.Unit();
        respawn.rax = 2;
        LivesHook(&respawn);
        CHECK(respawn.rax == 3);
    }
    g_human_mask = 0x1;
    GuestRegs ally_respawn{};
    ally_respawn.r13 = humans[1].Unit();
    ally_respawn.rax = 2;
    LivesHook(&ally_respawn);
    CHECK(ally_respawn.rax == 2);

    runtime_cheats_start(Bit(Cheat::InfiniteArrows), 1);
    g_human_mask = 0xf;
    for (const FakeGame& human : humans) {
        GuestRegs shot{};
        shot.rdi = human.Owner();
        shot.rsi = 1;
        ArrowHook(&shot);
        CHECK(shot.rsi == 0);
    }
    g_human_mask = 0x1;
    GuestRegs ally_shot{};
    ally_shot.rdi = humans[1].Owner();
    ally_shot.rsi = 1;
    ArrowHook(&ally_shot);
    CHECK(ally_shot.rsi == 1);

    runtime_cheats_start(Bit(Cheat::InfiniteSkillPoints), 1);
    g_human_mask = 0xf;
    alignas(16) uint8_t record[0x100] = {};
    const uint16_t points = 30;
    std::memcpy(record + kSkillPointsOffset, &points, sizeof(points));
    for (uint64_t slot = 0; slot < 4; ++slot) {
        GuestRegs buy{};
        buy.r12 = slot;
        buy.r13 = 20;
        buy.r14 = reinterpret_cast<uint64_t>(record);
        SkillPointsHook(&buy);
        CHECK(static_cast<uint16_t>(buy.r13) == 30);
    }
    runtime_cheats_set_slot_human(nullptr);
    runtime_cheats_start(0, 1);

    RefillRound round;
    CHECK(!round.Expired(100000) && !round.HasServed(0));
    for (int32_t slot = 0; slot < 4; ++slot) {
        CHECK(!round.Served(slot, 0x1000 + slot));
        round.MarkServed(slot, 0x1000 + slot, 1000);
        CHECK(round.Served(slot, 0x1000 + slot) && round.HasServed(slot));
    }
    CHECK(!round.Expired(1100));
    CHECK(!round.Served(2, 0x2002));
    CHECK(round.Served(7, 1));
    CHECK(round.Expired(1000 + RefillRound::kWindowMs));
    round.Reset();
    CHECK(!round.Expired(5000) && !round.Served(0, 0x1000));
}

// Worn gear in the fake unit's equipment list, as the game's own list functions would hand it out.
struct FakeEquipment {
    alignas(16) uint8_t bag[0x354] = {};
    uint32_t empty_mask = 0;
    uint64_t list = 0;
    int set_calls = 0;
    int32_t last_value = 0;
};
FakeEquipment g_equipment;

uint8_t GUEST_HOOK_ABI FakeEquipmentCount(uint64_t) {
    return g_equipment.bag[0x352];
}

uint64_t GUEST_HOOK_ABI FakeEquipmentItem(uint64_t list, int32_t index) {
    if (index < 0 || index >= g_equipment.bag[0x352] || (g_equipment.empty_mask & (1u << index)) != 0) {
        return 0;
    }
    return list + uint64_t(index) * 0x7c + 0x10;
}

uint8_t GUEST_HOOK_ABI FakeIsGear(uint64_t item) {
    return *reinterpret_cast<const uint8_t*>(item + 0x50);
}

void GUEST_HOOK_ABI FakeSetDurability(uint64_t list, int32_t index, int32_t value) {
    ++g_equipment.set_calls;
    g_equipment.last_value = value;
    FakeGame::Store<int32_t>(reinterpret_cast<uint8_t*>(list) + uint64_t(index) * 0x7c + 0x10 + kItemDurabilityOffset, value);
}

void UseFakeEquipment() {
    SetGuestFunctions({FakeIsDead, FakeRefillFunction, nullptr, nullptr, nullptr, FakeEquipmentCount, FakeEquipmentItem,
                       FakeIsGear, FakeSetDurability});
}

// Gives the unit an equipment list with `count` slots (owner and bag set, as once the player's gear exists).
void GiveEquipment(FakeGame& game, uint8_t count) {
    g_equipment.bag[0x352] = count;
    uint8_t* list = game.unit + kUnitEquipmentOffset;
    FakeGame::Store<uint64_t>(list + kEquipmentOwnerOffset, game.Owner());
    FakeGame::Store<uint64_t>(list + kEquipmentBagOffset, reinterpret_cast<uint64_t>(g_equipment.bag));
    g_equipment.list = reinterpret_cast<uint64_t>(list);
}

uint8_t* Slot(FakeGame& game, uint32_t slot) {
    return game.unit + kUnitEquipmentOffset + slot * 0x7c + 0x10;
}

void SetItem(FakeGame& game, uint32_t slot, int32_t current, int32_t maximum, bool equipped = true, bool gear = true) {
    uint8_t* item = Slot(game, slot);
    FakeGame::Store<uint32_t>(item + kItemFlagsOffset, equipped ? kItemEquippedFlag : 0);
    FakeGame::Store<int32_t>(item + kItemDurabilityOffset, current);
    FakeGame::Store<int32_t>(item + kItemMaxDurabilityOffset, maximum);
    item[0x50] = gear ? 1 : 0;
}

int32_t Durability(FakeGame& game, uint32_t slot) {
    int32_t value;
    std::memcpy(&value, Slot(game, slot) + kItemDurabilityOffset, sizeof(value));
    return value;
}

// The game's party seats (game +0x80, records at +0xa8): owner +0x21e0 (-1 empty, 0 local, 1 remote), flags +0x21e4.
alignas(16) uint8_t g_seat_party[0xa8 + 4 * 0x23b0];
alignas(16) uint8_t g_seat_game[0x100];

uint64_t GUEST_HOOK_ABI SeatGameContext(uint64_t) {
    return reinterpret_cast<uint64_t>(g_seat_game);
}

void SetSeat(int slot, int32_t owner, uint32_t flags) {
    uint8_t* seat = g_seat_party + 0xa8 + slot * 0x23b0;
    FakeGame::Store<int32_t>(seat + 0x21e0, owner);
    FakeGame::Store<uint32_t>(seat + 0x21e4, flags);
}

// A local player 2 to 4 is human only while the game's seat says a local player controls it; a pad alone proves nothing.
void TestSeatOwnership() {
    FakeGame player1(true, 0);
    FakeGame others[3] = {FakeGame(true, 1), FakeGame(true, 2), FakeGame(true, 3)};
    std::memset(g_seat_party, 0, sizeof(g_seat_party));
    for (int slot = 0; slot < 4; ++slot) {
        SetSeat(slot, -1, 0);
    }
    SetSeat(0, 0, 0);
    FakeGame::Store<uint64_t>(g_seat_game + 0x80, reinterpret_cast<uint64_t>(g_seat_party));
    GuestFunctions functions{};
    functions.game_context = SeatGameContext;
    SetGuestFunctions(functions);
    runtime_cheats_set_slot_human(runtime_cheat_seat_human);
    const auto human = [](const FakeGame& game) {
        runtime_cheats_start(Bit(Cheat::InfiniteDurability), 1);
        const bool player = DurabilityWear(game, -1000) == 0;
        runtime_cheats_start(Bit(Cheat::InfiniteAllyDurability), 1);
        const bool ally = DurabilityWear(game, -1000) == 0;
        CHECK(player != ally); // exactly one of the two cheats covers a player-shaped unit
        return player;
    };

    // Before Player 1's first tick the seats are unknown: only Player 1 is human.
    SetSeat(1, 0, 0);
    CHECK(runtime_cheat_slot_human(0) == 1 && runtime_cheat_slot_human(1) == 0 && !human(others[0]));
    runtime_cheats_start(0, 1);
    GuestRegs tick = TickRegs(player1);
    PlayerTickHook(&tick);
    CHECK(human(player1));

    for (int slot = 1; slot < 4; ++slot) {
        const FakeGame& unit = others[slot - 1];
        SetSeat(slot, -1, 0); // an AI ally in the slot; a connected pad whose player never joined changes no seat
        CHECK(runtime_cheat_slot_human(slot) == 0 && !human(unit));
        SetSeat(slot, 0, 1); // a seat no local player controls
        CHECK(runtime_cheat_slot_human(slot) == 0 && !human(unit));
        SetSeat(slot, 1, 3); // a remote player's seat
        CHECK(runtime_cheat_slot_human(slot) == 0 && !human(unit));
        SetSeat(slot, 0, 0); // the local player joined: human at once
        CHECK(runtime_cheat_slot_human(slot) == 1 && human(unit));
        // The game keeps a joined player's seat when the pad disconnects, and so does the classification.
        CHECK(runtime_cheat_slot_human(slot) == 1 && human(unit));
    }

    // A mixed party: Player 2 human, Player 3 an AI ally, Player 4 empty.
    SetSeat(1, 0, 0);
    SetSeat(2, -1, 0);
    SetSeat(3, -1, 0);
    CHECK(human(others[0]) && !human(others[1]) && !human(others[2]));

    // A new game object forgets the seats until Player 1 ticks again.
    SetGuestFunctions(functions);
    CHECK(runtime_cheat_slot_human(1) == 0);
    PlayerTickHook(&tick);
    CHECK(runtime_cheat_slot_human(1) == 1);

    runtime_cheats_set_slot_human(nullptr);
    SetGuestFunctions(GuestFunctions{});
    runtime_cheats_start(0, 1);
}

void TestDurabilityRefill() {
    CHECK(NeedsDurabilityRefill(kItemEquippedFlag, 835, 1000));
    CHECK(!NeedsDurabilityRefill(kItemEquippedFlag, 1000, 1000) && !NeedsDurabilityRefill(kItemEquippedFlag, 1200, 1200));
    CHECK(!NeedsDurabilityRefill(0, 835, 1000));                       // not worn
    CHECK(!NeedsDurabilityRefill(kItemEquippedFlag, 835, -1));         // no durability
    CHECK(!NeedsDurabilityRefill(kItemEquippedFlag, 835, 0));
    CHECK(!NeedsDurabilityRefill(kItemEquippedFlag, -5, 1000));        // not a durability value
    CHECK(NeedsDurabilityRefill(kItemEquippedFlag, 0, 100000));        // broken gear is restored too

    FakeGame player1(true, 0), player2(true, 1), enemy(false, 0);
    UseFakeEquipment();
    g_equipment = {};
    g_refill = {};
    const int durability = int(Cheat::InfiniteDurability);
    const auto tick = [](const FakeGame& game) {
        GuestRegs regs = TickRegs(game);
        PlayerTickHook(&regs);
    };

    // Off -> On: one piece, then several with their own maximums, an empty slot and invalid items.
    GiveEquipment(player1, 3);
    SetItem(player1, 0, 835, 1000);
    runtime_cheats_start(0, 1);
    tick(player1);
    CHECK(Durability(player1, 0) == 835 && g_equipment.set_calls == 0); // nothing asked, nothing touched
    runtime_cheat_toggle(durability);
    tick(player1);
    CHECK(Durability(player1, 0) == 1000 && g_equipment.set_calls == 1 && g_equipment.last_value == 1000);

    g_equipment = {};
    GiveEquipment(player1, 10);
    SetItem(player1, 0, 835, 1000);
    SetItem(player1, 1, 400, 500);
    SetItem(player1, 2, 1200, 1200);
    SetItem(player1, 3, 77, 100000); // a real stored value, 100 times the displayed one
    SetItem(player1, 4, 300, 900);   // empty slot below
    g_equipment.empty_mask = 1u << 4;
    SetItem(player1, 5, 300, 900, true, false);  // not gear
    SetItem(player1, 6, 300, 900, false, true);  // not worn
    SetItem(player1, 7, 300, -1);                // no durability
    SetItem(player1, 8, -4, 900);                // invalid value
    SetItem(player1, 9, 1000, 1000);
    runtime_cheats_start(0, 1);
    runtime_cheat_toggle(durability);
    tick(player1);
    CHECK(Durability(player1, 0) == 1000 && Durability(player1, 1) == 500 && Durability(player1, 2) == 1200);
    CHECK(Durability(player1, 3) == 100000);
    CHECK(Durability(player1, 4) == 300 && Durability(player1, 5) == 300 && Durability(player1, 6) == 300);
    CHECK(Durability(player1, 7) == 300 && Durability(player1, 8) == -4 && Durability(player1, 9) == 1000);
    CHECK(g_equipment.set_calls == 3); // slots 0, 1 and 3; slots 2 and 9 are already at their maximum
    CHECK(runtime_cheat_refills_pending() == 0);

    // Only once: damage after the refill stays, however many ticks follow; so does a repeated tick.
    FakeGame::Store<int32_t>(Slot(player1, 0) + kItemDurabilityOffset, 640);
    for (int i = 0; i < 60; ++i) {
        tick(player1);
    }
    CHECK(Durability(player1, 0) == 640 && g_equipment.set_calls == 3);

    // On -> Off changes nothing; Off -> On refills again.
    runtime_cheat_toggle(durability);
    tick(player1);
    CHECK(Durability(player1, 0) == 640 && g_equipment.set_calls == 3 && runtime_cheat_refills_pending() == 0);
    runtime_cheat_toggle(durability);
    tick(player1);
    CHECK(Durability(player1, 0) == 1000);

    // A piece worn later while the cheat stays On is not repaired; toggling Off and On restores it.
    FakeGame::Store<int32_t>(Slot(player1, 1) + kItemDurabilityOffset, 250);
    SetItem(player1, 4, 120, 800);
    g_equipment.empty_mask = 0;
    for (int i = 0; i < 10; ++i) {
        tick(player1);
    }
    CHECK(Durability(player1, 4) == 120 && Durability(player1, 1) == 250);
    runtime_cheat_toggle(durability);
    runtime_cheat_toggle(durability);
    tick(player1);
    CHECK(Durability(player1, 4) == 800 && Durability(player1, 1) == 500);

    // Players 2 to 4, NPCs and enemies are never refilled, and the request waits for Player 1.
    FakeGame::Store<int32_t>(Slot(player1, 0) + kItemDurabilityOffset, 600);
    GiveEquipment(player2, 2);
    SetItem(player2, 0, 100, 1000);
    runtime_cheats_start(0, 1);
    runtime_cheat_toggle(durability);
    const int calls = g_equipment.set_calls;
    tick(player2);
    tick(enemy);
    CHECK(Durability(player2, 0) == 100 && g_equipment.set_calls == calls);
    CHECK(runtime_cheat_refills_pending() == Bit(Cheat::InfiniteDurability));
    tick(player1);
    CHECK(Durability(player1, 0) == 1000 && Durability(player2, 0) == 100);

    // With a human Player 2 the request stays open until their unit has ticked, and repairs both once.
    FakeGame::Store<int32_t>(Slot(player1, 0) + kItemDurabilityOffset, 600);
    runtime_cheats_set_slot_human(MaskHumanSlot);
    g_human_mask = 0x3;
    runtime_cheats_start(0, 1);
    runtime_cheat_toggle(durability);
    tick(enemy);
    tick(player1);
    CHECK(Durability(player1, 0) == 1000 && Durability(player2, 0) == 100);
    CHECK(runtime_cheat_refills_pending() == Bit(Cheat::InfiniteDurability));
    tick(player2);
    CHECK(Durability(player2, 0) == 1000 && runtime_cheat_refills_pending() == 0);
    const int served_calls = g_equipment.set_calls;
    FakeGame::Store<int32_t>(Slot(player2, 0) + kItemDurabilityOffset, 700);
    tick(player1);
    tick(player2);
    CHECK(Durability(player2, 0) == 700 && g_equipment.set_calls == served_calls); // only once

    // Player 2 served while Player 1's gear does not exist yet: the window does not drop Player 1's refill.
    GuestFunctions timed{FakeIsDead, FakeRefillFunction, nullptr, nullptr, nullptr, FakeEquipmentCount, FakeEquipmentItem,
                         FakeIsGear, FakeSetDurability};
    timed.now_ms = FakeNow;
    SetGuestFunctions(timed);
    FakeGame unready(true, 0);
    SetItem(unready, 0, 300, 1000);
    SetItem(player2, 0, 100, 1000);
    runtime_cheats_start(0, 1);
    runtime_cheat_toggle(durability);
    g_now_ms = 5000;
    tick(player2);
    CHECK(Durability(player2, 0) == 1000);
    g_now_ms += 4 * RefillRound::kWindowMs;
    tick(unready);
    tick(player2);
    CHECK(Durability(unready, 0) == 300 && runtime_cheat_refills_pending() == Bit(Cheat::InfiniteDurability));
    GiveEquipment(unready, 1);
    tick(unready);
    CHECK(Durability(unready, 0) == 1000 && runtime_cheat_refills_pending() == 0);
    UseFakeEquipment();
    g_now_ms = 1000;
    runtime_cheats_set_slot_human(nullptr);

    // Enabled before Player 1's gear exists (the launcher's value, or the menu): it waits, then runs once.
    FakeGame late(true, 0);
    SetItem(late, 0, 300, 1000);
    runtime_cheats_start(Bit(Cheat::InfiniteDurability), 1);
    CHECK(runtime_cheat_refills_pending() == Bit(Cheat::InfiniteDurability));
    for (int i = 0; i < 30; ++i) {
        tick(late);
    }
    CHECK(Durability(late, 0) == 300 && runtime_cheat_refills_pending() == Bit(Cheat::InfiniteDurability));
    g_equipment = {};
    GiveEquipment(late, 1);
    tick(late);
    CHECK(Durability(late, 0) == 1000 && runtime_cheat_refills_pending() == 0);
    FakeGame::Store<int32_t>(Slot(late, 0) + kItemDurabilityOffset, 900);
    tick(late);
    CHECK(Durability(late, 0) == 900);

    // Enabled and disabled again before Player 1 exists: cancelled.
    FakeGame later(true, 0);
    GiveEquipment(later, 1);
    SetItem(later, 0, 300, 1000);
    runtime_cheats_start(0, 1);
    runtime_cheat_toggle(durability);
    runtime_cheat_toggle(durability);
    tick(later);
    CHECK(Durability(later, 0) == 300 && runtime_cheat_refills_pending() == 0);

    // Nothing is kept between ticks: a new Player 1 unit at other addresses is refilled by a new request.
    runtime_cheat_toggle(durability);
    tick(later);
    CHECK(Durability(later, 0) == 1000);
    FakeGame replacement(true, 0);
    GiveEquipment(replacement, 1);
    SetItem(replacement, 0, 10, 50);
    runtime_cheat_toggle(durability);
    runtime_cheat_toggle(durability);
    tick(replacement);
    CHECK(Durability(replacement, 0) == 50);

    // Without the game's item functions (or in a wrong build) nothing is called and the request waits.
    SetGuestFunctions({FakeIsDead, FakeRefillFunction});
    g_equipment.set_calls = 0;
    runtime_cheats_start(Bit(Cheat::InfiniteDurability), 1);
    SetItem(later, 0, 5, 50);
    tick(later);
    CHECK(g_equipment.set_calls == 0 && runtime_cheat_refills_pending() == Bit(Cheat::InfiniteDurability));
    runtime_cheats_start(0, 1);
    SetGuestFunctions({nullptr, nullptr});
}

void TestRefillOnEnable() {
    // The plan: what is filled, and what stays pending.
    RefillPlan plan = PlanRefill(true, true, kSorceressClass, false);
    CHECK(plan.fill_health && plan.fill_mana && plan.take_health && plan.take_mana);
    plan = PlanRefill(true, true, kWizardClass, false);
    CHECK(plan.fill_mana);
    plan = PlanRefill(true, true, 0, false); // a Fighter has no mana: the request is dropped, health still fills
    CHECK(plan.fill_health && !plan.fill_mana && plan.take_mana);
    plan = PlanRefill(false, true, kElfClass, false);
    CHECK(!plan.fill_health && !plan.fill_mana && plan.take_mana && !plan.take_health);
    plan = PlanRefill(true, true, kSorceressClass, true); // dead: everything waits for the revive
    CHECK(!plan.fill_health && !plan.fill_mana && !plan.take_health && !plan.take_mana);

    SetGuestFunctions(ManaFunctions(true));
    FakeGame player1(true, 0), player2(true, 1), enemy(false, 0);
    player1.SetClass(kSorceressClass);
    player2.SetClass(kSorceressClass);

    // Nothing pending: the tick does nothing, whatever the unit.
    g_refill = {};
    runtime_cheats_start(0, 1);
    GuestRegs regs = TickRegs(player1);
    PlayerTickHook(&regs);
    CHECK(g_refill.calls == 0);

    // Off -> On from the menu: one refill of Player 1's unit, mana only, never lowering anything.
    runtime_cheat_toggle(int(Cheat::InfiniteMana));
    regs = TickRegs(player2);
    PlayerTickHook(&regs);
    regs = TickRegs(enemy);
    PlayerTickHook(&regs);
    CHECK(g_refill.calls == 0); // Players 2 to 4 and everything else are never refilled
    CHECK(runtime_cheat_refills_pending() == Bit(Cheat::InfiniteMana));
    regs = TickRegs(player1);
    PlayerTickHook(&regs);
    CHECK(g_refill.calls == 1 && g_refill.unit == player1.Unit());
    CHECK(g_refill.health == 0 && g_refill.mana == 1 && g_refill.only_below_max == 1);
    CHECK(runtime_cheat_refills_pending() == 0);
    PlayerTickHook(&regs); // every following tick: nothing
    PlayerTickHook(&regs);
    CHECK(g_refill.calls == 1);

    // On -> Off leaves everything as it is; Off -> On refills again.
    runtime_cheat_toggle(int(Cheat::InfiniteMana));
    PlayerTickHook(&regs);
    CHECK(g_refill.calls == 1);
    runtime_cheat_toggle(int(Cheat::InfiniteMana));
    PlayerTickHook(&regs);
    CHECK(g_refill.calls == 2 && g_refill.health == 0 && g_refill.mana == 1);

    // A launcher value that is already On refills once, when Player 1's unit first ticks.
    g_refill = {};
    runtime_cheats_start(Bit(Cheat::InfiniteMana), 1);
    FakeGame fighter(true, 0);
    fighter.SetClass(0);
    regs = TickRegs(fighter);
    PlayerTickHook(&regs);
    CHECK(g_refill.calls == 0 && runtime_cheat_refills_pending() == 0); // no mana class: dropped, nothing filled
    runtime_cheats_start(Bit(Cheat::InfiniteMana), 1);
    g_refill.dead = true;
    regs = TickRegs(player1);
    PlayerTickHook(&regs);
    CHECK(g_refill.calls == 0 && runtime_cheat_refills_pending() != 0); // dead: it waits
    g_refill.dead = false;
    PlayerTickHook(&regs);
    CHECK(g_refill.calls == 1 && runtime_cheat_refills_pending() == 0);

    // The unit is validated before anything is read through it: an empty pointer or a unit without an owner is skipped.
    runtime_cheats_start(Bit(Cheat::InfiniteMana), 1);
    g_refill.calls = 0;
    regs = TickRegs(player1);
    regs.rdi = 0;
    PlayerTickHook(&regs);
    FakeGame orphan(true, 0);
    FakeGame::Store<uint64_t>(orphan.unit + kUnitOwnerOffset, 0);
    regs = TickRegs(orphan);
    PlayerTickHook(&regs);
    CHECK(g_refill.calls == 0 && runtime_cheat_refills_pending() != 0);

    // Without the game's functions (hooks not installed) nothing is called.
    SetGuestFunctions({nullptr, nullptr});
    regs = TickRegs(player1);
    PlayerTickHook(&regs);
    CHECK(g_refill.calls == 0);
    SetGuestFunctions(ManaFunctions(true));
    runtime_cheats_start(0, 1);
    SetGuestFunctions({nullptr, nullptr});
}

void TestAllyRefill() {
    SetGuestFunctions(ManaFunctions(true));
    FakeGame player1(true, 0), ally(true, 1), fighter(true, 2), human2(true, 1), enemy(false, 0);
    ally.SetClass(kSorceressClass);
    fighter.SetClass(0);
    human2.SetClass(kSorceressClass);
    for (FakeGame* game : {&player1, &ally, &fighter, &human2}) {
        FakeGame::Store<int32_t>(game->unit + kUnitHpOffset, 500);
    }

    const auto tick = [](const FakeGame& game) {
        GuestRegs regs = TickRegs(game);
        PlayerTickHook(&regs);
    };

    g_refill = {};
    runtime_cheats_start(0, 1);
    tick(ally);
    CHECK(g_refill.calls == 0);

    // Infinite Ally Mana fills a mana-using ally, keeps it full and leaves other classes alone.
    runtime_cheats_start(Bit(Cheat::InfiniteAllyMana), 1);
    tick(ally);
    CHECK(g_refill.calls == 1 && g_refill.unit == ally.Unit() && g_refill.health == 0 && g_refill.mana == 1);
    tick(ally);
    CHECK(g_refill.calls == 2 && g_refill.mana == 1);
    tick(fighter);
    tick(player1);
    runtime_cheats_set_slot_human(FakeHumanSlot);
    tick(human2);
    runtime_cheats_set_slot_human(nullptr);
    tick(enemy);
    CHECK(g_refill.calls == 2);

    // A dead ally is not filled, whether the game reports death or HP is already zero.
    g_refill.dead = true;
    tick(ally);
    CHECK(g_refill.calls == 2);
    g_refill.dead = false;
    FakeGame::Store<int32_t>(ally.unit + kUnitHpOffset, 0);
    tick(ally);
    CHECK(g_refill.calls == 2);
    FakeGame::Store<int32_t>(ally.unit + kUnitHpOffset, 500);

    runtime_cheats_start(0, 1);
    tick(ally);
    CHECK(g_refill.calls == 2);

    SetGuestFunctions(GuestFunctions{});
    g_refill = {};
}

int32_t Hp(const FakeGame& game) {
    return FakeGame::Load<int32_t>(game.unit + kUnitHpOffset);
}

void SetHp(FakeGame& game, int32_t hp) {
    FakeGame::Store<int32_t>(game.unit + kUnitHpOffset, hp);
}

GuestFunctions HealthFunctions() {
    GuestFunctions functions;
    functions.is_dead = FakeIsDead;
    functions.refill = FakeRefillFunction;
    functions.now_ms = FakeNow;
    return functions;
}

void TestFrozenHealthModel() {
    FrozenHealth frozen;
    CHECK(frozen.Hold(0, 1, 734, 1000) == 734);
    CHECK(frozen.Hold(0, 1, 500, 1016) == 734); // damage is put back
    CHECK(frozen.Hold(0, 1, 900, 1032) == 734); // so is healing
    CHECK(frozen.Hold(1, 2, 300, 1032) == 300); // each slot has its own snapshot
    CHECK(frozen.Hold(0, 1, 800, 1048) == 734 && frozen.Hold(1, 2, 250, 1048) == 300);
    CHECK(frozen.Hold(0, 9, 640, 1064) == 640); // another unit in the slot: a new snapshot
    CHECK(frozen.Hold(0, 9, 700, 1080) == 640);
    CHECK(frozen.Hold(0, 9, 700, 1080 + FrozenHealth::kStaleMs + 1) == 700); // it stopped ticking: a new snapshot
    CHECK(frozen.Hold(0, 9, 0, 1700) == 0);                                  // dead stays dead
    CHECK(frozen.Hold(0, 9, 55, 1716) == 55);                                // and the revive starts a new snapshot
    CHECK(frozen.Hold(7, 1, 100, 1716) == 100 && frozen.Hold(-1, 1, 100, 1716) == 100); // not a party slot
    frozen.Set(0, 9, 200, 1732);
    CHECK(frozen.Hold(0, 9, 55, 1748) == 200);
    frozen.Clear();
    CHECK(frozen.Hold(0, 9, 77, 1764) == 77);
}

void TestHealthCheats() {
    SetGuestFunctions(HealthFunctions());
    g_refill = {};
    g_now_ms = 1000;
    FakeGame player1(true, 0), ally1(true, 1), ally2(true, 2), human3(true, 3), enemy(false, 0);
    ally1.SetClass(kSorceressClass);
    ally2.SetClass(0);
    human3.SetClass(0);
    const auto tick = [](const FakeGame& game) {
        g_now_ms += 16;
        GuestRegs regs = TickRegs(game);
        PlayerTickHook(&regs);
    };
    const auto frame = [&]() {
        for (const FakeGame* game : {&player1, &ally1, &ally2, &enemy}) {
            tick(*game);
        }
    };
    const auto press = [&](Action action) {
        for (const FakeGame* game : {&ally1, &ally2, &human3}) {
            tick(*game);
        }
        runtime_cheat_action(int(action));
    };
    const auto reset = [&]() {
        SetHp(player1, 734);
        SetHp(ally1, 400);
        SetHp(ally2, 90);
        SetHp(enemy, 900);
        SetHp(human3, 321);
        g_refill.fill_hp = 1000;
    };

    // Off: nothing is held, the game's damage and healing apply.
    runtime_cheats_start(0, 1);
    reset();
    frame();
    SetHp(player1, 100);
    SetHp(ally1, 800);
    frame();
    CHECK(Hp(player1) == 100 && Hp(ally1) == 800);

    // On: each party member keeps the HP it had when the cheat came on; the enemy and a human slot are left alone.
    reset();
    runtime_cheat_toggle(int(Cheat::InfiniteHealth));
    runtime_cheat_toggle(int(Cheat::InfiniteAllyHealth));
    frame();
    SetHp(player1, 10);  // damage
    SetHp(ally1, 1000);  // healing
    SetHp(ally2, 91);    // regeneration
    SetHp(enemy, 5);
    SetHp(human3, 1);
    frame();
    tick(human3);
    CHECK(Hp(player1) == 734 && Hp(ally1) == 400 && Hp(ally2) == 90);
    CHECK(Hp(enemy) == 5);
    FakeGame human1(true, 1);
    human1.SetClass(0);
    SetHp(human1, 600);
    runtime_cheats_set_slot_human(FakeHumanSlot);
    tick(human1);
    SetHp(human1, 20);
    tick(human1);
    runtime_cheats_set_slot_human(nullptr);
    CHECK(Hp(human1) == 600); // a human-controlled slot follows Infinite Health, not the ally cheat

    // A dead member is not brought back, and its revive starts a new snapshot.
    SetHp(ally2, 0);
    frame();
    CHECK(Hp(ally2) == 0);
    SetHp(ally2, 60);
    frame();
    SetHp(ally2, 100);
    frame();
    CHECK(Hp(ally2) == 60);

    // A unit that replaces another in the slot after a gap gets its own snapshot.
    FakeGame replacement(true, 1);
    replacement.SetClass(0);
    SetHp(replacement, 275);
    g_now_ms += 1000;
    tick(replacement);
    SetHp(replacement, 999);
    tick(replacement);
    CHECK(Hp(replacement) == 275);

    // Off: held HP no longer overrides anything.
    runtime_cheat_toggle(int(Cheat::InfiniteHealth));
    runtime_cheat_toggle(int(Cheat::InfiniteAllyHealth));
    SetHp(player1, 10);
    SetHp(ally1, 10);
    frame();
    CHECK(Hp(player1) == 10 && Hp(ally1) == 10);

    // Each toggle freezes only its own side and keeps its own snapshots.
    reset();
    runtime_cheats_start(Bit(Cheat::InfiniteHealth), 1);
    frame();
    SetHp(player1, 5);
    SetHp(ally1, 5);
    frame();
    CHECK(Hp(player1) == 734 && Hp(ally1) == 5);
    runtime_cheats_start(Bit(Cheat::InfiniteAllyHealth), 1);
    reset();
    frame();
    SetHp(player1, 5);
    SetHp(ally1, 5);
    frame();
    CHECK(Hp(player1) == 5 && Hp(ally1) == 400 && Hp(ally2) == 90);
    runtime_cheats_start(Bit(Cheat::InfiniteHealth) | Bit(Cheat::InfiniteAllyHealth), 1);
    reset();
    frame();
    runtime_cheat_toggle(int(Cheat::InfiniteHealth)); // Off clears only Player 1's snapshot
    SetHp(player1, 5);
    SetHp(ally1, 5);
    frame();
    CHECK(Hp(player1) == 5 && Hp(ally1) == 400);
    runtime_cheat_toggle(int(Cheat::InfiniteHealth)); // back On: a new snapshot of the HP it has now
    frame();
    SetHp(player1, 700);
    runtime_cheat_toggle(int(Cheat::InfiniteAllyHealth)); // Off clears only the allies
    SetHp(ally1, 7);
    frame();
    CHECK(Hp(player1) == 5 && Hp(ally1) == 7);
    runtime_cheats_start(0, 1);

    // Fill Health: only Player 1 reaches the max, once; allies, enemies and humans stay.
    reset();
    press(Action::FillHealth);
    frame();
    CHECK(Hp(player1) == 1000 && Hp(ally1) == 400 && Hp(ally2) == 90 && Hp(enemy) == 900);
    SetHp(player1, 50);
    frame();
    CHECK(Hp(player1) == 50); // one press, one run, and nothing stays active

    // Fill Ally Health: only living AI allies; the dead stay dead.
    reset();
    SetHp(ally2, 0);
    press(Action::FillAllyHealth);
    frame();
    CHECK(Hp(player1) == 734 && Hp(ally1) == 1000 && Hp(ally2) == 0 && Hp(enemy) == 900);
    reset();
    press(Action::FillAllyHealth);
    runtime_cheats_set_slot_human(FakeHumanSlot);
    frame(); // slot 1 has a live human controller: not an ally
    runtime_cheats_set_slot_human(nullptr);
    CHECK(Hp(ally1) == 400 && Hp(ally2) == 1000);
    reset();
    press(Action::FillAllyHealth);
    tick(player1);
    CHECK(Hp(human3) == 1000 && Hp(ally1) == 1000 && Hp(ally2) == 1000); // all allies in one call
    reset();

    // Set Low Health: only Player 1, 20% of the max, at least 1, no death.
    press(Action::SetLowHealth);
    frame();
    CHECK(Hp(player1) == 200 && Hp(ally1) == 400 && Hp(ally2) == 90 && Hp(enemy) == 900);
    reset();
    g_refill.fill_hp = 3;
    press(Action::SetLowHealth);
    frame();
    CHECK(Hp(player1) == 1 && Hp(ally1) == 400);
    reset();
    g_refill.fill_hp = 537;
    press(Action::SetLowHealth);
    frame();
    CHECK(Hp(player1) == 107);
    reset();
    SetHp(player1, 0);
    press(Action::SetLowHealth);
    frame();
    CHECK(Hp(player1) == 0);

    // Set Ally Low Health: only living AI allies.
    reset();
    SetHp(ally2, 0);
    press(Action::SetAllyLowHealth);
    frame();
    CHECK(Hp(player1) == 734 && Hp(ally1) == 200 && Hp(ally2) == 0 && Hp(enemy) == 900);
    reset();
    g_refill.fill_hp = 537;
    press(Action::SetAllyLowHealth);
    frame();
    CHECK(Hp(ally1) == 107 && Hp(ally2) == 107 && Hp(human3) == 107 && Hp(player1) == 734 && Hp(enemy) == 900);
    reset();
    g_refill.fill_hp = 3;
    press(Action::SetAllyLowHealth);
    frame();
    CHECK(Hp(ally1) == 1 && Hp(ally2) == 1);

    // Each action retargets only the snapshots of its own toggle.
    runtime_cheats_start(Bit(Cheat::InfiniteHealth) | Bit(Cheat::InfiniteAllyHealth), 1);
    reset();
    frame();
    press(Action::SetLowHealth);
    frame();
    SetHp(player1, 900);
    SetHp(ally1, 900);
    frame();
    CHECK(Hp(player1) == 200 && Hp(ally1) == 400);
    press(Action::SetAllyLowHealth);
    frame();
    SetHp(player1, 5);
    SetHp(ally1, 5);
    frame();
    CHECK(Hp(player1) == 200 && Hp(ally1) == 200 && Hp(ally2) == 200);
    press(Action::FillHealth);
    frame();
    SetHp(player1, 5);
    SetHp(ally1, 5);
    frame();
    CHECK(Hp(player1) == 1000 && Hp(ally1) == 200);
    press(Action::FillAllyHealth);
    frame();
    SetHp(ally1, 5);
    frame();
    CHECK(Hp(ally1) == 1000 && Hp(ally2) == 1000);

    // With only one toggle On the other side's action just changes HP.
    runtime_cheats_start(Bit(Cheat::InfiniteHealth), 1);
    reset();
    frame();
    press(Action::SetAllyLowHealth);
    frame();
    SetHp(ally1, 900);
    frame();
    CHECK(Hp(ally1) == 900);
    runtime_cheats_start(Bit(Cheat::InfiniteAllyHealth), 1);
    reset();
    frame();
    press(Action::FillHealth);
    frame();
    SetHp(player1, 5);
    frame();
    CHECK(Hp(player1) == 5);

    // The press is carried out by Player 1's tick alone, with no later ally tick, and not for a unit gone quiet.
    runtime_cheats_start(0, 1);
    reset();
    press(Action::FillAllyHealth);
    tick(player1);
    CHECK(Hp(ally1) == 1000 && Hp(ally2) == 1000 && Hp(player1) == 734);
    reset();
    press(Action::FillAllyHealth);
    g_now_ms += 1000;
    tick(player1);
    CHECK(Hp(ally1) == 400 && Hp(ally2) == 90);

    // Without the game's functions nothing is written.
    SetGuestFunctions(GuestFunctions{});
    reset();
    press(Action::SetLowHealth);
    tick(player1);
    CHECK(Hp(player1) == 734);

    runtime_cheats_start(0, 1);
    SetGuestFunctions(GuestFunctions{});
    g_refill = {};
}

void TestHookTable() {
    const std::span<const GuestHook> hooks = Hooks();
    CHECK(hooks.size() == 26);
    CHECK(hooks[19].offset == 0x27511 && hooks[19].length == 7); // the experience award
    CHECK(hooks[20].offset == 0x1af0dc && hooks[20].length == 5 && hooks[20].handler == SkillUseHook); // the count decrement
    CHECK(hooks[21].offset == 0x1af110 && hooks[21].length == 5 && hooks[21].handler == SkillUseMirrorHook); // the bag lookup
    CHECK(std::memcmp(hooks[21].original, "\xe8\x4b\x38\xe7\xff", 5) == 0); // a call, ahead of the function's epilogue
    CHECK(hooks[22].offset == 0x225f90 && hooks[22].length == 5); // the equipment wear's count decrement
    CHECK(hooks[23].offset == 0x225fb1 && hooks[23].length == 5); // its mirror decrement
    CHECK(hooks[24].offset == 0x8ab24 && hooks[24].length == 12); // the skill budget comparison
    CHECK(hooks[25].offset == 0x29def5 && hooks[25].length == 7);  // the hit's lethal check
    CHECK(kSupportedImage.size == 0x11f8060 && kSupportedImage.entry == 0x54c690);
    for (const GuestHook& hook : hooks) {
        CHECK(hook.length >= GUEST_HOOK_MIN_LENGTH && hook.length <= GUEST_HOOK_MAX_LENGTH);
        CHECK(hook.handler != nullptr && hook.name != nullptr);
        CHECK(hook.offset + hook.length <= kSupportedImage.size);
        CHECK(hook.original[0] != 0xe9); // a tail jump follows an epilogue: the handler would see the caller's registers
    }
    CHECK(hooks[0].offset == 0xd8703 && hooks[1].offset == 0xd6d70 && hooks[2].offset == 0x345380);
    CHECK(hooks[3].offset == 0x1b06f0 && hooks[4].offset == 0x537e8a && hooks[5].offset == 0x2ea420 && hooks[6].offset == 0xfe183 && hooks[7].offset == 0x2ec7cb);

    const size_t room = hooks.size() * guest_hook_stub_size();
    std::vector<uint8_t> memory(kSupportedImage.size + room, 0x90);
    uint8_t* image = memory.data();
    for (const GuestHook& hook : hooks) {
        std::memcpy(image + hook.offset, hook.original, hook.length);
    }
    size_t bad = 99;
    CHECK(guest_hooks_verify(image, kSupportedImage.size, kSupportedImage.entry, &kSupportedImage, hooks.data(),
                             hooks.size(), &bad) == GUEST_HOOK_OK);
    CHECK(guest_hooks_verify(image, kSupportedImage.size - 1, kSupportedImage.entry, &kSupportedImage, hooks.data(),
                             hooks.size(), &bad) == GUEST_HOOK_WRONG_IMAGE);
    CHECK(guest_hooks_verify(image, kSupportedImage.size, kSupportedImage.entry + 1, &kSupportedImage, hooks.data(),
                             hooks.size(), &bad) == GUEST_HOOK_WRONG_IMAGE);

    // One wrong byte anywhere in any site: refused, that hook named, nothing written.
    for (size_t i = 0; i < hooks.size(); ++i) {
        for (uint8_t at = 0; at < hooks[i].length; ++at) {
            image[hooks[i].offset + at] ^= 0x01;
            const std::vector<uint8_t> before(memory);
            CHECK(guest_hooks_install(image, kSupportedImage.size, kSupportedImage.entry, &kSupportedImage, hooks.data(),
                                      hooks.size(), image + kSupportedImage.size, room, &bad) == GUEST_HOOK_MISMATCH);
            CHECK(bad == i);
            CHECK(before == memory);
            image[hooks[i].offset + at] ^= 0x01;
        }
    }
    // The sites do not overlap each other.
    for (size_t i = 0; i < hooks.size(); ++i) {
        for (size_t j = i + 1; j < hooks.size(); ++j) {
            CHECK(hooks[i].offset + hooks[i].length <= hooks[j].offset ||
                  hooks[j].offset + hooks[j].length <= hooks[i].offset);
        }
    }

    CHECK(guest_hooks_install(image, kSupportedImage.size, kSupportedImage.entry, &kSupportedImage, hooks.data(),
                              hooks.size(), image + kSupportedImage.size, room, &bad) == GUEST_HOOK_OK);
    uint8_t* stubs = image + kSupportedImage.size;
    for (size_t i = 0; i < hooks.size(); ++i) {
        const uint8_t* site = image + hooks[i].offset;
        CHECK(site[0] == 0xe9);
        int32_t rel;
        std::memcpy(&rel, site + 1, 4);
        CHECK(site + 5 + rel == stubs + i * guest_hook_stub_size());
        for (uint8_t at = 5; at < hooks[i].length; ++at) {
            CHECK(site[at] == 0x90);
        }
        const uint8_t* stub = stubs + i * guest_hook_stub_size();
        if (hooks[i].length == 5 && (hooks[i].original[0] == 0xe8 || hooks[i].original[0] == 0xe9)) {
            // A call or jmp rel32 is carried as its absolute target, not as bytes relative to the stub.
            int32_t displacement;
            std::memcpy(&displacement, hooks[i].original + 1, 4);
            const uint64_t target = reinterpret_cast<uint64_t>(site + 5 + displacement);
            bool carried = false;
            for (size_t at = 0; at + 8 <= guest_hook_stub_size() && !carried; ++at) {
                carried = std::memcmp(stub + at, &target, 8) == 0;
            }
            CHECK(carried);
            continue;
        }
        // The replaced bytes live on in the stub, followed by the jump back to the next instruction.
        const uint8_t* found = nullptr;
        for (size_t at = 0; at + hooks[i].length <= guest_hook_stub_size() && !found; ++at) {
            if (std::memcmp(stub + at, hooks[i].original, hooks[i].length) == 0) {
                found = stub + at;
            }
        }
        CHECK(found != nullptr);
        if (found) {
            uint64_t resume;
            std::memcpy(&resume, found + hooks[i].length + 6, 8);
            CHECK(resume == reinterpret_cast<uint64_t>(site + hooks[i].length));
        }
    }
}

// A hook whose bytes do not match is skipped on its own; the others install. A wrong image installs nothing.
void TestPartialInstall() {
    const std::span<const GuestHook> hooks = Hooks();
    const size_t room = hooks.size() * guest_hook_stub_size();
    std::vector<uint8_t> memory(kSupportedImage.size + room, 0x90);
    uint8_t* image = memory.data();
    for (const GuestHook& hook : hooks) {
        std::memcpy(image + hook.offset, hook.original, hook.length);
    }
    const size_t broken = 4;
    image[hooks[broken].offset] ^= 0xff;
    CHECK(runtime_cheat_hooks_install(image, kSupportedImage.size, kSupportedImage.entry, image + kSupportedImage.size,
                                      room) == 1);
    for (size_t i = 0; i < hooks.size(); ++i) {
        const bool patched = image[hooks[i].offset] == 0xe9;
        CHECK(patched == (i != broken));
    }
    CHECK(image[hooks[broken].offset] == (hooks[broken].original[0] ^ 0xff)); // the odd site is left as it was

    std::vector<uint8_t> other(kSupportedImage.size + 4096 + room, 0x90);
    const std::vector<uint8_t> before(other);
    CHECK(runtime_cheat_hooks_install(other.data(), kSupportedImage.size + 4096, kSupportedImage.entry,
                                      other.data() + kSupportedImage.size + 4096, room) == 0);
    CHECK(other == before);

    // Too little room for the stubs installs nothing.
    std::vector<uint8_t> tight(kSupportedImage.size + room, 0x90);
    for (const GuestHook& hook : hooks) {
        std::memcpy(tight.data() + hook.offset, hook.original, hook.length);
    }
    const std::vector<uint8_t> untouched(tight);
    CHECK(runtime_cheat_hooks_install(tight.data(), kSupportedImage.size, kSupportedImage.entry,
                                      tight.data() + kSupportedImage.size, room - 1) == 0);
    CHECK(tight == untouched);
    SetGuestFunctions({nullptr, nullptr});
}

// dcp-cheats-tests --check-image <boot.bin>: the hook table against the real boot image, read-only.
int CheckImage(const char* path) {
    std::ifstream in(path, std::ios::binary);
    auto read64 = [&in]() {
        uint64_t value = 0;
        in.read(reinterpret_cast<char*>(&value), 8);
        return value;
    };
    char magic[8] = {};
    in.read(magic, 8);
    if (!in || std::memcmp(magic, "DCPBOOT1", 8) != 0) {
        std::printf("not a boot image: %s\n", path);
        return 2;
    }
    const uint64_t size = read64(), entry = read64(), segments = read64(), relocations = read64(), imports = read64();
    read64();                             // capabilities
    for (int i = 0; i < 5; ++i) read64(); // procparam, main TLS
    const uint64_t modules = read64();
    for (uint64_t i = 0; i < modules * 7; ++i) read64();
    const uint64_t bindings = read64();
    for (uint64_t i = 0; i < bindings * 3 + segments * 3; ++i) read64();
    in.seekg(static_cast<std::streamoff>(imports * 128 + relocations * 32), std::ios::cur);
    std::vector<uint8_t> image(size);
    in.read(reinterpret_cast<char*>(image.data()), static_cast<std::streamsize>(size));
    if (!in) {
        std::printf("truncated boot image\n");
        return 2;
    }
    const std::span<const GuestHook> hooks = Hooks();
    size_t bad = 0;
    const GuestHookStatus status =
        guest_hooks_verify(image.data(), size, entry, &kSupportedImage, hooks.data(), hooks.size(), &bad);
    std::printf("image 0x%llx entry 0x%llx: %s%s%s\n", static_cast<unsigned long long>(size),
                static_cast<unsigned long long>(entry), guest_hook_status_text(status), status ? " at " : "",
                status ? hooks[bad].name : "");
    if (status != GUEST_HOOK_OK) {
        return 1;
    }
    // The game functions the refills, Add 1,000 Gold and the durability refill call start as the runtime expects.
    const uint8_t get_gold[] = {0x55, 0x48, 0x89, 0xe5, 0x48, 0x8b, 0x07, 0xff, 0x90, 0xd8, 0x00, 0x00, 0x00};
    const uint8_t add_gold[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x48, 0x89, 0xfb};
    if (std::memcmp(image.data() + 0x43d460, get_gold, sizeof(get_gold)) != 0 ||
        std::memcmp(image.data() + 0x43d490, add_gold, sizeof(add_gold)) != 0) {
        std::printf("the gold functions differ\n");
        return 1;
    }
    const struct {
        uint64_t offset;
        std::vector<uint8_t> bytes;
    } item_functions[] = {
        {0x281ba0, {0x48, 0x8b, 0x8f, 0xb8, 0x09, 0x00, 0x00, 0x48, 0x85, 0xc9, 0x74, 0x0b}},
        {0xe3be0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x53, 0x41, 0x89, 0xd6}},
        {0xe3c47, {0xc5, 0xfa, 0x2c, 0x83, 0x08, 0x01, 0x00, 0x00, 0x0f, 0xbf, 0x8b, 0xb8, 0x00, 0x00, 0x00, 0x39, 0xc1, 0x7d, 0x0f,
                   0x31, 0xc9, 0x85, 0xc0, 0x66, 0x0f, 0x4f, 0xc8, 0x66, 0x89, 0x8b, 0xb8, 0x00, 0x00, 0x00}},
        {0x224b40, {0x48, 0x8b, 0x87, 0x10, 0x05, 0x00, 0x00}},
        {0x2251b0, {0x85, 0xf6, 0x78, 0x3b}},
        {0x21d20, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x48, 0x89, 0xfb}},
        {0x225fe0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}},
    };
    for (const auto& function : item_functions) {
        if (std::memcmp(image.data() + function.offset, function.bytes.data(), function.bytes.size()) != 0) {
            std::printf("the game functions differ at 0x%llx\n", static_cast<unsigned long long>(function.offset));
            return 1;
        }
    }
    const auto mana_layout = ReadFillManaLayout(image.data() + 0xe3be0, size - 0xe3be0);
    if (!mana_layout || mana_layout->current != kFakeManaOffset || mana_layout->maximum != kFakeManaMaxOffset) {
        std::printf("the fill function's mana layout differs\n");
        return 1;
    }
    // The level-up helpers Level Up (+1 Level) uses.
    const struct {
        uint64_t offset;
        std::vector<uint8_t> bytes;
    } level_functions[] = {
        {0x83ae0, {0x80, 0xbf, 0x01, 0x01, 0x00, 0x00, 0x00, 0xb8, 0x63, 0x00, 0x00, 0x00}},
        {0x86ee0, {0x80, 0x7f, 0x6f, 0x2d, 0x0f, 0x92, 0xc0}},
        {0x4f950, {0x84, 0xd2, 0xb9, 0xfe, 0x00, 0x00, 0x00, 0xb8, 0x22, 0x00, 0x00, 0x00}},
        {0x2f9da0, {0x40, 0x80, 0xfe, 0xfe, 0xb9, 0xfe, 0x00, 0x00, 0x00, 0x89, 0xfa, 0x0f, 0x42, 0xce}},
        {0x81fe0, {0x48, 0x0f, 0xbe, 0x47, 0x27, 0x48, 0x83, 0xf8, 0x05, 0x77, 0x0b, 0x48, 0x8d, 0x0d}},
        {0x81fb0, {0x40, 0x80, 0xfe, 0xff, 0x75, 0x06, 0x80, 0x7f, 0x27, 0xff, 0x75, 0x0a}},
        {0x82000, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x50, 0x89, 0xcb, 0x49, 0x89, 0xff}},
    };
    for (const auto& function : level_functions) {
        if (std::memcmp(image.data() + function.offset, function.bytes.data(), function.bytes.size()) != 0) {
            std::printf("the level functions differ at 0x%llx\n", static_cast<unsigned long long>(function.offset));
            return 1;
        }
    }
    // The installation on a copy: every site becomes a jump to its own stub, nothing else in the image changes.
    const size_t room = hooks.size() * guest_hook_stub_size();
    std::vector<uint8_t> copy(size + room);
    std::memcpy(copy.data(), image.data(), size);
    if (guest_hooks_install(copy.data(), size, entry, &kSupportedImage, hooks.data(), hooks.size(), copy.data() + size,
                            room, &bad) != GUEST_HOOK_OK) {
        std::printf("installation failed\n");
        return 1;
    }
    size_t changed = 0;
    size_t outside = 0;
    for (size_t i = 0; i < size; ++i) {
        if (copy[i] == image[i]) {
            continue;
        }
        ++changed;
        bool in_site = false;
        for (const GuestHook& hook : hooks) {
            in_site = in_site || (i >= hook.offset && i < hook.offset + hook.length);
        }
        outside += in_site ? 0 : 1;
    }
    std::printf("installed %zu hooks on a copy: %zu bytes changed, %zu outside the sites\n", hooks.size(), changed,
                outside);
    return changed >= hooks.size() && outside == 0 ? 0 : 1;
}

// A fake game function the hook tests run: int f(int a, int b) { return a + b; } with two whole instructions to take.
struct CodeBuffer {
    uint8_t* base = nullptr;
    size_t size = 0;

    explicit CodeBuffer(size_t bytes) : size(bytes) {
#ifdef _WIN32
        base = static_cast<uint8_t*>(VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
#else
        void* p = mmap(nullptr, bytes, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        base = p == MAP_FAILED ? nullptr : static_cast<uint8_t*>(p);
#endif
    }
    ~CodeBuffer() {
#ifdef _WIN32
        if (base) VirtualFree(base, 0, MEM_RELEASE);
#else
        if (base) munmap(base, size);
#endif
    }
};

using AddFunction = int(GUEST_HOOK_ABI*)(int, int);
using ScaleFunction = float(GUEST_HOOK_ABI*)(float, float);
using SumFunction = int(GUEST_HOOK_ABI*)(int, int, int, int, int, int);
using StoreFunction = int(GUEST_HOOK_ABI*)(int*);
using RbxFunction = int(GUEST_HOOK_ABI*)();

int g_hook_calls = 0;
GuestRegs g_seen{};

void GUEST_HOOK_ABI ReplaceSecondOperand(GuestRegs* regs) {
    ++g_hook_calls;
    g_seen = *regs;
    if (static_cast<uint32_t>(regs->rsi) == 7) {
        regs->rsi = 100;
    }
    // Wide vector work with aligned stack slots: it fails unless the stub left the stack 16-byte aligned, and it
    // overwrites xmm0-xmm7, which the stub must give back.
    volatile __m128 a = _mm_set1_ps(1.0f), b = _mm_set1_ps(2.0f), c = _mm_set1_ps(3.0f), d = _mm_set1_ps(4.0f);
    volatile __m128 sum = _mm_add_ps(_mm_add_ps(a, b), _mm_add_ps(c, d));
    (void)sum;
}

void GUEST_HOOK_ABI ClobberRegisters(GuestRegs*) {
    ++g_hook_calls;
    asm volatile("xor %%r8d, %%r8d; xor %%r9d, %%r9d; xor %%r10d, %%r10d; stc" ::: "r8", "r9", "r10", "cc");
}

void GUEST_HOOK_ABI SkipWhenFive(GuestRegs* regs) {
    ++g_hook_calls;
    g_seen = *regs;
    if (*reinterpret_cast<int*>(regs->rdi) == 5) {
        regs->skip = 1;
        regs->rax = 7;
    }
}

void TestNativeHooks() {
    constexpr uint32_t kImageSize = 0x1000;
    CodeBuffer memory(0x4000);
    CHECK(memory.base != nullptr);
    if (!memory.base) {
        return;
    }
    uint8_t* image = memory.base;
    uint8_t* stubs = memory.base + 0x2000;
    const uint8_t add_function[] = {0x8d, 0x04, 0x37, 0x83, 0xc0, 0x00, 0xc3}; // lea eax,[rdi+rsi]; add eax,0; ret
    const uint8_t scale_function[] = {0xf3, 0x0f, 0x59, 0xc1, 0x90, 0xc3};    // mulss xmm0,xmm1; nop; ret
    std::memcpy(image + 0x100, add_function, sizeof(add_function));
    std::memcpy(image + 0x200, scale_function, sizeof(scale_function));
    const uint8_t pristine_add[sizeof(add_function)] = {0x8d, 0x04, 0x37, 0x83, 0xc0, 0x00, 0xc3};

    const uint8_t sum_code[] = {0x44, 0x89, 0xc0, 0x44, 0x01, 0xc8, 0xc3}; // mov eax,r8d; add eax,r9d; ret
    std::memcpy(image + 0x300, sum_code, sizeof(sum_code));
    const SumFunction sum_function = reinterpret_cast<SumFunction>(image + 0x300);
    CHECK(sum_function(0, 0, 0, 0, 20, 22) == 42);
    const uint8_t store_code[] = {0xc7, 0x07, 0x01, 0x00, 0x00, 0x00, 0x31, 0xc0, 0xc3}; // mov [rdi],1; xor eax,eax; ret
    std::memcpy(image + 0x400, store_code, sizeof(store_code));
    const StoreFunction store = reinterpret_cast<StoreFunction>(image + 0x400);
    const uint8_t rbx_code[] = {0x89, 0xd8, 0x90, 0x90, 0x90, 0xc3}; // mov eax,ebx; nop x3; ret
    std::memcpy(image + 0x500, rbx_code, sizeof(rbx_code));
    const RbxFunction read_rbx = reinterpret_cast<RbxFunction>(image + 0x500);
    const AddFunction add = reinterpret_cast<AddFunction>(image + 0x100);
    const ScaleFunction scale = reinterpret_cast<ScaleFunction>(image + 0x200);
    CHECK(add(1, 7) == 8);

    GuestHook hooks[5] = {};
    hooks[0].name = "add";
    hooks[0].offset = 0x100;
    hooks[0].length = 6;
    std::memcpy(hooks[0].original, add_function, 6);
    hooks[0].handler = ReplaceSecondOperand;
    hooks[1].name = "scale";
    hooks[1].offset = 0x200;
    hooks[1].length = 5;
    std::memcpy(hooks[1].original, scale_function, 5);
    hooks[1].handler = ReplaceSecondOperand;
    hooks[2].name = "sum";
    hooks[2].offset = 0x300;
    hooks[2].length = 6;
    std::memcpy(hooks[2].original, sum_code, 6);
    hooks[2].handler = ClobberRegisters;
    hooks[3].name = "store";
    hooks[3].offset = 0x400;
    hooks[3].length = 6;
    std::memcpy(hooks[3].original, store_code, 6);
    hooks[3].handler = SkipWhenFive;
    hooks[4].name = "rbx";
    hooks[4].offset = 0x500;
    hooks[4].length = 5;
    std::memcpy(hooks[4].original, rbx_code, 5);
    hooks[4].handler = ReplaceSecondOperand;
    const GuestImageId id{kImageSize, 0x40};
    size_t bad = 99;

    // Wrong version: size or entry differs; nothing is written.
    CHECK(guest_hooks_verify(image, kImageSize + 1, 0x40, &id, hooks, 5, &bad) == GUEST_HOOK_WRONG_IMAGE);
    CHECK(guest_hooks_verify(image, kImageSize, 0x41, &id, hooks, 5, &bad) == GUEST_HOOK_WRONG_IMAGE);
    CHECK(guest_hooks_verify(image, kImageSize, 0x40, &id, hooks, 5, &bad) == GUEST_HOOK_OK);

    // Original bytes that do not match: refused, naming the hook, and the image is left alone.
    {
        GuestHook broken[5] = {hooks[0], hooks[1], hooks[2], hooks[3], hooks[4]};
        broken[1].original[2] ^= 0xff;
        uint8_t before[0x300];
        std::memcpy(before, image, sizeof(before));
        CHECK(guest_hooks_install(image, kImageSize, 0x40, &id, broken, 5, stubs, 0x1000, &bad) == GUEST_HOOK_MISMATCH);
        CHECK(bad == 1);
        CHECK(std::memcmp(before, image, sizeof(before)) == 0);
        CHECK(add(1, 7) == 8);
    }
    // Overlapping sites, a site outside the image, a patch too short or without a handler, a stub area too small.
    {
        GuestHook overlap[2] = {hooks[0], hooks[0]};
        overlap[1].offset = 0x103;
        std::memcpy(overlap[1].original, add_function + 3, 4);
        overlap[1].length = 5;
        CHECK(guest_hooks_verify(image, kImageSize, 0x40, &id, overlap, 2, &bad) == GUEST_HOOK_MISMATCH ||
              guest_hooks_verify(image, kImageSize, 0x40, &id, overlap, 2, &bad) == GUEST_HOOK_OVERLAP);
        GuestHook same[2] = {hooks[0], hooks[0]};
        CHECK(guest_hooks_verify(image, kImageSize, 0x40, &id, same, 2, &bad) == GUEST_HOOK_OVERLAP && bad == 1);
        GuestHook outside = hooks[0];
        outside.offset = kImageSize - 2;
        CHECK(guest_hooks_verify(image, kImageSize, 0x40, &id, &outside, 1, &bad) == GUEST_HOOK_OUT_OF_RANGE);
        GuestHook shorter = hooks[0];
        shorter.length = 4;
        CHECK(guest_hooks_verify(image, kImageSize, 0x40, &id, &shorter, 1, &bad) == GUEST_HOOK_BAD_HOOK);
        GuestHook longer = hooks[0];
        longer.length = GUEST_HOOK_MAX_LENGTH + 1;
        CHECK(guest_hooks_verify(image, kImageSize, 0x40, &id, &longer, 1, &bad) == GUEST_HOOK_BAD_HOOK);
        GuestHook idle = hooks[0];
        idle.handler = nullptr;
        CHECK(guest_hooks_verify(image, kImageSize, 0x40, &id, &idle, 1, &bad) == GUEST_HOOK_BAD_HOOK);
        CHECK(guest_hooks_install(image, kImageSize, 0x40, &id, hooks, 5, stubs, guest_hook_stub_size() * 2, &bad) ==
              GUEST_HOOK_NO_ROOM);
        CHECK(std::memcmp(image + 0x100, pristine_add, sizeof(pristine_add)) == 0);
    }

    // The installed hooks: the jump, the nops, and the replaced bytes in the stub.
    CHECK(guest_hooks_install(image, kImageSize, 0x40, &id, hooks, 5, stubs, 0x1000, &bad) == GUEST_HOOK_OK);
    CHECK(image[0x100] == 0xe9);
    CHECK(image[0x105] == 0x90 && image[0x106] == 0xc3); // the sixth byte is a nop, the return is untouched
    int32_t rel;
    std::memcpy(&rel, image + 0x101, 4);
    CHECK(image + 0x105 + rel == stubs);
    CHECK(image[0x200] == 0xe9 && image[0x205] == 0xc3);
    CHECK(std::memcmp(stubs + guest_hook_stub_size() - 1, "\xcc", 1) == 0); // unused stub bytes trap

    // The behavior: the handler runs, may change the arguments, and everything else survives.
    g_hook_calls = 0;
    CHECK(add(1, 2) == 3);
    CHECK(g_hook_calls == 1);
    CHECK(static_cast<uint32_t>(g_seen.rdi) == 1 && static_cast<uint32_t>(g_seen.rsi) == 2);
    CHECK(add(5, 7) == 105); // the handler replaced the second argument
    CHECK(g_hook_calls == 2);
    CHECK(add(-3, 3) == 0);
    CHECK(scale(1.5f, 4.0f) == 6.0f); // the float arguments survived the handler's vector work
    CHECK(g_hook_calls == 4);

    // Caller-saved registers the handler overwrites come back as they were.
    CHECK(sum_function(1, 2, 3, 4, 20, 22) == 42);
    CHECK(g_hook_calls == 5);

    // A handler at a function's first instruction may return for it, or let it run: the replaced instruction runs.
    int cell = 0;
    CHECK(store(&cell) == 0 && cell == 1);
    cell = 5;
    CHECK(store(&cell) == 7 && cell == 5);
    CHECK(g_hook_calls == 7);

    // The callee-saved registers reach the handler too (the hooked code keeps its locals behind rbp).
    const int rbx_value = read_rbx();
    CHECK(static_cast<int>(g_seen.rbx) == rbx_value);
    CHECK(g_hook_calls == 8);

    // A replaced call or jmp rel32 still reaches its target from the stub. Skipping a call goes on after it; skipping a
    // tail jmp returns to the caller.
    const uint8_t callee[] = {0xc7, 0x07, 0x09, 0x00, 0x00, 0x00, 0xb8, 0x03, 0x00, 0x00, 0x00, 0xc3}; // mov [rdi],9; mov eax,3; ret
    std::memcpy(image + 0x700, callee, sizeof(callee));
    const auto relative = [&](uint32_t from, uint8_t opcode, uint8_t* out) {
        const int32_t distance = int32_t(0x700) - int32_t(from + 5);
        out[0] = opcode;
        std::memcpy(out + 1, &distance, 4);
    };
    uint8_t caller[9];
    relative(0x600, 0xe8, caller);
    const uint8_t add_one_ret[] = {0x83, 0xc0, 0x01, 0xc3}; // add eax,1; ret
    std::memcpy(caller + 5, add_one_ret, sizeof(add_one_ret));
    std::memcpy(image + 0x600, caller, sizeof(caller));
    uint8_t tail[5];
    relative(0x800, 0xe9, tail);
    std::memcpy(image + 0x800, tail, sizeof(tail));
    GuestHook relocated[2] = {};
    relocated[0] = {"call", 0x600, 5, {}, SkipWhenFive};
    std::memcpy(relocated[0].original, caller, 5);
    relocated[1] = {"tail jmp", 0x800, 5, {}, SkipWhenFive};
    std::memcpy(relocated[1].original, tail, 5);
    CHECK(guest_hooks_install(image, kImageSize, 0x40, &id, relocated, 2, stubs + 0x1000, 0x1000, &bad) == GUEST_HOOK_OK);
    const StoreFunction call_site = reinterpret_cast<StoreFunction>(image + 0x600);
    const StoreFunction tail_site = reinterpret_cast<StoreFunction>(image + 0x800);
    cell = 0;
    CHECK(call_site(&cell) == 4 && cell == 9);
    cell = 5;
    CHECK(call_site(&cell) == 8 && cell == 5);
    cell = 0;
    CHECK(tail_site(&cell) == 3 && cell == 9);
    cell = 5;
    CHECK(tail_site(&cell) == 7 && cell == 5);
    CHECK(g_hook_calls == 12);
}

GuestRegs g_probes[3]{};

void GUEST_HOOK_ABI ProbeCountSite(GuestRegs* regs) {
    g_probes[0] = *regs;
}
void GUEST_HOOK_ABI ProbeBagSite(GuestRegs* regs) {
    g_probes[1] = *regs;
}
void GUEST_HOOK_ABI ProbeTailSite(GuestRegs* regs) {
    g_probes[2] = *regs;
}

// Reduced replica of the skill-item use function: CUSA10454 1.00 bag load, lookup, epilogue and tail jump, called
// from a caller that keeps its own r12.
struct SkillUseReplica {
    static constexpr uint32_t kDecrement = 0x100, kLookup = 0x140, kFunction = 0x200, kCaller = 0x300;
    static constexpr uint32_t kCountSite = kFunction + 0x23, kBagSite = kFunction + 0x32, kTailSite = kFunction + 0x4c;
    using Caller = uint64_t(GUEST_HOOK_ABI*)(uint64_t owner, uint32_t slot, uint64_t item, uint64_t caller_r12);

    CodeBuffer memory{0x4000};

    SkillUseReplica() {
        if (!memory.base) return;
        uint8_t* image = memory.base;
        // inc byte [rdi+0x50] (calls); cmp byte [rdi+0x4c],0; je; dec byte [rdi+0x4c]; ret
        const uint8_t decrement[] = {0xfe, 0x47, 0x50, 0x80, 0x7f, 0x4c, 0x00, 0x74, 0x03, 0xfe, 0x4f, 0x4c, 0xc3};
        const uint8_t lookup[] = {0x48, 0x63, 0xce, 0x31, 0xc0, 0x48, 0x6b, 0xd1, 0x54, 0x48,
                                  0x01, 0xfa, 0x83, 0xf9, 0x0a, 0x48, 0x0f, 0x42, 0xc2, 0xc3};
        const uint8_t function[] = {
            0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x53, // push rbp, r15, r14, r12, rbx
            0x49, 0x89, 0xfc,                                                 // mov r12,rdi: the owner
            0x41, 0x89, 0xf6,                                                 // mov r14d,esi: the slot
            0x48, 0x89, 0xd3,                                                 // mov rbx,rdx: the item
            0x4c, 0x8b, 0xbf, 0xb8, 0x09, 0x00, 0x00,                         // mov r15,[rdi+0x9b8]: the unit
            0xbe, 0x01, 0x00, 0x00, 0x00, 0x48, 0x89, 0xdf,                   // mov esi,1; mov rdi,rbx
            0xe8, 0, 0, 0, 0,                                                 // call decrement (the count site)
            0x49, 0x8b, 0xbf, 0xf8, 0x06, 0x00, 0x00, 0x44, 0x89, 0xf6,       // mov rdi,[r15+0x6f8]; mov esi,r14d
            0xe8, 0, 0, 0, 0,                                                 // call lookup (the bag site)
            0x48, 0x85, 0xc0, 0x74, 0x15, 0xbe, 0x01, 0x00, 0x00, 0x00, 0x48, 0x89, 0xc7,
            0x5b, 0x41, 0x5c, 0x41, 0x5e, 0x41, 0x5f, 0x5d,                   // the epilogue gives r12 back
            0xe9, 0, 0, 0, 0,                                                 // jmp decrement (tail jump, not hooked)
            0x5b, 0x41, 0x5c, 0x41, 0x5e, 0x41, 0x5f, 0x5d, 0xc3};
        // push r12; mov r12,rcx; call function; mov rax,r12; pop r12; ret
        const uint8_t caller[] = {0x41, 0x54, 0x49, 0x89, 0xcc, 0xe8, 0, 0, 0, 0, 0x4c, 0x89, 0xe0, 0x41, 0x5c, 0xc3};
        std::memcpy(image + kDecrement, decrement, sizeof(decrement));
        std::memcpy(image + kLookup, lookup, sizeof(lookup));
        std::memcpy(image + kFunction, function, sizeof(function));
        std::memcpy(image + kCaller, caller, sizeof(caller));
        Branch(kCountSite, kDecrement);
        Branch(kBagSite, kLookup);
        Branch(kTailSite, kDecrement);
        Branch(kCaller + 5, kFunction);
    }
    void Branch(uint32_t at, uint32_t target) {
        const int32_t distance = int32_t(target) - int32_t(at + 5);
        std::memcpy(memory.base + at + 1, &distance, 4);
    }
    bool Install(std::initializer_list<std::pair<uint32_t, GuestHookHandler>> sites) {
        std::vector<GuestHook> hooks;
        for (const auto& [offset, handler] : sites) {
            GuestHook hook{"site", offset, 5, {}, handler};
            std::memcpy(hook.original, memory.base + offset, 5);
            hooks.push_back(hook);
        }
        const GuestImageId id{0x1000, 0x40};
        size_t bad = 0;
        return guest_hooks_install(memory.base, 0x1000, 0x40, &id, hooks.data(), hooks.size(), memory.base + 0x2000,
                                   0x1000, &bad) == GUEST_HOOK_OK;
    }
    uint64_t Run(const FakeGame& owner, uint32_t slot, uint8_t* item, uint64_t caller_r12) const {
        return reinterpret_cast<Caller>(memory.base + kCaller)(owner.Owner(), slot, reinterpret_cast<uint64_t>(item),
                                                               caller_r12);
    }
};

// At the tail jump the epilogue has already given r12 back to the caller; at the bag lookup r12 is still the owner.
void TestSkillUseSites() {
    FakeGame player1(true, 0), ally(true, 1), enemy(false, 0);
    alignas(16) uint8_t item[kBagItemSize] = {};
    alignas(16) uint8_t bag[kEquipmentSlotLimit * kBagItemSize] = {};
    for (FakeGame* game : {&player1, &ally, &enemy}) {
        FakeGame::Store<uint64_t>(game->unit + kUnitEquipmentOffset + kEquipmentBagOffset, reinterpret_cast<uint64_t>(bag));
    }
    constexpr uint32_t kSlot = 3;
    uint8_t* const record = bag + kSlot * kBagItemSize;
    const auto reset = [&](uint8_t uses) {
        std::memset(item, 0, sizeof(item));
        std::memset(bag, 0, sizeof(bag));
        item[kItemUsesOffset] = uses;
        record[kItemUsesOffset] = uses;
    };
    constexpr size_t kCalls = 0x50; // the replica decrement counts its calls here

    SkillUseReplica probed;
    CHECK(probed.memory.base != nullptr);
    if (!probed.memory.base) return;
    CHECK(probed.Install({{SkillUseReplica::kCountSite, ProbeCountSite},
                          {SkillUseReplica::kBagSite, ProbeBagSite},
                          {SkillUseReplica::kTailSite, ProbeTailSite}}));
    reset(5);
    std::memset(g_probes, 0, sizeof(g_probes));
    CHECK(probed.Run(player1, kSlot, item, kUnreadable) == kUnreadable);
    CHECK(g_probes[0].r12 == player1.Owner() && g_probes[0].rdi == reinterpret_cast<uint64_t>(item));
    CHECK(g_probes[1].r12 == player1.Owner() && g_probes[1].rdi == reinterpret_cast<uint64_t>(bag) &&
          static_cast<uint32_t>(g_probes[1].rsi) == kSlot);
    CHECK(g_probes[2].r12 == kUnreadable && g_probes[2].rdi == reinterpret_cast<uint64_t>(record)); // the caller's r12
    CHECK(item[kItemUsesOffset] == 4 && record[kItemUsesOffset] == 4);

    const std::span<const GuestHook> table = Hooks();
    SkillUseReplica replica;
    CHECK(replica.memory.base != nullptr);
    if (!replica.memory.base) return;
    CHECK(replica.Install({{SkillUseReplica::kCountSite, table[20].handler}, {SkillUseReplica::kBagSite, table[21].handler}}));
    const auto run = [&](const FakeGame& owner, uint8_t uses, uint32_t slot = kSlot, uint64_t caller_r12 = kUnreadable) {
        reset(uses);
        return replica.Run(owner, slot, item, caller_r12) == caller_r12; // the caller's r12 survives either way
    };

    // The caller's r12 is unreadable throughout: a handler that read it would end the test process.
    runtime_cheats_start(0, 1);
    CHECK(run(player1, 5) && item[kItemUsesOffset] == 4 && record[kItemUsesOffset] == 4);
    runtime_cheats_start(Bit(Cheat::InfiniteSkillUses), 1);
    CHECK(run(player1, 5) && item[kItemUsesOffset] == 5 && record[kItemUsesOffset] == 5);
    CHECK(item[kCalls] == 0 && record[kCalls] == 0); // both decrements skipped
    CHECK(run(player1, 1) && item[kItemUsesOffset] == 1 && record[kItemUsesOffset] == 1);
    CHECK(run(player1, 0) && item[kCalls] == 1 && record[kCalls] == 1); // empty: both run as the game's
    CHECK(run(ally, 5) && item[kItemUsesOffset] == 4 && record[kItemUsesOffset] == 4);
    CHECK(run(enemy, 5) && item[kItemUsesOffset] == 4 && record[kItemUsesOffset] == 4);
    CHECK(run(player1, 5, kEquipmentSlotLimit) && item[kItemUsesOffset] == 5 && record[kCalls] == 0); // no record found
    // A caller r12 that is a readable Player 1 owner does not stand in for the enemy that uses the item.
    CHECK(run(enemy, 5, kSlot, player1.Owner()) && item[kItemUsesOffset] == 4 && record[kItemUsesOffset] == 4);
    CHECK(run(player1, 5, kSlot, enemy.Owner()) && item[kItemUsesOffset] == 5 && record[kItemUsesOffset] == 5);
    runtime_cheats_start(Bit(Cheat::InfiniteAllySkillUses), 1);
    CHECK(run(ally, 5) && item[kItemUsesOffset] == 5 && record[kItemUsesOffset] == 5);
    CHECK(run(player1, 5) && item[kItemUsesOffset] == 4 && record[kItemUsesOffset] == 4);
    CHECK(run(enemy, 5) && item[kItemUsesOffset] == 4 && record[kItemUsesOffset] == 4);
    runtime_cheats_start(0, 1);
}

// Infinite Arrows holds Player 1's Elf at 10 from the next tick on, whatever the count was; Off lets the count go.
void TestArrowHold() {
    FakeGame elf(true, 0), fighter(true, 0), player2(true, 1), enemy(false, 0);
    fighter.SetClass(0);
    const auto tick = [](const FakeGame& game) {
        GuestRegs regs = TickRegs(game);
        PlayerTickHook(&regs);
    };
    const auto set = [](FakeGame& game, int32_t value) { FakeGame::Store<int32_t>(game.owner + kArrowCountOffset, value); };
    const auto count = [](const FakeGame& game) { return TestMemory{}.S32(game.Owner() + kArrowCountOffset); };

    SetGuestFunctions({nullptr, nullptr});
    runtime_cheats_start(Bit(Cheat::InfiniteArrows), 1); // the launcher's On: from the first tick
    for (const int32_t start : {0, 1, 5, 10}) {
        set(elf, start);
        tick(elf);
        CHECK(count(elf) == 10);
    }
    set(elf, 15); // a pickup while the cheat is On does not stay
    tick(elf);
    CHECK(count(elf) == 10);

    runtime_cheats_start(0, 1); // the menu's On: the same at the next tick
    set(elf, 1);
    tick(elf);
    CHECK(count(elf) == 1);
    runtime_cheat_toggle(int(Cheat::InfiniteArrows));
    tick(elf);
    CHECK(count(elf) == 10);
    runtime_cheat_toggle(int(Cheat::InfiniteArrows)); // Off: nothing is forced, the game's count stands
    set(elf, 3);
    tick(elf);
    CHECK(count(elf) == 3);

    runtime_cheats_start(Bit(Cheat::InfiniteArrows), 1); // only Player 1's Elf: other players, classes and enemies keep theirs
    set(player2, 1);
    set(fighter, 2);
    set(enemy, 4);
    tick(player2);
    tick(fighter);
    tick(enemy);
    CHECK(count(player2) == 1 && count(fighter) == 2 && count(enemy) == 4);
    runtime_cheats_start(0, 1);
}

// Damage Taken: the saved value, the menu's cycle (0% is a value), the rule and the hook on the damage function.
void TestDamageTaken() {
    CHECK(kDamageTakenOff == 100 && std::string(kDamageTakenKey) == "cheat_damage_taken");
    CHECK(DamageTakenFromSaved("0") == 0 && DamageTakenFromSaved("75") == 75);
    CHECK(DamageTakenFromSaved("") == 100 && DamageTakenFromSaved("60") == 100);
    CHECK(ListedDamageTaken(25) == 25 && ListedDamageTaken(30) == 100);
    CHECK(NextDamageTaken(100) == 75 && NextDamageTaken(25) == 0 && NextDamageTaken(0) == 100);
    CHECK(std::string(DamageTakenLabel(100)) == "100%" && std::string(DamageTakenLabel(0)) == "0%");

    CHECK(ScaledDamageTaken(50, UnitKind::PlayerOne, 100) == 50);
    CHECK(ScaledDamageTaken(25, UnitKind::PlayerOne, 100) == 25);
    CHECK(ScaledDamageTaken(0, UnitKind::PlayerOne, 100) == 0);
    CHECK(ScaledDamageTaken(100, UnitKind::PlayerOne, 100) == 100);
    CHECK(ScaledDamageTaken(25, UnitKind::PlayerOne, 1) == 1);   // a hit still lands
    CHECK(ScaledDamageTaken(50, UnitKind::PlayerOne, -30) == -30); // a heal
    CHECK(ScaledDamageTaken(50, UnitKind::OtherPlayer, 100) == 100);
    CHECK(ScaledDamageTaken(50, UnitKind::Other, 100) == 100);
    CHECK(ScaledDamageTaken(75, UnitKind::PlayerOne, INT32_MAX) == static_cast<int32_t>(int64_t{INT32_MAX} * 75 / 100));

    SetCheats(false, false);
    FakeGame player1(true, 0), player2(true, 1), enemy(false, 0);
    const auto damage = [&](FakeGame& unit, int32_t amount) {
        GuestRegs regs = unit.DamageRegs(amount);
        HealthDamageHook(&regs);
        return static_cast<int32_t>(regs.rcx);
    };
    runtime_cheats_start(0, 1, 1, 100);
    CHECK(damage(player1, 50) == 50);
    runtime_cheats_start(0, 1, 1, 50);
    CHECK(damage(player1, 50) == 25 && damage(player1, -30) == -30);
    CHECK(damage(player2, 50) == 50 && damage(enemy, 50) == 50);
    runtime_cheats_start(0, 1, 1, 0);
    CHECK(runtime_cheat_damage_taken() == 0 && damage(player1, 50) == 0);

    // Cycling to 0% and on: 0 is a real value here, not "follows the launcher".
    runtime_cheats_start(0, 1, 1, 25);
    CHECK(runtime_cheat_damage_taken_cycle() == 0 && runtime_cheat_damage_taken() == 0);
    CHECK(runtime_cheat_damage_taken_cycle() == 100 && runtime_cheat_damage_taken() == 100);
    runtime_cheats_start(0, 1, 1, 30);
    CHECK(runtime_cheat_damage_taken() == 100);

    runtime_cheats_set_online(1);
    runtime_cheats_start(0, 1, 1, 0);
    CHECK(runtime_cheat_damage_taken() == 100 && runtime_cheat_damage_taken_cycle() == 100 && damage(player1, 50) == 50);
    runtime_cheats_set_online(0);
    runtime_cheats_start(0, 1, 1, 100);
    SetCheats(false, false);
}

// Damage Multiplier: the saved value, the menu's cycle, the rule and the hook on the damage function.
void TestDamageMultiplier() {
    CHECK(kDamageMultiplierOff == 1 && std::string(kDamageMultiplierKey) == "cheat_damage_multiplier");
    CHECK(std::string(kDamageMultiplierKey) != kDamageTakenKey && kDamageTakenOff == 100 && kMovementSpeedOff == 1);
    CHECK(DamageMultiplierFromSaved("100") == 100 && DamageMultiplierFromSaved("") == 1 && DamageMultiplierFromSaved("3") == 1);
    CHECK(ListedDamageMultiplier(10) == 10 && ListedDamageMultiplier(7) == 1);
    CHECK(NextDamageMultiplier(1) == 2 && NextDamageMultiplier(10) == 100 && NextDamageMultiplier(100) == 1);
    CHECK(std::string(DamageMultiplierLabel(1)) == "Off" && std::string(DamageMultiplierLabel(100)) == "100x");

    // Only a loss outside the party is scaled, and it stops at the int32 maximum.
    CHECK(MultipliedDamage(2, UnitKind::Other, 50) == 100);
    CHECK(MultipliedDamage(100, UnitKind::Other, 50) == 5000);
    CHECK(MultipliedDamage(1, UnitKind::Other, 50) == 50);
    CHECK(MultipliedDamage(100, UnitKind::PlayerOne, 50) == 50);
    CHECK(MultipliedDamage(100, UnitKind::OtherPlayer, 50) == 50);
    CHECK(MultipliedDamage(100, UnitKind::Other, -30) == -30); // a heal
    CHECK(MultipliedDamage(100, UnitKind::Other, 0) == 0);
    CHECK(MultipliedDamage(100, UnitKind::Other, INT32_MAX / 100) == INT32_MAX / 100 * 100);
    CHECK(MultipliedDamage(100, UnitKind::Other, INT32_MAX / 100 + 1) == INT32_MAX);
    CHECK(MultipliedDamage(2, UnitKind::Other, INT32_MAX) == INT32_MAX);

    // The HP the target gets before the game's own hit, which then takes it to hp - amount * multiplier.
    for (const int multiplier : {2, 5, 10, 100}) {
        CHECK(MultipliedHpBeforeHit(multiplier, UnitKind::Other, 100000, 20) == 100000 - 20 * (multiplier - 1));
    }
    CHECK(MultipliedHpBeforeHit(1, UnitKind::Other, 200, 22) == 200);    // Off
    CHECK(MultipliedHpBeforeHit(10, UnitKind::Other, 200, 20) == 20);    // exactly lethal: the hit empties it
    CHECK(MultipliedHpBeforeHit(100, UnitKind::Other, 200, 22) == 22);   // overkill
    CHECK(MultipliedHpBeforeHit(100, UnitKind::Other, 200, 500) == 200); // the game's hit already kills
    CHECK(MultipliedHpBeforeHit(100, UnitKind::Other, 1, 1) == 1);       // HP 1
    CHECK(MultipliedHpBeforeHit(2, UnitKind::Other, 2, 1) == 1);         // HP 2, exactly lethal at 2x
    CHECK(MultipliedHpBeforeHit(2, UnitKind::Other, 3, 1) == 2);         // HP 3 survives 2x at 1
    CHECK(MultipliedHpBeforeHit(100, UnitKind::Other, 0, 50) == 0);      // already empty
    CHECK(MultipliedHpBeforeHit(100, UnitKind::Other, -5, 50) == -5);
    CHECK(MultipliedHpBeforeHit(100, UnitKind::Other, 200, 0) == 200);   // no damage
    CHECK(MultipliedHpBeforeHit(100, UnitKind::Other, 200, -30) == 200); // a heal
    CHECK(MultipliedHpBeforeHit(100, UnitKind::PlayerOne, 200, 22) == 200);
    CHECK(MultipliedHpBeforeHit(100, UnitKind::OtherPlayer, 200, 22) == 200);
    CHECK(MultipliedHpBeforeHit(100, UnitKind::Other, INT32_MAX, 1) == INT32_MAX - 99);
    CHECK(MultipliedHpBeforeHit(100, UnitKind::Other, INT32_MAX, INT32_MAX / 100 + 1) == INT32_MAX / 100 + 1);
    CHECK(MultipliedHpBeforeHit(2, UnitKind::Other, INT32_MAX, INT32_MAX) == INT32_MAX);
    CHECK(MultipliedHpBeforeHit(100, UnitKind::Other, 1000000, 9999) == 1000000 - 9999 * 99);

    // A target the game holds at 1 HP: the hit stops there and is never the lethal one.
    bool held = true;
    for (const int multiplier : {1, 2, 5, 10, 100}) {
        for (const int32_t hp : {1, 2, 3, 99, 100, 200, 5000, INT32_MAX}) {
            for (const int32_t attack : {1, 2, 22, 199, 200, 201, 1000000, INT32_MAX}) {
                const int32_t amount = std::min(attack, hp - 1);
                const int64_t wanted = std::max<int64_t>(1, int64_t(hp) - int64_t(amount) * multiplier);
                const int32_t before = MultipliedHpBeforeHit(multiplier, UnitKind::Other, hp, amount, 1);
                const int32_t hit = DamageAboveFloor(MultipliedDamage(multiplier, UnitKind::Other, amount), amount, hp, 1);
                held = held && int64_t(before) - amount == wanted && before <= hp && hit < hp && hit >= amount;
            }
        }
    }
    CHECK(held && DamageAboveFloor(500, 50, 100, 0) == 500 && DamageAboveFloor(500, 200, 100, 1) == 200);

    // The game's rules after the hooks, against the policy: HP ends at max(0, hp - amount * multiplier), the hit that
    // empties HP is the one the lethal check calls lethal, and that hit crosses from above 0 to 0 itself.
    bool consistent = true;
    for (const int multiplier : {1, 2, 5, 10, 100}) {
        for (const int32_t hp : {1, 2, 3, 99, 100, 200, 5000, INT32_MAX}) {
            for (const int32_t amount : {1, 2, 22, 39, 100, 199, 200, 201, 1000000, INT32_MAX}) {
                const int64_t wanted = std::max<int64_t>(0, int64_t(hp) - int64_t(amount) * multiplier);
                const int32_t before = MultipliedHpBeforeHit(multiplier, UnitKind::Other, hp, amount);
                const int64_t after = std::max<int64_t>(0, int64_t(before) - amount);
                const bool lethal_reaction = hp <= MultipliedDamage(multiplier, UnitKind::Other, amount);
                const bool death_callback = before > 0 && int64_t(before) - amount <= 0;
                consistent = consistent && after == wanted && lethal_reaction == (wanted == 0) &&
                             death_callback == (wanted == 0) && before >= 1 && before <= hp;
            }
        }
    }
    CHECK(consistent);

    SetCheats(false, false);
    FakeGame player1(true, 0), player2(true, 1), enemy(false, 0);
    // The damage hook on a target with `hp`: the amount the game goes on with, and the HP it subtracts it from.
    struct Hit {
        int32_t amount, hp;
    };
    const auto damage = [&](FakeGame& unit, int32_t hp, int32_t amount) {
        SetHp(unit, hp);
        GuestRegs regs = unit.DamageRegs(amount);
        HealthDamageHook(&regs);
        return Hit{static_cast<int32_t>(regs.rcx), Hp(unit)};
    };
    const auto lethal_check = [&](FakeGame& unit, int32_t amount) {
        GuestRegs regs{};
        regs.rax = static_cast<uint32_t>(amount);
        regs.r15 = unit.Owner();
        LethalCheckHook(&regs);
        return static_cast<int32_t>(regs.rax);
    };
    const auto same = [](Hit hit, int32_t amount, int32_t hp) { return hit.amount == amount && hit.hp == hp; };

    runtime_cheats_start(0, 1, 1, 100, 1);
    CHECK(same(damage(enemy, 200, 50), 50, 200) && lethal_check(enemy, 50) == 50);
    for (const int multiplier : {2, 5, 10, 100}) {
        runtime_cheats_start(0, 1, 1, 100, multiplier);
        CHECK(runtime_cheat_damage_multiplier() == multiplier);
        CHECK(same(damage(enemy, 100000, 50), 50, 100000 - 50 * (multiplier - 1)));
        CHECK(lethal_check(enemy, 50) == 50 * multiplier);
    }
    // The game's own amount goes on to every later consumer; only HP and the lethal check see the multiplier.
    runtime_cheats_start(0, 1, 1, 100, 100);
    CHECK(same(damage(enemy, 200, 22), 22, 22) && lethal_check(enemy, 22) == 2200);
    CHECK(same(damage(enemy, 2, 1), 1, 1) && lethal_check(enemy, 1) == 100);
    CHECK(same(damage(enemy, 200, INT32_MAX / 2), INT32_MAX / 2, 200) && lethal_check(enemy, INT32_MAX / 2) == INT32_MAX);
    CHECK(same(damage(enemy, 200, -30), -30, 200) && lethal_check(enemy, -30) == -30);
    CHECK(same(damage(enemy, 200, 0), 0, 200) && lethal_check(enemy, 0) == 0);
    CHECK(same(damage(enemy, 0, 50), 50, 0));
    // A hit whose HP change goes as a message does not write HP here, so HP is left for it.
    FakeGame::Store<float>(enemy.frame + 0x300 - 0x15c, 30.0f);
    CHECK(same(damage(enemy, 200, 22), 22, 200));
    FakeGame::Store<float>(enemy.frame + 0x300 - 0x15c, 0.0f);
    CHECK(same(damage(player1, 200, 50), 50, 200) && same(damage(player2, 200, 50), 50, 200)); // Player 1, AI ally
    CHECK(lethal_check(player1, 50) == 50 && lethal_check(player2, 50) == 50);
    runtime_cheats_set_slot_human(FakeHumanSlot);
    CHECK(same(damage(player2, 200, 50), 50, 200) && lethal_check(player2, 50) == 50); // a human Player 2
    runtime_cheats_set_slot_human(nullptr);

    // The freeze of Infinite Health and Infinite Ally Health comes first; the multiplier only reaches enemies.
    runtime_cheats_start(Bit(Cheat::InfiniteHealth), 1, 1, 100, 100);
    CHECK(damage(player1, 200, 50).amount == 0 && same(damage(enemy, 200, 50), 50, 50));
    runtime_cheats_start(Bit(Cheat::InfiniteAllyHealth), 1, 1, 100, 100);
    CHECK(damage(player2, 200, 50).amount == 0 && damage(player1, 200, 50).amount == 50);
    CHECK(same(damage(enemy, 100000, 50), 50, 100000 - 50 * 99));

    // With Damage Taken also set, each setting keeps to its own target.
    runtime_cheats_start(0, 1, 1, 50, 10);
    CHECK(same(damage(player1, 200, 100), 50, 200) && same(damage(enemy, 5000, 100), 100, 4100));
    CHECK(same(damage(player2, 200, 100), 100, 200) && lethal_check(player1, 100) == 100);
    CHECK(damage(player1, 200, -30).amount == -30 && same(damage(enemy, 200, -30), -30, 200));
    runtime_cheats_start(0, 1, 1, 0, 1);
    CHECK(damage(player1, 200, 100).amount == 0 && same(damage(enemy, 200, 100), 100, 200));

    // The menu's change lasts the session, leaves Damage Taken alone, and an unlisted saved value is Off.
    runtime_cheats_start(0, 1, 1, 50, 5);
    CHECK(runtime_cheat_damage_multiplier_cycle() == 10 && runtime_cheat_damage_multiplier() == 10);
    CHECK(runtime_cheat_damage_taken() == 50);
    CHECK(runtime_cheat_damage_taken_cycle() == 25 && runtime_cheat_damage_multiplier() == 10);
    runtime_cheats_start(0, 1, 1, 100, 7);
    CHECK(runtime_cheat_damage_multiplier() == 1);

    // Online Play locks both, whatever was saved or cycled.
    runtime_cheats_set_online(1);
    runtime_cheats_start(Bit(Cheat::InfiniteHealth), 100, 4, 0, 100);
    CHECK(runtime_cheat_damage_multiplier() == 1 && runtime_cheat_damage_multiplier_cycle() == 1);
    CHECK(runtime_cheat_damage_taken() == 100 && runtime_cheat_damage_taken_cycle() == 100);
    CHECK(damage(player1, 200, 50).amount == 50 && same(damage(enemy, 200, 50), 50, 200) &&
          lethal_check(enemy, 50) == 50);
    runtime_cheats_set_online(0);
    runtime_cheats_start(0, 1, 1, 100, 1);
    SetCheats(false, false);
}

// Experience Multiplier: the saved value, the menu's cycle, the award rule and the hook on the award.
void TestExperienceMultiplier() {
    CHECK(kExperienceMultiplierOff == 1);
    CHECK(std::string(kExperienceMultiplierKey) == "cheat_experience_multiplier");
    CHECK(std::string(kExperienceMultiplierName) == "Experience Multiplier");

    // The saved value is the multiplier; 1, or a missing or unknown value, is Off.
    CHECK(ExperienceMultiplierFromSaved("1") == 1 && ExperienceMultiplierFromSaved("2") == 2);
    CHECK(ExperienceMultiplierFromSaved("5") == 5 && ExperienceMultiplierFromSaved("10") == 10);
    CHECK(ExperienceMultiplierFromSaved("100") == 100);
    for (const char* saved : {"", "0", "3", "Off", "2x", "-5", "1000"}) {
        CHECK(ExperienceMultiplierFromSaved(saved) == 1);
    }
    CHECK(ListedExperienceMultiplier(5) == 5 && ListedExperienceMultiplier(3) == 1);
    CHECK(ListedExperienceMultiplier(100) == 100);

    // The menu's order: Off, 2x, 5x, 10x, 100x, and Off again.
    CHECK(NextExperienceMultiplier(1) == 2 && NextExperienceMultiplier(2) == 5);
    CHECK(NextExperienceMultiplier(5) == 10 && NextExperienceMultiplier(10) == 100);
    CHECK(NextExperienceMultiplier(100) == 1);
    CHECK(NextExperienceMultiplier(7) == 2); // unlisted: from Off
    CHECK(std::string(ExperienceMultiplierLabel(1)) == "Off" && std::string(ExperienceMultiplierLabel(2)) == "2x");
    CHECK(std::string(ExperienceMultiplierLabel(5)) == "5x" && std::string(ExperienceMultiplierLabel(10)) == "10x");
    CHECK(std::string(ExperienceMultiplierLabel(100)) == "100x");

    // The award: the gain is multiplied once, with no wrap; a zero or negative gain is left as it is.
    CHECK(MultipliedExperience(1, 100) == 100);
    CHECK(MultipliedExperience(2, 100) == 200);
    CHECK(MultipliedExperience(5, 100) == 500);
    CHECK(MultipliedExperience(10, 100) == 1000);
    CHECK(MultipliedExperience(100, 100) == 10000);
    CHECK(MultipliedExperience(100, 0) == 0 && MultipliedExperience(100, -40) == -40);
    CHECK(MultipliedExperience(2, INT32_MAX / 2) == int64_t{INT32_MAX / 2} * 2);
    CHECK(MultipliedExperience(2, INT32_MAX / 2 + 1) == INT32_MAX);
    CHECK(MultipliedExperience(100, INT32_MAX / 100) == int64_t{INT32_MAX / 100} * 100);
    CHECK(MultipliedExperience(100, INT32_MAX / 100 + 1) == INT32_MAX);
    CHECK(MultipliedExperience(10, int64_t{1} << 40) == INT32_MAX);

    // The menu's change is a difference from the saved value: cycling back to it follows the launcher again.
    SessionExperience session;
    CHECK(session.Effective(5) == 5);
    CHECK(session.Cycle(5) == 10 && session.Effective(5) == 10);
    CHECK(session.Cycle(5) == 100 && session.Cycle(5) == 1 && session.Cycle(5) == 2 && session.Cycle(5) == 5);
    CHECK(session.Effective(5) == 5);

    // The runtime: the saved value starts each session, the menu's cycle changes it, an unlisted saved value is Off.
    runtime_cheats_start(0, 5);
    CHECK(runtime_cheat_experience_multiplier() == 5);
    CHECK(runtime_cheat_experience_cycle() == 10 && runtime_cheat_experience_multiplier() == 10);
    CHECK(runtime_cheat_experience_cycle() == 100 && runtime_cheat_experience_multiplier() == 100);
    runtime_cheats_start(0, 2);
    CHECK(runtime_cheat_experience_multiplier() == 2);
    runtime_cheats_start(0, 3);
    CHECK(runtime_cheat_experience_multiplier() == 1);

    // The award hook changes only the gain the function returns (rax); the character's total is never touched.
    const GuestHook* hook = FindHook("experience");
    CHECK(hook != nullptr && hook->offset == 0x27511 && hook->length == 7);
    GuestRegs award{};
    award.rax = 100;
    award.r12 = 4000;
    runtime_cheats_start(0, 1);
    ExperienceHook(&award);
    CHECK(award.rax == 100);
    for (const int saved : {2, 5, 10, 100}) {
        runtime_cheats_start(0, saved);
        award = {};
        award.rax = 100;
        award.r12 = 4000;
        ExperienceHook(&award);
        CHECK(award.rax == uint64_t(saved) * 100 && award.r12 == 4000);
    }
    // Each award is multiplied on its own: the handler keeps nothing between awards.
    runtime_cheats_start(0, 10);
    award = {};
    award.rax = 100;
    ExperienceHook(&award);
    award.rax = 100;
    ExperienceHook(&award);
    CHECK(award.rax == 1000);
    runtime_cheats_start(0, 1);

    const std::string overlay = ReadSource("gpu/shim/dcp_overlay.cpp");
    CHECK(overlay.find("runtime_cheat_experience_cycle()") != std::string::npos);
    CHECK(ReadSource("launcher/launcher.cpp").find("kExperienceChoices") != std::string::npos);
}

// The Chimera fight trace (DCP-8W3A9L): a world of one game object, its round state, a Chimera's parts and an image that
// holds the class names, all in real memory the handlers read as the game's.
struct TraceMemory {
    template <typename T>
    static T Load(uint64_t address) {
        T value;
        std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
        return value;
    }
    uint64_t U64(uint64_t a) const { return Load<uint64_t>(a); }
    int32_t S32(uint64_t a) const { return Load<int32_t>(a); }
    uint8_t U8(uint64_t a) const { return Load<uint8_t>(a); }
};

std::vector<std::string> g_trace_lines;
int64_t g_trace_now = 1000;
uint64_t g_trace_game = 0;

void CollectTraceLine(const char* line) {
    g_trace_lines.emplace_back(line);
}
int64_t TraceNow() {
    return g_trace_now;
}
uint64_t GUEST_HOOK_ABI TraceGameContext(uint64_t) {
    return g_trace_game;
}

struct TraceWorld {
    alignas(16) uint8_t image[0x400] = {};
    alignas(16) uint8_t game[0x200] = {};
    alignas(16) uint8_t round[0x200] = {};
    alignas(16) uint8_t settings[0x100] = {};
    static constexpr uint32_t kChimera = 0x100, kBody = 0x120, kGoat = 0x140, kSnake = 0x160, kGoblin = 0x180;

    TraceWorld() {
        const char names[][16] = {"DcChimera", "DcChimeraBody", "DcChimeraGoat", "DcChimeraSnake", "DcGoblin"};
        const uint32_t at[] = {kChimera, kBody, kGoat, kSnake, kGoblin};
        for (size_t i = 0; i < 5; ++i) {
            std::memcpy(image + at[i], names[i], 16);
        }
        FakeGame::Store<uint64_t>(game + 0x88, reinterpret_cast<uint64_t>(round));
        FakeGame::Store<uint64_t>(game + 0x120, reinterpret_cast<uint64_t>(settings));
        g_trace_game = reinterpret_cast<uint64_t>(game);
        Place(0x11, 63, 5, true);
    }
    void Place(int32_t round_index, int32_t floor, int32_t room, bool ultimate) {
        FakeGame::Store<int32_t>(round + 0x108, round_index);
        FakeGame::Store<int32_t>(round + 0xa8, floor);
        FakeGame::Store<int32_t>(round + 0xb4, room);
        FakeGame::Store<uint8_t>(settings + 0x89, ultimate ? 1 : 0);
    }
    uint64_t Begin() const { return reinterpret_cast<uint64_t>(image); }
    uint64_t End() const { return reinterpret_cast<uint64_t>(image) + sizeof(image); }
    void Name(FakeGame& game_part, uint32_t at) const {
        FakeGame::Store<uint64_t>(game_part.owner + 0xb8, Begin() + at);
    }
};

void TraceStart(const TraceWorld& world) {
    g_trace_lines.clear();
    g_trace_now = 1000;
    GuestFunctions functions{};
    functions.now_ms = TraceNow;
    functions.game_context = TraceGameContext;
    SetGuestFunctions(functions);
    ConfigureBossTrace(world.Begin(), world.End(), CollectTraceLine);
}

size_t TraceCount(const std::string& text) {
    size_t count = 0;
    for (const std::string& line : g_trace_lines) {
        count += line.find(text) != std::string::npos ? 1 : 0;
    }
    return count;
}

bool TraceHas(const std::string& text) {
    return TraceCount(text) > 0;
}

void TestBossTrace() {
    using dcp::bosstrace::Part;
    TraceWorld world;
    FakeGame player1(true, 0), chimera(false, 0), goat(false, 0), goblin(false, 0);
    world.Name(chimera, TraceWorld::kChimera);
    world.Name(goat, TraceWorld::kGoat);
    world.Name(goblin, TraceWorld::kGoblin);
    const auto set_hp = [](FakeGame& unit, int32_t hp) { FakeGame::Store<int32_t>(unit.unit + kUnitHpOffset, hp); };
    const auto hit = [&](FakeGame& unit, int32_t amount) {
        GuestRegs regs = unit.DamageRegs(amount);
        HealthDamageHook(&regs);
        return static_cast<int32_t>(regs.rcx);
    };
    const auto lethal_check = [&](FakeGame& unit, int32_t amount) {
        GuestRegs regs{};
        regs.rax = static_cast<uint32_t>(amount);
        regs.r15 = unit.Owner();
        LethalCheckHook(&regs);
        return static_cast<int32_t>(regs.rax);
    };
    const auto tick = [&](int64_t advance_ms) {
        g_trace_now += advance_ms;
        GuestRegs regs{};
        regs.rdi = player1.Unit();
        PlayerTickHook(&regs);
    };

    // The class names the trace recognizes, and nothing outside the image or off the list.
    dcp::bosstrace::ChimeraTrace names;
    names.Configure(world.Begin(), world.End(), CollectTraceLine);
    CHECK(names.Identify(TraceMemory{}, chimera.Owner()) == Part::Chimera);
    CHECK(names.Identify(TraceMemory{}, goat.Owner()) == Part::Goat);
    CHECK(names.Identify(TraceMemory{}, goblin.Owner()) == Part::None);
    FakeGame body(false, 0), snake(false, 0), outside(false, 0);
    world.Name(body, TraceWorld::kBody);
    world.Name(snake, TraceWorld::kSnake);
    FakeGame::Store<uint64_t>(outside.owner + 0xb8, world.End() - 8); // too close to the image's end to read a name
    CHECK(names.Identify(TraceMemory{}, body.Owner()) == Part::Body && names.Identify(TraceMemory{}, snake.Owner()) == Part::Snake);
    CHECK(names.Identify(TraceMemory{}, outside.Owner()) == Part::None && names.Identify(TraceMemory{}, 0) == Part::None);
    FakeGame::Store<uint64_t>(outside.owner + 0xb8, 0x10);
    CHECK(names.Identify(TraceMemory{}, outside.Owner()) == Part::None);
    const auto context = dcp::bosstrace::ReadContext(TraceMemory{}, g_trace_game);
    CHECK(context.valid && context.round == 0x11 && context.floor == 63 && context.room == 5 && context.ultimate);
    CHECK(!dcp::bosstrace::ReadContext(TraceMemory{}, 0).valid);

    // Cheats off: the boss is seen, its HP steps are traced, and the game's hits and HP are exactly the game's own.
    runtime_cheats_start(0, 1, 1, 100, 1);
    TraceStart(world);
    set_hp(chimera, 10000);
    set_hp(goat, 2000);
    CHECK(hit(chimera, 700) == 700 && FakeGame::Load<int32_t>(chimera.unit + kUnitHpOffset) == 10000);
    CHECK(lethal_check(chimera, 700) == 700);
    tick(300);
    CHECK(TraceHas("Chimera fight started: floor 64, room 5, round 17, ultimate=1, damage multiplier=1x"));
    CHECK(TraceHas("Chimera first sight: hp=10000 hit=700"));
    CHECK(TraceHas("Tower floor 64: room 5"));
    const size_t after_first = g_trace_lines.size();
    tick(300);
    CHECK(g_trace_lines.size() == after_first); // a sample with no change prints nothing
    set_hp(chimera, 4900);
    tick(300);
    CHECK(TraceHas("Chimera hp 4900/10000 (40%)"));
    CHECK(TraceHas("jumped several steps"));
    set_hp(chimera, 0);
    tick(300);
    CHECK(TraceHas("Chimera defeated: hp=0/10000 hits=1 biggest hit=700"));
    CHECK(TraceCount("all tracked Chimera parts are down or gone") == 1);
    CHECK(hit(goat, 50) == 50);
    tick(300);
    set_hp(goat, 0);
    tick(300);
    CHECK(TraceHas("ChimeraGoat first sight: hp=2000 hit=50") && TraceHas("ChimeraGoat defeated"));
    CHECK(TraceCount("all tracked Chimera parts are down or gone") == 2);

    // Leaving the dungeon ends the fight once; the trace holds nothing for the next one.
    const size_t before_leave = g_trace_lines.size();
    world.Place(9, 0, 0, false);
    tick(300);
    CHECK(g_trace_lines.size() == before_leave + 1 && TraceHas("Chimera fight ended: round 9, floor 1, parts seen=2, down or gone=2"));
    tick(300);
    CHECK(g_trace_lines.size() == before_leave + 1);
    world.Place(0x11, 63, 5, true);

    // Another monster, another round and an unlisted floor stay out of the trace.
    TraceStart(world);
    set_hp(goblin, 500);
    CHECK(hit(goblin, 50) == 50);
    world.Place(7, 3, 1, false);
    set_hp(chimera, 10000);
    CHECK(hit(chimera, 50) == 50);
    tick(300);
    CHECK(g_trace_lines.empty());
    world.Place(0x11, 20, 2, false);
    tick(300);
    CHECK(g_trace_lines.empty());

    // The floor alone is traced: entering, each room, leaving.
    world.Place(0x11, 63, 1, true);
    tick(300);
    world.Place(0x11, 63, 2, true);
    tick(300);
    tick(300);
    world.Place(0x11, 64, 0, true);
    tick(300);
    CHECK(g_trace_lines.size() == 3 && TraceHas("Tower floor 64: room 1") && TraceHas("Tower floor 64: room 2") &&
          TraceHas("left Tower floor 64: round 17, floor 65"));

    // Damage Multiplier: the lethal check is traced where the game decides, a changed setting is printed once, and the
    // hooks' own results are the ones the cheat produces without the trace.
    world.Place(0x11, 63, 5, true);
    runtime_cheats_start(0, 1, 1, 100, 100);
    TraceStart(world);
    set_hp(chimera, 2500);
    CHECK(lethal_check(chimera, 30) == 3000 && hit(chimera, 30) == 30 &&
          FakeGame::Load<int32_t>(chimera.unit + kUnitHpOffset) == 30);
    CHECK(TraceHas("Chimera lethal check: hp=2500 hit=30 damage multiplier=100x native lethal=0"));
    tick(300);
    CHECK(!TraceHas("Chimera defeated"));
    runtime_cheats_start(0, 1, 1, 100, 10);
    tick(300);
    CHECK(TraceHas("damage multiplier 100x -> 10x"));
    tick(1200);
    CHECK(TraceHas("Chimera lethal check left hp=30/2500"));
    const size_t settled = g_trace_lines.size();
    tick(300);
    CHECK(g_trace_lines.size() == settled); // said once

    // A part that is freed or reused stops being read.
    FakeGame::Store<uint64_t>(goat.owner + 0xb8, world.Begin() + TraceWorld::kGoblin);
    tick(300);
    CHECK(!TraceHas("ChimeraGoat") && hit(goat, 10) == 10); // named like a Goblin now: never tracked
    FakeGame::Store<uint64_t>(goat.owner + 0xb8, world.Begin() + TraceWorld::kGoat);
    set_hp(goat, 100);
    CHECK(hit(goat, 10) == 10);
    FakeGame::Store<uint64_t>(goat.unit + kUnitOwnerOffset, 0);
    tick(300);
    CHECK(TraceHas("ChimeraGoat removed: last hp=100/100"));

    // The trace is bounded: a run of changes ends in one notice and then nothing.
    TraceStart(world);
    world.Place(0x11, 63, 5, true);
    set_hp(chimera, 100000);
    CHECK(hit(chimera, 1) == 1);
    for (int step = 0; step < 400; ++step) {
        set_hp(chimera, step % 2 == 0 ? 20000 : 90000);
        tick(300);
    }
    CHECK(g_trace_lines.size() == dcp::bosstrace::kMaxLines + 1 && g_trace_lines.back().find("line limit reached") != std::string::npos);

    // Without a game context function the hooks trace nothing and read nothing extra.
    SetGuestFunctions({nullptr, nullptr});
    ConfigureBossTrace(world.Begin(), world.End(), CollectTraceLine);
    g_trace_lines.clear();
    CHECK(hit(chimera, 5) == 5);
    tick(300);
    CHECK(g_trace_lines.empty());
    runtime_cheats_start(0, 1, 1, 100, 1);
    ConfigureBossTrace(0, 0, nullptr);
    SetGuestFunctions({nullptr, nullptr});
}

// The fields the trace reads, in every local boot image: the floor and round state, the Tower flag, the class name the
// constructors store, and the floor-to-boss table that makes floor 64 the Chimera.
bool ReadBootImage(const fs::path& path, std::vector<uint8_t>* image) {
    std::ifstream in(path, std::ios::binary);
    auto read64 = [&in]() {
        uint64_t value = 0;
        in.read(reinterpret_cast<char*>(&value), 8);
        return value;
    };
    char magic[8] = {};
    in.read(magic, 8);
    if (!in || std::memcmp(magic, "DCPBOOT1", 8) != 0) {
        return false;
    }
    const uint64_t size = read64();
    read64();
    const uint64_t segments = read64(), relocations = read64(), imports = read64();
    read64();
    for (int i = 0; i < 5; ++i) read64();
    const uint64_t modules = read64();
    for (uint64_t i = 0; i < modules * 7; ++i) read64();
    const uint64_t bindings = read64();
    for (uint64_t i = 0; i < bindings * 3 + segments * 3; ++i) read64();
    in.seekg(static_cast<std::streamoff>(imports * 128 + relocations * 32), std::ios::cur);
    image->resize(size);
    in.read(reinterpret_cast<char*>(image->data()), static_cast<std::streamsize>(size));
    return static_cast<bool>(in);
}

// A byte pattern with -1 for the bytes that differ between builds; the offsets of every match.
std::vector<size_t> FindPattern(const std::vector<uint8_t>& image, const std::vector<int>& pattern) {
    std::vector<size_t> found;
    const size_t end = std::min<size_t>(image.size(), 0x800000);
    for (size_t at = 0; at + pattern.size() <= end; ++at) {
        size_t i = 0;
        while (i < pattern.size() && (pattern[i] < 0 || image[at + i] == pattern[i])) {
            ++i;
        }
        if (i == pattern.size()) {
            found.push_back(at);
        }
    }
    return found;
}

uint64_t CallTarget(const std::vector<uint8_t>& image, size_t call) {
    int32_t displacement;
    std::memcpy(&displacement, image.data() + call + 1, 4);
    return call + 5 + displacement;
}

void CheckBossTraceImage(const std::string& label, const std::vector<uint8_t>& image) {
    const std::vector<int> tower_flag = {0x48, 0x8b, 0xbb, 0x20, 0x01, 0x00, 0x00, 0x48, 0x85, 0xff, 0x74, -1, 0x48, 0x83, 0xc7, 0x70,
                                         0xe8, -1,   -1,   -1,   -1,   0x84, 0xc0, 0x74, -1,   0x48, 0x8b, 0xbb, 0x88, 0x00, 0x00, 0x00,
                                         0xe8, -1,   -1,   -1,   -1,   0x89, 0xc1};
    const std::vector<int> ultimate_flag = {0x8a, 0x47, 0x19, 0xc3};
    const std::vector<int> round_is_dungeon = {0x83, 0xbf, 0x08, 0x01, 0x00, 0x00, 0x11, 0x0f, 0x94, 0xc0, 0xc3};
    const std::vector<int> floor_room = {0x48, 0x8b, 0x80, 0x88, 0x00, 0x00, 0x00, 0x48, 0x8d, 0x35, -1,   -1,   -1,   -1,   0x4c, 0x89, 0xe7,
                                         0x8b, 0x98, 0xa8, 0x00, 0x00, 0x00, 0x48, 0x63, 0x80, 0xb4, 0x00, 0x00, 0x00};
    const std::vector<int> floor_table = {0x48, 0x63, 0xc6, 0x48, 0x69, 0xc8, 0x1f, 0x85, 0xeb, 0x51, 0x48, 0x89, 0xca, 0x48, 0xc1, 0xf9, 0x25,
                                          0x48, 0xc1, 0xea, 0x3f, 0x01, 0xd1, 0x48, 0x8d, 0x15, -1,   -1,   -1,   -1,   0x6b, 0xc9, 0x64,
                                          0x29, 0xc8, 0x48, 0x98, 0x0f, 0xb6, 0x04, 0x02, 0xc3};
    const std::vector<int> floor_seed_call = {0xe8, -1, -1, -1, -1, 0x48, 0x8b, 0x4d, 0x90, 0x4c, 0x89, 0xf7, 0x8d, 0x34, 0x08,
                                              0xe8, -1, -1, -1, -1, 0x48, 0x8b, 0x8b, 0x60, 0x05, 0x00, 0x00, 0x48, 0x98};
    CHECK(FindPattern(image, tower_flag).size() == 1);
    CHECK(FindPattern(image, ultimate_flag).size() == 1);
    CHECK(FindPattern(image, round_is_dungeon).size() == 1);
    CHECK(FindPattern(image, floor_room).size() == 1);
    const std::vector<size_t> lookups = FindPattern(image, floor_table), seeds = FindPattern(image, floor_seed_call);
    CHECK(lookups.size() == 1 && seeds.size() == 1);
    if (lookups.size() != 1 || seeds.size() != 1) {
        std::printf("boss trace image %s: floor table pattern missing\n", label.c_str());
        return;
    }

    // The seed the floor adds is the constant 1, and the table behind it sends floor 64 (seed 64) to boss slot 11, the
    // Chimera's room among the 18 boss rooms.
    const size_t seed_call = seeds[0];
    const uint64_t seed_function = CallTarget(image, seed_call);
    const uint8_t seed_body[] = {0xb8, 0x01, 0x00, 0x00, 0x00, 0xc3};
    CHECK(seed_function + sizeof(seed_body) <= image.size() && std::memcmp(image.data() + seed_function, seed_body, sizeof(seed_body)) == 0);
    const size_t lookup = lookups[0];
    int32_t displacement;
    std::memcpy(&displacement, image.data() + lookup + 26, 4);
    const uint64_t table = lookup + 30 + displacement;
    CHECK(table + 100 <= image.size());
    if (table + 100 <= image.size()) {
        const int seed = 1 + dcp::bosstrace::kTowerBossFloor;
        CHECK(image[table + seed % 100] % 18 == 11);
        for (int floor = 0; floor < 99; ++floor) {
            CHECK(image[table + (1 + floor) % 100] < 100);
        }
    }

    // The Chimera's constructors store the class name at +0xb8.
    const char name[] = "DcChimera";
    const std::vector<int> bytes(name, name + sizeof(name));
    const std::vector<size_t> names = FindPattern(image, bytes);
    CHECK(names.size() == 1);
    if (names.size() == 1) {
        size_t stored = 0, references = 0;
        for (size_t at = 3; at + 80 < 0x800000 && at + 80 < image.size(); ++at) {
            int32_t disp;
            std::memcpy(&disp, image.data() + at + 3, 4);
            if (image[at] == 0x48 && image[at + 1] == 0x8d && (image[at + 2] & 0xc7) == 0x05 && at + 7 + disp == names[0]) {
                ++references;
                for (size_t k = at + 7; k < at + 80; ++k) {
                    if ((image[k] == 0x48 || image[k] == 0x49 || image[k] == 0x4c || image[k] == 0x4d) && image[k + 1] == 0x89 &&
                        (image[k + 2] & 0xc0) == 0x80 && image[k + 3] == 0xb8 && image[k + 4] == 0 && image[k + 5] == 0 && image[k + 6] == 0) {
                        ++stored;
                        break;
                    }
                }
            }
        }
        CHECK(references == 2 && stored == 2);
    }
}

void TestBossTraceImages() {
    const char* const folders[] = {"v1.03", "CUSA07001-1.00", "CUSA07001-1.02", "CUSA07001-1.03", "CUSA10209-1.00"};
    int checked = 0;
    for (const char* folder : folders) {
        std::vector<uint8_t> image;
        if (ReadBootImage(fs::path(DCP_SOURCE_DIR) / "build" / "image" / folder / "boot.bin", &image)) {
            CheckBossTraceImage(folder, image);
            ++checked;
        }
    }
    std::vector<uint8_t> update;
    if (ReadBootImage(fs::path(DCP_SOURCE_DIR) / "build" / "research" / "image" / "CUSA10454-1.01" / "boot.bin", &update)) {
        CheckBossTraceImage("CUSA10454-1.01", update);
        ++checked;
    }
    std::printf("boss trace: %d local boot images checked\n", checked);
}

// The Kraken fight trace (DCP-8LX692): the class names the hooks recognize, the lifecycle lines of the parts and of a
// tentacle's mast, the crash-report snapshot, and the bounds on both.
struct KrakenWorld {
    TraceWorld world;
    static constexpr uint32_t kBody = 0x200, kMouth = 0x220, kDefense = 0x240, kAttack = 0x260, kRock = 0x280,
                              kTentacle = 0x2a0, kMast = 0x2c0;
    KrakenWorld() {
        const char names[][24] = {"DcKraken_Body", "DcKraken_Mouth",   "DcKraken_DefenseArm", "DcKraken_AttackArm",
                                  "DcKraken_Rock", "DcKrakenTentacle", "DcKrakenTentacleMast"};
        const uint32_t at[] = {kBody, kMouth, kDefense, kAttack, kRock, kTentacle, kMast};
        for (size_t i = 0; i < 7; ++i) {
            std::memcpy(world.image + at[i], names[i], sizeof(names[i]));
        }
        world.Place(0, 0, 17, false);
    }
};

void KrakenStart(const KrakenWorld& kraken, bool mast_layout) {
    TraceStart(kraken.world);
    ConfigureKrakenTrace(kraken.world.Begin(), kraken.world.End(), mast_layout, CollectTraceLine);
}

std::string KrakenContext() {
    char text[256];
    return KrakenCrashContext(text, sizeof(text)) ? std::string(text) : std::string();
}

void TestKrakenTrace() {
    using dcp::krakentrace::Part;
    KrakenWorld kraken;
    TraceWorld& world = kraken.world;
    FakeGame player1(true, 0), body(false, 0), tentacle(false, 0), tentacle2(false, 0), mast(false, 0), goblin(false, 0);
    world.Name(body, KrakenWorld::kBody);
    world.Name(tentacle, KrakenWorld::kTentacle);
    world.Name(tentacle2, KrakenWorld::kTentacle);
    world.Name(mast, KrakenWorld::kMast);
    world.Name(goblin, TraceWorld::kGoblin);
    const auto set_hp = [](FakeGame& unit, int32_t hp) { FakeGame::Store<int32_t>(unit.unit + kUnitHpOffset, hp); };
    const auto hit = [&](FakeGame& unit, int32_t amount) {
        GuestRegs regs = unit.DamageRegs(amount);
        HealthDamageHook(&regs);
        return static_cast<int32_t>(regs.rcx);
    };
    const auto lethal_check = [&](FakeGame& unit, int32_t amount) {
        GuestRegs regs{};
        regs.rax = static_cast<uint32_t>(amount);
        regs.r15 = unit.Owner();
        LethalCheckHook(&regs);
        return static_cast<int32_t>(regs.rax);
    };
    const auto tick = [&](int64_t advance_ms) {
        g_trace_now += advance_ms;
        GuestRegs regs{};
        regs.rdi = player1.Unit();
        PlayerTickHook(&regs);
    };
    const auto hold_mast = [](FakeGame& holder, FakeGame* held) {
        FakeGame::Store<uint64_t>(holder.owner + dcp::krakentrace::kTentacleMastOffset, held ? held->Owner() : 0);
    };
    const auto set_broken = [](FakeGame& held, uint8_t value) {
        FakeGame::Store<uint8_t>(held.owner + dcp::krakentrace::kMastBrokenOffset, value);
    };

    // The class names: the seven Kraken classes and nothing else, nothing outside the image.
    dcp::krakentrace::KrakenTrace names;
    names.Configure(world.Begin(), world.End(), true, CollectTraceLine);
    CHECK(names.Identify(TraceMemory{}, body.Owner()) == Part::Body && names.Identify(TraceMemory{}, tentacle.Owner()) == Part::Tentacle &&
          names.Identify(TraceMemory{}, mast.Owner()) == Part::Mast);
    FakeGame mouth(false, 0), defense(false, 0), attack(false, 0), rock(false, 0), outside(false, 0), chimera(false, 0);
    world.Name(mouth, KrakenWorld::kMouth);
    world.Name(defense, KrakenWorld::kDefense);
    world.Name(attack, KrakenWorld::kAttack);
    world.Name(rock, KrakenWorld::kRock);
    world.Name(chimera, TraceWorld::kChimera);
    CHECK(names.Identify(TraceMemory{}, mouth.Owner()) == Part::Mouth && names.Identify(TraceMemory{}, defense.Owner()) == Part::DefenseArm &&
          names.Identify(TraceMemory{}, attack.Owner()) == Part::AttackArm && names.Identify(TraceMemory{}, rock.Owner()) == Part::Rock);
    CHECK(names.Identify(TraceMemory{}, goblin.Owner()) == Part::None && names.Identify(TraceMemory{}, chimera.Owner()) == Part::None &&
          names.Identify(TraceMemory{}, 0) == Part::None);
    FakeGame::Store<uint64_t>(outside.owner + 0xb8, world.End() - 8);
    CHECK(names.Identify(TraceMemory{}, outside.Owner()) == Part::None);
    FakeGame::Store<uint64_t>(outside.owner + 0xb8, 0x10);
    CHECK(names.Identify(TraceMemory{}, outside.Owner()) == Part::None);
    CHECK(!names.CrashContext(nullptr, 0) && !names.Tracking());

    // Nothing seen yet: no lines, no crash context, and other monsters, and the Chimera, stay out of the trace.
    runtime_cheats_start(0, 1, 1, 100, 1);
    KrakenStart(kraken, true);
    CHECK(KrakenContext().empty());
    set_hp(goblin, 500);
    set_hp(chimera, 9000);
    CHECK(hit(goblin, 50) == 50 && hit(chimera, 50) == 50);
    tick(300);
    CHECK(g_trace_lines.empty() && KrakenContext().empty());

    // A fight: the first hit starts it, the parts are seen once, the hooks' results are the game's own.
    set_hp(body, 20000);
    set_hp(tentacle, 3000);
    set_hp(tentacle2, 3000);
    set_hp(mast, 800);
    CHECK(hit(body, 400) == 400 && FakeGame::Load<int32_t>(body.unit + kUnitHpOffset) == 20000);
    CHECK(TraceCount("event=fight_start") == 1 && TraceHas("event=fight_start phase=fight round=0 room=17 dmgx=1"));
    CHECK(TraceHas("event=part_seen part=Body id=0 phase=fight hp=20000 hit=400 tentacles=0 masts=0"));
    CHECK(hit(tentacle, 100) == 100 && hit(tentacle2, 100) == 100);
    CHECK(TraceCount("event=part_seen part=Tentacle") == 2 && TraceHas("part=Tentacle id=1 phase=fight hp=3000 hit=100 tentacles=1"));
    CHECK(hit(tentacle, 100) == 100);
    CHECK(TraceCount("event=part_seen part=Tentacle") == 2 && TraceCount("event=fight_start") == 1);
    CHECK(KrakenContext() == "Kraken phase=fight event=part_seen part=Tentacle link=unknown tentacles=2 masts=0 without_mast=0 body_hp=100% dmgx=1 t=0s");

    // The first sample: neither tentacle holds a mast. Later samples change nothing, however many.
    tick(300);
    CHECK(TraceCount("event=mast_link part=Tentacle") == 2 && TraceHas("event=mast_link part=Tentacle id=1 phase=fight mast=none"));
    CHECK(KrakenContext().find("tentacles=2 masts=0 without_mast=2") != std::string::npos);
    const size_t settled = g_trace_lines.size();
    for (int frame = 0; frame < 600; ++frame) {
        tick(16);
    }
    CHECK(g_trace_lines.size() == settled);

    // A tentacle holds a mast: the mast is followed, then its broken flag, then its loss.
    hold_mast(tentacle, &mast);
    tick(300);
    CHECK(TraceHas("event=mast_link part=Tentacle id=1 phase=fight mast=present"));
    CHECK(TraceHas("event=part_seen part=Mast id=3 phase=fight hp=800 via=tentacle tentacles=2 masts=1"));
    CHECK(TraceHas("event=mast_link part=Mast id=3 phase=fight mast=present"));
    CHECK(KrakenContext().find("tentacles=2 masts=1 without_mast=1") != std::string::npos);
    set_broken(mast, 1);
    tick(300);
    CHECK(TraceHas("event=mast_link part=Tentacle id=1 phase=fight mast=broken") && TraceHas("event=mast_link part=Mast id=3 phase=fight mast=broken"));
    set_hp(mast, 0);
    hold_mast(tentacle, nullptr);
    tick(300);
    CHECK(TraceHas("event=part_defeated part=Mast id=3"));
    CHECK(TraceCount("event=mast_link part=Tentacle id=1") == 4 && TraceHas("event=mast_link part=Tentacle id=1 phase=fight mast=none"));
    CHECK(KrakenContext().find("event=part_defeated part=Mast link=broken tentacles=2 masts=0 without_mast=2") != std::string::npos);
    FakeGame::Store<uint64_t>(mast.unit + kUnitOwnerOffset, 0);
    tick(300);
    CHECK(TraceHas("event=part_removed part=Mast id=3"));
    const size_t after_mast = g_trace_lines.size();
    tick(300);
    CHECK(g_trace_lines.size() == after_mast);

    // The body's HP is traced at each tenth; a tentacle's is not, and a defeat is said once.
    set_hp(body, 9000);
    tick(300);
    CHECK(TraceHas("event=part_hp part=Body id=0 phase=fight hp=9000/20000 pct=40"));
    set_hp(tentacle, 1500);
    tick(300);
    CHECK(TraceCount("event=part_hp part=Tentacle") == 0);
    set_hp(body, 0);
    tick(300);
    CHECK(TraceCount("event=part_defeated part=Body") == 1 && KrakenContext().find("phase=body_down") != std::string::npos);
    tick(300);
    CHECK(TraceCount("event=part_defeated part=Body") == 1);

    // A different round ends the fight once and keeps the last state for the report.
    set_hp(tentacle, 0);
    set_hp(tentacle2, 0);
    tick(300);
    CHECK(TraceCount("event=all_down") == 1 && KrakenContext().find("phase=all_down") != std::string::npos);
    world.Place(9, 0, 3, false);
    tick(300);
    CHECK(TraceCount("event=fight_end") == 1 && TraceHas("event=fight_end phase=ended round=0 room=17 parts_seen=4 down_or_gone=4 dropped=0"));
    const size_t ended = g_trace_lines.size();
    tick(300);
    tick(300);
    CHECK(g_trace_lines.size() == ended && KrakenContext().find("Kraken phase=ended event=fight_end") == 0);
    CHECK(TraceCount("Boss trace") == 0);

    // The next fight starts clean: a new fight line and ids from zero.
    world.Place(0, 0, 17, false);
    set_hp(rock, 200);
    CHECK(hit(rock, 10) == 10 && hit(rock, 10) == 10);
    CHECK(TraceCount("event=fight_start") == 2 && TraceHas("event=part_seen part=Rock id=0 phase=fight hp=200 hit=10"));

    // Damage Multiplier: the lethal check is traced where the game decides, once until it settles, and the hooks'
    // results are the cheat's own.
    runtime_cheats_start(0, 1, 1, 100, 5);
    KrakenStart(kraken, true);
    set_hp(mast, 100);
    FakeGame::Store<uint64_t>(mast.unit + kUnitOwnerOffset, mast.Owner());
    CHECK(lethal_check(mast, 30) == 150 && lethal_check(mast, 30) == 150 && hit(mast, 30) == 30);
    CHECK(TraceHas("event=fight_start phase=fight round=0 room=17 dmgx=5"));
    CHECK(TraceCount("event=lethal_check part=Mast") == 1 && TraceHas("hp=100 hit=30 dmgx=5 native_lethal=0"));
    tick(300);
    CHECK(TraceCount("event=part_defeated") == 0);
    tick(1200);
    CHECK(TraceCount("event=lethal_left part=Mast") == 1 && TraceHas("event=lethal_left part=Mast id=0 phase=fight hp=30/100"));
    runtime_cheats_start(0, 1, 1, 100, 10);
    tick(300);
    CHECK(TraceCount("event=multiplier") == 1 && TraceHas("event=multiplier phase=fight dmgx=10"));
    tick(300);
    CHECK(TraceCount("event=multiplier") == 1);

    // An image whose tentacle layout was not verified: hits are traced, the handle is never read.
    runtime_cheats_start(0, 1, 1, 100, 1);
    KrakenStart(kraken, false);
    FakeGame::Store<uint64_t>(tentacle.owner + dcp::krakentrace::kTentacleMastOffset, 0x10);
    set_hp(tentacle, 3000);
    CHECK(hit(tentacle, 100) == 100);
    tick(300);
    tick(300);
    CHECK(TraceHas("event=part_seen part=Tentacle") && TraceCount("event=mast_link") == 0);
    hold_mast(tentacle, nullptr);

    // A handle that does not point at a mast is reported as another object and is not followed.
    KrakenStart(kraken, true);
    hold_mast(tentacle, &goblin);
    CHECK(hit(tentacle, 100) == 100);
    tick(300);
    CHECK(TraceHas("event=mast_link part=Tentacle id=0 phase=fight mast=other") && TraceCount("part=Mast") == 0);
    hold_mast(tentacle, nullptr);

    // The fix answering a null mast handle: one line per tentacle, a few per fight, and none without a trace.
    runtime_cheats_start(0, 1, 1, 100, 5);
    KrakenStart(kraken, true);
    set_hp(tentacle, 3000);
    CHECK(hit(tentacle, 10) == 10);
    for (int call = 0; call < 100; ++call) {
        runtime_kraken_null_mast(tentacle.Owner());
    }
    CHECK(TraceCount("event=null_mast_guard") == 1 &&
          TraceHas("event=null_mast_guard part=Tentacle id=0 phase=fight mast=none action=not_broken"));
    CHECK(KrakenContext().find("event=null_mast_guard part=Tentacle link=none") != std::string::npos);
    runtime_kraken_null_mast(tentacle2.Owner());
    CHECK(TraceCount("event=null_mast_guard") == 2 && TraceHas("event=null_mast_guard phase=fight part=Tentacle mast=none action=not_broken"));
    std::vector<std::unique_ptr<FakeGame>> others;
    for (size_t i = 0; i < 8; ++i) {
        others.push_back(std::make_unique<FakeGame>(false, 0));
        runtime_kraken_null_mast(others.back()->Owner());
    }
    CHECK(TraceCount("event=null_mast_guard") == dcp::krakentrace::kMaxGuardLines);
    const size_t guarded = g_trace_lines.size();
    for (const auto& other : others) {
        runtime_kraken_null_mast(other->Owner());
    }
    CHECK(g_trace_lines.size() == guarded);
    KrakenStart(kraken, true);
    runtime_kraken_null_mast(tentacle2.Owner());
    CHECK(TraceHas("event=fight_start phase=fight round=0 room=17 dmgx=5") && TraceCount("event=null_mast_guard") == 1);
    runtime_cheats_start(0, 1, 1, 100, 1);

    // The trace is bounded: a run of changes ends in one notice and then nothing.
    KrakenStart(kraken, true);
    set_hp(body, 100000);
    CHECK(hit(body, 1) == 1);
    for (int step = 0; step < 400; ++step) {
        set_hp(body, step % 2 == 0 ? 20000 : 90000);
        tick(300);
    }
    CHECK(g_trace_lines.size() == dcp::krakentrace::kMaxLines + 1 && g_trace_lines.back().find("line limit reached") != std::string::npos);

    // The parts table is bounded too: more parts than it holds are counted and the rest ignored.
    KrakenStart(kraken, true);
    std::vector<std::unique_ptr<FakeGame>> crowd;
    for (size_t i = 0; i < dcp::krakentrace::kMaxParts + 4; ++i) {
        crowd.push_back(std::make_unique<FakeGame>(false, 0));
        world.Name(*crowd.back(), KrakenWorld::kRock);
        set_hp(*crowd.back(), 100);
        CHECK(hit(*crowd.back(), 1) == 1);
    }
    world.Place(1, 0, 0, false);
    tick(300);
    CHECK(TraceHas("event=fight_end phase=ended round=0 room=17 parts_seen=32 down_or_gone=0 dropped=4"));

    // The crash report text is cut to the buffer it is given and always ends the string.
    world.Place(0, 0, 17, false);
    KrakenStart(kraken, true);
    CHECK(hit(body, 10) == 10);
    char small[16];
    std::memset(small, 'x', sizeof(small));
    CHECK(KrakenCrashContext(small, sizeof(small) - 4) && std::memchr(small, '\0', sizeof(small) - 4) != nullptr &&
          small[sizeof(small) - 4] == 'x' && std::strncmp(small, "Kraken phase=fight", 11) == 0);

    // Without a game context function or an image, the hooks trace nothing and read nothing extra.
    SetGuestFunctions({nullptr, nullptr});
    g_trace_lines.clear();
    CHECK(hit(body, 5) == 5);
    tick(300);
    ConfigureKrakenTrace(0, 0, false, nullptr);
    CHECK(hit(body, 5) == 5 && !KrakenCrashContext(small, sizeof(small)));
    g_trace_lines.clear();
    runtime_kraken_null_mast(tentacle.Owner());
    CHECK(g_trace_lines.empty());
    runtime_cheats_start(0, 1, 1, 100, 1);
    ConfigureBossTrace(0, 0, nullptr);
    SetGuestFunctions({nullptr, nullptr});
}

// Issue #86: the game's own rules around a hit on a Kraken part, as in the damage calculation 0xe6230, the hit check
// 0x29dcb0, the damage function 0xd8360 and the arms' update 0x23da40.
struct KrakenFight {
    static constexpr uint32_t kOwnerFlags = 0x7fc, kCannotDie = 0x2000, kOwnerState = 0x103;
    static constexpr uint8_t kArmDown = 0xa1;
    struct Outcome {
        int32_t loss = 0;
        bool lethal = false, death = false;
    };

    KrakenWorld kraken;
    FakeGame body{false, 0}, mouth{false, 0}, defense_l{false, 0}, defense_r{false, 0}, attack_l{false, 0}, attack_r{false, 0},
        rock{false, 0}, tentacle{false, 0}, mast{false, 0}, goblin{false, 0}, chimera{false, 0};

    KrakenFight() {
        const TraceWorld& world = kraken.world;
        world.Name(body, KrakenWorld::kBody);
        world.Name(mouth, KrakenWorld::kMouth);
        for (FakeGame* arm : {&defense_l, &defense_r}) world.Name(*arm, KrakenWorld::kDefense);
        for (FakeGame* arm : {&attack_l, &attack_r}) world.Name(*arm, KrakenWorld::kAttack);
        world.Name(rock, KrakenWorld::kRock);
        world.Name(tentacle, KrakenWorld::kTentacle);
        world.Name(mast, KrakenWorld::kMast);
        world.Name(goblin, TraceWorld::kGoblin);
        world.Name(chimera, TraceWorld::kChimera);
        for (FakeGame* part : {&mouth, &defense_l, &defense_r, &attack_l, &attack_r, &mast}) CannotDie(*part, true);
        for (FakeGame* arm : {&defense_l, &defense_r, &attack_l, &attack_r}) SetHp(*arm, 1000);
        SetHp(body, 1000000);
    }

    static void CannotDie(FakeGame& part, bool held) {
        FakeGame::Store<uint32_t>(part.owner + kOwnerFlags, held ? kCannotDie | 1u : 1u);
    }
    static bool HeldAlive(const FakeGame& part) {
        return (FakeGame::Load<uint32_t>(part.owner + kOwnerFlags) & kCannotDie) != 0;
    }
    static bool Down(const FakeGame& arm) { return arm.owner[kOwnerState] == kArmDown; }
    bool BodyExposed() const { return Down(defense_l) && Down(defense_r); }

    Outcome Hit(FakeGame& part, int32_t attack) {
        Outcome outcome;
        if (&part == &body && !BodyExposed()) {
            return outcome;
        }
        const int32_t hp = Hp(part);
        const int32_t amount = std::min(attack, hp - (HeldAlive(part) ? 1 : 0));
        GuestRegs check{};
        check.rax = static_cast<uint32_t>(amount);
        check.r15 = part.Owner();
        LethalCheckHook(&check);
        outcome.lethal = hp <= static_cast<int32_t>(check.rax);
        GuestRegs damage = part.DamageRegs(amount);
        HealthDamageHook(&damage);
        CHECK(static_cast<int32_t>(damage.rcx) == amount); // the damage number
        const int32_t before = Hp(part), after = before - static_cast<int32_t>(damage.rcx);
        outcome.death = before > 0 && after <= 0;
        SetHp(part, std::max(after, 0));
        outcome.loss = hp - Hp(part);
        UpdateArms(defense_l, attack_l);
        UpdateArms(defense_r, attack_r);
        return outcome;
    }

    static void UpdateArms(FakeGame& defense, FakeGame& attack) {
        if ((Hp(defense) == 1 && !Down(defense)) || (Hp(attack) == 1 && !Down(attack))) {
            defense.owner[kOwnerState] = attack.owner[kOwnerState] = kArmDown;
        }
    }
};

void TestKrakenDamageMultiplier() {
    for (const int multiplier : {1, 2, 5, 10, 100}) {
        runtime_cheats_start(0, 1, 1, 100, multiplier);
        const auto fight = std::make_unique<KrakenFight>();
        KrakenStart(fight->kraken, true);

        // The arms take the multiplied loss down to the 1 HP the game holds them at, which lowers them and exposes the body.
        CHECK(fight->Hit(fight->body, 50).loss == 0);
        for (FakeGame* arm : {&fight->defense_l, &fight->defense_r}) {
            int hits = 0;
            while (Hp(*arm) > 1 && hits < 100) {
                const int32_t hp = Hp(*arm);
                const KrakenFight::Outcome outcome = fight->Hit(*arm, 37);
                CHECK(outcome.loss == std::min(37 * multiplier, hp - 1) && !outcome.lethal && !outcome.death);
                ++hits;
            }
            CHECK(Hp(*arm) == 1 && KrakenFight::Down(*arm) && hits == (999 + 37 * multiplier - 1) / (37 * multiplier));
            CHECK(fight->Hit(*arm, 37).loss == 0 && Hp(*arm) == 1);
        }
        CHECK(fight->BodyExposed() && KrakenFight::Down(fight->attack_l) && KrakenFight::Down(fight->attack_r));
        CHECK(TraceCount("event=lethal_check") == 0);

        // The exposed body takes exactly the multiplied loss.
        const KrakenFight::Outcome body = fight->Hit(fight->body, 50);
        CHECK(body.loss == 50 * multiplier && !body.lethal && !body.death);

        // A phase that holds the body alive ends at exactly 1 HP; without the hold it dies through the game's own hit.
        KrakenFight::CannotDie(fight->body, true);
        SetHp(fight->body, 90);
        const KrakenFight::Outcome held = fight->Hit(fight->body, 500);
        CHECK(held.loss == 89 && Hp(fight->body) == 1 && !held.lethal && !held.death);
        KrakenFight::CannotDie(fight->body, false);
        SetHp(fight->body, 50 * multiplier);
        const KrakenFight::Outcome killed = fight->Hit(fight->body, 50);
        CHECK(Hp(fight->body) == 0 && killed.lethal && killed.death);

        // Every other part, held alive and not.
        for (FakeGame* part : {&fight->mouth, &fight->attack_l, &fight->rock, &fight->tentacle, &fight->mast}) {
            for (const bool hold : {true, false}) {
                KrakenFight::CannotDie(*part, hold);
                SetHp(*part, 100000);
                const KrakenFight::Outcome first = fight->Hit(*part, 22);
                CHECK(first.loss == 22 * multiplier && !first.lethal && !first.death);
                SetHp(*part, 22 * multiplier);
                const KrakenFight::Outcome last = fight->Hit(*part, 22);
                CHECK(Hp(*part) == (hold ? 1 : 0) && last.lethal == !hold && last.death == !hold);
            }
        }

        // Other enemies and bosses: the multiplier's rule, and the same 1 HP hold whenever the game sets it (issue #97).
        for (FakeGame* other : {&fight->goblin, &fight->chimera}) {
            SetHp(*other, 100000);
            CHECK(fight->Hit(*other, 22).loss == 22 * multiplier);
            SetHp(*other, 22 * multiplier);
            const KrakenFight::Outcome last = fight->Hit(*other, 22);
            CHECK(Hp(*other) == 0 && last.lethal && last.death);
            KrakenFight::CannotDie(*other, true);
            SetHp(*other, 100);
            GuestRegs regs = other->DamageRegs(99);
            HealthDamageHook(&regs);
            CHECK(Hp(*other) == 100);
            SetHp(*other, 100);
            const KrakenFight::Outcome held = fight->Hit(*other, 22);
            CHECK(Hp(*other) == std::max(1, 100 - 22 * multiplier) && !held.lethal && !held.death);
            KrakenFight::CannotDie(*other, false);
        }
    }

    // Online Play locks the multiplier Off in the same fight.
    runtime_cheats_set_online(1);
    runtime_cheats_start(0, 1, 1, 100, 100);
    const auto fight = std::make_unique<KrakenFight>();
    KrakenStart(fight->kraken, true);
    CHECK(fight->Hit(fight->defense_l, 37).loss == 37);
    runtime_cheats_set_online(0);

    runtime_cheats_start(0, 1, 1, 100, 1);
    g_trace_lines.clear();
    ConfigureKrakenTrace(0, 0, false, nullptr);
    ConfigureBossTrace(0, 0, nullptr);
    SetGuestFunctions({nullptr, nullptr});
}

// Issue #97: the Chimera is held alive while its parts stand and starts its next phase only at exactly 1 HP (update
// 0x14fe50); a boss left stuck makes the game raise error 0x11, "Network error. Remaking stage." (0x2876a0).
struct ChimeraPhases {
    static constexpr int kHeldPhases = 3;
    static constexpr int32_t kPhaseHp = 5000, kAttack = 137;
    KrakenFight fight;
    int phase = 0;

    FakeGame& Chimera() { return fight.chimera; }

    // Hits until the phase moves on; false when the hold was broken (HP 0 while held) or it never reached 1.
    bool ClearHeldPhase(const std::function<void(int)>& between_hits = nullptr) {
        KrakenFight::CannotDie(Chimera(), true);
        SetHp(Chimera(), kPhaseHp);
        for (int hits = 0; Hp(Chimera()) > 1 && hits < 1000; ++hits) {
            if (between_hits) between_hits(hits);
            const KrakenFight::Outcome outcome = fight.Hit(Chimera(), kAttack);
            if (outcome.lethal || outcome.death || Hp(Chimera()) < 1) return false;
        }
        if (Hp(Chimera()) != 1) return false;
        ++phase;
        return true;
    }

    int FinalPhaseHits() {
        KrakenFight::CannotDie(Chimera(), false);
        SetHp(Chimera(), kPhaseHp);
        int hits = 0;
        KrakenFight::Outcome last;
        while (Hp(Chimera()) > 0 && hits < 1000) {
            last = fight.Hit(Chimera(), kAttack);
            ++hits;
        }
        return Hp(Chimera()) == 0 && last.lethal && last.death ? hits : -1;
    }
};

void TestChimeraDamageMultiplier() {
    for (const bool infinite_health : {false, true}) {
        for (const int multiplier : {1, 2, 5, 10, 100}) {
            runtime_cheats_start(infinite_health ? Bit(Cheat::InfiniteHealth) : 0, 1, 1, 100, multiplier);
            const auto chimera = std::make_unique<ChimeraPhases>();
            for (int i = 0; i < ChimeraPhases::kHeldPhases; ++i) CHECK(chimera->ClearHeldPhase());
            CHECK(chimera->phase == ChimeraPhases::kHeldPhases);
            const int per_hit = ChimeraPhases::kAttack * multiplier;
            CHECK(chimera->FinalPhaseHits() == (ChimeraPhases::kPhaseHp + per_hit - 1) / per_hit);
        }
    }

    // The multiplier changed or turned Off between hits of a held phase.
    runtime_cheats_start(0, 1, 1, 100, 100);
    const auto changed = std::make_unique<ChimeraPhases>();
    CHECK(changed->ClearHeldPhase([](int hit) { runtime_cheats_start(0, 1, 1, 100, hit % 2 ? 2 : 100); }));
    runtime_cheats_start(0, 1, 1, 100, 10);
    CHECK(changed->ClearHeldPhase([](int hit) {
        if (hit == 1) runtime_cheats_start(0, 1, 1, 100, 1);
    }));
    CHECK(changed->phase == 2);

    // A native hit already capped at HP - 1, at the int32 limits.
    runtime_cheats_start(0, 1, 1, 100, 100);
    const auto limits = std::make_unique<ChimeraPhases>();
    for (const int32_t hp : {2, 3, 138, INT32_MAX}) {
        KrakenFight::CannotDie(limits->Chimera(), true);
        SetHp(limits->Chimera(), hp);
        const KrakenFight::Outcome outcome = limits->fight.Hit(limits->Chimera(), INT32_MAX);
        CHECK(Hp(limits->Chimera()) == 1 && !outcome.lethal && !outcome.death);
    }

    runtime_cheats_start(0, 1, 1, 100, 1);
    ConfigureKrakenTrace(0, 0, false, nullptr);
    ConfigureBossTrace(0, 0, nullptr);
    SetGuestFunctions({nullptr, nullptr});
}

// The Chimera rules above and the stuck-boss path behind the reported Network error, in every local boot image.
void CheckChimeraDamageImage(const std::vector<uint8_t>& image) {
    const std::vector<int> phase_at_one = {0x41, 0x80, 0xbe, 0xd1, 0x38, 0x00, 0x00, 0x00, 0x0f, 0x85, -1,   -1,
                                           -1,   -1,   0x83, 0xbb, 0xb0, 0x00, 0x00, 0x00, 0x01, 0x0f, 0x85};
    const std::vector<int> held_alive = {0x41, 0x8b, 0x46, 0x34, 0x4c, 0x8d, 0xbb, 0xe0, 0x38,
                                         0x00, 0x00, 0x09, 0x83, 0xfc, 0x07, 0x00, 0x00};
    const std::vector<int> stuck_boss = {0xc7, 0x83, 0x70, 0x38, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00,
                                         0x48, 0x8b, 0x7d, 0xd0, 0xbe, 0x11, 0x00, 0x00, 0x00};
    const std::vector<int> remake = {0x41, 0x83, 0xfe, 0x11, 0x74, -1, 0x41, 0x83, 0xfe, 0x12};
    CHECK(FindPattern(image, phase_at_one).size() == 1 && FindPattern(image, held_alive).size() == 1);
    CHECK(FindPattern(image, stuck_boss).size() == 1 && FindPattern(image, remake).size() == 1);
}

// The game code the rules above stand on, in every local boot image.
void CheckKrakenDamageImage(const std::vector<uint8_t>& image) {
    const std::vector<int> floor = {0x48, 0x8d, 0x0d, -1, -1, -1, -1, 0x8b, 0x49, 0x34, 0x41, 0x85, 0x8e, 0xfc, 0x07, 0x00, 0x00};
    const std::vector<int> capped = {0xc5, 0xfa, 0x10, 0x45, 0xa4, 0xf6, 0xc3, 0x40, 0xc5, 0xfa, 0x5c, 0x45, 0xa8};
    const std::vector<int> arm_down = {0x83, 0xbf, 0xb0, 0x00, 0x00, 0x00, 0x01, 0x75, -1,   0x48, 0x8b, 0x9f, 0xe0, 0x01, 0x00,
                                       0x00, 0x80, 0xbb, 0x03, 0x01, 0x00, 0x00, 0xa1, 0x74, -1,   0xbe, 0xeb, 0x13, 0x00, 0x00};
    const std::vector<int> body_exposed = {0x48, 0x8b, 0xb3, 0x10, 0x39, 0x00, 0x00, 0x48, 0x85, 0xf6, 0x74, -1,   0x80, 0xbe,
                                           0x03, 0x01, 0x00, 0x00, 0xa1, 0x75, -1,   0x48, 0x8b, 0xb3, 0x30, 0x39, 0x00, 0x00,
                                           0x48, 0x85, 0xf6, 0x74, -1,   0x80, 0xbe, 0x03, 0x01, 0x00, 0x00, 0xa1, 0x74, -1};
    const std::vector<int> defense_held = {0x09, 0xd1, 0x48, 0xc1, 0xea, 0x20, 0x09, 0xf0, 0x48, 0xc1, 0xee, 0x20, 0x41, 0x0b, 0x46, 0x34};
    const std::vector<int> attack_held = {0x40, 0x80, 0xc6, 0x61, 0x8b, 0x83, 0xfc, 0x07, 0x00, 0x00, 0x8b, 0x8b,
                                          0xf8, 0x07, 0x00, 0x00, 0x41, 0x0b, 0x46, 0x34, 0x41, 0x0b, 0x4e, 0x0c};
    CHECK(FindPattern(image, capped).size() == 1 && FindPattern(image, arm_down).size() == 2);
    CHECK(FindPattern(image, body_exposed).size() == 1);
    CHECK(FindPattern(image, defense_held).size() == 1 && FindPattern(image, attack_held).size() == 1);
    const std::vector<size_t> tested = FindPattern(image, floor);
    CHECK(tested.size() == 1);
    if (tested.size() == 1) {
        int32_t disp;
        std::memcpy(&disp, image.data() + tested[0] + 3, 4);
        const size_t at = tested[0] + 7 + disp + 0x34;
        uint32_t bit = 0;
        if (at + 4 <= image.size()) std::memcpy(&bit, image.data() + at, 4);
        CHECK(bit == KrakenFight::kCannotDie);
    }
}

// The sites the trace and the report stand on, in every local boot image: the tentacle's unguarded read of its mast
// handle, and the class names the constructors store.
void CheckKrakenImage(const std::string& label, const std::vector<uint8_t>& image) {
    const std::vector<int> unguarded_read = {0x49, 0x8b, 0x87, 0xd8, 0x38, 0x00, 0x00, 0x80, 0xb8, 0xc1, 0x38, 0x00, 0x00, 0x00};
    CHECK(FindPattern(image, unguarded_read).size() == 1);
    const char* const classes[] = {"DcKraken_Body", "DcKraken_Mouth",   "DcKraken_DefenseArm", "DcKraken_AttackArm",
                                   "DcKraken_Rock", "DcKrakenTentacle", "DcKrakenTentacleMast"};
    for (const char* name : classes) {
        const std::vector<int> bytes(name, name + std::strlen(name) + 1);
        const std::vector<size_t> found = FindPattern(image, bytes);
        CHECK(found.size() == 1);
        if (found.size() != 1) {
            std::printf("kraken trace image %s: %s missing\n", label.c_str(), name);
            continue;
        }
        size_t stored = 0;
        for (size_t at = 3; at + 160 < 0x800000 && at + 160 < image.size(); ++at) {
            int32_t disp;
            std::memcpy(&disp, image.data() + at + 3, 4);
            if ((image[at] == 0x48 || image[at] == 0x4c) && image[at + 1] == 0x8d && (image[at + 2] & 0xc7) == 0x05 &&
                at + 7 + disp == found[0]) {
                for (size_t k = at + 7; k < at + 160; ++k) {
                    if ((image[k] == 0x48 || image[k] == 0x49 || image[k] == 0x4c || image[k] == 0x4d) && image[k + 1] == 0x89 &&
                        (image[k + 2] & 0xc0) == 0x80 && image[k + 3] == 0xb8 && image[k + 4] == 0 && image[k + 5] == 0 && image[k + 6] == 0) {
                        ++stored;
                        break;
                    }
                }
            }
        }
        CHECK(stored == 1);
    }
}

void TestKrakenImages() {
    const char* const folders[] = {"v1.03", "CUSA07001-1.00", "CUSA07001-1.02", "CUSA07001-1.03", "CUSA10209-1.00"};
    int checked = 0;
    for (const char* folder : folders) {
        std::vector<uint8_t> image;
        if (ReadBootImage(fs::path(DCP_SOURCE_DIR) / "build" / "image" / folder / "boot.bin", &image)) {
            CheckKrakenImage(folder, image);
            CheckKrakenDamageImage(image);
            CheckChimeraDamageImage(image);
            ++checked;
        }
    }
    std::vector<uint8_t> update;
    if (ReadBootImage(fs::path(DCP_SOURCE_DIR) / "build" / "research" / "image" / "CUSA10454-1.01" / "boot.bin", &update)) {
        CheckKrakenImage("CUSA10454-1.01", update);
        CheckKrakenDamageImage(update);
        CheckChimeraDamageImage(update);
        ++checked;
    }
    std::printf("kraken trace: %d local boot images checked\n", checked);
}

} // namespace

int g_cheat_uses = 0;

void CountCheatUse() {
    ++g_cheat_uses;
}

std::vector<std::pair<int, uint64_t>> g_benefits;
void RecordBenefit(int benefit, uint64_t unit) {
    g_benefits.emplace_back(benefit, unit);
}

// Character integrity (docs/ONLINE.md): runtime_cheat_used fires only where a cheat changed a game value.
void TestCheatUseSignal() {
    runtime_cheats_set_online(0);
    runtime_cheats_set_use_sink(CountCheatUse);
    runtime_cheats_set_benefit_sink(RecordBenefit);
    FakeGame player1(true, 0);
    const auto respawn = [&](int32_t lives) {
        GuestRegs regs{};
        regs.r13 = player1.Unit();
        regs.rax = static_cast<uint32_t>(lives);
        LivesHook(&regs);
    };
    const auto award = [](uint64_t gained) {
        GuestRegs regs{};
        regs.rax = gained;
        ExperienceHook(&regs);
    };
    const GuestHook* shop = FindHook("gold shop");
    alignas(16) static uint8_t save[kGoldOffset + 64];
    const auto spend = [&](int32_t before, int32_t after) {
        std::memcpy(save + kGoldOffset, &before, 4);
        GuestRegs regs{};
        regs.r12 = reinterpret_cast<uint64_t>(save);
        regs.rcx = static_cast<uint32_t>(after);
        shop->handler(&regs);
    };
    CHECK(shop != nullptr);

    g_cheat_uses = 0;
    g_benefits.clear();
    runtime_cheats_start(Bit(Cheat::InfiniteLives) | Bit(Cheat::InfiniteGold), 5);
    CHECK(g_cheat_uses == 0); // configured alone
    award(0);
    spend(500, 900); // earning is not protected
    CHECK(g_cheat_uses == 0);
    spend(500, 350);
    CHECK(g_cheat_uses == 1);
    award(100);
    respawn(2);
    CHECK(g_cheat_uses == 3);
    // Gold is the save's, experience the party's, lives the respawning player's own.
    CHECK((g_benefits == std::vector<std::pair<int, uint64_t>>{
                             {CHEAT_BENEFIT_SHARED, 0}, {CHEAT_BENEFIT_PARTY, 0}, {CHEAT_BENEFIT_UNIT, player1.Unit()}}));

    runtime_cheats_start(0, 1);
    g_cheat_uses = 0;
    runtime_cheat_toggle(int(Cheat::InfiniteLives));
    runtime_cheat_toggle(int(Cheat::InfiniteLives)); // On and Off again before anything happened
    respawn(2);
    award(100);
    spend(500, 350);
    CHECK(g_cheat_uses == 0);

    SetGuestFunctions({FakeIsDead, FakeRefillFunction, FakeGoldContext, FakeGetGold, FakeAddGold});
    const auto tick = [&] {
        GuestRegs regs = TickRegs(player1);
        PlayerTickHook(&regs);
    };
    tick(); // F10 merely open: no action requested
    CHECK(g_cheat_uses == 0);
    g_gold = {};
    g_gold.gold = kGoldMaximum;
    runtime_cheat_action(int(Action::AddGold));
    tick(); // at the maximum nothing is added
    CHECK(g_cheat_uses == 0);
    g_gold = {};
    g_gold.gold = 100;
    runtime_cheat_action(int(Action::AddGold));
    g_benefits.clear();
    tick();
    CHECK(g_gold.gold == 1100 && g_cheat_uses == 1);
    CHECK((g_benefits == std::vector<std::pair<int, uint64_t>>{{CHEAT_BENEFIT_SHARED, 0}}));

    // Skill points are one character's: its own record is named, and the budget check runs over every saved character.
    uint8_t record[0x40] = {}, frame[0x100] = {};
    const int16_t held = 30;
    std::memcpy(record + kSkillPointsOffset, &held, sizeof(held));
    const uint64_t record_at = reinterpret_cast<uint64_t>(record);
    runtime_cheats_start(Bit(Cheat::InfiniteSkillPoints), 1);
    const auto buy = [&](uint16_t left) {
        GuestRegs regs{};
        regs.r13 = left;
        regs.r14 = record_at;
        SkillPointsHook(&regs);
    };
    const auto budget = [&](uint32_t spent) {
        GuestRegs regs{};
        regs.rbp = reinterpret_cast<uint64_t>(frame) + 0x80;
        regs.r12 = 40;
        regs.r13 = spent;
        regs.r15 = record_at;
        SkillBudgetHook(&regs);
    };
    g_benefits.clear();
    buy(45);
    budget(30);
    CHECK(g_benefits.empty());
    buy(20);
    budget(50);
    CHECK((g_benefits == std::vector<std::pair<int, uint64_t>>{{CHEAT_BENEFIT_RECORD, record_at}, {CHEAT_BENEFIT_RECORD, record_at}}));

    // Online Play keeps every cheat off: nothing changes, nothing is signalled, not even a direct call.
    runtime_cheats_set_online(1);
    g_cheat_uses = 0;
    runtime_cheats_start((1u << kCheatCount) - 1, 100, 4, 0, 100);
    respawn(2);
    award(100);
    spend(500, 350);
    runtime_cheat_action(int(Action::AddGold));
    tick();
    runtime_cheat_used();
    g_benefits.clear();
    runtime_cheat_used_by(player1.Unit());
    runtime_cheat_used_shared();
    CHECK(g_cheat_uses == 0 && g_benefits.empty() && runtime_cheats_online_locked() == 1);

    runtime_cheats_set_online(0);
    runtime_cheats_set_use_sink(nullptr);
    runtime_cheats_set_benefit_sink(nullptr);
    SetGuestFunctions(GuestFunctions{});
    runtime_cheats_start(0, 1);

    const std::string loader = ReadSource("src/loader.c");
    const size_t lock = loader.find("runtime_cheats_set_online(runtime_online_play_enabled());");
    const size_t sink = loader.find("runtime_cheats_set_use_sink(cheat_used);");
    CHECK(lock != std::string::npos && sink != std::string::npos && lock < sink);
    CHECK(loader.find("runtime_cheats_set_benefit_sink(cheat_benefit);") != std::string::npos);
    const size_t relay = loader.find("static void cheat_benefit(int benefit, uint64_t unit_or_owner) {");
    CHECK(relay != std::string::npos &&
          loader.find("runtime_integrity_cheat_benefit(benefit, unit_or_owner);", relay) < loader.find('}', relay) &&
          loader.find("combat_statistics_integrity_changed();", relay) < loader.find('}', relay));
    CHECK(loader.find("runtime_online_set_integrity_source(combat_statistics_party_integrity, runtime_online_active());") !=
          std::string::npos);
}

// CHARACTER-INTEGRITY-AUTOMATED-COVERAGE-E7B4D9: each hook names the one it benefited, only where it changed a value, and
// nothing is named for an enemy, for a cheat that is Off or while Online Play locks cheats.
using Proofs = std::map<std::string, std::set<std::string>>;

void Prove(Proofs& proofs, const std::string& cheat, const char* path, int failures_before) {
    if (g_failures == failures_before) proofs[cheat].insert(path);
}

void TestCheatBenefitsByHook(Proofs& proofs) {
    using Benefits = std::vector<std::pair<int, uint64_t>>;
    runtime_cheats_set_online(0);
    runtime_cheats_set_benefit_sink(RecordBenefit);
    FakeGame player1(true, 0), player2(true, 1), ally(true, 1), enemy(false, 0);
    ally.SetClass(kSorceressClass);
    alignas(16) uint8_t item[0x60] = {};
    alignas(16) static uint8_t frame[0x400];
    const auto seen = [](const std::function<void()>& act) {
        g_benefits.clear();
        act();
        return g_benefits;
    };
    const auto unit_of = [](uint64_t who) { return Benefits{{CHEAT_BENEFIT_UNIT, who}}; };
    const auto use = [&](const FakeGame& game, uint8_t uses) {
        FakeGame::Store<uint8_t>(item + kItemUsesOffset, uses);
        GuestRegs regs{};
        regs.rdi = reinterpret_cast<uint64_t>(item);
        regs.r12 = game.Owner();
        SkillUseHook(&regs);
    };
    alignas(16) uint8_t bag[kEquipmentSlotLimit * kBagItemSize] = {};
    const auto mirror = [&](const FakeGame& game, uint8_t uses) {
        FakeGame::Store<uint8_t>(bag + kItemUsesOffset, uses);
        GuestRegs regs{};
        regs.rdi = reinterpret_cast<uint64_t>(bag);
        regs.rsi = 0;
        regs.r12 = game.Owner();
        SkillUseMirrorHook(&regs);
    };
    const auto wear = [&](const FakeGame& game, uint16_t effect, uint8_t uses) {
        FakeGame::Store<uint16_t>(item, effect);
        FakeGame::Store<uint32_t>(item + kItemFlagsOffset, kItemEffectCountMask);
        FakeGame::Store<uint8_t>(item + kItemUsesOffset, uses);
        GuestRegs regs{};
        regs.rdi = reinterpret_cast<uint64_t>(item);
        regs.rbx = game.Unit() + kUnitEquipmentOffset;
        SkillItemWearHook(&regs);
    };
    const auto durability = [&](const FakeGame& game, int32_t delta) {
        std::memset(frame, 0, sizeof(frame));
        const uint64_t unit = game.Unit();
        std::memcpy(frame + 0x400 - 0x308 - 0x40, &unit, 8);
        std::memcpy(frame + 0x400 - 0x2fc - 0x40, &delta, 4);
        GuestRegs regs{};
        regs.rbp = reinterpret_cast<uint64_t>(frame) + 0x400 - 0x40;
        DurabilityHook(&regs);
    };
    const auto each_site = [&](const FakeGame& game, uint16_t effect) {
        return seen([&] {
            use(game, 5);
            mirror(game, 5);
            wear(game, effect, 5);
        });
    };

    runtime_cheats_start(0, 1);
    CHECK(seen([&] { use(player1, 5); mirror(player1, 5); wear(player1, 0x1d7, 5); durability(player1, -1000); }).empty());

    int from = g_failures;
    runtime_cheats_start(Bit(Cheat::InfiniteSkillUses), 1);
    CHECK(each_site(player1, 0x1d7) == (Benefits{{CHEAT_BENEFIT_UNIT, player1.Owner()}, {CHEAT_BENEFIT_UNIT, player1.Owner()},
                                                 {CHEAT_BENEFIT_UNIT, player1.Unit()}}));
    CHECK(seen([&] { use(player1, 0); mirror(player1, 0); wear(player1, 0x1d7, 0); }).empty());
    CHECK(each_site(player2, 0x1d7).empty() && each_site(enemy, 0x1d7).empty());
    runtime_cheats_set_slot_human(FakeHumanSlot);
    CHECK(seen([&] { use(player2, 5); }) == unit_of(player2.Owner()));
    runtime_cheats_set_slot_human(nullptr);
    for (const char* path : {"use", "mirror", "wear"}) Prove(proofs, kInfiniteSkillUsesKey, path, from);

    from = g_failures;
    runtime_cheats_start(Bit(Cheat::InfiniteItems), 1);
    CHECK(seen([&] { wear(player1, 0x1dc, 5); }) == unit_of(player1.Unit()));
    CHECK(seen([&] { wear(player1, 0x1d7, 5); wear(player2, 0x1dc, 5); wear(enemy, 0x1dc, 5); }).empty());
    runtime_cheats_set_slot_human(FakeHumanSlot);
    CHECK(seen([&] { wear(player2, 0x1dc, 5); }) == unit_of(player2.Unit()));
    runtime_cheats_set_slot_human(nullptr);
    CHECK(seen([&] {
              FakeGame::Store<uint16_t>(item, 0x1dc);
              FakeGame::Store<uint32_t>(item + kItemFlagsOffset, kItemEffectCountMask);
              FakeGame::Store<uint8_t>(item + kItemUsesOffset, 5);
              GuestRegs regs{};
              regs.rdi = reinterpret_cast<uint64_t>(item);
              regs.rbx = kUnitEquipmentOffset;
              SkillItemWearHook(&regs);
          }).empty()); // the unit cannot be read: nothing is credited
    Prove(proofs, kInfiniteItemsKey, "wear", from);

    from = g_failures;
    runtime_cheats_start(Bit(Cheat::InfiniteAllySkillUses), 1);
    CHECK(each_site(player2, 0x1d7) == (Benefits{{CHEAT_BENEFIT_UNIT, player2.Owner()}, {CHEAT_BENEFIT_UNIT, player2.Owner()},
                                                 {CHEAT_BENEFIT_UNIT, player2.Unit()}}));
    CHECK(each_site(player1, 0x1d7).empty() && each_site(enemy, 0x1d7).empty());
    runtime_cheats_set_slot_human(FakeHumanSlot);
    CHECK(each_site(player2, 0x1d7).empty());
    runtime_cheats_set_slot_human(nullptr);
    for (const char* path : {"use", "mirror", "wear"}) Prove(proofs, kInfiniteAllySkillUsesKey, path, from);

    from = g_failures;
    runtime_cheats_start(Bit(Cheat::InfiniteAllyItems), 1);
    CHECK(seen([&] { wear(player2, 0x1dc, 5); }) == unit_of(player2.Unit()));
    CHECK(seen([&] { wear(player2, 0x1d7, 5); wear(player1, 0x1dc, 5); wear(enemy, 0x1dc, 5); }).empty());
    runtime_cheats_set_slot_human(FakeHumanSlot);
    CHECK(seen([&] { wear(player2, 0x1dc, 5); }).empty());
    runtime_cheats_set_slot_human(nullptr);
    Prove(proofs, kInfiniteAllyItemsKey, "wear", from);

    from = g_failures;
    runtime_cheats_start(Bit(Cheat::InfiniteDurability), 1);
    CHECK(seen([&] { durability(player1, -1000); }) == unit_of(player1.Unit()));
    CHECK(seen([&] { durability(player1, 700); durability(player2, -1000); durability(enemy, -1000); }).empty());
    runtime_cheats_set_slot_human(FakeHumanSlot);
    CHECK(seen([&] { durability(player2, -1000); }) == unit_of(player2.Unit()));
    runtime_cheats_set_slot_human(nullptr);
    CHECK(seen([&] { durability(ally, 0); }).empty());
    Prove(proofs, kInfiniteDurabilityKey, "wear", from);
    from = g_failures;
    runtime_cheats_start(Bit(Cheat::InfiniteAllyDurability), 1);
    CHECK(seen([&] { durability(ally, -1000); }) == unit_of(ally.Unit()));
    CHECK(seen([&] { durability(player1, -1000); durability(enemy, -1000); }).empty());
    runtime_cheats_set_slot_human(FakeHumanSlot);
    CHECK(seen([&] { durability(ally, -1000); }).empty());
    runtime_cheats_set_slot_human(nullptr);
    Prove(proofs, kInfiniteAllyDurabilityKey, "wear", from);

    runtime_cheats_set_online(1);
    runtime_cheats_start((1u << kCheatCount) - 1, 100, 4, 0, 100);
    CHECK(seen([&] { use(player1, 5); mirror(player1, 5); wear(player1, 0x1d7, 5); durability(player1, -1000); }).empty());

    runtime_cheats_set_online(0);
    runtime_cheats_set_benefit_sink(nullptr);
    runtime_cheats_start(0, 1);
}

// CHARACTER-INTEGRITY-COMPLETE-COVERAGE-F3A8C7: every cheat, action and setting of the catalog against the hook that
// applies it. Each one names the character that gained only where a game value changed, never for an enemy, an AI ally of
// another cheat, a unit the game cannot identify at that moment, a cheat that is Off, or while Online Play locks cheats.
// What the catalog lists must be proved here, so a new entry fails until it is classified and tested.
void TestCheatBenefitMatrix() {
    using Benefits = std::vector<std::pair<int, uint64_t>>;
    Proofs proofs;
    runtime_cheats_set_online(0);
    runtime_cheats_set_slot_human(nullptr);
    runtime_cheats_set_benefit_sink(RecordBenefit);
    SetGuestFunctions(GuestFunctions{});
    TestCheatBenefitsByHook(proofs);
    runtime_cheats_set_online(0);
    runtime_cheats_set_benefit_sink(RecordBenefit);

    FakeGame player1(true, 0), second(true, 1), ally(true, 1), elf2(true, 1), enemy(false, 0);
    ally.SetClass(kSorceressClass);
    second.SetClass(kSorceressClass);
    const auto seen = [](const std::function<void()>& act) {
        g_benefits.clear();
        act();
        return g_benefits;
    };
    const auto by = [](const FakeGame& game) { return Benefits{{CHEAT_BENEFIT_UNIT, game.Unit()}}; };
    const auto party = Benefits{{CHEAT_BENEFIT_PARTY, 0}};
    const auto human_second = [&](const std::function<void()>& act) {
        runtime_cheats_set_slot_human(FakeHumanSlot);
        const Benefits result = seen(act);
        runtime_cheats_set_slot_human(nullptr);
        return result;
    };
    const auto locked = [&](unsigned mask, const std::function<void()>& act) {
        runtime_cheats_set_online(1);
        runtime_cheats_start(mask, 100, 4, 0, 100);
        const Benefits result = seen(act);
        runtime_cheats_set_online(0);
        return result;
    };
    const auto tick = [](const FakeGame& game) {
        GuestRegs regs = TickRegs(game);
        PlayerTickHook(&regs);
    };
    const auto hit = [](FakeGame& game, int32_t amount) {
        GuestRegs regs = game.DamageRegs(amount);
        HealthDamageHook(&regs);
    };

    // Infinite Health and Infinite Ally Health: the damage function, and the tick that puts back what changed HP otherwise.
    int from = g_failures;
    runtime_cheats_start(0, 1);
    CHECK(seen([&] { hit(player1, 50); hit(ally, 50); hit(enemy, 50); }).empty());
    runtime_cheats_start(Bit(Cheat::InfiniteHealth), 1);
    CHECK(seen([&] { hit(player1, 0); }).empty());
    CHECK(seen([&] { hit(player1, 50); }) == by(player1) && seen([&] { hit(player1, -30); }) == by(player1));
    CHECK(seen([&] { hit(ally, 50); hit(enemy, 50); }).empty());
    CHECK(human_second([&] { hit(second, 50); }) == by(second));
    FakeGame::Store<uint64_t>(player1.frame + 0x100, 0);
    CHECK(seen([&] { hit(player1, 50); }).empty());
    FakeGame::Store<uint64_t>(player1.frame + 0x100, player1.Unit());
    CHECK(seen([&] {
              GuestRegs regs = player1.DamageRegs(50);
              regs.r15 = 0x1234;
              HealthDamageHook(&regs);
          }).empty());
    CHECK(locked(Bit(Cheat::InfiniteHealth), [&] { hit(player1, 50); }).empty());
    Prove(proofs, kInfiniteHealthKey, "hit", from);

    from = g_failures;
    runtime_cheats_start(Bit(Cheat::InfiniteAllyHealth), 1);
    CHECK(seen([&] { hit(ally, 50); }) == by(ally) && seen([&] { hit(ally, -30); }) == by(ally));
    CHECK(seen([&] { hit(ally, 0); hit(player1, 50); hit(enemy, 50); }).empty());
    CHECK(human_second([&] { hit(ally, 50); }).empty());
    CHECK(locked(Bit(Cheat::InfiniteAllyHealth), [&] { hit(ally, 50); }).empty());
    Prove(proofs, kInfiniteAllyHealthKey, "hit", from);

    SetGuestFunctions(HealthFunctions());
    g_refill = {};
    g_now_ms = 1000000; // far past any snapshot an earlier test left in the hooks
    const auto advance = [&] { g_now_ms += 16; };
    runtime_cheats_start(0, 1);
    tick(player1); // with both health cheats Off the hooks forget every snapshot
    from = g_failures;
    runtime_cheats_start(Bit(Cheat::InfiniteHealth), 1);
    SetHp(player1, 734);
    advance();
    CHECK(seen([&] { tick(player1); }).empty()); // the snapshot itself changes nothing
    SetHp(player1, 10);
    advance();
    CHECK(seen([&] { tick(player1); }) == by(player1) && Hp(player1) == 734);
    advance();
    CHECK(seen([&] { tick(player1); }).empty()); // nothing left to put back
    SetHp(enemy, 900);
    advance();
    CHECK(seen([&] { tick(enemy); SetHp(enemy, 5); tick(enemy); }).empty() && Hp(enemy) == 5);
    g_refill.dead = true;
    SetHp(player1, 0);
    advance();
    CHECK(seen([&] { tick(player1); }).empty()); // a dead unit is not brought back
    g_refill.dead = false;
    runtime_cheats_set_online(1);
    runtime_cheats_start(Bit(Cheat::InfiniteHealth), 1);
    SetHp(player1, 400);
    CHECK(seen([&] { tick(player1); SetHp(player1, 20); tick(player1); }).empty());
    runtime_cheats_set_online(0);
    Prove(proofs, kInfiniteHealthKey, "hold", from);

    runtime_cheats_start(0, 1);
    tick(player1);
    from = g_failures;
    runtime_cheats_start(Bit(Cheat::InfiniteAllyHealth), 1);
    SetHp(ally, 400);
    advance();
    CHECK(seen([&] { tick(ally); }).empty());
    SetHp(ally, 1000);
    advance();
    CHECK(seen([&] { tick(ally); }) == by(ally) && Hp(ally) == 400);
    CHECK(human_second([&] { SetHp(ally, 9); tick(ally); SetHp(ally, 90); tick(ally); }).empty());
    Prove(proofs, kInfiniteAllyHealthKey, "hold", from);

    // Fill Health, Set Low Health and their ally forms: only Player 1's tick runs them, only for a living unit.
    runtime_cheats_start(0, 1);
    g_refill.fill_hp = 1000;
    const auto press = [&](Action action) {
        advance();
        tick(ally);
        runtime_cheat_action(int(action));
        tick(player1);
    };
    for (const Action action : {Action::FillHealth, Action::SetLowHealth}) {
        from = g_failures;
        SetHp(player1, 500);
        CHECK(seen([&] { tick(player1); }).empty());
        CHECK(seen([&] { runtime_cheat_action(int(action)); tick(ally); tick(second); tick(enemy); }).empty());
        CHECK(seen([&] { tick(player1); }) == by(player1));
        g_refill.dead = true;
        CHECK(seen([&] { runtime_cheat_action(int(action)); tick(player1); }).empty());
        g_refill.dead = false;
        runtime_cheats_set_online(1);
        runtime_cheats_start(0, 1);
        CHECK(seen([&] { runtime_cheat_action(int(action)); tick(player1); }).empty());
        runtime_cheats_set_online(0);
        runtime_cheats_start(0, 1);
        Prove(proofs, action == Action::FillHealth ? "Fill Health" : "Set Low Health", "run", from);
    }
    for (const Action action : {Action::FillAllyHealth, Action::SetAllyLowHealth}) {
        from = g_failures;
        SetHp(ally, 300);
        CHECK(seen([&] { press(action); }) == by(ally));
        CHECK(human_second([&] { press(action); }).empty());
        g_now_ms += 1000; // the ally has not ticked lately
        CHECK(seen([&] { runtime_cheat_action(int(action)); tick(player1); }).empty());
        Prove(proofs, action == Action::FillAllyHealth ? "Fill Ally Health" : "Set Ally Low Health", "run", from);
    }
    SetGuestFunctions(GuestFunctions{});
    g_refill = {};

    // Damage Taken scales a local player's loss only; a hit that still lands at the smallest scale changes nothing.
    from = g_failures;
    runtime_cheats_start(0, 1, 1, 100);
    CHECK(seen([&] { hit(player1, 50); }).empty());
    runtime_cheats_start(0, 1, 1, 50);
    CHECK(seen([&] { hit(player1, 50); }) == by(player1));
    CHECK(seen([&] { hit(player1, -30); hit(player1, 0); hit(enemy, 50); hit(ally, 50); }).empty());
    CHECK(human_second([&] { hit(second, 50); }) == by(second));
    runtime_cheats_start(0, 1, 1, 25);
    CHECK(seen([&] { hit(player1, 1); }).empty());
    CHECK(locked(0, [&] { hit(player1, 50); }).empty());
    Prove(proofs, "damage_taken", "hit", from);

    // Infinite Mana and Infinite Ally Mana: the cast's cost and the sustained drain.
    const auto cast = [](FakeGame& game, uint32_t consume) {
        GuestRegs regs{};
        regs.rdi = game.Unit();
        regs.rcx = consume;
        ManaCostHook(&regs);
    };
    const auto drain = [](FakeGame& game, int32_t delta) {
        GuestRegs regs{};
        regs.rdi = game.Unit();
        regs.rsi = static_cast<uint32_t>(delta);
        ManaDrainHook(&regs);
    };
    from = g_failures;
    runtime_cheats_start(0, 1);
    CHECK(seen([&] { cast(player1, 1); drain(player1, -1); }).empty());
    runtime_cheats_start(Bit(Cheat::InfiniteMana), 1);
    CHECK(seen([&] { cast(player1, 0); }).empty() && seen([&] { cast(player1, 1); }) == by(player1));
    CHECK(seen([&] { cast(ally, 1); cast(enemy, 1); drain(ally, -1); drain(enemy, -1); }).empty());
    CHECK(human_second([&] { cast(second, 1); }) == by(second));
    CHECK(locked(Bit(Cheat::InfiniteMana), [&] { cast(player1, 1); drain(player1, -1); }).empty());
    Prove(proofs, kInfiniteManaKey, "cost", from);
    from = g_failures;
    runtime_cheats_start(Bit(Cheat::InfiniteMana), 1);
    CHECK(seen([&] { drain(player1, 5); drain(player1, 0); }).empty() && seen([&] { drain(player1, -1); }) == by(player1));
    CHECK(human_second([&] { drain(second, -1); }) == by(second));
    Prove(proofs, kInfiniteManaKey, "drain", from);

    from = g_failures;
    runtime_cheats_start(Bit(Cheat::InfiniteAllyMana), 1);
    CHECK(seen([&] { cast(ally, 0); }).empty() && seen([&] { cast(ally, 1); }) == by(ally));
    CHECK(seen([&] { cast(player1, 1); cast(enemy, 1); drain(player1, -1); drain(enemy, -1); }).empty());
    CHECK(human_second([&] { cast(ally, 1); cast(second, 1); drain(ally, -1); }).empty());
    CHECK(locked(Bit(Cheat::InfiniteAllyMana), [&] { cast(ally, 1); }).empty());
    Prove(proofs, kInfiniteAllyManaKey, "cost", from);
    from = g_failures;
    runtime_cheats_start(Bit(Cheat::InfiniteAllyMana), 1);
    CHECK(seen([&] { drain(ally, 5); }).empty() && seen([&] { drain(ally, -1); }) == by(ally));
    Prove(proofs, kInfiniteAllyManaKey, "drain", from);

    // Infinite Mana and Infinite Ally Mana refill through the game's own fill function: a benefit only where mana was
    // missing, for the unit that received it.
    SetGuestFunctions(ManaFunctions(true));
    FakeGame fighter(true, 0);
    fighter.SetClass(0);
    player1.SetClass(kSorceressClass);
    const auto set_mana = [](FakeGame& game, int16_t current, int32_t maximum) {
        FakeGame::Store<int16_t>(game.unit + kFakeManaOffset, current);
        FakeGame::Store<float>(game.unit + kFakeManaMaxOffset, static_cast<float>(maximum));
    };
    const auto mana_of = [](const FakeGame& game) { return FakeGame::Load<int16_t>(game.unit + kFakeManaOffset); };
    const auto restart = [](unsigned mask) {
        g_refill = {};
        runtime_cheats_start(mask, 1);
    };
    for (FakeGame* game : {&player1, &second, &ally, &enemy, &fighter}) {
        FakeGame::Store<int32_t>(game->unit + kUnitHpOffset, 500);
        set_mana(*game, 120, 300);
    }
    from = g_failures;
    restart(0);
    CHECK(seen([&] { tick(player1); }).empty() && mana_of(player1) == 120 && g_refill.calls == 0);
    restart(Bit(Cheat::InfiniteMana));
    set_mana(player1, 300, 300);
    CHECK(seen([&] { tick(player1); }).empty() && mana_of(player1) == 300 && runtime_cheat_refills_pending() == 0);
    restart(Bit(Cheat::InfiniteMana));
    set_mana(player1, 120, 300);
    CHECK(seen([&] { tick(enemy); tick(ally); }).empty() && runtime_cheat_refills_pending() != 0);
    CHECK(human_second([&] { tick(second); }).empty() && mana_of(second) == 120);
    CHECK(seen([&] { tick(player1); }) == by(player1) && mana_of(player1) == 300 && runtime_cheat_refills_pending() == 0);
    CHECK(seen([&] { tick(player1); }).empty() && g_refill.calls == 1);
    restart(Bit(Cheat::InfiniteMana));
    set_mana(fighter, 0, 0);
    CHECK(seen([&] { tick(fighter); }).empty() && mana_of(fighter) == 0 && runtime_cheat_refills_pending() == 0);
    restart(Bit(Cheat::InfiniteMana));
    set_mana(player1, 10, 300);
    g_refill.dead = true;
    CHECK(seen([&] { tick(player1); }).empty() && mana_of(player1) == 10 && runtime_cheat_refills_pending() != 0);
    g_refill.dead = false;
    CHECK(seen([&] { tick(player1); }) == by(player1) && mana_of(player1) == 300);
    restart(Bit(Cheat::InfiniteMana));
    set_mana(player1, 10, 300);
    FakeGame orphan(true, 0);
    FakeGame::Store<uint64_t>(orphan.unit + kUnitOwnerOffset, 0);
    CHECK(seen([&] { tick(orphan); }).empty() && runtime_cheat_refills_pending() != 0);
    set_mana(player1, 10, 300);
    CHECK(locked(Bit(Cheat::InfiniteMana), [&] { tick(player1); }).empty() && mana_of(player1) == 10);
    runtime_cheats_start(0, 1);
    CHECK(seen([&] { tick(ally); }).empty());
    SetGuestFunctions({nullptr, nullptr});
    restart(Bit(Cheat::InfiniteMana));
    set_mana(player1, 10, 300);
    CHECK(seen([&] { tick(player1); }).empty() && mana_of(player1) == 10);
    SetGuestFunctions(ManaFunctions(true));
    Prove(proofs, kInfiniteManaKey, "refill", from);

    from = g_failures;
    restart(Bit(Cheat::InfiniteAllyMana));
    set_mana(player1, 120, 300);
    set_mana(fighter, 120, 300);
    set_mana(ally, 300, 300);
    CHECK(seen([&] { tick(ally); }).empty() && mana_of(ally) == 300);
    set_mana(ally, 50, 200);
    CHECK(seen([&] { tick(player1); tick(enemy); tick(fighter); }).empty() && mana_of(player1) == 120);
    CHECK(human_second([&] { tick(second); }).empty() && mana_of(second) == 120);
    CHECK(seen([&] { tick(ally); }) == by(ally) && mana_of(ally) == 200);
    CHECK(seen([&] { tick(ally); }).empty());
    set_mana(ally, 20, 200);
    CHECK(seen([&] { tick(ally); }) == by(ally) && mana_of(ally) == 200);
    FakeGame fighter_ally(true, 2);
    fighter_ally.SetClass(0);
    set_mana(fighter_ally, 5, 100);
    CHECK(seen([&] { tick(fighter_ally); }).empty() && mana_of(fighter_ally) == 5);
    set_mana(ally, 20, 200);
    g_refill.dead = true;
    CHECK(seen([&] { tick(ally); }).empty() && mana_of(ally) == 20);
    g_refill.dead = false;
    FakeGame::Store<int32_t>(ally.unit + kUnitHpOffset, 0);
    CHECK(seen([&] { tick(ally); }).empty() && mana_of(ally) == 20);
    FakeGame::Store<int32_t>(ally.unit + kUnitHpOffset, 500);
    CHECK(locked(Bit(Cheat::InfiniteAllyMana), [&] { tick(ally); }).empty() && mana_of(ally) == 20);
    restart(Bit(Cheat::InfiniteMana));
    CHECK(seen([&] { tick(ally); }).empty() && mana_of(ally) == 20);
    Prove(proofs, kInfiniteAllyManaKey, "refill", from);

    // The refill is a mana benefit only when the 16-bit current MP rose: whatever else the fill changes inside the unit,
    // or nothing at all, is not.
    const auto window = [](const FakeGame& game) {
        return std::vector<uint8_t>(game.unit + 0x80, game.unit + 0x120);
    };
    const auto noise_offsets = {0x80u, 0xb7u, 0xbau, 0xc0u, 0x104u, 0x10cu, 0x11fu};
    const auto prepare = [&](unsigned mask, FakeGame& game, int16_t current, int32_t maximum) {
        restart(mask);
        set_mana(game, current, maximum);
    };
    const auto noisy = [&](uint32_t offset, uint32_t hp_delta) {
        g_refill.noise_offset = offset;
        g_refill.noise_hp_delta = hp_delta;
    };
    SetGuestFunctions(ManaFunctions(true));
    from = g_failures;
    for (const uint32_t offset : noise_offsets) {
        prepare(Bit(Cheat::InfiniteMana), player1, 300, 300);
        noisy(offset, 0);
        const std::vector<uint8_t> before = window(player1);
        CHECK(seen([&] { tick(player1); }).empty() && g_refill.calls == 1 && runtime_cheat_refills_pending() == 0);
        CHECK(window(player1) != before && mana_of(player1) == 300); // the previous whole-window comparison would have marked this
        prepare(Bit(Cheat::InfiniteMana), player1, 120, 300);
        noisy(offset, 0);
        CHECK(seen([&] { tick(player1); }) == by(player1) && mana_of(player1) == 300);
        CHECK(seen([&] { tick(player1); }).empty());
    }
    prepare(Bit(Cheat::InfiniteMana), player1, 300, 300);
    noisy(0, 7);
    CHECK(seen([&] { tick(player1); }).empty() && mana_of(player1) == 300 && FakeGame::Load<int32_t>(player1.unit + kUnitHpOffset) == 507);
    FakeGame::Store<int32_t>(player1.unit + kUnitHpOffset, 500);
    prepare(Bit(Cheat::InfiniteMana), player1, 120, 300);
    noisy(0, 7);
    CHECK(seen([&] { tick(player1); }) == by(player1));
    FakeGame::Store<int32_t>(player1.unit + kUnitHpOffset, 500);
    g_refill.noise_offset = g_refill.noise_hp_delta = 0;
    prepare(Bit(Cheat::InfiniteMana), player1, 299, 300);
    CHECK(seen([&] { tick(player1); }) == by(player1) && mana_of(player1) == 300);
    prepare(Bit(Cheat::InfiniteMana), player1, -5, 300);
    CHECK(seen([&] { tick(player1); }) == by(player1) && mana_of(player1) == 300);
    prepare(Bit(Cheat::InfiniteMana), player1, 400, 300);
    CHECK(seen([&] { tick(player1); }).empty() && mana_of(player1) == 400 && g_refill.calls == 1);
    prepare(Bit(Cheat::InfiniteMana), player1, 120, 0);
    CHECK(seen([&] { tick(player1); }).empty() && mana_of(player1) == 120);
    prepare(Bit(Cheat::InfiniteMana), fighter, 0, 0);
    noisy(0xc0, 3);
    CHECK(seen([&] { tick(fighter); }).empty() && g_refill.calls == 0 && runtime_cheat_refills_pending() == 0);
    FakeGame::Store<int32_t>(fighter.unit + kUnitHpOffset, 500);
    prepare(Bit(Cheat::InfiniteMana), player1, 300, 300);
    noisy(0xc0, 0);
    const Benefits twice_player1{{CHEAT_BENEFIT_UNIT, player1.Unit()}, {CHEAT_BENEFIT_UNIT, player1.Unit()}};
    CHECK(seen([&] { cast(player1, 1); drain(player1, -1); }) == twice_player1);
    prepare(0, player1, 120, 300);
    noisy(0xc0, 3);
    CHECK(seen([&] { tick(player1); tick(ally); tick(second); }).empty() && g_refill.calls == 0 && mana_of(player1) == 120);
    prepare(Bit(Cheat::InfiniteMana), player1, 120, 300);
    noisy(0xc0, 0);
    CHECK(human_second([&] { tick(second); tick(enemy); tick(ally); }).empty() && g_refill.calls == 0);
    prepare(Bit(Cheat::InfiniteMana), player1, 120, 300);
    CHECK(locked(Bit(Cheat::InfiniteMana), [&] { tick(player1); }).empty() && mana_of(player1) == 120);
    FakeGame orphan_mana(true, 0);
    FakeGame::Store<uint64_t>(orphan_mana.unit + kUnitOwnerOffset, 0);
    prepare(Bit(Cheat::InfiniteMana), orphan_mana, 10, 300);
    noisy(0xc0, 0);
    CHECK(seen([&] { tick(orphan_mana); }).empty() && g_refill.calls == 0 && runtime_cheat_refills_pending() != 0 &&
          mana_of(orphan_mana) == 10);
    Prove(proofs, kInfiniteManaKey, "refill-specific", from);

    from = g_failures;
    for (const uint32_t offset : noise_offsets) {
        prepare(Bit(Cheat::InfiniteAllyMana), ally, 200, 200);
        noisy(offset, 0);
        const std::vector<uint8_t> before = window(ally);
        CHECK(seen([&] { tick(ally); }).empty() && g_refill.calls == 1 && window(ally) != before && mana_of(ally) == 200);
        set_mana(ally, 20, 200);
        CHECK(seen([&] { tick(ally); }) == by(ally) && mana_of(ally) == 200);
        CHECK(seen([&] { tick(ally); }).empty());
    }
    prepare(Bit(Cheat::InfiniteAllyMana), ally, 200, 200);
    noisy(0, 9);
    CHECK(seen([&] { tick(ally); }).empty() && mana_of(ally) == 200);
    FakeGame::Store<int32_t>(ally.unit + kUnitHpOffset, 500);
    g_refill.noise_offset = g_refill.noise_hp_delta = 0;
    set_mana(player1, 120, 300);
    set_mana(ally, 20, 200);
    CHECK(seen([&] { tick(player1); tick(ally); tick(enemy); }) == by(ally) && mana_of(player1) == 120);
    prepare(Bit(Cheat::InfiniteAllyMana), ally, 200, 200);
    noisy(0xc0, 0);
    const Benefits twice_ally{{CHEAT_BENEFIT_UNIT, ally.Unit()}, {CHEAT_BENEFIT_UNIT, ally.Unit()}};
    CHECK(seen([&] { cast(ally, 1); drain(ally, -1); }) == twice_ally);
    prepare(0, ally, 20, 200);
    CHECK(seen([&] { tick(ally); }).empty() && g_refill.calls == 0);
    prepare(Bit(Cheat::InfiniteAllyMana), enemy, 20, 200);
    CHECK(seen([&] { tick(enemy); }).empty() && g_refill.calls == 0 && mana_of(enemy) == 20);
    prepare(Bit(Cheat::InfiniteAllyMana), fighter_ally, 0, 0);
    noisy(0xc0, 0);
    CHECK(seen([&] { tick(fighter_ally); }).empty() && g_refill.calls == 0);
    FakeGame ally_without_identity(true, 1);
    ally_without_identity.SetClass(kSorceressClass);
    FakeGame::Store<uint64_t>(ally_without_identity.unit + kUnitOwnerOffset, 0);
    FakeGame::Store<int32_t>(ally_without_identity.unit + kUnitHpOffset, 500);
    set_mana(ally_without_identity, 10, 100);
    CHECK(seen([&] { tick(ally_without_identity); }).empty() && g_refill.calls == 0 && mana_of(ally_without_identity) == 10);
    set_mana(ally, 20, 200);
    CHECK(locked(Bit(Cheat::InfiniteAllyMana), [&] { tick(ally); }).empty() && mana_of(ally) == 20);
    Prove(proofs, kInfiniteAllyManaKey, "refill-specific", from);

    // A build whose fill function was not verified cannot tell a mana rise from another change: the refill is not run,
    // nothing is marked, the cost and drain hooks keep working, and one diagnostic is printed per installation.
    from = g_failures;
    SetGuestFunctions(ManaFunctions(false));
    CHECK(ManaLayoutNotices() == 0);
    for (const int16_t current : {int16_t(300), int16_t(120)}) {
        prepare(Bit(Cheat::InfiniteMana), player1, current, 300);
        noisy(0xc0, 3);
        CHECK(seen([&] { tick(player1); tick(player1); }).empty() && g_refill.calls == 0 && mana_of(player1) == current &&
              runtime_cheat_refills_pending() == 0);
        FakeGame::Store<int32_t>(player1.unit + kUnitHpOffset, 500);
    }
    CHECK(ManaLayoutNotices() == 1);
    prepare(Bit(Cheat::InfiniteMana), player1, 120, 300);
    CHECK(seen([&] { cast(player1, 1); }) == by(player1) && seen([&] { drain(player1, -1); }) == by(player1) && g_refill.calls == 0);
    CHECK(locked(Bit(Cheat::InfiniteMana), [&] { tick(player1); cast(player1, 1); drain(player1, -1); }).empty() && g_refill.calls == 0);
    prepare(Bit(Cheat::InfiniteMana), fighter, 0, 0);
    CHECK(seen([&] { tick(fighter); }).empty() && g_refill.calls == 0 && runtime_cheat_refills_pending() == 0);
    SetGuestFunctions(ManaFunctions(false));
    for (const int16_t current : {int16_t(200), int16_t(20)}) {
        prepare(Bit(Cheat::InfiniteAllyMana), ally, current, 200);
        noisy(0xc0, 3);
        CHECK(seen([&] { tick(ally); tick(ally); tick(ally); }).empty() && g_refill.calls == 0 && mana_of(ally) == current);
        FakeGame::Store<int32_t>(ally.unit + kUnitHpOffset, 500);
    }
    CHECK(ManaLayoutNotices() == 1);
    prepare(Bit(Cheat::InfiniteAllyMana), ally, 20, 200);
    CHECK(seen([&] { cast(ally, 1); }) == by(ally) && seen([&] { drain(ally, -1); }) == by(ally));
    CHECK(locked(Bit(Cheat::InfiniteAllyMana), [&] { tick(ally); cast(ally, 1); drain(ally, -1); }).empty() && g_refill.calls == 0);
    SetGuestFunctions(ManaFunctions(true));
    CHECK(ManaLayoutNotices() == 0);
    prepare(Bit(Cheat::InfiniteMana), player1, 300, 300);
    CHECK(seen([&] { tick(player1); }).empty() && g_refill.calls == 1);
    prepare(Bit(Cheat::InfiniteMana), player1, 120, 300);
    CHECK(seen([&] { tick(player1); }) == by(player1) && mana_of(player1) == 300);
    prepare(Bit(Cheat::InfiniteAllyMana), ally, 20, 200);
    CHECK(seen([&] { tick(ally); }) == by(ally) && mana_of(ally) == 200 && ManaLayoutNotices() == 0);
    Prove(proofs, kInfiniteManaKey, "unverified-layout", from);
    Prove(proofs, kInfiniteAllyManaKey, "unverified-layout", from);

    // The layout is read from the fill function's own mana half, once, with one offset for the read and the write.
    from = g_failures;
    const std::vector<uint8_t> sequence = {0xc5, 0xfa, 0x2c, 0x83, 0x08, 0x01, 0x00, 0x00, 0x0f, 0xbf, 0x8b, 0xb8, 0x00, 0x00, 0x00,
                                           0x39, 0xc1, 0x7d, 0x0f, 0x31, 0xc9, 0x85, 0xc0, 0x66, 0x0f, 0x4f, 0xc8, 0x66, 0x89, 0x8b,
                                           0xb8, 0x00, 0x00, 0x00};
    const auto place = [&](size_t at, size_t size, const std::vector<uint8_t>& bytes) {
        std::vector<uint8_t> function(size, 0x90);
        std::copy(bytes.begin(), bytes.end(), function.begin() + at);
        return function;
    };
    const auto layout_of = [](const std::vector<uint8_t>& function) {
        return ReadFillManaLayout(function.data(), function.size());
    };
    const auto verified = layout_of(place(0x67, 0x180, sequence));
    CHECK(verified && verified->current == 0xb8 && verified->maximum == 0x108);
    CHECK(layout_of(place(0x10, 0x180, sequence)) && layout_of(place(0x10, 0x180, sequence))->current == 0xb8);
    std::vector<uint8_t> moved = sequence;
    moved[4] = 0x38;
    moved[5] = 0x02;
    moved[11] = moved[30] = 0xc0;
    moved[18] = 0x20;
    const auto relocated = layout_of(place(0x40, 0x180, moved));
    CHECK(relocated && relocated->current == 0xc0 && relocated->maximum == 0x238);
    CHECK(!layout_of(place(0x67, 0x180, std::vector<uint8_t>(sequence.size(), 0x90))));
    for (const size_t index : {0u, 3u, 8u, 10u, 15u, 16u, 17u, 19u, 22u, 25u, 28u, 29u}) {
        std::vector<uint8_t> broken = sequence;
        broken[index] ^= 0x01;
        CHECK(!layout_of(place(0x67, 0x180, broken)));
    }
    std::vector<uint8_t> split = sequence;
    split[30] = 0xbc;
    CHECK(!layout_of(place(0x67, 0x180, split)));
    std::vector<uint8_t> same = sequence;
    same[4] = 0xb8;
    same[5] = 0x00;
    CHECK(!layout_of(place(0x67, 0x180, same)));
    std::vector<uint8_t> outside_unit = sequence;
    outside_unit[11] = outside_unit[30] = 0x00;
    outside_unit[12] = outside_unit[31] = 0x10;
    CHECK(!layout_of(place(0x67, 0x180, outside_unit)));
    std::vector<uint8_t> twice = place(0x20, 0x180, sequence);
    std::copy(sequence.begin(), sequence.end(), twice.begin() + 0x80);
    CHECK(!layout_of(twice));
    CHECK(!layout_of(place(0x101, 0x200, sequence)));
    CHECK(layout_of(place(0xde, 0x200, sequence)).has_value());
    CHECK(!ReadFillManaLayout(place(0x67, 0x180, sequence).data(), 0x67 + sequence.size() - 1));
    CHECK(ReadFillManaLayout(place(0x67, 0x180, sequence).data(), 0x67 + sequence.size()).has_value());
    CHECK(!ReadFillManaLayout(nullptr, 0x180) && !ReadFillManaLayout(sequence.data(), 0));
    Prove(proofs, kInfiniteManaKey, "layout", from);
    Prove(proofs, kInfiniteAllyManaKey, "layout", from);

    player1.SetClass(kElfClass);
    SetGuestFunctions(GuestFunctions{});
    g_refill = {};
    runtime_cheats_start(0, 1);

    // Infinite Arrows: the shot (named by the Elf's owner) and the tick that holds the count.
    const auto shot = [](FakeGame& game, int32_t arrows) {
        GuestRegs regs{};
        regs.rdi = game.Owner();
        regs.rsi = static_cast<uint32_t>(arrows);
        ArrowHook(&regs);
    };
    const auto set_arrows = [](FakeGame& game, int32_t count) { FakeGame::Store<int32_t>(game.owner + kArrowCountOffset, count); };
    from = g_failures;
    runtime_cheats_start(0, 1);
    CHECK(seen([&] { shot(player1, 1); set_arrows(player1, 3); tick(player1); }).empty());
    runtime_cheats_start(Bit(Cheat::InfiniteArrows), 1);
    const Benefits owner_of_elf{{CHEAT_BENEFIT_UNIT, player1.Owner()}};
    CHECK(seen([&] { shot(player1, 0); }).empty() && seen([&] { shot(player1, 1); }) == owner_of_elf);
    player1.SetClass(0);
    CHECK(seen([&] { shot(player1, 1); }).empty());
    player1.SetClass(kElfClass);
    CHECK(seen([&] { shot(elf2, 1); shot(enemy, 1); }).empty());
    const Benefits owner_of_elf2{{CHEAT_BENEFIT_UNIT, elf2.Owner()}};
    CHECK(human_second([&] { shot(elf2, 1); }) == owner_of_elf2);
    CHECK(locked(Bit(Cheat::InfiniteArrows), [&] { shot(player1, 1); }).empty());
    Prove(proofs, kInfiniteArrowsKey, "shot", from);
    from = g_failures;
    runtime_cheats_start(Bit(Cheat::InfiniteArrows), 1);
    set_arrows(player1, 4);
    CHECK(seen([&] { tick(player1); }) == by(player1));
    CHECK(seen([&] { tick(player1); }).empty());
    set_arrows(elf2, 3);
    CHECK(seen([&] { tick(elf2); tick(enemy); }).empty());
    Prove(proofs, kInfiniteArrowsKey, "hold", from);

    // Movement Speed: the walk multiplier of a local player.
    const auto walk = [](FakeGame& game) {
        alignas(16) static uint8_t frame[0x200];
        std::memset(frame, 0, sizeof(frame));
        const uint64_t unit = game.Unit();
        const float multiplier = 1.0f;
        std::memcpy(frame + 0x1c0 - 0x80, &unit, 8);
        std::memcpy(frame + 0x1c0 - 0x48, &multiplier, 4);
        GuestRegs regs{};
        regs.rbp = reinterpret_cast<uint64_t>(frame) + 0x1c0;
        MovementHook(&regs);
    };
    from = g_failures;
    runtime_cheats_start(0, 1, 1);
    CHECK(seen([&] { walk(player1); }).empty());
    runtime_cheats_start(0, 1, 2);
    CHECK(seen([&] { walk(player1); }) == by(player1));
    CHECK(seen([&] { walk(ally); walk(enemy); }).empty());
    CHECK(human_second([&] { walk(second); }) == by(second));
    CHECK(locked(0, [&] { walk(player1); }).empty());
    Prove(proofs, "movement_speed", "walk", from);

    // Infinite Lives: the respawn's life count, for a local player.
    const auto respawn = [](FakeGame& game) {
        GuestRegs regs{};
        regs.r13 = game.Unit();
        regs.rax = 2;
        LivesHook(&regs);
    };
    from = g_failures;
    runtime_cheats_start(0, 1);
    CHECK(seen([&] { respawn(player1); }).empty());
    runtime_cheats_start(Bit(Cheat::InfiniteLives), 1);
    CHECK(seen([&] { respawn(player1); }) == by(player1));
    CHECK(seen([&] { respawn(ally); respawn(enemy); }).empty());
    CHECK(human_second([&] { respawn(second); }) == by(second));
    CHECK(locked(Bit(Cheat::InfiniteLives), [&] { respawn(player1); }).empty());
    Prove(proofs, kInfiniteLivesKey, "respawn", from);

    // Experience Multiplier is the party's: nobody in particular is named, and a gain of nothing is no gain.
    const auto gain = [](uint64_t experience) {
        GuestRegs regs{};
        regs.rax = experience;
        ExperienceHook(&regs);
    };
    from = g_failures;
    runtime_cheats_start(0, 1);
    CHECK(seen([&] { gain(100); }).empty());
    runtime_cheats_start(0, 5);
    CHECK(seen([&] { gain(100); }) == party && seen([&] { gain(0); }).empty());
    CHECK(locked(0, [&] { gain(100); }).empty());
    Prove(proofs, "experience_multiplier", "gain", from);

    // Damage Multiplier is the party's too, and only against what is not a player.
    const auto lethal = [](FakeGame& game, int32_t amount) {
        GuestRegs regs{};
        regs.rax = static_cast<uint32_t>(amount);
        regs.r15 = game.Owner();
        LethalCheckHook(&regs);
    };
    from = g_failures;
    runtime_cheats_start(0, 1, 1, 100, 1);
    CHECK(seen([&] { lethal(enemy, 50); SetHp(enemy, 200); hit(enemy, 50); }).empty());
    runtime_cheats_start(0, 1, 1, 100, 2);
    CHECK(seen([&] { lethal(enemy, 50); }) == party);
    CHECK(seen([&] { lethal(enemy, 0); lethal(enemy, -30); lethal(player1, 50); lethal(ally, 50); }).empty());
    SetHp(enemy, 200);
    CHECK(seen([&] { hit(enemy, 50); }) == party);
    SetHp(enemy, 0);
    CHECK(seen([&] { hit(enemy, 50); }).empty());
    SetHp(player1, 200);
    CHECK(seen([&] { hit(player1, 50); hit(ally, 50); }).empty());
    CHECK(locked(0, [&] { lethal(enemy, 50); SetHp(enemy, 200); hit(enemy, 50); }).empty());
    Prove(proofs, "damage_multiplier", "lethal", from);

    // Infinite Gold: a store that would lower the save's gold. Gold is the save's, so the shared scope is named.
    const GuestHook* shop = nullptr;
    for (const GuestHook& candidate : Hooks()) {
        if (std::string(candidate.name) == "gold shop") shop = &candidate;
    }
    CHECK(shop != nullptr);
    alignas(16) static uint8_t save[kGoldOffset + 64];
    const auto spend = [&](int32_t before, int32_t after) {
        std::memcpy(save + kGoldOffset, &before, 4);
        GuestRegs regs{};
        regs.r12 = reinterpret_cast<uint64_t>(save);
        regs.rcx = static_cast<uint32_t>(after);
        shop->handler(&regs);
    };
    const Benefits shared{{CHEAT_BENEFIT_SHARED, 0}};
    if (shop != nullptr) {
        from = g_failures;
        runtime_cheats_start(0, 1);
        CHECK(seen([&] { spend(500, 350); }).empty());
        runtime_cheats_start(Bit(Cheat::InfiniteGold), 1);
        CHECK(seen([&] { spend(500, 900); spend(500, 500); }).empty());
        CHECK(seen([&] { spend(500, 350); }) == shared);
        CHECK(locked(Bit(Cheat::InfiniteGold), [&] { spend(500, 350); }).empty());
        Prove(proofs, kInfiniteGoldKey, "spend", from);
    }

    // The menu's one-shot actions, run by Player 1's tick: Add 1,000 Gold, Add 100 Skill Points and Level Up.
    uint8_t record[0x40] = {}, budget_frame[0x100] = {};
    const uint64_t record_at = reinterpret_cast<uint64_t>(record);
    const auto points = [&](int16_t value) { std::memcpy(record + kSkillPointsOffset, &value, sizeof(value)); };
    const auto buy = [&](uint32_t slot, uint16_t left, uint64_t at) {
        GuestRegs regs{};
        regs.r12 = slot;
        regs.r13 = left;
        regs.r14 = at;
        SkillPointsHook(&regs);
    };
    const auto budget = [&](uint32_t spent, uint64_t at) {
        GuestRegs regs{};
        regs.rbp = reinterpret_cast<uint64_t>(budget_frame) + 0x80;
        regs.r12 = 40;
        regs.r13 = spent;
        regs.r15 = at;
        SkillBudgetHook(&regs);
    };
    const Benefits of_record{{CHEAT_BENEFIT_RECORD, record_at}};
    from = g_failures;
    runtime_cheats_start(0, 1);
    points(30);
    CHECK(seen([&] { buy(0, 20, record_at); budget(50, record_at); }).empty());
    runtime_cheats_start(Bit(Cheat::InfiniteSkillPoints), 1);
    CHECK(seen([&] { buy(0, 45, record_at); buy(0, 30, record_at); buy(0, 20, 0); }).empty());
    CHECK(seen([&] { buy(0, 20, record_at); }) == of_record);
    CHECK(seen([&] { buy(1, 20, record_at); }).empty());
    runtime_cheats_set_slot_human(MaskHumanSlot);
    g_human_mask = 3;
    CHECK(seen([&] { buy(1, 20, record_at); }) == of_record);
    CHECK(seen([&] { buy(2, 20, record_at); }).empty());
    runtime_cheats_set_slot_human(nullptr);
    g_human_mask = 1;
    CHECK(locked(Bit(Cheat::InfiniteSkillPoints), [&] { buy(0, 20, record_at); budget(50, record_at); }).empty());
    Prove(proofs, kInfiniteSkillPointsKey, "buy", from);
    from = g_failures;
    runtime_cheats_start(Bit(Cheat::InfiniteSkillPoints), 1);
    CHECK(seen([&] { budget(30, record_at); }).empty() && seen([&] { budget(50, record_at); }) == of_record);
    Prove(proofs, kInfiniteSkillPointsKey, "budget", from);

    {
        GuestFunctions functions;
        functions.is_dead = FakeIsDead;
        functions.refill = FakeRefillFunction;
        functions.gold_context = FakeGoldContext;
        functions.get_gold = FakeGetGold;
        functions.add_gold = FakeAddGold;
        functions.save_record = FakeSaveRecord;
        SetGuestFunctions(functions);
    }
    g_skill_record_address = reinterpret_cast<uint64_t>(g_skill_record);
    from = g_failures;
    runtime_cheats_start(0, 1);
    g_gold = {};
    g_gold.gold = 100;
    CHECK(seen([&] { tick(player1); }).empty());
    runtime_cheat_action(int(Action::AddGold));
    CHECK(seen([&] { tick(ally); tick(second); tick(enemy); }).empty() && runtime_cheat_action_pending(int(Action::AddGold)) == 1);
    CHECK(seen([&] { tick(player1); }) == shared && g_gold.gold == 1100);
    g_gold.gold = kGoldMaximum;
    runtime_cheat_action(int(Action::AddGold));
    CHECK(seen([&] { tick(player1); }).empty());
    runtime_cheats_set_online(1);
    runtime_cheats_start(0, 1);
    g_gold.gold = 100;
    runtime_cheat_action(int(Action::AddGold));
    CHECK(seen([&] { tick(player1); }).empty() && g_gold.gold == 100);
    runtime_cheats_set_online(0);
    runtime_cheats_start(0, 1);
    Prove(proofs, "Add 1,000 Gold", "run", from);

    from = g_failures;
    SetSkillPoints(10);
    runtime_cheat_action(int(Action::AddSkillPoints));
    CHECK(seen([&] { tick(ally); tick(second); tick(enemy); }).empty() && SkillPoints() == 10);
    CHECK(seen([&] { tick(player1); }) == by(player1) && SkillPoints() == 110);
    SetSkillPoints(kSkillPointsMaximum);
    runtime_cheat_action(int(Action::AddSkillPoints));
    CHECK(seen([&] { tick(player1); }).empty());
    runtime_cheats_set_online(1);
    runtime_cheats_start(0, 1);
    SetSkillPoints(10);
    runtime_cheat_action(int(Action::AddSkillPoints));
    CHECK(seen([&] { tick(player1); }).empty() && SkillPoints() == 10);
    runtime_cheats_set_online(0);
    runtime_cheats_start(0, 1);
    Prove(proofs, "Add 100 Skill Points", "run", from);
    g_skill_record_address = 0;
    SetSkillPoints(0);
    g_gold = {};

    for (int32_t level = 0; level < 256; ++level) {
        FakeGame::Store<int32_t>(g_level_entries[level] + kLevelXpOffset, level == 0 ? 0 : 100);
    }
    {
        GuestFunctions functions;
        functions.save_record = FakeLevelRecord;
        functions.record_mode = FakeRecordMode;
        functions.record_stage = FakeRecordStage;
        functions.max_level = FakeMaxLevel;
        functions.level_entry = FakeLevelEntry;
        functions.level_pattern = FakeLevelPattern;
        functions.set_level = FakeSetLevel;
        functions.write_stats = FakeWriteStats;
        SetGuestFunctions(functions);
    }
    g_level_record_address = reinterpret_cast<uint64_t>(g_level_record);
    const auto at_level = [&](int level) {
        std::memset(g_level_record, 0, sizeof(g_level_record));
        FakeGame::Store<uint8_t>(g_level_record + kRecordLevelOffset, static_cast<uint8_t>(level));
        FakeGame::Store<uint8_t>(player1.unit + kUnitLevelOffset, static_cast<uint8_t>(level));
    };
    from = g_failures;
    runtime_cheats_start(0, 1);
    at_level(12);
    runtime_cheat_action(int(Action::AddLevel));
    CHECK(seen([&] { tick(ally); tick(second); tick(enemy); }).empty());
    CHECK(seen([&] { tick(player1); }) == by(player1) && FakeGame::Load<uint8_t>(g_level_record + kRecordLevelOffset) == 13);
    g_max_level = 13;
    runtime_cheat_action(int(Action::AddLevel));
    CHECK(seen([&] { tick(player1); }).empty() && FakeGame::Load<uint8_t>(g_level_record + kRecordLevelOffset) == 13);
    g_max_level = 98;
    runtime_cheats_set_online(1);
    runtime_cheats_start(0, 1);
    runtime_cheat_action(int(Action::AddLevel));
    CHECK(seen([&] { tick(player1); }).empty() && FakeGame::Load<uint8_t>(g_level_record + kRecordLevelOffset) == 13);
    runtime_cheats_set_online(0);
    runtime_cheats_start(0, 1);
    Prove(proofs, "Level Up (+1 Level)", "run", from);
    g_level_record_address = 0;
    std::memset(g_level_record, 0, sizeof(g_level_record));

    // Infinite Durability's refill when it turns On: each repaired piece names the wearer, a piece at its maximum does not.
    UseFakeEquipment();
    g_equipment = {};
    g_refill = {};
    from = g_failures;
    runtime_cheats_start(0, 1);
    GiveEquipment(player1, 2);
    SetItem(player1, 0, 835, 1000);
    SetItem(player1, 1, 1000, 1000);
    CHECK(seen([&] { tick(player1); }).empty() && Durability(player1, 0) == 835);
    runtime_cheat_toggle(int(Cheat::InfiniteDurability));
    CHECK(seen([&] { tick(enemy); }).empty());
    CHECK(seen([&] { tick(player1); }) == by(player1) && Durability(player1, 0) == 1000);
    CHECK(seen([&] { tick(player1); }).empty());
    runtime_cheats_set_online(1);
    runtime_cheats_start(0, 1);
    runtime_cheat_toggle(int(Cheat::InfiniteDurability));
    SetItem(player1, 0, 700, 1000);
    CHECK(seen([&] { tick(player1); }).empty() && Durability(player1, 0) == 700);
    runtime_cheats_set_online(0);
    runtime_cheats_start(0, 1);
    Prove(proofs, kInfiniteDurabilityKey, "refill", from);
    SetGuestFunctions(GuestFunctions{});
    g_equipment = {};
    g_refill = {};

    // The catalog: every cheat, action and setting it lists has its proofs, so one added without them fails here.
    const std::map<std::string, std::set<std::string>> required = {
        {kInfiniteHealthKey, {"hit", "hold"}},
        {kInfiniteAllyHealthKey, {"hit", "hold"}},
        {kInfiniteManaKey, {"cost", "drain", "refill", "refill-specific", "unverified-layout", "layout"}},
        {kInfiniteAllyManaKey, {"cost", "drain", "refill", "refill-specific", "unverified-layout", "layout"}},
        {kInfiniteLivesKey, {"respawn"}},
        {kInfiniteDurabilityKey, {"wear", "refill"}},
        {kInfiniteAllyDurabilityKey, {"wear"}},
        {kInfiniteArrowsKey, {"shot", "hold"}},
        {kInfiniteSkillPointsKey, {"buy", "budget"}},
        {kInfiniteSkillUsesKey, {"use", "mirror", "wear"}},
        {kInfiniteItemsKey, {"wear"}},
        {kInfiniteAllySkillUsesKey, {"use", "mirror", "wear"}},
        {kInfiniteAllyItemsKey, {"wear"}},
        {kInfiniteGoldKey, {"spend"}},
        {"Add 100 Skill Points", {"run"}},
        {"Add 1,000 Gold", {"run"}},
        {"Level Up (+1 Level)", {"run"}},
        {"Fill Health", {"run"}},
        {"Set Low Health", {"run"}},
        {"Fill Ally Health", {"run"}},
        {"Set Ally Low Health", {"run"}},
        {"damage_taken", {"hit"}},
        {"damage_multiplier", {"lethal"}},
        {"experience_multiplier", {"gain"}},
        {"movement_speed", {"walk"}},
    };
    std::set<std::string> catalog;
    for (const CheatInfo& info : kCheats) catalog.insert(info.key);
    for (const ActionInfo& info : kActions) catalog.insert(info.label);
    for (const char* setting : {"damage_taken", "damage_multiplier", "experience_multiplier", "movement_speed"}) catalog.insert(setting);
    for (const std::string& name : catalog) {
        const auto wanted = required.find(name);
        if (wanted == required.end()) std::printf("cheat benefit matrix: %s is in the catalog and has no classification\n", name.c_str());
        CHECK(wanted != required.end());
        if (wanted == required.end()) continue;
        for (const std::string& path : wanted->second) {
            const bool proved = proofs.contains(name) && proofs.at(name).contains(path);
            if (!proved) std::printf("cheat benefit matrix: %s has no passing proof for %s\n", name.c_str(), path.c_str());
            CHECK(proved);
        }
    }
    for (const auto& [name, paths] : required) {
        (void)paths;
        if (!catalog.contains(name)) std::printf("cheat benefit matrix: %s is classified but no longer in the catalog\n", name.c_str());
        CHECK(catalog.contains(name));
    }
    CHECK(catalog.size() == kCheatCount + kActionCount + 4);

    runtime_cheats_set_online(0);
    runtime_cheats_set_slot_human(nullptr);
    runtime_cheats_set_benefit_sink(nullptr);
    SetGuestFunctions(GuestFunctions{});
    runtime_cheats_start(0, 1);
    g_now_ms = 1000;
}

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--check-image") {
        return CheckImage(argv[2]);
    }
    TestCheatList();
    TestSessionOverride();
    TestRefillTransitions();
    TestOnlineLockout();
    TestMenuModel();
    TestRules();
    TestHookHandlers();
    TestArrowsAndSkillPoints();
    TestAddSkillPoints();
    TestAddLevel();
    TestSkillUses();
    TestSkillItemWear();
    TestSkillBudget();
    TestRefillOnEnable();
    TestAllyRefill();
    TestFrozenHealthModel();
    TestHealthCheats();
    TestArrowHold();
    TestExperienceMultiplier();
    TestDamageTaken();
    TestDamageMultiplier();
    TestBossTrace();
    TestBossTraceImages();
    TestKrakenTrace();
    const int failures_before = g_failures;
    TestKrakenDamageMultiplier();
    TestKrakenImages();
    std::printf("GROUP|issue86-kraken-damage|%s\n", g_failures == failures_before ? "PASS" : "FAIL");
    const int before_chimera = g_failures;
    TestChimeraDamageMultiplier();
    std::printf("GROUP|issue97-chimera-damage|%s\n", g_failures == before_chimera ? "PASS" : "FAIL");
    TestDurability();
    TestLocalMultiplayer();
    TestSeatOwnership();
    TestDurabilityRefill();
    TestLives();
    TestGold();
    TestAddGold();
    TestMenuInput();
    TestMovement();
    TestHookTable();
    TestPartialInstall();
    TestNativeHooks();
    TestSkillUseSites();
    const int before_integrity = g_failures;
    TestCheatUseSignal();
    std::printf("GROUP|online-integrity-cheat-use|%s\n", g_failures == before_integrity ? "PASS" : "FAIL");
    const int before_benefits = g_failures;
    TestCheatBenefitMatrix();
    std::printf("GROUP|online-integrity-cheat-benefits|%s\n", g_failures == before_benefits ? "PASS" : "FAIL");
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
