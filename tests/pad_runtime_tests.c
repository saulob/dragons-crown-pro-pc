/* Headless test of the pad the game reads (DCP-AJXDPZ, Nintendo Controls): the real src/runtime_pad.c and
 * src/dcp_pad_owner.c on fake SDL gamepads, read through the guest's own scePad imports. Checks the PS4 buttons the
 * game receives for every device identity, player and setting. No window, SDL library, controller or audio device. */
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
int dcpgpu_controller_exit_shortcut(void) { return 0; }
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

int main(void) {
    PadInit init = (PadInit)runtime_pad_resolve("scePadInit");
    open_pad = (PadOpen)runtime_pad_resolve("scePadOpen");
    read_state = (PadReadState)runtime_pad_resolve("scePadReadState");
    if (!init || !open_pad || !read_state) {
        printf("FAIL  the pad imports resolve\n");
        return 1;
    }
    check(init() == 0, "scePadInit");
    check(list_input != NULL, "scePadInit hands the save list its input");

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
    identical_virtual_pads();
    live_change();
    custom_remapping();
    hotplug_beyond_four();

    if (failures) {
        printf("FAIL  %u of %u pad runtime check(s) failed\n", failures, checks);
        return 1;
    }
    printf("PASS  pad runtime tests (%u checks)\n", checks);
    return 0;
}
