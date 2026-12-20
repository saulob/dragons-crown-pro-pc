// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Numbered session logs (logs/dcp_android_NNN.log): one per launcher start and one per game run, so a game's log holds
 * that run only. Bounded by count and total size. Plain Java only, so the logic is testable on a desktop JDK.
 */
final class DiagnosticLog {
    static final String PREFIX = "dcp_android_";
    static final String SUFFIX = ".log";
    static final int KEEP = 30;
    static final long MOST_TOTAL_BYTES = 64L << 20;
    static final String SESSION = "session";
    static final String LAUNCHER_SESSION = "launcher session";
    static final String GAME_SESSION = "game session";
    /** The launcher's Detailed logging in dcp.ini; off, a session that ended normally leaves no log, as on the desktop. */
    static final String DETAILED_KEY = "detailed_logging";
    private static final int MAX_NUMBER = 99999;
    private static final int HEAD_BYTES = 64 * 1024;
    private static final int TAIL_BYTES = 16 * 1024;
    private static final Pattern PID = Pattern.compile("\\] native library: .*, pid (\\d+)");
    private static final Pattern STARTED = Pattern.compile("\\[session] " + GAME_SESSION + " .*, started at (\\d+) ms");

    private DiagnosticLog() {}

    /** The session number of a log file name, or -1 for any other name. */
    static int number(String name) {
        if (name == null || !name.startsWith(PREFIX) || !name.endsWith(SUFFIX)) return -1;
        String digits = name.substring(PREFIX.length(), name.length() - SUFFIX.length());
        if (digits.isEmpty() || digits.length() > 5) return -1;
        for (int i = 0; i < digits.length(); ++i) {
            if (digits.charAt(i) < '0' || digits.charAt(i) > '9') return -1;
        }
        int n = Integer.parseInt(digits);
        return n <= MAX_NUMBER ? n : -1;
    }

    /** Session logs in {@code dir}, newest first. */
    static List<File> sessions(File dir) {
        List<File> logs = new ArrayList<>();
        File[] files = dir.listFiles();
        if (files == null) return logs;
        for (File file : files) {
            if (file.isFile() && number(file.getName()) > 0) logs.add(file);
        }
        logs.sort((a, b) -> Integer.compare(number(b.getName()), number(a.getName())));
        return logs;
    }

    /** Creates the next numbered session log in {@code dir} and deletes the ones beyond the newest {@link #KEEP}. */
    static File openSession(File dir) throws IOException {
        return openSession(dir, MOST_TOTAL_BYTES);
    }

    static File openSession(File dir, long mostTotalBytes) throws IOException {
        if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("cannot create " + dir);
        List<File> existing = sessions(dir);
        int highest = existing.isEmpty() ? 0 : number(existing.get(0).getName());
        if (highest >= MAX_NUMBER) throw new IOException("session log numbers are exhausted in " + dir);
        for (File old : existing) {
            // Only names this class produces, directly inside the log directory.
            if (number(old.getName()) <= highest - (KEEP - 1) && old.getParentFile().equals(dir) && !old.delete()) {
                throw new IOException("cannot delete the old session log " + old.getName());
            }
        }
        File log = new File(dir, String.format(Locale.ROOT, "%s%03d%s", PREFIX, highest + 1, SUFFIX));
        if (!log.createNewFile() && log.length() > 0) throw new IOException(log.getName() + " already exists");
        trimTotal(dir, log, mostTotalBytes);
        return log;
    }

    /** The oldest sessions go while all of them together exceed {@code most}; the two newest always stay. */
    private static void trimTotal(File dir, File newest, long most) throws IOException {
        List<File> logs = sessions(dir);
        long total = 0;
        for (File log : logs) total += log.length();
        for (int i = logs.size() - 1; i >= 2 && total > most; --i) {
            File old = logs.get(i);
            if (old.equals(newest) || !old.getParentFile().equals(dir)) continue;
            long length = old.length();
            if (!old.delete()) throw new IOException("cannot delete the old session log " + old.getName());
            total -= length;
        }
    }

    /** The first lines of a session log: the launcher's or the game's, so the Bug Report can tell them apart. */
    static void writeLauncherHeader(File log, String build) throws IOException {
        append(log, SESSION, LAUNCHER_SESSION + " " + log.getName() + ", build " + build + ", started at "
                + System.currentTimeMillis() + " ms");
    }

    static void writeGameHeader(File log, String build, String launcherLog, long startedAt) throws IOException {
        append(log, SESSION, GAME_SESSION + " " + log.getName() + ", build " + build + ", launcher log " + launcherLog
                + ", started at " + startedAt + " ms");
    }

