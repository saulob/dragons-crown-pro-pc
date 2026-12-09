// SPDX-License-Identifier: GPL-2.0-or-later
// Headless tests of the on-screen controller (TouchLayout, TouchSettings); the size and editor cases follow
// tests/test_touch_overlay_size.py of https://github.com/eladharels/uncharted_android.
// Run by AndroidDiagnosticsTests.
package io.github.dragonscrownpropc;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

final class TouchControlsTests {
    private TouchControlsTests() {}

    private static void check(boolean ok, String what) {
        AndroidDiagnosticsTests.check(ok, "touch: " + what);
    }

    private static boolean near(float a, float b) {
        return Math.abs(a - b) < 0.5f;
    }

    private static TouchLayout reference(TouchSettings settings) {
        TouchLayout layout = new TouchLayout(settings);
        layout.viewport(1280, 720, 0, 0, 0, 0);
        return layout;
    }

    static void run(File dir) throws IOException {
        if (!dir.mkdirs()) throw new IOException("cannot create " + dir);
        multitouch(new File(dir, "none"));
        dpadAndButtons(new File(dir, "none"));
        surfaceAndFloatingStick(new File(dir, "none"));
        editing(new File(dir, "edit/controls.properties"));
        persistence(dir);
        screens(new File(dir, "none"));
        cursorStick(new File(dir, "none"));
        cursorSettings(dir);
    }

    private static void multitouch(File file) {
        TouchLayout layout = reference(TouchSettings.load(file));
        check("leftstick".equals(layout.down(1, 320, 612)), "a finger on the left stick owns it");
        TouchLayout.Pad pad = layout.pad();
        check(pad.lx == 128 && pad.ly == 128 && pad.rx == -1 && pad.ry == -1, "a centred stick is 128, an untouched one inactive");
        layout.move(1, 376, 612);
        check("cross".equals(layout.down(2, 1120, 545)), "a second finger takes a button");
        pad = layout.pad();
        check(pad.lx == 255 && pad.ly == 128 && pad.buttons == TouchLayout.CROSS, "movement and attack at the same time");
        layout.move(1, 292, 612);
        check(layout.pad().lx == 64, "half a deflection is half the axis");
        layout.move(1, 0, 2000);
        pad = layout.pad();
        check(pad.lx == 0 && pad.ly == 255, "deflection is clamped to the axis range");
        check("cross".equals(layout.up(2)), "lifting reports what the finger owned");
        pad = layout.pad();
        check(pad.buttons == 0 && pad.lx == 0, "one finger lifting leaves the other held");
        layout.down(3, 960, 612);
        layout.move(3, 960, 556);
        pad = layout.pad();
        check(pad.rx == 128 && pad.ry == 0 && pad.lx == 0, "both sticks work together");
        layout.release();
        pad = layout.pad();
        check(pad.buttons == 0 && pad.lx == -1 && pad.rx == -1 && pad.l2 == 0 && pad.touchpad == 0 && layout.owner(1) == null,
                "cancelling releases every finger");
        layout.move(1, 376, 612);
        check(layout.pad().lx == -1 && layout.up(1) == null, "a cancelled finger stays released");
        check(TouchLayout.axis(-1) == 0 && TouchLayout.axis(0) == 128 && TouchLayout.axis(1) == 255, "axis bytes");
    }

