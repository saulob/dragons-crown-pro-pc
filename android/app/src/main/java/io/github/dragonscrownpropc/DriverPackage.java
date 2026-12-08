// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.HashMap;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Turnip driver packages in the libadrenotools layout (a flat zip: meta.json and the driver library), imported by
 * the player or pinned and bundled by the build. Pure Java: everything here runs in the desktop tests.
 */
final class DriverPackage {
    static final String META = "meta.json";
    static final String LIBRARY_FILE = "driver.lib";
    private static final int MAX_ENTRIES = 64;
    private static final long MAX_ENTRY_BYTES = 128L << 20;
    private static final long MAX_TOTAL_BYTES = 256L << 20;
    private static final int MAX_META_BYTES = 64 << 10;

    enum Failure { BAD_ZIP, UNSAFE_ENTRY, TOO_LARGE, MISSING_META, BAD_META, NO_LIBRARY, BAD_LIBRARY, NOT_TURNIP, API, HASH, IO }

    static final class Rejected extends Exception {
        private static final long serialVersionUID = 1L;
        final Failure failure;

        Rejected(Failure failure, String message) {
            super(message);
            this.failure = failure;
        }
    }

    /** An installed package: its directory, display name, driver version and library file. */
    static final class Installed {
        final File dir;
        final String name;
        final String version;
        final String library;
        final String sha256;

        Installed(File dir, String name, String version, String library, String sha256) {
            this.dir = dir;
            this.name = name;
            this.version = version;
            this.library = library;
            this.sha256 = sha256;
        }

        String id() {
            return dir.getName();
        }
    }

    /** The bundled package's descriptor (android/turnip-driver.txt, copied into the APK's assets). */
    static final class Pin {
        final String version;
        final String packageName;
        final String sha256;
        final String library;
        final String librarySha256;
        final int minApi;
        final String generations;

        private Pin(Map<String, String> values) throws Rejected {
            version = required(values, "version");
            packageName = required(values, "package");
            sha256 = required(values, "sha256");
            library = required(values, "library");
            librarySha256 = required(values, "library-sha256");
            minApi = parseInt(required(values, "min-api"), Integer.MAX_VALUE);
            generations = required(values, "generations").replace(" ", "");
            if (!safeEntryName(packageName) || !safeLibraryName(library)) {
                throw new Rejected(Failure.BAD_META, "the driver descriptor names an invalid file");
            }
        }

        private static String required(Map<String, String> values, String key) throws Rejected {
            String value = values.get(key);
            if (value == null) throw new Rejected(Failure.BAD_META, "the driver descriptor has no " + key);
            return value;
        }

        /** "key value" lines; # starts a comment line. */
        static Pin parse(String text) throws Rejected {
            Map<String, String> values = new HashMap<>();
            for (String line : text.split("\n")) {
                String trimmed = line.trim();
                if (trimmed.isEmpty() || trimmed.startsWith("#")) continue;
                String[] fields = trimmed.split("\\s+", 2);
                if (fields.length == 2) values.put(fields[0], fields[1]);
            }
            return new Pin(values);
        }
    }

    private DriverPackage() {}

    /** A plain *.so file name; the same rule as SafeLibraryName in android/native/vulkan_driver_policy.h. */
    static boolean safeLibraryName(String name) {
        if (name == null || name.length() < 4 || name.length() > 128 || name.startsWith(".")) return false;
        if (!name.endsWith(".so") || name.contains("..")) return false;
        for (int i = 0; i < name.length(); i++) {
            char c = name.charAt(i);
            boolean ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
            if (!ok) return false;
        }
        return true;
    }

    /** Null for an ELF64 little-endian AArch64 shared object, else why not; CheckElf in vulkan_driver_policy.h. */
    static String elfError(byte[] header) {
        if (header.length < 64) return "not an ELF file (too short)";
        if (header[0] != 0x7f || header[1] != 'E' || header[2] != 'L' || header[3] != 'F') return "not an ELF file";
        if (header[4] != 2) return "not a 64-bit ELF file";
        if (header[5] != 1) return "not a little-endian ELF file";
        int type = (header[16] & 0xff) | (header[17] & 0xff) << 8;
        int machine = (header[18] & 0xff) | (header[19] & 0xff) << 8;
        if (machine != 183) return "not an AArch64 library (ELF machine " + machine + ")";
        if (type != 3) return "not a shared library (ELF type " + type + ")";
        return null;
    }

