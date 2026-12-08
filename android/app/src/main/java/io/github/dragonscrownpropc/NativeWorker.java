// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.Message;
import android.os.Messenger;
import android.os.Process;
import android.os.RemoteException;
import android.os.SystemClock;

import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.Collections;
import java.util.List;

/**
 * Launcher side of {@link NativeWorkerService}: one operation at a time, bound only while it runs. The deadline and
 * Cancel are enforced here, in the launcher process: a worker that does not answer in time, or that the user cancels,
 * is stopped (its process, never the launcher's), and the next operation runs in a new worker process.
 */
final class NativeWorker {
    interface Callback {
        void done(String op, NativeOperation.Outcome outcome, String text);

        /** An install's progress, on the main thread. */
        default void progress(String op, InstallProgress progress) {}
    }

    static final String PROCESS_SUFFIX = ":native";
    private static final long RECOVERY_POLL_MS = 100;
    private static final long RECOVERY_LIMIT_MS = 5_000;
    private static final int LOG_TAIL_BYTES = 16 * 1024;

    private final Context context;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Messenger replies = new Messenger(new Handler(Looper.getMainLooper(), this::reply));
    private final NativeOperation operation = new NativeOperation();
    private ServiceConnection connection;
    private Messenger service;
    private Callback callback;
    private String logPath = "";
    private int workerPid;
    private long startedAt;
    private InstallProgress progress = new InstallProgress();

    NativeWorker(Context context) {
        this.context = context.getApplicationContext();
    }

    boolean busy() {
        return operation.busy();
    }

    /** One line for the launcher's status area; empty when idle. */
    String status() {
        return operation.status(SystemClock.elapsedRealtime());
    }

    /** Ends an idle worker process so the next operation starts with the current Vulkan driver selection. */
    int retireIdle() {
        return busy() ? 0 : stopWorker();
    }

    void run(String op, String logPath, String arg, Callback callback) {
        run(op, logPath, arg, "", callback);
    }

    /** {@code uri}: the document or folder an install reads, opened in the worker with the app's permission. */
    void run(String op, String logPath, String arg, String uri, Callback callback) {
        if (!operation.start(op, SystemClock.elapsedRealtime())) {
            callback.done(op, NativeOperation.Outcome.START_FAILED, "another native operation is still running ("
                    + operation.op() + ")");
            return;
        }
        this.callback = callback;
        this.logPath = logPath;
        this.workerPid = 0;
        this.service = null;
        this.progress = new InstallProgress();
        this.startedAt = System.currentTimeMillis();
        connection = new ServiceConnection() {
            @Override
            public void onServiceConnected(ComponentName name, IBinder binder) {
                Message message = Message.obtain(null, NativeWorkerService.MSG_RUN);
                Bundle data = new Bundle();
                data.putString(NativeWorkerService.KEY_OP, op);
                data.putString(NativeWorkerService.KEY_LOG, logPath);
                data.putString(NativeWorkerService.KEY_ARG, arg);
                data.putString(NativeWorkerService.KEY_URI, uri);
                message.setData(data);
                message.replyTo = replies;
                try {
                    service = new Messenger(binder);
                    service.send(message);
                } catch (RemoteException e) {
                    end(NativeOperation.Outcome.WORKER_ENDED, "the native worker process ended before " + op + " started");
                }
            }

            @Override
            public void onServiceDisconnected(ComponentName name) {
                end(NativeOperation.Outcome.WORKER_ENDED, "the native worker process ended during " + op
                        + " (a native crash ends only that process; the launcher keeps running)");
            }

            @Override
            public void onBindingDied(ComponentName name) {
                onServiceDisconnected(name);
            }
        };
        Intent intent = new Intent(context, NativeWorkerService.class);
        if (!context.bindService(intent, connection, Context.BIND_AUTO_CREATE)) {
            connection = null;
            operation.end(NativeOperation.Outcome.START_FAILED);
            callback.done(op, NativeOperation.Outcome.START_FAILED, "cannot start the native worker process");
            return;
        }
        if (operation.deadline() != NativeOperation.NO_DEADLINE) main.postDelayed(this::watchdog, operation.deadline());
    }