    private static void dpadAndButtons(File file) {
        TouchLayout layout = reference(TouchSettings.load(file));
        check(TouchLayout.DPAD.equals(layout.down(1, 190, 435)), "the D-pad is one hit area");
        check(layout.pad().buttons == (TouchLayout.UP | TouchLayout.RIGHT), "diagonal D-pad presses both directions");
        layout.move(1, 100, 465);
        check(layout.pad().buttons == TouchLayout.LEFT, "sliding changes the direction");
        layout.move(1, 160, 465);
        check(layout.pad().buttons == 0, "the D-pad centre is neutral");
        layout.release();
        layout.down(1, 87, 105);
        layout.down(2, 1193, 105);
        TouchLayout.Pad pad = layout.pad();
        check(pad.buttons == (TouchLayout.L2 | TouchLayout.R2) && pad.l2 == 255 && pad.r2 == 255, "triggers report full travel");
        layout.release();
        layout.down(1, 507, 105);
        check(layout.pad().touchpad == TouchLayout.TOUCHPAD_LEFT, "SHARE is a left-side touchpad click");
        layout.release();
        layout.down(1, 640, 105);
        check(layout.pad().touchpad == TouchLayout.TOUCHPAD_RIGHT, "TOUCH is a right-side touchpad click");
        layout.release();
        float[][] at = {{213, 105}, {1067, 105}, {773, 105}, {420, 614}, {860, 614}, {1120, 405}, {1190, 475}, {1050, 475}};
        int[] bits = {TouchLayout.L1, TouchLayout.R1, TouchLayout.OPTIONS, TouchLayout.L3, TouchLayout.R3,
                TouchLayout.TRIANGLE, TouchLayout.CIRCLE, TouchLayout.SQUARE};
        for (int i = 0; i < at.length; i++) {
            layout.down(1, at[i][0], at[i][1]);
            check(layout.pad().buttons == bits[i], "default button " + i);
            layout.up(1);
        }
    }

    private static void surfaceAndFloatingStick(File file) {
        TouchSettings settings = TouchSettings.load(file);
        TouchLayout layout = reference(settings);
        check(TouchLayout.SURFACE.equals(layout.down(1, 640, 360)), "a miss goes to the game's touch surface");
        TouchLayout.Pad pad = layout.pad();
        check(pad.buttons == 0 && pad.lx == -1 && pad.touchpad == 0, "the surface presses nothing on the controller");
        layout.release();
        check(TouchLayout.MENU.equals(layout.down(1, 640, 36)), "the menu button");
        layout.release();
        layout.showControls(false);
        check(TouchLayout.SURFACE.equals(layout.down(1, 1120, 545)), "hidden controls take no finger");
        check(TouchLayout.MENU.equals(layout.down(2, 640, 36)), "the menu stays reachable while hidden");
        layout.showControls(true);
        check(layout.owner(1) == null, "showing or hiding releases the fingers");

        settings.floatingStick = true;
        check("leftstick".equals(layout.down(1, 450, 300)), "a floating stick appears on the left half");
        check(layout.pad().lx == 128, "it is centred where the finger landed");
        layout.move(1, 506, 300);
        check(layout.pad().lx == 255, "and deflects from there");
        check(TouchLayout.SURFACE.equals(layout.down(2, 450, 220)), "only one finger floats the stick");
        check(TouchLayout.SURFACE.equals(layout.down(3, 840, 300)), "the right half stays the touch surface");
    }

    private static void editing(File file) throws IOException {
        TouchSettings settings = TouchSettings.load(file);
        TouchLayout layout = reference(settings);
        layout.down(1, 1120, 545);
        layout.edit();
        check(layout.editing() && layout.pad().buttons == 0, "entering the editor releases input");
        layout.editDown(1, 777, 30);
        check(layout.selected() == null && layout.size("cross") == 1f, "resize without a selection does nothing");
        check(layout.editDown(1, 1120, 545) == TouchLayout.EditAction.NONE && "cross".equals(layout.selected()),
                "a tap selects a control");
        layout.editMove(2, 900, 500);
        check(near(layout.x("cross"), 1120), "another finger does not drag it");
        layout.editMove(1, 640, 400);
        check(layout.editUp(1), "a finished drag asks to be saved");
        check(near(layout.x("cross"), 640) && near(layout.y("cross"), 400), "the control moved");
        layout.editDown(1, 777, 30);
        check(near(layout.size("cross") * 100, 110), "+ grows the selection by one step");
        layout.editDown(1, 500, 30);
        check(near(layout.size("cross") * 100, 100), "- shrinks it back");
        for (int i = 0; i < 20; i++) layout.editDown(1, 777, 30);
        check(layout.size("cross") == TouchLayout.MAX_SIZE, "size is clamped above");
        for (int i = 0; i < 20; i++) layout.editDown(1, 500, 30);
        check(layout.size("cross") == TouchLayout.MIN_SIZE, "size is clamped below");
        check("cross".equals(layout.hit(640 + 48 * 0.6f - 2, 400)) && layout.hit(640 + 48 * 0.6f + 2, 400) == null,
                "the hit area follows the size");
        layout.editDown(1, 630, 400);
        layout.editMove(1, -500, 5000);
        layout.editUp(1);
        check(near(layout.x("cross"), 36) && near(layout.y("cross"), 684), "a control cannot leave the screen");
        check(layout.editDown(1, 400, 30) == TouchLayout.EditAction.CONFIRM_RESET, "RESET asks first");
        check(layout.editDown(1, 640, 30) == TouchLayout.EditAction.DONE && !layout.editing(), "DONE leaves the editor");
        settings.save();
        TouchLayout reloaded = reference(TouchSettings.load(file));
        check(near(reloaded.x("cross"), 36) && reloaded.size("cross") == TouchLayout.MIN_SIZE, "the layout persists");
        reloaded.resetLayout();
        check(near(reloaded.x("cross"), 1120) && near(reloaded.y("cross"), 545) && reloaded.size("cross") == 1f,
                "reset restores places and sizes");
    }

