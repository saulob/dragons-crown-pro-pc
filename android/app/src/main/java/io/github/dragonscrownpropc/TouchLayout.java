// SPDX-License-Identifier: GPL-2.0-or-later
// Control table, default positions, hit testing, pointer ownership, axis and D-pad math and the layout editor are
// adapted from TouchControllerOverlay.java of https://github.com/eladharels/uncharted_android (GPL-2.0-or-later),
// revision d77e6c190489373b8c0b566f03c8060cd701a67a. The floating left stick follows bbport_touchpad.cpp of
// https://github.com/NecroArchive/uncharted-android (GPL-2.0-or-later), revision aa151a51852be858e0a66e18a8c67c814c56fa97.
package io.github.dragonscrownpropc;

import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.Map;
import java.util.Set;

/** The on-screen controller without Android types: geometry in layout units, fingers and the pad state they produce. */
final class TouchLayout {
    static final String[] NAMES = {
        "l2", "l1", "padmenu", "start", "r1", "r2",
        "up", "left", "right", "down", "triangle", "circle", "cross", "square",
        "leftstick", "l3", "r3", "rightstick"
    };
    /** Positions on the reference's 1280x720 canvas. */
    private static final float[][] DEFAULT = {
        {87, 105}, {213, 105}, {550, 128}, {730, 128}, {1067, 105}, {1193, 105},
        {160, 395}, {90, 465}, {230, 465}, {160, 535},
        {1120, 405}, {1190, 475}, {1120, 545}, {1050, 475},
        {320, 612}, {420, 614}, {860, 614}, {960, 612}
    };
    static final String SURFACE = "surface";
    static final String MENU = "menu";
    static final String DPAD = "dpad";

    /** PS4 pad bits, as src/dcp_pad_buttons.h. */
    static final int L3 = 0x2, R3 = 0x4, OPTIONS = 0x8, UP = 0x10, RIGHT = 0x20, DOWN = 0x40, LEFT = 0x80,
            L2 = 0x100, R2 = 0x200, L1 = 0x400, R1 = 0x800, TRIANGLE = 0x1000, CIRCLE = 0x2000, CROSS = 0x4000,
            SQUARE = 0x8000;
    static final int TOUCHPAD_NONE = 0, TOUCHPAD_LEFT = 1, TOUCHPAD_RIGHT = 2;

    static final float MIN_SIZE = 0.6f, MAX_SIZE = 2f, SIZE_STEP = 1.1f;
    private static final float STICK_RANGE = 56, DPAD_DEAD = 22, CURSOR_JITTER = 0.06f;
    static final float MENU_X = 640, MENU_Y = 46, MENU_RADIUS = 34;
    static final float BAR_TOP = 9, BAR_BOTTOM = 62;
    /** START and MENU are larger than the shoulder buttons. */
    static final float WIDE_HALF_WIDTH = 72, WIDE_HALF_HEIGHT = 32;
    static final float[] BAR_RESET = {358, 458}, BAR_MINUS = {468, 538}, BAR_DONE = {548, 732}, BAR_PLUS = {742, 812};

    static final class Pad {
        int buttons;
        int touchpad;
        /** -1 while the stick has no finger, so a physical stick keeps its axis. */
        int lx = -1, ly = -1, rx = -1, ry = -1;
        int l2, r2;
    }

    private static final class Finger {
        String control;
        float x, y, anchorX, anchorY;
    }

    private final Map<Integer, Finger> fingers = new LinkedHashMap<>();
    private final Set<String> pressed = new LinkedHashSet<>();
    private final TouchSettings settings;
    private float unit = 1, originX, originY, width = 1280, height = 720;
    private boolean controls = true;
    private boolean menuButton = true;
    private boolean editing;
    private int editPointer = -1;
    private String dragged, selected;

    TouchLayout(TouchSettings settings) {
        this.settings = settings;
    }

