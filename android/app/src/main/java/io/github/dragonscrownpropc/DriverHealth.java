// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.function.IntPredicate;

/**
 * Whether driver packages start. The process that loads a package writes "attempt" (vulkan_driver.cpp) and advances
 * it to stage=device when the renderer has its logical device, or to stage=fatal when the GPU library stops the process;
 * the game closes it at its first frame. A start that ended before that in a fatal GPU stop, a crash, a timeout or an
 * error marks the package as failed: Auto skips it, and an explicit choice of it starts on a safe driver until the
 * player retries it or chooses another one. Nothing is retried automatically. A first frame proves that a driver
 * presents, not that its picture is right: only the player rates that. Plain Java, testable on a desktop JDK.
 */
final class DriverHealth {
    static final String ATTEMPT = "attempt";
    static final String HEALTH = "health";
    static final String GOOD = "good";
    static final String BAD = "bad";
    private static final int MOST_FAILURES = 16;
    private static final int MOST_SEEN = 16;
    private static final int MOST_REASON = 240;

    /** What the loading process recorded. */
    static final class Attempt {
        String key = "";
        String name = "";
        String library = "";
        String family = "";
        String stage = "";
        String reason = "";
        int pid;
        long started;
    }

    /** How the process of an attempt ended, when known; {@code killed}: ended from outside (SessionOutcome.killed). */
    static final class Ending {
        final int pid;
        final boolean failed;
        final boolean killed;
        final String text;

        Ending(int pid, boolean failed, String text) {
            this(pid, failed, false, text);
        }

        Ending(int pid, boolean failed, boolean killed, String text) {
            this.pid = pid;
            this.failed = failed;
            this.killed = killed;
            this.text = text == null ? "" : text;
        }
    }

    static final class Failure {
        final String key;
        final long at;
        final String reason;

        Failure(String key, long at, String reason) {
            this.key = key;
            this.at = at;
            this.reason = reason;
        }
    }

    /**
     * The persistent record: the last driver that presented a frame, failed drivers, what each one reported and the
     * player's rating of its picture.
     */
    static final class Record {
        String lastPresented = "";
        String lastPresentedName = "";
        final List<Failure> failures = new ArrayList<>();
        final Map<String, String[]> seen = new LinkedHashMap<>();
        final Map<String, String> ratings = new LinkedHashMap<>();

        Failure failure(String key) {
            for (Failure failure : failures) if (failure.key.equals(key)) return failure;
            return null;
        }

        String rating(String key) {
            return ratings.getOrDefault(key, "");
        }
    }

    private DriverHealth() {}

    static Attempt attempt(File root) {
        Map<String, String> values = keyValues(read(new File(root, ATTEMPT)));
        if (!values.containsKey("key")) return null;
        Attempt attempt = new Attempt();
        attempt.key = values.get("key");
        attempt.name = values.getOrDefault("name", "");
        attempt.library = values.getOrDefault("library", "");
        attempt.family = values.getOrDefault("family", "");
        attempt.stage = values.getOrDefault("stage", "");
        attempt.reason = values.getOrDefault("reason", "");
        attempt.pid = (int) number(values.get("pid"));
        attempt.started = number(values.get("started"));
        return attempt;
    }

    static Record record(File root) {
        Record record = new Record();
        for (String line : read(new File(root, HEALTH)).split("\n")) {
            String[] fields = line.split("\t", -1);
            // 2.1.0 development builds wrote last_good for the same fact: a presented frame.
            if (fields.length == 2 && (fields[0].equals("last_presented") || fields[0].equals("last_good"))) record.lastPresented = fields[1];
            else if (fields.length == 2 && (fields[0].equals("last_presented_name") || fields[0].equals("last_good_name"))) record.lastPresentedName = fields[1];
            else if (fields.length == 3 && fields[0].equals("rated") && validRating(fields[2])) record.ratings.put(fields[1], fields[2]);
            else if (fields.length == 4 && fields[0].equals("failed")) record.failures.add(new Failure(fields[1], number(fields[2]), fields[3]));
            else if (fields.length == 4 && fields[0].equals("seen")) record.seen.put(fields[1], new String[] {fields[2], fields[3]});
        }
        return record;
    }

