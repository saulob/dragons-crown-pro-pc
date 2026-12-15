// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import android.app.ActivityManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.Service;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.Message;
import android.os.Messenger;
import android.os.ParcelFileDescriptor;
import android.os.PowerManager;
import android.os.Process;
import android.os.RemoteException;
import android.os.SystemClock;
import android.util.Log;

import java.io.File;
import java.io.IOException;

/**
 * Runs every native operation in the ":native" process, so a fault in FEXCore, a Vulkan driver or a native bridge ends
 * this process and not the launcher. One operation at a time, each on a fresh thread with an 8 MiB stack (guest state
 * is per host thread).
 */
public final class NativeWorkerService extends Service {
    static final int MSG_RUN = 1;
    static final int MSG_STARTED = 2;
    static final int MSG_RESULT = 3;
    static final int MSG_PROGRESS = 4;
    static final int MSG_CANCEL = 5;

    static final String OP_DEVICE = NativeOperation.OP_DEVICE;
    static final String OP_CPU_INIT = NativeOperation.OP_CPU_INIT;
    static final String OP_SELF_TEST = NativeOperation.OP_SELF_TEST;
    static final String OP_MEMORY_SELF_TEST = NativeOperation.OP_MEMORY_SELF_TEST;
    static final String OP_VULKAN = NativeOperation.OP_VULKAN;
    static final String OP_GAME_CHECK = NativeOperation.OP_GAME_CHECK;
    static final String OP_GAME_LOAD_CHECK = NativeOperation.OP_GAME_LOAD_CHECK;
    static final String OP_GAME_BOOT = NativeOperation.OP_GAME_BOOT;
    static final String OP_IMPORT_PKG = NativeOperation.OP_IMPORT_PKG;
    static final String OP_REINSTALL_PKG = NativeOperation.OP_REINSTALL_PKG;
    static final String OP_IMPORT_FOLDER = NativeOperation.OP_IMPORT_FOLDER;
    static final String OP_IMPORT_PREPARED = NativeOperation.OP_IMPORT_PREPARED;
    static final String OP_GAME_INFO = NativeOperation.OP_GAME_INFO;
    static final String OP_STORAGE_BENCHMARK = NativeOperation.OP_STORAGE_BENCHMARK;
    static final String OP_PKG_BENCHMARK = NativeOperation.OP_PKG_BENCHMARK;

    static final String KEY_OP = "op";
    static final String KEY_LOG = "log";
    static final String KEY_ARG = "arg";
    static final String KEY_RESULT = "result";
    static final String KEY_PID = "pid";
    static final String KEY_URI = "uri";
    static final String KEY_STAGE = "stage";
    static final String KEY_STAGE_TEXT = "stageText";
    static final String KEY_SOURCE = "source";
    static final String KEY_FILE = "file";
    static final String KEY_DONE = "done";
    static final String KEY_TOTAL = "total";

    private static final String TAG = "DCP";
    private static String attachedLog;
    private static volatile GameImporter activeImport;
    private static volatile boolean activeBenchmark;
    private static volatile boolean activeBoot;

    private static final String CHANNEL = "dcp-install";
    private static final int NOTIFICATION_ID = 1;
    private static final long KEEP_AWAKE_MAX_MS = 6L * 60 * 60 * 1000;
    private static final long NOTIFY_INTERVAL_MS = 2000;
    private static final long POWER_WATCH_MS = 10_000;

    private final Handler main = new Handler(Looper.getMainLooper(), this::receive);
    private final Messenger messenger = new Messenger(main);
    private final Runnable powerWatch = this::watchPower;
    private PowerManager.WakeLock wakeLock;
    private long lastNotified;
    private String installLog = "";
    private String lastPower = "";
    private long keptAwakeAt;

    @Override
    public IBinder onBind(Intent intent) {
        return messenger.getBinder();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        return START_NOT_STICKY;
    }

