// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.graphics.Color;
import android.hardware.input.InputManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.os.SystemClock;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;

/**
 * Boot game with the video core (-Gpu builds), in the ":native" process: this activity owns the surface the renderer
 * draws on and the game boots on its own thread. The video core runs once per process, so the process ends with the
 * activity; a crash or a stuck guest thread never takes the launcher with it. Gamepad keys and sticks and the
 * on-screen controller go to the guest pad; a gamepad's B or Back never acts as Android Back, and Android Back opens
 * the game menu while the game runs.
 */
public final class GameActivity extends Activity implements SurfaceHolder.Callback, InputManager.InputDeviceListener {
    static final String EXTRA_LOG = "log";
    static final String EXTRA_GAME = "game";
    static final String EXTRA_RESULT = "result";
    private static final long FIRST_FRAME_LIMIT_MS = 180_000;
    private static final long STOP_LIMIT_MS = 10_000;
    private static final long WATCH_MS = 1_000;
    private static final long EXIT_DELAY_MS = 500;

    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Runnable watch = this::watch;
    private String log = "";
    private String game = "";
    private String result;
    private boolean ready;
    private boolean booting;
    private long bootStartedAt;
    private long stopRequestedAt;
    private SurfaceView surface;
    private TextView report;
    private ScrollView reportScroll;
    private TouchSettings touchSettings;
    private TouchControllerOverlay touch;
    private AlertDialog menu;
    private boolean gamepad;
    private Boolean touchApplied;

