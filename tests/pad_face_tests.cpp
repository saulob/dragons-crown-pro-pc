// Focused tests of Nintendo Controls (DCP-AJXDPZ): the player mask, the pure button swaps, the menu events and the wiring
// of the setting. The buttons the game receives from the real runtime_pad.c are in pad_runtime_tests.c.
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

extern "C" {
#include "dcp_pad_face.h"
}

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                      \
    do {                                                                 \
        ++g_checks;                                                      \
        if (!(cond)) {                                                   \
            std::printf("FAIL line %d: %s\n", __LINE__, #cond);          \
            ++g_failures;                                                \
        }                                                                \
    } while (0)

std::string ReadSource(const char* path) {
    std::ifstream in(std::string(DCP_SOURCE_DIR) + "/" + path, std::ios::binary);
    std::stringstream out;
    out << in.rdbuf();
    return out.str();
}

size_t Count(const std::string& text, const std::string& needle) {
    size_t count = 0;
    for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + needle.size())) ++count;
    return count;
}

bool Contains(const std::string& text, const std::string& needle) { return text.find(needle) != std::string::npos; }

void TestKeysAndMask() {
    const char* keys[] = {"nintendo_controls_p1", "nintendo_controls_p2", "nintendo_controls_p3", "nintendo_controls_p4"};
    for (int slot = 0; slot < DCP_PAD_FACE_PLAYERS; ++slot) CHECK(std::string(dcp_pad_face_key(slot)) == keys[slot]);
    CHECK(std::string(dcp_pad_face_key(-1)).empty() && std::string(dcp_pad_face_key(4)).empty());
    CHECK(dcp_pad_face_with(0, 0, 1) == 1 && dcp_pad_face_with(0, 3, 1) == 8 && dcp_pad_face_with(0xf, 1, 0) == 0xd);
    CHECK(dcp_pad_face_with(5, 1, 1) == 7 && dcp_pad_face_with(5, 0, 0) == 4);
    CHECK(dcp_pad_face_with(5, -1, 1) == 5 && dcp_pad_face_with(5, 4, 1) == 5 && dcp_pad_face_with(0xff, 0, 1) == 0xf);
    for (int players = 0; players < (1 << DCP_PAD_FACE_PLAYERS); ++players) {
        int rebuilt = 0;
        for (int slot = 0; slot < DCP_PAD_FACE_PLAYERS; ++slot) {
            rebuilt = dcp_pad_face_with(rebuilt, slot, dcp_pad_face_swapped(players, slot));
        }
        CHECK(rebuilt == players);
    }
}

void TestPlayerMask() {
    for (int slot = 0; slot < 4; ++slot) {
        CHECK(!dcp_pad_face_swapped(0, slot));
        CHECK(dcp_pad_face_swapped(DCP_PAD_FACE_ALL, slot));
        for (int other = 0; other < 4; ++other) CHECK(dcp_pad_face_swapped(1 << other, slot) == (other == slot));
    }
    CHECK(!dcp_pad_face_swapped(DCP_PAD_FACE_ALL, -1) && !dcp_pad_face_swapped(DCP_PAD_FACE_ALL, 4));
}

void TestPureSwaps() {
    const uint32_t faces[] = {BTN_CROSS, BTN_CIRCLE, BTN_SQUARE, BTN_TRIANGLE};
    const uint32_t partners[] = {BTN_CIRCLE, BTN_CROSS, BTN_TRIANGLE, BTN_SQUARE};
    for (size_t i = 0; i < 4; ++i) {
        CHECK(dcp_pad_face_button(0, faces[i]) == faces[i]);
        CHECK(dcp_pad_face_button(1, faces[i]) == partners[i]);
        CHECK(dcp_pad_face_button(1, dcp_pad_face_button(1, faces[i])) == faces[i]);
    }
    const uint32_t others[] = {BTN_L1, BTN_R1, BTN_L2, BTN_R2, BTN_L3, BTN_R3, BTN_OPTIONS, BTN_TOUCHPAD,
                               BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT};
    for (const uint32_t button : others) {
        CHECK(dcp_pad_face_button(1, button) == button);
        CHECK(dcp_pad_face_bits(1, button | BTN_CROSS) == (button | BTN_CIRCLE));
    }
    for (uint32_t mask = 0; mask < 16; ++mask) {
        const uint32_t held = (mask & 1 ? BTN_CROSS : 0) | (mask & 2 ? BTN_CIRCLE : 0) | (mask & 4 ? BTN_SQUARE : 0) |
                              (mask & 8 ? BTN_TRIANGLE : 0);
        CHECK(dcp_pad_face_bits(0, held) == held);
        CHECK(dcp_pad_face_bits(1, dcp_pad_face_bits(1, held)) == held);
    }
}

