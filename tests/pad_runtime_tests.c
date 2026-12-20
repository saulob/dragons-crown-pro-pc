/* Headless test of the pad the game reads (DCP-AJXDPZ, Nintendo Controls; ISSUE108-F8C294, Keyboard Player; ISSUE108-A6E391,
 * Controller Assignment): the real src/runtime_pad.c, src/dcp_pad_owner.c, src/dcp_pad_assign.c and
 * src/dcp_keyboard_player.c on fake SDL gamepads, read through the guest's own
 * scePad imports. Checks the PS4 buttons the game receives for every device identity, player and setting, and which player
 * each gamepad and the keyboard get. No window, SDL library, controller or audio device. */
#include "runtime_pad.c"

#ifdef _WIN32
#include <windows.h>
#endif

#define FAKE_PADS 8
#define FACE (BTN_CROSS | BTN_CIRCLE | BTN_SQUARE | BTN_TRIANGLE)

typedef struct {
    const char *name;
    uint16_t vendor, product;
    int touchpads;
} Model;

typedef struct {
    bool present;
    SDL_JoystickID id;
    const Model *model;
    char path[32];
    int player_index;
    bool buttons[SDL_GAMEPAD_BUTTON_COUNT];
} FakePad;

static const Model kSteamVirtual = {"Steam Virtual Gamepad", 0x28de, 0x11ff, 0};
static const Model kSteamDeck = {"Steam Deck", 0x28de, 0x1205, 2};
static const Model kSwitchPro = {"Nintendo Switch Pro Controller", 0x057e, 0x2009, 0};
static const Model kXbox = {"Xbox Controller", 0x045e, 0x0b12, 0};
static const Model kDualShock = {"DualShock 4", 0x054c, 0x09cc, 0};
static const Model kDualSense = {"DualSense", 0x054c, 0x0ce6, 0};
static const Model kGeneric = {"Generic Gamepad", 0x0079, 0x0011, 0};
static const Model kViGEm = {"Xbox 360 Controller (virtual)", 0x045e, 0x028e, 0};

static FakePad fake[FAKE_PADS];
static SDL_JoystickID next_instance = 100;
static int nintendo_on;
static int accept_east;
static int overlay_open;
static int video_ready;
static bool keyboard[512];
static uint32_t mouse_buttons, screen_buttons;
static DcpTouchSample screen_contact;
static unsigned logged_in = 1;
static uint32_t (*list_input)(void);
static unsigned checks, failures;

static FakePad *pad_by_id(SDL_JoystickID id) {
    for (int i = 0; i < FAKE_PADS; ++i)
        if (fake[i].present && fake[i].id == id) return &fake[i];
    return NULL;
}
static SDL_JoystickID *present_ids(int *count) {
    SDL_JoystickID *ids = malloc((FAKE_PADS + 1) * sizeof(*ids));
    *count = 0;
    for (int i = 0; i < FAKE_PADS; ++i)
        if (fake[i].present) ids[(*count)++] = fake[i].id;
    ids[*count] = 0;
    return ids;
}

uint32_t SDL_WasInit(SDL_InitFlags flags) { return flags & (SDL_INIT_GAMEPAD | (video_ready ? SDL_INIT_VIDEO : 0)); }
bool SDL_InitSubSystem(SDL_InitFlags flags) { (void)flags; return true; }
const char *SDL_GetHint(const char *name) { (void)name; return NULL; }
bool SDL_SetHint(const char *name, const char *value) { (void)name; (void)value; return true; }
bool SDL_GetPathInfo(const char *path, SDL_PathInfo *info) { (void)path; (void)info; return false; }
int SDL_AddGamepadMappingsFromFile(const char *file) { (void)file; return 0; }
const char *SDL_GetError(void) { return ""; }
void SDL_free(void *memory) { free(memory); }
SDL_JoystickID *SDL_GetJoysticks(int *count) { return present_ids(count); }
SDL_JoystickID *SDL_GetGamepads(int *count) { return present_ids(count); }
bool SDL_IsGamepad(SDL_JoystickID id) { return pad_by_id(id) != NULL; }
SDL_GUID SDL_GetGamepadGUIDForID(SDL_JoystickID id) {
    SDL_GUID guid;
    memset(&guid, 0, sizeof(guid));
    const FakePad *pad = pad_by_id(id);
    if (pad) {
        guid.data[0] = (uint8_t)pad->model->vendor;
        guid.data[1] = (uint8_t)(pad->model->vendor >> 8);
        guid.data[2] = (uint8_t)pad->model->product;
        guid.data[3] = (uint8_t)(pad->model->product >> 8);
    }
    return guid;
}
SDL_GUID SDL_GetJoystickGUIDForID(SDL_JoystickID id) { return SDL_GetGamepadGUIDForID(id); }
void SDL_GUIDToString(SDL_GUID guid, char *text, int size) { (void)guid; snprintf(text, (size_t)size, "00000000000000000000000000000000"); }
const char *SDL_GetGamepadPathForID(SDL_JoystickID id) {
    const FakePad *pad = pad_by_id(id);
    return pad ? pad->path : NULL;
}
int SDL_GetGamepadPlayerIndexForID(SDL_JoystickID id) {
    const FakePad *pad = pad_by_id(id);
    return pad ? pad->player_index : -1;
}
const char *SDL_GetJoystickNameForID(SDL_JoystickID id) {
    const FakePad *pad = pad_by_id(id);
    return pad ? pad->model->name : NULL;
}
const char *SDL_GetGamepadNameForID(SDL_JoystickID id) { return SDL_GetJoystickNameForID(id); }
uint16_t SDL_GetGamepadVendorForID(SDL_JoystickID id) { return SDL_GetJoystickVendorForID(id); }
uint16_t SDL_GetGamepadProductForID(SDL_JoystickID id) { return SDL_GetJoystickProductForID(id); }
uint16_t SDL_GetJoystickVendorForID(SDL_JoystickID id) {
    const FakePad *pad = pad_by_id(id);
    return pad ? pad->model->vendor : 0;
}
uint16_t SDL_GetJoystickProductForID(SDL_JoystickID id) {
    const FakePad *pad = pad_by_id(id);
    return pad ? pad->model->product : 0;
}
SDL_Gamepad *SDL_OpenGamepad(SDL_JoystickID id) { return (SDL_Gamepad *)pad_by_id(id); }
void SDL_CloseGamepad(SDL_Gamepad *gamepad) { (void)gamepad; }
bool SDL_GamepadConnected(SDL_Gamepad *gamepad) { return ((FakePad *)gamepad)->present; }
const char *SDL_GetGamepadName(SDL_Gamepad *gamepad) { return ((FakePad *)gamepad)->model->name; }
uint16_t SDL_GetGamepadVendor(SDL_Gamepad *gamepad) { return ((FakePad *)gamepad)->model->vendor; }
uint16_t SDL_GetGamepadProduct(SDL_Gamepad *gamepad) { return ((FakePad *)gamepad)->model->product; }
bool SDL_GetGamepadButton(SDL_Gamepad *gamepad, SDL_GamepadButton button) { return ((FakePad *)gamepad)->buttons[button]; }
int16_t SDL_GetGamepadAxis(SDL_Gamepad *gamepad, SDL_GamepadAxis axis) { (void)gamepad; (void)axis; return 0; }
int SDL_GetNumGamepadTouchpads(SDL_Gamepad *gamepad) { return ((FakePad *)gamepad)->model->touchpads; }
int SDL_GetNumGamepadTouchpadFingers(SDL_Gamepad *gamepad, int touchpad) { (void)gamepad; (void)touchpad; return 0; }
bool SDL_GetGamepadTouchpadFinger(SDL_Gamepad *gamepad, int touchpad, int finger, bool *down, float *x, float *y, float *pressure) {
    (void)gamepad; (void)touchpad; (void)finger; (void)down; (void)x; (void)y; (void)pressure;
    return false;
}
bool SDL_RumbleGamepad(SDL_Gamepad *gamepad, uint16_t low, uint16_t high, uint32_t ms) { (void)gamepad; (void)low; (void)high; (void)ms; return true; }
const bool *SDL_GetKeyboardState(int *count) { (void)count; return keyboard; }
uint64_t SDL_GetTicksNS(void) { return 0; }
SDL_GamepadButton SDL_GetGamepadButtonFromString(const char *name) {
    static const struct { const char *name; SDL_GamepadButton button; } known[] = {
        {"a", SDL_GAMEPAD_BUTTON_SOUTH}, {"b", SDL_GAMEPAD_BUTTON_EAST}, {"x", SDL_GAMEPAD_BUTTON_WEST},
        {"y", SDL_GAMEPAD_BUTTON_NORTH}, {"back", SDL_GAMEPAD_BUTTON_BACK}, {"start", SDL_GAMEPAD_BUTTON_START},
    };
    for (size_t i = 0; i < sizeof(known) / sizeof(*known); ++i)
        if (!strcmp(name, known[i].name)) return known[i].button;
    return SDL_GAMEPAD_BUTTON_INVALID;
}
SDL_Scancode SDL_GetScancodeFromName(const char *name) { (void)name; return SDL_SCANCODE_UNKNOWN; }
int SDL_strcasecmp(const char *a, const char *b) {
    for (; *a && *b; ++a, ++b) {
        const int x = *a | 0x20, y = *b | 0x20;
        if (x != y) return x - y;
    }
    return *a - *b;
}