    /**
     * An install is asked to stop, so it removes its staging and leaves the previous installation as it was; it is
     * stopped with its worker process if it has not ended within the grace period, or on a second Cancel. Any other
     * operation's worker process is stopped at once; that works whether or not the native thread still responds.
     */
    void cancel() {
        if (!operation.running()) return;
        if (NativeOperation.supportsCooperativeCancel(operation.op()) && service != null && operation.requestCancel()) {
            try {
                service.send(Message.obtain(null, NativeWorkerService.MSG_CANCEL));
                main.postDelayed(() -> end(NativeOperation.Outcome.CANCELLED, "the operation did not stop within "
                        + NativeOperation.CANCEL_GRACE_MS / 1000 + " s; temporary folders are removed cleanly"),
                        NativeOperation.CANCEL_GRACE_MS);
                return;
            } catch (RemoteException e) {
                // The worker is gone: stopping it below reports that.
            }
        }
        end(NativeOperation.Outcome.CANCELLED, "");
    }

    private boolean reply(Message message) {
        Bundle data = message.getData();
        if (!opMatches(data)) return true;
        workerPid = data.getInt(NativeWorkerService.KEY_PID, workerPid);
        if (message.what == NativeWorkerService.MSG_PROGRESS && callback != null) {
            progress.stage(data.getInt(NativeWorkerService.KEY_STAGE), data.getString(NativeWorkerService.KEY_STAGE_TEXT, ""));
            progress.source(data.getString(NativeWorkerService.KEY_SOURCE, ""));
            progress.file(data.getString(NativeWorkerService.KEY_FILE, ""));
            progress.progress(data.getLong(NativeWorkerService.KEY_DONE), data.getLong(NativeWorkerService.KEY_TOTAL),
                    SystemClock.elapsedRealtime());
            callback.progress(operation.op(), progress);
        } else if (message.what == NativeWorkerService.MSG_RESULT) {
            end(NativeOperation.Outcome.COMPLETED, data.getString(NativeWorkerService.KEY_RESULT, ""));
        }
        return true;
    }

    private boolean opMatches(Bundle data) {
        return operation.running() && operation.op().equals(data.getString(NativeWorkerService.KEY_OP));
    }

    private void watchdog() {
        if (operation.expired(SystemClock.elapsedRealtime())) end(NativeOperation.Outcome.TIMED_OUT, "");
    }

    private void end(NativeOperation.Outcome how, String result) {
        if (!operation.end(how)) return;
        main.removeCallbacksAndMessages(null);
        String op = operation.op();
        ServiceConnection done = connection;
        Callback target = callback;
        connection = null;
        callback = null;
        service = null;
        try {
            if (done != null) context.unbindService(done);
        } catch (IllegalArgumentException ignored) {
            // Already unbound by the system after the process died.
        }
        StringBuilder text = new StringBuilder();
        if (how == NativeOperation.Outcome.COMPLETED) {
            text.append(result);
        } else {
            text.append(operation.describe(SystemClock.elapsedRealtime(), NativeOperation.lastMilestone(logTail())));
            if (!result.isEmpty()) text.append('\n').append(result);
        }
        boolean stop = how == NativeOperation.Outcome.TIMED_OUT || how == NativeOperation.Outcome.CANCELLED
                || (how == NativeOperation.Outcome.COMPLETED && NativeOperation.freshWorkerAfter(op));
        int stopped = stop ? stopWorker() : 0;
        if (stopped > 0) {
            text.append(how == NativeOperation.Outcome.COMPLETED
                    ? "\n(worker process " + stopped + " retired: the next operation starts without this one's guest memory reservation)"
                    : "\nworker process " + stopped + " was stopped; the next operation starts a new one");
        } else if (stop && how != NativeOperation.Outcome.COMPLETED) {
            text.append("\nno running worker process was found to stop");
        }
        if (stopped > 0) {
            operation.beginRecovery();
            awaitGone(stopped, SystemClock.elapsedRealtime());
        }
        target.done(op, how, text.toString());
    }

