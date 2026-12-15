// SPDX-License-Identifier: GPL-2.0-or-later
// Adapted from TouchControllerOverlay.java of https://github.com/eladharels/uncharted_android (GPL-2.0-or-later),
// revision d77e6c190489373b8c0b566f03c8060cd701a67a.
package io.github.dragonscrownpropc;

import android.app.AlertDialog;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.view.DisplayCutout;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;

/** Translucent controls in the launcher's Controller prompts style above the game surface; transparent everywhere else. */
final class TouchControllerOverlay extends View {
    interface Host {
        void pad(TouchLayout.Pad pad);
        /** A finger on the game's touch surface; action is a {@code NativeBridge.TOUCH_*} value, x and y view fractions. */
        void surface(int action, int finger, float x, float y, long timeMs);
        void menu();
        void layoutChanged();
    }

    private final Host host;
    private final TouchSettings settings;
    private final TouchLayout layout;
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private int cutoutLeft, cutoutTop, cutoutRight, cutoutBottom;
    private static final long TAP_MS = 160;
    private Runnable onEditDone;
    private AndroidText text = AndroidText.ENGLISH;
    private ControllerPrompts prompts = ControllerPrompts.PLAYSTATION;

    TouchControllerOverlay(Context context, TouchSettings settings, Host host) {
        super(context);
        this.settings = settings;
        this.host = host;
        layout = new TouchLayout(settings);
        describe();
    }

    private void describe() {
        setContentDescription(text.t("On-screen " + prompts.family + " controller"));
    }

    /** The launcher's language, read again by the game screen as it resumes. */
    void language(AndroidText language) {
        text = language;
        describe();
        invalidate();
    }

    /** The launcher's Controller prompts, read again with the language; only what is drawn changes. */
    void prompts(ControllerPrompts style) {
        if (style == prompts) return;
        prompts = style;
        describe();
        invalidate();
    }

    private void fit() {
        layout.viewport(getWidth(), getHeight(), cutoutLeft, cutoutTop, cutoutRight, cutoutBottom);
    }

    @Override
    public WindowInsets onApplyWindowInsets(WindowInsets insets) {
        DisplayCutout cutout = insets.getDisplayCutout();
        int left = cutout == null ? 0 : cutout.getSafeInsetLeft();
        int top = cutout == null ? 0 : cutout.getSafeInsetTop();
        int right = cutout == null ? 0 : cutout.getSafeInsetRight();
        int bottom = cutout == null ? 0 : cutout.getSafeInsetBottom();
        /* System bars sliding in also arrive here; only a moved cutout may lift the fingers. */
        if (left != cutoutLeft || top != cutoutTop || right != cutoutRight || bottom != cutoutBottom) {
            cutoutLeft = left;
            cutoutTop = top;
            cutoutRight = right;
            cutoutBottom = bottom;
            release();
            fit();
            invalidate();
        }
        return super.onApplyWindowInsets(insets);
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldW, int oldH) {
        super.onSizeChanged(w, h, oldW, oldH);
        release();
        fit();
    }

    /** Applies changed settings, and whether the controls and the menu button are shown. */
    void apply(boolean controlsShown, boolean menuButtonShown) {
        release();
        fit();
        layout.showControls(controlsShown);
        layout.showMenuButton(menuButtonShown);
        invalidate();
    }

    private void publish() {
        host.pad(layout.pad());
        invalidate();
    }

    /** Lifts every finger: nothing stays pressed. */
    void release() {
        host.surface(NativeBridge.TOUCH_CANCEL_ALL, 0, 0, 0, 0);
        layout.release();
        layout.editCancel();
        publish();
    }

    void edit(Runnable done) {
        release();
        layout.edit();
        onEditDone = done;
        invalidate();
    }

    boolean editing() {
        return layout.editing();
    }

    void finishEdit() {
        layout.finishEdit();
        invalidate();
        host.layoutChanged();
        if (onEditDone != null) onEditDone.run();
        onEditDone = null;
    }

    void resetLayout() {
        release();
        layout.resetLayout();
        publish();
        host.layoutChanged();
    }

    /** One right-side touchpad click, held long enough for the game to read it. */
    void tapTouchpadRight() {
        TouchLayout.Pad pad = new TouchLayout.Pad();
        pad.touchpad = TouchLayout.TOUCHPAD_RIGHT;
        host.pad(pad);
        postDelayed(this::publish, TAP_MS);
    }

    private void confirmReset() {
        GameActivity.showImmersive(new AlertDialog.Builder(getContext()).setTitle(text.t("Reset controller layout?"))
                .setMessage(text.t("All buttons go back to their default places and sizes."))
                .setNegativeButton(text.t("Cancel"), null)
                .setPositiveButton(text.t("Reset"), (dialog, which) -> resetLayout()).create());
    }

