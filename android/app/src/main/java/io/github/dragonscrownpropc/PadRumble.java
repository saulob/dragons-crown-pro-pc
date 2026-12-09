// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import android.os.Build;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.view.InputDevice;

/**
 * The game's scePadSetVibration on each player's gamepad, as the desktop's SDL_RumbleGamepad: the large motor on the
 * first vibrator and the small one on the second, each call lasting one second unless the game renews or stops it. A
 * gamepad without vibrators stays still.
 */
final class PadRumble {
    static final int PLAYERS = 4;
    static final long POLL_MS = 50;
    static final long PULSE_MS = 1000;
    /** A renewal of the same strength restarts the pulse at most this often, so a steady vibration does not stutter. */
    static final long RENEW_MS = 500;

    private final int[] lastMotors = new int[PLAYERS];
    private final int[] lastCalls = {-1, -1, -1, -1};
    private final int[] devices = {-1, -1, -1, -1};
    private final long[] pulsedAt = new long[PLAYERS];

    static int large(int word) { return (word >> 8) & 0xff; }

    static int small(int word) { return word & 0xff; }

    static int calls(int word) { return (word >>> 16) & 0x7fff; }

    /** Whether the gamepad must be driven again: new strengths, or the same strengths renewed by the game. */
    static boolean drive(int motors, int lastMotors, boolean renewed, long sincePulse) {
        if (motors != lastMotors) return true;
        return motors != 0 && renewed && sincePulse >= RENEW_MS;
    }

    /** Player 1-4's vibration word on the gamepad `device` drives (-1: none). */
    void update(int player, int word, int device, long now) {
        int i = player - 1;
        if (i < 0 || i >= PLAYERS) return;
        if (device != devices[i]) {
            silence(devices[i]);
            devices[i] = device;
            lastMotors[i] = 0;
        }
        int motors = word & 0xffff;
        boolean renewed = calls(word) != lastCalls[i];
        if (!drive(motors, lastMotors[i], renewed, now - pulsedAt[i])) return;
        lastMotors[i] = motors;
        lastCalls[i] = calls(word);
        pulsedAt[i] = now;
        InputDevice gamepad = device >= 0 ? InputDevice.getDevice(device) : null;
        if (GameActivity.isGamepad(gamepad)) apply(gamepad, large(word), small(word));
    }

    void stop() {
        for (int i = 0; i < PLAYERS; ++i) {
            if (lastMotors[i] != 0) silence(devices[i]);
            lastMotors[i] = 0;
        }
    }

    private static void silence(int device) {
        InputDevice gamepad = device >= 0 ? InputDevice.getDevice(device) : null;
        if (GameActivity.isGamepad(gamepad)) apply(gamepad, 0, 0);
    }

    @SuppressWarnings("deprecation") // InputDevice.getVibrator: the only gamepad vibrator API on Android 11 (minSdk 30)
    private static void apply(InputDevice device, int large, int small) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            VibratorManager manager = device.getVibratorManager();
            int[] ids = manager.getVibratorIds();
            if (ids.length >= 2) {
                pulse(manager.getVibrator(ids[0]), large);
                pulse(manager.getVibrator(ids[1]), small);
                return;
            }
            if (ids.length == 1) {
                pulse(manager.getVibrator(ids[0]), Math.max(large, small));
                return;
            }
        }
        pulse(device.getVibrator(), Math.max(large, small));
    }

    private static void pulse(Vibrator vibrator, int strength) {
        if (vibrator == null || !vibrator.hasVibrator()) return;
        if (strength <= 0) {
            vibrator.cancel();
            return;
        }
        int amplitude = vibrator.hasAmplitudeControl() ? Math.min(255, strength) : VibrationEffect.DEFAULT_AMPLITUDE;
        vibrator.vibrate(VibrationEffect.createOneShot(PULSE_MS, amplitude));
    }
}
