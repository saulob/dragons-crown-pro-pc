// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import android.app.Activity;
import android.app.AlertDialog;
import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;

import java.util.function.IntConsumer;

/** The in-game menu: the game's Options, the Comms Wheel, touch control settings, the layout editor, Exit Game and
 *  stopping the game, by touch. */
final class TouchMenu {
    interface Host {
        void options();
        void changed();
        void editLayout();
        void resetLayout();
        void stopGame();
        boolean commsWheelAvailable();
        void commsWheel();
        void exitGame();
    }

    private TouchMenu() {}

    static AlertDialog show(Activity activity, TouchSettings settings, Host host) {
        int pad = (int) (16 * activity.getResources().getDisplayMetrics().density);
        LinearLayout column = new LinearLayout(activity);
        column.setOrientation(LinearLayout.VERTICAL);
        column.setPadding(pad, pad / 2, pad, 0);

        label(activity, column, "Touch controls (Auto hides them while a gamepad is connected)");
        RadioGroup modes = new RadioGroup(activity);
        modes.setOrientation(RadioGroup.HORIZONTAL);
        String[] names = {"Auto", "On", "Off"};
        for (int i = 0; i < names.length; i++) {
            RadioButton choice = new RadioButton(activity);
            choice.setText(names[i]);
            choice.setId(View.generateViewId());
            choice.setTag(i);
            modes.addView(choice);
            if (settings.mode == i) modes.check(choice.getId());
        }
        modes.setOnCheckedChangeListener((group, id) -> {
            settings.mode = (Integer) group.findViewById(id).getTag();
            host.changed();
        });
        column.addView(modes);

        slider(activity, column, "Opacity", TouchSettings.MIN_OPACITY, TouchSettings.MAX_OPACITY, settings.opacity,
                percent -> {
                    settings.opacity = percent / 100f;
                    host.changed();
                });
        slider(activity, column, "Size", TouchSettings.MIN_SCALE, TouchSettings.MAX_SCALE, settings.scale, percent -> {
            settings.scale = percent / 100f;
            host.changed();
        });

        steps(activity, column, "Cursor sensitivity (right stick)", "%", TouchSettings.MIN_CURSOR_SENSITIVITY,
                TouchSettings.MAX_CURSOR_SENSITIVITY, TouchSettings.CURSOR_SENSITIVITY_STEP, settings.cursorSensitivity,
                value -> {
                    settings.cursorSensitivity = value;
                    host.changed();
                });

        CheckBox direct = new CheckBox(activity);
        direct.setText("PS Vita Direct Touch (the game's pointer follows your finger)");
        direct.setChecked(settings.directTouch);
        direct.setOnCheckedChangeListener((button, checked) -> {
            settings.directTouch = checked;
            host.changed();
        });
        column.addView(direct);
        steps(activity, column, "Pointer above the finger", " dp", TouchSettings.MIN_POINTER_LIFT_DP,
                TouchSettings.MAX_POINTER_LIFT_DP, 4, settings.pointerLiftDp, value -> {
                    settings.pointerLiftDp = value;
                    host.changed();
                });

        CheckBox floating = new CheckBox(activity);
        floating.setText("Floating left stick (appears under the thumb on the left half)");
        floating.setChecked(settings.floatingStick);
        floating.setOnCheckedChangeListener((button, checked) -> {
            settings.floatingStick = checked;
            host.changed();
        });
        column.addView(floating);

        ScrollView scroll = new ScrollView(activity);
        scroll.addView(column);
        AlertDialog dialog = new AlertDialog.Builder(activity).setTitle("Game menu").setView(scroll)
                .setPositiveButton("Resume", null).create();
        Button options = new Button(activity);
        options.setText("Options (graphics, gameplay, trophies, cheats)");
        options.setOnClickListener(v -> {
            dialog.dismiss();
            host.options();
        });
        column.addView(options, 0);
        Button comms = new Button(activity);
        comms.setText("Comms Wheel (online: right stick picks, Cross sends, Circle cancels)");
        comms.setEnabled(host.commsWheelAvailable());
        comms.setOnClickListener(v -> {
            dialog.dismiss();
            host.commsWheel();
        });
        column.addView(comms, 1);
        button(activity, column, "Edit controller layout", () -> {
            dialog.dismiss();
            host.editLayout();
        });
        button(activity, column, "Reset controller layout", () -> new AlertDialog.Builder(activity)
                .setTitle("Reset controller layout?").setMessage("All buttons go back to their default places and sizes.")
                .setNegativeButton("Cancel", null).setPositiveButton("Reset", (d, which) -> host.resetLayout()).show());
        button(activity, column, "Exit Game", () -> new AlertDialog.Builder(activity)
                .setTitle("Exit the game?").setMessage("The game closes after any save in progress, as the title menu's Exit Game.")
                .setNegativeButton("Cancel", null).setPositiveButton("Exit", (d, which) -> {
                    dialog.dismiss();
                    host.exitGame();
                }).show());
        button(activity, column, "Stop game", () -> new AlertDialog.Builder(activity)
                .setTitle("Stop the game?").setMessage("Unsaved progress is lost.")
                .setNegativeButton("Cancel", null).setPositiveButton("Stop", (d, which) -> {
                    dialog.dismiss();
                    host.stopGame();
                }).show());
        dialog.show();
        return dialog;
    }

    private static void label(Activity activity, LinearLayout column, String text) {
        TextView view = new TextView(activity);
        view.setText(text);
        column.addView(view);
    }

    private static void button(Activity activity, LinearLayout column, String text, Runnable action) {
        Button button = new Button(activity);
        button.setText(text);
        button.setOnClickListener(v -> action.run());
        column.addView(button);
    }

    /** A whole-number slider moving in `step` increments. */
    private static void steps(Activity activity, LinearLayout column, String name, String unit, int low, int high,
            int step, int value, IntConsumer changed) {
        TextView text = new TextView(activity);
        text.setText(name + ": " + value + unit);
        column.addView(text);
        SeekBar bar = new SeekBar(activity);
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