    /**
     * An install runs for many minutes with the screen possibly off: as a foreground service holding a partial wake
     * lock this process is not put in the background CPU group, which stretched an extraction that takes minutes in
     * the foreground into nearly an hour. Either part failing (no notification permission, a denied start) is logged
     * and the install goes on.
     */
    private void keepRunning(String log, String text) {
        installLog = log;
        lastPower = "";
        keptAwakeAt = SystemClock.elapsedRealtime();
        String lock;
        try {
            if (wakeLock != null && wakeLock.isHeld()) wakeLock.release();
            wakeLock = getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "dcp:install");
            wakeLock.setReferenceCounted(false);
            wakeLock.acquire(KEEP_AWAKE_MAX_MS);
            lock = wakeLock.isHeld() ? "partial wake lock held" : "partial wake lock NOT held";
        } catch (RuntimeException e) {
            Log.w(TAG, "cannot hold a wake lock during the install", e);
            lock = "partial wake lock failed (" + e + ")";
        }
        String service;
        String notifications = "";
        try {
            NotificationManager manager = getSystemService(NotificationManager.class);
            manager.createNotificationChannel(new NotificationChannel(CHANNEL, "Game installation",
                    NotificationManager.IMPORTANCE_LOW));
            notifications = manager.areNotificationsEnabled() ? ", notification shown"
                    : ", notifications blocked (the service runs without one)";
            startService(new Intent(this, NativeWorkerService.class));
            startForeground(NOTIFICATION_ID, notification(text, 0), ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC);
            int type = getForegroundServiceType();
            service = "foreground service started, type "
                    + (type == ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC ? "dataSync" : String.valueOf(type));
        } catch (RuntimeException e) {
            Log.w(TAG, "cannot run the install as a foreground service", e);
            service = "foreground service NOT started (" + e + ")";
        }
        mark(log, "install keep-awake: " + service + notifications + ", " + lock);
        main.post(powerWatch);
    }

    private void relax() {
        main.removeCallbacks(powerWatch);
        boolean held = wakeLock != null && wakeLock.isHeld();
        if (held) wakeLock.release();
        wakeLock = null;
        try {
            stopForeground(STOP_FOREGROUND_REMOVE);
            stopSelf();
        } catch (RuntimeException e) {
            Log.w(TAG, "cannot leave the foreground state", e);
        }
        mark(installLog, "install keep-awake: released after " + (SystemClock.elapsedRealtime() - keptAwakeAt) / 1000
                + " s (the wake lock " + (held ? "was held to the end" : "had already been released") + ")");
    }

    /** Logs the screen, process importance, wake lock and thermal state when it changes, every 10 s during an install. */
    private void watchPower() {
        String state = powerState();
        if (!state.equals(lastPower)) {
            lastPower = state;
            mark(installLog, "install power: " + state);
        }
        main.postDelayed(powerWatch, POWER_WATCH_MS);
    }

    private String powerState() {
        try {
            PowerManager power = getSystemService(PowerManager.class);
            ActivityManager.RunningAppProcessInfo self = new ActivityManager.RunningAppProcessInfo();
            ActivityManager.getMyMemoryState(self);
            return "screen " + (power.isInteractive() ? "on" : "off")
                    + ", process importance " + self.importance + " (" + importanceName(self.importance) + ")"
                    + ", wake lock " + (wakeLock != null && wakeLock.isHeld() ? "held" : "not held")
                    + ", thermal " + thermalName(power.getCurrentThermalStatus())
                    + ", battery saver " + (power.isPowerSaveMode() ? "on" : "off")
                    + ", device idle " + (power.isDeviceIdleMode() ? "yes" : "no");
        } catch (RuntimeException e) {
            return "unavailable (" + e + ")";
        }
    }

    private static String importanceName(int importance) {
        switch (importance) {
            case ActivityManager.RunningAppProcessInfo.IMPORTANCE_FOREGROUND: return "foreground";
            case ActivityManager.RunningAppProcessInfo.IMPORTANCE_FOREGROUND_SERVICE: return "foreground service";
            case ActivityManager.RunningAppProcessInfo.IMPORTANCE_VISIBLE: return "visible";
            case ActivityManager.RunningAppProcessInfo.IMPORTANCE_PERCEPTIBLE: return "perceptible";
            case ActivityManager.RunningAppProcessInfo.IMPORTANCE_SERVICE: return "background service";
            case 325: return "top app while the screen is off";
            case ActivityManager.RunningAppProcessInfo.IMPORTANCE_CACHED: return "cached";
            default: return "other";
        }
    }

    private static String thermalName(int status) {
        switch (status) {
            case PowerManager.THERMAL_STATUS_NONE: return "none";
            case PowerManager.THERMAL_STATUS_LIGHT: return "light";
            case PowerManager.THERMAL_STATUS_MODERATE: return "moderate";
            case PowerManager.THERMAL_STATUS_SEVERE: return "severe";
            case PowerManager.THERMAL_STATUS_CRITICAL: return "critical";
            case PowerManager.THERMAL_STATUS_EMERGENCY: return "emergency";
            case PowerManager.THERMAL_STATUS_SHUTDOWN: return "shutdown";
            default: return "status " + status;
        }
    }

    private Notification notification(String text, int percent) {
        return new Notification.Builder(this, CHANNEL)
                .setSmallIcon(android.R.drawable.stat_sys_download)
                .setContentTitle("Installing Dragon's Crown Pro PC")
                .setContentText(text)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .setProgress(100, percent, percent <= 0)
                .build();
    }

    private void updateNotification(InstallProgress progress) {
        long now = SystemClock.elapsedRealtime();
        if (now - lastNotified < NOTIFY_INTERVAL_MS) return;
        lastNotified = now;
        try {
            getSystemService(NotificationManager.class).notify(NOTIFICATION_ID,
                    notification(progress.stageText(), InstallProgress.percent(progress.done(), progress.total())));
        } catch (RuntimeException e) {
            Log.w(TAG, "cannot update the install notification", e);
        }
    }

    private boolean receive(Message message) {
        if (message.what == MSG_CANCEL) {
            GameImporter running = activeImport;
            if (running != null) running.cancel();
            if (activeBenchmark) NativeBridge.nativeCancelInstall();
            if (activeBoot) NativeBridge.nativeCancelGameBoot();
            return true;
        }
        if (message.what != MSG_RUN || message.replyTo == null) return false;
        Bundle request = message.getData();
        Messenger reply = message.replyTo;
        String op = request.getString(KEY_OP, "");
        String log = request.getString(KEY_LOG, "");
        String arg = request.getString(KEY_ARG, "");
        String uri = request.getString(KEY_URI, "");
        send(reply, MSG_STARTED, op, null);
        boolean install = NativeOperation.isInstall(op);
        if (install) keepRunning(log, "Starting…");
        Thread thread = new Thread(null, () -> {
            if (install) {
                try {
                    Process.setThreadPriority(Process.THREAD_PRIORITY_FOREGROUND);
                } catch (RuntimeException e) {
                    Log.w(TAG, "cannot raise the install thread's priority", e);
                }
            }
            String result = execute(op, log, arg, uri, reply);
            if (install) main.post(this::relax);
            send(reply, MSG_RESULT, op, result);
        }, "dcp-native-op", 8 << 20);
        thread.start();
        return true;
    }

    /** "BEGIN"/"END" markers reach the session log before and after each native call, so a crash names its operation. */
    static void mark(String log, String text) {
        Log.i(TAG, text);
        if (log.isEmpty()) return;
        try {
            DiagnosticLog.append(new File(log), "worker " + Process.myPid(), text);
        } catch (IOException e) {
            Log.w(TAG, "cannot write " + log, e);
        }
    }

    /**
     * Loads libdcp_android.so once per worker process, points its log at the launcher's current session log and hands
     * it the Vulkan driver selection.
     */
    static synchronized String ensureNative(android.content.Context context, String log) {
        if (log.equals(attachedLog)) return null;
        mark(log, "BEGIN native library load");
        String error = NativeBridge.loadError();
        if (error != null) {
            mark(log, "END native library load: failed: " + error);
            return "native library failed to load: " + error;
        }
        NativeBridge.nativeInit(log);
        attachedLog = log;
        LogCopies.follow(context, log);
        mark(log, "END native library load: ok");
        mark(log, buildCheck());
        mark(log, "Vulkan driver: " + VulkanDriverStore.apply(context));
        return null;
    }

    /** The APK's Java code and its native library each carry the build fingerprint of tools/build-android.ps1. */
    private static String buildCheck() {
        String java = BuildConfig.DCP_BUILD_FINGERPRINT;
        String nativeBuild;
        try {
            nativeBuild = NativeBridge.nativeBuildFingerprint();
        } catch (UnsatisfiedLinkError e) {
            nativeBuild = "none (a native library older than the fingerprint)";
        }
        if (!java.equals(nativeBuild)) return "build MISMATCH: Java code " + java + ", native library " + nativeBuild;
        if ("unknown".equals(java)) return "build fingerprint unknown (not built with tools/build-android.ps1)";
        return "build " + java + ": Java code and native library are from the same build";
    }

    private String execute(String op, String log, String arg, String uri, Messenger reply) {
        String error = ensureNative(this, log);
        if (error != null) return error;
        mark(log, "BEGIN " + op);
        String result;
        try {
            if (NativeOperation.isInstall(op)) {
                result = install(op, uri, reply);
            } else if (OP_STORAGE_BENCHMARK.equals(op)) {
                result = runStorageBenchmark(arg);
            } else if (OP_PKG_BENCHMARK.equals(op)) {
                result = runPkgBenchmark(arg, uri);
            } else {
                result = call(op, arg);
            }
        } catch (Throwable t) {
            result = "failed: " + t;
            Log.e(TAG, op, t);
        }
        mark(log, "END " + op);
        return result;
    }

    private String call(String op, String arg) {
        switch (op) {
            case OP_DEVICE: return NativeBridge.nativeBuildInfo() + NativeBridge.nativeDeviceReport(arg);
            case OP_CPU_INIT: return NativeBridge.nativeCpuStatus();
            case OP_SELF_TEST: return NativeBridge.nativeRunSelfTest();
            case OP_MEMORY_SELF_TEST: return NativeBridge.nativeMemorySelfTest();
            case OP_VULKAN: {
                String[] report = NativeBridge.nativeVulkanProbe();
                return report[0] + "\n\n" + report[1];
            }
            case OP_GAME_CHECK: return NativeBridge.nativeGameCheck(arg);
            case OP_GAME_LOAD_CHECK: return NativeBridge.nativeGameLoadCheck(arg);
            case OP_GAME_BOOT: return runGameBoot(arg);
            case OP_GAME_INFO: return NativeBridge.nativeInstalledGameInfo(arg);
            default: return "unknown operation " + op;
        }
    }

    /** The document permission the launcher received from the picker belongs to the app, so this process can read it. */
    private String install(String op, String uri, Messenger reply) {
        GameImporter importer = new GameImporter(getContentResolver(), getFilesDir(),
                progress -> {
                    sendProgress(reply, op, progress);
                    updateNotification(progress);
                });
        synchronized (NativeWorkerService.class) {
            if (activeImport != null) return GameImporter.FAILED + "\nanother installation is still running in the worker process";
            activeImport = importer;
        }
        try {
            Uri source = Uri.parse(uri);
            if (OP_IMPORT_PKG.equals(op) || OP_REINSTALL_PKG.equals(op)) {
                return importer.installPackage(source, OP_REINSTALL_PKG.equals(op));
            }
            return importer.installFolder(source, OP_IMPORT_PREPARED.equals(op));
        } finally {
            activeImport = null;
        }
    }

    private String runGameBoot(String gameDir) {
        activeBoot = true;
        try {
            return NativeBridge.nativeGameBoot(gameDir);
        } finally {
            activeBoot = false;
        }
    }

    private String runStorageBenchmark(String gameDir) {
        activeBenchmark = true;
        try {
            return NativeBridge.nativeStorageBenchmark(gameDir);
        } finally {
            activeBenchmark = false;
        }
    }

    private String runPkgBenchmark(String gameDir, String uriText) {
        activeBenchmark = true;
        try {
            ParcelFileDescriptor document;
            try {
                document = getContentResolver().openFileDescriptor(Uri.parse(uriText), "r");
            } catch (IOException | SecurityException e) {
                return "PKG extraction benchmark failed: cannot open the selected package (" + e.getClass().getSimpleName() + ")";
            }
            if (document == null) {
                return "PKG extraction benchmark failed: the selected package cannot be opened";
            }
            try (ParcelFileDescriptor open = document) {
                long size = open.getStatSize();
                if (size < 0) {
                    return "PKG extraction benchmark failed: the selected document is not a seekable file";
                }
                NativeBridge.nativeLog("PKG benchmark source: package document, " + size + " bytes, seekable");
                return NativeBridge.nativePkgBenchmark(open.getFd(), "selected package", gameDir);
            } catch (IOException e) {
                return "PKG extraction benchmark failed: cannot close the selected package (" + e.getClass().getSimpleName() + ")";
            }
        } finally {
            activeBenchmark = false;
        }
    }

    private static void sendProgress(Messenger to, String op, InstallProgress progress) {
        Message message = Message.obtain(null, MSG_PROGRESS);
        Bundle data = new Bundle();
        data.putString(KEY_OP, op);
        data.putInt(KEY_PID, Process.myPid());
        data.putInt(KEY_STAGE, progress.stage());
        data.putString(KEY_STAGE_TEXT, progress.stageText());
        data.putString(KEY_SOURCE, progress.source());
        data.putString(KEY_FILE, progress.file());
        data.putLong(KEY_DONE, progress.done());
        data.putLong(KEY_TOTAL, progress.total());
        message.setData(data);
        try {
            to.send(message);
        } catch (RemoteException e) {
            Log.w(TAG, "the launcher is gone; " + op + " progress dropped");
        }
    }

    private static void send(Messenger to, int what, String op, String result) {
        Message message = Message.obtain(null, what);
        Bundle data = new Bundle();
        data.putString(KEY_OP, op);
        data.putInt(KEY_PID, Process.myPid());
        if (result != null) data.putString(KEY_RESULT, result);
        message.setData(data);
        try {
            to.send(message);
        } catch (RemoteException e) {
            Log.w(TAG, "the launcher is gone; " + op + " result dropped");
        }
    }
}
