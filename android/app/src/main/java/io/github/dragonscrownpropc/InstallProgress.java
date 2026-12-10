// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import java.util.Locale;

/**
 * The state of a game installation as the launcher shows it: the stage (1 to 7), what the source was identified as, the
 * current file and the bytes processed. Plain Java, so the formatting and throttling are tested on a desktop JDK.
 */
final class InstallProgress {
    static final int STAGES = 7;
    static final long SEND_INTERVAL_MS = 250;
    /** The speed is an exponential average with this time constant, and is sampled at most once a second. */
    static final double RATE_TIME_CONSTANT_S = 20;
    static final long RATE_SAMPLE_MS = 1000;
    /** Minimum data and duration before reporting an ETA; after MAX_CALCULATING_MS slow speeds are still shown. */
    static final long MIN_ETA_BYTES = 16L << 20;
    static final long MIN_ETA_ELAPSED_MS = 3_000;
    static final long MAX_CALCULATING_MS = 10_000;

    static final String[] STAGE_NAMES = {
        "Reading game metadata",
        "Validating source",
        "Extracting or importing files",
        "Preparing executable",
        "Generating runtime data",
        "Validating installation",
        "Activating installation",
    };

    private int stage;
    private String stageText = "";
    private String source = "";
    private String file = "";
    private long done;
    private long total;
    private long lastSent = Long.MIN_VALUE;
    private boolean changed;
    private long rateTime = -1;
    private long rateDone;
    private double rate;
    private long stageStartMs = -1;
    private long lastProgressMs = -1;

    /**
     * Stages only move forward: a folder is read and copied by the launcher (stages 1 to 3) before the native installer
     * reports its own stages from the start, which then stay in the log only.
     */
    void stage(int number, String text) {
        if (number < 1 || number > STAGES || number < stage) return;
        if (number != stage) {
            done = 0;
            total = 0;
            file = "";
            rateTime = -1;
            rate = 0;
            stageStartMs = -1;
            lastProgressMs = -1;
        }
        stage = number;
        stageText = text == null || text.isEmpty() ? STAGE_NAMES[number - 1] : text;
        changed = true;
    }

    void source(String text) {
        source = text == null ? "" : text;
        changed = true;
    }

    void file(String path) {
        file = path == null ? "" : path;
    }

    void progress(long done, long total) {
        this.done = Math.max(0, done);
        this.total = Math.max(0, total);
    }

    /** As {@link #progress(long, long)}, and feeds the smoothed speed; {@code nowMs} is a monotonic clock. */
    void progress(long done, long total, long nowMs) {
        progress(done, total);
        if (stageStartMs < 0 || this.done < rateDone) {
            stageStartMs = nowMs;
        }
        lastProgressMs = nowMs;
        if (rateTime < 0 || this.done < rateDone) {
            rateTime = nowMs;
            rateDone = this.done;
            return;
        }
        long elapsed = nowMs - rateTime;
        if (elapsed < RATE_SAMPLE_MS) return;
        double seconds = elapsed / 1000.0;
        double instant = (this.done - rateDone) / seconds;
        rate = rate <= 0 ? instant : rate + (1 - Math.exp(-seconds / RATE_TIME_CONSTANT_S)) * (instant - rate);
        rateTime = nowMs;
        rateDone = this.done;
    }

    /** Bytes per second, 0 until a second of progress has been seen in the current stage. */
    double bytesPerSecond() {
        return rate;
    }

    /** True once enough representative time and data have passed for a stable ETA, or after MAX_CALCULATING_MS. */
    boolean etaReady() {
        if (rate <= 0 || stageStartMs < 0 || lastProgressMs < stageStartMs) return false;
        long stageElapsed = lastProgressMs - stageStartMs;
        if (stageElapsed >= MAX_CALCULATING_MS && done > 0) return true;
        return stageElapsed >= MIN_ETA_ELAPSED_MS && (done >= MIN_ETA_BYTES || (total > 0 && done * 4 >= total));
    }