    private static void persistence(File dir) throws IOException {
        File file = new File(dir, "settings/controls.properties");
        TouchSettings s = TouchSettings.load(file);
        check(s.mode == TouchSettings.AUTO && s.opacity == 1f && s.scale == 1f && !s.floatingStick, "defaults");
        check(s.controlsVisible(false) && !s.controlsVisible(true), "Auto shows the controls without a gamepad");
        s.mode = TouchSettings.ON;
        check(s.controlsVisible(true), "On always shows them");
        s.mode = TouchSettings.OFF;
        check(!s.controlsVisible(false), "Off never does");
        s.opacity = 0.5f;
        s.scale = 1.2f;
        s.floatingStick = true;
        s.position("l1", 10, 20);
        s.save();
        s.save();
        s = TouchSettings.load(file);
        check(s.mode == TouchSettings.OFF && s.opacity == 0.5f && s.scale == 1.2f && s.floatingStick
                && s.x("l1", 0) == 10 && s.y("l1", 0) == 20, "settings persist");
        s.resetLayout();
        check(s.x("l1", 213) == 213 && s.mode == TouchSettings.OFF && s.opacity == 0.5f,
                "reset clears only the layout");
        Files.write(file.toPath(), ("mode=sideways\nopacity=9\nscale=NaN\nlayout.s.cross=50\nlayout.x.cross=abc\n")
                .getBytes(StandardCharsets.UTF_8));
        s = TouchSettings.load(file);
        check(s.mode == TouchSettings.AUTO && s.opacity == 1f && s.scale == 1f && s.size("cross") == TouchLayout.MAX_SIZE
                && s.x("cross", 7) == 7, "bad values fall back or are clamped");
    }

    /** The right stick drives the game's pointer: radial, curved by the sensitivity, the edge still full deflection. */
    private static void cursorStick(File file) {
        TouchSettings settings = TouchSettings.load(file);
        TouchLayout layout = reference(settings);
        check(settings.cursorSensitivity == TouchSettings.DEFAULT_CURSOR_SENSITIVITY, "cursor sensitivity default");
        layout.down(1, 960, 612);
        layout.move(1, 960, 584);
        TouchLayout.Pad pad = layout.pad();
        check(pad.rx == 128 && pad.ry == 96, "at the default, half a deflection is a quarter of the pointer speed");
        layout.move(1, 960, 556);
        check(layout.pad().ry == 0, "the stick edge is still full deflection");
        layout.move(1, 960, 400);
        check(layout.pad().ry == 0 && layout.pad().rx == 128, "beyond the edge stays full deflection");
        layout.move(1, 1016, 668);
        pad = layout.pad();
        check(pad.rx == 218 && pad.ry == 218, "a diagonal stays on the circle instead of both axes at full");
        layout.move(1, 960.5f, 612);
        check(layout.pad().rx == 128, "a tiny movement stays in the game's dead zone");
        settings.cursorSensitivity = 100;
        layout.move(1, 960, 584);
        check(layout.pad().ry == 64, "100% is linear, as before");
        settings.cursorSensitivity = 200;
        check(layout.pad().ry == 37, "200% is faster near the centre");
        settings.cursorSensitivity = 25;
        layout.move(1, 960, 556);
        check(layout.pad().ry == 0, "the lowest sensitivity still reaches full deflection");
        layout.down(2, 320, 612);
        layout.move(2, 348, 612);
        check(layout.pad().lx == 191, "the left stick stays linear whatever the cursor sensitivity");
        float[] centre = TouchLayout.cursorStick(0f, 0f, 50);
        check(centre[0] == 0f && centre[1] == 0f, "a centred stick is neutral");
        float[] nan = TouchLayout.cursorStick(Float.NaN, 0f, 50);
        check(nan[0] == 0f && nan[1] == 0f, "an invalid position is neutral");
    }

