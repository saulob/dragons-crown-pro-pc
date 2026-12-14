// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.SecureRandom;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;

/**
 * One Share Device Diagnostics report per finished game run, queued as a file the launcher sends
 * (launcher/device_reports.cpp): the device, the graphics driver the run actually used, the run's bounded figures and how
 * it ended. A random id per report only lets the lobby drop a repeated delivery; nothing names the device or the player.
 * A value that is not known is left out, never guessed. Plain Java.
 */
final class DeviceReport {
    static final String PENDING_DIR = "telemetry/pending";
    static final int FORMAT = 1;
    static final int MAX_BYTES = 8192;
    static final String GPU_RECORD = "gpu_runtime.txt";
    // The lobby's ranges (device_diagnostics.js readDeviceReport): a value past them would refuse the whole report.
    private static final long MAX_SECONDS = 7L * 24 * 3600;
    private static final long MAX_COUNT = 1_000_000_000L;
    private static final long MAX_EVENTS = 1_000_000L;
    private static final long MAX_MIB = 1L << 20;
    private static final SecureRandom RANDOM = new SecureRandom();

    private DeviceReport() {}

    static boolean graphicsFailed(String gameResult) {
        return gameResult != null
                && (gameResult.contains("STOP: Vulkan driver:") || gameResult.contains("STOP: video core initialization failed"));
    }

    /** The lobby's outcome name (server/lobby/src/device_diagnostics.js OUTCOMES). */
    static String outcome(SessionOutcome.Exit exit, boolean clean, String gameResult, int freezes) {
        if (graphicsFailed(gameResult)) return "graphics_failed";
        if (exit != null) {
            switch (exit.reason) {
                case SessionOutcome.REASON_CRASH_NATIVE: return "native_crash";
                case SessionOutcome.REASON_CRASH: return "java_crash";
                case SessionOutcome.REASON_ANR: return "anr";
                case SessionOutcome.REASON_LOW_MEMORY:
                case SessionOutcome.REASON_EXCESSIVE_RESOURCE_USAGE: return "low_memory";
                case SessionOutcome.REASON_USER_REQUESTED:
                case SessionOutcome.REASON_USER_STOPPED: return "user_closed";
                default: break;
            }
        }
        if (!SessionOutcome.failed(exit, clean)) return "normal";
        if (freezes > 0) return "freeze";
        return exit == null ? "unknown" : "killed";
    }

    /**
     * The Vulkan device of this run (gpu_runtime.txt, android_gpu_record.h's keys), or an empty map when the record is
     * older than the run: the video core did not come up, and the previous run's driver is not this one's.
     */
    static Map<String, String> gpuRecord(File record, long runStartedMs) {
        Map<String, String> out = new LinkedHashMap<>();
        try {
            if (!record.isFile() || record.length() > 4096 || runStartedMs <= 0 || record.lastModified() < runStartedMs)
                return out;
            for (String line : new String(Files.readAllBytes(record.toPath()), StandardCharsets.UTF_8).split("\n")) {
                int eq = line.indexOf('=');
                if (eq > 0) out.put(line.substring(0, eq).trim(), line.substring(eq + 1).trim());
            }
        } catch (IOException | RuntimeException e) {
            out.clear();
        }
        return out;
    }

    /** DeviceFacts.values with every text bounded to printable ASCII and every number to the lobby's range. */
    static Map<String, Object> device(Map<String, Object> facts) {
        Map<String, Object> out = new LinkedHashMap<>();
        for (Map.Entry<String, Object> entry : facts.entrySet()) {
            Object value = entry.getValue();
            if (value instanceof String) putText(out, entry.getKey(), (String) value);
            else if ((value instanceof Integer || value instanceof Long) && ((Number) value).longValue() > 0
                    && ((Number) value).longValue() <= deviceLimit(entry.getKey()))
                out.put(entry.getKey(), ((Number) value).longValue());
        }
        return out;
    }

