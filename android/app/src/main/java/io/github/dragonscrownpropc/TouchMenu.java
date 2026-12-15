// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Dialog;
import android.graphics.Rect;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;

import java.util.function.Consumer;
import java.util.function.IntConsumer;

/** The in-game menu: the game's Options, the Comms Wheel, touch control settings, the layout editor and Exit Game, by
 *  touch. The title and the Resume and Exit Game buttons stay in view; the rest scrolls. */
final class TouchMenu {
    interface Host {
        void options();
        void changed();
        void editLayout();
        void resetLayout();
        boolean commsWheelAvailable();
        void commsWheel();
        void touchpadRight();
        void exitGame();
    }

    private static final int TARGET_DP = 48;

    private TouchMenu() {}

    private static int dp(Activity activity, int value) {
        return Math.round(value * activity.getResources().getDisplayMetrics().density);
    }

    static Dialog show(Activity activity, TouchSettings settings, AndroidText t, Host host) {
        int pad = dp(activity, 16);
        Dialog dialog = new Dialog(activity);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);

        LinearLayout column = new LinearLayout(activity);
        column.setOrientation(LinearLayout.VERTICAL);
        column.setPadding(pad, 0, pad, pad / 2);

        button(activity, column, t.t("Options (graphics, gameplay, trophies, cheats)"), () -> {
            dialog.dismiss();
            host.options();
        });
        Button comms = button(activity, column, t.t("Comms Wheel (online: right stick picks, Cross sends, Circle cancels)"), () -> {
            dialog.dismiss();
            host.commsWheel();
        });
        comms.setEnabled(host.commsWheelAvailable());
        button(activity, column, t.t("Touchpad right click"), () -> {
            dialog.dismiss();
            host.touchpadRight();
        });

        label(activity, column, t.t("On-screen Controller"));
        label(activity, column, t.t("Show virtual controls during gameplay, even when a physical controller is connected"));
        offOn(activity, column, t, settings.onScreenController, on -> {
            settings.onScreenController = on;
            host.changed();
        });

        label(activity, column, t.t("Show Settings Button"));
        label(activity, column, t.t("The ≡ button at the top of the screen. When Off, open this menu with the Android Back gesture or button; the launcher's Controls page turns it back on"));
        offOn(activity, column, t, settings.settingsButton, on -> {
            settings.settingsButton = on;
            host.changed();
        });

        slider(activity, column, t.t("Opacity"), TouchSettings.MIN_OPACITY, TouchSettings.MAX_OPACITY, settings.opacity,
                percent -> {
                    settings.chooseOpacity(percent / 100f);
                    host.changed();
                });
        slider(activity, column, t.t("Size"), TouchSettings.MIN_SCALE, TouchSettings.MAX_SCALE, settings.scale, percent -> {
            settings.scale = percent / 100f;
            host.changed();
        });

        steps(activity, column, t.t("Cursor sensitivity (right stick)"), "%", TouchSettings.MIN_CURSOR_SENSITIVITY,
                TouchSettings.MAX_CURSOR_SENSITIVITY, TouchSettings.CURSOR_SENSITIVITY_STEP, settings.cursorSensitivity,
                value -> {
                    settings.cursorSensitivity = value;
                    host.changed();
                });

        check(activity, column, t.t("Direct Touch (the game's pointer follows your finger)"), settings.directTouch, checked -> {
            settings.directTouch = checked;
            host.changed();
        });
        steps(activity, column, t.t("Pointer above the finger"), " dp", TouchSettings.MIN_POINTER_LIFT_DP,
                TouchSettings.MAX_POINTER_LIFT_DP, 4, settings.pointerLiftDp, value -> {
                    settings.pointerLiftDp = value;
                    host.changed();
                });
        check(activity, column, t.t("Floating left stick (appears under the thumb on the left half)"), settings.floatingStick,
                checked -> {
                    settings.floatingStick = checked;
                    host.changed();
                });

        button(activity, column, t.t("Edit controller layout"), () -> {
            dialog.dismiss();
            host.editLayout();
        });
        button(activity, column, t.t("Reset controller layout"), () -> GameActivity.showImmersive(new AlertDialog.Builder(activity)
                .setTitle(t.t("Reset controller layout?"))
                .setMessage(t.t("All buttons go back to their default places, sizes and opacity."))
                .setNegativeButton(t.t("Cancel"), null).setPositiveButton(t.t("Reset"), (d, which) -> {
                    dialog.dismiss();
                    host.resetLayout();
                }).create()));

        TextView title = new TextView(activity);
        title.setText(t.t("Game menu"));
        title.setTextSize(20);
        title.setPadding(pad, pad / 2, pad, pad / 2);
        ScrollView scroll = new ScrollView(activity);
        scroll.addView(column);