/* Collaborators of the pad that these checks do not exercise. */
static char dummy_state[64];
void dcp_keys_load(const char *path, DcpKeyMap *map) {
    (void)path;
    memset(map, 0, sizeof(*map));
    for (int action = 0; action < DCP_KEY_COUNT; ++action) map->scancode[action] = 40 + action;
}
static int keyboard_player_setting;
int dcp_keyboard_player_load(const char *path) {
    (void)path;
    return keyboard_player_setting;
}
static DcpPadRequests saved_assignments;
void dcp_pad_assign_load(const char *path, DcpPadRequests *out) {
    (void)path;
    *out = saved_assignments;
}
void dcp_mouse_load_info(const char *path, DcpMouseMap *map, DcpMouseLoadInfo *info) {
    (void)path;
    memset(map, 0, sizeof(*map));
    memset(info, 0, sizeof(*info));
}
const char *dcp_pointer_mode_name(int mode) { (void)mode; return "hold"; }
DcpMouseState *dcp_mouse_global(void) { return (DcpMouseState *)dummy_state; }
void dcp_mouse_configure(DcpMouseState *state, const DcpMouseMap *map) { (void)state; (void)map; }
void dcp_mouse_note_invalid(DcpMouseState *state, int count) { (void)state; (void)count; }
void dcp_mouse_controller_stick(DcpMouseState *state, int active) { (void)state; (void)active; }
void dcp_mouse_controller_surface(DcpMouseState *state, int touching) { (void)state; (void)touching; }
void dcp_mouse_screen_surface(DcpMouseState *state, int touching) { (void)state; (void)touching; }
void dcp_mouse_trackpad_pads(DcpMouseState *state, int native_touchpads, int native_touching) {
    (void)state; (void)native_touchpads; (void)native_touching;
}
void dcp_mouse_sample(DcpMouseState *state, DcpMouseSample *out) {
    (void)state;
    memset(out, 0, sizeof(*out));
    out->buttons = mouse_buttons;
}
DcpTouchscreen *dcp_touchscreen_global(void) { return (DcpTouchscreen *)dummy_state; }
void dcp_touchscreen_sample(DcpTouchscreen *state, DcpTouchSample *out) {
    (void)state;
    *out = screen_contact;
    out->buttons |= screen_buttons;
}
void dcp_touch_telemetry_record(DcpTouchEvent event) { (void)event; }
void dcp_motion_record_read(uint64_t now_ns) { (void)now_ns; }
void touch_absolute_set_contact(int32_t pad_handle) { (void)pad_handle; }
void touch_absolute_remap(int32_t pad_handle, uint16_t *x, uint16_t *y) { (void)pad_handle; (void)x; (void)y; }
int comms_session_available(void) { return 0; }
int comms_session_send(int id) { (void)id; return 0; }
int early_story_shortcut_pad_filter(int triangle_down) { (void)triangle_down; return 0; }
int network_menu_pad_hold(int any_button_down) { (void)any_button_down; return 0; }
int exit_game_filter_accept(int accept_down) { (void)accept_down; return 0; }
int exit_game_accept_east(void) { return accept_east; }
void dcpgpu_choice_set_input(uint32_t (*buttons)(void)) { list_input = buttons; }
void dcpgpu_comms_wheel_step(const DcpCommsPadIn *in, DcpCommsPadOut *out) {
    (void)in;
    memset(out, 0, sizeof(*out));
    out->send = -1;
}
static int exit_shortcut;
int dcpgpu_controller_exit_shortcut(void) { return exit_shortcut; }
int dcpgpu_controller_rumble(void) { return 1; }
void dcpgpu_set_controller_rumble(int enabled) { (void)enabled; }
int dcpgpu_latency_trace_enabled(void) { return 0; }
uint64_t dcpgpu_latency_press_ns(void) { return 0; }
int dcpgpu_overlay_captures_input(void) { return overlay_open; }
int dcpgpu_nintendo_controls(void) { return nintendo_on; }
void dcpgpu_set_nintendo_controls(int enabled) { nintendo_on = enabled != 0; }
void runtime_user_login(int player) { logged_in |= 1u << (player - 1); }
int runtime_user_player(int32_t user) { return user >= 1 && user <= 4 && (logged_in >> (user - 1) & 1) ? user : 0; }
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *nid) {
    for (size_t i = 0; i < count; ++i)
        if (!strcmp(table[i].name, nid)) return (uintptr_t)table[i].function;
    return 0;
}

typedef ABI int32_t (*PadInit)(void);
typedef ABI int32_t (*PadOpen)(int32_t, int32_t, int32_t, const void *);
typedef ABI int32_t (*PadReadState)(int32_t, PadData *);
static PadOpen open_pad;
static PadReadState read_state;

static void check(int ok, const char *what) {
    ++checks;
    if (!ok) {
        ++failures;
        printf("FAIL  %s\n", what);
    }
}

/* The scan that gives a connected gamepad its player runs at most every 250 ms. */
static void rescan_interval(void) {
#ifdef _WIN32
    Sleep(270);
#else
    struct timespec wait = {0, 270000000L};
    nanosleep(&wait, NULL);
#endif
}

static FakePad *plug(int index, const Model *model, SDL_JoystickID id, int player_index, const char *path) {
    FakePad *pad = &fake[index];
    memset(pad, 0, sizeof(*pad));
    pad->present = true;
    pad->id = id;
    pad->model = model;
    pad->player_index = player_index;
    snprintf(pad->path, sizeof(pad->path), "%s", path);
    return pad;
}
static PadData read_player(int player);

/* A read lets the pad notice that its gamepads are gone and free their players. */
static void unplug_all(void) {
    for (int i = 0; i < FAKE_PADS; ++i) fake[i].present = false;
    read_player(1);
}

static PadData read_player(int player) {
    PadData d;
    memset(&d, 0xcd, sizeof(d));
    if (!runtime_pad_slot_human(player - 1)) {
        d.buttons = 0xffffffffu;
        return d;
    }
    open_pad(player, 0, 0, NULL);
    check(read_state(player, &d) == 0, "scePadReadState succeeds on the player's handle");
    return d;
}
static FakePad *device_of(int player) {
    for (int i = 0; i < FAKE_PADS; ++i)
        if (fake[i].present && runtime_pad_player_of_instance(fake[i].id) == player - 1) return &fake[i];
    return NULL;
}

static uint32_t expected_face(int swapped, SDL_GamepadButton button) {
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH: return swapped ? BTN_CIRCLE : BTN_CROSS;
    case SDL_GAMEPAD_BUTTON_EAST: return swapped ? BTN_CROSS : BTN_CIRCLE;
    case SDL_GAMEPAD_BUTTON_WEST: return swapped ? BTN_TRIANGLE : BTN_SQUARE;
    case SDL_GAMEPAD_BUTTON_NORTH: return swapped ? BTN_SQUARE : BTN_TRIANGLE;
    default: return 0;
    }
}
static const SDL_GamepadButton kFaceButtons[] = {SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST,
                                                 SDL_GAMEPAD_BUTTON_NORTH};

/* Each face button alone on the device that holds the player, compared with the PS4 buttons the game reads. */
static void check_player(int player, int swapped, const char *label) {
    FakePad *pad = device_of(player);
    char what[160];
    snprintf(what, sizeof(what), "%s: player %d has a gamepad", label, player);
    check(pad != NULL, what);
    if (!pad) return;
    for (size_t i = 0; i < sizeof(kFaceButtons) / sizeof(*kFaceButtons); ++i) {
        memset(pad->buttons, 0, sizeof(pad->buttons));
        pad->buttons[kFaceButtons[i]] = true;
        const PadData d = read_player(player);
        snprintf(what, sizeof(what), "%s: player %d button %zu reaches the game as 0x%x (%s)", label, player, i,
                 expected_face(swapped, kFaceButtons[i]), swapped ? "swapped" : "positional");
        check(d.buttons == expected_face(swapped, kFaceButtons[i]), what);
    }
    memset(pad->buttons, 0, sizeof(pad->buttons));
    snprintf(what, sizeof(what), "%s: player %d idle reads no button", label, player);
    check(read_player(player).buttons == 0, what);
}

/* Four gamepads of different identities at once: the setting is global, never the device's. */
static void model_matrix(const Model *models[4], const char *label) {
    unplug_all();
    for (int i = 0; i < 4; ++i) {
        char path[32];
        snprintf(path, sizeof(path), "dev/%s/%d", label, i);
        plug(i, models[i], next_instance++, i, path);
    }
    rescan_interval();
    for (int player = 1; player <= 4; ++player) read_player(player);
    for (int on = 0; on <= 1; ++on) {
        dcpgpu_set_nintendo_controls(on);
        for (int player = 1; player <= 4; ++player) {
            char name[96];
            snprintf(name, sizeof(name), "%s %s %s", label, on ? "on" : "off", models[player - 1]->name);
            check_player(player, on, name);
        }
    }
    dcpgpu_set_nintendo_controls(0);
}

static void identical_virtual_pads(void) {
    unplug_all();
    plug(0, &kSteamVirtual, 200, 0, "steam/virtual/1");
    plug(1, &kSteamVirtual, 201, 1, "steam/virtual/2");
    rescan_interval();
    read_player(1);
    check(device_of(1) == &fake[0] && device_of(2) == &fake[1], "two identical Steam Virtual Gamepads take players 1 and 2 by their player index");
    for (int on = 0; on <= 1; ++on) {
        dcpgpu_set_nintendo_controls(on);
        check_player(1, on, "identical pads");
        check_player(2, on, "identical pads");
    }

    /* The first one drops out and comes back with a new instance id: it takes player 1 back and follows the setting. */
    fake[0].present = false;
    read_player(2);
    check(device_of(1) == NULL, "the removed gamepad leaves player 1 without a device");
    check_player(2, 1, "the remaining pad keeps following the setting");
    plug(0, &kSteamVirtual, 300, 0, "steam/virtual/1");
    rescan_interval();
    read_player(2);
    check(device_of(1) == &fake[0] && device_of(2) == &fake[1], "the returning gamepad takes player 1 back");
    check_player(1, 1, "after a reconnection");
    check_player(2, 1, "after a reconnection");

    fake[0].present = false;
    fake[1].present = false;
    read_player(2);
    plug(1, &kSteamVirtual, 401, 1, "steam/virtual/2");
    plug(0, &kSteamVirtual, 400, 0, "steam/virtual/1");
    rescan_interval();
    read_player(1);
    check(device_of(1) == &fake[0] && device_of(2) == &fake[1], "both returning gamepads take their own players back");
    check_player(1, 1, "after both returned");
    check_player(2, 1, "after both returned");
    dcpgpu_set_nintendo_controls(0);
    check_player(1, 0, "turned off after returning");
    check_player(2, 0, "turned off after returning");
}

static void live_change(void) {
    FakePad *pad = device_of(1);
    check(pad != NULL, "a gamepad holds player 1 for the live change");
    if (!pad) return;
    memset(pad->buttons, 0, sizeof(pad->buttons));
    pad->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
    dcpgpu_set_nintendo_controls(0);
    check(read_player(1).buttons == BTN_CROSS, "live change: positional before");
    dcpgpu_set_nintendo_controls(1);
    check(read_player(1).buttons == BTN_CIRCLE, "live change: swapped on the next read, with the button held");
    dcpgpu_set_nintendo_controls(0);
    check(read_player(1).buttons == BTN_CROSS, "live change: positional again");
    memset(pad->buttons, 0, sizeof(pad->buttons));
}

static void menu_buttons_and_lists(void) {
    FakePad *pad = device_of(1);
    check(pad != NULL, "a gamepad holds player 1 for the menu buttons");
    if (!pad) return;
    for (int east = 0; east <= 1; ++east) {
        accept_east = east;
        for (int mask = 0; mask <= 1; ++mask) {
            dcpgpu_set_nintendo_controls(mask);
            check_player(1, mask & 1, east ? "Japanese Menu Buttons on" : "Japanese Menu Buttons off");
        }
    }
    accept_east = 0;
    check(list_input != NULL, "the pad hands the save list its input");
    if (!list_input) return;
    memset(pad->buttons, 0, sizeof(pad->buttons));
    pad->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
    for (int mask = 0; mask <= 1; ++mask) {
        dcpgpu_set_nintendo_controls(mask);
        check((list_input() & FACE) == BTN_CROSS, "the port's save list keeps the positional layout for every setting");
    }
    dcpgpu_set_nintendo_controls(0);
    memset(pad->buttons, 0, sizeof(pad->buttons));

    overlay_open = 1;
    dcpgpu_set_nintendo_controls(1);
    pad->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
    check(read_player(1).buttons == 0, "an open menu keeps the game neutral");
    overlay_open = 0;
    pad->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = false;
    read_player(1);
    dcpgpu_set_nintendo_controls(0);
}

