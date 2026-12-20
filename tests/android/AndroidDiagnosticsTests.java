// SPDX-License-Identifier: GPL-2.0-or-later
// Headless tests of the Android launcher's pure Java parts (DiagnosticLog, ExecutionEnvironment, DriverPackage, the
// on-screen controller) on a desktop JDK.
// Run by tools/test.ps1 and tools/build.sh: javac -d <tmp> these sources, then java -cp <tmp> with a scratch directory.
package io.github.dragonscrownpropc;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Arrays;
import java.util.List;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

public final class AndroidDiagnosticsTests {
    private static int failures;
    private static int checks;

    static void check(boolean ok, String what) {
        ++checks;
        if (!ok) {
            ++failures;
            System.out.println("FAIL " + what);
        }
    }

    public static void main(String[] args) throws Exception {
        if (args.length != 1) throw new IllegalArgumentException("usage: AndroidDiagnosticsTests <empty scratch directory>");
        Thread watchdog = new Thread(() -> {
            try {
                Thread.sleep(30_000);
                System.out.println("FAIL timeout: the tests did not finish within 30 s");
                System.exit(2);
            } catch (InterruptedException ignored) {
                // main finished first
            }
        }, "watchdog");
        watchdog.setDaemon(true);
        watchdog.start();
        File scratch = new File(args[0]).getCanonicalFile();
        String[] existing = scratch.list();
        if (!scratch.isDirectory() || existing == null || existing.length != 0) {
            throw new IllegalArgumentException(scratch + " must be an existing empty directory");
        }
        names();
        rotation(new File(scratch, "rotation"));
        sizeCap(new File(scratch, "size"));
        sessionHeaders(new File(scratch, "headers"));
        sessionOutcomes();
        detailedLogging(new File(scratch, "detailed"));
        tombstones();
        appendAndExport(new File(scratch, "export"));
        logCopies(new File(scratch, "copy"));
        logCopyRotation(new File(scratch, "copy-rotation"));
        exportWithoutSession(new File(scratch, "missing"));
        environment(scratch);
        operationDeadlines();
        operationLifecycle();
        operationRecovery();
        milestones();
        installOperations();
        benchmarkOperations();
        installProgress();
        installRate();
        installResults();
        installCancel();
        installSource(new File(scratch, "install"));
        launcherPadSteps();
        driverPackages(new File(scratch, "drivers"));
        TouchControlsTests.run(new File(scratch, "touch"));
        DeviceDiagnosticsTests.run(new File(scratch, "device"));
        AndroidTextTests.run(new File(scratch, "text"));
        DriverStoreTests.run(new File(scratch, "driver-store"));
        GameStorageTests.run();
        System.out.println("Android diagnostics tests: " + (checks - failures) + "/" + checks + " passed");
        System.exit(failures == 0 ? 0 : 1);
    }

    private static void logCopies(File root) throws Exception {
        File logs = new File(root, "private");
        File records = new File(root, "driver");
        File state = new File(root, "state");
        File to = new File(root, "external/logs");
        StringBuilder filtered = new StringBuilder();
        LogCopy.Filter filter = lines -> {
            String text = new String(lines, StandardCharsets.UTF_8);
            filtered.append(text);
            return text.replace("secret-value", "<secret>").getBytes(StandardCharsets.UTF_8);
        };
        LogCopy.FileTarget target = new LogCopy.FileTarget(to);

        File log = DiagnosticLog.openSession(logs);
        DiagnosticLog.append(log, "launcher", "first secret-value");
        records.mkdirs();
        Files.write(new File(records, "selection").toPath(), "auto\n".getBytes(StandardCharsets.UTF_8));
        Files.write(new File(logs, "other.txt").toPath(), new byte[] {1});
        File copy = new File(to, log.getName());
        // A copy left by an earlier build, unreadable to adb: it is replaced, never appended to.
        to.mkdirs();
        Files.write(copy.toPath(), "stale".getBytes(StandardCharsets.UTF_8));
        copy.setReadable(false, false);
        copy.setReadable(true, true);
        byte[] original = Files.readAllBytes(log.toPath());
        LogCopy.all(state, target, filter, logs, records, "selection", "health");
        check(text(copy).endsWith("first <secret>\n") && !text(copy).contains("stale") && !text(copy).contains("secret-value"),
                "log copy: filtered content replaces a stale copy");
        check(Arrays.equals(original, Files.readAllBytes(log.toPath())), "log copy: the private log is not changed");
        check(!new File(to, "other.txt").exists() && text(new File(to, "driver/selection")).equals("auto\n")
                && !new File(to, "driver/health").exists(), "log copy: session logs and driver records only");
        java.nio.file.attribute.PosixFileAttributeView posix = Files.getFileAttributeView(copy.toPath(),
                java.nio.file.attribute.PosixFileAttributeView.class);
        if (posix != null) {
            check(posix.readAttributes().permissions().contains(java.nio.file.attribute.PosixFilePermission.GROUP_READ),
                    "log copy: the adb shell's group can read it");
        }

        filtered.setLength(0);
        DiagnosticLog.append(log, "native", "second");
        append(log, "half a li");
        LogCopy.session(state, target, filter, log);
        check(filtered.toString().endsWith("second\n") && !filtered.toString().contains("first")
                && text(copy).endsWith("second\n"), "log copy: only the new whole lines are added");
        append(log, "ne\n");
        LogCopy.session(state, target, filter, log);
        check(text(copy).endsWith("half a line\n"), "log copy: a line is copied once it is complete");

        LogCopy.Filter broken = lines -> {
            throw new IOException("no filter");
        };
        DiagnosticLog.append(log, "native", "third");
        String before = text(copy);
        boolean threw = false;
        try {
            LogCopy.session(state, target, broken, log);
        } catch (IOException e) {
            threw = true;
        }
        check(threw && text(copy).equals(before), "log copy: nothing is copied without the privacy filter");
        LogCopy.session(state, target, filter, log);
        check(text(copy).endsWith("third\n") && lines(copy) == 4, "log copy: it continues where it stopped");

        check(copy.delete(), "log copy: the copy is removed outside the app");
        LogCopy.session(state, target, filter, log);
        check(lines(copy) == 4 && text(copy).contains("first"), "log copy: a lost copy is rewritten from the start");

        Files.write(new File(records, "selection").toPath(), "system\n".getBytes(StandardCharsets.UTF_8));
        LogCopy.all(state, target, filter, logs, records, "selection");
        check(text(new File(to, "driver/selection")).equals("system\n") && lines(copy) == 4,
                "log copy: a changed record is rewritten, an unchanged log is not repeated");

        LogCopy.clear(state, target);
        check(!copy.exists() && !new File(to, "driver/selection").exists() && log.isFile(),
                "log copy: off removes the copies only");
    }

    private static void logCopyRotation(File root) throws Exception {
        File logs = new File(root, "private");
        File state = new File(root, "state");
        File to = new File(root, "logs");
        LogCopy.Filter filter = lines -> lines;
        LogCopy.FileTarget target = new LogCopy.FileTarget(to);
        File first = DiagnosticLog.openSession(logs);
        DiagnosticLog.append(first, "launcher", "one");
        LogCopy.all(state, target, filter, logs, new File(root, "driver"));
        File unrelated = new File(to, "notes.txt");
        Files.write(unrelated.toPath(), new byte[] {2});
        for (int i = 0; i < LogCopy.KEEP; ++i) DiagnosticLog.append(DiagnosticLog.openSession(logs), "launcher", "more");
        LogCopy.all(state, target, filter, logs, new File(root, "driver"));
        check(!new File(to, first.getName()).exists() && first.isFile() && unrelated.isFile()
                && DiagnosticLog.sessions(to).size() == LogCopy.KEEP, "log copy: the newest sessions are kept");

        File big = DiagnosticLog.openSession(logs);
        byte[] line = new byte[1000];
        Arrays.fill(line, (byte) 'x');
        line[999] = '\n';
        try (OutputStream out = new FileOutputStream(big)) {
            for (int i = 0; i < 1500; ++i) out.write(line);
        }
        LogCopy.all(state, target, filter, logs, new File(root, "driver"));
        check(Arrays.equals(Files.readAllBytes(big.toPath()), Files.readAllBytes(new File(to, big.getName()).toPath())),
                "log copy: a log larger than a block arrives whole");
    }

    private static void append(File file, String text) throws IOException {
        try (OutputStream out = new FileOutputStream(file, true)) {
            out.write(text.getBytes(StandardCharsets.UTF_8));
        }
    }