    /** On, the default, for anything but an explicit off. */
    static boolean detailed(String ini) {
        String value = AndroidText.value(ini, DETAILED_KEY);
        return !value.equals("0") && !value.equals("false");
    }

    /** From `game`/user/dcp.ini; on without one. */
    static boolean detailed(File game) {
        try {
            return detailed(new String(Files.readAllBytes(new File(new File(game, "user"), "dcp.ini").toPath()),
                    StandardCharsets.UTF_8));
        } catch (IOException | RuntimeException e) {
            return true;
        }
    }

    /** Deletes one session log of {@code dir}; any other path is left alone. */
    static boolean discard(File dir, File log) {
        return number(log.getName()) > 0 && dir.equals(log.getParentFile()) && log.isFile() && log.delete();
    }

    static String head(File log) {
        return read(log, 0, HEAD_BYTES);
    }

    static String tail(File log) {
        long length = log.length();
        return read(log, Math.max(0, length - TAIL_BYTES), TAIL_BYTES);
    }

    private static String read(File log, long offset, int most) {
        try (RandomAccessFile in = new RandomAccessFile(log, "r")) {
            in.seek(offset);
            byte[] bytes = new byte[(int) Math.min(most, Math.max(0, in.length() - offset))];
            in.readFully(bytes);
            return new String(bytes, StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";
        }
    }

    static boolean isGameSession(String head) {
        return head.contains("[" + SESSION + "] " + GAME_SESSION + " ");
    }

    static boolean hasOutcome(String tail) {
        return tail.contains(" [" + SessionOutcome.SOURCE + "] ");
    }

    /** The game process's pid from its native library line; 0 when the process never got that far. */
    static int pid(String head) {
        int pid = 0;
        Matcher m = PID.matcher(head);
        while (m.find()) pid = Integer.parseInt(m.group(1));
        return pid;
    }

    static long startedAt(String head) {
        Matcher m = STARTED.matcher(head);
        return m.find() ? Long.parseLong(m.group(1)) : 0;
    }

    /** "HH:mm:ss.SSS [source] line" for every line of {@code text}. */
    static String format(long millis, String source, String text) {
        String stamp = new SimpleDateFormat("HH:mm:ss.SSS", Locale.ROOT).format(new Date(millis));
        StringBuilder out = new StringBuilder();
        for (String line : text.split("\n", -1)) {
            if (line.isEmpty() && out.length() > 0) continue;
            out.append(stamp).append(" [").append(source).append("] ").append(line).append('\n');
        }
        return out.toString();
    }

    /**
     * Appends a block in a single write on an O_APPEND descriptor: the kernel holds it as soon as this returns, so it
     * survives a crash of this process, and lines from the other process never land inside it.
     */
    static void append(File log, String source, String text) throws IOException {
        byte[] bytes = format(System.currentTimeMillis(), source, text).getBytes(StandardCharsets.UTF_8);
        try (FileOutputStream out = new FileOutputStream(log, true)) {
            out.write(bytes);
        }
    }

    /**
     * Writes {@code header}, the current session log and up to {@code previous} earlier sessions (newest first) to
     * {@code out}. Returns the bytes written; a missing current log is reported in the output, never skipped silently.
     */
    static long export(File dir, File current, String header, int previous, OutputStream out) throws IOException {
        long written = write(out, header.endsWith("\n") ? header : header + "\n");
        if (current == null) {
            written += write(out, "\n== current session log: not created (see the header) ==\n");
        } else {
            written += copy(current, "current session", out);
        }
        int added = 0;
        for (File log : sessions(dir)) {
            if (added >= previous) break;
            if (log.equals(current)) continue;
            written += copy(log, "previous session", out);
            ++added;
        }
        if (added == 0) written += write(out, "\n== no previous session logs ==\n");
        out.flush();
        return written;
    }

    private static long copy(File log, String label, OutputStream out) throws IOException {
        long written = write(out, "\n== " + label + " " + log.getName() + " (" + log.length() + " bytes) ==\n");
        try (InputStream in = new FileInputStream(log)) {
            byte[] buffer = new byte[65536];
            for (int n; (n = in.read(buffer)) > 0; ) {
                out.write(buffer, 0, n);
                written += n;
            }
        } catch (IOException e) {
            written += write(out, "(unreadable: " + e.getMessage() + ")\n");
        }
        return written;
    }

    static long write(OutputStream out, String text) throws IOException {
        byte[] bytes = text.getBytes(StandardCharsets.UTF_8);
        out.write(bytes);
        return bytes.length;
    }
}
