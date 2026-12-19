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
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.function.Predicate;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Vulkan driver packages in the AdrenoTools layout (meta.json and the driver library with its own dependencies, at the
 * archive root or in one folder), imported by the player or pinned and bundled by the build. Nothing in a package is
 * run here. Pure Java: everything here runs in the desktop tests.
 */
final class DriverPackage {
    static final String META = "meta.json";
    static final String LIBRARY_FILE = "driver.lib";
    private static final int MAX_ENTRIES = 64;
    private static final long MAX_ENTRY_BYTES = 128L << 20;
    private static final long MAX_TOTAL_BYTES = 256L << 20;
    private static final long MAX_ARCHIVE_BYTES = 256L << 20;
    private static final int MAX_META_BYTES = 64 << 10;
    // Driver libraries compress about 3:1; a ratio this high is a decompression bomb.
    private static final long MAX_RATIO = 200;

    enum Failure { BAD_ZIP, UNSAFE_ENTRY, TOO_LARGE, MISSING_META, BAD_META, NO_LIBRARY, BAD_LIBRARY, NOT_DRIVER, DEPENDENCY, GPU, API, HASH, IO }

    enum Family {
        TURNIP("turnip"), PANVK("panvk"), QUALCOMM("qualcomm"), OTHER("other");

        final String key;

        Family(String key) {
            this.key = key;
        }

        static Family of(String key) {
            for (Family family : values()) if (family.key.equals(key)) return family;
            return TURNIP;
        }
    }

    static final class Rejected extends Exception {
        private static final long serialVersionUID = 1L;
        final Failure failure;

        Rejected(Failure failure, String message) {
            super(message);
            this.failure = failure;
        }
    }

    /**
     * The device a package is checked against. {@code gpuKnown} false skips the GPU family check; {@code systemLibrary}
     * says whether the device provides a library a package needs but does not carry.
     */
    static final class Device {
        final int apiLevel;
        final long pageSize;
        final boolean gpuKnown;
        final boolean kgsl;
        final boolean mali;
        final Predicate<String> systemLibrary;

        Device(int apiLevel, long pageSize, boolean gpuKnown, boolean kgsl, boolean mali, Predicate<String> systemLibrary) {
            this.apiLevel = apiLevel;
            this.pageSize = pageSize;
            this.gpuKnown = gpuKnown;
            this.kgsl = kgsl;
            this.mali = mali;
            this.systemLibrary = systemLibrary;
        }

        static Device anyGpu(int apiLevel, long pageSize) {
            return new Device(apiLevel, pageSize, false, false, false, DriverPackage::platformLibrary);
        }
    }

    /** An installed package: its directory, display name, driver version, main library and that library's SHA-256. */
    static final class Installed {
        final File dir;
        final String name;
        final String version;
        final String library;
        final String sha256;
        final Map<String, String> info;

        Installed(File dir, String name, String version, String library, String sha256, Map<String, String> info) {
            this.dir = dir;
            this.name = name;
            this.version = version;
            this.library = library;
            this.sha256 = sha256;
            this.info = info;
        }

        String id() {
            return dir.getName();
        }

        String get(String key) {
            String value = info.get(key);
            return value == null ? "" : value;
        }

        /** Records written before 2.1.0 name no family: they were Turnip packages. */
        Family family() {
            return Family.of(get("family"));
        }

        int minApi() {
            return parseInt(info.get("minApi"), 0);
        }

        /** The archive's SHA-256; the library's for packages imported before it was recorded. */
        String packageSha() {
            String sha = get("packageSha");
            return sha.isEmpty() ? sha256 : sha;
        }
    }

    /** A bundled package's descriptor (android/drivers/&lt;id&gt;.txt, copied into the APK's assets). */
    static final class Pin {
        final String id;
        final String role;
        final String name;
        final String version;
        final Family family;
        final boolean experimental;
        final String gpus;
        final String packageName;
        final String sha256;
        final String library;
        final String librarySha256;
        final int minApi;
        final long pageSize;
        final String generations;
        final String models;
        final String author;
        final String memoryModes;
        final String sysmemGpus;
        final String experimentalGpus;
        final String suggestGpus;
        final String autoGpus;

