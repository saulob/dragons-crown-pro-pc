// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.ActivityNotFoundException;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.content.res.AssetManager;
import android.graphics.Color;
import android.graphics.Insets;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.os.Process;
import android.os.StatFs;
import android.os.SystemClock;
import android.os.storage.StorageManager;
import android.os.storage.StorageVolume;
import android.text.InputType;
import android.util.Log;
import android.view.Display;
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
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * The desktop launcher on Android (-Gpu packages): every page of launcher/launcher.cpp, drawn by the native library on
 * this activity's surface and driven by touch, the system keyboard and gamepads. It runs in its own ":launcher"
 * process, which outlives the game (GameActivity ends the ":native" process when it closes), so the launcher opens
 * again when a game ends, as the desktop launcher does on its next start.
 */
public final class LauncherActivity extends Activity implements SurfaceHolder.Callback {
    private static final String TAG = "DCP";
    private static final int REQUEST_GAME = 1;
    private static final int REQUEST_TOOLS = 2;
    private static final int REQUEST_PICK_PACKAGE = 3;
    private static final int REQUEST_PICK_FOLDER = 4;
    private static final int REQUEST_PICK_DRIVER = 5;
    // The poll may still see the field active for a frame after Hide keyboard ended its edit.
    private static final long KEYBOARD_HIDE_GRACE_MS = 400;
    private static final long KEYBOARD_POLL_MS = 150;
    private static final String PREFERENCES = "launcher";
    private static final String[] PICTURES = {"header-art.png", "home_background.png", "sponsor-heart.png"};
    private static final String GAME_LOG = "game_log";
    private static final String GAME_STARTED = "game_started";
    private static final String NATIVE_PROCESS = ":native";
    // The tombstone reaches ApplicationExitInfo a moment after the exit record itself.
    private static final long OUTCOME_WAIT_MS = 5_000;
    private static final long OUTCOME_POLL_MS = 500;
    private static final int MOST_EXIT_RECORDS = 16;
    private static final int RECOVERED_SESSIONS = 8;
    private static final Object OUTCOME_LOCK = new Object();