        LinearLayout footer = new LinearLayout(activity);
        footer.setOrientation(LinearLayout.HORIZONTAL);
        footer.setPadding(pad, pad / 4, pad, pad / 2);
        Button resume = new Button(activity);
        resume.setText(t.t("Resume"));
        resume.setMinHeight(dp(activity, TARGET_DP));
        resume.setOnClickListener(v -> dialog.dismiss());
        footer.addView(resume, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        Button exit = new Button(activity);
        exit.setText(t.t("Exit Game"));
        exit.setMinHeight(dp(activity, TARGET_DP));
        exit.setOnClickListener(v -> GameActivity.showImmersive(new AlertDialog.Builder(activity)
                .setTitle(t.t("Exit the game?"))
                .setMessage(t.t("The game closes after any save in progress, as the title menu's Exit Game."))
                .setNegativeButton(t.t("Cancel"), null).setPositiveButton(t.t("Exit"), (d, which) -> {
                    dialog.dismiss();
                    host.exitGame();
                }).create()));
        footer.addView(exit, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

        LinearLayout root = new LinearLayout(activity);
        root.setOrientation(LinearLayout.VERTICAL);
        root.addView(title);
        root.addView(scroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));
        root.addView(footer);
        dialog.setContentView(root);
        GameActivity.showImmersive(dialog);

        Rect screen = activity.getWindowManager().getCurrentWindowMetrics().getBounds();
        dialog.getWindow().setLayout(Math.min(Math.round(screen.width() * 0.9f), dp(activity, 640)),
                Math.round(screen.height() * 0.92f));
        return dialog;
    }

    private static void offOn(Activity activity, LinearLayout column, AndroidText t, boolean on, Consumer<Boolean> changed) {
        RadioGroup modes = new RadioGroup(activity);
        modes.setOrientation(RadioGroup.HORIZONTAL);
        String[] names = {t.t("Off"), t.t("On")};
        for (int i = 0; i < names.length; i++) {
            RadioButton choice = new RadioButton(activity);
            choice.setText(names[i]);
            choice.setId(View.generateViewId());
            choice.setTag(i);
            choice.setMinHeight(dp(activity, TARGET_DP));
            modes.addView(choice);
            if (on == (i == 1)) modes.check(choice.getId());
        }
        modes.setOnCheckedChangeListener((group, id) -> changed.accept((Integer) group.findViewById(id).getTag() == 1));
        column.addView(modes);
    }

    private static void label(Activity activity, LinearLayout column, String text) {
        TextView view = new TextView(activity);
        view.setText(text);
        view.setPadding(0, dp(activity, 12), 0, 0);
        column.addView(view);
    }

    private static Button button(Activity activity, LinearLayout column, String text, Runnable action) {
        Button button = new Button(activity);
        button.setText(text);
        button.setMinHeight(dp(activity, TARGET_DP));
        button.setOnClickListener(v -> action.run());
        column.addView(button);
        return button;
    }

    private static void check(Activity activity, LinearLayout column, String text, boolean checked,
            Consumer<Boolean> changed) {
        CheckBox box = new CheckBox(activity);
        box.setText(text);
        box.setChecked(checked);
        box.setMinHeight(dp(activity, TARGET_DP));
        box.setOnCheckedChangeListener((button, value) -> changed.accept(value));
        column.addView(box);
    }

    /** A whole-number slider moving in `step` increments. */
    private static void steps(Activity activity, LinearLayout column, String name, String unit, int low, int high,
            int step, int value, IntConsumer changed) {
        TextView text = new TextView(activity);
        text.setText(name + ": " + value + unit);
        column.addView(text);
        SeekBar bar = new SeekBar(activity);
        bar.setMinimumHeight(dp(activity, TARGET_DP));
        bar.setMin(0);
        bar.setMax((high - low) / step);
        bar.setProgress((Math.max(low, Math.min(high, value)) - low) / step);
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                if (!fromUser) return;
                int chosen = low + progress * step;
                text.setText(name + ": " + chosen + unit);
                changed.accept(chosen);
            }

            @Override
            public void onStartTrackingTouch(SeekBar seekBar) {}

            @Override
            public void onStopTrackingTouch(SeekBar seekBar) {}
        });
        column.addView(bar);
    }

    private static void slider(Activity activity, LinearLayout column, String name, float low, float high, float value,
            IntConsumer changed) {
        TextView text = new TextView(activity);
        text.setText(name + ": " + Math.round(value * 100) + "%");
        column.addView(text);
        SeekBar bar = new SeekBar(activity);
        bar.setMinimumHeight(dp(activity, TARGET_DP));
        bar.setMin(Math.round(low * 100));
        bar.setMax(Math.round(high * 100));
        bar.setProgress(Math.round(value * 100));
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                if (!fromUser) return;
                text.setText(name + ": " + progress + "%");
                changed.accept(progress);
            }

            @Override
            public void onStartTrackingTouch(SeekBar seekBar) {}

            @Override
            public void onStopTrackingTouch(SeekBar seekBar) {}
        });
        column.addView(bar);
    }
}
