// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import java.util.Locale;

/**
 * The launcher's record of the one native operation in flight: its deadline, how it ended and whether the launcher is
 * still busy with it. Plain Java, so the decisions are tested on a desktop JDK.
 */
final class NativeOperation {
    static final String OP_DEVICE = "Device diagnostics";
    static final String OP_CPU_INIT = "CPU backend initialization";
    static final String OP_SELF_TEST = "CPU self-test";
    static final String OP_MEMORY_SELF_TEST = "Guest memory self-test";
    static final String OP_VULKAN = "Vulkan capability report";
    static final String OP_GAME_CHECK = "Check imported game";
    static final String OP_GAME_LOAD_CHECK = "Loader check";
    static final String OP_GAME_BOOT = "Boot game";
    static final String OP_IMPORT_PKG = "Import PKG";
    static final String OP_REINSTALL_PKG = "Reinstall PKG";
    static final String OP_IMPORT_FOLDER = "Import Game Folder";
    static final String OP_IMPORT_PREPARED = "Import Prepared Game";
    static final String OP_GAME_INFO = "Installed Game Information";
    static final String OP_STORAGE_BENCHMARK = "Installer Storage Benchmark";
    static final String OP_PKG_BENCHMARK = "PKG Extraction Benchmark";

    /** No deadline: an install takes as long as the package is large; Cancel stops it. */
    static final long NO_DEADLINE = 0;
    /** After Cancel, an install gets this long to stop at its next buffer and remove its staging before its worker is stopped. */
    static final long CANCEL_GRACE_MS = 15_000;

    enum Outcome {
        COMPLETED("completed"),
        TIMED_OUT("timed out"),
        CANCELLED("cancelled by the user"),
        WORKER_ENDED("the worker process ended (crash or system stop)"),
        START_FAILED("could not start");

        final String text;

        Outcome(String text) {
            this.text = text;
        }
    }

    /** Synthetic tests finish in well under a second when healthy; hashing a game or reading a boot image takes longer. */
    static long deadlineMs(String op) {
        if (isInstall(op)) return NO_DEADLINE;
        switch (op) {
            case OP_DEVICE:
            case OP_CPU_INIT:
                return 30_000;
            case OP_SELF_TEST:
            case OP_MEMORY_SELF_TEST:
            case OP_VULKAN:
                return 60_000;
            case OP_GAME_BOOT:
            case OP_GAME_LOAD_CHECK:
                return 180_000;
            case OP_STORAGE_BENCHMARK:
                return 120_000;
            case OP_PKG_BENCHMARK:
                return 180_000;
            case OP_GAME_CHECK:
            case OP_GAME_INFO:
                return 300_000;
            default:
                return 120_000;
        }
    }

    static boolean isInstall(String op) {
        return OP_IMPORT_PKG.equals(op) || OP_REINSTALL_PKG.equals(op) || OP_IMPORT_FOLDER.equals(op)
                || OP_IMPORT_PREPARED.equals(op);
    }

    static boolean isBenchmark(String op) {
        return OP_STORAGE_BENCHMARK.equals(op) || OP_PKG_BENCHMARK.equals(op);
    }

    static boolean supportsCooperativeCancel(String op) {
        return isInstall(op) || isBenchmark(op) || OP_GAME_BOOT.equals(op);
    }

    /** The first line of an install's result (android/native/jni_bridge.cpp OutcomeName). */
    static final String RESULT_INSTALLED = "installed";
    static final String RESULT_ALREADY_INSTALLED = "already installed";
    static final String RESULT_CANCELLED = "cancelled";
    static final String RESULT_FAILED = "failed";

    static String firstLine(String text) {
        if (text == null) return "";
        int end = text.indexOf('\n');
        return end < 0 ? text : text.substring(0, end);
    }

    /** What the progress panel shows once an install has ended, so it never stays on the last stage it reached. */
    static String installHeadline(Outcome how, String text) {
        return installHeadline(how, text, AndroidText.ENGLISH);
    }

