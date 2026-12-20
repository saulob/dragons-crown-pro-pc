// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * How a game session ended, as "[outcome]" lines at the end of its session log: what the system recorded about the
 * process (ApplicationExitInfo, read by the caller) and, for a native crash, the crashing thread from the system's
 * tombstone. The Bug Report reads these lines (launcher/incident_report.cpp). Plain Java, testable on a desktop JDK.
 */
final class SessionOutcome {
    static final String SOURCE = "outcome";
    static final int MOST_FRAMES = 24;
    static final int MOST_TRACE_BYTES = 6 * 1024;
    /** Tombstones are read up to this size; the crashing thread usually comes well before it. */
    static final int MOST_TOMBSTONE_BYTES = 4 << 20;

    // android.app.ApplicationExitInfo.REASON_* (stable public API values).
    static final int REASON_UNKNOWN = 0;
    static final int REASON_EXIT_SELF = 1;
    static final int REASON_SIGNALED = 2;
    static final int REASON_LOW_MEMORY = 3;
    static final int REASON_CRASH = 4;
    static final int REASON_CRASH_NATIVE = 5;
    static final int REASON_ANR = 6;
    static final int REASON_INITIALIZATION_FAILURE = 7;
    static final int REASON_EXCESSIVE_RESOURCE_USAGE = 9;
    static final int REASON_USER_REQUESTED = 10;
    static final int REASON_USER_STOPPED = 11;
    static final int REASON_OTHER = 13;
    static final int REASON_FREEZER = 14;

    private static final String[] REASON_NAMES = {"unknown", "exit self", "signaled", "low memory", "crash",
            "crash native", "anr", "initialization failure", "permission change", "excessive resource usage",
            "user requested", "user stopped", "dependency died", "other", "freezer", "package state change",
            "package updated"};

    /** What the system recorded about one ended process. */
    static final class Exit {
        int pid;
        int reason = REASON_UNKNOWN;
        int status;
        long timestamp;
        long pssKb;
        long rssKb;
        String description = "";
        byte[] trace;
    }

    private SessionOutcome() {}

    /** Ended from outside (SIGKILL, a kill by the system or the player): alone it proves no crash and no lack of memory. */
    static boolean killed(Exit exit) {
        if (exit == null) return false;
        switch (exit.reason) {
            case REASON_SIGNALED: return exit.status == 9;
            case REASON_LOW_MEMORY:
            case REASON_USER_REQUESTED:
            case REASON_USER_STOPPED:
            case REASON_OTHER:
            case REASON_FREEZER: return true;
            default: return false;
        }
    }

    static String reasonName(int reason) {
        return reason >= 0 && reason < REASON_NAMES.length ? REASON_NAMES[reason] : "reason " + reason;
    }

    static String signalName(int signal) {
        switch (signal) {
            case 4: return "SIGILL";
            case 5: return "SIGTRAP";
            case 6: return "SIGABRT";
            case 7: return "SIGBUS";
            case 8: return "SIGFPE";
            case 9: return "SIGKILL";
            case 11: return "SIGSEGV";
            case 15: return "SIGTERM";
            default: return "signal " + signal;
        }
    }

    /** The one-line result; {@code leftNormally} when the game screen returned its own result. */
    static String result(Exit exit, boolean leftNormally) {
        if (exit == null) return leftNormally ? "ended normally" : "ended without a result; the system recorded no reason";
        switch (exit.reason) {
            case REASON_CRASH_NATIVE: return "native crash (" + signalName(exit.status) + ")";
            case REASON_CRASH: return "Java crash";
            case REASON_ANR: return "not responding (ANR)";
            case REASON_LOW_MEMORY: return "ended by the system for low memory";
            case REASON_EXCESSIVE_RESOURCE_USAGE: return "ended by the system for excessive resource use";
            case REASON_INITIALIZATION_FAILURE: return "failed to start";
            case REASON_SIGNALED: return leftNormally ? "ended normally" : "ended by " + signalName(exit.status);
            case REASON_USER_REQUESTED: return "closed by the user (force stop or recent apps)";
            case REASON_USER_STOPPED: return "stopped by the user";
            case REASON_EXIT_SELF: return leftNormally ? "ended normally" : "the process exited (status " + exit.status + ")";
            default: return leftNormally ? "ended normally" : "ended: " + reasonName(exit.reason);
        }
    }