/* The chords of the port's own menus: the game sees neither, and what is left of one stays hidden until released. */
static void port_chords_hidden(void) {
    FakePad *pad = device_of(1);
    check(pad != NULL, "player 1 has a gamepad for the port's chords");
    if (!pad) return;
    memset(pad->buttons, 0, sizeof(pad->buttons));
    pad->buttons[SDL_GAMEPAD_BUTTON_LEFT_STICK] = pad->buttons[SDL_GAMEPAD_BUTTON_RIGHT_STICK] = true;
    check(read_player(1).buttons == 0, "the game never sees the Options menu chord");
    memset(pad->buttons, 0, sizeof(pad->buttons));
    read_player(1);
    for (exit_shortcut = 1; exit_shortcut >= 0; --exit_shortcut) {
        pad->buttons[SDL_GAMEPAD_BUTTON_LEFT_SHOULDER] = pad->buttons[SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER] =
            pad->buttons[SDL_GAMEPAD_BUTTON_START] = true;
        const uint32_t all = exit_shortcut ? 0 : BTN_L1 | BTN_R1 | BTN_OPTIONS;
        for (int reads = 0; reads < 3; ++reads)
            check(read_player(1).buttons == all, "the Exit Game chord is the game's only with the shortcut off");
        pad->buttons[SDL_GAMEPAD_BUTTON_START] = false;
        check(read_player(1).buttons == (exit_shortcut ? 0u : BTN_L1 | BTN_R1), "what is left of a cancelled chord stays hidden");
        memset(pad->buttons, 0, sizeof(pad->buttons));
        check(read_player(1).buttons == 0, "the chord is released");
        pad->buttons[SDL_GAMEPAD_BUTTON_LEFT_SHOULDER] = true;
        check(read_player(1).buttons == BTN_L1, "the next press reaches the game");
        memset(pad->buttons, 0, sizeof(pad->buttons));
        read_player(1);
    }
    exit_shortcut = 0;
}

/* Every button that is not a face button, alone: the setting never reaches it. */
static void other_buttons_unchanged(void) {
    static const struct { SDL_GamepadButton source; uint32_t ps; } others[] = {
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, BTN_L1}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, BTN_R1},
        {SDL_GAMEPAD_BUTTON_LEFT_STICK, BTN_L3},    {SDL_GAMEPAD_BUTTON_RIGHT_STICK, BTN_R3},
        {SDL_GAMEPAD_BUTTON_START, BTN_OPTIONS},    {SDL_GAMEPAD_BUTTON_DPAD_UP, BTN_UP},
        {SDL_GAMEPAD_BUTTON_DPAD_DOWN, BTN_DOWN},   {SDL_GAMEPAD_BUTTON_DPAD_LEFT, BTN_LEFT},
        {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, BTN_RIGHT},
    };
    for (int mask = 0; mask <= 1; ++mask) {
        dcpgpu_set_nintendo_controls(mask);
        for (int player = 1; player <= 4; ++player) {
            FakePad *pad = device_of(player);
            if (!pad) {
                check(0, "a gamepad holds every player for the non-face buttons");
                continue;
            }
            for (size_t i = 0; i < sizeof(others) / sizeof(*others); ++i) {
                memset(pad->buttons, 0, sizeof(pad->buttons));
                pad->buttons[others[i].source] = true;
                check(read_player(player).buttons == others[i].ps, "a non-face button reaches the game as it always did");
            }
            memset(pad->buttons, 0, sizeof(pad->buttons));
        }
    }
    dcpgpu_set_nintendo_controls(0);
}

/* The keyboard, the mouse and the touchscreen add their own PS4 buttons to player 1's: the setting never touches them. */
static void keyboard_mouse_touchscreen_unchanged(void) {
    FakePad *pad = device_of(1);
    check(pad != NULL, "a gamepad holds player 1 for the keyboard, mouse and touchscreen");
    if (!pad) return;
    memset(pad->buttons, 0, sizeof(pad->buttons));
    video_ready = 1;
    for (int mask = 0; mask <= 1; ++mask) {
        dcpgpu_set_nintendo_controls(mask);
        static const struct { DcpKeyAction action; uint32_t ps; } keys_used[] = {
            {DCP_KEY_CROSS, BTN_CROSS}, {DCP_KEY_CIRCLE, BTN_CIRCLE}, {DCP_KEY_SQUARE, BTN_SQUARE}, {DCP_KEY_TRIANGLE, BTN_TRIANGLE},
        };
        for (size_t i = 0; i < sizeof(keys_used) / sizeof(*keys_used); ++i) {
            memset(keyboard, 0, sizeof(keyboard));
            keyboard[40 + keys_used[i].action] = true;
            check(read_player(1).buttons == keys_used[i].ps, "a keyboard face key is never swapped");
        }
        memset(keyboard, 0, sizeof(keyboard));
        mouse_buttons = BTN_CROSS | BTN_SQUARE;
        check(read_player(1).buttons == (BTN_CROSS | BTN_SQUARE), "mouse buttons are never swapped");
        mouse_buttons = 0;
        screen_buttons = BTN_CIRCLE | BTN_TRIANGLE;
        check(read_player(1).buttons == (BTN_CIRCLE | BTN_TRIANGLE), "touchscreen buttons are never swapped");
        screen_buttons = 0;
        pad->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
        keyboard[40 + DCP_KEY_CROSS] = true;
        mouse_buttons = BTN_SQUARE;
        const uint32_t pad_cross = (mask & 1) ? BTN_CIRCLE : BTN_CROSS;
        check(read_player(1).buttons == (pad_cross | BTN_CROSS | BTN_SQUARE), "only the gamepad's own face button is swapped");
        pad->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = false;
        memset(keyboard, 0, sizeof(keyboard));
        mouse_buttons = 0;
    }
    video_ready = 0;
    dcpgpu_set_nintendo_controls(0);
}

/* The launcher's saved value seeds the runtime through the loader's own call. */
/* DCP-NW4MRP: a touchscreen contact, whichever route acquired it, reaches the game as player 1's touch surface finger, and a
 * tap's click as the touchpad button, over a gamepad without a touchpad and with the mouse idle. */
static void touchscreen_contact_reaches_game(void) {
    FakePad *pad = device_of(1);
    check(pad != NULL, "a gamepad holds player 1 for the touchscreen contact");
    if (!pad) return;
    memset(pad->buttons, 0, sizeof(pad->buttons));
    static const struct { uint16_t x, y; } points[] = {{960, 471}, {0, 0}, {1919, 942}, {480, 700}};
    for (size_t i = 0; i < sizeof(points) / sizeof(*points); ++i) {
        memset(&screen_contact, 0, sizeof(screen_contact));
        screen_contact.touch = 1;
        screen_contact.x = points[i].x;
        screen_contact.y = points[i].y;
        screen_contact.id = (uint8_t)(10 + i);
        const PadData d = read_player(1);
        check(d.touch_count == 1 && d.touches[0].x == points[i].x && d.touches[0].y == points[i].y &&
                  d.touches[0].id == screen_contact.id,
              "the touchscreen contact is the game's touch finger at its own position");
        check((d.buttons & BTN_TOUCHPAD) == 0, "a resting contact does not click the touchpad");
    }
    screen_contact.buttons = BTN_TOUCHPAD;
    const PadData tap = read_player(1);
    check(tap.touch_count == 1 && (tap.buttons & BTN_TOUCHPAD) != 0, "a tap clicks the touchpad where the finger is");
    memset(&screen_contact, 0, sizeof(screen_contact));
    const PadData lifted = read_player(1);
    check(lifted.touch_count == 0 && (lifted.buttons & BTN_TOUCHPAD) == 0, "a lifted contact leaves no finger behind");
}

static void seeded_setting(void) {
    runtime_pad_set_nintendo_controls(1);
    check(dcpgpu_nintendo_controls() == 1, "the seeded setting reaches the pad");
    for (int player = 1; player <= 4; ++player) check_player(player, 1, "seeded On");
    runtime_pad_set_nintendo_controls(0);
    for (int player = 1; player <= 4; ++player) check_player(player, 0, "seeded Off");
}

/* Nothing was ever set: every player reads what the game has always read from every device. */
static void default_is_unchanged(const Model *models[4], const char *label) {
    unplug_all();
    for (int i = 0; i < 4; ++i) {
        char path[32];
        snprintf(path, sizeof(path), "default/%s/%d", label, i);
        plug(i, models[i], next_instance++, i, path);
    }
    rescan_interval();
    for (int player = 1; player <= 4; ++player) read_player(player);
    check(dcpgpu_nintendo_controls() == 0, "Nintendo Controls starts off for every player");
    for (int player = 1; player <= 4; ++player) check_player(player, 0, label);
}

static void custom_remapping(void) {
    const ButtonMap saved = pad_map;
    apply_button_map(&pad_map, "cross=back", false);
    FakePad *pad = device_of(1);
    check(pad != NULL, "a gamepad holds player 1 for the custom mapping");
    if (pad) {
        for (int swapped = 0; swapped <= 1; ++swapped) {
            dcpgpu_set_nintendo_controls(swapped);
            memset(pad->buttons, 0, sizeof(pad->buttons));
            pad->buttons[SDL_GAMEPAD_BUTTON_BACK] = true;
            check((read_player(1).buttons & FACE) == BTN_CROSS, "a custom Cross source is never swapped");
            memset(pad->buttons, 0, sizeof(pad->buttons));
            pad->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
            check((read_player(1).buttons & FACE) == 0, "a remapped Cross loses its default source, swapped or not");
            memset(pad->buttons, 0, sizeof(pad->buttons));
            pad->buttons[SDL_GAMEPAD_BUTTON_EAST] = true;
            check((read_player(1).buttons & FACE) == (swapped ? BTN_CROSS : BTN_CIRCLE), "the other face buttons keep their layout");
        }
    }
    if (pad) memset(pad->buttons, 0, sizeof(pad->buttons));
    pad_map = saved;
    dcpgpu_set_nintendo_controls(0);
}

static void hotplug_beyond_four(void) {
    unplug_all();
    for (int i = 0; i < 4; ++i) {
        char path[32];
        snprintf(path, sizeof(path), "extra/%d", i);
        plug(i, &kXbox, 500 + i, i, path);
    }
    rescan_interval();
    read_player(1);
    plug(4, &kSwitchPro, 504, 4, "extra/4");
    rescan_interval();
    read_player(1);
    check(runtime_pad_player_of_instance(504) == -1, "a fifth gamepad has no player");
    dcpgpu_set_nintendo_controls(1);
    fake[4].buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
    for (int player = 1; player <= 4; ++player) check(read_player(player).buttons == 0, "a fifth gamepad drives nobody");
    dcpgpu_set_nintendo_controls(0);
    fake[4].present = false;
}