    private static long deviceLimit(String key) {
        switch (key) {
            case "api": return 99;
            case "cores": return 256;
            case "ram_mib": return 1L << 22;
            case "display_width":
            case "display_height": return 16384;
            case "refresh_hz": return 1000;
            default: return 0;
        }
    }

    /**
     * The lobby accepts only turnip and system (server/lobby/src/device_diagnostics.js); a run on PanVK or another
     * imported driver reports no driver kind rather than a wrong one.
     */
    static String driverKind(Map<String, String> record) {
        String family = record.get("driver_family");
        if (family == null) return "1".equals(record.get("turnip")) ? "turnip" : "system";
        if (family.equals("turnip") || family.equals("system")) return family;
        return null;
    }

    static String configuredKind(String request) {
        if (request == null) return null;
        switch (request) {
            case "auto":
            case "system":
            case "turnip":
                return request;
            case "turnip-legacy":
                return "turnip";
            default:
                return null;
        }
    }

    static Map<String, Object> graphics(Map<String, String> record, SessionStats stats) {
        Map<String, Object> out = new LinkedHashMap<>();
        if (!record.isEmpty()) {
            putText(out, "vulkan_device", record.get("device"));
            String driver = driverKind(record);
            if (driver != null) out.put("driver", driver);
            putText(out, "driver_version", record.get("version"));
            putText(out, "vulkan_version", record.get("api"));
            putText(out, "profile", record.get("profile"));
            out.put("backend", "vulkan");
        }
        if (stats != null) {
            String configured = configuredKind(stats.driverConfigured);
            if (configured != null) out.put("driver_configured", configured);
            if (stats.renderWidth > 0 && stats.renderHeight > 0 && stats.renderWidth <= 16384 && stats.renderHeight <= 16384) {
                out.put("render_width", stats.renderWidth);
                out.put("render_height", stats.renderHeight);
            }
        }
        return out;
    }

    static Map<String, Object> game(SessionStats stats, String fingerprint, String fex) {
        Map<String, Object> out = new LinkedHashMap<>();
        if (stats != null) {
            putText(out, "title", stats.title);
            putText(out, "update", stats.update);
        }
        putText(out, "fingerprint", fingerprint);
        putText(out, "fex", fex);
        return out;
    }

    /** The "FEXCore: <commit>" line of NativeBridge.nativeBuildInfo; null when FEX is not used or not built in. */
    static String fexVersion(String buildInfo) {
        if (buildInfo == null) return null;
        for (String line : buildInfo.split("\n")) {
            if (!line.startsWith("FEXCore: ")) continue;
            String value = line.substring("FEXCore: ".length()).trim();
            return value.isEmpty() || value.startsWith("not ") ? null : value;
        }
        return null;
    }

    /**
     * {@code seconds}: the run's length from its start to the exit record, negative when unknown. The summary's own
     * length is used when longer: it misses at most the last STATS_MS before a crash.
     */
    static Map<String, Object> session(String outcome, SessionOutcome.Exit exit, SessionStats stats, long seconds) {
        Map<String, Object> out = new LinkedHashMap<>();
        out.put("outcome", outcome);
        long measured = stats != null ? stats.durationMs / 1000 : 0;
        long duration = Math.min(MAX_SECONDS, Math.max(measured, Math.max(0, seconds)));
        out.put("duration_s", duration);
        if (stats != null) {
            out.put("foreground_s", Math.min(duration, stats.foregroundMs / 1000));
            out.put("frames", Math.min(MAX_COUNT, stats.frames));
            if (stats.frameMs.length == SessionStats.FRAME_BUCKETS) {
                long[] hist = new long[SessionStats.FRAME_BUCKETS];
                for (int i = 0; i < hist.length; i++) hist[i] = Math.max(0, Math.min(MAX_COUNT, stats.frameMs[i]));
                out.put("frame_ms", hist);
            }
            out.put("freezes", Math.min(MAX_EVENTS, stats.freezes));
            out.put("memory_pressure", Math.min(MAX_EVENTS, stats.memoryPressure));
            if (stats.rssPeakMiB > 0) {
                out.put("rss_peak_mib", Math.min(MAX_MIB, stats.rssPeakMiB));
                out.put("rss_avg_mib", Math.min(MAX_MIB, stats.rssAverageMiB()));
            }
            if (stats.pssPeakMiB > 0) {
                out.put("pss_peak_mib", Math.min(MAX_MIB, stats.pssPeakMiB));
                out.put("pss_avg_mib", Math.min(MAX_MIB, stats.pssAverageMiB()));
            }
            out.put("online", stats.online);
        }
        if (exit != null && exit.reason == SessionOutcome.REASON_CRASH_NATIVE && exit.status > 0 && exit.status <= 64)
            out.put("signal", exit.status);
        out.put("graphics_failed", "graphics_failed".equals(outcome));
        return out;
    }

