// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.AlertDialog;
import android.content.Intent;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;

/**
 * Recovery tools and, without the video core, the development screen. Packages with the video core open the launcher
 * (LauncherActivity) instead, which installs the game itself and opens this screen only for Recovery tools. This process never
 * loads libdcp_android.so: every native operation runs in the ":native" worker process (NativeWorkerService,
 * VulkanSmokeActivity), so a crash there is reported here and the next operation can still run.
 */
public final class DevLauncherActivity extends Activity {
    static final String EXTRA_SETUP = "setup";
    private static final String TAG = "DCP";
    private static final int REQUEST_EXPORT = 1;
    private static final int REQUEST_IMPORT_PKG = 2;
    private static final int REQUEST_SMOKE = 3;
    private static final int REQUEST_IMPORT_FOLDER = 4;
    private static final int REQUEST_IMPORT_PREPARED = 5;
    private static final int REQUEST_BENCHMARK_PKG = 6;
    private static final int REQUEST_GAME = 7;
    private static final int REQUEST_DRIVER = 8;
    private static final int PREVIOUS_LOGS_EXPORTED = 3;
    private static final long LOGCAT_TIMEOUT_S = 5;
    private static final long GAME_INFO_RETRY_MS = 250;
    private static final int GAME_INFO_RETRIES = 40;

    private final Handler main = new Handler(Looper.getMainLooper());
    private final ExecutorService exporter = Executors.newSingleThreadExecutor();
    private final List<Button> actions = new ArrayList<>();
    private final List<Button> gameActions = new ArrayList<>();
    private final Runnable tick = this::refreshControls;
    private NativeWorker worker;
    private TextView details;
    private TextView status;
    private TextView driverView;
    private TextView installView;
    private Button cancel;
    private InstallProgress installProgress;
    private String installOp = "";
    private long installStartedAt;
    private File logDir;
    private File sessionLog;
    private String logError = "";
    private String facts = "";
    private ExecutionEnvironment.Kind environment = ExecutionEnvironment.Kind.UNKNOWN;
    private AndroidText text = AndroidText.ENGLISH;
    private long smokeStartedAt;
    private long gameStartedAt;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (BuildConfig.DCP_ANDROID_GPU && !getIntent().getBooleanExtra(EXTRA_SETUP, false)) {
            startActivity(new Intent(this, LauncherActivity.class));
            finish();
            return;
        }
        logDir = new File(getFilesDir(), "logs");
        try {
            sessionLog = DiagnosticLog.openSession(logDir);
        } catch (IOException e) {
            logError = "session log not created: " + e.getMessage();
            Log.e(TAG, logError, e);
        }
        worker = new NativeWorker(this);
        String abi = BuildConfig.DCP_NATIVE_ABI;
        String vmArch = System.getProperty("os.arch");
        int exeMachine = ExecutionEnvironment.elfMachine(new File("/proc/self/exe"));
        environment = ExecutionEnvironment.classify(abi, vmArch, exeMachine);
        facts = "Dragon's Crown Pro PC " + BuildConfig.VERSION_NAME + " (Android " + abi + ", experimental)\n"
                + "build: " + BuildConfig.DCP_BUILD_FINGERPRINT + "\n"
                + "package: " + getPackageName() + "\n"
                + "session log: " + (sessionLog != null ? sessionLog.getName() : logError) + "\n"
                + ExecutionEnvironment.report(abi, vmArch, exeMachine)
                + javaDeviceInfo();
        record("launcher started; no native code runs until a button is used\n" + facts);
        record(NativeWorker.exitHistory(this, 5));

        ScrollView scroll = new ScrollView(this);
        LinearLayout column = new LinearLayout(this);
        column.setOrientation(LinearLayout.VERTICAL);
        int pad = (int) (12 * getResources().getDisplayMetrics().density);
        column.setPadding(pad, pad, pad, pad);
        scroll.addView(column);

