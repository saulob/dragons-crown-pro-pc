// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;

/**
 * Numbered session logs (logs/dcp_android_NNN.log, newest 10 kept) shared by the launcher and the native worker
 * process. Plain java.io only, so the logic is testable on a desktop JDK.
 */
final class DiagnosticLog {
    static final String PREFIX = "dcp_android_";
    static final String SUFFIX = ".log";
    static final int KEEP = 10;
    private static final int MAX_NUMBER = 99999;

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
        return log;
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