    private final TouchControllerOverlay.Host touchHost = new TouchControllerOverlay.Host() {
        @Override
        public void pad(TouchLayout.Pad pad) {
            debugSauloPad(pad);
            NativeBridge.nativePadVirtual(pad.buttons, pad.touchpad, pad.lx, pad.ly, pad.rx, pad.ry, pad.l2, pad.r2);
        }

        @Override
        public void surface(int action, int finger, float x, float y, long timeMs) {
            NativeBridge.nativePadTouch(action, finger, x, y, timeMs * 1_000_000L);
        }

        @Override
        public void menu() {
            showMenu();
        }

        @Override
        public void layoutChanged() {
            saveTouchSettings();
        }
    };

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        String path = getIntent().getStringExtra(EXTRA_LOG);
        String dir = getIntent().getStringExtra(EXTRA_GAME);
        log = path == null ? "" : path;
        game = dir == null ? "" : dir;
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        WindowManager.LayoutParams window = getWindow().getAttributes();
        window.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        getWindow().setAttributes(window);
        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        surface = new SurfaceView(this);
        root.addView(surface, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT));
        report = new TextView(this);
        report.setTextColor(Color.WHITE);
        report.setTextSize(11);
        reportScroll = new ScrollView(this);
        reportScroll.setBackgroundColor(0xD0000000);
        reportScroll.addView(report);
        reportScroll.setVisibility(View.GONE);
        root.addView(reportScroll, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT));
        setContentView(root);
        immersive();
        String error = NativeWorkerService.ensureNative(this, log);
        if (error != null) {
            show(error);
            return;
        }
        ready = true;
        touchSettings = TouchSettings.load(new File(new File(getFilesDir(), "touch"), "controls.properties"));
        touch = new TouchControllerOverlay(this, touchSettings, touchHost);
        root.addView(touch, root.indexOfChild(reportScroll), new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        surface.getHolder().addCallback(this);
        InputManager input = getSystemService(InputManager.class);
        if (input != null) input.registerInputDeviceListener(this, handler);
        updatePads();
    }

    private static boolean isGamepad(InputDevice device) {
        if (device == null || device.isVirtual()) return false;
        int sources = device.getSources();
        return (sources & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (sources & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    private void updatePads() {
        boolean any = false;
        for (int id : InputDevice.getDeviceIds()) any |= isGamepad(InputDevice.getDevice(id));
        NativeBridge.nativePadConnected(any);
        gamepad = any;
        boolean visible = touchSettings.controlsVisible(any);
        if (touchApplied == null || touchApplied != visible) applyTouchSettings();
    }

    private int debugSauloLines;
    private String debugSauloLast = "";

    /** DEBUG_SAULO: the first on-screen controller states, bounded. */
    private void debugSauloPad(TouchLayout.Pad pad) {
        String key = pad.buttons + "/" + pad.touchpad + "/" + (pad.lx >= 0) + "/" + (pad.rx >= 0);
        if (key.equals(debugSauloLast) || debugSauloLines >= 24) return;
        debugSauloLast = key;
        debugSauloLines++;
        NativeBridge.nativeLog("DEBUG_SAULO pad java: buttons=0x" + Integer.toHexString(pad.buttons) + " touchpad="
                + pad.touchpad + " left=" + pad.lx + "," + pad.ly + " right=" + pad.rx + "," + pad.ry
                + " controls=" + touchApplied);
    }

    private void applyTouchSettings() {
        touchApplied = touchSettings.controlsVisible(gamepad);
        NativeBridge.nativePadVirtualEnabled(touchApplied);
        touch.apply(touchApplied);
    }

    private void saveTouchSettings() {
        try {
            touchSettings.save();
        } catch (IOException e) {
            NativeWorkerService.mark(log, "game screen: touch settings not saved: " + e.getMessage());
        }
    }

    private void releaseInput() {
        if (!ready) return;
        touch.release();
        NativeBridge.nativePadRelease();
    }

    private void showMenu() {
        if (!ready || result != null || (menu != null && menu.isShowing())) return;
        releaseInput();
        menu = TouchMenu.show(this, touchSettings, new TouchMenu.Host() {
            @Override
            public void changed() {
                applyTouchSettings();
                saveTouchSettings();
            }

            @Override
            public void editLayout() {
                touch.edit(null);
            }

            @Override
            public void resetLayout() {
                touch.resetLayout();
            }

            @Override
            public void stopGame() {
                requestStop("game menu");
            }
        });
    }

    private void immersive() {
        getWindow().setDecorFitsSystemWindows(false);
        WindowInsetsController bars = getWindow().getInsetsController();
        if (bars == null) return;
        bars.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        bars.hide(WindowInsets.Type.systemBars());
    }

    @Override
    public void onWindowFocusChanged(boolean focus) {
        super.onWindowFocusChanged(focus);
        if (focus) immersive();
        else releaseInput();
    }

    @Override
    public void onInputDeviceAdded(int deviceId) {
        if (ready) updatePads();
    }

    @Override
    public void onInputDeviceRemoved(int deviceId) {
        if (ready) updatePads();
    }

    @Override
    public void onInputDeviceChanged(int deviceId) {
        if (ready) updatePads();
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        int code = event.getKeyCode();
        if (!ready || !(KeyEvent.isGamepadButton(code) || isGamepad(event.getDevice()))) return super.dispatchKeyEvent(event);
        int action = event.getAction();
        if (action == KeyEvent.ACTION_UP || (action == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0)) {
            NativeBridge.nativePadKey(code, action == KeyEvent.ACTION_DOWN);
        }
        return true;
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (!ready || (event.getSource() & InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK
                || event.getAction() != MotionEvent.ACTION_MOVE) {
            return super.dispatchGenericMotionEvent(event);
        }
        InputDevice device = event.getDevice();
        boolean zStick = device == null || device.getMotionRange(MotionEvent.AXIS_Z, event.getSource()) != null;
        NativeBridge.nativePadAxes(event.getAxisValue(MotionEvent.AXIS_X), event.getAxisValue(MotionEvent.AXIS_Y),
                event.getAxisValue(zStick ? MotionEvent.AXIS_Z : MotionEvent.AXIS_RX),
                event.getAxisValue(zStick ? MotionEvent.AXIS_RZ : MotionEvent.AXIS_RY),
                Math.max(event.getAxisValue(MotionEvent.AXIS_LTRIGGER), event.getAxisValue(MotionEvent.AXIS_BRAKE)),
                Math.max(event.getAxisValue(MotionEvent.AXIS_RTRIGGER), event.getAxisValue(MotionEvent.AXIS_GAS)),
                event.getAxisValue(MotionEvent.AXIS_HAT_X), event.getAxisValue(MotionEvent.AXIS_HAT_Y));
        return true;
    }

    private void boot() {
        if (booting || result != null) return;
        booting = true;
        bootStartedAt = SystemClock.elapsedRealtime();
        NativeWorkerService.mark(log, "BEGIN " + NativeOperation.OP_GAME_BOOT + " (game screen)");
        new Thread(null, () -> {
            String text = NativeBridge.nativeGameBoot(game);
            NativeWorkerService.mark(log, "END " + NativeOperation.OP_GAME_BOOT);
            runOnUiThread(() -> {
                booting = false;
                show(text);
            });
        }, "dcp-game-boot", 8 << 20).start();
        handler.postDelayed(watch, WATCH_MS);
    }

    /** Bounded: a boot that never presents, or that does not stop when asked, ends with its process. */
    private void watch() {
        if (!booting) return;
        long now = SystemClock.elapsedRealtime();
        if (stopRequestedAt == 0 && now - bootStartedAt >= FIRST_FRAME_LIMIT_MS && NativeBridge.nativeGameFrames() == 0) {
            requestStop("no frame was presented within " + FIRST_FRAME_LIMIT_MS / 1000 + " s");
        }
        if (stopRequestedAt != 0 && now - stopRequestedAt >= STOP_LIMIT_MS) {
            NativeWorkerService.mark(log, "END " + NativeOperation.OP_GAME_BOOT + ": still running "
                    + STOP_LIMIT_MS / 1000 + " s after the stop request; ending the worker process");
            result = "The boot did not stop in time; the worker process was ended. See the diagnostic log.";
            leave();
            return;
        }
        handler.postDelayed(watch, WATCH_MS);
    }

    private void requestStop(String why) {
        if (stopRequestedAt != 0) return;
        stopRequestedAt = SystemClock.elapsedRealtime();
        NativeWorkerService.mark(log, "game screen: stop requested: " + why);
        NativeBridge.nativeCancelGameBoot();
    }

    private void show(String text) {
        result = text;
        handler.removeCallbacks(watch);
        if (menu != null) menu.dismiss();
        if (touch != null) {
            releaseInput();
            touch.setVisibility(View.GONE);
        }
        report.setText(text + "\n\nBack returns to the launcher.");
        reportScroll.setVisibility(View.VISIBLE);
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        publish(holder);
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        publish(holder);
        boot();
    }

    private void publish(SurfaceHolder holder) {
        if (!NativeBridge.nativeGameSurface(holder.getSurface()))
            NativeWorkerService.mark(log, "game screen: the renderer did not release the previous surface within 1.5 s");
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        if (!NativeBridge.nativeGameSurface(null))
            NativeWorkerService.mark(log, "game screen: the renderer did not release the destroyed surface within 1.5 s");
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (ready) NativeBridge.nativeGameSurfaceVisible(true);
    }

    @Override
    protected void onPause() {
        releaseInput();
        if (ready) NativeBridge.nativeGameSurfaceVisible(false);
        super.onPause();
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        if (booting) {
            if (touch != null && touch.editing()) touch.finishEdit();
            else showMenu();
            return;
        }
        leave();
    }

    private void leave() {
        setResult(RESULT_OK, new Intent().putExtra(EXTRA_RESULT, result == null ? "no result" : result));
        finish();
    }

    @Override
    protected void onDestroy() {
        handler.removeCallbacks(watch);
        if (menu != null) menu.dismiss();
        releaseInput();
        InputManager input = getSystemService(InputManager.class);
        if (input != null && ready) input.unregisterInputDeviceListener(this);
        if (booting) requestStop("the game screen was destroyed");
        super.onDestroy();
        // Delayed so the system already holds the result of finish().
        if (ready) handler.postDelayed(() -> Process.killProcess(Process.myPid()), EXIT_DELAY_MS);
    }
}
