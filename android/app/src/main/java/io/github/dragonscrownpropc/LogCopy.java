// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Properties;
import java.util.zip.CRC32;

/**
 * Keeps filtered copies of the session logs and driver records where adb can read them. The originals are only read.
 * Plain java only, so the logic is testable on a desktop JDK.
 */
final class LogCopy {
    static final int KEEP = 10;
    static final int CHUNK = 1 << 20;
    static final String RECORD_FOLDER = "driver/";

    /** Removes private text from whole lines. */
    interface Filter {
        byte[] apply(byte[] lines) throws IOException;
    }

    interface Target {
        boolean holds(String name, String ref);

        /** Writes or appends to the copy and returns its reference; an empty {@code ref} asks for a new copy. */
        String write(String name, String ref, byte[] bytes, boolean append) throws IOException;

        void delete(String name, String ref) throws IOException;

        default void keepOnly(List<String> sessions) throws IOException {}
    }

    static final class FileTarget implements Target {
        private final File dir;

        FileTarget(File dir) {
            this.dir = dir;
        }

        @Override
        public boolean holds(String name, String ref) {
            return new File(dir, name).isFile();
        }

        @Override
        public String write(String name, String ref, byte[] bytes, boolean append) throws IOException {
            File file = new File(dir, name);
            File folder = file.getParentFile();
            if (!folder.isDirectory() && !folder.mkdirs()) throw new IOException("cannot create " + folder);
            // A new file, not a rewritten one: a copy left with an owner-only mode would stay unreadable to adb.
            if (!append && file.exists() && !file.delete()) throw new IOException("cannot replace " + name);
            try (FileOutputStream out = new FileOutputStream(file, append)) {
                out.write(bytes);
            }
            // Best effort: external storage may decide the mode itself.
            file.setReadable(true, false);
            return "";
        }

        @Override
        public void delete(String name, String ref) throws IOException {
            File file = new File(dir, name);
            if (file.exists() && !file.delete()) throw new IOException("cannot delete " + name);
        }

        @Override
        public void keepOnly(List<String> sessions) throws IOException {
            File[] files = dir.listFiles();
            if (files == null) return;
            for (File file : files) {
                String name = file.getName();
                boolean leftover = name.startsWith(DiagnosticLog.PREFIX) && name.endsWith(DiagnosticLog.SUFFIX + ".tmp");
                if (leftover || (DiagnosticLog.number(name) > 0 && !sessions.contains(name))) delete(name, "");
            }
        }
    }

    private LogCopy() {}

    /** Brings the copy of one session log up to date with what was appended to it. */
    static synchronized void session(File state, Target target, Filter filter, File log) throws IOException {
        try (Store store = new Store(state)) {
            append(store, target, filter, log);
        }
    }

    /** The newest {@link #KEEP} sessions and the driver records; copies of anything older are removed. */
    static synchronized void all(File state, Target target, Filter filter, File logs, File records, String... names)
            throws IOException {
        try (Store store = new Store(state)) {
            List<File> sessions = DiagnosticLog.sessions(logs);
            sessions = sessions.subList(0, Math.min(KEEP, sessions.size()));
            List<String> kept = new ArrayList<>();
            for (File log : sessions) kept.add(log.getName());
            for (String name : store.names()) {
                if (DiagnosticLog.number(name) > 0 && !kept.contains(name)) drop(store, target, name);
            }
            target.keepOnly(kept);
            for (File log : sessions) append(store, target, filter, log);
            for (String name : names) record(store, target, filter, RECORD_FOLDER + name, new File(records, name));
        }
    }

    static synchronized void clear(File state, Target target) throws IOException {
        try (Store store = new Store(state)) {
            for (String name : store.names()) drop(store, target, name);
            target.keepOnly(new ArrayList<>());
        }
    }

