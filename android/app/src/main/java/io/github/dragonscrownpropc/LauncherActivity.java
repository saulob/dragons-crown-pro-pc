// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.res.AssetManager;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.text.InputType;
import android.util.Log;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

/**
 * The desktop launcher on Android (-Gpu packages): every page of launcher/launcher.cpp, drawn by the native library on
 * this activity's surface and driven by touch, the system keyboard and gamepads. It runs in its own ":launcher"
 * process, which outlives the game (GameActivity ends the ":native" process when it closes), so the launcher opens
 * again when a game ends, as the desktop launcher does on its next start.
 */
public final class LauncherActivity extends Activity implements SurfaceHolder.Callback {
    private static final String TAG = "DCP";
    private static final int REQUEST_GAME = 1;
    private static final long KEYBOARD_POLL_MS = 150;
    private static final String PREFERENCES = "launcher";
    private static final String ASKED_ALL_FILES = "asked_all_files";
    private static final String[] PICTURES = {"header-art.png", "home_background.png", "sponsor-heart.png"};

    private final Handler main = new Handler(Looper.getMainLooper());
    private final Runnable keyboardPoll = this::pollKeyboard;
    private LauncherSurface surface;
    private TextView message;
    private String log = "";
    private boolean ready;
    private boolean running;
    private boolean keyboardShown;
    private float hatX;
    private float hatY;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        try {
            log = DiagnosticLog.openSession(new File(getFilesDir(), "logs")).getAbsolutePath();
        } catch (IOException e) {
            Log.w(TAG, "launcher: no session log", e);
        }
        WindowManager.LayoutParams window = getWindow().getAttributes();
        window.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        getWindow().setAttributes(window);
        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        surface = new LauncherSurface(this);
        root.addView(surface, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT));
        message = new TextView(this);
        message.setTextColor(Color.WHITE);
        message.setTextSize(14);
        message.setGravity(Gravity.CENTER);
        message.setVisibility(View.GONE);
        root.addView(message, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT));
        Button setup = new Button(this);
        setup.setText("Android setup");
        setup.setAllCaps(false);
        setup.setTextSize(11);
        setup.setAlpha(0.75f);
        setup.setOnClickListener(v -> openSetup());
        root.addView(setup, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.TOP | Gravity.END));
        setContentView(root);
        immersive();

        if (!BuildConfig.DCP_ANDROID_GPU) {
            show("This package has no video core: the launcher needs a -Gpu build. Use Android setup.");
            return;
        }
        String error = NativeWorkerService.ensureNative(this, log);
        if (error != null) {
            show(error);
            return;
        }
        ready = true;
        surface.getHolder().addCallback(this);
        askAllFilesAccess();
        startLauncher();
    }

    private String gamePath() {
        return GameImporter.gameDir(getFilesDir()).getAbsolutePath();
    }

    /** SDL_GetBasePath on Android: a folder holding assets/launcher, copied from the APK once per version. */
    private String basePath() {
        File base = new File(getFilesDir(), "launcher-base");
        File pictures = new File(base, "assets/launcher");
        File stamp = new File(pictures, ".version");
        String version = BuildConfig.DCP_BUILD_FINGERPRINT;
        if (version.equals(readStamp(stamp))) return base.getAbsolutePath();
        if (!pictures.isDirectory() && !pictures.mkdirs()) return base.getAbsolutePath();
        AssetManager assets = getAssets();
        for (String name : PICTURES) {
            File target = new File(pictures, name);
            File part = new File(pictures, name + ".part");
            try (InputStream in = assets.open("launcher/" + name); OutputStream out = new FileOutputStream(part)) {
                byte[] buffer = new byte[65536];
                for (int n; (n = in.read(buffer)) > 0; ) out.write(buffer, 0, n);
            } catch (IOException e) {
                NativeWorkerService.mark(log, "launcher: picture " + name + " not copied: " + e.getMessage());
                continue;
            }
            if (!part.renameTo(target)) NativeWorkerService.mark(log, "launcher: picture " + name + " not replaced");
        }
        try {
            Files.write(stamp.toPath(), version.getBytes(StandardCharsets.UTF_8));
        } catch (IOException e) {
            NativeWorkerService.mark(log, "launcher: picture stamp not written: " + e.getMessage());
        }
        return base.getAbsolutePath();
    }

    private static String readStamp(File stamp) {
        try {
            return new String(Files.readAllBytes(stamp.toPath()), StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";
        }
    }

    private void startLauncher() {
        if (running) return;
        running = true;
        message.setVisibility(View.GONE);
        String game = gamePath();
        String base = basePath();
        NativeWorkerService.mark(log, "BEGIN launcher");
        new Thread(null, () -> {
            int result = NativeBridge.nativeLauncherRun(game, base);
            NativeWorkerService.mark(log, "END launcher (" + result + ")");
            runOnUiThread(() -> launcherClosed(result));
        }, "dcp-launcher", 8 << 20).start();
        main.postDelayed(keyboardPoll, KEYBOARD_POLL_MS);
    }

    private void launcherClosed(int result) {
        running = false;
        showKeyboard(false);
        if (isFinishing() || isDestroyed()) return;
        if (result == 1) {
            startActivityForResult(new Intent(this, GameActivity.class).putExtra(GameActivity.EXTRA_LOG, log)
                    .putExtra(GameActivity.EXTRA_GAME, gamePath()), REQUEST_GAME);
        } else if (result == 0) {
            finish();
        } else {
            show("The launcher could not start; the session log has the reason.\nAndroid setup is still available.");
        }
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != REQUEST_GAME) return;
        String text = data != null ? data.getStringExtra(GameActivity.EXTRA_RESULT) : null;
        NativeWorkerService.mark(log, "game ended: " + (text != null ? text : "without a result (its process ended)"));
        if (ready) startLauncher();
    }

    private void openSetup() {
        startActivity(new Intent(this, DevLauncherActivity.class).putExtra(DevLauncherActivity.EXTRA_SETUP, true));
    }

    private void show(String text) {
        message.setText(text);
        message.setVisibility(View.VISIBLE);
        NativeWorkerService.mark(log, "launcher: " + text);
    }

    /** The launcher's game file browser reads shared storage, which needs all-files access; asked once. */
    private void askAllFilesAccess() {
        if (Environment.isExternalStorageManager()) return;
        SharedPreferences preferences = getSharedPreferences(PREFERENCES, Context.MODE_PRIVATE);
        if (preferences.getBoolean(ASKED_ALL_FILES, false)) return;
        preferences.edit().putBoolean(ASKED_ALL_FILES, true).apply();
        new AlertDialog.Builder(this)
                .setTitle("Game files on this device")
                .setMessage("To install the game from a PKG or folder in your device's storage, the launcher's file"
                        + " browser needs \"All files access\". Without it, use Android setup to import the game"
                        + " through the system file picker.")
                .setPositiveButton("Allow", (d, w) -> {
                    try {
                        startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                                Uri.parse("package:" + getPackageName())));
                    } catch (RuntimeException e) {
                        startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
                    }
                })
                .setNegativeButton("Not now", null)
                .show();
    }

    private void pollKeyboard() {
        if (!running) return;
        showKeyboard(NativeBridge.nativeLauncherWantsText());
        main.postDelayed(keyboardPoll, KEYBOARD_POLL_MS);
    }

    private void showKeyboard(boolean show) {
        if (show == keyboardShown) return;
        keyboardShown = show;
        InputMethodManager input = getSystemService(InputMethodManager.class);
        if (input == null) return;
        if (show) {
            surface.requestFocus();
            input.restartInput(surface);
            input.showSoftInput(surface, 0);
        } else {
            input.hideSoftInputFromWindow(surface.getWindowToken(), 0);
        }
    }

    // From API 35 the system enforces edge-to-edge for this target, so only API 30 to 34 need the call.
    @SuppressWarnings("deprecation")
    private void drawBehindSystemBars() {
        if (Build.VERSION.SDK_INT < 35) getWindow().setDecorFitsSystemWindows(false);
    }

    private void immersive() {
        drawBehindSystemBars();
        WindowInsetsController bars = getWindow().getInsetsController();
        if (bars == null) return;
        bars.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        bars.hide(WindowInsets.Type.systemBars());
    }

    @Override
    public void onWindowFocusChanged(boolean focus) {
        super.onWindowFocusChanged(focus);
        if (focus) immersive();
        if (ready) NativeBridge.nativeLauncherFocus(focus);
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        publish(holder);
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        publish(holder);
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        if (!NativeBridge.nativeLauncherSurface(null))
            NativeWorkerService.mark(log, "launcher: the destroyed surface was not released within 2 s");
    }

    private void publish(SurfaceHolder holder) {
        if (!NativeBridge.nativeLauncherSurface(holder.getSurface()))
            NativeWorkerService.mark(log, "launcher: the previous surface was not released within 2 s");
    }

    /** Each finger with its id; the first one down is the pointer (gpu/shim/dcp_touch_pointer.h). */
    boolean touch(MotionEvent event) {
        if (!ready || !running) return false;
        int width = Math.max(1, surface.getWidth());
        int height = Math.max(1, surface.getHeight());
        int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_MOVE) {
            for (int i = 0; i < event.getPointerCount(); ++i)
                NativeBridge.nativeLauncherTouch(1, event.getPointerId(i), event.getX(i) / width, event.getY(i) / height);
            return true;
        }
        int phase = action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN ? 0
                : action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP ? 2
                : action == MotionEvent.ACTION_CANCEL ? 3 : -1;
        if (phase < 0) return false;
        int index = event.getActionIndex();
        if (phase == 3) {
            for (int i = 0; i < event.getPointerCount(); ++i)
                NativeBridge.nativeLauncherTouch(3, event.getPointerId(i), event.getX(i) / width, event.getY(i) / height);
        } else {
            NativeBridge.nativeLauncherTouch(phase, event.getPointerId(index), event.getX(index) / width,
                    event.getY(index) / height);
        }
        return true;
    }

    private static boolean fromGamepad(KeyEvent event) {
        int sources = event.getSource();
        return KeyEvent.isGamepadButton(event.getKeyCode())
                || (sources & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (sources & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    private static int padKey(int code) {
        switch (code) {
            case KeyEvent.KEYCODE_DPAD_UP: return NativeBridge.LAUNCHER_PAD_UP;
            case KeyEvent.KEYCODE_DPAD_DOWN: return NativeBridge.LAUNCHER_PAD_DOWN;
            case KeyEvent.KEYCODE_DPAD_LEFT: return NativeBridge.LAUNCHER_PAD_LEFT;
            case KeyEvent.KEYCODE_DPAD_RIGHT: return NativeBridge.LAUNCHER_PAD_RIGHT;
            case KeyEvent.KEYCODE_BUTTON_A:
            case KeyEvent.KEYCODE_DPAD_CENTER: return NativeBridge.LAUNCHER_PAD_ACTIVATE;
            case KeyEvent.KEYCODE_BUTTON_B: return NativeBridge.LAUNCHER_PAD_CANCEL;
            case KeyEvent.KEYCODE_BUTTON_L1: return NativeBridge.LAUNCHER_PAD_L1;
            case KeyEvent.KEYCODE_BUTTON_R1: return NativeBridge.LAUNCHER_PAD_R1;
            default: return -1;
        }
    }

    private static int editingKey(int code) {
        switch (code) {
            case KeyEvent.KEYCODE_DEL: return NativeBridge.LAUNCHER_KEY_BACKSPACE;
            case KeyEvent.KEYCODE_ENTER:
            case KeyEvent.KEYCODE_NUMPAD_ENTER: return NativeBridge.LAUNCHER_KEY_ENTER;
            case KeyEvent.KEYCODE_FORWARD_DEL: return NativeBridge.LAUNCHER_KEY_DELETE;
            case KeyEvent.KEYCODE_DPAD_LEFT: return NativeBridge.LAUNCHER_KEY_LEFT;
            case KeyEvent.KEYCODE_DPAD_RIGHT: return NativeBridge.LAUNCHER_KEY_RIGHT;
            case KeyEvent.KEYCODE_TAB: return NativeBridge.LAUNCHER_KEY_TAB;
            case KeyEvent.KEYCODE_DPAD_UP: return NativeBridge.LAUNCHER_PAD_UP;
            case KeyEvent.KEYCODE_DPAD_DOWN: return NativeBridge.LAUNCHER_PAD_DOWN;
            default: return -1;
        }
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        int code = event.getKeyCode();
        if (!ready || !running || code == KeyEvent.KEYCODE_BACK) return super.dispatchKeyEvent(event);
        int action = event.getAction();
        boolean gamepad = fromGamepad(event);
        int key = gamepad ? padKey(code) : editingKey(code);
        if (key >= 0) {
            if (action == KeyEvent.ACTION_DOWN) NativeBridge.nativeLauncherKey(key);
            return true;
        }
        if (gamepad) return KeyEvent.isGamepadButton(code) || super.dispatchKeyEvent(event);
        if (action == KeyEvent.ACTION_DOWN) {
            int unicode = event.getUnicodeChar();
            if (unicode > 0 && !Character.isISOControl(unicode)) {
                NativeBridge.nativeLauncherText(new String(Character.toChars(unicode)));
                return true;
            }
        }
        return super.dispatchKeyEvent(event);
    }

    /** Most gamepads send the D-pad as hat axes: each new direction is one navigation step. */
    @Override
    public boolean onGenericMotionEvent(MotionEvent event) {
        if (!ready || !running || (event.getSource() & InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK
                || event.getAction() != MotionEvent.ACTION_MOVE) {
            return super.onGenericMotionEvent(event);
        }
        float x = Math.round(event.getAxisValue(MotionEvent.AXIS_HAT_X));
        float y = Math.round(event.getAxisValue(MotionEvent.AXIS_HAT_Y));
        if (x != hatX && x != 0) NativeBridge.nativeLauncherKey(x < 0 ? NativeBridge.LAUNCHER_PAD_LEFT : NativeBridge.LAUNCHER_PAD_RIGHT);
        if (y != hatY && y != 0) NativeBridge.nativeLauncherKey(y < 0 ? NativeBridge.LAUNCHER_PAD_UP : NativeBridge.LAUNCHER_PAD_DOWN);
        hatX = x;
        hatY = y;
        return true;
    }

    /** Back closes the launcher's open popup, as Escape does on the desktop; its Quit button ends it. */
    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        if (ready && running) {
            NativeBridge.nativeLauncherBack();
            return;
        }
        super.onBackPressed();
    }

    @Override
    protected void onDestroy() {
        main.removeCallbacks(keyboardPoll);
        if (ready && running) NativeBridge.nativeLauncherQuit();
        super.onDestroy();
    }

    /** The launcher's drawing surface; it also takes the system keyboard while a launcher text field has the focus. */
    private static final class LauncherSurface extends SurfaceView {
        private final LauncherActivity activity;

        LauncherSurface(LauncherActivity activity) {
            super(activity);
            this.activity = activity;
            setFocusable(true);
            setFocusableInTouchMode(true);
        }

        @Override
        public boolean onTouchEvent(MotionEvent event) {
            return activity.touch(event) || super.onTouchEvent(event);
        }

        @Override
        public boolean onCheckIsTextEditor() {
            return true;
        }

        @Override
        public InputConnection onCreateInputConnection(EditorInfo info) {
            info.inputType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS;
            info.imeOptions = EditorInfo.IME_FLAG_NO_FULLSCREEN | EditorInfo.IME_FLAG_NO_EXTRACT_UI
                    | EditorInfo.IME_ACTION_DONE;
            return new BaseInputConnection(this, false) {
                @Override
                public boolean commitText(CharSequence text, int cursor) {
                    if (text.length() > 0) NativeBridge.nativeLauncherText(text.toString());
                    return true;
                }

                @Override
                public boolean deleteSurroundingText(int before, int after) {
                    for (int i = 0; i < before; ++i) NativeBridge.nativeLauncherKey(NativeBridge.LAUNCHER_KEY_BACKSPACE);
                    for (int i = 0; i < after; ++i) NativeBridge.nativeLauncherKey(NativeBridge.LAUNCHER_KEY_DELETE);
                    return true;
                }

                @Override
                public boolean performEditorAction(int action) {
                    NativeBridge.nativeLauncherKey(NativeBridge.LAUNCHER_KEY_ENTER);
                    return true;
                }
            };
        }
    }
}