    /** The failed driver keys, one per line, for the native policy (Facts::blocked). */
    static String blocked(File root) {
        StringBuilder out = new StringBuilder();
        for (Failure failure : record(root).failures) out.append(failure.key).append('\n');
        return out.toString();
    }

    /**
     * The game in process {@code pid} presented its first frame on the driver of the attempt: it starts. The attempt is
     * closed, the driver becomes the last one that presented and any earlier failure of it is forgotten. The player's
     * rating of its picture is kept: a frame can be black or broken.
     */
    static boolean succeeded(File root, int pid, String api, String device) throws IOException {
        Attempt attempt = attempt(root);
        if (attempt == null || attempt.pid != pid) return false;
        Record record = record(root);
        record.lastPresented = attempt.key;
        record.lastPresentedName = attempt.name;
        record.failures.removeIf(failure -> failure.key.equals(attempt.key));
        record.seen.remove(attempt.key);
        record.seen.put(attempt.key, new String[] {clean(api), clean(device)});
        write(root, record);
        delete(new File(root, ATTEMPT));
        return true;
    }

    /**
     * Closes an attempt whose process has ended. {@code ending} is how it ended when the caller knows (the game's own
     * process), or null; {@code alive} says whether a process id is still one of the app's. Returns the failure
     * recorded, or null when there was none.
     */
    static String settle(File root, Ending ending, IntPredicate alive, long now) throws IOException {
        Attempt attempt = attempt(root);
        if (attempt == null || attempt.key.isEmpty() || "system".equals(attempt.key)) return null;
        if (attempt.pid > 0 && alive.test(attempt.pid)) return null;
        Ending known = ending != null && (ending.pid <= 0 || ending.pid == attempt.pid) ? ending : null;
        String reason = failureReason(attempt, known);
        if (reason != null) {
            Record record = record(root);
            record.failures.removeIf(failure -> failure.key.equals(attempt.key));
            record.failures.add(new Failure(attempt.key, now, clean(reason)));
            while (record.failures.size() > MOST_FAILURES) record.failures.remove(0);
            write(root, record);
        }
        delete(new File(root, ATTEMPT));
        return reason;
    }

    /** Null when the ended start does not show a problem of the driver. */
    static String failureReason(Attempt attempt, Ending ending) {
        String what = attempt.name.isEmpty() ? attempt.key : attempt.name;
        switch (attempt.stage) {
            case "failed":
                return what + " did not start: " + (attempt.reason.isEmpty() ? "load error" : attempt.reason);
            case "fatal":
                return what + " stopped the game with a fatal GPU error before the first frame ("
                        + (attempt.reason.isEmpty() ? "GPU library assertion failed" : attempt.reason) + ")";
            case "loading":
                if (ending != null && (!ending.failed || killedOnly(attempt, ending))) return null;
                return what + " stopped the process while it was being loaded"
                        + (ending == null ? "" : " (" + firstLine(ending.text) + ")");
            case "instance":
                if (ending == null || !ending.failed || killedOnly(attempt, ending)) return null;
                return what + " failed before the renderer created its Vulkan device (" + firstLine(ending.text) + ")";
            case "device":
                if (ending == null || !ending.failed || !blamesDriver(attempt, ending.text)) return null;
                return what + " failed before the first frame (" + firstLine(ending.text) + ")";
            default:
                return null;
        }
    }

    /** A kill from outside with no sign of the driver: the player or the system ended the process. */
    private static boolean killedOnly(Attempt attempt, Ending ending) {
        return ending.killed && !blamesDriver(attempt, ending.text);
    }

    /** After the device exists, only a crash inside the driver, a lost device or a renderer stop names the driver. */
    static boolean blamesDriver(Attempt attempt, String text) {
        String lower = text.toLowerCase(Locale.ROOT);
        if (!attempt.library.isEmpty() && text.contains(attempt.library)) return true;
        return lower.contains("device_lost") || lower.contains("device lost") || lower.contains("stop: vulkan")
                || lower.contains("video core initialization failed") || lower.contains("no frame was presented");
    }

    /** The player retries a failed driver. */
    static void retry(File root, String key) throws IOException {
        Record record = record(root);
        if (record.failures.removeIf(failure -> failure.key.equals(key))) write(root, record);
    }

    static boolean validRating(String rating) {
        return GOOD.equals(rating) || BAD.equals(rating);
    }