    /** Null when every LOAD segment is aligned for {@code pageSize}, else why the linker would reject the library. */
    static String alignmentError(File lib, long pageSize) throws IOException {
        try (RandomAccessFile file = new RandomAccessFile(lib, "r")) {
            long table = little(file, 32, 8);
            long size = little(file, 54, 2);
            long count = little(file, 56, 2);
            if (size < 56 || table < 64 || table + size * count > file.length()) return "damaged ELF program headers";
            for (long i = 0; i < count; i++) {
                long header = table + i * size;
                if (little(file, header, 4) == 1 && little(file, header + 48, 8) < pageSize) {
                    return "not aligned for this device's " + pageSize + "-byte memory pages";
                }
            }
            return null;
        }
    }

    private static long little(RandomAccessFile file, long offset, int bytes) throws IOException {
        file.seek(offset);
        long value = 0;
        for (int i = 0; i < bytes; i++) value |= (long) file.readUnsignedByte() << (8 * i);
        return value;
    }

    /** Entry names must be plain files at the archive root. */
    static boolean safeEntryName(String name) {
        if (name == null || name.isEmpty() || name.length() > 128) return false;
        if (name.contains("/") || name.contains("\\") || name.contains(":") || name.equals(".") || name.equals("..")) return false;
        for (int i = 0; i < name.length(); i++) if (name.charAt(i) < 0x20) return false;
        return true;
    }

    /**
     * Validates the zip read from {@code in} and installs it as {@code packages}/&lt;id&gt; through a temporary
     * directory renamed at the end; a rejected package leaves nothing behind and keeps the one it would replace.
     * {@code apiLevel} and {@code pageSize} are the device's.
     */
    static Installed install(InputStream in, File packages, int apiLevel, long pageSize) throws Rejected {
        return install(in, packages, apiLevel, pageSize, null);
    }

    private static Installed install(InputStream in, File packages, int apiLevel, long pageSize, Pin pin) throws Rejected {
        File root = canonical(packages);
        if (!root.isDirectory() && !root.mkdirs()) throw new Rejected(Failure.IO, "cannot create " + root);
        File staging = new File(root, ".import-" + System.nanoTime());
        if (!staging.mkdir()) throw new Rejected(Failure.IO, "cannot create " + staging);
        try {
            Map<String, File> files = extract(in, staging);
            File metaFile = files.get(META);
            if (metaFile == null) throw new Rejected(Failure.MISSING_META, "the package has no meta.json (libadrenotools layout)");
            Map<String, String> meta = parseFlatJson(readSmall(metaFile));
            String library = meta.get("libraryName");
            if (!safeLibraryName(library)) throw new Rejected(Failure.BAD_META, "meta.json names no valid libraryName");
            File lib = files.get(library);
            if (lib == null) throw new Rejected(Failure.NO_LIBRARY, "meta.json names " + library + ", which the package lacks");
            String elf = elfError(readHead(lib, 64));
            if (elf == null) elf = alignmentError(lib, pageSize);
            if (elf != null) throw new Rejected(Failure.BAD_LIBRARY, library + ": " + elf);
            String vendor = meta.getOrDefault("vendor", "");
            if (!library.contains("freedreno") && !vendor.toLowerCase().contains("mesa") && !contains(lib, "turnip")) {
                throw new Rejected(Failure.NOT_TURNIP, "only Turnip (Mesa freedreno) drivers are supported; " + library + " is not one");
            }
            int minApi = parseInt(meta.get("minApi"), 0);
            if (minApi > apiLevel) throw new Rejected(Failure.API, "the package needs Android API " + minApi + "; this device has " + apiLevel);
            String name = meta.getOrDefault("name", library).trim();
            String version = meta.getOrDefault("driverVersion", meta.getOrDefault("packageVersion", "unknown")).trim();
            String sha = sha256(lib);
            if (pin != null && !(library.equals(pin.library) && sha.equals(pin.librarySha256))) {
                throw new Rejected(Failure.HASH, pin.library + " does not match its pinned SHA-256");
            }
            write(new File(staging, LIBRARY_FILE), library + "\n" + name + "\n" + version + "\n" + sha + "\n");
            File target = new File(root, packageId(name, sha));
            replace(staging, target, root);
            return new Installed(target, name, version, library, sha);
        } catch (IOException e) {
            throw new Rejected(Failure.IO, "cannot read the package: " + e.getMessage());
        } finally {
            if (staging.exists()) {
                try {
                    removeTree(staging, root);
                } catch (IOException ignored) {
                    // A leftover .import- directory is ignored by list() and replaced by the next import.
                }
            }
        }
    }