    /** A session failed unless the player left it, or the system ended it in a way the player asked for. */
    static boolean failed(Exit exit, boolean leftNormally) {
        if (exit == null) return !leftNormally;
        switch (exit.reason) {
            case REASON_CRASH_NATIVE:
            case REASON_CRASH:
            case REASON_ANR:
            case REASON_LOW_MEMORY:
            case REASON_EXCESSIVE_RESOURCE_USAGE:
            case REASON_INITIALIZATION_FAILURE:
                return true;
            case REASON_USER_REQUESTED:
            case REASON_USER_STOPPED:
                return false;
            default:
                return !leftNormally;
        }
    }

    /** Only a run the player left normally loses its log, and only with Detailed logging off. */
    static boolean discardsLog(Exit exit, boolean leftNormally, boolean detailed) {
        return !detailed && leftNormally && !failed(exit, true);
    }

    /** The block appended to the session log; {@code seconds} is the session's length, negative when unknown. */
    static String format(String session, Exit exit, boolean leftNormally, String gameResult, long seconds) {
        StringBuilder out = new StringBuilder();
        out.append("session: ").append(session);
        if (exit != null && exit.pid > 0) out.append(", pid ").append(exit.pid);
        if (seconds >= 0) out.append(", ").append(seconds).append(" s");
        out.append('\n');
        out.append("failed: ").append(failed(exit, leftNormally) ? "yes" : "no").append('\n');
        out.append("result: ").append(result(exit, leftNormally)).append('\n');
        if (gameResult != null && !gameResult.isEmpty()) out.append("game screen result: ").append(firstLine(gameResult)).append('\n');
        if (exit == null) {
            out.append("system exit record: not available\n");
            return out.toString();
        }
        out.append("system exit record: ").append(reasonName(exit.reason)).append(", status ").append(exit.status);
        if (exit.description != null && !exit.description.isEmpty()) out.append(", \"").append(firstLine(exit.description)).append('"');
        out.append('\n');
        if (exit.pssKb > 0 || exit.rssKb > 0) {
            out.append(String.format(Locale.ROOT, "memory at exit: pss %d MiB, rss %d MiB%n", exit.pssKb / 1024, exit.rssKb / 1024));
        }
        if (exit.trace != null && exit.trace.length > 0) {
            if (exit.reason == REASON_CRASH_NATIVE) out.append(tombstoneSummary(exit.trace));
            else if (exit.reason == REASON_ANR) out.append(traceHead(exit.trace));
        } else if (exit.reason == REASON_CRASH_NATIVE) {
            out.append("crash details: the system kept no tombstone for this process\n");
        }
        return out.toString();
    }

    private static String firstLine(String text) {
        int end = text.indexOf('\n');
        return (end < 0 ? text : text.substring(0, end)).trim();
    }

    /** The start of an ANR trace, bounded and cut at a line. */
    static String traceHead(byte[] trace) {
        int length = Math.min(trace.length, MOST_TRACE_BYTES);
        String text = new String(trace, 0, length, StandardCharsets.UTF_8);
        if (length < trace.length) {
            int line = text.lastIndexOf('\n');
            if (line > 0) text = text.substring(0, line);
        }
        StringBuilder out = new StringBuilder("ANR trace (first " + length + " of " + trace.length + " bytes):\n");
        for (String line : text.split("\n")) out.append("  ").append(line).append('\n');
        return out.toString();
    }