    /** The player's word on the picture a driver showed: "good", "bad" or "clear". The system driver can be rated too. */
    static void rate(File root, String key, String rating) throws IOException {
        if (key == null || clean(key).isEmpty() || !clean(key).equals(key)) throw new IOException("no driver named");
        if (!validRating(rating) && !"clear".equals(rating)) throw new IOException("unknown rating " + rating);
        Record record = record(root);
        record.ratings.remove(key);
        if (validRating(rating)) record.ratings.put(key, rating);
        write(root, record);
    }

    /** A removed package leaves no record behind. */
    static void forget(File root, String key) throws IOException {
        Record record = record(root);
        boolean changed = record.failures.removeIf(failure -> failure.key.equals(key)) | record.seen.remove(key) != null
                | record.ratings.remove(key) != null;
        if (key.equals(record.lastPresented)) {
            record.lastPresented = "";
            record.lastPresentedName = "";
            changed = true;
        }
        if (changed) write(root, record);
        Attempt attempt = attempt(root);
        if (attempt != null && attempt.key.equals(key)) delete(new File(root, ATTEMPT));
    }

    private static void write(File root, Record record) throws IOException {
        StringBuilder text = new StringBuilder();
        if (!record.lastPresented.isEmpty()) {
            text.append("last_presented\t").append(clean(record.lastPresented)).append('\n');
            text.append("last_presented_name\t").append(clean(record.lastPresentedName)).append('\n');
        }
        for (Failure failure : record.failures) {
            text.append("failed\t").append(clean(failure.key)).append('\t').append(failure.at).append('\t')
                    .append(clean(failure.reason)).append('\n');
        }
        List<String> keys = new ArrayList<>(record.seen.keySet());
        for (int i = Math.max(0, keys.size() - MOST_SEEN); i < keys.size(); i++) {
            String[] seen = record.seen.get(keys.get(i));
            text.append("seen\t").append(clean(keys.get(i))).append('\t').append(clean(seen[0])).append('\t')
                    .append(clean(seen[1])).append('\n');
        }
        List<String> rated = new ArrayList<>(record.ratings.keySet());
        for (int i = Math.max(0, rated.size() - MOST_SEEN); i < rated.size(); i++) {
            text.append("rated\t").append(clean(rated.get(i))).append('\t').append(record.ratings.get(rated.get(i)))
                    .append('\n');
        }
        if (!root.isDirectory() && !root.mkdirs()) throw new IOException("cannot create " + root);
        File temp = new File(root, HEALTH + ".tmp");
        try (OutputStream out = new FileOutputStream(temp)) {
            out.write(text.toString().getBytes(StandardCharsets.UTF_8));
        }
        replaceWith(temp, new File(root, HEALTH));
    }

    /** Atomic where the filesystem allows it; a plain rename cannot replace a file on every desktop JDK. */
    static void replaceWith(File temp, File target) throws IOException {
        try {
            Files.move(temp.toPath(), target.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING,
                    java.nio.file.StandardCopyOption.ATOMIC_MOVE);
        } catch (java.nio.file.AtomicMoveNotSupportedException e) {
            Files.move(temp.toPath(), target.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);
        }
    }

    static String clean(String text) {
        if (text == null) return "";
        String one = text.replace('\t', ' ').replace('\n', ' ').replace('\r', ' ').trim();
        return one.length() > MOST_REASON ? one.substring(0, MOST_REASON) : one;
    }

    private static String firstLine(String text) {
        String trimmed = text.trim();
        int end = trimmed.indexOf('\n');
        return end < 0 ? trimmed : trimmed.substring(0, end).trim();
    }

    private static Map<String, String> keyValues(String text) {
        Map<String, String> out = new LinkedHashMap<>();
        for (String line : text.split("\n")) {
            int eq = line.indexOf('=');
            if (eq > 0) out.put(line.substring(0, eq).trim(), line.substring(eq + 1).trim());
        }
        return out;
    }

    private static long number(String text) {
        try {
            return text == null ? 0 : Long.parseLong(text.trim());
        } catch (NumberFormatException e) {
            return 0;
        }
    }

    private static String read(File file) {
        try {
            if (!file.isFile() || file.length() > 64 * 1024) return "";
            return new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";
        }
    }

    private static void delete(File file) throws IOException {
        if (file.exists() && !file.delete()) throw new IOException("cannot remove " + file.getName());
    }
}