    /** Ends this app's ":native" process (the reported pid when it is one, otherwise the one running); its pid, or 0. */
    private int stopWorker() {
        int pid = 0;
        for (ActivityManager.RunningAppProcessInfo info : appProcesses()) {
            if (info.processName == null || !info.processName.endsWith(PROCESS_SUFFIX) || info.pid == Process.myPid()) continue;
            if (workerPid == 0 || info.pid == workerPid) {
                pid = info.pid;
                break;
            }
        }
        if (pid > 0) Process.killProcess(pid);
        return pid;
    }

    /** Keeps the launcher busy until the stopped process is gone, so the next bind creates a new one. */
    private void awaitGone(int pid, long since) {
        main.postDelayed(() -> {
            boolean alive = false;
            for (ActivityManager.RunningAppProcessInfo info : appProcesses()) alive |= info.pid == pid;
            if (alive && SystemClock.elapsedRealtime() - since < RECOVERY_LIMIT_MS) {
                awaitGone(pid, since);
            } else {
                operation.endRecovery();
            }
        }, RECOVERY_POLL_MS);
    }

    private List<ActivityManager.RunningAppProcessInfo> appProcesses() {
        ActivityManager am = context.getSystemService(ActivityManager.class);
        List<ActivityManager.RunningAppProcessInfo> list = am != null ? am.getRunningAppProcesses() : null;
        return list != null ? list : Collections.emptyList();
    }

    private String logTail() {
        if (logPath.isEmpty()) return "";
        try (RandomAccessFile file = new RandomAccessFile(logPath, "r")) {
            long length = file.length();
            int size = (int) Math.min(length, LOG_TAIL_BYTES);
            byte[] bytes = new byte[size];
            file.seek(length - size);
            file.readFully(bytes);
            return new String(bytes, StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";
        }
    }

    long startedAt() {
        return startedAt;
    }

    /** Recent exits of this app's processes as recorded by the system (reason, status, description). */
    static String exitHistory(Context context, int max) {
        ActivityManager am = context.getSystemService(ActivityManager.class);
        if (am == null) return "process exit history: unavailable\n";
        List<ApplicationExitInfo> exits;
        try {
            exits = am.getHistoricalProcessExitReasons(context.getPackageName(), 0, max);
        } catch (RuntimeException e) {
            return "process exit history: unavailable (" + e + ")\n";
        }
        StringBuilder text = new StringBuilder("process exit history (newest first):\n");
        if (exits.isEmpty()) text.append("  none recorded\n");
        for (ApplicationExitInfo exit : exits) text.append("  ").append(describe(exit)).append('\n');
        return text.toString();
    }

    /** The newest recorded exit of the worker process since {@code since}, or null. */
    static String lastWorkerExit(Context context, long since) {
        ActivityManager am = context.getSystemService(ActivityManager.class);
        if (am == null) return null;
        try {
            for (ApplicationExitInfo exit : am.getHistoricalProcessExitReasons(context.getPackageName(), 0, 5)) {
                String name = exit.getProcessName();
                if (name != null && name.endsWith(PROCESS_SUFFIX) && exit.getTimestamp() >= since) return describe(exit);
            }
        } catch (RuntimeException ignored) {
            // The history is a diagnostic aid only.
        }
        return null;
    }

    static String describe(ApplicationExitInfo exit) {
        return String.format(java.util.Locale.ROOT, "%tF %<tT %s pid %d: %s, status %d%s", exit.getTimestamp(),
                exit.getProcessName(), exit.getPid(), reason(exit.getReason()), exit.getStatus(),
                exit.getDescription() == null ? "" : " (" + exit.getDescription() + ")");
    }

    private static String reason(int reason) {
        switch (reason) {
            case ApplicationExitInfo.REASON_CRASH_NATIVE: return "native crash (status = signal)";
            case ApplicationExitInfo.REASON_CRASH: return "Java crash";
            case ApplicationExitInfo.REASON_ANR: return "not responding";
            case ApplicationExitInfo.REASON_SIGNALED: return "killed by signal";
            case ApplicationExitInfo.REASON_LOW_MEMORY: return "low memory";
            case ApplicationExitInfo.REASON_EXIT_SELF: return "exited";
            case ApplicationExitInfo.REASON_USER_REQUESTED: return "stopped by the user";
            case ApplicationExitInfo.REASON_OTHER: return "other";
            default: return "reason " + reason;
        }
    }
}