    /** The view in pixels and what the display cutout takes from each side. */
    void viewport(int viewWidth, int viewHeight, int left, int top, int right, int bottom) {
        float w = Math.max(1, viewWidth - left - right), h = Math.max(1, viewHeight - top - bottom);
        unit = Math.max(1e-3f, Math.min(w / 1280f, h / 720f)) * settings.scale;
        originX = left;
        originY = top;
        width = w / unit;
        height = h / unit;
    }

    float unit() { return unit; }
    float originX() { return originX; }
    float originY() { return originY; }
    float width() { return width; }
    float height() { return height; }
    float toLayoutX(float px) { return (px - originX) / unit; }
    float toLayoutY(float py) { return (py - originY) / unit; }

    private static int index(String name) {
        for (int i = 0; i < NAMES.length; i++) if (NAMES[i].equals(name)) return i;
        throw new IllegalArgumentException(name);
    }

    /* Left, middle and right groups follow their screen edge; the rows below the shoulders follow the bottom. */
    private float shiftX(String name) {
        float x = DEFAULT[index(name)][0], extra = width - 1280;
        return x < 480 ? 0 : x > 800 ? extra : extra / 2;
    }

    private float shiftY(String name) {
        return DEFAULT[index(name)][1] < 240 ? 0 : height - 720;
    }

    float x(String name) {
        return clamp(settings.x(name, DEFAULT[index(name)][0]) + shiftX(name), 36, width - 36);
    }

    float y(String name) {
        return clamp(settings.y(name, DEFAULT[index(name)][1]) + shiftY(name), 36, height - 36);
    }

    float size(String name) { return settings.size(name); }

    float dpadSize() { return (size("up") + size("left") + size("right") + size("down")) / 4f; }
    float dpadX() { return (x("up") + x("left") + x("right") + x("down")) / 4f; }
    float dpadY() { return (y("up") + y("left") + y("right") + y("down")) / 4f; }

    static boolean stick(String name) { return name.equals("leftstick") || name.equals("rightstick"); }

    static boolean wide(String name) { return name.equals("start") || name.equals("padmenu"); }

    static boolean rectangle(String name) {
        return name.equals("l1") || name.equals("l2") || name.equals("r1") || name.equals("r2") || wide(name);
    }

    private static float clamp(float v, float low, float high) {
        return Math.max(low, Math.min(Math.max(low, high), v));
    }

    private static float distance(float x, float y, float cx, float cy) {
        return (float) Math.hypot(x - cx, y - cy);
    }

    /** The control at a layout point, or null. */
    String hit(float x, float y) {
        float cx = dpadX(), cy = dpadY(), k = dpadSize();
        if (!editing && distance(x, y, cx, cy) < 112 * k
                && distance(x("up"), y("up"), cx, cy) < 115 * k && distance(x("left"), y("left"), cx, cy) < 115 * k
                && distance(x("right"), y("right"), cx, cy) < 115 * k && distance(x("down"), y("down"), cx, cy) < 115 * k) {
            return DPAD;
        }
        String winner = null;
        float best = Float.MAX_VALUE;
        for (String name : NAMES) {
            float px = x(name), py = y(name), s = size(name);
            boolean inside = rectangle(name)
                    ? Math.abs(x - px) < (wide(name) ? WIDE_HALF_WIDTH + 10 : 62) * s
                            && Math.abs(y - py) < (wide(name) ? WIDE_HALF_HEIGHT + 8 : 38) * s
                    : distance(x, y, px, py) < (stick(name) ? 70 : name.equals("l3") || name.equals("r3") ? 39 : 48) * s;
            if (inside && distance(x, y, px, py) < best) {
                best = distance(x, y, px, py);
                winner = name;
            }
        }
        return winner;
    }

    float menuX() { return MENU_X + (width - 1280) / 2; }

    boolean controlsShown() { return controls; }

    void showControls(boolean shown) {
        if (controls == shown) return;
        controls = shown;
        release();
    }

    boolean menuButtonShown() { return menuButton; }