    private static void replace(File staging, File target, File root) throws IOException, Rejected {
        File previous = new File(root, ".previous-" + System.nanoTime());
        boolean replacing = target.exists();
        if (replacing && !target.renameTo(previous)) throw new Rejected(Failure.IO, "cannot move " + target + " aside");
        if (!staging.renameTo(target)) {
            if (replacing && !previous.renameTo(target)) throw new Rejected(Failure.IO, "cannot restore " + target);
            throw new Rejected(Failure.IO, "cannot move the package into " + target);
        }
        if (replacing) removeTree(previous, root);
    }

    /**
     * Installs the bundled package into {@code dir}, which holds only it. An intact installation is reused without
     * reading {@code source}; anything else is replaced only after the archive and its library match the pin.
     */
    static Installed installPinned(Source source, File dir, Pin pin, int apiLevel, long pageSize) throws Rejected {
        if (pin.minApi > apiLevel) {
            throw new Rejected(Failure.API, "Turnip " + pin.version + " needs Android API " + pin.minApi
                    + "; this device has " + apiLevel);
        }
        File root = canonical(dir);
        if (!root.isDirectory() && !root.mkdirs()) throw new Rejected(Failure.IO, "cannot create " + root);
        File[] existing = root.listFiles();
        if (existing != null) {
            for (File candidate : existing) {
                if (candidate.getName().startsWith(".")) continue;
                Installed installed = read(candidate);
                if (installed != null && installed.sha256.equals(pin.librarySha256) && integrityError(installed) == null) {
                    return installed;
                }
            }
        }
        File archive = new File(root, ".download-" + System.nanoTime());
        try {
            try (InputStream in = source.open(); OutputStream out = new FileOutputStream(archive)) {
                copy(in, out, MAX_TOTAL_BYTES);
            }
            if (!sha256(archive).equals(pin.sha256)) {
                throw new Rejected(Failure.HASH, pin.packageName + " does not match its pinned SHA-256");
            }
            Installed installed;
            try (InputStream in = new FileInputStream(archive)) {
                installed = install(in, root, apiLevel, pageSize, pin);
            }
            File[] others = root.listFiles();
            if (others != null) {
                for (File other : others) {
                    if (other.isDirectory() && !other.equals(installed.dir)) removeTree(other, root);
                }
            }
            return installed;
        } catch (IOException e) {
            throw new Rejected(Failure.IO, "cannot install " + pin.packageName + ": " + e.getMessage());
        } finally {
            archive.delete();
        }
    }

    interface Source {
        InputStream open() throws IOException;
    }

    /** Null when the library on disk is still the one that was validated at installation. */
    static String integrityError(Installed pkg) {
        try {
            return sha256(new File(pkg.dir, pkg.library)).equals(pkg.sha256) ? null
                    : "Turnip package " + pkg.name + ": " + pkg.library + " changed after installation";
        } catch (IOException e) {
            return "Turnip package " + pkg.name + ": " + e.getMessage();
        }
    }

    /** The installed package in {@code dir}, or null when it is not a complete one. */
    static Installed read(File dir) {
        try {
            String[] lines = new String(readSmall(new File(dir, LIBRARY_FILE)), StandardCharsets.UTF_8).split("\n");
            if (lines.length < 4 || !safeLibraryName(lines[0])) return null;
            File lib = new File(dir, lines[0]);
            if (!lib.isFile() || elfError(readHead(lib, 64)) != null) return null;
            return new Installed(dir, lines[1], lines[2], lines[0], lines[3]);
        } catch (IOException e) {
            return null;
        }
    }