    static String installHeadline(Outcome how, String text, AndroidText t) {
        if (how == Outcome.CANCELLED) return t.t("Cancelled; the previous installation is unchanged");
        if (how != Outcome.COMPLETED) {
            return String.format(Locale.ROOT, t.t("Failed: %s; the previous installation is unchanged"), how.text);
        }
        switch (firstLine(text)) {
            case RESULT_INSTALLED: return t.t("Installed");
            case RESULT_ALREADY_INSTALLED: return t.t("Already installed");
            case RESULT_CANCELLED: return t.t("Cancelled; the previous installation is unchanged");
            default: return t.t("Failed; the previous installation is unchanged");
        }
    }

    /** The build an "already installed" result names ("installed: CUSA10454 1.00 USA, ... (already installed)"), or "". */
    static String alreadyInstalledBuild(String text) {
        if (text == null || !RESULT_ALREADY_INSTALLED.equals(firstLine(text))) return "";
        for (String line : text.split("\n")) {
            if (!line.startsWith("installed: ")) continue;
            String build = line.substring("installed: ".length());
            int note = build.indexOf(" (already installed)");
            int comma = build.indexOf(',');
            int end = comma >= 0 ? comma : note;
            return (end >= 0 ? build.substring(0, end) : build).trim();
        }
        return "";
    }

    /** Operations that reserve the guest address range: the next operation gets a worker process without it. */
    static boolean freshWorkerAfter(String op) {
        return OP_MEMORY_SELF_TEST.equals(op) || OP_GAME_LOAD_CHECK.equals(op) || OP_GAME_BOOT.equals(op);
    }

    private String op;
    private long startedAt;
    private long deadline;
    private Outcome outcome;
    private boolean recovering;
    private boolean cancelRequested;

    /** False while an operation runs or its worker is being replaced. */
    boolean start(String op, long now) {
        if (busy()) return false;
        this.op = op;
        startedAt = now;
        deadline = deadlineMs(op);
        outcome = null;
        cancelRequested = false;
        return true;
    }

    /** An install is asked to stop first; true when this is the first request. */
    boolean requestCancel() {
        if (!running() || cancelRequested) return false;
        cancelRequested = true;
        return true;
    }

    boolean cancelRequested() {
        return cancelRequested;
    }

    boolean busy() {
        return running() || recovering;
    }

    boolean running() {
        return op != null && outcome == null;
    }

    boolean recovering() {
        return recovering;
    }

    String op() {
        return op;
    }

    Outcome outcome() {
        return outcome;
    }

    long deadline() {
        return deadline;
    }

    long elapsedMs(long now) {
        return Math.max(0, now - startedAt);
    }

    boolean expired(long now) {
        return running() && deadline != NO_DEADLINE && elapsedMs(now) >= deadline;
    }

    /** The first ending wins: a result that arrives after a timeout or a cancel is ignored. */
    boolean end(Outcome how) {
        if (!running()) return false;
        outcome = how;
        return true;
    }

    /** While a stopped worker is replaced, nothing new may start. */
    void beginRecovery() {
        recovering = true;
    }

    void endRecovery() {
        recovering = false;
    }

    String status(long now) {
        if (recovering && !running()) return "Replacing the native worker process after " + op + "…";
        if (!running()) return "";
        String state = cancelRequested ? "Cancelling" : "Running";
        if (deadline == NO_DEADLINE) {
            return String.format(Locale.ROOT, "%s: %s, %d s elapsed (no time limit)", state, op, elapsedMs(now) / 1000);
        }
        return String.format(Locale.ROOT, "%s: %s, %d s of %d s", state, op, elapsedMs(now) / 1000, deadline / 1000);
    }

    String describe(long now, String milestone) {
        StringBuilder text = new StringBuilder(op).append(": ").append(outcome == null ? "running" : outcome.text);
        if (outcome == Outcome.TIMED_OUT) text.append(" after ").append(deadline / 1000).append(" s");
        else text.append(" after ").append(String.format(Locale.ROOT, "%.1f", elapsedMs(now) / 1000.0)).append(" s");
        if (milestone != null && !milestone.isEmpty()) text.append("\nlast recorded milestone: ").append(milestone);
        return text.toString();
    }

    /** The newest line the worker process wrote to the session log ("[native]" or "[worker N]"), or "". */
    static String lastMilestone(String logTail) {
        if (logTail == null) return "";
        String[] lines = logTail.split("\r?\n");
        for (int i = lines.length - 1; i >= 0; --i) {
            String line = lines[i];
            if (line.contains(" [native] ") || line.contains(" [worker ")) return line.trim();
        }
        return "";
    }
}