void TestRuntimePadAppliesItOnce() {
    const std::string pad = ReadSource("src/runtime_pad.c");
    CHECK(Contains(pad, "#include \"dcp_pad_face.h\""));
    CHECK(Count(pad, "dcp_pad_face_button(") == 1);
    CHECK(Count(pad, "pad_button(&pad_map.entries[i],") == 1);
    CHECK(Contains(pad, "d->buttons|=pad_button(&pad_map.entries[i],slot);"));
    CHECK(Contains(pad, "dcp_pad_face_swapped(dcpgpu_nintendo_controls(),slot)"));
    CHECK(Contains(pad, "{SDL_GAMEPAD_BUTTON_SOUTH,BTN_CROSS}, {SDL_GAMEPAD_BUTTON_EAST,BTN_CIRCLE},"));
    CHECK(Contains(pad, "{SDL_GAMEPAD_BUTTON_WEST,BTN_SQUARE}, {SDL_GAMEPAD_BUTTON_NORTH,BTN_TRIANGLE},"));
    CHECK(Contains(pad, "key_map.entries[key_map.count++]=(ButtonSource){keys.scancode[key_buttons[i].action],key_buttons[i].ps};"));
    const size_t begin = pad.find("static uint32_t pad_button(");
    CHECK(begin != std::string::npos);
    const std::string decision = begin == std::string::npos ? "" : pad.substr(begin, pad.find("\n}\n", begin) - begin);
    CHECK(!decision.empty());
    for (const char* identity : {"vendor", "product", "SDL_GetGamepad", "SDL_GAMEPAD_TYPE", "guid", "name"}) {
        CHECK(!Contains(decision, identity));
    }
}

void TestIndependentLayers() {
    CHECK(!Contains(ReadSource("src/menu_buttons.c"), "dcp_pad_face") && !Contains(ReadSource("src/menu_buttons.c"), "nintendo"));
    CHECK(!Contains(ReadSource("launcher/controller_prompts.cpp"), "dcp_pad_face") &&
          !Contains(ReadSource("launcher/controller_prompts.cpp"), "nintendo_controls"));
    const std::string loader = ReadSource("src/loader.c");
    CHECK(Contains(loader, "runtime_pad_set_nintendo_controls(dcp_nintendo_controls(settings_file));"));
    CHECK(Contains(loader, "menu_buttons_wanted(dcp_japanese_menu_buttons(settings_file))") && !Contains(loader, "nintendo_controls(settings_file)) |"));
    CHECK(!Contains(ReadSource("src/runtime_pad.c"), "japanese_menu_buttons") && !Contains(ReadSource("src/runtime_pad.c"), "prompts"));
}

void TestSettingPlumbing() {
    const std::string settings = ReadSource("gpu/shim/dcp_settings.cpp");
    CHECK(Contains(settings, "key.rfind(\"nintendo_controls_p\", 0) == 0") && Contains(settings, "key == dcp_pad_face_key(player)"));
    CHECK(Contains(settings, "dcp_pad_face_with(v.nintendo_controls, player,"));
    CHECK(Contains(ReadSource("gpu/shim/dcp_settings.h"), "std::atomic<int> nintendo_controls{0};"));
    const std::string gpu = ReadSource("gpu/shim/dcpgpu.cpp");
    CHECK(Contains(gpu, "return DcpSettings::Get().nintendo_controls.load();"));
    CHECK(Contains(gpu, "DcpSettings::Get().nintendo_controls = enabled & DCP_PAD_FACE_ALL;"));
    CHECK(Contains(ReadSource("src/dcpgpu.h"), "int dcpgpu_nintendo_controls(void);"));
    CHECK(Contains(ReadSource("android/native/runtime_android.c"), "int dcpgpu_nintendo_controls(void) { return 0; }"));
    CHECK(Contains(ReadSource("android/native/runtime_pad_android.c"),
                   "dcp_pad_face_bits(dcp_pad_face_swapped(dcpgpu_nintendo_controls(), slot), p->key_buttons)"));
}

void TestNavigationUntouched() {
    const std::string overlay = ReadSource("gpu/shim/dcp_overlay.cpp");
    const std::string window = ReadSource("gpu/shim/window.cpp");
    CHECK(!Contains(overlay, "nintendo") && !Contains(overlay, "dcp_pad_face"));
    CHECK(!Contains(window, "nintendo") && !Contains(window, "dcp_pad_face"));
    CHECK(Contains(overlay, "KeyFromGamepad(event.gbutton.button)") && Contains(window, "event.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH"));
    CHECK(!Contains(ReadSource("launcher/launcher.cpp"), "dcp_pad_face"));
    const std::string pad = ReadSource("src/runtime_pad.c");
    const size_t list = pad.find("static uint32_t host_buttons(void) {");
    CHECK(list != std::string::npos && pad.find("buttons|=pad_map.entries[i].ps;", list) < pad.find("static uint32_t list_buttons(void)", list));
}

} // namespace

int main() {
    TestKeysAndMask();
    TestPlayerMask();
    TestPureSwaps();
    TestRuntimePadAppliesItOnce();
    TestIndependentLayers();
    TestSettingPlumbing();
    TestNavigationUntouched();
    if (g_failures) {
        std::printf("%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("pad face tests passed (%d checks)\n", g_checks);
    return 0;
}