    private static String text(File file) throws IOException {
        return new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8);
    }

    private static long lines(File file) throws IOException {
        return text(file).chars().filter(c -> c == '\n').count();
    }

    private static void launcherPadSteps() {
        PadAxis axis = new PadAxis();
        check(axis.step(0, 0.3f) == 0, "launcher pad: stick drift does not navigate");
        check(axis.step(0, 0.7f) == 1, "launcher pad: the left stick navigates");
        check(axis.step(0, 1f) == 0 && axis.step(0, 0.5f) == 0 && axis.step(0, 0.7f) == 0,
                "launcher pad: a held stick steps once");
        check(axis.step(0, 0.1f) == 0 && axis.step(0, 0.7f) == 1, "launcher pad: a released stick steps again");
        check(axis.step(0, -0.7f) == -1, "launcher pad: a reversed stick steps at once");
        check(axis.step(0, 0) == 0 && axis.step(-1, 0) == -1 && axis.step(-1, -1f) == 0 && axis.step(0, -1f) == 0,
                "launcher pad: the hat and the stick in one direction are one step");
        check(axis.step(1, -1f) == 1, "launcher pad: the hat wins over the stick");
    }

    private static byte[] elf(int machine) {
        byte[] head = new byte[4096];
        head[0] = 0x7f;
        head[1] = 'E';
        head[2] = 'L';
        head[3] = 'F';
        head[4] = 2;
        head[5] = 1;
        head[16] = 3;
        head[18] = (byte) machine;
        head[32] = 64; // one PT_LOAD program header, 16 KiB-aligned
        head[54] = 56;
        head[56] = 1;
        head[64] = 1;
        head[64 + 49] = 0x40;
        byte[] tag = "turnip Mesa driver".getBytes(StandardCharsets.US_ASCII);
        System.arraycopy(tag, 0, head, 200, tag.length);
        return head;
    }

    static byte[] zip(Object... nameAndBytes) throws IOException {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        try (ZipOutputStream out = new ZipOutputStream(bytes)) {
            for (int i = 0; i < nameAndBytes.length; i += 2) {
                ZipEntry entry = new ZipEntry((String) nameAndBytes[i]);
                entry.setTime(946_684_800_000L); // the clock would change a package's hash between two calls
                out.putNextEntry(entry);
                Object data = nameAndBytes[i + 1];
                out.write(data instanceof String ? ((String) data).getBytes(StandardCharsets.UTF_8) : (byte[]) data);
                out.closeEntry();
            }
        }
        return bytes.toByteArray();
    }

    private static DriverPackage.Failure rejected(byte[] zip, File packages, int api) {
        try {
            DriverPackage.install(new java.io.ByteArrayInputStream(zip), packages, api, 4096);
            return null;
        } catch (DriverPackage.Rejected e) {
            return e.failure;
        }
    }

    static String hex(byte[] bytes) throws Exception {
        StringBuilder out = new StringBuilder();
        for (byte b : java.security.MessageDigest.getInstance("SHA-256").digest(bytes)) out.append(String.format("%02x", b & 0xff));
        return out.toString();
    }

    private static DriverPackage.Pin pin(String archiveSha, String librarySha, int minApi) throws DriverPackage.Rejected {
        return DriverPackage.Pin.parse("# comment\nversion 26.3.1\npackage Turnip.zip\nsha256 " + archiveSha
                + "\nlibrary vulkan.turnip.so\nlibrary-sha256 " + librarySha + "\nmin-api " + minApi
                + "\ngenerations 6 7\nneeds libc.so\nneeds libm.so\n");
    }

    private static DriverPackage.Failure pinRejected(DriverPackage.Source source, File dir, DriverPackage.Pin pin, int api) {
        return pinRejected(source, dir, pin, api, 4096);
    }

    private static DriverPackage.Failure pinRejected(DriverPackage.Source source, File dir, DriverPackage.Pin pin, int api,
            long pageSize) {
        try {
            DriverPackage.installPinned(source, dir, pin, api, pageSize);
            return null;
        } catch (DriverPackage.Rejected e) {
            return e.failure;
        }
    }

    private static void pinnedDriver(File dir) throws Exception {
        String meta = "{\"schemaVersion\": 1, \"name\": \"Turnip 26.3.1\", \"vendor\": \"Mesa3D\", \"minApi\": 34, "
                + "\"libraryName\": \"vulkan.turnip.so\"}";
        byte[] library = elf(183);
        byte[] archive = zip("meta.json", meta, "vulkan.turnip.so", library);
        DriverPackage.Pin pin = pin(hex(archive), hex(library), 34);
        check(pin.generations.equals("67") && pin.minApi == 34, "bundled driver: the descriptor parses");
        DriverPackage.Source asset = () -> new java.io.ByteArrayInputStream(archive);
        int[] opened = {0};
        DriverPackage.Source counted = () -> {
            opened[0]++;
            return asset.open();
        };

        check(pinRejected(counted, dir, pin, 33) == DriverPackage.Failure.API && opened[0] == 0,
                "bundled driver: an older Android is refused before anything is read");
        DriverPackage.Installed first = DriverPackage.installPinned(counted, dir, pin, 34, 4096);
        check(first.library.equals("vulkan.turnip.so") && first.sha256.equals(pin.librarySha256) && opened[0] == 1,
                "bundled driver: installed automatically from the asset");
        DriverPackage.Installed cached = DriverPackage.installPinned(counted, dir, pin, 34, 4096);
        check(cached.id().equals(first.id()) && opened[0] == 1, "bundled driver: an intact installation is reused");

        check(pinRejected(asset, dir, pin(hex(new byte[1]), hex(new byte[2]), 34), 34) == DriverPackage.Failure.HASH,
                "bundled driver: a wrong archive hash is rejected");
        check(pinRejected(asset, dir, pin(hex(archive), hex(new byte[2]), 34), 34) == DriverPackage.Failure.HASH,
                "bundled driver: a wrong library hash is rejected");
        check(DriverPackage.integrityError(first) == null, "bundled driver: a rejected update keeps the installed one");
        File fresh = new File(dir.getParentFile(), "fresh");
        check(pinRejected(asset, fresh, pin(hex(new byte[1]), hex(library), 34), 34) == DriverPackage.Failure.HASH
                && fresh.list().length == 0, "bundled driver: a rejected archive leaves nothing behind");

        File installedLibrary = new File(first.dir, first.library);
        Files.write(installedLibrary.toPath(), new byte[] {1, 2, 3});
        check(DriverPackage.integrityError(first) != null, "bundled driver: a changed library is detected before loading");
        DriverPackage.Installed repaired = DriverPackage.installPinned(counted, dir, pin, 34, 4096);
        check(DriverPackage.integrityError(repaired) == null && opened[0] == 2, "bundled driver: a damaged installation is replaced");

        byte[] newer = elf(183);
        newer[300] = 7;
        byte[] newerArchive = zip("meta.json", meta, "vulkan.turnip.so", newer);
        DriverPackage.Installed updated = DriverPackage.installPinned(() -> new java.io.ByteArrayInputStream(newerArchive), dir,
                pin(hex(newerArchive), hex(newer), 34), 34, 4096);
        check(updated.sha256.equals(hex(newer)) && dir.list().length == 1, "bundled driver: an update replaces the old version");
    }

    static DriverPackage.Pin extraPin(String id, String family, String generations, byte[] archive, byte[] library,
            int minApi, int pageSize) throws Exception {
        return DriverPackage.Pin.parse("id " + id + "\nrole extra\nname " + id + "\nversion 1.0\nfamily " + family
                + "\nexperimental yes\ngpus Mali-G57, G77\npackage " + id + ".zip\nsha256 " + hex(archive)
                + "\nlibrary libvulkan_panfrost.so\nlibrary-sha256 " + hex(library) + "\nmin-api " + minApi + "\npage-size "
                + pageSize + "\n" + (generations.isEmpty() ? "" : "generations " + generations + "\n"));
    }

    private static boolean descriptorRejected(String text) {
        try {
            DriverPackage.Pin.parse(text);
            return false;
        } catch (DriverPackage.Rejected e) {
            return e.failure == DriverPackage.Failure.BAD_META;
        }
    }

    private static void extraDrivers(File root) throws Exception {
        String meta = "{\"name\": \"PanVK\", \"minApi\": 29, \"libraryName\": \"libvulkan_panfrost.so\"}";
        byte[] fauxLibrary = elf(183);
        byte[] kbaseLibrary = elf(183);
        kbaseLibrary[300] = 9;
        byte[] fauxArchive = zip("meta.json", meta, "libvulkan_panfrost.so", fauxLibrary);
        byte[] kbaseArchive = zip("meta.json", meta, "libvulkan_panfrost.so", kbaseLibrary);
        DriverPackage.Pin faux = extraPin("panvk-faux123", "panvk", "", fauxArchive, fauxLibrary, 29, 4096);
        DriverPackage.Pin kbase = extraPin("panvk-kbase", "panvk", "", kbaseArchive, kbaseLibrary, 29, 16384);
        check(faux.role.equals("extra") && faux.family == DriverPackage.Family.PANVK && faux.experimental
                && faux.gpus.equals("Mali-G57, G77") && faux.generations.isEmpty() && faux.pageSize == 4096,
                "bundled extra: the descriptor parses");
        check(faux.deviceError(29, 4096) == null && faux.deviceError(29, 16384).contains("4 KiB")
                && faux.deviceError(28, 4096).contains("API 29") && kbase.deviceError(29, 16384) == null,
                "bundled extra: page size and minimum API are checked before anything is extracted");
        check(descriptorRejected("id x\nrole other\nversion 1\npackage p.zip\nsha256 a\nlibrary l.so\nlibrary-sha256 b\n"
                        + "min-api 29\nfamily panvk\n")
                && descriptorRejected("id Bad_Id\nrole extra\nversion 1\npackage p.zip\nsha256 a\nlibrary l.so\n"
                        + "library-sha256 b\nmin-api 29\nfamily panvk\n")
                && descriptorRejected("id t\nrole extra\nversion 1\npackage p.zip\nsha256 a\nlibrary l.so\n"
                        + "library-sha256 b\nmin-api 29\nfamily turnip\n"),
                "bundled extra: an unknown role, an invalid id and a Turnip without generations are rejected");

        File fauxDir = new File(root, faux.id);
        File kbaseDir = new File(root, kbase.id);
        check(pinRejected(() -> new java.io.ByteArrayInputStream(fauxArchive), fauxDir, faux, 33, 16384)
                == DriverPackage.Failure.BAD_LIBRARY && !fauxDir.exists(),
                "bundled extra: a 4 KiB-page driver is refused on a 16 KiB-page device before extraction");
        DriverPackage.Installed a = DriverPackage.installPinned(() -> new java.io.ByteArrayInputStream(fauxArchive), fauxDir, faux,
                33, 4096);
        DriverPackage.Installed b = DriverPackage.installPinned(() -> new java.io.ByteArrayInputStream(kbaseArchive), kbaseDir,
                kbase, 33, 4096);
        check(a.dir.getParentFile().equals(fauxDir.getCanonicalFile()) && b.dir.getParentFile().equals(kbaseDir.getCanonicalFile())
                && a.sha256.equals(hex(fauxLibrary)) && b.sha256.equals(hex(kbaseLibrary)),
                "bundled extra: each driver is extracted into its own directory");
        check(DriverPackage.installedPin(fauxDir, kbase) == null && DriverPackage.installedPin(kbaseDir, faux) == null,
                "bundled extra: one driver's files never stand for another's");
        Files.write(new File(a.dir, a.library).toPath(), new byte[] {1});
        DriverPackage.Installed repaired = DriverPackage.installPinned(() -> new java.io.ByteArrayInputStream(fauxArchive), fauxDir,
                faux, 33, 4096);
        check(DriverPackage.integrityError(repaired) == null && DriverPackage.integrityError(b) == null
                && kbaseDir.list().length == 1, "bundled extra: repairing one driver leaves the others alone");
        DriverPackage.Pin wrongFamily = extraPin("turnip-faux123", "turnip", "6 7 8", fauxArchive, fauxLibrary, 29, 4096);
        check(pinRejected(() -> new java.io.ByteArrayInputStream(fauxArchive), new File(root, "wrong"), wrongFamily, 33, 4096)
                == DriverPackage.Failure.BAD_META, "bundled extra: a package of another family than its descriptor is rejected");
    }

    /**
     * A shared object as an imported driver must be: the HMI hardware module among its dynamic symbols, and DT_NEEDED
     * entries for {@code needed}.
     */
    static byte[] driverElf(int machine, String... needed) {
        byte[] out = elf(machine);
        ByteArrayOutputStream strings = new ByteArrayOutputStream();
        strings.write(0);
        int hmi = strings.size();
        strings.writeBytes("HMI\0".getBytes(StandardCharsets.US_ASCII));
        int[] names = new int[needed.length];
        for (int i = 0; i < needed.length; i++) {
            names[i] = strings.size();
            strings.writeBytes((needed[i] + "\0").getBytes(StandardCharsets.US_ASCII));
        }
        byte[] table = strings.toByteArray();
        System.arraycopy(table, 0, out, 1024, table.length);
        put(out, 1536 + 24, hmi, 4);
        put(out, 1536 + 24 + 6, 1, 2); // defined: a section index other than SHN_UNDEF
        for (int i = 0; i < needed.length; i++) {
            put(out, 2048 + i * 16, 1, 8); // DT_NEEDED
            put(out, 2048 + i * 16 + 8, names[i], 8);
        }
        long[][] sections = {{3, 1024, table.length, 0, 0}, {11, 1536, 48, 1, 24}, {6, 2048, 16L * (needed.length + 1), 1, 16}};
        put(out, 40, 3072, 8);
        put(out, 58, 64, 2);
        put(out, 60, sections.length + 1, 2);
        for (int i = 0; i < sections.length; i++) {
            int at = 3072 + (i + 1) * 64;
            put(out, at + 4, sections[i][0], 4);
            put(out, at + 24, sections[i][1], 8);
            put(out, at + 32, sections[i][2], 8);
            put(out, at + 40, sections[i][3], 4);
            put(out, at + 56, sections[i][4], 8);
        }
        return out;
    }

    private static void put(byte[] data, int at, long value, int bytes) {
        for (int i = 0; i < bytes; i++) data[at + i] = (byte) (value >>> (8 * i));
    }

    /** Sets a field of every central directory entry, as a tool other than ZipOutputStream would write it. */
    private static byte[] patchCentral(byte[] zip, int offset, long value, int bytes) {
        byte[] out = zip.clone();
        for (int i = 0; i + 46 <= out.length; i++) {
            if (out[i] == 0x50 && out[i + 1] == 0x4b && out[i + 2] == 1 && out[i + 3] == 2) put(out, i + offset, value, bytes);
        }
        return out;
    }

    private static DriverPackage.Failure rejected(byte[] zip, File packages, DriverPackage.Device device) {
        try {
            DriverPackage.install(new java.io.ByteArrayInputStream(zip), packages, device);
            return null;
        } catch (DriverPackage.Rejected e) {
            return e.failure;
        }
    }

    private static DriverPackage.Device device(int api, boolean kgsl, boolean mali) {
        return new DriverPackage.Device(api, 4096, true, kgsl, mali, name -> name.equals("libvendor_only.so"));
    }

    private static void driverPackages(File dir) throws Exception {
        File packages = new File(dir, "packages");
        String meta = "{\"schemaVersion\": 1, \"name\": \"Turnip v26.2.5\", \"description\": \"x\", "
                + "\"vendor\": \"Mesa\", \"driverVersion\": \"Vulkan 1.4\", \"minApi\": 27, "
                + "\"libraryName\": \"libvulkan_freedreno.so\", \"extra\": {\"a\": [1, 2]}}";
        byte[] turnip = driverElf(183, "libc.so", "libm.so");
        DriverPackage.Installed pkg = DriverPackage.install(new java.io.ByteArrayInputStream(
                zip("meta.json", meta, "libvulkan_freedreno.so", turnip)), packages, 30, 4096);
        check(pkg.name.equals("Turnip v26.2.5") && pkg.version.equals("Vulkan 1.4") && pkg.library.equals("libvulkan_freedreno.so"),
                "driver package: a Turnip package installs with its meta.json");
        check(pkg.sha256.length() == 64 && pkg.packageSha().length() == 64 && !pkg.packageSha().equals(pkg.sha256)
                && pkg.dir.getParentFile().getCanonicalFile().equals(packages.getCanonicalFile()),
                "driver package: installed under the packages directory with its library and package SHA-256");
        check(pkg.id().startsWith("Turnip_v26_2_5-") && pkg.id().endsWith(pkg.packageSha().substring(0, 12)),
                "driver package: the id is stable and tied to the package hash");
        DriverPackage.Installed again = DriverPackage.read(pkg.dir);
        check(again != null && again.library.equals(pkg.library) && again.sha256.equals(pkg.sha256)
                && again.family() == DriverPackage.Family.TURNIP && again.minApi() == 27 && again.get("vendor").equals("Mesa")
                && again.packageSha().equals(pkg.packageSha()), "driver package: reads back with its details");
        File kept = new File(pkg.dir, "kept-by-the-test");
        Files.write(kept.toPath(), new byte[] {1});
        byte[] turnipZip = zip("meta.json", meta, "libvulkan_freedreno.so", turnip);
        check(DriverPackage.install(new java.io.ByteArrayInputStream(turnipZip), packages, 30, 4096).id().equals(pkg.id()),
                "driver package: the same package re-imports in place");
        check(kept.isFile(), "driver package: a valid installation is reused, not reinstalled");
        Files.write(new File(pkg.dir, "meta.json").toPath(), new byte[] {1});
        DriverPackage.Installed repaired = DriverPackage.install(new java.io.ByteArrayInputStream(turnipZip), packages, 30, 4096);
        check(repaired.id().equals(pkg.id()) && !kept.exists()
                && new File(pkg.dir, "meta.json").length() == meta.getBytes(StandardCharsets.UTF_8).length,
                "driver package: importing the same package repairs a damaged installation");

        check(rejected("not a zip".getBytes(StandardCharsets.UTF_8), packages, 30) == DriverPackage.Failure.BAD_ZIP,
                "driver package: not a zip is rejected");
        check(rejected(zip("../evil.so", turnip, "meta.json", meta), packages, 30) == DriverPackage.Failure.UNSAFE_ENTRY,
                "driver package: a path traversal entry is rejected");
        check(rejected(zip("a/b/libvulkan_freedreno.so", turnip, "a/b/meta.json", meta), packages, 30) == DriverPackage.Failure.UNSAFE_ENTRY,
                "driver package: entries two folders deep are rejected");
        check(rejected(zip("sub/libvulkan_freedreno.so", turnip, "meta.json", meta), packages, 30) == DriverPackage.Failure.UNSAFE_ENTRY,
                "driver package: files split between the root and a folder are rejected");
        check(rejected(zip("/abs.so", turnip), packages, 30) == DriverPackage.Failure.UNSAFE_ENTRY,
                "driver package: an absolute entry is rejected");
        check(rejected(zip("meta.json", meta, "Meta.json", meta, "libvulkan_freedreno.so", turnip), packages, 30)
                == DriverPackage.Failure.UNSAFE_ENTRY, "driver package: duplicate names are rejected");
        byte[] plain = zip("meta.json", meta, "libvulkan_freedreno.so", turnip);
        check(rejected(patchCentral(plain, 8, 1, 2), packages, 30) == DriverPackage.Failure.UNSAFE_ENTRY,
                "driver package: encrypted entries are rejected");
        byte[] link = patchCentral(patchCentral(plain, 5, 3, 1), 38, 0xA1FF0000L, 4);
        check(rejected(link, packages, 30) == DriverPackage.Failure.UNSAFE_ENTRY, "driver package: symbolic links are rejected");
        check(rejected(zip("meta.json", meta, "libvulkan_freedreno.so", turnip, "padding.bin", new byte[8 << 20]), packages, 30)
                == DriverPackage.Failure.TOO_LARGE, "driver package: a decompression bomb is rejected before extraction");
        Object[] many = new Object[2 * 80];
        for (int i = 0; i < 80; i++) {
            many[2 * i] = "f" + i + ".txt";
            many[2 * i + 1] = "x";
        }
        check(rejected(zip(many), packages, 30) == DriverPackage.Failure.TOO_LARGE, "driver package: too many files are rejected");
        check(rejected(zip("libvulkan_freedreno.so", turnip), packages, 30) == DriverPackage.Failure.MISSING_META,
                "driver package: no meta.json is rejected");
        check(rejected(zip("meta.json", "{\"libraryName\": ", "libvulkan_freedreno.so", turnip), packages, 30) == DriverPackage.Failure.BAD_META,
                "driver package: malformed meta.json is rejected");
        check(rejected(zip("meta.json", meta.replace("libvulkan_freedreno.so", "../x.so"), "libvulkan_freedreno.so", turnip), packages, 30)
                == DriverPackage.Failure.BAD_META, "driver package: an unsafe libraryName is rejected");
        check(rejected(zip("meta.json", meta), packages, 30) == DriverPackage.Failure.NO_LIBRARY,
                "driver package: a missing library is rejected");
        check(rejected(zip("meta.json", meta, "libvulkan_freedreno.so", driverElf(62)), packages, 30) == DriverPackage.Failure.BAD_LIBRARY,
                "driver package: a library for another architecture is rejected");
        check(rejected(zip("meta.json", meta, "libvulkan_freedreno.so", turnip, "libextra.so", elf(40)), packages, 30)
                == DriverPackage.Failure.BAD_LIBRARY, "driver package: a dependency for another architecture is rejected");
        check(rejected(zip("meta.json", meta, "libvulkan_freedreno.so", elf(183)), packages, 30) == DriverPackage.Failure.NOT_DRIVER,
                "driver package: a library without the HMI module is not a Vulkan driver");
        check(rejected(zip("meta.json", meta, "libvulkan_freedreno.so", driverElf(183, "libmissing.so")), packages, 30)
                == DriverPackage.Failure.DEPENDENCY, "driver package: a dependency neither the package nor Android has is rejected");
        check(rejected(zip("meta.json", meta, "libvulkan_freedreno.so", driverElf(183, "libvendor_only.so")), new File(dir, "vendor"),
                device(34, true, false)) == null, "driver package: a dependency the device provides is accepted");
        check(rejected(zip("meta.json", meta.replace("\"minApi\": 27", "\"minApi\": 99"), "libvulkan_freedreno.so", turnip), packages, 30)
                == DriverPackage.Failure.API, "driver package: a package for a newer Android is rejected");

        File others = new File(dir, "others");
        DriverPackage.Installed bundledDep = DriverPackage.install(new java.io.ByteArrayInputStream(zip("meta.json", meta,
                "libvulkan_freedreno.so", driverElf(183, "libextra.so"), "libextra.so", driverElf(183))), others, 30, 4096);
        check(bundledDep.get("libraries").equals("libextra.so,libvulkan_freedreno.so"),
                "driver package: a dependency carried by the package is accepted and recorded");
        DriverPackage.Installed wrapped = DriverPackage.install(new java.io.ByteArrayInputStream(zip("Turnip/", new byte[0],
                "Turnip/meta.json", meta.replace("\"minApi\": 27, ", "").replace("\"libraryName\": \"libvulkan_freedreno.so\", ", ""),
                "Turnip/libvulkan_freedreno.so", turnip)), others, 30, 4096);
        check(wrapped.library.equals("libvulkan_freedreno.so") && new File(wrapped.dir, "meta.json").isFile(),
                "driver package: a package in one folder and without libraryName (one Vulkan library) installs");
        String newerMeta = meta.replace("Vulkan 1.4", "Vulkan 1.4.1");
        DriverPackage.Installed second = DriverPackage.install(new java.io.ByteArrayInputStream(
                zip("meta.json", newerMeta, "libvulkan_freedreno.so", turnip)), others, 30, 4096);
        check(!second.id().equals(bundledDep.id()) && DriverPackage.read(bundledDep.dir) != null && DriverPackage.read(second.dir) != null,
                "driver package: two versions of one driver are kept side by side");

        String panvkMeta = "{\"schemaVersion\": 1, \"name\": \"Mali PanVK\", \"description\": \"PanVK for Mali (kbase)\", "
                + "\"author\": \"JimVulkan\", \"packageVersion\": \"1.6.0-r10\", \"vendor\": \"Mesa\", \"driverVersion\": \"26.0.0\", "
                + "\"minApi\": \"31\", \"libraryName\": \"libvulkan_panfrost.so\", \"kernelInterface\": \"kbase\"}";
        byte[] panvkZip = zip("meta.json", panvkMeta, "libvulkan_panfrost.so", driverElf(183, "libc.so"));
        File mali = new File(dir, "mali");
        DriverPackage.Installed panvk = DriverPackage.install(new java.io.ByteArrayInputStream(panvkZip), mali, device(33, false, true));
        check(panvk.family() == DriverPackage.Family.PANVK && panvk.minApi() == 31 && panvk.get("author").equals("JimVulkan"),
                "driver package: a PanVK package installs on a Mali device (Android 13)");
        check(rejected(panvkZip, mali, device(30, false, true)) == DriverPackage.Failure.API,
                "driver package: PanVK with minApi 31 is refused on Android 11");
        check(rejected(panvkZip, mali, device(34, true, false)) == DriverPackage.Failure.GPU,
                "driver package: PanVK is refused on Adreno");
        check(rejected(zip("meta.json", meta, "libvulkan_freedreno.so", turnip), mali, device(33, false, true))
                == DriverPackage.Failure.GPU, "driver package: Turnip is refused on Mali");
        check(rejected(zip("meta.json", meta.replace("\"minApi\": 27", "\"minApi\": 99"), "libvulkan_freedreno.so", turnip), mali,
                device(33, false, true)) == DriverPackage.Failure.GPU, "driver package: the GPU reason comes before the API one");
        String[] malis = mali.list();
        check(malis != null && malis.length == 1, "driver package: refused imports leave the installed one alone");

        File interrupted = new File(dir, "interrupted");
        java.io.InputStream broken = new java.io.InputStream() {
            private int left = 70_000;

            @Override
            public int read() throws IOException {
                if (left-- <= 0) throw new IOException("the picker's stream ended");
                return 0;
            }
        };
        DriverPackage.Failure cut = null;
        try {
            DriverPackage.install(broken, interrupted, 30, 4096);
        } catch (DriverPackage.Rejected e) {
            cut = e.failure;
        }
        String[] leftovers = interrupted.list();
        check(cut == DriverPackage.Failure.IO && leftovers != null && leftovers.length == 0,
                "driver package: an interrupted import leaves nothing behind");

        check(rejected(Arrays.copyOf(turnipZip, turnipZip.length / 2), packages, 30) != null,
                "driver package: a truncated package is rejected");
        String[] left = packages.list();
        check(left != null && left.length == 1, "driver package: rejected imports leave nothing behind");
        DriverPackage.Installed survivor = DriverPackage.read(pkg.dir);
        check(survivor != null && DriverPackage.integrityError(survivor) == null,
                "driver package: rejected imports keep the valid installation");

        Map<String, String> parsed = DriverPackage.parseFlatJson("﻿{\"a\": \"x\\u0041\", \"b\": 3, \"c\": true}".getBytes(StandardCharsets.UTF_8));
        check("xA".equals(parsed.get("a")) && "3".equals(parsed.get("b")) && "true".equals(parsed.get("c")), "driver package: JSON members");
        check(DriverPackage.parseInt("31.0", 0) == 31 && DriverPackage.parseInt("x", 7) == 7, "driver package: minApi as a number or a string");

        byte[] small = driverElf(183);
        small[64 + 49] = 0x10;
        byte[] smallZip = zip("meta.json", meta, "libvulkan_freedreno.so", small);
        File aligned = new File(dir, "aligned");
        check(rejected(smallZip, aligned, 30) == null, "driver package: 4 KiB segments are accepted on 4 KiB pages");
        DriverPackage.Failure large = null;
        try {
            DriverPackage.install(new java.io.ByteArrayInputStream(smallZip), aligned, 30, 16384);
        } catch (DriverPackage.Rejected e) {
            large = e.failure;
        }
        check(large == DriverPackage.Failure.BAD_LIBRARY, "driver package: 4 KiB segments are rejected on 16 KiB pages");
        pinnedDriver(new File(dir, "default"));
        extraDrivers(new File(dir, "extras"));

        boolean refused = false;
        try {
            DriverPackage.removeTree(dir, packages);
        } catch (IOException e) {
            refused = true;
        }
        check(refused && dir.isDirectory(), "driver package: removal outside the packages directory is refused");
        DriverPackage.removeTree(second.dir, others);
        check(!second.dir.exists() && DriverPackage.read(bundledDep.dir) != null, "driver package: removing one version keeps the other");
    }

    private static void installOperations() {
        for (String op : new String[] {NativeOperation.OP_IMPORT_PKG, NativeOperation.OP_REINSTALL_PKG,
                NativeOperation.OP_IMPORT_FOLDER, NativeOperation.OP_IMPORT_PREPARED}) {
            check(NativeOperation.isInstall(op), op + " is an install");
            check(NativeOperation.deadlineMs(op) == NativeOperation.NO_DEADLINE, op + " has no deadline");
            check(!NativeOperation.freshWorkerAfter(op), op + " keeps its worker process");
        }
        check(!NativeOperation.isInstall(NativeOperation.OP_GAME_INFO), "game information is not an install");
        check(NativeOperation.deadlineMs(NativeOperation.OP_GAME_INFO) > 0, "game information has a deadline");

        NativeOperation op = new NativeOperation();
        check(op.start(NativeOperation.OP_IMPORT_PKG, 0), "install starts");
        check(!op.expired(24L * 3600 * 1000), "an install never expires");
        check(op.status(61_000).startsWith("Running: Import PKG, 61 s elapsed (no time limit)"), "install status: " + op.status(61_000));
        check(!op.start(NativeOperation.OP_IMPORT_FOLDER, 1), "a second install is refused while one runs");
        check(!op.start(NativeOperation.OP_GAME_LOAD_CHECK, 1), "a loader check is refused while an install runs");
        check(op.requestCancel(), "first cancel asks the installer to stop");
        check(!op.requestCancel(), "second cancel is not a new request");
        check(op.status(2000).startsWith("Cancelling"), "status shows the cancel: " + op.status(2000));
        check(op.end(NativeOperation.Outcome.COMPLETED), "the installer's cancelled result ends it");
        check(op.start(NativeOperation.OP_GAME_CHECK, 3000) && !op.cancelRequested(), "a new operation starts without the cancel");
    }

    private static void benchmarkOperations() {
        for (String op : new String[] {NativeOperation.OP_STORAGE_BENCHMARK, NativeOperation.OP_PKG_BENCHMARK}) {
            check(NativeOperation.isBenchmark(op), op + " is a benchmark");
            check(!NativeOperation.isInstall(op), op + " is not an install");
            check(NativeOperation.supportsCooperativeCancel(op), op + " supports cooperative cancel");
            check(NativeOperation.deadlineMs(op) > 0 && NativeOperation.deadlineMs(op) <= 180_000,
                    op + " has a short bounded deadline");
            check(!NativeOperation.freshWorkerAfter(op), op + " keeps its worker process");
        }
    }

    private static void installProgress() {
        InstallProgress p = new InstallProgress();
        check(p.shouldSend(0), "the first report is sent");
        check(!p.shouldSend(100), "reports are throttled");
        check(p.shouldSend(100 + InstallProgress.SEND_INTERVAL_MS), "a report is sent after the interval");
        p.stage(3, "");
        check(p.shouldSend(InstallProgress.SEND_INTERVAL_MS + 101), "a stage change is sent at once");
        check(p.stageText().equals("Extracting or importing files"), "default stage name");
        p.stage(1, "Reading game metadata");
        check(p.stage() == 3, "stages never go back");
        p.stage(8, "x");
        p.stage(0, "x");
        check(p.stage() == 3, "out-of-range stages are ignored");
        p.source("Dragon's Crown Pro, CUSA10454, USA, version 1.00");
        p.file("Image0/data.cpk");
        long big = 5L << 30;
        p.progress(big / 2, big);
        check(InstallProgress.percent(big / 2, big) == 50, "percent beyond 4 GiB");
        check(InstallProgress.percent(1, 0) == 0 && InstallProgress.percent(9, 3) == 100, "percent bounds");
        check(InstallProgress.bytes(big).equals("5.00 GiB"), "GiB formatting: " + InstallProgress.bytes(big));
        String text = p.text("Import PKG", 125_000);
        check(text.contains("Stage 3 of 7: Extracting or importing files\n"), "stage line: " + text);
        check(text.contains("Game: Dragon's Crown Pro, CUSA10454, USA, version 1.00\n"), "source line");
        check(text.contains("File: Image0/data.cpk\n"), "file line");
        check(text.contains("Processed: 2.50 GiB of 5.00 GiB (50%)\n"), "bytes line: " + text);
        check(text.endsWith("Elapsed: 2:05"), "elapsed line: " + text);
        p.stage(4, "Preparing executable");
        check(p.done() == 0 && p.total() == 0 && p.file().isEmpty(), "a new stage resets bytes and file");
        check(new InstallProgress().text("Import PKG", 0).contains("Starting"), "before the first stage");
        check(InstallProgress.STAGE_NAMES.length == InstallProgress.STAGES, "seven stage names");
    }

    private static void installRate() {
        InstallProgress p = new InstallProgress();
        p.stage(3, "");
        long mib = 1L << 20;
        p.progress(0, 100 * mib, 0);
        check(p.bytesPerSecond() == 0 && p.etaSeconds() < 0, "no speed before a second of progress");
        check(p.text("Import PKG", 0).contains("Speed: Calculating, ETA: Calculating\n"), "initial calculating text");
        p.progress(5 * mib, 100 * mib, 500);
        check(p.bytesPerSecond() == 0, "samples under a second are batched");
        p.progress(10 * mib, 100 * mib, 1000);
        check(Math.abs(p.bytesPerSecond() - 10 * mib) < 1, "the first sample is the plain rate: " + p.bytesPerSecond());
        check(p.etaSeconds() < 0, "eta stays Calculating during the initial measurement window");
        check(p.text("Import PKG", 1000).contains("Speed: 10.0 MiB/s, ETA: Calculating\n"), "initial eta calculating text");
        p.progress(30 * mib, 100 * mib, 3000);
        check(p.etaReady() && p.etaSeconds() > 0, "eta becomes available after representative time and data");
        String text = p.text("Import PKG", 3000);
        check(text.contains("Speed: 10.0 MiB/s, about 7 s left\n"), "representative speed and eta: " + text);
        p.progress(30 * mib, 100 * mib, 4000);
        double smoothed = 10 * mib * Math.exp(-1.0 / InstallProgress.RATE_TIME_CONSTANT_S);
        check(Math.abs(p.bytesPerSecond() - smoothed) < 1, "a stall lowers the speed gradually: " + p.bytesPerSecond());
        p.progress(100 * mib, 100 * mib, 5000);
        check(p.etaSeconds() < 0, "no eta once everything is processed");
        p.stage(4, "");
        check(p.bytesPerSecond() == 0 && !p.text("Import PKG", 0).contains("Speed"), "a new stage forgets the speed");
        check(InstallProgress.duration(45).equals("45 s") && InstallProgress.duration(90).equals("2 min")
                && InstallProgress.duration(3700).equals("1 h 1 min"), "duration formatting");

        // Genuinely slow throughput is never hidden once MAX_CALCULATING_MS has elapsed.
        InstallProgress slow = new InstallProgress();
        slow.stage(3, "");
        slow.progress(0, 5000 * mib, 0);
        slow.progress(5 * mib, 5000 * mib, InstallProgress.MAX_CALCULATING_MS);
        check(slow.etaReady() && slow.etaSeconds() > 3600, "slow throughput reports its real long eta after 10 s");
    }

    private static void installResults() {
        NativeOperation.Outcome done = NativeOperation.Outcome.COMPLETED;
        String already = "already installed\nsource: package selected package\n"
                + "installed: CUSA10454 1.00 USA (already installed)\n"
                + "Android runtime: the bring-up target build; the loader check loads it up to the entry point\n";
        check(NativeOperation.installHeadline(done, already).equals("Already installed"), "already installed headline");
        check(NativeOperation.alreadyInstalledBuild(already).equals("CUSA10454 1.00 USA"),
                "the already installed build: " + NativeOperation.alreadyInstalledBuild(already));
        check(NativeOperation.alreadyInstalledBuild("already installed\ninstalled: CUSA10209 1.00 Asia/Hong Kong, region"
                + " Asia/Hong Kong (already installed)\n").equals("CUSA10209 1.00 Asia/Hong Kong"), "a build named with details");
        check(NativeOperation.alreadyInstalledBuild("installed\ninstalled: CUSA10454 1.00 USA\n").isEmpty(),
                "a new installation offers no reinstall");
        check(NativeOperation.installHeadline(done, "installed\nfiles: 9").equals("Installed"), "installed headline");
        check(NativeOperation.installHeadline(done, "cancelled\ninstall cancelled").startsWith("Cancelled"), "cancelled headline");
        check(NativeOperation.installHeadline(done, "failed\nreason: x").startsWith("Failed"), "failed headline");
        check(NativeOperation.installHeadline(NativeOperation.Outcome.CANCELLED, "").startsWith("Cancelled"),
                "a stopped installer reads as cancelled");
        check(NativeOperation.installHeadline(NativeOperation.Outcome.WORKER_ENDED, "").startsWith("Failed: the worker"),
                "a crashed worker reads as failed");
        String finished = InstallProgress.finished("Import PKG", "Already installed", 1500);
        check(finished.equals("Import PKG\nResult: Already installed\nTime: 0:01"), "the ended panel: " + finished);
        check(!finished.contains("Stage"), "the ended panel shows no stage");
    }

    private static InstallSource.Node folder(String name, String... files) {
        InstallSource.Node dir = new InstallSource.Node(name, name, true, 0);
        for (String file : files) dir.children.add(new InstallSource.Node(name + "/" + file, file, false, 10));
        return dir;
    }

    private static InstallSource.Node game(String name, boolean marker) {
        InstallSource.Node dir = marker ? folder(name, "eboot.bin", InstallSource.PREPARED_MARKER) : folder(name, "eboot.bin");
        dir.children.add(folder("sce_sys", "param.sfo"));
        return dir;
    }

    /** A cancel between the Java check and the native installer is never lost. */
    private static void installCancel() throws InterruptedException {
        final boolean[] nativeFlag = {true}; // a finished installation's request is still raised
        InstallCancel first = new InstallCancel(() -> nativeFlag[0] = false, () -> nativeFlag[0] = true);
        check(first.begin() && !nativeFlag[0], "install cancel: a new installation clears the previous request");
        first.cancel();
        check(first.cancelled() && nativeFlag[0], "install cancel: a cancel after the start reaches the native installer");
        check(!first.begin() && nativeFlag[0], "install cancel: a cancelled installation never clears the request again");
        InstallCancel early = new InstallCancel(() -> nativeFlag[0] = false, () -> nativeFlag[0] = true);
        early.cancel();
        check(!early.begin() && nativeFlag[0], "install cancel: a cancel before the start stops it before the native call");

        // Racing threads: whatever the order, a cancelled installation either never starts or leaves the flag raised.
        for (int round = 0; round < 200; ++round) {
            final java.util.concurrent.atomic.AtomicBoolean flag = new java.util.concurrent.atomic.AtomicBoolean(true);
            InstallCancel racing = new InstallCancel(() -> flag.set(false), () -> flag.set(true));
            final boolean[] started = new boolean[1];
            java.util.concurrent.CountDownLatch go = new java.util.concurrent.CountDownLatch(1);
            Thread starter = new Thread(() -> {
                try {
                    go.await();
                } catch (InterruptedException e) {
                    return;
                }
                started[0] = racing.begin();
            });
            Thread canceller = new Thread(() -> {
                try {
                    go.await();
                } catch (InterruptedException e) {
                    return;
                }
                racing.cancel();
            });
            starter.start();
            canceller.start();
            go.countDown();
            starter.join(5_000);
            canceller.join(5_000);
            if (starter.isAlive() || canceller.isAlive()) {
                check(false, "install cancel: the racing threads did not finish");
                return;
            }
            if (!flag.get()) {
                check(false, "install cancel: round " + round + " lost the cancel (started=" + started[0] + ")");
                return;
            }
        }
        check(true, "install cancel: 200 racing rounds kept every cancel");
    }

    private static void installSource(File dir) throws IOException {
        for (String bad : new String[] {"", ".", "..", "a/b", "a\\b", "nul\u0000", "tab\t", null}) {
            check(!InstallSource.validName(bad), "name rejected: " + bad);
        }
        for (String good : new String[] {"eboot.bin", "sce_sys", ".dcp_view.json", "Image0", "...x"}) {
            check(InstallSource.validName(good), "name accepted: " + good);
        }
        check(!InstallSource.validName("x".repeat(256)), "overlong name rejected");

        long big = 6L << 30;
        check(InstallSource.requiredBytes(big) == big + InstallSource.MARGIN_BYTES, "space includes the margin");
        check(!InstallSource.enoughSpace(big, big), "exactly the payload is not enough");
        check(InstallSource.enoughSpace(big, big + InstallSource.MARGIN_BYTES), "payload plus margin is enough");

        InstallSource.Node root = game("", false);
        check(InstallSource.findGameFolder(root) == root, "the selection is the game folder");
        InstallSource.Node parent = folder("");
        InstallSource.Node inner = game("CUSA10454", false);
        parent.children.add(inner);
        check(InstallSource.findGameFolder(parent) == inner, "the only game folder inside the selection");
        parent.children.add(game("CUSA07001", false));
        check(InstallSource.findGameFolder(parent) == null, "two game folders are ambiguous");
        InstallSource.Node noSfo = folder("", "eboot.bin");
        noSfo.children.add(folder("sce_sys"));
        check(InstallSource.findGameFolder(noSfo) == null, "param.sfo is required");
        check(root.fileCount() == 2 && root.totalBytes() == 20, "file count and bytes");

        InstallSource.Node desktop = folder("");
        InstallSource.Node prepared = folder("prepared");
        desktop.children.add(prepared);
        InstallSource.Node us = game("v1.03", true);
        prepared.children.add(us);
        prepared.children.add(game("unfinished", false));
        List<String> candidates = new java.util.ArrayList<>();
        check(InstallSource.findPreparedBuild(desktop, candidates) == us, "the one prepared build with a marker");
        prepared.children.add(game("CUSA07001-1.03", true));
        check(InstallSource.findPreparedBuild(desktop, candidates) == null, "two prepared builds are ambiguous");
        check(candidates.size() == 2 && candidates.get(0).equals("CUSA07001-1.03"), "candidates listed: " + candidates);
        InstallSource.Node build = game("", true);
        check(InstallSource.findPreparedBuild(build, new java.util.ArrayList<>()) == build, "a build folder selected directly");

        File gameDir = new File(dir, "game");
        check(!InstallSource.hasInstalledBuild(gameDir), "no installation in an empty folder");
        File app0 = new File(gameDir, "prepared/v1.03");
        File image = new File(gameDir, "image/v1.03");
        check(app0.mkdirs() && image.mkdirs(), "layout created");
        Files.write(new File(app0, InstallSource.PREPARED_MARKER).toPath(), new byte[] {'{', '}'});
        check(!InstallSource.hasInstalledBuild(gameDir), "a marker without boot.bin is not installed");
        Files.write(new File(image, "boot.bin").toPath(), new byte[] {1});
        check(InstallSource.hasInstalledBuild(gameDir), "marker and boot.bin are installed");
    }

    private static void names() {
        check(DiagnosticLog.number("dcp_android_001.log") == 1, "number of dcp_android_001.log");
        check(DiagnosticLog.number("dcp_android_12345.log") == 12345, "five-digit number");
        check(DiagnosticLog.number("dcp_android_123456.log") == -1, "six digits rejected");
        check(DiagnosticLog.number("dcp_android_.log") == -1, "empty number rejected");
        check(DiagnosticLog.number("dcp_android_01a.log") == -1, "non-digit rejected");
        check(DiagnosticLog.number("dcp_android_001.txt") == -1, "other suffix rejected");
        check(DiagnosticLog.number("other_001.log") == -1, "other prefix rejected");
        check(DiagnosticLog.number(null) == -1, "null rejected");
    }

    private static void rotation(File dir) throws IOException {
        File first = DiagnosticLog.openSession(dir);
        check(first.getName().equals("dcp_android_001.log") && first.length() == 0, "first session is 001 and empty");
        File unrelated = new File(dir, "keep-me.txt");
        Files.write(unrelated.toPath(), new byte[] {1});
        File last = first;
        int opened = DiagnosticLog.KEEP + 5;
        for (int i = 1; i < opened; ++i) last = DiagnosticLog.openSession(dir);
        check(DiagnosticLog.number(last.getName()) == opened, "numbering continues to " + opened);
        List<File> sessions = DiagnosticLog.sessions(dir);
        check(sessions.size() == DiagnosticLog.KEEP, "only the newest " + DiagnosticLog.KEEP + " sessions remain");
        check(sessions.get(0).equals(last), "sessions are newest first");
        check(DiagnosticLog.number(sessions.get(sessions.size() - 1).getName()) == opened - DiagnosticLog.KEEP + 1,
                "oldest kept is the KEEP-th newest");
        check(unrelated.isFile(), "files of other names are never deleted");
        File nested = new File(dir, "nested");
        check(nested.mkdir(), "nested directory created");
        check(DiagnosticLog.number(nested.getName()) == -1 && nested.isDirectory(), "directories are untouched");
    }

    private static void sizeCap(File dir) throws IOException {
        byte[] kib = new byte[1024];
        for (int i = 0; i < 6; ++i) Files.write(DiagnosticLog.openSession(dir, 4096).toPath(), kib);
        List<File> sessions = DiagnosticLog.sessions(dir);
        long total = 0;
        for (File log : sessions) total += log.length();
        check(total - sessions.get(0).length() <= 4096, "older sessions stay within the cap: " + total);
        check(DiagnosticLog.number(sessions.get(0).getName()) == 6, "the newest session is kept");
        check(DiagnosticLog.number(sessions.get(sessions.size() - 1).getName()) > 1, "the oldest sessions went first");
        File big = DiagnosticLog.openSession(dir, 4096);
        Files.write(big.toPath(), new byte[8192]);
        File next = DiagnosticLog.openSession(dir, 4096);
        check(big.isFile() && next.isFile(), "the two newest stay even when one alone exceeds the cap");
    }

    private static void sessionHeaders(File dir) throws IOException {
        File launcher = DiagnosticLog.openSession(dir);
        DiagnosticLog.writeLauncherHeader(launcher, "abc123");
        File game = DiagnosticLog.openSession(dir);
        DiagnosticLog.writeGameHeader(game, "abc123", launcher.getName(), 1_700_000_000_123L);
        try (OutputStream out = new FileOutputStream(game, true)) {
            out.write("12:00:00.000 [native] native library: /data/x/libdcp_android.so, build abc123, pid 5014\n"
                    .getBytes(StandardCharsets.UTF_8));
        }
        String launcherHead = DiagnosticLog.head(launcher);
        String gameHead = DiagnosticLog.head(game);
        check(!DiagnosticLog.isGameSession(launcherHead), "a launcher session is not a game session");
        check(launcherHead.contains("[session] launcher session " + launcher.getName() + ", build abc123"),
                "launcher header: " + launcherHead);
        check(DiagnosticLog.isGameSession(gameHead), "a game session is recognised");
        check(gameHead.contains("launcher log " + launcher.getName()), "the game log names its launcher log");
        check(DiagnosticLog.startedAt(gameHead) == 1_700_000_000_123L, "game start time read back");
        check(DiagnosticLog.pid(gameHead) == 5014, "game pid read from the native library line");
        check(DiagnosticLog.pid(launcherHead) == 0, "no pid before the native library line");
        check(!DiagnosticLog.hasOutcome(DiagnosticLog.tail(game)), "no outcome yet");
        DiagnosticLog.append(game, SessionOutcome.SOURCE, SessionOutcome.format(game.getName(), null, true, "", 12));
        String tail = DiagnosticLog.tail(game);
        check(DiagnosticLog.hasOutcome(tail), "outcome recorded");
        check(tail.contains("[outcome] failed: no") && tail.contains("[outcome] result: ended normally"), "outcome lines: " + tail);
    }

    private static SessionOutcome.Exit exit(int reason, int status) {
        SessionOutcome.Exit exit = new SessionOutcome.Exit();
        exit.pid = 5014;
        exit.reason = reason;
        exit.status = status;
        return exit;
    }

    private static void detailedLogging(File dir) throws IOException {
        File game = new File(dir, "game"), logs = new File(dir, "logs");
        check(new File(game, "user").mkdirs(), "isolated game folder created");
        File ini = new File(new File(game, "user"), "dcp.ini");
        check(DiagnosticLog.detailed(game), "no settings file: Detailed logging is on");
        for (String text : new String[] {"vsync = 0\n", "detailed_logging = 1\n", "detailed_logging = garbage\r\n"}) {
            Files.write(ini.toPath(), text.getBytes(StandardCharsets.UTF_8));
            check(DiagnosticLog.detailed(game), "on for " + text.trim());
        }
        Files.write(ini.toPath(), "vsync = 1\r\ndetailed_logging = 0\r\n".getBytes(StandardCharsets.UTF_8));
        boolean off = DiagnosticLog.detailed(game);
        check(!off, "the launcher's Off is read");

        SessionOutcome.Exit killed = exit(SessionOutcome.REASON_SIGNALED, 9);
        check(SessionOutcome.discardsLog(killed, true, off) && SessionOutcome.discardsLog(null, true, off),
                "a normal exit discards its log");
        check(!SessionOutcome.discardsLog(killed, true, true), "a normal exit keeps its log with Detailed logging on");
        check(!SessionOutcome.discardsLog(exit(SessionOutcome.REASON_CRASH_NATIVE, 11), true, off), "a crash keeps its log");
        check(!SessionOutcome.discardsLog(exit(SessionOutcome.REASON_ANR, 0), true, off), "a freeze keeps its log");
        check(!SessionOutcome.discardsLog(exit(SessionOutcome.REASON_USER_REQUESTED, 0), false, off)
                && !SessionOutcome.discardsLog(null, false, off), "an abnormal end keeps its log");

        File log = DiagnosticLog.openSession(logs), other = DiagnosticLog.openSession(logs);
        File note = new File(logs, "keep-me.txt"), outside = new File(dir, "dcp_android_001.log");
        Files.write(note.toPath(), new byte[] {1});
        Files.write(outside.toPath(), new byte[] {1});
        check(DiagnosticLog.discard(logs, log) && !log.exists(), "the session's log is removed");
        check(!DiagnosticLog.discard(logs, note) && !DiagnosticLog.discard(logs, outside) && note.isFile()
                && outside.isFile() && other.isFile(), "no other file is removed");
    }

    private static void sessionOutcomes() {
        check(SessionOutcome.failed(exit(SessionOutcome.REASON_CRASH_NATIVE, 4), false), "native crash failed");
        check(SessionOutcome.result(exit(SessionOutcome.REASON_CRASH_NATIVE, 4), false).equals("native crash (SIGILL)"),
                "native crash names its signal");
        check(SessionOutcome.failed(exit(SessionOutcome.REASON_ANR, 0), false), "ANR failed");
        check(SessionOutcome.failed(exit(SessionOutcome.REASON_LOW_MEMORY, 0), false), "low memory failed");
        check(!SessionOutcome.failed(exit(SessionOutcome.REASON_USER_REQUESTED, 0), false), "a force stop is not a failure");
        check(!SessionOutcome.failed(exit(SessionOutcome.REASON_EXIT_SELF, 0), true), "a normal exit is not a failure");
        check(SessionOutcome.failed(exit(SessionOutcome.REASON_EXIT_SELF, 1), false), "an exit without a result failed");
        check(!SessionOutcome.failed(exit(SessionOutcome.REASON_SIGNALED, 9), true), "killed after leaving is fine");
        check(SessionOutcome.failed(null, false) && !SessionOutcome.failed(null, true), "no record: the game screen decides");
        check(SessionOutcome.reasonName(99).equals("reason 99"), "unknown reason named by number");
        SessionOutcome.Exit crashed = exit(SessionOutcome.REASON_CRASH_NATIVE, 4);
        crashed.pssKb = 2_698 * 1024;
        crashed.rssKb = 2_803 * 1024;
        crashed.description = "crash\nsecond line";
        String text = SessionOutcome.format("dcp_android_012.log", crashed, false, "", 95);
        check(text.startsWith("session: dcp_android_012.log, pid 5014, 95 s\nfailed: yes\n"), "outcome header: " + text);
        check(text.contains("memory at exit: pss 2698 MiB, rss 2803 MiB"), "memory at exit");
        check(text.contains("\"crash\"") && !text.contains("second line"), "description cut to one line");
        check(text.contains("no tombstone"), "a native crash without a tombstone says so");
        SessionOutcome.Exit anr = exit(SessionOutcome.REASON_ANR, 0);
        StringBuilder trace = new StringBuilder();
        for (int i = 0; i < 1000; ++i) trace.append("line ").append(i).append('\n');
        anr.trace = trace.toString().getBytes(StandardCharsets.UTF_8);
        String anrText = SessionOutcome.format("s", anr, false, "", -1);
        check(anrText.contains("ANR trace (first " + SessionOutcome.MOST_TRACE_BYTES), "ANR trace bounded");
        check(anrText.length() < 2 * SessionOutcome.MOST_TRACE_BYTES, "ANR block stays small");
    }

    private static void varint(ByteArrayOutputStream out, long value) {
        while ((value & ~0x7fL) != 0) {
            out.write((int) ((value & 0x7f) | 0x80));
            value >>>= 7;
        }
        out.write((int) value);
    }

    private static void number(ByteArrayOutputStream out, int field, long value) {
        varint(out, (long) field << 3);
        varint(out, value);
    }

    private static void bytes(ByteArrayOutputStream out, int field, byte[] value) {
        varint(out, ((long) field << 3) | 2);
        varint(out, value.length);
        out.write(value, 0, value.length);
    }

    private static void text(ByteArrayOutputStream out, int field, String value) {
        bytes(out, field, value.getBytes(StandardCharsets.UTF_8));
    }

    private static byte[] tombstoneFrame(long relPc, String function, long offset, String file, String buildId) {
        ByteArrayOutputStream f = new ByteArrayOutputStream();
        number(f, 1, relPc);
        number(f, 2, 0x7000_0000_0000L + relPc); // absolute pc, never shown
        if (!function.isEmpty()) text(f, 4, function);
        number(f, 5, offset);
        text(f, 6, file);
        text(f, 8, buildId);
        return f.toByteArray();
    }

    private static byte[] tombstoneThread(int id, String name, byte[]... frames) {
        ByteArrayOutputStream t = new ByteArrayOutputStream();
        number(t, 1, id);
        text(t, 2, name);
        bytes(t, 3, new byte[] {0x0a, 0x02, 'x', '0'}); // registers, never shown
        for (byte[] frame : frames) bytes(t, 4, frame);
        ByteArrayOutputStream entry = new ByteArrayOutputStream();
        number(entry, 1, id);
        bytes(entry, 2, t.toByteArray());
        return entry.toByteArray();
    }

    private static void tombstones() {
        ByteArrayOutputStream signal = new ByteArrayOutputStream();
        number(signal, 1, 4);
        text(signal, 2, "SIGILL");
        number(signal, 3, 1);
        text(signal, 4, "ILL_ILLOPC");
        number(signal, 8, 1);
        number(signal, 9, 0x8000d1d90L);
        ByteArrayOutputStream cause = new ByteArrayOutputStream();
        text(cause, 1, "an illegal instruction");
        ByteArrayOutputStream tomb = new ByteArrayOutputStream();
        text(tomb, 2, "realme/fingerprint"); // never shown
        number(tomb, 5, 5014);
        number(tomb, 6, 5101);
        bytes(tomb, 10, signal.toByteArray());
        bytes(tomb, 15, cause.toByteArray());
        bytes(tomb, 16, tombstoneThread(5014, "main",
                tombstoneFrame(0x1000, "", 0, "/system/lib64/libc.so", "aa")));
        bytes(tomb, 16, tombstoneThread(5101, "guest 0",
                tombstoneFrame(0x8000d1d90L, "", 0, "<anonymous:8000000000>", ""),
                tombstoneFrame(0x2c6dd94, "appearance_unit_weapon", 132,
                        "/data/app/~~secret==/io.github.dragonscrownpropc-x==/lib/arm64/libdcp_android.so", "7f2b8dd4")));
        text(tomb, 18, "logcat contents");
        String summary = SessionOutcome.tombstoneSummary(tomb.toByteArray());
        check(summary.startsWith("crash: signal 4 (SIGILL), code 1 (ILL_ILLOPC), fault address 0x8000d1d90\n"),
                "tombstone signal line: " + summary);
        check(summary.contains("cause: an illegal instruction"), "cause shown");
        check(summary.contains("crash thread: guest 0 (tid 5101)"), "the crashing thread is chosen by tid");
        check(summary.contains("#01 pc 0000000002c6dd94  libdcp_android.so (appearance_unit_weapon+132) (BuildId: 7f2b8dd4)"),
                "frame with function, offset and build id");
        check(!summary.contains("secret") && !summary.contains("/data/app"), "install paths are reduced to file names");
        check(!summary.contains("libc.so") && !summary.contains("fingerprint") && !summary.contains("logcat"),
                "other threads, the fingerprint and logs are not shown");
        byte[] truncated = java.util.Arrays.copyOf(tomb.toByteArray(), 30);
        check(SessionOutcome.tombstoneSummary(truncated).startsWith("crash details: the tombstone could not be read"),
                "a truncated tombstone is reported, never thrown");
        byte[] whole = tomb.toByteArray();
        String cut = SessionOutcome.tombstoneSummary(java.util.Arrays.copyOf(whole, whole.length - 5));
        check(cut.contains("the tombstone was cut short") && cut.contains("crash thread: guest 0 (tid 5101)"),
                "a tombstone cut after the crashing thread keeps it: " + cut);
        SessionOutcome.Exit crash = exit(SessionOutcome.REASON_CRASH_NATIVE, 4);
        crash.trace = tomb.toByteArray();
        check(SessionOutcome.format("s", crash, false, "", 3).contains("crash thread: guest 0"), "format includes the tombstone");
    }

    private static void appendAndExport(File dir) throws IOException {
        File previous = DiagnosticLog.openSession(dir);
        DiagnosticLog.append(previous, "worker 42", "BEGIN CPU backend initialization");
        File current = DiagnosticLog.openSession(dir);
        DiagnosticLog.append(current, "launcher", "launcher started\nsecond line\n");
        // A native line written by another process with O_APPEND lands after the launcher's lines.
        try (OutputStream out = new FileOutputStream(current, true)) {
            out.write("12:00:00.000 [native] guest CPU init: begin\n".getBytes(StandardCharsets.UTF_8));
        }
        String text = new String(Files.readAllBytes(current.toPath()), StandardCharsets.UTF_8);
        String[] lines = text.split("\n");
        check(lines.length == 3, "two launcher lines and one native line: " + lines.length);
        check(lines[0].matches("\\d\\d:\\d\\d:\\d\\d\\.\\d{3} \\[launcher] launcher started"), "line format: " + lines[0]);
        check(lines[1].endsWith("[launcher] second line"), "every line is stamped");
        check(lines[2].contains("[native] guest CPU init: begin"), "appended native line kept");

        ByteArrayOutputStream out = new ByteArrayOutputStream();
        long written = DiagnosticLog.export(dir, current, "== header ==", 3, out);
        String exported = out.toString("UTF-8");
        check(written == out.size() && written > 0, "export returns the bytes written");
        check(exported.startsWith("== header ==\n"), "header first");
        int currentAt = exported.indexOf("== current session " + current.getName());
        int previousAt = exported.indexOf("== previous session " + previous.getName());
        check(currentAt > 0 && previousAt > currentAt, "current session, then the previous (crashed) one");
        check(exported.contains("BEGIN CPU backend initialization"), "previous session content exported");
        check(exported.contains("guest CPU init: begin"), "native lines exported");
    }

    private static void exportWithoutSession(File dir) throws IOException {
        check(dir.mkdir(), "empty log directory created");
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        long written = DiagnosticLog.export(dir, null, "header", 3, out);
        String exported = out.toString("UTF-8");
        check(written > 0 && exported.contains("not created"), "a missing session log is reported, never an empty file");
        check(exported.contains("no previous session logs"), "no previous logs reported");
    }

    private static void environment(File scratch) throws IOException {
        final String arm = "arm64-v8a", x64 = "x86_64";
        check(ExecutionEnvironment.classify(arm, "aarch64", ExecutionEnvironment.EM_AARCH64)
                == ExecutionEnvironment.Kind.ARM64_NATIVE, "physical ARM64 device");
        check(ExecutionEnvironment.classify(arm, "aarch64", -1) == ExecutionEnvironment.Kind.ARM64_NATIVE,
                "ARM64 device with unreadable /proc/self/exe");
        check(ExecutionEnvironment.classify(arm, "x86_64", ExecutionEnvironment.EM_X86_64)
                == ExecutionEnvironment.Kind.ARM64_TRANSLATED, "ARM64 package through a native bridge (BlueStacks)");
        check(ExecutionEnvironment.classify(arm, "i686", ExecutionEnvironment.EM_386)
                == ExecutionEnvironment.Kind.ARM64_TRANSLATED, "ARM64 package on 32-bit x86");
        check(ExecutionEnvironment.classify(x64, "x86_64", ExecutionEnvironment.EM_X86_64)
                == ExecutionEnvironment.Kind.X86_64_NATIVE, "x86-64 development package");
        check(ExecutionEnvironment.classify(x64, "aarch64", ExecutionEnvironment.EM_AARCH64)
                == ExecutionEnvironment.Kind.UNKNOWN, "x86-64 package on ARM is unknown");
        check(ExecutionEnvironment.classify(arm, "x86_64", ExecutionEnvironment.EM_AARCH64)
                == ExecutionEnvironment.Kind.UNKNOWN, "conflicting evidence is unknown, never translated");
        check(ExecutionEnvironment.classify(arm, null, -1) == ExecutionEnvironment.Kind.UNKNOWN, "no evidence");
        check(ExecutionEnvironment.classify(arm, "mips", -1) == ExecutionEnvironment.Kind.UNKNOWN, "other arch");
        check(ExecutionEnvironment.report(arm, "x86_64", ExecutionEnvironment.EM_X86_64).contains("-Abi x86_64"),
                "translated report recommends the x86-64 package");
        check(!ExecutionEnvironment.report(arm, "aarch64", ExecutionEnvironment.EM_AARCH64).contains("WARNING"),
                "no warning on a physical ARM64 device");

        File elf = new File(scratch, "elf");
        byte[] header = new byte[64];
        header[0] = 0x7f; header[1] = 'E'; header[2] = 'L'; header[3] = 'F'; header[4] = 2; header[5] = 1;
        header[18] = (byte) ExecutionEnvironment.EM_AARCH64;
        Files.write(elf.toPath(), header);
        check(ExecutionEnvironment.elfMachine(elf) == ExecutionEnvironment.EM_AARCH64, "ELF machine read");
        header[5] = 2;
        Files.write(elf.toPath(), header);
        check(ExecutionEnvironment.elfMachine(elf) == -1, "big-endian ELF rejected");
        Files.write(elf.toPath(), new byte[] {0x7f, 'E'});
        check(ExecutionEnvironment.elfMachine(elf) == -1, "truncated file rejected");
        check(ExecutionEnvironment.elfMachine(new File(scratch, "absent")) == -1, "missing file rejected");
    }

    private static void operationDeadlines() {
        String[] synthetic = {NativeOperation.OP_DEVICE, NativeOperation.OP_CPU_INIT, NativeOperation.OP_SELF_TEST,
                NativeOperation.OP_MEMORY_SELF_TEST, NativeOperation.OP_VULKAN};
        for (String op : synthetic) check(NativeOperation.deadlineMs(op) <= 60_000, op + " has a short deadline");
        check(NativeOperation.deadlineMs(NativeOperation.OP_GAME_CHECK) > NativeOperation.deadlineMs(NativeOperation.OP_SELF_TEST),
                "hashing the imported game gets longer than a synthetic test");
        check(NativeOperation.deadlineMs(NativeOperation.OP_GAME_LOAD_CHECK) >= 120_000, "loader check gets a long deadline");
        check(NativeOperation.deadlineMs(NativeOperation.OP_GAME_BOOT) >= 120_000, "game boot gets a long deadline");
        check(NativeOperation.supportsCooperativeCancel(NativeOperation.OP_GAME_BOOT), "game boot supports cooperative cancel");
        check(NativeOperation.deadlineMs("something new") > 0, "unknown operations still get a deadline");
        check(NativeOperation.freshWorkerAfter(NativeOperation.OP_MEMORY_SELF_TEST), "memory self-test retires its worker");
        check(NativeOperation.freshWorkerAfter(NativeOperation.OP_GAME_LOAD_CHECK), "loader check retires its worker");
        check(NativeOperation.freshWorkerAfter(NativeOperation.OP_GAME_BOOT), "game boot retires its worker");
        check(!NativeOperation.freshWorkerAfter(NativeOperation.OP_SELF_TEST), "CPU self-test keeps its worker");
    }

    private static void operationLifecycle() {
        NativeOperation op = new NativeOperation();
        check(!op.busy() && op.status(0).isEmpty(), "idle at start");
        check(op.start(NativeOperation.OP_MEMORY_SELF_TEST, 1_000), "first operation starts");
        check(op.busy() && op.running(), "busy while running");
        check(!op.start(NativeOperation.OP_SELF_TEST, 1_500), "a second operation is refused while one runs");
        check(op.status(6_000).contains("5 s of 60 s"), "status shows elapsed time and deadline: " + op.status(6_000));
        check(!op.expired(60_999), "not expired before the deadline");
        check(op.expired(61_000), "expired at the deadline");
        check(op.end(NativeOperation.Outcome.TIMED_OUT), "timeout ends the operation");
        check(!op.end(NativeOperation.Outcome.COMPLETED), "a late result after a timeout is ignored");
        check(op.outcome() == NativeOperation.Outcome.TIMED_OUT, "the first ending wins");
        check(!op.busy() && !op.expired(999_999), "busy state is reset after the timeout");
        String text = op.describe(70_000, "12:00:01.000 [native] memory self-test: BEGIN guest access");
        check(text.contains("timed out after 60 s") && text.contains("BEGIN guest access"),
                "timeout report names the deadline and the last milestone");

        check(op.start(NativeOperation.OP_DEVICE, 80_000), "another operation runs after a timeout");
        check(op.end(NativeOperation.Outcome.CANCELLED) && !op.busy(), "cancel resets the busy state");
        check(!op.end(NativeOperation.Outcome.WORKER_ENDED), "a disconnect after cancel is ignored");
        check(op.describe(81_000, "").contains("cancelled"), "cancel is reported as cancel");
        check(op.start(NativeOperation.OP_SELF_TEST, 90_000), "another operation runs after a cancel");
        check(op.end(NativeOperation.Outcome.WORKER_ENDED), "worker crash ends the operation");
        check(op.describe(91_000, "").contains("worker process ended"), "a crash is reported as a crash");
        check(op.start(NativeOperation.OP_SELF_TEST, 92_000) && op.end(NativeOperation.Outcome.COMPLETED),
                "another operation completes after a crash");
    }

    private static void operationRecovery() {
        NativeOperation op = new NativeOperation();
        check(op.start(NativeOperation.OP_GAME_LOAD_CHECK, 0) && op.end(NativeOperation.Outcome.CANCELLED), "cancelled");
        op.beginRecovery();
        check(op.busy() && op.recovering() && !op.running(), "busy while the worker is replaced");
        check(!op.start(NativeOperation.OP_DEVICE, 10), "nothing starts while the worker is replaced");
        check(op.status(10).startsWith("Replacing the native worker"), "status names the replacement");
        op.endRecovery();
        check(!op.busy() && op.start(NativeOperation.OP_DEVICE, 20), "operations start again after the replacement");
    }

    private static void milestones() {
        String tail = "12:00:00.000 [native] memory self-test: BEGIN guest code\n"
                + "12:00:00.001 [native] memory self-test: BEGIN guest access: rip 0x1000000000\r\n"
                + "12:00:05.000 [launcher] cancel requested\n";
        check(NativeOperation.lastMilestone(tail).endsWith("BEGIN guest access: rip 0x1000000000"),
                "last milestone is the worker's newest line: " + NativeOperation.lastMilestone(tail));
        check(NativeOperation.lastMilestone("12:00:00.000 [worker 1234] BEGIN Loader check\n").contains("[worker 1234]"),
                "worker lines count as milestones");
        check(NativeOperation.lastMilestone("12:00:00.000 [launcher] only\n").isEmpty(), "launcher lines are not milestones");
        check(NativeOperation.lastMilestone(null).isEmpty() && NativeOperation.lastMilestone("").isEmpty(), "empty tail");
    }
}