    static String packageId(String name, String sha) {
        StringBuilder id = new StringBuilder();
        for (int i = 0; i < name.length() && id.length() < 40; i++) {
            char c = name.charAt(i);
            id.append((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ? c : '_');
        }
        if (id.length() == 0) id.append("turnip");
        return id + "-" + sha.substring(0, 12);
    }

    private static Map<String, File> extract(InputStream in, File staging) throws Rejected, IOException {
        Map<String, File> files = new HashMap<>();
        long total = 0;
        try (ZipInputStream zip = new ZipInputStream(in)) {
            ZipEntry entry;
            int count = 0;
            while ((entry = zip.getNextEntry()) != null) {
                if (++count > MAX_ENTRIES) throw new Rejected(Failure.TOO_LARGE, "more than " + MAX_ENTRIES + " entries");
                String name = entry.getName();
                if (entry.isDirectory() || !safeEntryName(name)) {
                    throw new Rejected(Failure.UNSAFE_ENTRY, "unsupported entry \"" + name + "\": only files at the archive root");
                }
                if (files.containsKey(name) || name.equals(LIBRARY_FILE)) throw new Rejected(Failure.UNSAFE_ENTRY, "duplicate entry " + name);
                File out = new File(staging, name);
                if (!out.getCanonicalFile().getParentFile().equals(staging.getCanonicalFile())) {
                    throw new Rejected(Failure.UNSAFE_ENTRY, "entry \"" + name + "\" leaves the package directory");
                }
                long written;
                try (OutputStream sink = new FileOutputStream(out)) {
                    written = copy(zip, sink, Math.min(MAX_ENTRY_BYTES, MAX_TOTAL_BYTES - total));
                }
                total += written;
                files.put(name, out);
            }
        } catch (java.util.zip.ZipException e) {
            throw new Rejected(Failure.BAD_ZIP, "not a valid zip: " + e.getMessage());
        }
        if (files.isEmpty()) throw new Rejected(Failure.BAD_ZIP, "empty or not a zip file");
        return files;
    }

    private static long copy(InputStream in, OutputStream out, long limit) throws IOException, Rejected {
        byte[] buffer = new byte[1 << 16];
        long done = 0;
        int n;
        while ((n = in.read(buffer)) > 0) {
            done += n;
            if (done > limit) throw new Rejected(Failure.TOO_LARGE, "the package exceeds the size limit");
            out.write(buffer, 0, n);
        }
        return done;
    }

    /**
     * A flat JSON object's string, number and boolean members; nested values are skipped. Enough for meta.json, and
     * strict: anything malformed is rejected.
     */
    static Map<String, String> parseFlatJson(byte[] bytes) throws Rejected {
        String text = new String(bytes, StandardCharsets.UTF_8);
        Map<String, String> out = new HashMap<>();
        int[] at = {skip(text, 0)};
        expect(text, at, '{');
        if (peek(text, at) == '}') return out;
        while (true) {
            String key = string(text, at);
            expect(text, at, ':');
            char c = peek(text, at);
            if (c == '"') {
                out.put(key, string(text, at));
            } else if (c == '{' || c == '[') {
                nested(text, at);
            } else {
                int start = at[0];
                while (at[0] < text.length() && ",} \t\r\n".indexOf(text.charAt(at[0])) < 0) at[0]++;
                String literal = text.substring(start, at[0]);
                if (!literal.matches("-?[0-9]+(\\.[0-9]+)?([eE][-+]?[0-9]+)?|true|false|null")) throw badMeta("bad value for " + key);
                out.put(key, literal);
            }
            char next = peek(text, at);
            at[0]++;
            if (next == '}') break;
            if (next != ',') throw badMeta("expected , or }");
        }
        if (skip(text, at[0]) != text.length()) throw badMeta("text after the object");
        return out;
    }

    private static Rejected badMeta(String why) {
        return new Rejected(Failure.BAD_META, "meta.json is not valid JSON: " + why);
    }

    private static int skip(String text, int i) {
        while (i < text.length() && Character.isWhitespace(text.charAt(i))) i++;
        return i;
    }

    private static char peek(String text, int[] at) throws Rejected {
        at[0] = skip(text, at[0]);
        if (at[0] >= text.length()) throw badMeta("unexpected end");
        return text.charAt(at[0]);
    }

    private static void expect(String text, int[] at, char c) throws Rejected {
        if (peek(text, at) != c) throw badMeta("expected " + c);
        at[0]++;
    }

    private static String string(String text, int[] at) throws Rejected {
        expect(text, at, '"');
        StringBuilder out = new StringBuilder();
        while (at[0] < text.length()) {
            char c = text.charAt(at[0]++);
            if (c == '"') return out.toString();
            if (c < 0x20) throw badMeta("control character in a string");
            if (c == '\\') {
                if (at[0] >= text.length()) break;
                char e = text.charAt(at[0]++);
                switch (e) {
                    case '"': case '\\': case '/': out.append(e); break;
                    case 'n': out.append('\n'); break;
                    case 't': out.append('\t'); break;
                    case 'r': out.append('\r'); break;
                    case 'b': out.append('\b'); break;
                    case 'f': out.append('\f'); break;
                    case 'u':
                        if (at[0] + 4 > text.length()) throw badMeta("bad escape");
                        try {
                            out.append((char) Integer.parseInt(text.substring(at[0], at[0] + 4), 16));
                        } catch (NumberFormatException ex) {
                            throw badMeta("bad escape");
                        }
                        at[0] += 4;
                        break;
                    default: throw badMeta("bad escape");
                }
            } else {
                out.append(c);
            }
        }
        throw badMeta("unterminated string");
    }

    private static void nested(String text, int[] at) throws Rejected {
        int depth = 0;
        while (at[0] < text.length()) {
            char c = text.charAt(at[0]);
            if (c == '"') {
                string(text, at);
                continue;
            }
            at[0]++;
            if (c == '{' || c == '[') depth++;
            else if ((c == '}' || c == ']') && --depth == 0) return;
        }
        throw badMeta("unterminated value");
    }

    private static int parseInt(String text, int fallback) {
        try {
            return text == null ? fallback : Integer.parseInt(text.trim());
        } catch (NumberFormatException e) {
            return fallback;
        }
    }

    private static boolean contains(File file, String needle) throws IOException {
        byte[] pattern = needle.getBytes(StandardCharsets.US_ASCII);
        byte[] buffer = new byte[1 << 16];
        int matched = 0;
        try (InputStream in = new FileInputStream(file)) {
            int n;
            while ((n = in.read(buffer)) > 0) {
                for (int i = 0; i < n; i++) {
                    matched = buffer[i] == pattern[matched] ? matched + 1 : (buffer[i] == pattern[0] ? 1 : 0);
                    if (matched == pattern.length) return true;
                }
            }
        }
        return false;
    }

    static byte[] readHead(File file, int length) throws IOException {
        byte[] head = new byte[length];
        int done = 0;
        try (InputStream in = new FileInputStream(file)) {
            int n;
            while (done < length && (n = in.read(head, done, length - done)) > 0) done += n;
        }
        return done == length ? head : java.util.Arrays.copyOf(head, done);
    }

    private static byte[] readSmall(File file) throws IOException {
        if (file.length() > MAX_META_BYTES) throw new IOException(file.getName() + " is too large");
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        try (InputStream in = new FileInputStream(file)) {
            byte[] buffer = new byte[8192];
            int n;
            while ((n = in.read(buffer)) > 0) out.write(buffer, 0, n);
        }
        return out.toByteArray();
    }

    private static void write(File file, String text) throws IOException {
        try (OutputStream out = new FileOutputStream(file)) {
            out.write(text.getBytes(StandardCharsets.UTF_8));
        }
    }

    static String sha256(File file) throws IOException {
        try {
            MessageDigest digest = MessageDigest.getInstance("SHA-256");
            try (InputStream in = new FileInputStream(file)) {
                byte[] buffer = new byte[1 << 16];
                int n;
                while ((n = in.read(buffer)) > 0) digest.update(buffer, 0, n);
            }
            StringBuilder hex = new StringBuilder();
            for (byte b : digest.digest()) hex.append(String.format("%02x", b & 0xff));
            return hex.toString();
        } catch (NoSuchAlgorithmException e) {
            throw new IOException("SHA-256 unavailable", e);
        }
    }

    private static File canonical(File dir) throws Rejected {
        try {
            return dir.getCanonicalFile();
        } catch (IOException e) {
            throw new Rejected(Failure.IO, "cannot resolve " + dir);
        }
    }

    /** Removes {@code dir}, which must be a direct child of {@code root}; files only, no symbolic links followed. */
    static void removeTree(File dir, File root) throws IOException {
        File canonicalRoot = root.getCanonicalFile();
        File target = dir.getCanonicalFile();
        if (target.getParentFile() == null || !target.getParentFile().equals(canonicalRoot) || target.equals(canonicalRoot)) {
            throw new IOException("refusing to remove " + dir + ": not a package directory under " + root);
        }
        File[] children = target.listFiles();
        if (children != null) {
            for (File child : children) {
                if (child.isDirectory() || !child.delete()) throw new IOException("cannot remove " + child);
            }
        }
        if (!target.delete()) throw new IOException("cannot remove " + target);
    }
}