    /** Seconds left at the current speed, or -1 while still calculating or when complete. */
    long etaSeconds() {
        if (!etaReady() || total <= done) return -1;
        return Math.round((total - done) / rate);
    }

    /** A stage or source change goes out at once; bytes and files at most every {@link #SEND_INTERVAL_MS}. */
    boolean shouldSend(long now) {
        if (changed || lastSent == Long.MIN_VALUE || now - lastSent >= SEND_INTERVAL_MS) {
            changed = false;
            lastSent = now;
            return true;
        }
        return false;
    }

    int stage() {
        return stage;
    }

    String stageText() {
        return stageText;
    }

    String source() {
        return source;
    }

    String file() {
        return file;
    }

    long done() {
        return done;
    }

    long total() {
        return total;
    }

    static int percent(long done, long total) {
        if (total <= 0) return 0;
        return (int) Math.min(100, Math.max(0, (done * 100.0) / total));
    }

    static String bytes(long value) {
        if (value >= 1L << 30) return String.format(Locale.ROOT, "%.2f GiB", value / (double) (1L << 30));
        if (value >= 1L << 20) return String.format(Locale.ROOT, "%.1f MiB", value / (double) (1L << 20));
        return value + " bytes";
    }

    static String duration(long seconds) {
        if (seconds >= 3600) return String.format(Locale.ROOT, "%d h %d min", seconds / 3600, (seconds / 60) % 60);
        if (seconds >= 60) return String.format(Locale.ROOT, "%d min", (seconds + 30) / 60);
        return seconds + " s";
    }

    /** The progress block once the install has ended: its result instead of the last stage it reported. */
    static String finished(String op, String headline, long elapsedMs) {
        return finished(op, headline, elapsedMs, AndroidText.ENGLISH);
    }

    static String finished(String op, String headline, long elapsedMs, AndroidText t) {
        return op + "\n" + t.t("Result: ") + headline + "\n"
                + String.format(Locale.ROOT, t.t("Time: %d:%02d"), elapsedMs / 60_000, (elapsedMs / 1000) % 60);
    }

    /** The launcher's progress block. */
    String text(String op, long elapsedMs) {
        return text(op, elapsedMs, AndroidText.ENGLISH);
    }

    String text(String op, long elapsedMs, AndroidText t) {
        StringBuilder text = new StringBuilder(op).append('\n');
        if (stage == 0) {
            text.append(t.t("Starting…")).append('\n');
        } else {
            text.append(String.format(Locale.ROOT, t.t("Stage %d of %d: %s"), stage, STAGES, t.t(stageText))).append('\n');
        }
        if (!source.isEmpty()) text.append(t.t("Game: ")).append(source).append('\n');
        if (!file.isEmpty()) text.append(t.t("File: ")).append(file).append('\n');
        if (total > 0) {
            text.append(String.format(Locale.ROOT, t.t("Processed: %s of %s (%d%%)"), bytes(done), bytes(total),
                    percent(done, total))).append('\n');
            if (done < total) {
                if (rate > 0) {
                    text.append(String.format(Locale.ROOT, t.t("Speed: %.1f MiB/s"), rate / (1 << 20)));
                    long eta = etaSeconds();
                    if (eta >= 0) text.append(String.format(Locale.ROOT, t.t(", about %s left"), duration(eta)));
                    else text.append(t.t(", ETA: Calculating"));
                    text.append('\n');
                } else {
                    text.append(t.t("Speed: Calculating, ETA: Calculating")).append('\n');
                }
            } else if (rate > 0) {
                text.append(String.format(Locale.ROOT, t.t("Speed: %.1f MiB/s"), rate / (1 << 20))).append('\n');
            }
        }
        text.append(String.format(Locale.ROOT, t.t("Elapsed: %d:%02d"), elapsedMs / 60_000, (elapsedMs / 1000) % 60));
        return text.toString();
    }
}