/* ---- ISSUE108-F8C294: Keyboard Player ---- */

static void restart_pad(int setting) {
    memset(fake, 0, sizeof(fake));
    memset(slots, 0, sizeof(slots));
    memset(keyboard, 0, sizeof(keyboard));
    memset(&screen_contact, 0, sizeof(screen_contact));
    owners_ready = 0;
    keyboard_slot = 0;
    last_scan = 0;
    logged_in = 1;
    keyboard_player_setting = setting;
    memset(&saved_assignments, 0, sizeof(saved_assignments));
    video_ready = 1;
    overlay_open = 0;
    accept_east = 0;
    mouse_buttons = screen_buttons = 0;
    dcpgpu_set_nintendo_controls(0);
}
static FakePad *add_pad(const Model *model) {
    for (int i = 0; i < FAKE_PADS; ++i) {
        if (fake[i].present) continue;
        char path[32];
        snprintf(path, sizeof(path), "i108/%d/%d", i, (int)next_instance);
        return plug(i, model, next_instance++, i, path);
    }
    return NULL;
}
static void settle(void) { read_player(1); }
static void rescan_now(void) {
    last_scan = 0;
    read_player(1);
}
static bool human(int player) { return runtime_pad_slot_human(player - 1) != 0; }
static void hold_key(DcpKeyAction action, bool down) { keyboard[40 + action] = down; }
static int player_of(const FakePad *pad) { return pad && pad->present ? runtime_pad_player_of_instance(pad->id) + 1 : 0; }

static void keyboard_player_names(void) {
    check(dcp_keyboard_player_from_name("auto") == DCP_KEYBOARD_PLAYER_AUTO && dcp_keyboard_player_from_name("AUTO") == DCP_KEYBOARD_PLAYER_AUTO,
          "Keyboard Player names Auto");
    for (int player = 1; player <= 4; ++player) {
        char name[4];
        snprintf(name, sizeof(name), "%d", player);
        check(dcp_keyboard_player_from_name(name) == DCP_KEYBOARD_PLAYER_1 + player - 1, "Keyboard Player names each player");
        check(dcp_keyboard_player_slot(DCP_KEYBOARD_PLAYER_1 + player - 1) == player - 1, "Keyboard Player N plays slot N-1");
        check(dcp_keyboard_player_reserved_slot(DCP_KEYBOARD_PLAYER_1 + player - 1) == player - 1, "Keyboard Player N reserves slot N-1");
    }
    check(dcp_keyboard_player_from_name("disabled") == DCP_KEYBOARD_PLAYER_DISABLED && dcp_keyboard_player_slot(DCP_KEYBOARD_PLAYER_DISABLED) == -1 &&
              dcp_keyboard_player_reserved_slot(DCP_KEYBOARD_PLAYER_DISABLED) == -1,
          "Disabled plays no slot and reserves none");
    check(dcp_keyboard_player_slot(DCP_KEYBOARD_PLAYER_AUTO) == 0 && dcp_keyboard_player_reserved_slot(DCP_KEYBOARD_PLAYER_AUTO) == -1,
          "Auto plays slot 0 and reserves none");
    const char *invalid[] = {"", "0", "5", "-1", "banana", "player1", "Player 1", "1 ", "on", "off"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i)
        check(dcp_keyboard_player_from_name(invalid[i]) == -1, "an unusable Keyboard Player value names no setting");
    check(dcp_keyboard_player_from_name(NULL) == -1, "no name is no setting");
    check(!strcmp(dcp_keyboard_player_name(99), "auto") && !strcmp(dcp_keyboard_player_name(-3), "auto") &&
              !strcmp(dcp_keyboard_player_label(99), "Auto (Default)"),
          "a number that is no setting reads as Auto");
    check(dcp_keyboard_player_slot(99) == 0 && dcp_keyboard_player_reserved_slot(99) == -1, "a number that is no setting plays slot 0");
    for (int setting = 0; setting < DCP_KEYBOARD_PLAYER_COUNT; ++setting)
        check(dcp_keyboard_player_from_name(dcp_keyboard_player_name(setting)) == setting && dcp_keyboard_player_label(setting)[0],
              "every setting round-trips through its saved name");
}

static void reserved_player_table(void) {
    const DcpPadDevice devices[4] = {{1, 11, 0}, {2, 22, 1}, {3, 33, 2}, {4, 44, 3}};
    DcpPadOwners table;
    DcpPadAssignment placed[4];
    dcp_pad_owners_init(&table);
    check(table.reserved == -1 && dcp_pad_owners_free_slot(&table) == 0, "a new table reserves nothing");
    dcp_pad_owners_reserve(&table, 1);
    check(dcp_pad_owners_free_slot(&table) == 0, "a reserved player is skipped while another is free");
    check(dcp_pad_owners_assign(&table, devices, 3, placed, 4) == 3 && placed[0].slot == 0 && placed[1].slot == 2 && placed[2].slot == 3,
          "three gamepads leave the reserved player 2 free");
    check(dcp_pad_owners_free_slot(&table) == 1, "the reserved player is offered when no other is free");
    check(dcp_pad_owners_assign(&table, devices, 4, placed, 4) == 1 && placed[0].slot == 1 && placed[0].device.instance == 4,
          "the fourth gamepad takes the reserved player");
    check(dcp_pad_owners_free_slot(&table) == -1, "four gamepads fill the table");
    dcp_pad_owners_release(&table, 0);
    check(dcp_pad_owners_free_slot(&table) == 0, "a released player is offered again");
    dcp_pad_owners_reserve(&table, 7);
    check(table.reserved == -1, "a reservation outside the four players is ignored");
    dcp_pad_owners_reserve(&table, -1);
    check(table.reserved == -1, "no reservation clears it");
}

static void keyboard_without_gamepad(void) {
    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    check(read_player(1).connected == 1, "the keyboard alone leaves player 1 connected");
    check(!human(2) && !human(3) && !human(4), "the keyboard alone creates no other player");
    check(logged_in == 1, "the keyboard alone logs in no phantom player");
    hold_key(DCP_KEY_CROSS, true);
    hold_key(DCP_KEY_LEFT_STICK_LEFT, true);
    const PadData d = read_player(1);
    check(d.buttons == BTN_CROSS && d.left_x == 0, "the keyboard plays player 1 without a gamepad");
    hold_key(DCP_KEY_CROSS, false);
    hold_key(DCP_KEY_LEFT_STICK_LEFT, false);
    const PadData idle = read_player(1);
    check(idle.buttons == 0 && idle.left_x == 128, "a released keyboard leaves no button or axis held");
}

static void first_gamepad_takes_player_one(const Model *model) {
    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    FakePad *pad = add_pad(model);
    settle();
    check(player_of(pad) == 1, "a gamepad present at start takes player 1 beside the keyboard");
    check(!human(2) && logged_in == 1, "the keyboard reserves no second player for a gamepad");
    pad->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
    hold_key(DCP_KEY_SQUARE, true);
    check(read_player(1).buttons == (BTN_CROSS | BTN_SQUARE), "gamepad and keyboard share player 1 in Auto");

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    settle();
    hold_key(DCP_KEY_CROSS, true);
    check(read_player(1).buttons == BTN_CROSS, "the keyboard plays player 1 before the gamepad appears");
    hold_key(DCP_KEY_CROSS, false);
    pad = add_pad(model);
    rescan_now();
    check(player_of(pad) == 1, "a gamepad connected after the start takes player 1");
    check(!human(2) && logged_in == 1, "a late gamepad creates no second player in Auto");
    hold_key(DCP_KEY_CROSS, true);
    check(read_player(1).buttons == BTN_CROSS, "the keyboard keeps player 1 after the gamepad joins");
}

static void auto_with_many_gamepads(void) {
    const Model *models[4] = {&kDualShock, &kDualSense, &kXbox, &kSwitchPro};
    for (int count = 1; count <= 4; ++count) {
        restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
        for (int i = 0; i < count; ++i) add_pad(models[i]);
        settle();
        char what[96];
        for (int player = 1; player <= 4; ++player) {
            snprintf(what, sizeof(what), "%d gamepads in Auto: player %d is %s", count, player, player <= count ? "its gamepad" : "free");
            check(player <= count ? player_of(&fake[player - 1]) == player : !human(player), what);
        }
        hold_key(DCP_KEY_CROSS, true);
        for (int player = 1; player <= count; ++player) {
            snprintf(what, sizeof(what), "%d gamepads in Auto: only player 1 hears the keyboard (player %d)", count, player);
            check(read_player(player).buttons == (player == 1 ? BTN_CROSS : 0), what);
        }
    }
}

static void identical_gamepads(void) {
    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    FakePad *first = add_pad(&kDualShock);
    FakePad *second = add_pad(&kDualShock);
    settle();
    check(player_of(first) == 1 && player_of(second) == 2, "two identical gamepads take players 1 and 2");
    first->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
    check(read_player(1).buttons == BTN_CROSS && read_player(2).buttons == 0, "the first identical gamepad drives only player 1");
    first->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = false;
    second->buttons[SDL_GAMEPAD_BUTTON_EAST] = true;
    check(read_player(1).buttons == 0 && read_player(2).buttons == BTN_CIRCLE, "the second identical gamepad drives only player 2");

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    first = plug(0, &kDualShock, next_instance++, 0, "same/path");
    second = plug(1, &kDualShock, next_instance++, 0, "same/path");
    settle();
    check(player_of(first) == 1 && player_of(second) == 2, "two gamepads with one identity still take two players");
    check(!human(3), "two gamepads with one identity take no third player");

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    first = add_pad(&kSteamVirtual);
    second = add_pad(&kSteamVirtual);
    settle();
    check(player_of(first) == 1 && player_of(second) == 2, "two Steam Virtual Gamepads take players 1 and 2 in Auto");
}

static void explicit_keyboard_player(void) {
    for (int player = 1; player <= 4; ++player) {
        restart_pad(DCP_KEYBOARD_PLAYER_1 + player - 1);
        FakePad *pad = add_pad(&kDualShock);
        settle();
        const int pad_player = player == 1 ? 2 : 1;
        char what[112];
        snprintf(what, sizeof(what), "Keyboard Player %d: the DualShock 4 takes player %d", player, pad_player);
        check(player_of(pad) == pad_player, what);
        snprintf(what, sizeof(what), "Keyboard Player %d: the keyboard's player exists and is logged in", player);
        check(human(player) && (logged_in >> (player - 1) & 1), what);
        hold_key(DCP_KEY_CROSS, true);
        pad->buttons[SDL_GAMEPAD_BUTTON_EAST] = true;
        for (int p = 1; p <= 4; ++p) {
            if (!human(p)) continue;
            uint32_t expect = 0;
            if (p == player) expect |= BTN_CROSS;
            if (p == pad_player) expect |= BTN_CIRCLE;
            snprintf(what, sizeof(what), "Keyboard Player %d: player %d reads exactly its own devices", player, p);
            check(read_player(p).buttons == expect, what);
        }
        snprintf(what, sizeof(what), "Keyboard Player %d: no player beyond the two exists", player);
        int humans = 0;
        for (int p = 1; p <= 4; ++p) humans += human(p);
        check(humans == 2, what);
    }
}