    private final Handler main = new Handler(Looper.getMainLooper());
    private final Runnable keyboardPoll = this::pollKeyboard;
    private final ExecutorService copier = Executors.newSingleThreadExecutor();
    // Volume listings are quick and must not wait behind a folder copy.
    private final ExecutorService lister = Executors.newSingleThreadExecutor();
    private volatile GameImporter copying;
    // The folder listed for the Install Game confirmation; copied once the launcher names the storage.
    private volatile GameImporter.Scanned scanned;
    private boolean mediaRegistered;
    private boolean keepScreenOn;
    private android.app.AlertDialog linkError;
    private LauncherSurface surface;
    private TextView message;
    private Button hideKeyboard;
    private Button recovery;
    private long keyboardHiddenAt;
    private String gameBeforeTools;
    private boolean restartAfterTools;
    private String log = "";
    /** A game of this launcher session did not end normally; the launcher's log is kept with the game's. */
    private boolean gameFailed;
    private boolean ready;
    private boolean running;
    private boolean keyboardShown;
    private int keyboardCovers;
    private final PadAxis padX = new PadAxis();
    private final PadAxis padY = new PadAxis();

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        try {
            File session = DiagnosticLog.openSession(logDir());
            DiagnosticLog.writeLauncherHeader(session, BuildConfig.DCP_BUILD_FINGERPRINT);
            DiagnosticLog.append(session, DeviceFacts.SOURCE, DeviceFacts.collect(this, getDisplay()));
            log = session.getAbsolutePath();
        } catch (IOException | RuntimeException e) {
            Log.w(TAG, "launcher: no session log", e);
        }
        recoverOutcomes();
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
        hideKeyboard = new Button(this);
        hideKeyboard.setAllCaps(false);
        hideKeyboard.setMinHeight(dp(48));
        hideKeyboard.setMinWidth(dp(120));
        hideKeyboard.setVisibility(View.GONE);
        hideKeyboard.setOnClickListener(v -> dismissKeyboard());
        root.addView(hideKeyboard, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM | Gravity.END));
        recovery = new Button(this);
        recovery.setAllCaps(false);
        recovery.setMinHeight(dp(48));
        recovery.setVisibility(View.GONE);
        recovery.setOnClickListener(v -> openTools());
        FrameLayout.LayoutParams recoveryPlace = new FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        recoveryPlace.bottomMargin = dp(32);
        root.addView(recovery, recoveryPlace);
        setContentView(root);
        root.setOnApplyWindowInsetsListener((view, insets) -> {
            Insets cutout = insets.getInsets(WindowInsets.Type.displayCutout());
            Insets ime = insets.getInsets(WindowInsets.Type.ime());
            margins(surface, cutout.left, cutout.top, cutout.right, cutout.bottom);
            margins(hideKeyboard, 0, 0, cutout.right + dp(8), Math.max(ime.bottom, cutout.bottom) + dp(8));
            keyboardCovers = Math.max(0, ime.bottom - cutout.bottom);
            sendLayout();
            return insets;
        });
        immersive();

        if (!BuildConfig.DCP_ANDROID_GPU) {
            show("This package has no video core: the launcher needs a -Gpu build.");
            return;
        }
        String error = NativeWorkerService.ensureNative(this, log);
        if (error != null) {
            show(error);
            return;
        }
        ready = true;
        surface.getHolder().addCallback(this);
        watchStorage();
        startLauncher();
    }

    /** Storage mounted or removed: the launcher gets a new listing and checks the game's location again. */
    private void watchStorage() {
        IntentFilter filter = new IntentFilter();
        filter.addAction(Intent.ACTION_MEDIA_MOUNTED);
        filter.addAction(Intent.ACTION_MEDIA_EJECT);
        filter.addAction(Intent.ACTION_MEDIA_UNMOUNTED);
        filter.addAction(Intent.ACTION_MEDIA_REMOVED);
        filter.addAction(Intent.ACTION_MEDIA_BAD_REMOVAL);
        filter.addDataScheme("file");
        if (Build.VERSION.SDK_INT >= 33) registerReceiver(mediaReceiver, filter, Context.RECEIVER_NOT_EXPORTED);
        else registerReceiver(mediaReceiver, filter);
        mediaRegistered = true;
    }

    private final BroadcastReceiver mediaReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            NativeWorkerService.mark(log, "launcher: storage " + intent.getAction());
            lister.execute(LauncherActivity.this::sendVolumes);
        }
    };

    /** Internal storage and each mounted secondary volume's app folder; never a broad storage permission. */
    private void sendVolumes() {
        List<StorageVolumes.Entry> entries = new ArrayList<>();
        File files = getFilesDir();
        long[] internal = space(files);
        entries.add(StorageVolumes.internal(internal[0], internal[1], files.getAbsolutePath()));
        StorageManager manager = getSystemService(StorageManager.class);
        for (File dir : getExternalFilesDirs(null)) {
            if (dir == null || manager == null) continue;
            StorageVolume volume = manager.getStorageVolume(dir);
            if (volume == null) continue;
            long[] room = space(dir);
            entries.add(StorageVolumes.external(volume.getUuid(), volume.isPrimary(), volume.isEmulated(),
                    volume.isRemovable(), Environment.getExternalStorageState(dir), dir.canWrite(), room[0], room[1],
                    dir.getAbsolutePath(), volume.getDescription(this)));
        }
        List<StorageVolumes.Entry> listed = StorageVolumes.unique(entries);
        StringBuilder kinds = new StringBuilder();
        for (StorageVolumes.Entry entry : listed) kinds.append(kinds.length() == 0 ? "" : ", ").append(entry.kind)
                .append(entry.writable ? "" : " (read-only)");
        NativeWorkerService.mark(log, "launcher: game storage volumes: " + kinds);
        NativeBridge.nativeLauncherVolumes(StorageVolumes.format(listed));
    }

    private static long[] space(File dir) {
        try {
            StatFs stat = new StatFs(dir.getAbsolutePath());
            return new long[] {stat.getTotalBytes(), stat.getAvailableBytes()};
        } catch (IllegalArgumentException e) {
            return new long[] {0, 0};
        }
    }

    /** A copy request's folder, when it is the game folder or a game storage folder of a listed volume. */
    private File storageRoot(String path) {
        try {
            File root = new File(path).getCanonicalFile();
            List<File> appDirs = new ArrayList<>();
            for (File dir : getExternalFilesDirs(null)) if (dir != null) appDirs.add(dir.getCanonicalFile());
            File game = GameImporter.gameDir(getFilesDir()).getCanonicalFile();
            return root.isDirectory() && StorageVolumes.managedRoot(root, game, appDirs) ? root : null;
        } catch (IOException e) {
            return null;
        }
    }

    private void storageRequest(String request) {
        if (request.equals("volumes")) {
            lister.execute(this::sendVolumes);
            return;
        }
        GameImporter.Scanned folder = scanned;
        scanned = null;
        if (request.equals("forget")) return;
        if (!request.startsWith("copy\t")) return;
        File root = storageRoot(request.substring(5));
        if (folder == null || root == null) {
            NativeWorkerService.mark(log, "launcher: folder copy refused (" + (folder == null ? "no folder listed"
                    : "not a game storage folder") + ")");
            NativeBridge.nativeLauncherPickEnded(false, folder == null ? "Choose the game folder again."
                    : "The selected storage cannot be used.");
            return;
        }
        copyScanned(folder, root);
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    /**
     * The launcher keeps clear of the display cutout. The system keyboard only overlaps it: the surface, and so the
     * launcher's scale, stay as they are, and the launcher moves the edited line above the keyboard itself.
     */
    private static void margins(View view, int left, int top, int right, int bottom) {
        FrameLayout.LayoutParams params = (FrameLayout.LayoutParams) view.getLayoutParams();
        if (params.leftMargin == left && params.topMargin == top && params.rightMargin == right
                && params.bottomMargin == bottom) {
            return;
        }
        params.setMargins(left, top, right, bottom);
        view.setLayoutParams(params);
    }

    private File logDir() {
        return new File(getFilesDir(), "logs");
    }

    private void copyLogsInBackground() {
        new Thread(() -> LogCopies.all(this), "dcp-log-copy").start();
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

    private void sendLayout() {
        if (ready) {
            NativeBridge.nativeLauncherLayout(keyboardCovers, getResources().getDisplayMetrics().density,
                    getResources().getConfiguration().fontScale);
        }
    }

    // Rotation and font size changes keep this activity, so the launcher's unsaved settings survive them.
    @Override
    public void onConfigurationChanged(android.content.res.Configuration configuration) {
        super.onConfigurationChanged(configuration);
        sendLayout();
    }

    private void startLauncher() {
        if (running) return;
        running = true;
        sendLayout();
        message.setVisibility(View.GONE);
        String game = gamePath();
        String base = basePath();
        NativeWorkerService.mark(log, "BEGIN launcher");
        new Thread(null, () -> {
            sendVolumes();
            int result = NativeBridge.nativeLauncherRun(game, base);
            NativeWorkerService.mark(log, "END launcher (" + result + ")");
            runOnUiThread(() -> launcherClosed(result));
        }, "dcp-launcher", 8 << 20).start();
        main.postDelayed(keyboardPoll, KEYBOARD_POLL_MS);
    }

    private void launcherClosed(int result) {
        running = false;
        scanned = null;
        screenOn(false);
        showKeyboard(false);
        if (isFinishing() || isDestroyed()) return;
        File files = getFilesDir();
        copier.execute(() -> GameImporter.removeSourceCopy(files));
        if (restartAfterTools) {
            restartAfterTools = false;
            NativeWorkerService.mark(log, "launcher: reopened for the game the recovery tools installed");
            startLauncher();
        } else if (result == 1) {
            String gameLog = openGameLog();
            startActivityForResult(new Intent(this, GameActivity.class)
                    .putExtra(GameActivity.EXTRA_LOG, gameLog.isEmpty() ? log : gameLog)
                    .putExtra(GameActivity.EXTRA_GAME, gamePath()), REQUEST_GAME);
        } else if (result == 0) {
            discardLauncherLog();
            finish();
        } else {
            show(AndroidText.of(gamePath()).t("The launcher could not start; the session log has the reason."));
        }
    }

    private void discardLauncherLog() {
        if (log.isEmpty() || gameFailed || DiagnosticLog.detailed(new File(gamePath()))) return;
        File session = new File(log);
        log = "";
        DiagnosticLog.discard(logDir(), session);
    }

    /** Each game run gets its own session log, so a crash report holds that run only. Empty when none was made. */
    private String openGameLog() {
        try {
            File game = DiagnosticLog.openSession(logDir());
            long started = System.currentTimeMillis();
            DiagnosticLog.writeGameHeader(game, BuildConfig.DCP_BUILD_FINGERPRINT, new File(log).getName(), started);
            DiagnosticLog.append(game, DeviceFacts.SOURCE, DeviceFacts.collect(this, getDisplay()));
            getSharedPreferences(PREFERENCES, Context.MODE_PRIVATE).edit()
                    .putString(GAME_LOG, game.getAbsolutePath()).putLong(GAME_STARTED, started).commit();
            NativeWorkerService.mark(log, "game session log: " + game.getName());
            return game.getAbsolutePath();
        } catch (IOException | RuntimeException e) {
            NativeWorkerService.mark(log, "game session log not created (" + e.getMessage() + "); the game writes here");
            return "";
        }
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == REQUEST_TOOLS) {
            toolsClosed();
            copyLogsInBackground();
            return;
        }
        if (request == REQUEST_PICK_DRIVER) {
            Uri uri = result == RESULT_OK && data != null ? data.getData() : null;
            if (uri == null) driverResult(true, "");
            else copier.execute(() -> importDriver(uri));
            return;
        }
        if (request == REQUEST_PICK_PACKAGE || request == REQUEST_PICK_FOLDER) {
            Uri uri = result == RESULT_OK && data != null ? data.getData() : null;
            if (uri == null) NativeBridge.nativeLauncherPickEnded(true, "");
            else if (request == REQUEST_PICK_PACKAGE) pickedPackage(uri);
            else pickedFolder(uri);
            return;
        }
        if (request != REQUEST_GAME) return;
        String text = data != null ? data.getStringExtra(GameActivity.EXTRA_RESULT) : null;
        boolean clean = data != null && data.getBooleanExtra(GameActivity.EXTRA_CLEAN, false);
        String ended = "game ended: " + (text != null ? text : "without a result (its process ended)");
        NativeWorkerService.mark(log, ended);
        if (!clean) gameFailed = true;
        // Kept in preferences: the system may have recreated this process while the game ran.
        SharedPreferences preferences = getSharedPreferences(PREFERENCES, Context.MODE_PRIVATE);
        String gameLog = preferences.getString(GAME_LOG, "");
        long started = preferences.getLong(GAME_STARTED, 0);
        preferences.edit().remove(GAME_LOG).remove(GAME_STARTED).apply();
        if (!gameLog.isEmpty() && new File(gameLog).isFile()) {
            NativeWorkerService.mark(gameLog, ended);
            File game = new File(gameLog);
            Display display = getDisplay();
            new Thread(() -> recordOutcome(game, started, clean, text, display), "dcp-session-outcome").start();
        }
        if (ready) startLauncher();
    }

    /** What the system recorded about the game's process, for the "[outcome]" lines; bounded wait for the tombstone. */
    private void recordOutcome(File game, long started, boolean clean, String gameResult, Display display) {
        int pid = DiagnosticLog.pid(DiagnosticLog.head(game));
        long deadline = SystemClock.elapsedRealtime() + OUTCOME_WAIT_MS;
        SessionOutcome.Exit exit;
        while (true) {
            exit = findExit(pid, started);
            boolean waitingForTombstone = exit != null && exit.reason == SessionOutcome.REASON_CRASH_NATIVE
                    && exit.trace == null;
            if ((exit != null && !waitingForTombstone) || SystemClock.elapsedRealtime() >= deadline) break;
            try {
                Thread.sleep(OUTCOME_POLL_MS);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                break;
            }
        }
        long seconds = started > 0 ? ((exit != null && exit.timestamp > 0 ? exit.timestamp : System.currentTimeMillis())
                - started) / 1000 : -1;
        settleDriver(new DriverHealth.Ending(pid, !clean, SessionOutcome.killed(exit), endingText(gameResult, exit)));
        if (writeOutcome(game, SessionOutcome.format(game.getName(), exit, clean, gameResult, seconds))) {
            queueReport(game, started, exit, clean, gameResult, seconds, display);
            if (SessionOutcome.discardsLog(exit, clean, DiagnosticLog.detailed(new File(gamePath())))
                    && DiagnosticLog.discard(logDir(), game))
                NativeWorkerService.mark(log, "game session log " + game.getName() + " discarded (Detailed logging is off)");
            sendReports();
        }
        LogCopies.all(this);
    }

    private static String endingText(String gameResult, SessionOutcome.Exit exit) {
        StringBuilder text = new StringBuilder(gameResult == null ? "" : gameResult);
        if (exit != null) {
            text.append('\n').append(exit.description);
            if (exit.reason == SessionOutcome.REASON_CRASH_NATIVE && exit.trace != null) {
                text.append('\n').append(SessionOutcome.tombstoneSummary(exit.trace));
            }
        }
        return text.toString();
    }

    /**
     * A start that ended before its driver presented a frame: a fatal GPU stop, a crash, a timeout or an error marks the
     * driver as failed, so the next start uses a safe one; a kill from outside alone does not. The player's choice is
     * never rewritten; the launcher shows why.
     */
    private void settleDriver(DriverHealth.Ending ending) {
        try {
            String failure = DriverHealth.settle(VulkanDriverStore.root(this), ending, this::alive,
                    System.currentTimeMillis());
            if (failure == null) return;
            NativeWorkerService.mark(log, "Vulkan driver: failed start recorded: " + failure);
            copier.execute(() -> driverResult(false, "The GPU driver failed at the last game start: " + failure));
        } catch (IOException | RuntimeException e) {
            NativeWorkerService.mark(log, "Vulkan driver: start record not read (" + e.getMessage() + ")");
        }
    }

    private boolean alive(int pid) {
        if (pid == Process.myPid()) return true;
        ActivityManager manager = getSystemService(ActivityManager.class);
        List<ActivityManager.RunningAppProcessInfo> running = manager == null ? null : manager.getRunningAppProcesses();
        if (running == null) return new File("/proc/" + pid).exists();
        for (ActivityManager.RunningAppProcessInfo info : running) if (info.pid == pid) return true;
        return false;
    }

    /** True only for the call that wrote it: a session's outcome, and so its report, is recorded once. */
    private static boolean writeOutcome(File game, String outcome) {
        synchronized (OUTCOME_LOCK) {
            if (DiagnosticLog.hasOutcome(DiagnosticLog.tail(game))) return false;
            try {
                DiagnosticLog.append(game, SessionOutcome.SOURCE, outcome);
                return true;
            } catch (IOException e) {
                Log.w(TAG, "cannot write the outcome of " + game.getName(), e);
                return false;
            }
        }
    }

    /**
     * Share Device Diagnostics: the run's report, queued with its outcome; with sharing off nothing is queued. The run's
     * summary is removed either way.
     */
    private void queueReport(File game, long started, SessionOutcome.Exit exit, boolean clean, String gameResult,
                             long seconds, Display display) {
        File statsFile = SessionStats.fileFor(getFilesDir(), game.getName());
        SessionStats stats = SessionStats.read(statsFile);
        try {
            if (!BuildConfig.DCP_ANDROID_GPU || !NativeBridge.nativeShareDeviceDiagnostics(gamePath())) {
                NativeWorkerService.mark(log, "device diagnostics: report of " + game.getName()
                        + " skipped (Share Device Diagnostics is off)");
                return;
            }
            String outcome = DeviceReport.outcome(exit, clean, gameResult, stats != null ? stats.freezes : 0);
            File record = new File(new File(gamePath(), "user"), DeviceReport.GPU_RECORD);
            String id = DeviceReport.newId();
            String json = DeviceReport.json(id, System.currentTimeMillis(),
                    DeviceReport.device(DeviceFacts.values(this, display)),
                    DeviceReport.graphics(DeviceReport.gpuRecord(record, started), stats),
                    DeviceReport.game(stats, BuildConfig.DCP_BUILD_FINGERPRINT,
                            DeviceReport.fexVersion(NativeBridge.nativeBuildInfo())),
                    DeviceReport.session(outcome, exit, stats, seconds));
            DeviceReport.queue(getFilesDir(), id, json);
            NativeWorkerService.mark(log, "device diagnostics: report of " + game.getName() + " queued (" + outcome + ")");
        } catch (IOException | RuntimeException | UnsatisfiedLinkError e) {
            NativeWorkerService.mark(log, "device diagnostics: report of " + game.getName() + " not queued (" + e + ")");
        } finally {
            if (statsFile.isFile() && !statsFile.delete()) Log.w(TAG, "cannot remove " + statsFile.getName());
            File dir = statsFile.getParentFile();
            if (dir != null) SessionStats.trim(dir);
        }
    }

    private void sendReports() {
        if (!BuildConfig.DCP_ANDROID_GPU) return;
        try {
            NativeBridge.nativeSendDeviceReports(gamePath());
        } catch (UnsatisfiedLinkError e) {
            Log.w(TAG, "device diagnostics: no sender in this build", e);
        }
    }

    /**
     * Game sessions that ended while this process was gone (the whole app was ended, or the launcher was recreated)
     * get their outcome now; a session whose process has no exit record yet is still running and is left alone.
     */
    private void recoverOutcomes() {
        File dir = logDir();
        Display display = getDisplay();
        new Thread(() -> {
            int looked = 0;
            for (File game : DiagnosticLog.sessions(dir)) {
                if (++looked > RECOVERED_SESSIONS) break;
                String head = DiagnosticLog.head(game);
                if (!DiagnosticLog.isGameSession(head) || DiagnosticLog.hasOutcome(DiagnosticLog.tail(game))) continue;
                long started = DiagnosticLog.startedAt(head);
                SessionOutcome.Exit exit = findExit(DiagnosticLog.pid(head), started);
                if (exit == null) continue;
                long seconds = started > 0 && exit.timestamp > started ? (exit.timestamp - started) / 1000 : -1;
                String result = "unknown (the launcher was not running when the game ended)";
                settleDriver(new DriverHealth.Ending(exit.pid, exit.reason != SessionOutcome.REASON_EXIT_SELF
                        || exit.status != 0, SessionOutcome.killed(exit), endingText(result, exit)));
                if (writeOutcome(game, SessionOutcome.format(game.getName(), exit, false, result, seconds)))
                    queueReport(game, started, exit, false, result, seconds, display);
            }
            settleDriver(null);
            sendReports();
            LogCopies.all(this);
        }, "dcp-session-recovery").start();
    }

    /** The newest exit record of the game's process: by pid when the game logged it, else the first ":native" exit. */
    private SessionOutcome.Exit findExit(int pid, long started) {
        ActivityManager manager = getSystemService(ActivityManager.class);
        if (manager == null) return null;
        List<ApplicationExitInfo> records;
        try {
            records = manager.getHistoricalProcessExitReasons(getPackageName(), pid, MOST_EXIT_RECORDS);
        } catch (RuntimeException e) {
            return null;
        }
        for (ApplicationExitInfo info : records) {
            if (info.getTimestamp() < started) continue;
            if (pid > 0 ? info.getPid() != pid : !info.getProcessName().endsWith(NATIVE_PROCESS)) continue;
            return exit(info);
        }
        return null;
    }

    private static SessionOutcome.Exit exit(ApplicationExitInfo info) {
        SessionOutcome.Exit exit = new SessionOutcome.Exit();
        exit.pid = info.getPid();
        exit.reason = info.getReason();
        exit.status = info.getStatus();
        exit.timestamp = info.getTimestamp();
        exit.pssKb = info.getPss();
        exit.rssKb = info.getRss();
        exit.description = info.getDescription() == null ? "" : info.getDescription();
        if (exit.reason == SessionOutcome.REASON_CRASH_NATIVE || exit.reason == SessionOutcome.REASON_ANR) {
            int most = exit.reason == SessionOutcome.REASON_ANR ? SessionOutcome.MOST_TRACE_BYTES * 2
                    : SessionOutcome.MOST_TOMBSTONE_BYTES;
            try (InputStream in = info.getTraceInputStream()) {
                if (in != null) exit.trace = SessionOutcome.readAll(in, most);
            } catch (IOException | RuntimeException e) {
                exit.trace = null;
            }
        }
        return exit;
    }

    private void openTools() {
        gameBeforeTools = activeGame();
        NativeWorkerService.mark(log, "launcher: opening the recovery tools");
        startActivityForResult(new Intent(this, DevLauncherActivity.class).putExtra(DevLauncherActivity.EXTRA_SETUP, true),
                REQUEST_TOOLS);
    }

    private String activeGame() {
        try {
            return NativeBridge.nativeActiveGame(gamePath());
        } catch (UnsatisfiedLinkError e) {
            return "";
        }
    }

    /** The launcher reads the installed game as it opens: one the tools installed or replaced reopens it. */
    private void toolsClosed() {
        String now = activeGame();
        if (!ready || now.equals(gameBeforeTools)) return;
        NativeWorkerService.mark(log, "launcher: the installed game changed in the recovery tools");
        if (running) {
            restartAfterTools = true;
            NativeBridge.nativeLauncherQuit();
        } else {
            startLauncher();
        }
    }

    private void pollAndroidAction() {
        int action = NativeBridge.nativeLauncherAndroidAction();
        if (action == NativeBridge.LAUNCHER_ACTION_IMPORT_PKG) {
            pick(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"),
                    REQUEST_PICK_PACKAGE);
        } else if (action == NativeBridge.LAUNCHER_ACTION_IMPORT_FOLDER) {
            pick(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), REQUEST_PICK_FOLDER);
        } else if (action == NativeBridge.LAUNCHER_ACTION_RECOVERY) {
            openTools();
        }
        GameImporter importer = copying;
        if (importer != null && NativeBridge.nativeLauncherPickCancelRequested()) importer.cancel();
        String storage = NativeBridge.nativeLauncherTakeStorageRequest();
        if (storage != null) storageRequest(storage);
        screenOn(copying != null || NativeBridge.nativeLauncherBusy());
        openRequestedLink();
        String driver = NativeBridge.nativeLauncherTakeDriverCommand();
        if (driver != null) driverCommand(driver);
    }

    /** The GPU Driver section: the picker opens here, everything else runs off the UI thread. */
    private void driverCommand(String command) {
        NativeWorkerService.mark(log, "launcher: GPU driver command " + command);
        if (!command.equals("import")) {
            copier.execute(() -> {
                try {
                    driverResult(true, VulkanDriverStore.command(this, command));
                } catch (IOException | RuntimeException | LinkageError e) {
                    driverResult(false, e.getMessage());
                }
            });
            return;
        }
        try {
            startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
                    .setType("*/*"), REQUEST_PICK_DRIVER);
        } catch (ActivityNotFoundException e) {
            driverResult(false, "No file picker is available on this device.");
        }
    }

    private void importDriver(Uri uri) {
        try {
            DriverPackage.Installed pkg = VulkanDriverStore.importPackage(this, uri);
            NativeWorkerService.mark(log, "Vulkan driver: imported " + pkg.name + " " + pkg.version + " ("
                    + pkg.family().key + ", " + pkg.library + ", package sha256 " + pkg.packageSha() + ")");
            driverResult(true, "Driver imported: " + pkg.name + " " + pkg.version + ".", pkg.id());
        } catch (DriverPackage.Rejected e) {
            NativeWorkerService.mark(log, "Vulkan driver: import refused (" + e.failure + "): " + e.getMessage());
            driverResult(false, "The driver package was not imported: " + e.getMessage());
        }
    }

    /** Applies the choice again in this process, which never loads Vulkan, so the launcher shows the next start's driver. */
    private void driverResult(boolean ok, String message) {
        driverResult(ok, message, null);
    }

    private void driverResult(boolean ok, String message, String importedId) {
        String catalog = "";
        try {
            VulkanDriverStore.Applied applied = VulkanDriverStore.applied(this);
            catalog = DriverCatalog.withImport(applied.catalog, importedId);
            NativeWorkerService.mark(log, "Vulkan driver: " + applied.result);
        } catch (RuntimeException | UnsatisfiedLinkError e) {
            NativeWorkerService.mark(log, "Vulkan driver: catalog not refreshed (" + e + ")");
        }
        NativeBridge.nativeLauncherDriverResult(ok, message == null ? "" : message, catalog);
    }

    private void openRequestedLink() {
        String target = NativeBridge.nativeLauncherTakeLink();
        if (target == null || target.isEmpty()) return;
        boolean web = LinkTarget.isWebLink(target);
        NativeWorkerService.mark(log, "launcher: opening " + (web ? "a web link" : "an address that is not a web link"));
        if (linkError != null && linkError.isShowing()) linkError.dismiss();
        linkError = ExternalLink.open(this, target, AndroidText.of(gamePath()));
        if (linkError != null) NativeWorkerService.mark(log, "launcher: the link was not opened");
    }

    /** The system picker grants read access to the one document or folder chosen; no storage permission is needed. */
    private void pick(Intent intent, int request) {
        try {
            startActivityForResult(intent, request);
        } catch (ActivityNotFoundException e) {
            NativeBridge.nativeLauncherPickEnded(false, "No file picker is available on this device.");
        }
    }

    /** The launcher's installer reads the package through this descriptor; it is never copied. */
    private void pickedPackage(Uri uri) {
        try {
            ParcelFileDescriptor document = getContentResolver().openFileDescriptor(uri, "r");
            if (document == null) {
                NativeBridge.nativeLauncherPickEnded(false, "The selected package cannot be opened.");
                return;
            }
            long size = document.getStatSize();
            if (size < 0) {
                document.close();
                NativeBridge.nativeLauncherPickEnded(false, "The selected package can only be streamed by the app that"
                        + " offers it. Copy it to the device's storage and select it there.");
                return;
            }
            NativeWorkerService.mark(log, "launcher: package chosen with the Android picker, " + size + " bytes");
            NativeBridge.nativeLauncherPickPackage(document.detachFd());
            document.close();
        } catch (IOException | SecurityException e) {
            NativeWorkerService.mark(log, "launcher: the chosen package cannot be opened (" + e.getClass().getSimpleName() + ")");
            NativeBridge.nativeLauncherPickEnded(false, "The selected package cannot be opened.");
        }
    }

    /**
     * A folder has no path the installer can read. It is listed first for the Install Game confirmation, then copied
     * into the chosen game storage and installed from there.
     */
    private void pickedFolder(Uri tree) {
        GameImporter importer = new GameImporter(getContentResolver(), getFilesDir(), progress -> {});
        copying = importer;
        scanned = null;
        NativeBridge.nativeLauncherPickProgress(0, 0);
        NativeWorkerService.mark(log, "launcher: folder chosen with the Android picker, listing it");
        copier.execute(() -> {
            String[] failure = {""};
            GameImporter.Scanned folder = importer.scanFolder(tree, failure);
            copying = null;
            NativeWorkerService.mark(log, "launcher: folder listing " + (folder != null ? "ready, " + folder.payload
                    + " bytes" : failure[0].isEmpty() ? "cancelled" : "failed: " + failure[0]));
            if (folder == null) {
                NativeBridge.nativeLauncherPickEnded(failure[0].isEmpty(), failure[0]);
                return;
            }
            scanned = folder;
            NativeBridge.nativeLauncherPickFolderScanned(folder.sfo, folder.payload, folder.largest);
        });
    }

    private void copyScanned(GameImporter.Scanned folder, File root) {
        GameImporter importer = new GameImporter(getContentResolver(), getFilesDir(),
                progress -> NativeBridge.nativeLauncherPickProgress(progress.done(), progress.total()));
        copying = importer;
        NativeBridge.nativeLauncherPickProgress(0, folder.payload);
        NativeWorkerService.mark(log, "launcher: copying the chosen folder into the game storage");
        copier.execute(() -> {
            String[] failure = {""};
            File copy = importer.copyScanned(folder, root, failure);
            copying = null;
            NativeWorkerService.mark(log, "launcher: folder copy " + (copy != null ? "ready"
                    : failure[0].isEmpty() ? "cancelled" : "failed: " + failure[0]));
            if (copy != null) NativeBridge.nativeLauncherPickFolder(copy.getAbsolutePath());
            else NativeBridge.nativeLauncherPickEnded(failure[0].isEmpty(), failure[0]);
        });
    }

    /** Installing or moving the game keeps the screen on, so the system does not suspend the copy. */
    private void screenOn(boolean on) {
        if (on == keepScreenOn) return;
        keepScreenOn = on;
        if (on) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }

    private void show(String text) {
        message.setText(text);
        message.setVisibility(View.VISIBLE);
        recovery.setText(AndroidText.of(gamePath()).t("Open recovery tools"));
        recovery.setVisibility(View.VISIBLE);
        NativeWorkerService.mark(log, "launcher: " + text);
    }

    private void pollKeyboard() {
        if (!running) return;
        boolean wanted = NativeBridge.nativeLauncherWantsText()
                && SystemClock.elapsedRealtime() - keyboardHiddenAt >= KEYBOARD_HIDE_GRACE_MS;
        showKeyboard(wanted);
        pollAndroidAction();
        main.postDelayed(keyboardPoll, KEYBOARD_POLL_MS);
    }

    /** Hide keyboard and Back: the field's edit ends with what was typed kept, and its focus is released. */
    private void dismissKeyboard() {
        keyboardHiddenAt = SystemClock.elapsedRealtime();
        if (ready && running) NativeBridge.nativeLauncherHideKeyboard();
        showKeyboard(false);
    }

    private void showKeyboard(boolean show) {
        if (show == keyboardShown) return;
        keyboardShown = show;
        hideKeyboard.setText(AndroidText.of(gamePath()).t("Hide keyboard"));
        hideKeyboard.setVisibility(show ? View.VISIBLE : View.GONE);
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
        int phase = action == MotionEvent.ACTION_DOWN ? 4 : action == MotionEvent.ACTION_POINTER_DOWN ? 0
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

    /** Most gamepads send the D-pad as hat axes, not key events. */
    @Override
    public boolean onGenericMotionEvent(MotionEvent event) {
        if (!ready || !running || (event.getSource() & InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK
                || event.getAction() != MotionEvent.ACTION_MOVE) {
            return super.onGenericMotionEvent(event);
        }
        int x = padX.step(event.getAxisValue(MotionEvent.AXIS_HAT_X), event.getAxisValue(MotionEvent.AXIS_X));
        int y = padY.step(event.getAxisValue(MotionEvent.AXIS_HAT_Y), event.getAxisValue(MotionEvent.AXIS_Y));
        if (x != 0) NativeBridge.nativeLauncherKey(x < 0 ? NativeBridge.LAUNCHER_PAD_LEFT : NativeBridge.LAUNCHER_PAD_RIGHT);
        if (y != 0) NativeBridge.nativeLauncherKey(y < 0 ? NativeBridge.LAUNCHER_PAD_UP : NativeBridge.LAUNCHER_PAD_DOWN);
        return true;
    }

    /**
     * Back first hides the keyboard, keeping the text; otherwise it closes the launcher's open popup, as Escape does on
     * the desktop. It never ends the launcher: its Quit button does.
     */
    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        if (ready && running) {
            if (keyboardShown) dismissKeyboard();
            else NativeBridge.nativeLauncherBack();
            return;
        }
        super.onBackPressed();
    }

    @Override
    protected void onStart() {
        super.onStart();
        if (ready) NativeBridge.nativeAudioForeground(true);
    }

    @Override
    protected void onStop() {
        super.onStop();
        if (ready) NativeBridge.nativeAudioForeground(false);
        copyLogsInBackground();
    }

    @Override
    protected void onDestroy() {
        main.removeCallbacks(keyboardPoll);
        if (linkError != null) linkError.dismiss();
        GameImporter importer = copying;
        if (importer != null) importer.cancel();
        if (mediaRegistered) unregisterReceiver(mediaReceiver);
        mediaRegistered = false;
        copier.shutdown();
        lister.shutdown();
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
