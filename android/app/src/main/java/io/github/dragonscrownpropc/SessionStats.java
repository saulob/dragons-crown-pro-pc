// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.List;
import java.util.Locale;

/**
 * A game run's bounded summary for Share Device Diagnostics: time on screen, frames, the frame-time histogram, memory
 * and pressure events. The game screen rewrites it at each heartbeat, so a crash keeps the last minute's figures; the
 * launcher reads it once, with the run's outcome. No frame samples, log lines or identifiers. Plain Java.
 */
final class SessionStats {
    static final String DIR = "telemetry/runs";
    static final String SUFFIX = ".stats";
    static final int FRAME_BUCKETS = 14;
    /** Kept for runs whose outcome was never read; the oldest beyond this go. */
    static final int KEEP = 10;
    private static final int SNAPSHOT_FIXED = 4;

    long durationMs;
    long foregroundMs;
    long frames;
    long rssPeakMiB;
    long rssSumMiB;
    long rssSamples;
    long pssPeakMiB;
    long pssSumMiB;
    long pssSamples;
    int memoryPressure;
    int freezes;
    int renderWidth;
    int renderHeight;
    boolean online;
    long[] frameMs = new long[0];
    /** The game build (title ID, update) and the driver selection (auto, turnip, system) the run started with. */
    String title = "";
    String update = "";
    String driverConfigured = "";

    private long lastAt;
    private long lastFrames = -1;
    private boolean lastForeground;
    private boolean ended;

    /**
     * Closes the span since the previous call: it counts toward the run's length, and toward time on screen and the
     * frame rate only while the game was in the foreground and already presenting frames.
     */
    void update(long now, long totalFrames, boolean foregroundNow) {
        if (lastAt > 0 && now > lastAt) {
            long span = now - lastAt;
            durationMs += span;
            if (lastForeground && lastFrames > 0 && totalFrames >= lastFrames) {
                foregroundMs += span;
                frames += totalFrames - lastFrames;
            }
        }
        lastAt = now;
        lastFrames = totalFrames;
        lastForeground = foregroundNow && !ended;
    }

    /**
     * True until a span starts with frames on screen. The frame-time histogram counts from the first frame, so the time
     * it is divided by must start there too, not at the next periodic write.
     */
    boolean awaitsFirstFrame(long totalFrames) {
        return totalFrames > 0 && lastFrames <= 0;
    }

    /** The game stopped: time spent reading its report is not time playing. */
    void end() {
        ended = true;
        lastForeground = false;
    }

    void rss(long mib) {
        if (mib <= 0) return;
        rssPeakMiB = Math.max(rssPeakMiB, mib);
        rssSumMiB += mib;
        rssSamples++;
    }

    void pss(long mib) {
        if (mib <= 0) return;
        pssPeakMiB = Math.max(pssPeakMiB, mib);
        pssSumMiB += mib;
        pssSamples++;
    }

    /** NativeBridge.nativeGameSnapshot: render width, height, Online Play, PSS in KiB, then the frame-time buckets. */
    void snapshot(long[] values) {
        if (values == null || values.length < SNAPSHOT_FIXED) return;
        if (values[0] > 0 && values[1] > 0) {
            renderWidth = (int) values[0];
            renderHeight = (int) values[1];
        }
        online = online || values[2] != 0;
        pss(values[3] >> 10);
        int buckets = Math.min(FRAME_BUCKETS, values.length - SNAPSHOT_FIXED);
        if (buckets == FRAME_BUCKETS) frameMs = Arrays.copyOfRange(values, SNAPSHOT_FIXED, SNAPSHOT_FIXED + buckets);
    }

    void pressure() {
        memoryPressure++;
    }

    void freeze() {
        freezes++;
    }

    long rssAverageMiB() {
        return rssSamples > 0 ? rssSumMiB / rssSamples : 0;
    }

    long pssAverageMiB() {
        return pssSamples > 0 ? pssSumMiB / pssSamples : 0;
    }

    String format() {
        StringBuilder out = new StringBuilder();
        out.append(String.format(Locale.ROOT, "duration_ms=%d%nforeground_ms=%d%nframes=%d%nrss_peak_mib=%d%nrss_avg_mib=%d%n"
                        + "pss_peak_mib=%d%npss_avg_mib=%d%nmemory_pressure=%d%nfreezes=%d%nrender=%dx%d%nonline=%d%n",
                durationMs, foregroundMs, frames, rssPeakMiB, rssAverageMiB(), pssPeakMiB, pssAverageMiB(), memoryPressure,
                freezes, renderWidth, renderHeight, online ? 1 : 0));
        out.append("title=").append(title).append("\nupdate=").append(update).append("\ndriver_configured=")
                .append(driverConfigured).append('\n');
        out.append("frame_ms=");
        for (int i = 0; i < frameMs.length; i++) out.append(i == 0 ? "" : ",").append(frameMs[i]);
        out.append('\n');
        return out.toString();
    }