static void explicit_keyboard_without_gamepad(void) {
    restart_pad(DCP_KEYBOARD_PLAYER_2);
    settle();
    check(read_player(1).connected == 1 && read_player(1).buttons == 0, "Keyboard Player 2: player 1 stays connected and idle");
    check(human(2) && (logged_in >> 1 & 1), "Keyboard Player 2 logs player 2 in at the start");
    hold_key(DCP_KEY_SQUARE, true);
    check(read_player(1).buttons == 0 && read_player(2).buttons == BTN_SQUARE, "Keyboard Player 2: the keys reach player 2 only");
    FakePad *pad = add_pad(&kDualShock);
    rescan_now();
    check(player_of(pad) == 1 && human(2), "a gamepad connected later takes player 1 beside Keyboard Player 2");
    pad->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
    check(read_player(1).buttons == BTN_CROSS && read_player(2).buttons == BTN_SQUARE, "each device keeps its own player");
}

static void keyboard_disabled(void) {
    restart_pad(DCP_KEYBOARD_PLAYER_DISABLED);
    FakePad *pad = add_pad(&kDualShock);
    settle();
    check(player_of(pad) == 1 && !human(2) && logged_in == 1, "Disabled: the gamepad takes player 1 and nothing else appears");
    hold_key(DCP_KEY_CROSS, true);
    hold_key(DCP_KEY_LEFT_STICK_LEFT, true);
    const PadData d = read_player(1);
    check(d.buttons == 0 && d.left_x == 128, "Disabled: the keyboard presses nothing in the game");
    pad->buttons[SDL_GAMEPAD_BUTTON_EAST] = true;
    check(read_player(1).buttons == BTN_CIRCLE, "Disabled: the gamepad still plays");
    check(list_input != NULL && (list_input() & BTN_CROSS) != 0, "Disabled: the keyboard still navigates the port's own lists");
    hold_key(DCP_KEY_CROSS, false);
    hold_key(DCP_KEY_LEFT_STICK_LEFT, false);

    restart_pad(DCP_KEYBOARD_PLAYER_DISABLED);
    settle();
    hold_key(DCP_KEY_CROSS, true);
    const PadData alone = read_player(1);
    check(alone.connected == 1 && alone.buttons == 0, "Disabled without a gamepad: player 1 stays connected and idle");
    check(!human(2) && !human(3) && !human(4) && logged_in == 1, "Disabled without a gamepad: no other player");
}

static void keyboard_shares_when_every_player_is_taken(void) {
    const Model *models[4] = {&kDualShock, &kDualSense, &kXbox, &kSwitchPro};
    for (int player = 1; player <= 4; ++player) {
        restart_pad(DCP_KEYBOARD_PLAYER_1 + player - 1);
        for (int i = 0; i < 4; ++i) add_pad(models[i]);
        settle();
        char what[128];
        int placed[5] = {0};
        for (int i = 0; i < 4; ++i) {
            const int at = player_of(&fake[i]);
            if (at >= 1 && at <= 4) ++placed[at];
        }
        for (int p = 1; p <= 4; ++p) {
            snprintf(what, sizeof(what), "Keyboard Player %d with four gamepads: player %d has one gamepad", player, p);
            check(placed[p] == 1, what);
        }
        snprintf(what, sizeof(what), "Keyboard Player %d with four gamepads: the last gamepad shares the keyboard's player", player);
        check(player_of(&fake[3]) == player, what);
        hold_key(DCP_KEY_CROSS, true);
        fake[3].buttons[SDL_GAMEPAD_BUTTON_EAST] = true;
        snprintf(what, sizeof(what), "Keyboard Player %d with four gamepads: the shared player hears both", player);
        check(read_player(player).buttons == (BTN_CROSS | BTN_CIRCLE), what);
        for (int p = 1; p <= 4; ++p) {
            if (p == player) continue;
            snprintf(what, sizeof(what), "Keyboard Player %d with four gamepads: player %d does not hear the keyboard", player, p);
            check((read_player(p).buttons & BTN_CROSS) == 0, what);
        }
    }

    restart_pad(DCP_KEYBOARD_PLAYER_2);
    for (int i = 0; i < 3; ++i) add_pad(models[i]);
    settle();
    check(player_of(&fake[0]) == 1 && player_of(&fake[1]) == 3 && player_of(&fake[2]) == 4,
          "Keyboard Player 2 keeps player 2 free while the others fill");
    FakePad *fourth = add_pad(models[3]);
    rescan_now();
    check(player_of(fourth) == 2, "the fourth gamepad takes the keyboard's player only when no other is free");
}

static void hotplug_keeps_the_other_players(void) {
    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    FakePad *a = add_pad(&kDualShock);
    FakePad *b = add_pad(&kDualSense);
    settle();
    check(player_of(a) == 1 && player_of(b) == 2, "two gamepads start as players 1 and 2");
    a->present = false;
    rescan_now();
    check(player_of(b) == 2 && human(2), "the second player keeps its player when the first gamepad leaves");
    FakePad *c = add_pad(&kXbox);
    rescan_now();
    check(player_of(c) == 1 && player_of(b) == 2, "a new gamepad takes the free player 1 without moving player 2");

    restart_pad(DCP_KEYBOARD_PLAYER_2);
    a = add_pad(&kDualShock);
    settle();
    hold_key(DCP_KEY_SQUARE, true);
    a->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
    check(read_player(1).buttons == BTN_CROSS && read_player(2).buttons == BTN_SQUARE, "Keyboard Player 2 and a gamepad play together");
    char path[32];
    snprintf(path, sizeof(path), "%s", a->path);
    a->present = false;
    PadData gone;
    rescan_now();
    check(read_state(1, &gone) == 0 && gone.buttons == 0 && gone.left_x == 128 && gone.connected == 1,
          "a removed gamepad leaves no held button and player 1 stays connected");
    check(read_player(2).buttons == BTN_SQUARE && human(2), "the keyboard keeps its player while the gamepad is away");
    check(!(player_of(&fake[0])), "the removed gamepad has no player");
    plug(0, &kDualShock, next_instance++, 0, path);
    rescan_now();
    check(player_of(&fake[0]) == 1, "the returning gamepad takes player 1 again, not the keyboard's player");
    check(read_player(1).buttons == 0, "the returning gamepad starts with nothing held");

    restart_pad(DCP_KEYBOARD_PLAYER_1);
    a = add_pad(&kDualShock);
    settle();
    check(player_of(a) == 2, "Keyboard Player 1 leaves player 1 to the keyboard");
    a->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
    check(read_player(2).buttons == BTN_CROSS, "the gamepad plays player 2");
    a->present = false;
    rescan_now();
    PadData second;
    check(read_state(2, &second) == 0 && second.buttons == 0 && second.connected == 0, "player 2 reads disconnected and neutral after the gamepad leaves");
    hold_key(DCP_KEY_CROSS, true);
    check(read_player(1).buttons == BTN_CROSS, "the keyboard keeps player 1 when the gamepad leaves");
}

static void other_inputs_stay_with_player_one(void) {
    restart_pad(DCP_KEYBOARD_PLAYER_2);
    add_pad(&kDualShock);
    settle();
    mouse_buttons = BTN_SQUARE;
    check(read_player(1).buttons == BTN_SQUARE && read_player(2).buttons == 0, "the mouse stays with player 1 under Keyboard Player 2");
    mouse_buttons = 0;
    screen_buttons = BTN_TRIANGLE;
    check(read_player(1).buttons == BTN_TRIANGLE && read_player(2).buttons == 0, "the touchscreen stays with player 1 under Keyboard Player 2");
    screen_buttons = 0;

    restart_pad(DCP_KEYBOARD_PLAYER_DISABLED);
    add_pad(&kDualShock);
    settle();
    mouse_buttons = BTN_SQUARE;
    check(read_player(1).buttons == BTN_SQUARE, "the mouse still plays player 1 with the keyboard disabled");
    mouse_buttons = 0;

    restart_pad(DCP_KEYBOARD_PLAYER_2);
    FakePad *pad = add_pad(&kDualShock);
    settle();
    dcpgpu_set_nintendo_controls(1);
    pad->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
    hold_key(DCP_KEY_CROSS, true);
    check(read_player(1).buttons == BTN_CIRCLE, "Nintendo Controls still swaps the gamepad under Keyboard Player 2");
    check(read_player(2).buttons == BTN_CROSS, "Nintendo Controls never swaps the keyboard");
    dcpgpu_set_nintendo_controls(0);
    accept_east = 1;
    check(read_player(1).buttons == BTN_CROSS && read_player(2).buttons == BTN_CROSS, "Japanese Menu Buttons leave every player's buttons alone");
    accept_east = 0;
    overlay_open = 1;
    check(read_player(1).buttons == 0 && read_player(2).buttons == 0, "an open menu keeps every player neutral, the keyboard's included");
    overlay_open = 0;
}


/* ---- ISSUE108-A6E391: Controller Assignment ---- */

static uint64_t model_key_of(const Model *model) {
    uint8_t guid[16] = {0};
    guid[0] = (uint8_t)model->vendor;
    guid[1] = (uint8_t)(model->vendor >> 8);
    guid[2] = (uint8_t)model->product;
    guid[3] = (uint8_t)(model->product >> 8);
    return dcp_pad_assign_key_from_guid(guid, sizeof(guid));
}
static void assign_model(const Model *model, int request) {
    check(dcp_pad_assign_set(&saved_assignments, model_key_of(model), request) != 0, "the assignment is saved");
}
static int humans(void) {
    int total = 0;
    for (int player = 1; player <= 4; ++player) total += human(player);
    return total;
}