        if (BuildConfig.DCP_ANDROID_GPU) {
            recoveryControls(column);
        } else {
            developmentControls(column);
        }
        setContentView(scroll);
        refreshControls();
    }

    /** Packages with the video core: what the launcher cannot do for itself, in the launcher's language. */
    private void recoveryControls(LinearLayout column) {
        text = AndroidText.of(gamePath());
        TextView title = new TextView(this);
        title.setText(text.t("Recovery tools"));
        title.setTextSize(20);
        column.addView(title);
        TextView about = new TextView(this);
        about.setText(text.t("Check and diagnose the game outside the launcher. Each action runs in a separate process."));
        column.addView(about);
        status = monospace(column);
        installView = monospace(column);
        installView.setVisibility(View.GONE);
        cancel = addButton(column, text.t("Cancel the running operation"), v -> cancelRunning());
        addAction(column, text.t("Installed game information"), v -> runNative(NativeOperation.OP_GAME_INFO, gamePath()));
        addGameAction(column, text.t("Check installed game"), v -> runNative(NativeOperation.OP_GAME_CHECK, gamePath()));
        addAction(column, text.t("Device diagnostics"), v -> runNative(NativeOperation.OP_DEVICE, getFilesDir().getAbsolutePath()));
        addAction(column, text.t("Vulkan capability report"), v -> runNative(NativeOperation.OP_VULKAN, ""));
        addButton(column, text.t("Export diagnostic log"), v -> exportLog());
        addLogCopySwitch(column);
        addButton(column, text.t("Back to the launcher"), v -> finish());
        details = monospace(column);
        monospace(column).setText(facts);
    }

    /** Off by default: other apps that open Downloads can read the copy. */
    private void addLogCopySwitch(LinearLayout column) {
        Button button = addButton(column, "", null);
        showLogCopy(button);
        button.setOnClickListener(v -> {
            boolean on = !LogCopies.downloadEnabled(this);
            button.setEnabled(false);
            exporter.execute(() -> {
                try {
                    LogCopies.setDownload(getApplicationContext(), on);
                } catch (IOException | RuntimeException e) {
                    Log.w("DCP", "log copy switch", e);
                }
                main.post(() -> {
                    showLogCopy(button);
                    button.setEnabled(true);
                });
            });
        });
        TextView note = new TextView(this);
        note.setText(text.t("While on, a filtered copy of the session logs is kept in Download/DragonsCrownProPC/Logs "
                + "for collecting over USB; return to the launcher to fill it. Other apps that open Downloads can read it."));
        column.addView(note);
    }

    private void showLogCopy(Button button) {
        button.setText(text.t("Log copy for USB (Download)") + ": " + text.t(LogCopies.downloadEnabled(this) ? "On" : "Off"));
    }

    /** Packages without the video core: the development screen, the only one they have. */
    private void developmentControls(LinearLayout column) {
        TextView title = new TextView(this);
        title.setText("Dragon's Crown Pro PC\nAndroid development build (experimental)");
        title.setTextSize(20);
        column.addView(title);
        if (environment == ExecutionEnvironment.Kind.ARM64_TRANSLATED) {
            TextView warning = monospace(column);
            warning.setTextColor(0xFFFFB300);
            warning.setText("This ARM64 package runs through the system's ARM translator on an x86-64 CPU.\n"
                    + "FEXCore inside a translator is unsupported (it crashed on BlueStacks). Install the x86-64"
                    + " development package (tools/build-android.ps1 -Abi x86_64) on this system.");
        }
        monospace(column).setText(facts);
        status = monospace(column);
        installView = monospace(column);
        installView.setVisibility(View.GONE);
        cancel = addButton(column, "Cancel the running operation", v -> cancelRunning());

        addAction(column, "Device diagnostics", v -> runNative(NativeOperation.OP_DEVICE, getFilesDir().getAbsolutePath()));
        addAction(column, "Initialize CPU backend", v -> confirmCpu(NativeOperation.OP_CPU_INIT));
        addAction(column, "Run CPU self-test", v -> confirmCpu(NativeOperation.OP_SELF_TEST));
        addAction(column, "Run guest memory self-test", v -> confirmCpu(NativeOperation.OP_MEMORY_SELF_TEST));
        driverView = monospace(column);
        addAction(column, "Vulkan driver: change (Auto / Turnip / PanVK / system)", v -> chooseDriver());
        addAction(column, "Import Vulkan driver package (.zip)", v -> pickDriver());
        addAction(column, "Vulkan capability report", v -> runNative(NativeOperation.OP_VULKAN, ""));
        addAction(column, "Vulkan smoke test (opens a full-screen surface)", v -> startSmokeTest());
        addAction(column, "Import PKG", v -> pickPackage());
        addAction(column, "Import Game Folder (extracted PS4 game)", v -> pickFolder(REQUEST_IMPORT_FOLDER));
        addAction(column, "Import Prepared Game (desktop installation, development)", v -> pickFolder(REQUEST_IMPORT_PREPARED));
        addAction(column, "Installer Storage Benchmark", v -> runNative(NativeOperation.OP_STORAGE_BENCHMARK, gamePath()));
        addAction(column, "PKG Extraction Benchmark", v -> pickBenchmarkPackage());
        addAction(column, "Installed Game Information", v -> runNative(NativeOperation.OP_GAME_INFO, gamePath()));
        addGameAction(column, "Check Imported Game", v -> runNative(NativeOperation.OP_GAME_CHECK, gamePath()));
        addGameAction(column, "Loader Check (loads, never runs the game)", v -> runNative(NativeOperation.OP_GAME_LOAD_CHECK, gamePath()));
        addGameAction(column, "Boot game", v -> bootGame());
        addButton(column, "Export diagnostic log", v -> exportLog());
        details = monospace(column);
        details.setText("Ready. Each button runs one operation; native ones run in a separate process.");
        refreshDriver();
    }

    private void refreshDriver() {
        if (driverView != null) driverView.setText(VulkanDriverStore.summary(this));
    }

    /** The launcher's choices; an explicit driver never falls back unless it failed at an earlier start. */
    private void chooseDriver() {
        if (busy()) return;
        List<DriverPackage.Installed> imported = VulkanDriverStore.installed(this);
        String newest = imported.isEmpty() ? "" : imported.get(0).id();
        List<String> keys = new ArrayList<>(java.util.Arrays.asList(DriverSelection.AUTO, DriverSelection.TURNIP,
                DriverSelection.TURNIP_LEGACY, DriverSelection.SYSTEM, DriverSelection.CUSTOM));
        List<String> ids = new ArrayList<>(java.util.Arrays.asList("", "", "", "", newest));
        List<String> names = new ArrayList<>(java.util.Arrays.asList("Auto: bundled Turnip on supported Adreno, otherwise the system driver",
                "Bundled Turnip (no fallback)", "Bundled Turnip Legacy (no fallback)", "System (vendor) Vulkan driver",
                imported.isEmpty() ? "Imported driver (none imported)" : "Imported driver: " + imported.get(0).name));
        for (DriverPackage.Pin pin : VulkanDriverStore.pins(this)) {
            if (!pin.role.equals("extra")) continue;
            keys.add(DriverSelection.EXTRA);
            ids.add(pin.id);
            names.add("Bundled " + pin.name + " " + pin.version + (pin.experimental ? " (experimental)" : "") + " (no fallback)");
        }
        String[] labels = names.toArray(new String[0]);
        new AlertDialog.Builder(this).setTitle("Vulkan driver").setItems(labels, (dialog, which) -> {
            try {
                VulkanDriverStore.select(this, keys.get(which), ids.get(which));
                int retired = worker.retireIdle();
                record("Vulkan driver selection: " + keys.get(which) + " " + ids.get(which)
                        + (retired > 0 ? " (worker process " + retired + " retired)" : ""));
            } catch (IOException e) {
                details.setText("Vulkan driver: the selection was not saved: " + e.getMessage());
            }
            refreshDriver();
        }).show();
    }

    private void pickDriver() {
        if (busy()) return;
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        startActivityForResult(intent, REQUEST_DRIVER);
    }

    private void importDriver(Uri uri) {
        details.setText("Import Vulkan driver package: validating...");
        exporter.execute(() -> {
            String text;
            try {
                DriverPackage.Installed pkg = VulkanDriverStore.importPackage(this, uri);
                text = "imported " + pkg.name + " " + pkg.version + " (" + pkg.family().key + ", " + pkg.library
                        + ")\npackage SHA-256 " + pkg.packageSha() + "\nIt is used when the imported driver is chosen;"
                        + " check it with the Vulkan capability report.";
            } catch (DriverPackage.Rejected e) {
                text = "REJECTED (" + e.failure + "): " + e.getMessage() + "\nNothing was installed.";
            }
            final String result = text;
            main.post(() -> {
                int retired = worker.retireIdle();
                record("Import Vulkan driver package: " + result + (retired > 0 ? " (worker process " + retired + " retired)" : ""));
                details.setText("Import Vulkan driver package: " + result);
                refreshDriver();
            });
        });
    }

    @Override
    protected void onDestroy() {
        main.removeCallbacksAndMessages(null);
        exporter.shutdown();
        super.onDestroy();
    }

    private TextView monospace(LinearLayout column) {
        TextView view = new TextView(this);
        view.setTypeface(Typeface.MONOSPACE);
        view.setTextSize(12);
        view.setTextIsSelectable(true);
        column.addView(view);
        return view;
    }

    private Button addButton(LinearLayout column, String label, View.OnClickListener listener) {
        Button button = new Button(this);
        button.setText(label);
        button.setAllCaps(false);
        button.setOnClickListener(listener);
        column.addView(button);
        return button;
    }

    /** A button that starts an operation: disabled while another one runs. */
    private void addAction(LinearLayout column, String label, View.OnClickListener listener) {
        actions.add(addButton(column, label, listener));
    }

    /** An action on the installed game: enabled once a build is installed. */
    private void addGameAction(LinearLayout column, String label, View.OnClickListener listener) {
        gameActions.add(addButton(column, label, listener));
    }

    private boolean busy() {
        return worker.busy();
    }

    /** Shows the running operation and its elapsed time; re-enables the buttons once nothing runs. */
    private void refreshControls() {
        main.removeCallbacks(tick);
        boolean busy = busy();
        String running = worker.status();
        status.setText(running.isEmpty() ? this.text.t("Idle") : running);
        cancel.setEnabled(busy && !running.startsWith("Replacing"));
        cancel.setText(this.text.t(running.startsWith("Cancelling") ? "Stop the operation now" : "Cancel the running operation"));
        for (Button button : actions) button.setEnabled(!busy);
        String storage = gameStorageRoot();
        boolean installed = !storage.isEmpty() && InstallSource.hasInstalledBuild(new File(storage));
        for (Button button : gameActions) button.setEnabled(!busy && installed);
        if (installProgress != null) {
            installView.setText(installProgress.text(installOp, SystemClock.elapsedRealtime() - installStartedAt, text));
        }
        if (busy) main.postDelayed(tick, 1000);
    }

    private void cancelRunning() {
        if (worker.busy()) {
            record("cancel requested for the running native operation");
            worker.cancel();
        }
        refreshControls();
    }

    private String gamePath() {
        return GameImporter.gameDir(getFilesDir()).getAbsolutePath();
    }

    /** Where prepared/ and image/ are (Game Storage may be an SD card); "" while that storage is absent. */
    private String gameStorageRoot() {
        try {
            return NativeBridge.nativeGameStorageRoot(gamePath());
        } catch (UnsatisfiedLinkError e) {
            return gamePath();
        }
    }

    private String javaDeviceInfo() {
        StringBuilder text = new StringBuilder();
        text.append("device: ").append(Build.MANUFACTURER).append(' ').append(Build.MODEL)
                .append(" (").append(Build.DEVICE).append(")\n");
        text.append("android: ").append(Build.VERSION.RELEASE).append(" (API ").append(Build.VERSION.SDK_INT).append(")\n");
        text.append("supported abis: ").append(String.join(", ", Build.SUPPORTED_ABIS)).append('\n');
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            text.append("soc: ").append(Build.SOC_MANUFACTURER).append(' ').append(Build.SOC_MODEL).append('\n');
        }
        text.append("board/hardware: ").append(Build.BOARD).append(" / ").append(Build.HARDWARE).append('\n');
        ActivityManager am = getSystemService(ActivityManager.class);
        if (am != null) {
            ActivityManager.MemoryInfo info = new ActivityManager.MemoryInfo();
            am.getMemoryInfo(info);
            text.append("memory (ActivityManager): ").append(info.availMem >> 20).append(" MiB available of ")
                    .append(info.totalMem >> 20).append(" MiB, low-memory threshold ").append(info.threshold >> 20)
                    .append(" MiB, large heap ").append(am.getLargeMemoryClass()).append(" MiB\n");
        }
        return text.toString();
    }

    /** Session log and logcat; the session log write is immediate, so it survives a later crash. */
    private void record(String text) {
        Log.i(TAG, text);
        if (sessionLog == null) return;
        try {
            DiagnosticLog.append(sessionLog, "launcher", text);
        } catch (IOException e) {
            Log.w(TAG, "cannot write the session log", e);
        }
    }

    private void show(String name, String text) {
        details.setText(name + "\n" + text);
        record(name + "\n" + text);
    }

    private String logPath() {
        return sessionLog != null ? sessionLog.getAbsolutePath() : "";
    }

    private void confirmCpu(String op) {
        if (environment != ExecutionEnvironment.Kind.ARM64_TRANSLATED) {
            runNative(op, "");
            return;
        }
        new AlertDialog.Builder(this)
                .setTitle(op)
                .setMessage("This system translates ARM64 code. Initializing FEXCore here is unsupported and is expected"
                        + " to crash the native worker process (the launcher keeps running). Run it anyway?")
                .setPositiveButton("Run anyway", (d, w) -> runNative(op, ""))
                .setNegativeButton("Cancel", null)
                .show();
    }

    private void runNative(String op, String arg) {
        runNative(op, arg, null);
    }

    /** {@code then} runs on the main thread after the operation ended, however it ended. */
    private void runNative(String op, String arg, Runnable then) {
        if (busy()) {
            details.setText(op + ": wait for the running operation to finish");
            return;
        }
        record("requesting " + op + " from the native worker process");
        details.setText(op + ": running in the native worker process…");
        worker.run(op, logPath(), arg, (name, outcome, text) -> {
            if (outcome == NativeOperation.Outcome.COMPLETED) show(name, text);
            else show(name, outcome.name() + ": " + text);
            if (outcome == NativeOperation.Outcome.WORKER_ENDED) reportWorkerExit(name, worker.startedAt());
            refreshControls();
            if (then != null) then.run();
        });
        refreshControls();
    }

    /** After an install, however it ended; a stopped worker is first replaced, which keeps the launcher busy briefly. */
    private void refreshGameInfoWhenIdle(Runnable then, int attemptsLeft) {
        if (busy()) {
            if (attemptsLeft > 0) main.postDelayed(() -> refreshGameInfoWhenIdle(then, attemptsLeft - 1), GAME_INFO_RETRY_MS);
            return;
        }
        runNative(NativeOperation.OP_GAME_INFO, gamePath(), then);
    }

    /** Reinstall runs the whole installation again; the installed build stays until the new one is ready. */
    private void offerReinstall(Uri uri, String build) {
        if (isFinishing() || isDestroyed() || busy()) return;
        String name = build.isEmpty() ? text.t("This build") : build;
        new AlertDialog.Builder(this)
                .setTitle(text.t("Already installed"))
                .setMessage(String.format(Locale.ROOT, text.t("%s is already installed and ready.\n\nReinstall extracts and"
                        + " prepares the whole package again, which takes several minutes. The current installation stays"
                        + " in place until the new one is complete and verified; a failed or cancelled reinstall leaves"
                        + " it unchanged."), name))
                .setPositiveButton(text.t("Reinstall"), (d, w) -> {
                    record("reinstall confirmed for " + name);
                    install(NativeOperation.OP_REINSTALL_PKG, uri);
                })
                .setNegativeButton(text.t("Keep the installation"), null)
                .show();
    }

    /** The system records a worker's exit asynchronously; look it up shortly after the failure. */
    private void reportWorkerExit(String op, long since) {
        main.postDelayed(() -> {
            String exit = NativeWorker.lastWorkerExit(this, since);
            String text = op + ": " + (exit != null ? "worker exit recorded by the system: " + exit
                    : "no worker exit recorded by the system yet (Export diagnostic log includes the history)");
            record(text);
            details.append("\n" + text);
        }, 1500);
    }

    /** With the video core the boot needs a screen of its own; without it, it runs in the worker service. */
    private void bootGame() {
        if (!BuildConfig.DCP_ANDROID_GPU) {
            runNative(NativeOperation.OP_GAME_BOOT, gamePath());
            return;
        }
        if (busy()) {
            details.setText(NativeOperation.OP_GAME_BOOT + ": wait for the running operation to finish");
            return;
        }
        record("starting the game screen in the native worker process");
        gameStartedAt = System.currentTimeMillis();
        startActivityForResult(new Intent(this, GameActivity.class).putExtra(GameActivity.EXTRA_LOG, logPath())
                .putExtra(GameActivity.EXTRA_GAME, gamePath()), REQUEST_GAME);
    }

    private void startSmokeTest() {
        if (busy()) {
            details.setText("Vulkan smoke test: wait for the running operation to finish");
            return;
        }
        record("starting the Vulkan smoke test in the native worker process");
        smokeStartedAt = System.currentTimeMillis();
        startActivityForResult(new Intent(this, VulkanSmokeActivity.class).putExtra(VulkanSmokeActivity.EXTRA_LOG, logPath()),
                REQUEST_SMOKE);
    }

    /** The picker grants read access to the one chosen document or tree; the app asks for no storage permission. */
    private void pickPackage() {
        if (busy()) return;
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        startActivityForResult(intent, REQUEST_IMPORT_PKG);
    }

    private void pickBenchmarkPackage() {
        if (busy()) return;
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        startActivityForResult(intent, REQUEST_BENCHMARK_PKG);
    }

    private void pickFolder(int request) {
        if (busy()) return;
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), request);
    }

    private void exportLog() {
        Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("text/plain");
        intent.putExtra(Intent.EXTRA_TITLE, "dcp-android-diagnostics.txt");
        startActivityForResult(intent, REQUEST_EXPORT);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == REQUEST_SMOKE) {
            String text = data != null ? data.getStringExtra(VulkanSmokeActivity.EXTRA_RESULT) : null;
            if (result == RESULT_OK && text != null) {
                show("Vulkan smoke test", text);
            } else {
                show("Vulkan smoke test", "FAILED: ended without a result (the native worker process may have crashed)");
                reportWorkerExit("Vulkan smoke test", smokeStartedAt);
            }
            return;
        }
        if (request == REQUEST_GAME) {
            String text = data != null ? data.getStringExtra(GameActivity.EXTRA_RESULT) : null;
            if (result == RESULT_OK && text != null) {
                show(NativeOperation.OP_GAME_BOOT, text);
            } else {
                show(NativeOperation.OP_GAME_BOOT, "ended without a result (the native worker process ended)");
                reportWorkerExit(NativeOperation.OP_GAME_BOOT, gameStartedAt);
            }
            return;
        }
        if (result != RESULT_OK || data == null || data.getData() == null) {
            if (request == REQUEST_EXPORT) details.setText("Export diagnostic log: cancelled, nothing written");
            return;
        }
        Uri uri = data.getData();
        if (request == REQUEST_EXPORT) {
            writeExport(uri);
        } else if (request == REQUEST_DRIVER) {
            importDriver(uri);
        } else if (request == REQUEST_IMPORT_PKG) {
            install(NativeOperation.OP_IMPORT_PKG, uri);
        } else if (request == REQUEST_IMPORT_FOLDER) {
            install(NativeOperation.OP_IMPORT_FOLDER, uri);
        } else if (request == REQUEST_IMPORT_PREPARED) {
            install(NativeOperation.OP_IMPORT_PREPARED, uri);
        } else if (request == REQUEST_BENCHMARK_PKG) {
            runBenchmarkPkg(uri);
        }
    }

    private void runBenchmarkPkg(Uri uri) {
        if (busy()) {
            details.setText(NativeOperation.OP_PKG_BENCHMARK + ": wait for the running operation to finish");
            return;
        }
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        record("requesting " + NativeOperation.OP_PKG_BENCHMARK + " from the native worker process");
        details.setText(NativeOperation.OP_PKG_BENCHMARK + ": running in the native worker process…");
        worker.run(NativeOperation.OP_PKG_BENCHMARK, logPath(), gamePath(), uri.toString(), (name, outcome, text) -> {
            getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            if (outcome == NativeOperation.Outcome.COMPLETED) show(name, text);
            else show(name, outcome.name() + ": " + text);
            if (outcome == NativeOperation.Outcome.WORKER_ENDED) reportWorkerExit(name, worker.startedAt());
            refreshControls();
        });
        refreshControls();
    }

    /** Runs in the worker process with no deadline; on success the installed game is described and can be checked. */
    private void install(String op, Uri uri) {
        if (busy()) {
            details.setText(op + ": wait for the running operation to finish");
            return;
        }
        installOp = op;
        installProgress = new InstallProgress();
        installStartedAt = SystemClock.elapsedRealtime();
        installView.setVisibility(View.VISIBLE);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        record("requesting " + op + " from the native worker process");
        details.setText(op + ": running in the native worker process…");
        worker.run(op, logPath(), gamePath(), uri.toString(), new NativeWorker.Callback() {
            @Override
            public void done(String name, NativeOperation.Outcome outcome, String text) {
                getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                installView.setText(InstallProgress.finished(name, NativeOperation.installHeadline(outcome, text,
                        DevLauncherActivity.this.text), SystemClock.elapsedRealtime() - installStartedAt,
                        DevLauncherActivity.this.text));
                installProgress = null;
                if (outcome == NativeOperation.Outcome.COMPLETED) {
                    int end = text.indexOf('\n');
                    String result = end < 0 ? text : text.substring(0, end);
                    show(name, "Result: " + result + "\n" + (end < 0 ? "" : text.substring(end + 1)));
                } else {
                    show(name, outcome.name() + ": " + text + "\nthe previous installation is unchanged");
                }
                if (outcome == NativeOperation.Outcome.WORKER_ENDED) reportWorkerExit(name, worker.startedAt());
                refreshControls();
                String build = outcome == NativeOperation.Outcome.COMPLETED ? NativeOperation.alreadyInstalledBuild(text) : "";
                boolean already = outcome == NativeOperation.Outcome.COMPLETED
                        && NativeOperation.RESULT_ALREADY_INSTALLED.equals(NativeOperation.firstLine(text));
                Runnable then = already && op.equals(NativeOperation.OP_IMPORT_PKG) ? () -> offerReinstall(uri, build) : null;
                refreshGameInfoWhenIdle(then, GAME_INFO_RETRIES);
            }

            @Override
            public void progress(String name, InstallProgress progress) {
                if (installProgress == null) return;
                installProgress = progress;
                installView.setText(progress.text(name, SystemClock.elapsedRealtime() - installStartedAt,
                        DevLauncherActivity.this.text));
            }
        });
        refreshControls();
    }

    /** Independent of the native worker: works before any native operation and after a worker crash. */
    private void writeExport(Uri uri) {
        record("BEGIN export of the diagnostic log");
        details.setText("Export diagnostic log: writing…");
        String header = "== Dragon's Crown Pro PC Android diagnostics ==\n" + facts
                + "native worker: " + (worker.busy() ? "running an operation" : "idle") + "\n";
        exporter.execute(() -> {
            String text;
            try (OutputStream out = getContentResolver().openOutputStream(uri, "w")) {
                if (out == null) throw new IOException("the destination cannot be opened for writing");
                long written = DiagnosticLog.export(logDir, sessionLog,
                        header + NativeWorker.exitHistory(this, 10), PREVIOUS_LOGS_EXPORTED, out);
                written += DiagnosticLog.write(out, "\n== logcat (this app only) ==\n" + logcat());
                out.flush();
                if (written <= 0) throw new IOException("nothing was written");
                text = "written: " + written + " bytes";
            } catch (Throwable t) {
                text = "FAILED: " + t.getMessage() + " (the destination file may be empty)";
                Log.e(TAG, "export", t);
            }
            String done = text;
            main.post(() -> show("Export diagnostic log", done));
        });
    }

    /** This app's logcat buffers; an app can read only its own entries. Bounded in time and lines. */
    private static String logcat() {
        java.lang.Process process = null;
        try {
            process = new ProcessBuilder("logcat", "-d", "-v", "threadtime", "-t", "3000").redirectErrorStream(true).start();
            StringBuilder text = new StringBuilder();
            java.lang.Process running = process;
            Thread reader = new Thread(() -> {
                try (InputStream in = running.getInputStream()) {
                    byte[] buffer = new byte[16384];
                    for (int n; (n = in.read(buffer)) > 0; ) {
                        synchronized (text) {
                            text.append(new String(buffer, 0, n, StandardCharsets.UTF_8));
                        }
                    }
                } catch (IOException ignored) {
                    // Reported below through the exit state.
                }
            }, "dcp-logcat");
            reader.start();
            if (!process.waitFor(LOGCAT_TIMEOUT_S, TimeUnit.SECONDS)) {
                process.destroyForcibly();
                reader.join(1000);
                synchronized (text) {
                    return text + "\n(logcat stopped after " + LOGCAT_TIMEOUT_S + " s)\n";
                }
            }
            reader.join(1000);
            synchronized (text) {
                return text.length() > 0 ? text.toString() : "(logcat returned nothing)\n";
            }
        } catch (IOException | InterruptedException e) {
            if (process != null) process.destroyForcibly();
            return "(logcat unavailable: " + e + ")\n";
        }
    }
}
