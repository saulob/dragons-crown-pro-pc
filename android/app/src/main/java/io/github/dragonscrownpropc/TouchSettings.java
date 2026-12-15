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
    static final float MIN_OPACITY = 0.2f, MAX_OPACITY = 1f, MIN_SCALE = 0.7f, MAX_SCALE = 1.3f;
    static final float DEFAULT_OPACITY = 0.6f;
    /** Percent of the game's full pointer speed the right stick reaches at its edge. */
    static final int MIN_CURSOR_SENSITIVITY = 10, MAX_CURSOR_SENSITIVITY = 100, CURSOR_SENSITIVITY_STEP = 5,
            DEFAULT_CURSOR_SENSITIVITY = 30;
    /**
     * Layout 2: START and MENU replace SHARE, TOUCH and OPTIONS; cursor sensitivity 30% is the default. Version 3: the
     * default opacity is 60%, and an opacity the player picks is marked as chosen, so no later default replaces it.
     */
    private static final int DEFAULTS_VERSION = 3;
    private static final float VERSION_1_DEFAULT_OPACITY = 1f;
    private static final float VERSION_2_DEFAULT_OPACITY = 0.8f;
    private static final int OLD_DEFAULT_CURSOR_SENSITIVITY = 50;
    private static final String OPACITY_CHOSEN = "opacity_chosen";
    private static final String[] OBSOLETE_CONTROLS = {"share", "touchpad", "options"};
    /** How far above the finger the pointer sits in Direct Touch, in density-independent pixels. */
    static final int MIN_POINTER_LIFT_DP = 0, MAX_POINTER_LIFT_DP = 64, DEFAULT_POINTER_LIFT_DP = 24;
    private static final String LAYOUT = "layout.";

    boolean onScreenController = true;
    /** The menu button at the top of the screen; Android Back and the launcher open and restore the menu without it. */
    boolean settingsButton = true;
    /** The file still holds the removed Auto choice; saving rewrites it. */
    boolean upgradedFromAuto;
    float opacity = DEFAULT_OPACITY;
    /** True once the player set the opacity; a new default never replaces it. */
    boolean opacityChosen;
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
        String mode = s.values.getProperty("mode");
        s.onScreenController = !"off".equals(mode);
        s.upgradedFromAuto = "auto".equals(mode);
        s.settingsButton = !"off".equals(s.values.getProperty("settings_button"));
        s.opacity = range(s.number("opacity", DEFAULT_OPACITY), MIN_OPACITY, MAX_OPACITY);
        s.opacityChosen = "true".equals(s.values.getProperty(OPACITY_CHOSEN));
        s.scale = range(s.number("scale", 1f), MIN_SCALE, MAX_SCALE);
        s.floatingStick = "true".equals(s.values.getProperty("floating_stick"));
        s.cursorSensitivity = cursorSensitivity(Math.round(s.number("cursor_sensitivity", DEFAULT_CURSOR_SENSITIVITY)));
        s.directTouch = !"false".equals(s.values.getProperty("direct_touch"));
        s.migrate();
        s.pointerLiftDp = Math.round(range(s.number("pointer_lift_dp", DEFAULT_POINTER_LIFT_DP), MIN_POINTER_LIFT_DP,
                MAX_POINTER_LIFT_DP));
        return s;
    }

    /**
     * Versions 1 and 2 saved their defaults as if chosen: the default of the version that wrote the file becomes the
     * current one, once. Any other value, such as 80% saved by version 1, was the player's choice and stays.
     */
    private void migrate() {
        int version = Math.round(number("defaults_version", 0f));
        if (version >= DEFAULTS_VERSION) return;
        float oldDefault = version < 2 ? VERSION_1_DEFAULT_OPACITY : VERSION_2_DEFAULT_OPACITY;
        if (!opacityChosen && values.getProperty("opacity") != null) {
            if (opacity == oldDefault) opacity = DEFAULT_OPACITY;
            else opacityChosen = true;
        }
        if (version < 2) {
            if (cursorSensitivity == OLD_DEFAULT_CURSOR_SENSITIVITY) cursorSensitivity = DEFAULT_CURSOR_SENSITIVITY;
            for (String name : OBSOLETE_CONTROLS) {
                for (String kind : new String[] {"x.", "y.", "s."}) values.remove(LAYOUT + kind + name);
            }
        }
        values.setProperty("defaults_version", Integer.toString(DEFAULTS_VERSION));
    }

    /** The Opacity slider: the player's own value, kept across later default changes. */
    void chooseOpacity(float value) {
        opacity = range(value, MIN_OPACITY, MAX_OPACITY);
        opacityChosen = true;
    }

    void save() throws IOException {
        values.setProperty("mode", onScreenController ? "on" : "off");
        values.setProperty("settings_button", settingsButton ? "on" : "off");
        values.setProperty("opacity", Float.toString(opacity));
        if (opacityChosen) values.setProperty(OPACITY_CHOSEN, "true");
        else values.remove(OPACITY_CHOSEN);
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

    /** In range and on the step. */
    static int cursorSensitivity(int percent) {
        int stepped = Math.round(percent / (float) CURSOR_SENSITIVITY_STEP) * CURSOR_SENSITIVITY_STEP;
        return Math.max(MIN_CURSOR_SENSITIVITY, Math.min(MAX_CURSOR_SENSITIVITY, stepped));
    }

    /** The pointer's lift above the finger in pixels; none outside Direct Touch. */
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

    /** The default places and sizes, and the default opacity. */
    void resetLayout() {
        opacity = DEFAULT_OPACITY;
        opacityChosen = false;
        values.stringPropertyNames().stream().filter(k -> k.startsWith(LAYOUT)).forEach(values::remove);
    }
}