    static String newId() {
        byte[] bytes = new byte[16];
        RANDOM.nextBytes(bytes);
        StringBuilder out = new StringBuilder(32);
        for (byte b : bytes) out.append(String.format(Locale.ROOT, "%02x", b & 0xff));
        return out.toString();
    }

    static String json(String id, long createdMs, Map<String, Object> device, Map<String, Object> graphics,
                       Map<String, Object> game, Map<String, Object> session) {
        Map<String, Object> report = new LinkedHashMap<>();
        report.put("id", id);
        report.put("format", FORMAT);
        report.put("created_ms", createdMs);
        report.put("device", device);
        report.put("graphics", graphics);
        report.put("game", game);
        report.put("session", session);
        StringBuilder out = new StringBuilder();
        write(out, report);
        return out.toString();
    }

    /** Written beside, then renamed: the sender only ever reads whole reports. */
    static File queue(File filesDir, String id, String json) throws IOException {
        byte[] bytes = json.getBytes(StandardCharsets.UTF_8);
        if (bytes.length > MAX_BYTES) throw new IOException("report too large (" + bytes.length + " bytes)");
        File dir = new File(filesDir, PENDING_DIR);
        if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("cannot create " + dir);
        File file = new File(dir, id + ".json");
        File temp = new File(dir, id + ".json.tmp");
        Files.write(temp.toPath(), bytes);
        Files.move(temp.toPath(), file.toPath(), StandardCopyOption.ATOMIC_MOVE);
        return file;
    }

    private static void putText(Map<String, Object> out, String key, String value) {
        if (value == null) return;
        String trimmed = value.trim();
        if (trimmed.isEmpty()) return;
        if (trimmed.length() > 64) trimmed = trimmed.substring(0, 64).trim();
        if (trimmed.chars().allMatch(c -> c >= 0x20 && c <= 0x7e)) out.put(key, trimmed);
    }

    @SuppressWarnings("unchecked")
    private static void write(StringBuilder out, Object value) {
        if (value instanceof Map) {
            out.append('{');
            boolean first = true;
            for (Map.Entry<String, Object> entry : ((Map<String, Object>) value).entrySet()) {
                if (!first) out.append(',');
                first = false;
                string(out, entry.getKey());
                out.append(':');
                write(out, entry.getValue());
            }
            out.append('}');
        } else if (value instanceof long[]) {
            long[] values = (long[]) value;
            out.append('[');
            for (int i = 0; i < values.length; i++) out.append(i == 0 ? "" : ",").append(values[i]);
            out.append(']');
        } else if (value instanceof String) {
            string(out, (String) value);
        } else if (value instanceof Boolean || value instanceof Integer || value instanceof Long) {
            out.append(value);
        } else {
            out.append("null");
        }
    }

    private static void string(StringBuilder out, String text) {
        out.append('"');
        for (int i = 0; i < text.length(); i++) {
            char c = text.charAt(i);
            if (c == '"' || c == '\\') out.append('\\').append(c);
            else if (c < 0x20) out.append(String.format(Locale.ROOT, "\\u%04x", (int) c));
            else out.append(c);
        }
        out.append('"');
    }
}