    /** A hidden menu button has no touch area: a finger over it belongs to the control or the game's surface below. */
    void showMenuButton(boolean shown) {
        if (menuButton == shown) return;
        menuButton = shown;
        release();
    }

    /**
     * A finger lands (view pixels). Returns what it owns until it lifts: a control, the menu button, or the game's touch
     * surface when it misses every control.
     */
    String down(int pointer, float px, float py) {
        float x = toLayoutX(px), y = toLayoutY(py);
        Finger f = new Finger();
        f.x = f.anchorX = x;
        f.y = f.anchorY = y;
        if (menuButton && distance(x, y, menuX(), MENU_Y) < MENU_RADIUS + 10) {
            f.control = MENU;
        } else {
            f.control = controls ? hit(x, y) : null;
            if (f.control != null && stick(f.control)) {
                f.anchorX = x(f.control);
                f.anchorY = y(f.control);
            } else if (f.control == null && controls && settings.floatingStick && x < width / 2 && !owned("leftstick")) {
                f.control = "leftstick";
            }
        }
        if (f.control == null) f.control = SURFACE;
        fingers.put(pointer, f);
        return f.control;
    }

    void move(int pointer, float px, float py) {
        Finger f = fingers.get(pointer);
        if (f == null) return;
        f.x = toLayoutX(px);
        f.y = toLayoutY(py);
    }

    /** The finger lifts; what it owned, or null for a finger that was not followed. */
    String up(int pointer) {
        Finger f = fingers.remove(pointer);
        return f == null ? null : f.control;
    }

    String owner(int pointer) {
        Finger f = fingers.get(pointer);
        return f == null ? null : f.control;
    }

    private boolean owned(String control) {
        for (Finger f : fingers.values()) if (f.control.equals(control)) return true;
        return false;
    }

    /** True when a finger was still held. */
    boolean release() {
        boolean held = !fingers.isEmpty();
        fingers.clear();
        return held;
    }

    /** -1..1 as the pad's byte. */
    static int axis(float v) { return Math.max(0, Math.min(255, Math.round((v + 1f) * 127.5f))); }

    private static float unitRange(float v) { return Math.max(-1f, Math.min(1f, v)); }

    /**
     * The right stick moves the game's hand pointer, whose speed follows the deflection. The deflection is radial
     * (diagonals never exceed the circle), ignores a small jitter around the centre and grows linearly to the stick
     * edge; the sensitivity is the share of the game's full pointer speed the edge reaches, so it limits the fastest
     * movement and not only how the response curves.
     */
    static float[] cursorStick(float dx, float dy, int sensitivity) {
        float distance = (float) Math.hypot(dx, dy);
        if (!(distance > CURSOR_JITTER)) return new float[] {0f, 0f};
        float travel = Math.min(1f, (distance - CURSOR_JITTER) / (1f - CURSOR_JITTER));
        float deflection = travel * TouchSettings.cursorSensitivity(sensitivity) / 100f;
        return new float[] {dx / distance * deflection, dy / distance * deflection};
    }

    /** The pad state of every finger held now; also records which controls to draw pressed. */
    Pad pad() {
        Pad pad = new Pad();
        pressed.clear();
        for (Finger f : fingers.values()) {
            String control = f.control;
            switch (control) {
                case SURFACE:
                case MENU:
                    break;
                case DPAD: {
                    float cx = dpadX(), cy = dpadY(), t = DPAD_DEAD * dpadSize();
                    if (f.x < cx - t) pressed.add("left");
                    if (f.x > cx + t) pressed.add("right");
                    if (f.y < cy - t) pressed.add("up");
                    if (f.y > cy + t) pressed.add("down");
                    break;
                }
                case "leftstick": {
                    float range = STICK_RANGE * size(control);
                    pad.lx = axis(unitRange((f.x - f.anchorX) / range));
                    pad.ly = axis(unitRange((f.y - f.anchorY) / range));
                    break;
                }
                case "rightstick": {
                    float range = STICK_RANGE * size(control);
                    float[] v = cursorStick((f.x - f.anchorX) / range, (f.y - f.anchorY) / range,
                            settings.cursorSensitivity);
                    pad.rx = axis(v[0]);
                    pad.ry = axis(v[1]);
                    break;
                }
                default:
                    pressed.add(control);
            }
        }
        for (String name : pressed) {
            pad.buttons |= bit(name);
            if (name.equals("l2")) pad.l2 = 255;
            if (name.equals("r2")) pad.r2 = 255;
            /* MENU is the desktop's Back / gamepad Select: the touchpad button, a left-side click. */
            if (name.equals("padmenu")) pad.touchpad = TOUCHPAD_LEFT;
        }
        return pad;
    }

