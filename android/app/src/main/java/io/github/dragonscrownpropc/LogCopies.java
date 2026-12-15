// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Environment;
import android.os.ParcelFileDescriptor;
import android.os.Process;
import android.provider.MediaStore;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.io.OutputStream;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;

/** The copies LogCopy keeps: always in Android/data, and in Download while the player turned that on. */
final class LogCopies {
    private static final String TAG = "DCP";
    private static final int PERIOD_SECONDS = 5;
    private static final String[] DRIVER_RECORDS = {"selection", "health", "attempt", "gpu-identity"};

    private static volatile File current;
    private static ScheduledExecutorService ticker;
    private static volatile String lastFailure = "";

    private interface Job {
        void run(File state, LogCopy.Target target) throws IOException;
    }

    private LogCopies() {}

    static boolean downloadEnabled(Context context) {
        return downloadMarker(context).isFile();
    }

    /** Off also removes the copy; the next {@link #all} fills it after it was turned on. */
    static void setDownload(Context context, boolean on) throws IOException {
        File marker = downloadMarker(context);
        if (on) {
            File folder = marker.getParentFile();
            if (!folder.isDirectory() && !folder.mkdirs()) throw new IOException("cannot create " + folder);
            if (!marker.createNewFile() && !marker.isFile()) throw new IOException("cannot turn the log copy on");
        } else {
            if (marker.exists() && !marker.delete()) throw new IOException("cannot turn the log copy off");
            LogCopy.clear(state(context, "download"), new DownloadTarget(context));
        }
    }

    /** Copies what this process appends to {@code log} every few seconds, so a crash loses little of it. */
    static synchronized void follow(Context context, String log) {
        if (!BuildConfig.DCP_ANDROID_GPU) return;
        current = new File(log);
        if (ticker != null) return;
        Context app = context.getApplicationContext();
        ticker = Executors.newSingleThreadScheduledExecutor(task -> {
            Thread thread = new Thread(() -> {
                Process.setThreadPriority(Process.THREAD_PRIORITY_BACKGROUND);
                task.run();
            }, "dcp-log-copy");
            thread.setDaemon(true);
            return thread;
        });
        ticker.execute(() -> all(app));
        ticker.scheduleWithFixedDelay(() -> copyCurrent(app), PERIOD_SECONDS, PERIOD_SECONDS, TimeUnit.SECONDS);
    }

    /** Every kept session and the driver records. */
    static void all(Context context) {
        if (!BuildConfig.DCP_ANDROID_GPU) return;
        Context app = context.getApplicationContext();
        each(app, (state, target) -> LogCopy.all(state, target, filter(app), logDir(app), VulkanDriverStore.root(app),
                DRIVER_RECORDS));
    }

    private static void copyCurrent(Context app) {
        File log = current;
        if (DiagnosticLog.number(log.getName()) < 0 || !logDir(app).equals(log.getParentFile())) return;
        each(app, (state, target) -> LogCopy.session(state, target, filter(app), log));
    }

    private static void each(Context context, Job job) {
        File external = context.getExternalFilesDir(null);
        if (external != null) {
            attempt(job, state(context, "external"), new LogCopy.FileTarget(new File(external, "logs")));
        }
        if (downloadEnabled(context)) attempt(job, state(context, "download"), new DownloadTarget(context));
    }

    private static void attempt(Job job, File state, LogCopy.Target target) {
        try {
            job.run(state, target);
        } catch (IOException | RuntimeException | LinkageError e) {
            // The same failure every few seconds is reported once.
            String failure = state.getName() + ": " + e;
            if (!failure.equals(lastFailure)) Log.w(TAG, "log copy " + failure);
            lastFailure = failure;
        }
    }

    private static LogCopy.Filter filter(Context context) {
        String game = GameImporter.gameDir(context.getFilesDir()).getAbsolutePath();
        return lines -> {
            byte[] clean = NativeBridge.loadError() == null ? NativeBridge.nativeScrubLog(lines, game) : null;
            if (clean == null) throw new IOException("the privacy filter did not run; nothing was copied");
            return clean;
        };
    }

    private static File logDir(Context context) {
        return new File(context.getFilesDir(), "logs");
    }

    private static File state(Context context, String name) {
        return new File(new File(context.getFilesDir(), "log-copy"), name);
    }

    private static File downloadMarker(Context context) {
        return new File(new File(context.getFilesDir(), "log-copy"), "download-on");
    }

    /** Download/DragonsCrownProPC/Logs/(package)/(installation), through MediaStore: no storage permission. */
    private static final class DownloadTarget implements LogCopy.Target {
        private final ContentResolver resolver;
        private final File marker;
        private final String folder;

        DownloadTarget(Context context) {
            resolver = context.getContentResolver();
            marker = downloadMarker(context);
            long installed = 0;
            try {
                installed = context.getPackageManager().getPackageInfo(context.getPackageName(), 0).firstInstallTime;
            } catch (PackageManager.NameNotFoundException e) {
                Log.w(TAG, "log copy: own package not found", e);
            }
            // Session numbers restart with a new installation, which also loses access to the older files.
            folder = Environment.DIRECTORY_DOWNLOADS + "/DragonsCrownProPC/Logs/" + context.getPackageName() + "/"
                    + installed / 1000 + "/";
        }

        @Override
        public boolean holds(String name, String ref) {
            if (ref.isEmpty()) return false;
            try (ParcelFileDescriptor file = resolver.openFileDescriptor(Uri.parse(ref), "r")) {
                return file != null;
            } catch (IOException | RuntimeException e) {
                return false;
            }
        }

        @Override
        public String write(String name, String ref, byte[] bytes, boolean append) throws IOException {
            if (!marker.isFile()) throw new IOException("the Download log copy is off");
            boolean created = ref.isEmpty();
            Uri uri = created ? insert(name) : Uri.parse(ref);
            boolean written = false;
            try (OutputStream out = resolver.openOutputStream(uri, append ? "wa" : "wt")) {
                if (out == null) throw new IOException("cannot write " + name);
                out.write(bytes);
                written = true;
            } finally {
                if (created && !written) resolver.delete(uri, null, null);
            }
            return uri.toString();
        }

        @Override
        public void delete(String name, String ref) {
            if (ref != null && !ref.isEmpty()) resolver.delete(Uri.parse(ref), null, null);
        }

        private Uri insert(String name) throws IOException {
            int slash = name.lastIndexOf('/');
            ContentValues values = new ContentValues();
            values.put(MediaStore.MediaColumns.DISPLAY_NAME, name.substring(slash + 1));
            values.put(MediaStore.MediaColumns.MIME_TYPE, "application/octet-stream");
            values.put(MediaStore.MediaColumns.RELATIVE_PATH, folder + name.substring(0, slash + 1));
            Uri uri = resolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, values);
            if (uri == null) throw new IOException("cannot create " + name + " in Download");
            return uri;
        }
    }
}