static void assignment_list(void) {
    const uint8_t guid_a[16] = {1, 2, 3}, guid_b[16] = {1, 2, 4};
    const uint64_t a = dcp_pad_assign_key_from_guid(guid_a, 16), b = dcp_pad_assign_key_from_guid(guid_b, 16);
    check(a != 0 && b != 0 && a != b && a == dcp_pad_assign_key_from_guid(guid_a, 16), "a model key is stable, distinct and never 0");
    check(dcp_pad_assign_key_from_guid(NULL, 0) != 0, "an empty identity still has a key");

    check(dcp_pad_request_from_name("auto") == DCP_PAD_REQUEST_AUTO && dcp_pad_request_from_name("DISABLED") == DCP_PAD_REQUEST_DISABLED &&
              dcp_pad_request_from_name("Player3") == 3,
          "request names read case-insensitively");
    const char *unusable[] = {"", "player0", "player5", "1", "auto ", "player 1", "off"};
    for (size_t i = 0; i < sizeof(unusable) / sizeof(*unusable); ++i)
        check(dcp_pad_request_from_name(unusable[i]) == -2, "an unusable request name names nothing");
    check(dcp_pad_request_from_name(NULL) == -2, "no name is no request");
    for (int request = -1; request <= 4; ++request)
        check(dcp_pad_request_from_name(dcp_pad_request_name(request)) == request && dcp_pad_request_label(request)[0],
              "every request round-trips through its saved name");
    check(!strcmp(dcp_pad_request_name(99), "auto") && !strcmp(dcp_pad_request_label(99), "Auto (Default)"), "a number that is no request reads as Auto");

    DcpPadRequests list;
    memset(&list, 0, sizeof(list));
    check(dcp_pad_assign_set(&list, a, 2) && dcp_pad_assign_set(&list, b, DCP_PAD_REQUEST_DISABLED) && list.count == 2, "two entries are stored");
    check(dcp_pad_assign_lookup(&list, a) == 2 && dcp_pad_assign_lookup(&list, b) == DCP_PAD_REQUEST_DISABLED && dcp_pad_assign_lookup(&list, 77) == 0,
          "a model that is not listed is Auto");
    char text[512], key_a[17], key_b[17];
    dcp_pad_assign_key_text(a, key_a);
    dcp_pad_assign_key_text(b, key_b);
    const size_t length = dcp_pad_assign_format(&list, text, sizeof(text));
    char expected[96];
    snprintf(expected, sizeof(expected), "%s:player2,%s:disabled", key_a, key_b);
    check(length == strlen(text) && !strcmp(text, expected), "the list is written as key:player entries");
    DcpPadRequests back;
    check(dcp_pad_assign_parse(text, &back) == 1 && back.count == 2 && dcp_pad_assign_lookup(&back, a) == 2 &&
              dcp_pad_assign_lookup(&back, b) == DCP_PAD_REQUEST_DISABLED,
          "a written list reads back whole");
    check(dcp_pad_assign_set(&list, a, DCP_PAD_REQUEST_AUTO) && list.count == 1 && dcp_pad_assign_lookup(&list, a) == 0 &&
              dcp_pad_assign_lookup(&list, b) == DCP_PAD_REQUEST_DISABLED,
          "Auto removes the entry and keeps the others");
    check(dcp_pad_assign_format(&list, text, 10) == 0 && text[0] == 0, "a buffer too small for an entry gets none");
    check(dcp_pad_assign_format(&list, text, 0) == 0, "no buffer is written nothing");

    check(dcp_pad_assign_parse("", &back) == 1 && back.count == 0 && dcp_pad_assign_parse(NULL, &back) == 1 && back.count == 0,
          "an empty list is a clean empty list");
    char mixed[256];
    snprintf(mixed, sizeof(mixed), "zz:player1,%s:banana,%s:auto,%s:PLAYER4,short:player1,,%s:player1", key_a, key_a, key_b, key_b);
    check(dcp_pad_assign_parse(mixed, &back) == 0 && back.count == 1 && dcp_pad_assign_lookup(&back, b) == 4,
          "unusable entries are skipped, a duplicate keeps the first, and the list is not clean");
    DcpPadRequests full;
    memset(&full, 0, sizeof(full));
    for (uint64_t key = 1; key <= DCP_PAD_ASSIGN_MAX; ++key) check(dcp_pad_assign_set(&full, key, 1), "the list takes sixteen models");
    check(dcp_pad_assign_set(&full, 99, 1) == 0 && full.count == DCP_PAD_ASSIGN_MAX, "a seventeenth model is refused");
    check(dcp_pad_assign_set(&full, 3, 4) == 1 && dcp_pad_assign_lookup(&full, 3) == 4, "a full list still changes a listed model");

    const uint64_t keys[3] = {a, b, a};
    int resolved[3];
    memset(&list, 0, sizeof(list));
    dcp_pad_assign_set(&list, a, 2);
    dcp_pad_assign_resolve(&list, keys, 3, resolved);
    check(resolved[0] == 2 && resolved[1] == 0 && resolved[2] == 0, "a player goes to the first of identical controllers only");
    dcp_pad_assign_set(&list, a, DCP_PAD_REQUEST_DISABLED);
    dcp_pad_assign_resolve(&list, keys, 3, resolved);
    check(resolved[0] == -1 && resolved[1] == 0 && resolved[2] == -1, "Disabled covers every identical controller");
}

static void owner_table_requests(void) {
    const DcpPadDevice devices[3] = {{1, 11, 0}, {2, 22, 1}, {3, 33, 2}};
    DcpPadOwners table, plain;
    DcpPadArrangement plan;
    DcpPadAssignment placed[4];
    dcp_pad_owners_init(&table);
    dcp_pad_owners_init(&plain);
    const int none[3] = {0, 0, 0};
    dcp_pad_owners_arrange(&table, devices, none, 3, &plan);
    check(dcp_pad_owners_assign(&plain, devices, 3, placed, 4) == 3 && plan.assigned_count == 3, "all Auto places the same devices as assign");
    for (size_t i = 0; i < 3; ++i)
        check(plan.assigned[i].slot == placed[i].slot && plan.assigned[i].device.instance == placed[i].device.instance &&
                  plan.assigned[i].reason == placed[i].reason && plan.assigned[i].requested == 0 && plan.assigned[i].conflict_slot == -1 &&
                  !plan.assigned[i].displaced,
              "all Auto changes nothing about a placement");
    check(plan.released_count == 0 && plan.unplaced_count == 0, "all Auto releases and leaves out nobody");

    dcp_pad_owners_init(&table);
    const int wish[3] = {0, 0, 1};
    dcp_pad_owners_arrange(&table, devices, wish, 3, &plan);
    check(plan.assigned_count == 3 && plan.assigned[0].device.instance == 3 && plan.assigned[0].slot == 0 &&
              plan.assigned[0].reason == DCP_PAD_ASSIGN_REQUESTED && plan.assigned[0].requested == 1,
          "the device that asked for player 1 is placed first on it");
    check(dcp_pad_owners_slot_of(&table, 1) == 1 && dcp_pad_owners_slot_of(&table, 2) == 2, "the Auto devices follow in scan order");

    dcp_pad_owners_init(&table);
    const int clash[3] = {2, 2, 0};
    dcp_pad_owners_arrange(&table, devices, clash, 3, &plan);
    check(dcp_pad_owners_slot_of(&table, 1) == 1 && dcp_pad_owners_slot_of(&table, 2) == 0 && dcp_pad_owners_slot_of(&table, 3) == 2,
          "two requests for player 2: the first in scan order keeps it, the other takes the lowest free player");
    int lost = -1;
    for (size_t i = 0; i < plan.assigned_count; ++i)
        if (plan.assigned[i].device.instance == 2) lost = (int)i;
    check(lost >= 0 && plan.assigned[lost].requested == 2 && plan.assigned[lost].conflict_slot == 1 && plan.assigned[lost].reason != DCP_PAD_ASSIGN_REQUESTED,
          "the device that lost says which player kept it from its request");

    DcpPadOwners again;
    dcp_pad_owners_init(&again);
    DcpPadArrangement second;
    dcp_pad_owners_arrange(&again, devices, clash, 3, &second);
    bool same = second.assigned_count == plan.assigned_count;
    for (uint32_t instance = 1; instance <= 3; ++instance) same = same && dcp_pad_owners_slot_of(&again, instance) == dcp_pad_owners_slot_of(&table, instance);
    check(same, "the same scan always gives the same players");

    const int outside[3] = {9, -5, 5};
    dcp_pad_owners_init(&table);
    dcp_pad_owners_arrange(&table, devices, outside, 3, &plan);
    check(plan.assigned_count == 3 && plan.assigned[0].requested == 0 && plan.unplaced_count == 0, "a request outside the table is Auto");

    dcp_pad_owners_init(&table);
    const int off[3] = {0, -1, 0};
    dcp_pad_owners_arrange(&table, devices, off, 3, &plan);
    check(plan.assigned_count == 2 && dcp_pad_owners_slot_of(&table, 2) == -1 && dcp_pad_owners_slot_of(&table, 3) == 1 && plan.unplaced_count == 0,
          "a disabled device takes no player and is not reported as left out");

    dcp_pad_owners_init(&table);
    const DcpPadDevice first[1] = {{1, 11, 0}};
    dcp_pad_owners_arrange(&table, first, none, 1, &plan);
    const DcpPadDevice both[2] = {{1, 11, 0}, {2, 22, 1}};
    const int second_wants[2] = {0, 1};
    dcp_pad_owners_arrange(&table, both, second_wants, 2, &plan);
    check(plan.released_count == 1 && plan.released[0] == 0 && plan.assigned_count == 2 && dcp_pad_owners_slot_of(&table, 2) == 0 &&
              dcp_pad_owners_slot_of(&table, 1) == 1,
          "a later device that asked for player 1 takes it and the Auto holder moves to a free player");
    check(plan.assigned[0].reason == DCP_PAD_ASSIGN_REQUESTED && plan.assigned[1].displaced && plan.assigned[1].conflict_slot == 0,
          "the moved device is reported as displaced from player 1");
    dcp_pad_owners_arrange(&table, both, second_wants, 2, &plan);
    check(plan.assigned_count == 0 && plan.released_count == 0, "the next scan changes nothing");
    const DcpPadDevice three[3] = {{1, 11, 0}, {2, 22, 1}, {3, 33, 2}};
    const int third_wants[3] = {0, 1, 1};
    dcp_pad_owners_arrange(&table, three, third_wants, 3, &plan);
    check(plan.released_count == 0 && dcp_pad_owners_slot_of(&table, 2) == 0 && dcp_pad_owners_slot_of(&table, 3) == 2,
          "a third device asking for a held player never takes it");

    dcp_pad_owners_init(&table);
    const DcpPadDevice crowd[4] = {{1, 11, 0}, {2, 22, 1}, {3, 33, 2}, {4, 44, 3}};
    const int crowd_wants[4] = {0, 0, 0, 0};
    dcp_pad_owners_arrange(&table, crowd, crowd_wants, 4, &plan);
    const DcpPadDevice fifth[5] = {{1, 11, 0}, {2, 22, 1}, {3, 33, 2}, {4, 44, 3}, {5, 55, 4}};
    const int fifth_wants[5] = {0, 0, 0, 0, 2};
    dcp_pad_owners_arrange(&table, fifth, fifth_wants, 5, &plan);
    check(plan.released_count == 1 && plan.released[0] == 1 && dcp_pad_owners_slot_of(&table, 5) == 1 && dcp_pad_owners_slot_of(&table, 2) == -1 &&
              plan.unplaced_count == 1 && plan.unplaced[0] == 2,
          "with four players taken, a request moves its holder out and reports it as left out");

    dcp_pad_owners_init(&table);
    dcp_pad_owners_reserve(&table, 1);
    const DcpPadDevice one[1] = {{1, 11, 0}};
    const int p2[1] = {2};
    dcp_pad_owners_arrange(&table, one, p2, 1, &plan);
    check(dcp_pad_owners_slot_of(&table, 1) == 1, "a request beats the player the keyboard keeps");
}