        private Pin(Map<String, String> values) throws Rejected {
            id = values.getOrDefault("id", "turnip");
            role = values.getOrDefault("role", "bundled");
            name = values.getOrDefault("name", "Mesa Turnip");
            version = required(values, "version");
            family = Family.of(values.getOrDefault("family", "turnip"));
            experimental = "yes".equals(values.get("experimental"));
            gpus = values.getOrDefault("gpus", "");
            packageName = required(values, "package");
            sha256 = required(values, "sha256");
            library = required(values, "library");
            librarySha256 = required(values, "library-sha256");
            minApi = parseInt(required(values, "min-api"), Integer.MAX_VALUE);
            pageSize = parseInt(values.getOrDefault("page-size", "16384"), Integer.MAX_VALUE);
            generations = values.getOrDefault("generations", "").replace(" ", "");
            models = values.getOrDefault("models", "").trim();
            author = values.getOrDefault("author", "").trim();
            memoryModes = values.getOrDefault("memory-modes", "").trim();
            sysmemGpus = values.getOrDefault("sysmem-gpus", "").trim();
            experimentalGpus = values.getOrDefault("experimental-gpus", "").trim();
            suggestGpus = values.getOrDefault("suggest-gpus", "").trim();
            autoGpus = values.getOrDefault("auto-gpus", "").trim();
            if (!safeEntryName(packageName) || !safeLibraryName(library) || !id.matches("[a-z0-9][a-z0-9-]{0,63}")) {
                throw new Rejected(Failure.BAD_META, "the driver descriptor names an invalid file or id");
            }
            if (!role.equals("bundled") && !role.equals("legacy") && !role.equals("extra")) {
                throw new Rejected(Failure.BAD_META, "the driver descriptor has an unknown role " + role);
            }
            if (family == Family.TURNIP && generations.isEmpty()) {
                throw new Rejected(Failure.BAD_META, "the driver descriptor has no generations");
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

        /** Null when a device with these facts can run the package, else why not (before anything is extracted). */
        String deviceError(int apiLevel, long devicePageSize) {
            if (minApi > apiLevel) return name + " " + version + " needs Android API " + minApi + "; this device has " + apiLevel;
            if (pageSize < devicePageSize) {
                return name + " " + version + " supports only " + (pageSize / 1024) + " KiB memory pages; this device uses "
                        + (devicePageSize / 1024) + " KiB";
            }
            return null;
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

    /** The dynamic section of a shared object: the libraries it needs and whether it defines a symbol. */
    static final class Dynamic {
        final List<String> needed = new ArrayList<>();
        final Set<String> defined = new HashSet<>();
    }

    private static final int SHT_DYNAMIC = 6;
    private static final int SHT_DYNSYM = 11;
    private static final long MOST_TABLE_BYTES = 32L << 20;

    /** Reads DT_NEEDED and the defined dynamic symbols through the section headers; null when it has none. */
    static Dynamic dynamic(File lib) throws IOException {
        try (RandomAccessFile file = new RandomAccessFile(lib, "r")) {
            long table = little(file, 40, 8);
            long entry = little(file, 58, 2);
            long count = little(file, 60, 2);
            if (table == 0 || count == 0 || entry < 64 || table + entry * count > file.length()) return null;
            long[][] sections = new long[(int) count][];
            for (int i = 0; i < count; i++) {
                long at = table + i * entry;
                // {type, offset, size, link, entsize}
                sections[i] = new long[] {little(file, at + 4, 4), little(file, at + 24, 8), little(file, at + 32, 8),
                        little(file, at + 40, 4), little(file, at + 56, 8)};
            }
            Dynamic out = new Dynamic();
            boolean any = false;
            for (long[] section : sections) {
                if (section[0] != SHT_DYNAMIC && section[0] != SHT_DYNSYM) continue;
                if (section[3] >= count) continue;
                byte[] strings = slice(file, sections[(int) section[3]][1], sections[(int) section[3]][2]);
                byte[] body = slice(file, section[1], section[2]);
                if (strings == null || body == null) continue;
                any = true;
                if (section[0] == SHT_DYNAMIC) {
                    for (int at = 0; at + 16 <= body.length; at += 16) {
                        long tag = le(body, at, 8);
                        if (tag == 0) break;
                        if (tag == 1) out.needed.add(cString(strings, le(body, at + 8, 8)));
                    }
                } else {
                    for (int at = 24; at + 24 <= body.length; at += 24) {
                        int shndx = (int) le(body, at + 6, 2);
                        if (shndx != 0) out.defined.add(cString(strings, le(body, at, 4)));
                    }
                }
            }
            return any ? out : null;
        }
    }

    private static byte[] slice(RandomAccessFile file, long offset, long size) throws IOException {
        if (offset < 0 || size < 0 || size > MOST_TABLE_BYTES || offset + size > file.length()) return null;
        byte[] out = new byte[(int) size];
        file.seek(offset);
        file.readFully(out);
        return out;
    }

    private static long le(byte[] data, int at, int bytes) {
        long value = 0;
        for (int i = 0; i < bytes; i++) value |= (long) (data[at + i] & 0xff) << (8 * i);
        return value;
    }

    private static String cString(byte[] data, long at) {
        if (at < 0 || at >= data.length) return "";
        int end = (int) at;
        while (end < data.length && data[end] != 0) end++;
        return new String(data, (int) at, end - (int) at, StandardCharsets.UTF_8);
    }

    private static long little(RandomAccessFile file, long offset, int bytes) throws IOException {
        file.seek(offset);
        long value = 0;
        for (int i = 0; i < bytes; i++) value |= (long) file.readUnsignedByte() << (8 * i);
        return value;
    }

    // What every Android 11+ device gives a Vulkan driver loaded in the sphal namespace (NDK stable and VNDK-SP).
    private static final Set<String> PLATFORM_LIBRARIES = new HashSet<>(java.util.Arrays.asList(
            "libc.so", "libm.so", "libdl.so", "liblog.so", "libz.so", "libandroid.so", "libnativewindow.so", "libsync.so",
            "libhardware.so", "libcutils.so", "libutils.so", "libc++.so", "libbase.so", "libvndksupport.so",
            "libhidlbase.so", "libEGL.so", "libGLESv2.so", "libvulkan.so", "libbinder_ndk.so", "libui.so",
            "libdrm.so", "libexpat.so", "libprocessgroup.so", "libgralloctypes.so", "libhardware_legacy.so"));

    static boolean platformLibrary(String name) {
        return PLATFORM_LIBRARIES.contains(name) || name.startsWith("android.hardware.graphics.");
    }

    /** Entry names must be plain files (after the optional folder is removed). */
    static boolean safeEntryName(String name) {
        if (name == null || name.isEmpty() || name.length() > 128) return false;
        if (name.contains("/") || name.contains("\\") || name.contains(":") || name.equals(".") || name.equals("..")) return false;
        for (int i = 0; i < name.length(); i++) if (name.charAt(i) < 0x20) return false;
        return true;
    }

    private static boolean ignoredEntry(String name) {
        return name.startsWith("__MACOSX/") || name.endsWith(".DS_Store");
    }

    /**
     * What the archive's central directory says, checked before anything is extracted: entry count, sizes and
     * compression ratio, encryption, symbolic links, duplicate names and paths. Returns the folder the package sits in
     * ("" or "name/").
     */
    static String audit(File archive) throws IOException, Rejected {
        try (RandomAccessFile file = new RandomAccessFile(archive, "r")) {
            long length = file.length();
            if (length < 22) throw new Rejected(Failure.BAD_ZIP, "empty or not a zip file");
            int tail = (int) Math.min(length, 22 + 65535);
            byte[] end = new byte[tail];
            file.seek(length - tail);
            file.readFully(end);
            int eocd = -1;
            for (int i = tail - 22; i >= 0; i--) {
                if (le(end, i, 4) == 0x06054b50L) {
                    eocd = i;
                    break;
                }
            }
            if (eocd < 0) throw new Rejected(Failure.BAD_ZIP, "not a valid zip (no central directory)");
            long entries = le(end, eocd + 10, 2);
            long size = le(end, eocd + 12, 4);
            long offset = le(end, eocd + 16, 4);
            if (entries == 0xffff || offset == 0xffffffffL) throw new Rejected(Failure.BAD_ZIP, "ZIP64 archives are not supported");
            if (entries > MAX_ENTRIES + 8) throw new Rejected(Failure.TOO_LARGE, "more than " + MAX_ENTRIES + " entries");
            if (offset + size > length) throw new Rejected(Failure.BAD_ZIP, "damaged central directory");
            byte[] directory = slice(file, offset, size);
            if (directory == null) throw new Rejected(Failure.BAD_ZIP, "damaged central directory");
            Set<String> names = new HashSet<>();
            List<String> files = new ArrayList<>();
            List<String> folders = new ArrayList<>();
            long total = 0;
            int at = 0;
            for (long i = 0; i < entries; i++) {
                if (at + 46 > directory.length || le(directory, at, 4) != 0x02014b50L) {
                    throw new Rejected(Failure.BAD_ZIP, "damaged central directory");
                }
                int madeBy = (int) le(directory, at + 4, 2);
                int flags = (int) le(directory, at + 8, 2);
                long compressed = le(directory, at + 20, 4);
                long uncompressed = le(directory, at + 24, 4);
                int nameLength = (int) le(directory, at + 28, 2);
                int extra = (int) le(directory, at + 30, 2);
                int comment = (int) le(directory, at + 32, 2);
                long external = le(directory, at + 38, 4);
                if (at + 46 + nameLength > directory.length) throw new Rejected(Failure.BAD_ZIP, "damaged central directory");
                String name = new String(directory, at + 46, nameLength, StandardCharsets.UTF_8);
                at += 46 + nameLength + extra + comment;
                if (ignoredEntry(name)) continue;
                if ((flags & 1) != 0) throw new Rejected(Failure.UNSAFE_ENTRY, "encrypted entry \"" + name + "\"");
                if ((madeBy >> 8) == 3 && ((external >>> 16) & 0xf000) == 0xa000) {
                    throw new Rejected(Failure.UNSAFE_ENTRY, "symbolic link \"" + name + "\"");
                }
                if (!names.add(name.toLowerCase(Locale.ROOT))) throw new Rejected(Failure.UNSAFE_ENTRY, "duplicate entry " + name);
                if (uncompressed > MAX_ENTRY_BYTES || compressed == 0xffffffffL) throw new Rejected(Failure.TOO_LARGE, name + " is too large");
                if (uncompressed > (1 << 20) && uncompressed > compressed * MAX_RATIO) {
                    throw new Rejected(Failure.TOO_LARGE, name + " expands more than " + MAX_RATIO + " times (decompression bomb)");
                }
                total += uncompressed;
                if (total > MAX_TOTAL_BYTES) throw new Rejected(Failure.TOO_LARGE, "the package exceeds the size limit");
                if (name.endsWith("/")) folders.add(name);
                else files.add(name);
            }
            if (files.isEmpty()) throw new Rejected(Failure.BAD_ZIP, "empty or not a zip file");
            return folder(files, folders);
        }
    }

    /** "" when every file is at the root, "name/" when every file is in that one folder; anything else is refused. */
    private static String folder(List<String> files, List<String> folders) throws Rejected {
        String first = files.get(0);
        int slash = first.indexOf('/');
        String prefix = slash > 0 ? first.substring(0, slash + 1) : "";
        for (String name : files) {
            String rest = name.startsWith(prefix) ? name.substring(prefix.length()) : null;
            if (rest == null || !safeEntryName(rest)) {
                throw new Rejected(Failure.UNSAFE_ENTRY, "unsupported entry \"" + name + "\": only files at the archive root or in one folder");
            }
        }
        for (String name : folders) {
            if (!name.equals(prefix)) throw new Rejected(Failure.UNSAFE_ENTRY, "unsupported folder \"" + name + "\"");
        }
        if (!prefix.isEmpty() && !safeEntryName(prefix.substring(0, prefix.length() - 1))) {
            throw new Rejected(Failure.UNSAFE_ENTRY, "unsupported folder \"" + prefix + "\"");
        }
        return prefix;
    }

    /** Old callers and tests: any GPU, only the platform libraries assumed present. */
    static Installed install(InputStream in, File packages, int apiLevel, long pageSize) throws Rejected {
        return install(in, packages, Device.anyGpu(apiLevel, pageSize));
    }

    /**
     * Validates the zip read from {@code in} and installs it as {@code packages}/&lt;name-packagehash&gt; through a
     * temporary directory renamed at the end; a rejected package leaves nothing behind and keeps the one it would
     * replace.
     */
    static Installed install(InputStream in, File packages, Device device) throws Rejected {
        return install(in, packages, device, null);
    }

    private static Installed install(InputStream in, File packages, Device device, Pin pin) throws Rejected {
        File root = canonical(packages);
        if (!root.isDirectory() && !root.mkdirs()) throw new Rejected(Failure.IO, "cannot create " + root);
        long stamp = System.nanoTime();
        File archive = new File(root, ".archive-" + stamp);
        File staging = new File(root, ".import-" + stamp);
        try {
            String packageSha;
            try (OutputStream out = new FileOutputStream(archive)) {
                packageSha = copyHashed(in, out, MAX_ARCHIVE_BYTES);
            }
            String prefix = audit(archive);
            if (!staging.mkdir()) throw new Rejected(Failure.IO, "cannot create " + staging);
            Map<String, File> files;
            try (InputStream source = new FileInputStream(archive)) {
                files = extract(source, staging, prefix);
            }
            Map<String, String> meta = readMeta(files);
            String library = mainLibrary(meta, files);
            File lib = files.get(library);
            for (Map.Entry<String, File> file : files.entrySet()) {
                if (!file.getKey().endsWith(".so")) continue;
                String elf = elfError(readHead(file.getValue(), 64));
                if (elf == null) elf = alignmentError(file.getValue(), device.pageSize);
                if (elf != null) throw new Rejected(Failure.BAD_LIBRARY, file.getKey() + ": " + elf);
            }
            Dynamic dynamic = pin == null ? dynamic(lib) : null;
            if (pin == null && (dynamic == null || !dynamic.defined.contains("HMI"))) {
                throw new Rejected(Failure.NOT_DRIVER, library + " is not an Android Vulkan driver (it exports no HMI hardware module)");
            }
            checkDependencies(files, device);
            Family family = family(meta, library, lib);
            String gpu = gpuError(family, device);
            if (gpu != null) throw new Rejected(Failure.GPU, gpu);
            int minApi = parseInt(meta.get("minApi"), 0);
            if (minApi > device.apiLevel) {
                throw new Rejected(Failure.API, "the package needs Android API " + minApi + "; this device has " + device.apiLevel);
            }
            String name = meta.getOrDefault("name", library).trim();
            if (name.isEmpty() || name.length() > 120) name = library;
            String version = meta.getOrDefault("driverVersion", meta.getOrDefault("packageVersion", "unknown")).trim();
            String sha = sha256(lib);
            if (pin != null && !(library.equals(pin.library) && sha.equals(pin.librarySha256))) {
                throw new Rejected(Failure.HASH, pin.library + " does not match its pinned SHA-256");
            }
            if (pin != null && family != pin.family) {
                throw new Rejected(Failure.BAD_META, "the package describes a " + family.key + " driver, its descriptor " + pin.family.key);
            }
            Map<String, String> info = new LinkedHashMap<>();
            info.put("family", family.key);
            for (String key : new String[] {"vendor", "description", "author", "packageVersion", "schemaVersion"}) {
                info.put(key, oneLine(meta.getOrDefault(key, "")));
            }
            info.put("minApi", Integer.toString(minApi));
            info.put("packageSha", packageSha);
            info.put("libraries", String.join(",", libraries(files)));
            info.put("installedAt", Long.toString(System.currentTimeMillis()));
            writeRecord(new File(staging, LIBRARY_FILE), library, name, version, sha, info);
            File target = new File(root, packageId(name, packageSha));
            Installed same = identical(staging, target);
            if (same != null) return same;
            replace(staging, target, root);
            return new Installed(target, name, version, library, sha, info);
        } catch (IOException e) {
            throw new Rejected(Failure.IO, "cannot read the package: " + e.getMessage());
        } finally {
            if (!archive.delete() && archive.exists()) archive.deleteOnExit();
            if (staging.exists()) {
                try {
                    removeTree(staging, root);
                } catch (IOException ignored) {
                    // A leftover .import- directory is ignored by list() and replaced by the next import.
                }
            }
        }
    }

    private static Map<String, String> readMeta(Map<String, File> files) throws Rejected, IOException {
        File metaFile = files.get(META);
        if (metaFile == null) throw new Rejected(Failure.MISSING_META, "the package has no meta.json (AdrenoTools layout)");
        return parseFlatJson(readSmall(metaFile));
    }

    /** meta.json's libraryName; packages that omit it are accepted when they hold exactly one Vulkan library. */
    private static String mainLibrary(Map<String, String> meta, Map<String, File> files) throws Rejected {
        String library = meta.get("libraryName");
        if (library == null) {
            List<String> candidates = new ArrayList<>();
            for (String name : files.keySet()) if (name.endsWith(".so") && name.contains("vulkan")) candidates.add(name);
            if (candidates.size() == 1) library = candidates.get(0);
        }
        if (!safeLibraryName(library)) throw new Rejected(Failure.BAD_META, "meta.json names no valid libraryName");
        if (!files.containsKey(library)) throw new Rejected(Failure.NO_LIBRARY, "meta.json names " + library + ", which the package lacks");
        return library;
    }

    private static List<String> libraries(Map<String, File> files) {
        List<String> out = new ArrayList<>();
        for (String name : files.keySet()) if (name.endsWith(".so")) out.add(name);
        Collections.sort(out);
        return out;
    }

    private static void checkDependencies(Map<String, File> files, Device device) throws IOException, Rejected {
        for (Map.Entry<String, File> file : files.entrySet()) {
            if (!file.getKey().endsWith(".so")) continue;
            Dynamic dynamic = dynamic(file.getValue());
            if (dynamic == null) continue;
            for (String needed : dynamic.needed) {
                if (files.containsKey(needed) || platformLibrary(needed) || device.systemLibrary.test(needed)) continue;
                throw new Rejected(Failure.DEPENDENCY, file.getKey() + " needs " + needed
                        + ", which neither the package nor this device provides");
            }
        }
    }

    /** Mesa PanVK, Mesa Turnip, Qualcomm's own driver, or anything else (loaded on any GPU, never automatically). */
    static Family family(Map<String, String> meta, String library, File lib) throws IOException {
        String text = (meta.getOrDefault("name", "") + " " + meta.getOrDefault("description", "") + " "
                + meta.getOrDefault("vendor", "") + " " + meta.getOrDefault("author", "") + " "
                + meta.getOrDefault("backend", "") + " " + library).toLowerCase(Locale.ROOT);
        if (text.contains("panvk") || text.contains("panfrost") || text.contains("panthor")) return Family.PANVK;
        if (text.contains("turnip") || text.contains("freedreno")) return Family.TURNIP;
        if (text.contains("qualcomm") || library.toLowerCase(Locale.ROOT).contains("adreno")) return Family.QUALCOMM;
        if (contains(lib, "panvk")) return Family.PANVK;
        if (contains(lib, "turnip") || contains(lib, "freedreno")) return Family.TURNIP;
        return Family.OTHER;
    }

    /** Null when a {@code family} driver can run on the device's GPU; GpuIncompatibility in vulkan_driver_policy.h. */
    static String gpuError(Family family, Device device) {
        if (!device.gpuKnown) return null;
        switch (family) {
            case TURNIP:
            case QUALCOMM:
                return device.kgsl ? null : "this driver runs only on Qualcomm Adreno GPUs; this device has none";
            case PANVK:
                if (device.kgsl) return "PanVK runs only on Arm Mali GPUs; this device has a Qualcomm Adreno GPU";
                return device.mali ? null : "PanVK runs only on Arm Mali GPUs; this device has no Mali GPU device";
            default:
                return null;
        }
    }

    /** The installation in {@code target} when it already is what {@code staging} would install, else null. */
    private static Installed identical(File staging, File target) throws IOException {
        Installed existing = read(target);
        Installed fresh = read(staging);
        File[] files = staging.listFiles();
        if (existing == null || fresh == null || files == null) return null;
        for (File file : files) {
            if (file.getName().equals(LIBRARY_FILE)) continue;
            File kept = new File(target, file.getName());
            if (!kept.isFile() || !sha256(kept).equals(sha256(file))) return null;
        }
        Map<String, String> before = new HashMap<>(existing.info);
        Map<String, String> after = new HashMap<>(fresh.info);
        before.remove("installedAt");
        after.remove("installedAt");
        boolean sameRecord = before.equals(after) && existing.library.equals(fresh.library) && existing.name.equals(fresh.name)
                && existing.version.equals(fresh.version) && existing.sha256.equals(fresh.sha256);
        return sameRecord ? existing : null;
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
        String unsupported = pin.deviceError(apiLevel, pageSize);
        if (unsupported != null) throw new Rejected(pin.minApi > apiLevel ? Failure.API : Failure.BAD_LIBRARY, unsupported);
        File root = canonical(dir);
        if (!root.isDirectory() && !root.mkdirs()) throw new Rejected(Failure.IO, "cannot create " + root);
        Installed intact = installedPin(root, pin);
        if (intact != null) return intact;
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
                installed = install(in, root, Device.anyGpu(apiLevel, pageSize), pin);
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

    /** The intact installation of {@code pin} in {@code dir}, or null when there is none. */
    static Installed installedPin(File dir, Pin pin) {
        File[] existing = dir.listFiles();
        if (existing == null) return null;
        for (File candidate : existing) {
            if (candidate.getName().startsWith(".")) continue;
            Installed installed = read(candidate);
            if (installed != null && installed.library.equals(pin.library) && installed.sha256.equals(pin.librarySha256)
                    && integrityError(installed) == null) {
                return installed;
            }
        }
        return null;
    }

    /** Null when the library on disk is still the one that was validated at installation. */
    static String integrityError(Installed pkg) {
        try {
            return sha256(new File(pkg.dir, pkg.library)).equals(pkg.sha256) ? null
                    : "driver package " + pkg.name + ": " + pkg.library + " changed after installation";
        } catch (IOException e) {
            return "driver package " + pkg.name + ": " + e.getMessage();
        }
    }

    /** The installed package in {@code dir}, or null when it is not a complete one. */
    static Installed read(File dir) {
        try {
            String[] lines = new String(readSmall(new File(dir, LIBRARY_FILE)), StandardCharsets.UTF_8).split("\n");
            if (lines.length < 4 || !safeLibraryName(lines[0])) return null;
            File lib = new File(dir, lines[0]);
            if (!lib.isFile() || elfError(readHead(lib, 64)) != null) return null;
            Map<String, String> info = new LinkedHashMap<>();
            for (int i = 4; i < lines.length; i++) {
                int eq = lines[i].indexOf('=');
                if (eq > 0) info.put(lines[i].substring(0, eq), lines[i].substring(eq + 1));
            }
            return new Installed(dir, lines[1], lines[2], lines[0], lines[3], info);
        } catch (IOException e) {
            return null;
        }
    }

    /** The first four lines are the record of 2.0.0, which reads only those; key=value lines follow. */
    private static void writeRecord(File file, String library, String name, String version, String sha,
                                    Map<String, String> info) throws IOException {
        StringBuilder text = new StringBuilder();
        text.append(library).append('\n').append(oneLine(name)).append('\n').append(oneLine(version)).append('\n').append(sha).append('\n');
        for (Map.Entry<String, String> entry : info.entrySet()) text.append(entry.getKey()).append('=').append(oneLine(entry.getValue())).append('\n');
        write(file, text.toString());
    }

    static String oneLine(String text) {
        return text == null ? "" : text.replace('\n', ' ').replace('\r', ' ').replace('\t', ' ').trim();
    }

    static String packageId(String name, String sha) {
        StringBuilder id = new StringBuilder();
        for (int i = 0; i < name.length() && id.length() < 40; i++) {
            char c = name.charAt(i);
            id.append((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ? c : '_');
        }
        if (id.length() == 0) id.append("driver");
        return id + "-" + sha.substring(0, 12);
    }

    private static Map<String, File> extract(InputStream in, File staging, String prefix) throws Rejected, IOException {
        Map<String, File> files = new HashMap<>();
        long total = 0;
        File canonicalStaging = staging.getCanonicalFile();
        try (ZipInputStream zip = new ZipInputStream(in)) {
            ZipEntry entry;
            int count = 0;
            while ((entry = zip.getNextEntry()) != null) {
                String raw = entry.getName();
                if (ignoredEntry(raw)) continue;
                if (++count > MAX_ENTRIES) throw new Rejected(Failure.TOO_LARGE, "more than " + MAX_ENTRIES + " entries");
                if (entry.isDirectory()) {
                    if (raw.equals(prefix)) continue;
                    throw new Rejected(Failure.UNSAFE_ENTRY, "unsupported folder \"" + raw + "\"");
                }
                String name = raw.startsWith(prefix) ? raw.substring(prefix.length()) : null;
                if (name == null || !safeEntryName(name)) {
                    throw new Rejected(Failure.UNSAFE_ENTRY, "unsupported entry \"" + raw + "\": only files at the archive root or in one folder");
                }
                if (files.containsKey(name) || name.equals(LIBRARY_FILE)) throw new Rejected(Failure.UNSAFE_ENTRY, "duplicate entry " + name);
                File out = new File(staging, name);
                if (!out.getCanonicalFile().getParentFile().equals(canonicalStaging)) {
                    throw new Rejected(Failure.UNSAFE_ENTRY, "entry \"" + raw + "\" leaves the package directory");
                }
                long limit = name.equals(META) ? MAX_META_BYTES : Math.min(MAX_ENTRY_BYTES, MAX_TOTAL_BYTES - total);
                long written;
                try (OutputStream sink = new FileOutputStream(out)) {
                    written = copy(zip, sink, limit);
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

    private static String copyHashed(InputStream in, OutputStream out, long limit) throws IOException, Rejected {
        MessageDigest digest = digest();
        byte[] buffer = new byte[1 << 16];
        long done = 0;
        int n;
        while ((n = in.read(buffer)) > 0) {
            done += n;
            if (done > limit) throw new Rejected(Failure.TOO_LARGE, "the package exceeds the size limit");
            digest.update(buffer, 0, n);
            out.write(buffer, 0, n);
        }
        return hex(digest.digest());
    }

    /**
     * A flat JSON object's string, number and boolean members; nested values are skipped. Enough for meta.json, and
     * strict: anything malformed is rejected.
     */
    static Map<String, String> parseFlatJson(byte[] bytes) throws Rejected {
        String text = new String(bytes, StandardCharsets.UTF_8);
        if (text.startsWith("﻿")) text = text.substring(1);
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

    /** meta.json writes minApi as a number or a string; a decimal number keeps its integer part. */
    static int parseInt(String text, int fallback) {
        if (text == null) return fallback;
        String trimmed = text.trim();
        int dot = trimmed.indexOf('.');
        if (dot > 0) trimmed = trimmed.substring(0, dot);
        try {
            return Integer.parseInt(trimmed);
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

    private static MessageDigest digest() throws IOException {
        try {
            return MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new IOException("SHA-256 unavailable", e);
        }
    }

    private static String hex(byte[] bytes) {
        StringBuilder hex = new StringBuilder();
        for (byte b : bytes) hex.append(String.format("%02x", b & 0xff));
        return hex.toString();
    }

    static String sha256(File file) throws IOException {
        MessageDigest digest = digest();
        try (InputStream in = new FileInputStream(file)) {
            byte[] buffer = new byte[1 << 16];
            int n;
            while ((n = in.read(buffer)) > 0) digest.update(buffer, 0, n);
        }
        return hex(digest.digest());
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
        if (java.nio.file.Files.isSymbolicLink(dir.toPath())) throw new IOException("refusing to remove the link " + dir);
        File[] children = target.listFiles();
        if (children != null) {
            for (File child : children) {
                boolean link = java.nio.file.Files.isSymbolicLink(child.toPath());
                if ((child.isDirectory() && !link) || !child.delete()) throw new IOException("cannot remove " + child);
            }
        }
        if (!target.delete()) throw new IOException("cannot remove " + target);
    }
}