    private static void cursorSettings(File dir) throws IOException {
        File file = new File(dir, "cursor/controls.properties");
        TouchSettings s = TouchSettings.load(file);
        check(s.directTouch && s.pointerLiftDp == TouchSettings.DEFAULT_POINTER_LIFT_DP, "Direct Touch is on by default");
        check(near(s.pointerLiftPx(2.75f), 66) && near(s.pointerLiftPx(1f), 24), "the pointer lift follows the density");
        s.cursorSensitivity = 75;
        s.directTouch = false;
        s.pointerLiftDp = 40;
        s.save();
        s = TouchSettings.load(file);
        check(s.cursorSensitivity == 75 && !s.directTouch && s.pointerLiftDp == 40, "cursor settings persist");
        check(s.pointerLiftPx(3f) == 0f, "PS4 Touchpad has no lift");
        Files.write(file.toPath(), "cursor_sensitivity=13\npointer_lift_dp=500\ndirect_touch=maybe\n"
                .getBytes(StandardCharsets.UTF_8));
        s = TouchSettings.load(file);
        check(s.cursorSensitivity == TouchSettings.MIN_CURSOR_SENSITIVITY && s.pointerLiftDp == TouchSettings.MAX_POINTER_LIFT_DP
                && s.directTouch, "out-of-range cursor settings are clamped; only false turns Direct Touch off");
        check(TouchSettings.cursorSensitivity(47) == 45 && TouchSettings.cursorSensitivity(999) == 200,
                "the sensitivity moves in steps of 5 within 25..200");
    }

    private static void screens(File file) {
        TouchSettings settings = TouchSettings.load(file);
        TouchLayout layout = new TouchLayout(settings);
        layout.viewport(2400, 1080, 0, 0, 0, 0);
        check(near(layout.x("leftstick"), 320) && near(layout.width() - layout.x("cross"), 160)
                && near(layout.x("touchpad"), layout.width() / 2), "20:9 keeps each group at its edge");
        layout.viewport(2400, 1080, 100, 0, 0, 0);
        check("leftstick".equals(layout.down(1, 100 + 320 * layout.unit(), 612 * layout.unit())),
                "a display cutout shifts the controls clear of it");
        layout.release();
        layout.viewport(2048, 1536, 0, 0, 0, 0);
        check(near(layout.height() - layout.y("cross"), 175) && near(layout.y("l1"), 105),
                "4:3 keeps the face buttons at the bottom and the shoulders at the top");
        int[][] sizes = {{1280, 720}, {1600, 720}, {2340, 1080}, {2400, 1080}, {1920, 1200}, {2000, 1200}, {2048, 1536}};
        float[] scales = {TouchSettings.MIN_SCALE, 1f, TouchSettings.MAX_SCALE};
        for (int[] size : sizes) {
            for (float scale : scales) {
                settings.scale = scale;
                layout.viewport(size[0], size[1], 0, 0, 0, 0);
                String where = size[0] + "x" + size[1] + " at " + scale;
                for (String name : TouchLayout.NAMES) {
                    float x = layout.x(name), y = layout.y(name);
                    boolean arrow = name.equals("up") || name.equals("down") || name.equals("left") || name.equals("right");
                    String hit = layout.hit(x, y);
                    check((arrow ? TouchLayout.DPAD : name).equals(hit), name + " is reachable on " + where + ", hit " + hit);
                    check(x > 0 && x < layout.width() && y > 0 && y < layout.height(), name + " is on screen on " + where);
                }
                check(TouchLayout.MENU.equals(layout.down(1, layout.menuX() * layout.unit(),
                        TouchLayout.MENU_Y * layout.unit())), "the menu is reachable on " + where);
                layout.release();
            }
        }
    }
}