    boolean isPressed(String name) { return pressed.contains(name); }

    private static int bit(String name) {
        switch (name) {
            case "l1": return L1;
            case "l2": return L2;
            case "l3": return L3;
            case "r1": return R1;
            case "r2": return R2;
            case "r3": return R3;
            case "start": return OPTIONS;
            case "up": return UP;
            case "down": return DOWN;
            case "left": return LEFT;
            case "right": return RIGHT;
            case "triangle": return TRIANGLE;
            case "circle": return CIRCLE;
            case "cross": return CROSS;
            case "square": return SQUARE;
            default: return 0;
        }
    }

    /** The finger's current position, for drawing a stick's knob; null when no finger holds the control. */
    float[] stickFinger(String name) {
        for (Finger f : fingers.values()) {
            if (f.control.equals(name)) return new float[] {f.anchorX, f.anchorY, f.x, f.y};
        }
        return null;
    }

    enum EditAction { NONE, DONE, CONFIRM_RESET }

    boolean editing() { return editing; }
    String dragged() { return dragged; }
    String selected() { return selected; }

    void edit() {
        release();
        editing = true;
        editPointer = -1;
        dragged = selected = null;
    }

    void finishEdit() {
        editing = false;
        editPointer = -1;
        dragged = selected = null;
    }

    float barShift() { return (width - 1280) / 2; }

    private boolean inBar(float[] box, float x, float y) {
        return x - barShift() > box[0] && x - barShift() < box[1] && y < BAR_BOTTOM + 10;
    }

    EditAction editDown(int pointer, float px, float py) {
        float x = toLayoutX(px), y = toLayoutY(py);
        if (inBar(BAR_DONE, x, y)) {
            finishEdit();
            return EditAction.DONE;
        }
        if (inBar(BAR_RESET, x, y)) return EditAction.CONFIRM_RESET;
        if (inBar(BAR_MINUS, x, y) || inBar(BAR_PLUS, x, y)) {
            if (selected != null) resize(selected, inBar(BAR_PLUS, x, y) ? SIZE_STEP : 1f / SIZE_STEP);
            return EditAction.NONE;
        }
        dragged = hit(x, y);
        editPointer = dragged == null ? -1 : pointer;
        if (dragged != null) selected = dragged;
        return EditAction.NONE;
    }

    void editMove(int pointer, float px, float py) {
        if (pointer != editPointer || dragged == null) return;
        float x = clamp(toLayoutX(px), 36, width - 36), y = clamp(toLayoutY(py), 36, height - 36);
        settings.position(dragged, x - shiftX(dragged), y - shiftY(dragged));
    }

    /** True when a drag ended and the settings need saving. */
    boolean editUp(int pointer) {
        if (pointer != editPointer || dragged == null) return false;
        editPointer = -1;
        dragged = null;
        return true;
    }

    void editCancel() {
        editPointer = -1;
        dragged = null;
    }

    void resize(String name, float factor) {
        settings.size(name, Math.max(MIN_SIZE, Math.min(MAX_SIZE, size(name) * factor)));
    }

    void resetLayout() {
        settings.resetLayout();
        selected = null;
        release();
    }
}
