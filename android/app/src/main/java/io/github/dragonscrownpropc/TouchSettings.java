// SPDX-License-Identifier: GPL-2.0-or-later
// The per-control layout keys and their reset-by-prefix follow GamePrefs.kt of
// https://github.com/eladharels/uncharted_android (GPL-2.0-or-later), revision d77e6c190489373b8c0b566f03c8060cd701a67a.
package io.github.dragonscrownpropc;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Properties;

/** Touch control settings and layout, one properties file in app-private storage. */
final class TouchSettings {
    static final int AUTO = 0, ON = 1, OFF = 2;
    static final float MIN_OPACITY = 0.2f, MAX_OPACITY = 1f, MIN_SCALE = 0.7f, MAX_SCALE = 1.3f;
    /** Percent, as the desktop's mouse_pointer_sensitivity range. */
    static final int MIN_CURSOR_SENSITIVITY = 25, MAX_CURSOR_SENSITIVITY = 200, CURSOR_SENSITIVITY_STEP = 5,
            DEFAULT_CURSOR_SENSITIVITY = 50;
    /** How far above the finger the pointer sits in PS Vita Direct Touch, in density-independent pixels. */
    static final int MIN_POINTER_LIFT_DP = 0, MAX_POINTER_LIFT_DP = 64, DEFAULT_POINTER_LIFT_DP = 24;
    private static final String LAYOUT = "layout.";

    int mode = AUTO;
    float opacity = 1f;
    float scale = 1f;
    boolean floatingStick;
    int cursorSensitivity = DEFAULT_CURSOR_SENSITIVITY;
    boolean directTouch = true;
    int pointerLiftDp = DEFAULT_POINTER_LIFT_DP;
    private final Properties values = new Properties();
    private final File file;

    private TouchSettings(File file) {
        this.file = file;
    }

    /** Defaults for whatever the file does not hold or holds out of range; a missing or unreadable file is all defaults. */
    static TouchSettings load(File file) {
        TouchSettings s = new TouchSettings(file);
        try (InputStream in = new FileInputStream(file)) {
            s.values.load(in);
        } catch (IOException | IllegalArgumentException e) {
            s.values.clear();
        }
        String mode = s.values.getProperty("mode", "auto");
        s.mode = mode.equals("on") ? ON : mode.equals("off") ? OFF : AUTO;
        s.opacity = range(s.number("opacity", 1f), MIN_OPACITY, MAX_OPACITY);
        s.scale = range(s.number("scale", 1f), MIN_SCALE, MAX_SCALE);
        s.floatingStick = "true".equals(s.values.getProperty("floating_stick"));
        s.cursorSensitivity = cursorSensitivity(Math.round(s.number("cursor_sensitivity", DEFAULT_CURSOR_SENSITIVITY)));
        s.directTouch = !"false".equals(s.values.getProperty("direct_touch"));
        s.pointerLiftDp = Math.round(range(s.number("pointer_lift_dp", DEFAULT_POINTER_LIFT_DP), MIN_POINTER_LIFT_DP,
                MAX_POINTER_LIFT_DP));
        return s;
    }

    void save() throws IOException {
        values.setProperty("mode", mode == ON ? "on" : mode == OFF ? "off" : "auto");
        values.setProperty("opacity", Float.toString(opacity));
        values.setProperty("scale", Float.toString(scale));
        values.setProperty("floating_stick", Boolean.toString(floatingStick));
        values.setProperty("cursor_sensitivity", Integer.toString(cursorSensitivity(cursorSensitivity)));
        values.setProperty("direct_touch", Boolean.toString(directTouch));
        values.setProperty("pointer_lift_dp", Integer.toString(pointerLiftDp));
        File dir = file.getAbsoluteFile().getParentFile();
        if (dir != null && !dir.isDirectory() && !dir.mkdirs()) throw new IOException("cannot create " + dir);
        File temp = new File(file.getPath() + ".tmp");
        try (OutputStream out = new FileOutputStream(temp)) {
            values.store(out, null);
        }
        if (!temp.renameTo(file) && !(file.delete() && temp.renameTo(file))) {
            throw new IOException("cannot write " + file.getName());
        }
    }

    /** Auto shows the controls while no physical gamepad is connected. */
    boolean controlsVisible(boolean gamepadConnected) {
        return mode == ON || (mode == AUTO && !gamepadConnected);
    }

    /** In range and on the step. */
    static int cursorSensitivity(int percent) {
        int stepped = Math.round(percent / (float) CURSOR_SENSITIVITY_STEP) * CURSOR_SENSITIVITY_STEP;
        return Math.max(MIN_CURSOR_SENSITIVITY, Math.min(MAX_CURSOR_SENSITIVITY, stepped));
    }

    /** The pointer's lift above the finger in pixels; none outside PS Vita Direct Touch. */
    float pointerLiftPx(float density) {
        return directTouch ? pointerLiftDp * Math.max(0f, density) : 0f;
    }

    static float range(float v, float low, float high) {
        return v >= low ? Math.min(v, high) : low;
    }

    private float number(String key, float fallback) {
        String text = values.getProperty(key);
        if (text == null) return fallback;
        try {
            float v = Float.parseFloat(text);
            return Float.isNaN(v) || Float.isInfinite(v) ? fallback : v;
        } catch (NumberFormatException e) {
            return fallback;
        }
    }

    float x(String name, float fallback) { return number(LAYOUT + "x." + name, fallback); }
    float y(String name, float fallback) { return number(LAYOUT + "y." + name, fallback); }

    void position(String name, float x, float y) {
        values.setProperty(LAYOUT + "x." + name, Float.toString(x));
        values.setProperty(LAYOUT + "y." + name, Float.toString(y));
    }

    float size(String name) {
        return range(number(LAYOUT + "s." + name, 1f), TouchLayout.MIN_SIZE, TouchLayout.MAX_SIZE);
    }

    void size(String name, float value) {
        values.setProperty(LAYOUT + "s." + name,
                Float.toString(range(value, TouchLayout.MIN_SIZE, TouchLayout.MAX_SIZE)));
    }

    void resetLayout() {
        values.stringPropertyNames().stream().filter(k -> k.startsWith(LAYOUT)).forEach(values::remove);
    }
}