    private boolean onEditTouch(MotionEvent event) {
        int action = event.getActionMasked(), at = event.getActionIndex(), id = event.getPointerId(at);
        if (action == MotionEvent.ACTION_CANCEL) {
            layout.editCancel();
        } else if (action == MotionEvent.ACTION_DOWN) {
            TouchLayout.EditAction result = layout.editDown(id, event.getX(at), event.getY(at));
            if (result == TouchLayout.EditAction.DONE) {
                finishEdit();
            } else if (result == TouchLayout.EditAction.CONFIRM_RESET) {
                confirmReset();
            } else {
                host.layoutChanged();
            }
        } else if (action == MotionEvent.ACTION_MOVE) {
            for (int i = 0; i < event.getPointerCount(); i++) {
                layout.editMove(event.getPointerId(i), event.getX(i), event.getY(i));
            }
        } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
            if (layout.editUp(id)) host.layoutChanged();
        }
        invalidate();
        return true;
    }

    /** In Direct Touch the pointer sits a little above the finger, so the finger does not hide it. */
    private void surface(int action, int id, float px, float py, long time) {
        // The port's own menus take the finger where it is.
        float lift = NativeBridge.nativeGameMenuOpen() ? 0 : settings.pointerLiftPx(getResources().getDisplayMetrics().density);
        float lifted = py - lift;
        if (getWidth() > 0 && getHeight() > 0) host.surface(action, id, px / getWidth(), lifted / getHeight(), time);
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        fit();
        if (layout.editing()) return onEditTouch(event);
        int action = event.getActionMasked(), at = event.getActionIndex(), id = event.getPointerId(at);
        if (action == MotionEvent.ACTION_CANCEL) {
            for (int i = 0; i < event.getPointerCount(); i++) {
                if (TouchLayout.SURFACE.equals(layout.owner(event.getPointerId(i)))) {
                    surface(NativeBridge.TOUCH_CANCEL, event.getPointerId(i), 0, 0, event.getEventTime());
                }
            }
            release();
            return true;
        }
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
            // The first finger: none can still be down, so a finger whose lift was never delivered is let go.
            if (action == MotionEvent.ACTION_DOWN && layout.release()) {
                host.surface(NativeBridge.TOUCH_CANCEL_ALL, 0, 0, 0, 0);
            }
            String owner = layout.down(id, event.getX(at), event.getY(at));
            if (TouchLayout.SURFACE.equals(owner)) {
                surface(NativeBridge.TOUCH_DOWN, id, event.getX(at), event.getY(at), event.getEventTime());
            }
        } else if (action == MotionEvent.ACTION_MOVE) {
            for (int i = 0; i < event.getPointerCount(); i++) {
                int pointer = event.getPointerId(i);
                layout.move(pointer, event.getX(i), event.getY(i));
                if (TouchLayout.SURFACE.equals(layout.owner(pointer))) {
                    surface(NativeBridge.TOUCH_MOVE, pointer, event.getX(i), event.getY(i), event.getEventTime());
                }
            }
        } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
            String owner = layout.up(id);
            if (TouchLayout.SURFACE.equals(owner)) {
                surface(NativeBridge.TOUCH_UP, id, event.getX(at), event.getY(at), event.getEventTime());
            } else if (TouchLayout.MENU.equals(owner)) {
                host.menu();
                return true;
            }
        }
        publish();
        return true;
    }

    private int faded(int argb) {
        int alpha = Math.round((argb >>> 24) * settings.opacity);
        return (argb & 0x00ffffff) | (alpha << 24);
    }

    private void color(int argb) {
        paint.setColor(faded(argb));
    }

    private void label(Canvas c, String text, float x, float y, float size) {
        paint.setStyle(Paint.Style.FILL);
        paint.setTypeface(Typeface.DEFAULT_BOLD);
        paint.setTextSize(size);
        paint.setTextAlign(Paint.Align.CENTER);
        c.drawText(text, x, y - (paint.ascent() + paint.descent()) / 2, paint);
    }

    private void circle(Canvas c, String name, float r, String text, int accent) {
        float x = layout.x(name), y = layout.y(name), s = layout.size(name);
        r *= s;
        paint.setStyle(Paint.Style.FILL);
        color(name.equals(layout.dragged()) ? 0xffe8dfc9 : layout.isPressed(name) ? 0xaae8dfc9 : 0x6630394c);
        c.drawCircle(x, y, r, paint);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(3);
        color(accent);
        c.drawCircle(x, y, r, paint);
        label(c, text, x, y, (text.length() > 2 ? 19 : 33) * s);
    }

    private void rectangle(Canvas c, String name, float width, String text) {
        float x = layout.x(name), y = layout.y(name), s = layout.size(name);
        boolean wide = TouchLayout.wide(name);
        float half = wide ? TouchLayout.WIDE_HALF_WIDTH * s : width * s / 2;
        float halfH = (wide ? TouchLayout.WIDE_HALF_HEIGHT : 25) * s, radius = 14 * s;
        paint.setStyle(Paint.Style.FILL);
        color(name.equals(layout.dragged()) ? 0xffe8dfc9 : layout.isPressed(name) ? 0xaae8dfc9 : 0x6630394c);
        c.drawRoundRect(x - half, y - halfH, x + half, y + halfH, radius, radius, paint);
        paint.setStyle(Paint.Style.STROKE);
        color(0xbbc6ad76);
        paint.setStrokeWidth(2);
        c.drawRoundRect(x - half, y - halfH, x + half, y + halfH, radius, radius, paint);
        label(c, text, x, y, (wide ? 26 : 19) * s);
    }

    private void drawStick(Canvas c, String name) {
        float x = layout.x(name), y = layout.y(name), s = layout.size(name), travel = 27 * s;
        float[] finger = layout.stickFinger(name);
        if (finger != null) {
            x = finger[0];
            y = finger[1];
        }
        paint.setStyle(Paint.Style.FILL);
        color(name.equals(layout.dragged()) ? 0xffe8dfc9 : 0x6630394c);
        c.drawCircle(x, y, 57 * s, paint);
        paint.setStyle(Paint.Style.STROKE);
        color(0xffa0aec0);
        paint.setStrokeWidth(3);
        c.drawCircle(x, y, 57 * s, paint);
        float knobX = x, knobY = y;
        if (finger != null) {
            knobX = x + Math.max(-travel, Math.min(travel, finger[2] - x));
            knobY = y + Math.max(-travel, Math.min(travel, finger[3] - y));
        }
        paint.setStyle(Paint.Style.FILL);
        color(0xbba0aec0);
        c.drawCircle(knobX, knobY, 28 * s, paint);
        color(0xff15202c);
        label(c, name.equals("leftstick") ? "L" : "R", knobX, knobY, 22 * s);
    }

    private void drawControls(Canvas c) {
        for (String name : new String[] {"l2", "l1", "r1", "r2"}) rectangle(c, name, 108, prompts.label(name));
        rectangle(c, "padmenu", 144, prompts.label("padmenu"));
        rectangle(c, "start", 144, prompts.label("start"));
        for (String name : new String[] {"up", "left", "right", "down", "triangle", "circle", "cross", "square"}) {
            circle(c, name, 39, prompts.label(name), prompts.accent(name));
        }
        drawStick(c, "leftstick");
        drawStick(c, "rightstick");
        for (String name : new String[] {"l3", "r3"}) circle(c, name, 29, prompts.label(name), prompts.accent(name));
    }

    @Override
    protected void onDraw(Canvas c) {
        super.onDraw(c);
        fit();
        c.save();
        c.translate(layout.originX(), layout.originY());
        c.scale(layout.unit(), layout.unit());
        if (layout.editing() || layout.controlsShown()) drawControls(c);
        if (layout.editing()) {
            c.translate(layout.barShift(), 0);
            barButton(c, TouchLayout.BAR_RESET, text.t("RESET"), true);
            barButton(c, TouchLayout.BAR_MINUS, "−", layout.selected() != null);
            barButton(c, TouchLayout.BAR_DONE, text.t("DONE"), true);
            barButton(c, TouchLayout.BAR_PLUS, "+", layout.selected() != null);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(0xffe8dfc9);
            label(c, text.t(layout.selected() == null ? "Drag a button to move and select it"
                    : "Drag to move · −/+ to resize · DONE when finished"), 640, TouchLayout.BAR_BOTTOM + 110, 17);
        } else if (layout.menuButtonShown()) {
            /* Drawn with the controls hidden too: the menu stays reachable by touch. */
            float x = layout.menuX(), y = TouchLayout.MENU_Y;
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(0x5530394c);
            c.drawCircle(x, y, TouchLayout.MENU_RADIUS, paint);
            paint.setColor(0xaae8dfc9);
            label(c, "≡", x, y, 44);
        }
        c.restore();
    }

    private void barButton(Canvas c, float[] box, String text, boolean enabled) {
        float top = TouchLayout.BAR_TOP, bottom = TouchLayout.BAR_BOTTOM;
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(0xcc15171d);
        c.drawRoundRect(box[0], top, box[1], bottom, 13, 13, paint);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(2);
        paint.setColor(enabled ? 0xffc6ad76 : 0x66c6ad76);
        c.drawRoundRect(box[0], top, box[1], bottom, 13, 13, paint);
        label(c, text, (box[0] + box[1]) / 2, (top + bottom) / 2, text.length() > 1 ? 20 : 30);
    }
}