static void issue_reproduced(void) {
    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    FakePad *virtual_pad = add_pad(&kSteamVirtual);
    FakePad *ds4 = add_pad(&kDualShock);
    settle();
    check(player_of(virtual_pad) == 1 && player_of(ds4) == 2, "Auto: a virtual gamepad detected first is player 1 and the DualShock 4 player 2");
    ds4->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
    check(read_player(1).buttons == 0 && read_player(2).buttons == BTN_CROSS, "Auto: the DualShock 4 drives player 2 only");

    for (int order = 0; order < 2; ++order) {
        restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
        assign_model(&kDualShock, 1);
        if (order == 0) {
            virtual_pad = add_pad(&kSteamVirtual);
            ds4 = add_pad(&kDualShock);
        } else {
            ds4 = add_pad(&kDualShock);
            virtual_pad = add_pad(&kSteamVirtual);
        }
        settle();
        check(player_of(ds4) == 1 && player_of(virtual_pad) == 2, order ? "DualShock 4 = Player 1, detected first" : "DualShock 4 = Player 1, detected second");
        ds4->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
        virtual_pad->buttons[SDL_GAMEPAD_BUTTON_EAST] = true;
        check(read_player(1).buttons == BTN_CROSS && read_player(2).buttons == BTN_CIRCLE, "each gamepad drives only its own player");
        check(humans() == 2 && logged_in == 3, "the assignment creates no phantom player");
    }

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    assign_model(&kDualShock, 1);
    virtual_pad = add_pad(&kSteamVirtual);
    settle();
    check(player_of(virtual_pad) == 1, "the virtual gamepad plays player 1 until the DualShock 4 arrives");
    virtual_pad->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
    check(read_player(1).buttons == BTN_CROSS, "the virtual gamepad holds Cross on player 1");
    ds4 = add_pad(&kDualShock);
    rescan_now();
    check(player_of(ds4) == 1 && player_of(virtual_pad) == 2, "the DualShock 4 takes player 1 when it connects and the virtual gamepad moves to player 2");
    check(read_player(1).buttons == 0 && read_player(2).buttons == BTN_CROSS, "no button stays held on player 1 after the move");
    check(humans() == 2 && (logged_in >> 1 & 1), "the moved gamepad's new player is logged in");
    ds4->buttons[SDL_GAMEPAD_BUTTON_EAST] = true;
    ds4->present = false;
    rescan_now();
    PadData gone;
    check(read_state(1, &gone) == 0 && gone.buttons == 0 && gone.left_x == 128 && gone.connected == 1, "a removed DualShock 4 leaves player 1 neutral");
    check(player_of(virtual_pad) == 2 && read_player(2).buttons == BTN_CROSS, "the virtual gamepad keeps player 2 meanwhile");
}

static void disable_one_gamepad(void) {
    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    assign_model(&kSteamVirtual, DCP_PAD_REQUEST_DISABLED);
    FakePad *virtual_pad = add_pad(&kSteamVirtual);
    FakePad *ds4 = add_pad(&kDualShock);
    settle();
    check(player_of(virtual_pad) == 0 && player_of(ds4) == 1 && humans() == 1 && logged_in == 1, "a disabled gamepad takes no player and the DualShock 4 is player 1");
    virtual_pad->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
    check(read_player(1).buttons == 0, "a disabled gamepad presses nothing");
    ds4->buttons[SDL_GAMEPAD_BUTTON_EAST] = true;
    check(read_player(1).buttons == BTN_CIRCLE, "the other gamepad still plays");

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    assign_model(&kSteamVirtual, DCP_PAD_REQUEST_DISABLED);
    virtual_pad = add_pad(&kSteamVirtual);
    settle();
    hold_key(DCP_KEY_CROSS, true);
    virtual_pad->buttons[SDL_GAMEPAD_BUTTON_EAST] = true;
    check(player_of(virtual_pad) == 0 && humans() == 1 && read_player(1).buttons == BTN_CROSS, "a disabled gamepad alone leaves the keyboard on player 1");

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    assign_model(&kSteamVirtual, DCP_PAD_REQUEST_DISABLED);
    virtual_pad = add_pad(&kSteamVirtual);
    FakePad *second = add_pad(&kSteamVirtual);
    ds4 = add_pad(&kDualShock);
    settle();
    check(player_of(virtual_pad) == 0 && player_of(second) == 0 && player_of(ds4) == 1, "Disabled covers every gamepad of the model");

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    assign_model(&kViGEm, DCP_PAD_REQUEST_DISABLED);
    FakePad *vigem = add_pad(&kViGEm);
    ds4 = add_pad(&kDualShock);
    FakePad *xbox = add_pad(&kXbox);
    settle();
    check(player_of(vigem) == 0 && player_of(ds4) == 1 && player_of(xbox) == 2, "a disabled virtual pad leaves the others in their order");
    vigem->present = false;
    rescan_now();
    check(player_of(ds4) == 1 && player_of(xbox) == 2 && humans() == 2, "unplugging a disabled gamepad changes nothing");
}

static void conflicting_assignments(void) {
    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    assign_model(&kDualShock, 1);
    assign_model(&kDualSense, 1);
    FakePad *a = add_pad(&kDualShock);
    FakePad *b = add_pad(&kDualSense);
    settle();
    check(player_of(a) == 1 && player_of(b) == 2, "two models assigned player 1: the first detected keeps it and the other takes player 2");
    check(humans() == 2, "a conflict drops no gamepad and adds none");

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    assign_model(&kDualShock, 1);
    assign_model(&kDualSense, 1);
    b = add_pad(&kDualSense);
    a = add_pad(&kDualShock);
    settle();
    check(player_of(b) == 1 && player_of(a) == 2, "the detection order decides a conflict, whichever model comes first");
    FakePad *c = add_pad(&kXbox);
    rescan_now();
    check(player_of(b) == 1 && player_of(a) == 2 && player_of(c) == 3, "a later gamepad takes the lowest free player");

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    assign_model(&kDualShock, 1);
    assign_model(&kXbox, 1);
    a = add_pad(&kDualShock);
    settle();
    c = add_pad(&kXbox);
    rescan_now();
    check(player_of(a) == 1 && player_of(c) == 2, "a gamepad that arrives later never takes a player another gamepad was assigned");
    a->present = false;
    rescan_now();
    check(player_of(c) == 2, "the other gamepad stays where it is when the holder leaves");

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    assign_model(&kDualShock, 3);
    assign_model(&kXbox, 3);
    assign_model(&kSwitchPro, 3);
    FakePad *pads[3] = {add_pad(&kDualShock), add_pad(&kXbox), add_pad(&kSwitchPro)};
    settle();
    check(player_of(pads[0]) == 3 && player_of(pads[1]) == 1 && player_of(pads[2]) == 2, "three requests for player 3: one gets it, the others fill the free players in order");
}

static void assignment_with_keyboard_player(void) {
    restart_pad(DCP_KEYBOARD_PLAYER_2);
    assign_model(&kDualShock, 2);
    FakePad *ds4 = add_pad(&kDualShock);
    settle();
    hold_key(DCP_KEY_CROSS, true);
    ds4->buttons[SDL_GAMEPAD_BUTTON_EAST] = true;
    check(player_of(ds4) == 2 && read_player(2).buttons == (BTN_CROSS | BTN_CIRCLE) && read_player(1).buttons == 0,
          "a controller assigned to the keyboard's player gets it and shares it");
    check(humans() == 2, "the keyboard and the controller together are two players at most");

    restart_pad(DCP_KEYBOARD_PLAYER_DISABLED);
    assign_model(&kDualShock, 3);
    ds4 = add_pad(&kDualShock);
    settle();
    ds4->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
    hold_key(DCP_KEY_CROSS, true);
    check(player_of(ds4) == 3 && read_player(3).buttons == BTN_CROSS && read_player(1).connected == 1 && read_player(1).buttons == 0 && !human(2),
          "player 3 plays alone while the keyboard is disabled and player 1 stays idle");

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    assign_model(&kDualShock, 4);
    ds4 = add_pad(&kDualShock);
    settle();
    hold_key(DCP_KEY_SQUARE, true);
    ds4->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
    check(player_of(ds4) == 4 && read_player(1).buttons == BTN_SQUARE && read_player(4).buttons == BTN_CROSS && !human(2) && !human(3),
          "a controller assigned to player 4 leaves the Auto keyboard on player 1 and creates no player in between");

    restart_pad(DCP_KEYBOARD_PLAYER_1);
    assign_model(&kDualShock, 1);
    ds4 = add_pad(&kDualShock);
    settle();
    hold_key(DCP_KEY_CROSS, true);
    ds4->buttons[SDL_GAMEPAD_BUTTON_EAST] = true;
    check(player_of(ds4) == 1 && read_player(1).buttons == (BTN_CROSS | BTN_CIRCLE), "Keyboard Player 1 and a controller assigned to player 1 share it");
}

static void four_assigned_players(void) {
    const Model *models[4] = {&kDualShock, &kDualSense, &kXbox, &kSwitchPro};
    for (int rotation = 0; rotation < 4; ++rotation) {
        restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
        for (int i = 0; i < 4; ++i) assign_model(models[i], 4 - i);
        for (int i = 0; i < 4; ++i) add_pad(models[(i + rotation) % 4]);
        settle();
        char what[112];
        for (int i = 0; i < 4; ++i) {
            const Model *model = fake[i].model;
            int expected = 0;
            for (int k = 0; k < 4; ++k)
                if (models[k] == model) expected = 4 - k;
            snprintf(what, sizeof(what), "four assigned players, detection rotated by %d: %s is player %d", rotation, model->name, expected);
            check(player_of(&fake[i]) == expected, what);
        }
        for (int i = 0; i < 4; ++i) fake[i].buttons[SDL_GAMEPAD_BUTTON_SOUTH] = i == 0;
        for (int player = 1; player <= 4; ++player) {
            snprintf(what, sizeof(what), "four assigned players: player %d hears only its gamepad", player);
            check(read_player(player).buttons == (player_of(&fake[0]) == player ? BTN_CROSS : 0), what);
        }
        check(humans() == 4 && logged_in == 15, "four assigned players are exactly four players");
    }

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    assign_model(&kXbox, 3);
    FakePad *only = add_pad(&kXbox);
    settle();
    check(player_of(only) == 3 && human(1) && !human(2) && human(3) && !human(4) && read_player(1).connected == 1,
          "a lone gamepad on player 3 leaves player 1 connected and idle and creates no player 2");
}