    private static void append(Store store, Target target, Filter filter, File log) throws IOException {
        if (!log.isFile()) return;
        String name = log.getName();
        String ref = store.ref(name);
        long mark = store.offset(name);
        boolean held = ref != null && target.holds(name, ref);
        boolean append = held && mark >= 0 && log.length() >= mark;
        if (!append) mark = 0;
        if (!held) ref = "";
        try (RandomAccessFile in = new RandomAccessFile(log, "r")) {
            for (long left; (left = in.length() - mark) > 0; ) {
                byte[] bytes = new byte[(int) Math.min(left, CHUNK)];
                in.seek(mark);
                in.readFully(bytes);
                int end = bytes.length;
                while (end > 0 && bytes[end - 1] != '\n') --end;
                // A line longer than a chunk is split rather than stalling the copy.
                if (end == 0 && bytes.length == CHUNK) end = CHUNK;
                if (end == 0) return;
                byte[] clean = filter.apply(Arrays.copyOf(bytes, end));
                try {
                    ref = target.write(name, ref, clean, append);
                } catch (IOException | RuntimeException e) {
                    // The copy may hold half of this block: rewrite it from the start next time.
                    store.put(name, "-1", ref);
                    throw e;
                }
                mark += end;
                append = true;
                store.put(name, Long.toString(mark), ref);
            }
        }
    }

    private static void record(Store store, Target target, Filter filter, String name, File record) throws IOException {
        if (!record.isFile() || record.length() > CHUNK) {
            if (store.ref(name) != null) drop(store, target, name);
            return;
        }
        byte[] bytes = Files.readAllBytes(record.toPath());
        CRC32 crc = new CRC32();
        crc.update(bytes);
        String mark = crc.getValue() + ":" + bytes.length;
        String ref = store.ref(name);
        boolean held = ref != null && target.holds(name, ref);
        if (held && mark.equals(store.mark(name))) return;
        store.put(name, mark, target.write(name, held ? ref : "", filter.apply(bytes), false));
    }

    private static void drop(Store store, Target target, String name) throws IOException {
        try {
            target.delete(name, store.ref(name));
        } catch (IOException | RuntimeException e) {
            // A copy that cannot be deleted must not stop the other copies.
        }
        store.remove(name);
    }

    /** What each copy holds; locked against the launcher's and the game's processes. */
    private static final class Store implements AutoCloseable {
        private final File file;
        private final RandomAccessFile lock;
        private final Properties entries = new Properties();

        Store(File dir) throws IOException {
            if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("cannot create " + dir);
            file = new File(dir, "entries");
            lock = new RandomAccessFile(new File(dir, "lock"), "rw");
            try {
                lock.getChannel().lock();
                if (file.isFile()) {
                    try (InputStream in = new FileInputStream(file)) {
                        entries.load(in);
                    }
                }
            } catch (IOException | RuntimeException e) {
                lock.close();
                throw e;
            }
        }

        List<String> names() {
            return new ArrayList<>(entries.stringPropertyNames());
        }

        String mark(String name) {
            String entry = entries.getProperty(name);
            return entry == null ? null : entry.substring(0, Math.max(0, entry.indexOf('\t')));
        }

        String ref(String name) {
            String entry = entries.getProperty(name);
            return entry == null ? null : entry.substring(entry.indexOf('\t') + 1);
        }

        long offset(String name) {
            try {
                String mark = mark(name);
                return mark == null ? -1 : Long.parseLong(mark);
            } catch (NumberFormatException e) {
                return -1;
            }
        }

        void put(String name, String mark, String ref) throws IOException {
            entries.setProperty(name, mark + "\t" + ref);
            save();
        }

        void remove(String name) throws IOException {
            entries.remove(name);
            save();
        }

        private void save() throws IOException {
            File temp = new File(file.getPath() + ".tmp");
            try (OutputStream out = new FileOutputStream(temp)) {
                entries.store(out, null);
            }
            Files.move(temp.toPath(), file.toPath(), StandardCopyOption.REPLACE_EXISTING);
        }

        @Override
        public void close() throws IOException {
            lock.close();
        }
    }
}