    static byte[] readAll(InputStream in, int most) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buffer = new byte[16384];
        for (int n; (n = in.read(buffer)) > 0 && out.size() < most; ) out.write(buffer, 0, Math.min(n, most - out.size()));
        return out.toByteArray();
    }

    // ---- the tombstone (system/core/debuggerd/proto/tombstone.proto), only the fields the report needs

    private static final class Reader {
        final byte[] data;
        int at;
        final int end;

        Reader(byte[] data, int start, int end) {
            this.data = data;
            this.at = start;
            this.end = end;
        }

        boolean more() {
            return at < end;
        }

        long varint() {
            long value = 0;
            for (int shift = 0; shift < 64; shift += 7) {
                if (at >= end) throw new IllegalArgumentException("truncated varint");
                int b = data[at++] & 0xff;
                value |= (long) (b & 0x7f) << shift;
                if ((b & 0x80) == 0) return value;
            }
            throw new IllegalArgumentException("varint too long");
        }

        /** The [start, end) of a length-delimited field. */
        int[] bytes() {
            long length = varint();
            if (length < 0 || length > end - at) throw new IllegalArgumentException("bad length");
            int[] span = {at, at + (int) length};
            at += (int) length;
            return span;
        }

        String string(int[] span) {
            return new String(data, span[0], span[1] - span[0], StandardCharsets.UTF_8);
        }

        void skip(int wire) {
            switch (wire) {
                case 0: varint(); break;
                case 1: at += 8; break;
                case 2: bytes(); break;
                case 5: at += 4; break;
                default: throw new IllegalArgumentException("wire type " + wire);
            }
            if (at > end) throw new IllegalArgumentException("truncated field");
        }
    }

    private static final class Frame {
        long relPc;
        String function = "";
        long functionOffset;
        String file = "";
        String buildId = "";
    }

    private static final class Thread {
        int id;
        String name = "";
        final List<Frame> frames = new ArrayList<>();
    }

    /** Signal, fault address, abort message and the crashing thread's backtrace; never memory, registers or logs. */
    static String tombstoneSummary(byte[] data) {
        try {
            return decodeTombstone(data);
        } catch (RuntimeException e) {
            return "crash details: the tombstone could not be read (" + e.getMessage() + ")\n";
        }
    }

    private static String decodeTombstone(byte[] data) {
        Reader r = new Reader(data, 0, data.length);
        int tid = 0;
        int signal = 0, code = 0;
        String signalName = "", codeName = "", abort = "";
        boolean hasFault = false;
        long fault = 0;
        List<String> causes = new ArrayList<>();
        List<Thread> threads = new ArrayList<>();
        String cut = null;
        try {
            while (r.more()) {
                long key = r.varint();
                int field = (int) (key >>> 3), wire = (int) (key & 7);
                if (field == 6 && wire == 0) tid = (int) r.varint();
                else if (field == 10 && wire == 2) {
                    int[] span = r.bytes();
                    Reader s = new Reader(data, span[0], span[1]);
                    while (s.more()) {
                        long k = s.varint();
                        int f = (int) (k >>> 3), w = (int) (k & 7);
                        if (f == 1 && w == 0) signal = (int) s.varint();
                        else if (f == 2 && w == 2) signalName = s.string(s.bytes());
                        else if (f == 3 && w == 0) code = (int) s.varint();
                        else if (f == 4 && w == 2) codeName = s.string(s.bytes());
                        else if (f == 8 && w == 0) hasFault = s.varint() != 0;
                        else if (f == 9 && w == 0) fault = s.varint();
                        else s.skip(w);
                    }
                } else if (field == 14 && wire == 2) abort = r.string(r.bytes());
                else if (field == 15 && wire == 2) {
                    int[] span = r.bytes();
                    Reader c = new Reader(data, span[0], span[1]);
                    while (c.more()) {
                        long k = c.varint();
                        if ((k >>> 3) == 1 && (k & 7) == 2) causes.add(c.string(c.bytes()));
                        else c.skip((int) (k & 7));
                    }
                } else if (field == 16 && wire == 2) {
                    int[] span = r.bytes();
                    Thread thread = entryThread(data, span[0], span[1]);
                    if (thread != null) threads.add(thread);
                } else r.skip(wire);
            }
        } catch (IllegalArgumentException e) {
            // A tombstone read up to MOST_TOMBSTONE_BYTES ends mid-field; what came before it is still valid.
            if (signal == 0 && threads.isEmpty()) throw e;
            cut = e.getMessage();
        }
        StringBuilder out = new StringBuilder();
        out.append("crash: signal ").append(signal);
        if (!signalName.isEmpty()) out.append(" (").append(signalName).append(')');
        out.append(", code ").append(code);
        if (!codeName.isEmpty()) out.append(" (").append(codeName).append(')');
        if (hasFault) out.append(String.format(Locale.ROOT, ", fault address 0x%x", fault));
        out.append('\n');
        if (!abort.isEmpty()) out.append("abort message: ").append(firstLine(abort)).append('\n');
        for (String cause : causes) out.append("cause: ").append(firstLine(cause)).append('\n');
        if (cut != null) out.append("crash details: the tombstone was cut short (").append(cut).append(")\n");
        Thread crashed = null;
        for (Thread thread : threads) if (thread.id == tid) crashed = thread;
        if (crashed == null) {
            out.append("crash thread: not in the tombstone\n");
            return out.toString();
        }
        out.append("crash thread: ").append(crashed.name.isEmpty() ? "unnamed" : crashed.name).append(" (tid ")
                .append(crashed.id).append(")\n");
        int shown = Math.min(crashed.frames.size(), MOST_FRAMES);
        for (int i = 0; i < shown; ++i) {
            Frame frame = crashed.frames.get(i);
            out.append(String.format(Locale.ROOT, "  #%02d pc %016x  %s", i, frame.relPc, baseName(frame.file)));
            if (!frame.function.isEmpty()) out.append(" (").append(frame.function).append('+').append(frame.functionOffset).append(')');
            if (!frame.buildId.isEmpty()) out.append(" (BuildId: ").append(frame.buildId).append(')');
            out.append('\n');
        }
        if (crashed.frames.size() > shown) out.append("  ... ").append(crashed.frames.size() - shown).append(" more frames\n");
        return out.toString();
    }

    /** A map<uint32, Thread> entry: key 1, value 2. */
    private static Thread entryThread(byte[] data, int start, int end) {
        Reader e = new Reader(data, start, end);
        Thread thread = null;
        while (e.more()) {
            long k = e.varint();
            if ((k >>> 3) == 2 && (k & 7) == 2) {
                int[] span = e.bytes();
                thread = thread(data, span[0], span[1]);
            } else e.skip((int) (k & 7));
        }
        return thread;
    }

    private static Thread thread(byte[] data, int start, int end) {
        Reader t = new Reader(data, start, end);
        Thread thread = new Thread();
        while (t.more()) {
            long k = t.varint();
            int f = (int) (k >>> 3), w = (int) (k & 7);
            if (f == 1 && w == 0) thread.id = (int) t.varint();
            else if (f == 2 && w == 2) thread.name = t.string(t.bytes());
            else if (f == 4 && w == 2) {
                int[] span = t.bytes();
                thread.frames.add(frame(data, span[0], span[1]));
            } else t.skip(w);
        }
        return thread;
    }

    private static Frame frame(byte[] data, int start, int end) {
        Reader b = new Reader(data, start, end);
        Frame frame = new Frame();
        while (b.more()) {
            long k = b.varint();
            int f = (int) (k >>> 3), w = (int) (k & 7);
            if (f == 1 && w == 0) frame.relPc = b.varint();
            else if (f == 4 && w == 2) frame.function = b.string(b.bytes());
            else if (f == 5 && w == 0) frame.functionOffset = b.varint();
            else if (f == 6 && w == 2) frame.file = b.string(b.bytes());
            else if (f == 8 && w == 2) frame.buildId = b.string(b.bytes());
            else b.skip(w);
        }
        return frame;
    }

    /** A library's file name without the install path (which names the app's private install folder). */
    static String baseName(String file) {
        if (file == null || file.isEmpty()) return "<unknown>";
        int slash = file.lastIndexOf('/');
        return slash >= 0 && slash + 1 < file.length() ? file.substring(slash + 1) : file;
    }
}