static void identical_assigned_gamepads(void) {
    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    assign_model(&kDualShock, 2);
    FakePad *first = add_pad(&kDualShock);
    FakePad *second = add_pad(&kDualShock);
    settle();
    check(player_of(first) == 2 && player_of(second) == 1, "identical gamepads: the first detected gets the assigned player and the other takes a free one");
    first->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
    second->buttons[SDL_GAMEPAD_BUTTON_EAST] = true;
    check(read_player(2).buttons == BTN_CROSS && read_player(1).buttons == BTN_CIRCLE, "identical gamepads play independently");
    first->present = false;
    rescan_now();
    check(player_of(second) == 1 && read_player(1).buttons == BTN_CIRCLE, "the other identical gamepad keeps its player when the first leaves");
    FakePad *back = add_pad(&kDualShock);
    rescan_now();
    check(player_of(back) == 2 && player_of(second) == 1, "a returning identical gamepad takes the assigned player again");

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    assign_model(&kDualShock, DCP_PAD_REQUEST_DISABLED);
    first = add_pad(&kDualShock);
    second = add_pad(&kDualShock);
    settle();
    check(player_of(first) == 0 && player_of(second) == 0 && humans() == 1, "Disabled covers both identical gamepads");

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    assign_model(&kSteamVirtual, 1);
    first = plug(0, &kSteamVirtual, next_instance++, 0, "same/path");
    second = plug(1, &kSteamVirtual, next_instance++, 0, "same/path");
    settle();
    check(player_of(first) == 1 && player_of(second) == 2, "gamepads with one identity and one assigned player still get two players");
}

static void hotplug_and_reconnect_with_assignment(void) {
    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    assign_model(&kDualShock, 1);
    FakePad *virtual_pad = add_pad(&kSteamVirtual);
    FakePad *ds4 = add_pad(&kDualShock);
    settle();
    check(player_of(ds4) == 1 && player_of(virtual_pad) == 2, "start: the DualShock 4 is player 1");
    ds4->present = false;
    rescan_now();
    check(player_of(virtual_pad) == 2 && human(2), "the virtual gamepad keeps player 2 when the DualShock 4 leaves");
    FakePad *again = add_pad(&kDualShock);
    rescan_now();
    check(player_of(again) == 1 && player_of(virtual_pad) == 2, "the reconnected DualShock 4 takes player 1 again without moving the other");
    check(humans() == 2 && logged_in == 3, "a reconnection adds no player");

    virtual_pad->present = false;
    rescan_now();
    FakePad *virtual_again = add_pad(&kSteamVirtual);
    rescan_now();
    check(player_of(again) == 1 && player_of(virtual_again) == 2, "a returning virtual gamepad takes the free player and leaves the assigned one alone");

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    assign_model(&kDualShock, 1);
    add_pad(&kSteamVirtual);
    add_pad(&kXbox);
    add_pad(&kSwitchPro);
    settle();
    check(player_of(&fake[0]) == 1 && player_of(&fake[1]) == 2 && player_of(&fake[2]) == 3, "start: three Auto gamepads fill players 1 to 3");
    fake[0].buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
    FakePad *late = add_pad(&kDualShock);
    rescan_now();
    check(player_of(late) == 1 && player_of(&fake[0]) == 4, "a late DualShock 4 takes player 1 and the player that held it moves to the last free player");
    check(player_of(&fake[1]) == 2 && player_of(&fake[2]) == 3, "the other players are not shuffled");
    check(read_player(1).buttons == 0 && read_player(4).buttons == BTN_CROSS, "the moved gamepad's held button follows it, player 1 holds nothing");
    check(humans() == 4, "no phantom player appears after the move");

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    assign_model(&kSwitchPro, 2);
    FakePad *p0 = add_pad(&kSteamVirtual);
    FakePad *p1 = add_pad(&kDualShock);
    FakePad *p2 = add_pad(&kDualSense);
    FakePad *p3 = add_pad(&kXbox);
    settle();
    FakePad *sw = add_pad(&kSwitchPro);
    p1->buttons[SDL_GAMEPAD_BUTTON_SOUTH] = true;
    sw->buttons[SDL_GAMEPAD_BUTTON_EAST] = true;
    rescan_now();
    check(player_of(sw) == 2 && player_of(p1) == 0 && player_of(p0) == 1 && player_of(p2) == 3 && player_of(p3) == 4,
          "with four players taken, the assigned gamepad takes its player and the holder is left out");
    check(read_player(2).buttons == BTN_CIRCLE, "the left-out gamepad drives nobody");
    sw->present = false;
    rescan_now();
    check(player_of(p1) == 2 && humans() == 4, "the left-out gamepad takes the player back when it frees up");
}

static void persistence_and_identifiers(void) {
    for (int session = 0; session < 3; ++session) {
        restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
        assign_model(&kDualShock, 1);
        dcp_pad_assign_set(&saved_assignments, 0x1234, 3);
        char path[32];
        snprintf(path, sizeof(path), "session%d/a", session);
        FakePad *virtual_pad = plug(session % 3, &kSteamVirtual, next_instance += 17, session == 1 ? 3 : 0, path);
        snprintf(path, sizeof(path), "session%d/b", session);
        FakePad *ds4 = plug(session % 3 + 3, &kDualShock, next_instance += 5, session == 2 ? 0 : 2, path);
        settle();
        char what[112];
        snprintf(what, sizeof(what), "session %d: the assignment holds with new instance ids, paths and SDL player indexes", session);
        check(player_of(ds4) == 1 && player_of(virtual_pad) == 2 && humans() == 2, what);
    }

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    FakePad *virtual_pad = add_pad(&kSteamVirtual);
    FakePad *ds4 = add_pad(&kDualShock);
    settle();
    check(player_of(virtual_pad) == 1 && player_of(ds4) == 2, "no saved assignment: a configuration from before keeps every gamepad on Auto");

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    for (uint64_t key = 1; key <= DCP_PAD_ASSIGN_MAX; ++key) dcp_pad_assign_set(&saved_assignments, 0x9000 + key, 4);
    virtual_pad = add_pad(&kSteamVirtual);
    ds4 = add_pad(&kDualShock);
    settle();
    check(player_of(virtual_pad) == 1 && player_of(ds4) == 2, "assignments of gamepads that are not connected change nothing");

    restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
    assign_model(&kDualShock, 2);
    settle();
    check(humans() == 1 && read_player(1).connected == 1 && logged_in == 1, "an assignment without its gamepad creates no player");
}

static void many_gamepads_keep_automatic_order(void) {
    const Model *models[4] = {&kDualShock, &kDualSense, &kXbox, &kSwitchPro};
    for (int count = 1; count <= 4; ++count) {
        restart_pad(DCP_KEYBOARD_PLAYER_AUTO);
        dcp_pad_assign_set(&saved_assignments, 0x77, 2);
        for (int i = 0; i < count; ++i) add_pad(models[i]);
        settle();
        char what[112];
        for (int i = 0; i < count; ++i) {
            snprintf(what, sizeof(what), "an unrelated saved assignment: %d gamepads keep the automatic order (gamepad %d)", count, i + 1);
            check(player_of(&fake[i]) == i + 1, what);
        }
    }
}

static void issue108_controller_assignment(void) {
    assignment_list();
    owner_table_requests();
    issue_reproduced();
    disable_one_gamepad();
    conflicting_assignments();
    assignment_with_keyboard_player();
    four_assigned_players();
    identical_assigned_gamepads();
    hotplug_and_reconnect_with_assignment();
    persistence_and_identifiers();
    many_gamepads_keep_automatic_order();
}

static void issue108_keyboard_player(void) {
    keyboard_player_names();
    reserved_player_table();
    keyboard_without_gamepad();
    const Model *models[] = {&kDualShock, &kDualSense, &kXbox, &kSwitchPro, &kSteamDeck, &kSteamVirtual, &kGeneric};
    for (size_t i = 0; i < sizeof(models) / sizeof(*models); ++i) first_gamepad_takes_player_one(models[i]);
    auto_with_many_gamepads();
    identical_gamepads();
    explicit_keyboard_player();
    explicit_keyboard_without_gamepad();
    keyboard_disabled();
    keyboard_shares_when_every_player_is_taken();
    hotplug_keeps_the_other_players();
    other_inputs_stay_with_player_one();
}

int main(int argc, char **argv) {
    PadInit init = (PadInit)runtime_pad_resolve("scePadInit");
    open_pad = (PadOpen)runtime_pad_resolve("scePadOpen");
    read_state = (PadReadState)runtime_pad_resolve("scePadReadState");
    if (!init || !open_pad || !read_state) {
        printf("FAIL  the pad imports resolve\n");
        return 1;
    }
    check(init() == 0, "scePadInit");
    check(list_input != NULL, "scePadInit hands the save list its input");

    if (argc == 2 && !strcmp(argv[1], "issue108")) {
        issue108_keyboard_player();
        const unsigned keyboard_failures = failures, keyboard_checks = checks;
        issue108_controller_assignment();
        printf("%s  Keyboard Player tests (%u checks)\n", keyboard_failures ? "FAIL" : "PASS", keyboard_checks);
        printf("GROUP|keyboard-player-runtime|%s\n", keyboard_failures ? "FAIL" : "PASS");
        printf("%s  Controller Assignment tests (%u checks)\n", failures > keyboard_failures ? "FAIL" : "PASS", checks - keyboard_checks);
        printf("GROUP|controller-assignment-runtime|%s\n", failures > keyboard_failures ? "FAIL" : "PASS");
        return failures ? 1 : 0;
    }
    const Model *first[4] = {&kSteamVirtual, &kSwitchPro, &kSteamDeck, &kXbox};
    const Model *second[4] = {&kDualShock, &kDualSense, &kGeneric, &kSteamVirtual};
    const Model *third[4] = {&kXbox, &kSwitchPro, &kDualShock, &kDualSense};
    default_is_unchanged(first, "default, set 1");
    default_is_unchanged(second, "default, set 2");
    model_matrix(first, "set 1");
    model_matrix(second, "set 2");
    model_matrix(third, "set 3");
    other_buttons_unchanged();
    keyboard_mouse_touchscreen_unchanged();
    touchscreen_contact_reaches_game();
    seeded_setting();
    menu_buttons_and_lists();
    port_chords_hidden();
    identical_virtual_pads();
    live_change();
    custom_remapping();
    hotplug_beyond_four();
    issue108_keyboard_player();
    issue108_controller_assignment();

    if (failures) {
        printf("FAIL  %u of %u pad runtime check(s) failed\n", failures, checks);
        return 1;
    }
    printf("PASS  pad runtime tests (%u checks)\n", checks);
    return 0;
}