    /** The figures of {@link #format}; anything unreadable stays 0, so a damaged file reports less, never more. */
    static SessionStats parse(String text) {
        SessionStats stats = new SessionStats();
        for (String line : text.split("\n")) {
            int eq = line.indexOf('=');
            if (eq <= 0) continue;
            String key = line.substring(0, eq).trim();
            String value = line.substring(eq + 1).trim();
            try {
                switch (key) {
                    case "duration_ms": stats.durationMs = Math.max(0, Long.parseLong(value)); break;
                    case "foreground_ms": stats.foregroundMs = Math.max(0, Long.parseLong(value)); break;
                    case "frames": stats.frames = Math.max(0, Long.parseLong(value)); break;
                    case "rss_peak_mib": stats.rssPeakMiB = Math.max(0, Long.parseLong(value)); break;
                    case "rss_avg_mib": stats.rssSumMiB = Math.max(0, Long.parseLong(value)); stats.rssSamples = 1; break;
                    case "pss_peak_mib": stats.pssPeakMiB = Math.max(0, Long.parseLong(value)); break;
                    case "pss_avg_mib": stats.pssSumMiB = Math.max(0, Long.parseLong(value)); stats.pssSamples = 1; break;
                    case "memory_pressure": stats.memoryPressure = Math.max(0, Integer.parseInt(value)); break;
                    case "freezes": stats.freezes = Math.max(0, Integer.parseInt(value)); break;
                    case "online": stats.online = "1".equals(value); break;
                    case "title": stats.title = token(value); break;
                    case "update": stats.update = token(value); break;
                    case "driver_configured": stats.driverConfigured = token(value); break;
                    case "render": {
                        int x = value.indexOf('x');
                        if (x > 0) {
                            stats.renderWidth = Math.max(0, Integer.parseInt(value.substring(0, x)));
                            stats.renderHeight = Math.max(0, Integer.parseInt(value.substring(x + 1)));
                        }
                        break;
                    }
                    case "frame_ms": {
                        String[] parts = value.isEmpty() ? new String[0] : value.split(",");
                        if (parts.length != FRAME_BUCKETS) break;
                        long[] hist = new long[FRAME_BUCKETS];
                        for (int i = 0; i < FRAME_BUCKETS; i++) hist[i] = Math.max(0, Long.parseLong(parts[i].trim()));
                        stats.frameMs = hist;
                        break;
                    }
                    default: break;
                }
            } catch (NumberFormatException ignored) {
                // a damaged value stays 0
            }
        }
        return stats;
    }

    /** A short printable word, or "" for anything else. */
    static String token(String value) {
        String trimmed = value == null ? "" : value.trim();
        return trimmed.matches("[\\x21-\\x7e]{1,32}") ? trimmed : "";
    }

    /** "CUSA10454 1.00 USA (USA)" names the update second; "" when the label has no version there. */
    void build(String titleId, String label) {
        title = token(titleId);
        String[] words = label == null ? new String[0] : label.trim().split(" ");
        update = words.length > 1 && words[1].matches("[0-9]{1,2}\\.[0-9]{2}") ? words[1] : "";
    }

    static File fileFor(File filesDir, String logName) {
        String base = logName.endsWith(".log") ? logName.substring(0, logName.length() - 4) : logName;
        return new File(new File(filesDir, DIR), base + SUFFIX);
    }

    /** Written beside, then renamed over, the previous summary: a crash mid-write leaves the older one whole. */
    static void write(File file, SessionStats stats) throws IOException {
        File dir = file.getParentFile();
        if (dir != null && !dir.isDirectory() && !dir.mkdirs()) throw new IOException("cannot create " + dir);
        File temp = new File(file.getPath() + ".tmp");
        Files.write(temp.toPath(), stats.format().getBytes(StandardCharsets.UTF_8));
        Files.move(temp.toPath(), file.toPath(), StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
    }

    /** The summary of a run, or null when the game screen never wrote one. */
    static SessionStats read(File file) {
        try {
            if (!file.isFile() || file.length() > 4096) return null;
            return parse(new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8));
        } catch (IOException | RuntimeException e) {
            return null;
        }
    }

    /** Keeps the newest {@link #KEEP} summaries; only this folder's own ".stats" files are ever removed. */
    static void trim(File dir) {
        File[] files = dir.listFiles((d, name) -> name.endsWith(SUFFIX) || name.endsWith(SUFFIX + ".tmp"));
        if (files == null || files.length <= KEEP) return;
        List<File> list = new ArrayList<>(Arrays.asList(files));
        list.sort(Comparator.comparingLong(File::lastModified).reversed());
        for (File old : list.subList(KEEP, list.size())) {
            old.delete();
        }
    }
}
