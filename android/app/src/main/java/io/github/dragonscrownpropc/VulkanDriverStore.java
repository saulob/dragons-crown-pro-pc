// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import android.content.Context;
import android.net.Uri;
import android.os.Build;
import android.system.Os;
import android.system.OsConstants;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * The player's Vulkan driver choice, the drivers bundled with the app and the imported ones, in app-private storage
 * (kept across app updates). Each process applies them once, before its first Vulkan use; the launcher process applies
 * them again after every change to show what the next start loads. Only the launcher process writes here, except the
 * start record of DriverHealth.
 */
final class VulkanDriverStore {
    static final String AUTO = DriverSelection.AUTO;
    static final String TURNIP = DriverSelection.TURNIP;
    static final String SYSTEM = DriverSelection.SYSTEM;
    static final String EXTRA = DriverSelection.EXTRA;
    private static final String DRIVERS = "drivers";
    private static final String[] SYSTEM_LIBRARY_DIRS = {"/system/lib64", "/system_ext/lib64", "/vendor/lib64",
            "/odm/lib64", "/apex/com.android.runtime/lib64/bionic", "/apex/com.android.vndk.v" + Build.VERSION.SDK_INT + "/lib64"};

    private VulkanDriverStore() {}

    static File root(Context context) {
        return new File(context.getFilesDir(), "vulkan-driver");
    }

    static File packagesDir(Context context) {
        return new File(root(context), "packages");
    }

    private static File bundledDir(Context context) {
        return new File(root(context), "default");
    }

    private static File legacyDir(Context context) {
        return new File(root(context), "legacy");
    }

    /** Each driver chosen by hand in a directory of its own, so no two drivers ever share a library path. */
    private static File extraDir(Context context, String id) {
        return new File(new File(root(context), "bundled"), id);
    }

    private static File dirOf(Context context, DriverPackage.Pin pin) {
        switch (pin.role) {
            case "bundled": return bundledDir(context);
            case "legacy": return legacyDir(context);
            default: return extraDir(context, pin.id);
        }
    }

    private static long pageSize() {
        return Os.sysconf(OsConstants._SC_PAGESIZE);
    }

    /** The drivers this build bundles, from assets/drivers/&lt;id&gt;/driver.txt; none on x86-64 or without -Gpu. */
    static List<DriverPackage.Pin> pins(Context context) {
        List<DriverPackage.Pin> out = new ArrayList<>();
        String[] ids;
        try {
            ids = context.getAssets().list(DRIVERS);
        } catch (IOException e) {
            return out;
        }
        if (ids == null) return out;
        java.util.Arrays.sort(ids);
        for (String id : ids) {
            try {
                DriverPackage.Pin pin = pin(context, DRIVERS + "/" + id + "/driver.txt");
                if (pin != null && pin.id.equals(id)) out.add(pin);
            } catch (DriverPackage.Rejected ignored) {
                // tools/build-android.ps1 verified every descriptor; a damaged APK lists the rest.
            }
        }
        return out;
    }

    private static DriverPackage.Pin pinOf(List<DriverPackage.Pin> pins, String role, String id) {
        for (DriverPackage.Pin pin : pins) {
            if (pin.role.equals(role) && (id == null || pin.id.equals(id))) return pin;
        }
        return null;
    }

    /** Null when this build bundles no such driver. */
    private static DriverPackage.Pin pin(Context context, String descriptor) throws DriverPackage.Rejected {
        try (InputStream in = context.getAssets().open(descriptor)) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buffer = new byte[4096];
            int n;
            while ((n = in.read(buffer)) > 0) out.write(buffer, 0, n);
            return DriverPackage.Pin.parse(new String(out.toByteArray(), StandardCharsets.UTF_8));
        } catch (FileNotFoundException e) {
            return null;
        } catch (IOException e) {
            throw new DriverPackage.Rejected(DriverPackage.Failure.IO, "cannot read the driver descriptor: " + e.getMessage());
        }
    }

    static List<DriverPackage.Installed> installed(Context context) {
        List<DriverPackage.Installed> out = new ArrayList<>();
        File[] dirs = packagesDir(context).listFiles();
        if (dirs == null) return out;
        for (File dir : dirs) {
            if (!dir.isDirectory() || dir.getName().startsWith(".")) continue;
            DriverPackage.Installed pkg = DriverPackage.read(dir);
            if (pkg != null) out.add(pkg);
        }
        out.sort((a, b) -> Long.compare(b.dir.lastModified(), a.dir.lastModified()));
        return out;
    }

    private static List<String> ids(List<DriverPackage.Installed> packages) {
        List<String> ids = new ArrayList<>();
        for (DriverPackage.Installed pkg : packages) ids.add(pkg.id());
        return ids;
    }

    static DriverSelection selection(Context context) {
        return selection(context, installed(context), pins(context));
    }

    /** A hand-picked bundled driver that this build no longer carries is Automatic again. */
    private static DriverSelection selection(Context context, List<DriverPackage.Installed> packages, List<DriverPackage.Pin> pins) {
        DriverSelection selected = DriverSelection.read(root(context), ids(packages));
        if (EXTRA.equals(selected.request) && pinOf(pins, "extra", selected.packageId) == null) {
            return new DriverSelection(AUTO, "");
        }
        return selected;
    }

    private static DriverPackage.Installed find(List<DriverPackage.Installed> packages, String id) {
        for (DriverPackage.Installed pkg : packages) if (pkg.id().equals(id)) return pkg;
        return null;
    }

    /** The request this process applies, for the session statistics. */
    static String effectiveRequest(Context context) {
        return selection(context).request;
    }

    static DriverPackage.Device device() {
        boolean kgsl = new File("/dev/kgsl-3d0").exists();
        boolean mali = new File("/dev/mali0").exists() || new File("/dev/dri/renderD128").exists();
        return new DriverPackage.Device(Build.VERSION.SDK_INT, pageSize(), true, kgsl, mali, VulkanDriverStore::systemLibrary);
    }

    private static boolean systemLibrary(String name) {
        if (!DriverPackage.safeLibraryName(name)) return false;
        for (String dir : SYSTEM_LIBRARY_DIRS) if (new File(dir, name).isFile()) return true;
        return false;
    }

    /** Installs a package the player picked. It is not selected: an import never replaces a working driver. */
    static DriverPackage.Installed importPackage(Context context, Uri uri) throws DriverPackage.Rejected {
        try (InputStream in = context.getContentResolver().openInputStream(uri)) {
            if (in == null) throw new DriverPackage.Rejected(DriverPackage.Failure.IO, "the selected file cannot be opened");
            return DriverPackage.install(in, packagesDir(context), device());
        } catch (IOException e) {
            throw new DriverPackage.Rejected(DriverPackage.Failure.IO, "cannot read the selected file: " + e.getMessage());
        }
    }

    /** Removes an imported package; when it was selected, the choice returns to Auto. Bundled drivers are not here. */
    static String remove(Context context, String id) throws IOException {
        List<DriverPackage.Installed> packages = installed(context);
        DriverPackage.Installed pkg = find(packages, id);
        if (pkg == null) throw new IOException("no imported driver " + id);
        DriverSelection selected = selection(context);
        boolean wasSelected = DriverSelection.CUSTOM.equals(selected.request) && selected.packageId.equals(id);
        if (wasSelected) new DriverSelection(AUTO, "").write(root(context));
        DriverPackage.removeTree(pkg.dir, packagesDir(context));
        DriverHealth.forget(root(context), "custom:" + id);
        return "Removed " + pkg.name + (wasSelected ? "; the driver choice is Automatic again." : ".");
    }

    static void select(Context context, String request, String id) throws IOException {
        if (!DriverSelection.known(request)) throw new IOException("unknown driver choice " + request);
        if (DriverSelection.CUSTOM.equals(request) && find(installed(context), id) == null) {
            throw new IOException("no imported driver " + id);
        }
        if (EXTRA.equals(request) && pinOf(pins(context), "extra", id) == null) {
            throw new IOException("this build bundles no driver " + id);
        }
        DriverSelection next = new DriverSelection(request, DriverSelection.named(request) ? id : "");
        DriverSelection current = selection(context);
        // Choosing the same driver again keeps its memory mode; another driver starts at Automatic.
        boolean same = current.request.equals(next.request) && current.packageId.equals(next.packageId);
        (same ? current : next).write(root(context));
    }

    /** "auto", "gmem" or "sysmem" for the selected bundled driver, which must declare that mode. */
    static void selectMemory(Context context, String mode) throws IOException {
        DriverSelection current = selection(context);
        String memory = "auto".equals(mode) ? "" : mode;
        if (!memory.isEmpty()) {
            List<DriverPackage.Pin> pins = pins(context);
            DriverPackage.Pin pin = DriverSelection.EXTRA.equals(current.request) ? pinOf(pins, "extra", current.packageId)
                    : DriverSelection.TURNIP.equals(current.request) ? pinOf(pins, "bundled", null)
                    : DriverSelection.TURNIP_LEGACY.equals(current.request) ? pinOf(pins, "legacy", null) : null;
            if (pin == null || !DriverSelection.takesMemory(current.request)
                    || !Arrays.asList(pin.memoryModes.split(" ")).contains(memory)) {
                throw new IOException("the selected driver has no GPU memory mode " + mode);
            }
        }
        new DriverSelection(current.request, current.packageId, memory).write(root(context));
    }

    /**
     * A command of the launcher's GPU Driver section: "select REQUEST [ID]", "remove ID", "retry KEY",
     * "rate KEY good|bad|clear", "memory auto|gmem|sysmem", "diagnose" or "refresh".
     * Returns what to tell the player; the caller applies the change and sends the catalog.
     */
    static String command(Context context, String command) throws IOException {
        String[] words = command.trim().split(" ", 3);
        switch (words[0]) {
            case "select":
                if (words.length < 2) throw new IOException("no driver named");
                select(context, words[1], words.length > 2 ? words[2] : "");
                return "The driver choice applies at the next game start.";
            case "memory":
                if (words.length < 2) throw new IOException("no GPU memory mode named");
                selectMemory(context, words[1]);
                return "The GPU memory mode applies at the next game start.";
            case "remove":
                if (words.length < 2) throw new IOException("no driver named");
                return remove(context, words[1]);
            case "retry":
                if (words.length < 2) throw new IOException("no driver named");
                DriverHealth.retry(root(context), words[1]);
                return "The driver will be tried again at the next game start.";
            case "rate":
                if (words.length < 3) throw new IOException("no driver or rating named");
                DriverHealth.rate(root(context), words[1], words[2]);
                return "clear".equals(words[2]) ? "The picture rating was removed."
                        : DriverHealth.GOOD.equals(words[2]) ? "Marked as showing a correct picture."
                        : "Marked as showing a picture problem.";
            case "diagnose":
                requestDiagnostics(root(context));
                return "Graphics diagnostics will be captured at the next game start.";
            case "refresh":
                return "";
            default:
                throw new IOException("unknown driver command " + words[0]);
        }
    }

    /** One game start samples the screen; the game process removes the request (vulkan_driver.cpp). */
    static void requestDiagnostics(File root) throws IOException {
        if (!root.isDirectory() && !root.mkdirs()) throw new IOException("cannot create " + root);
        File request = new File(root, "diagnose");
        if (!request.createNewFile() && !request.isFile()) throw new IOException("cannot create " + request);
    }

    /** For the development screen. */
    static String summary(Context context) {
        List<DriverPackage.Pin> pins = pins(context);
        DriverSelection selected = selection(context, installed(context), pins);
        DriverPackage.Installed pkg = find(installed(context), selected.packageId);
        DriverPackage.Pin extra = pinOf(pins, "extra", selected.packageId);
        String request;
        switch (selected.request) {
            case DriverSelection.SYSTEM: request = "system driver"; break;
            case DriverSelection.TURNIP: request = "bundled Turnip"; break;
            case DriverSelection.TURNIP_LEGACY: request = "bundled Turnip Legacy"; break;
            case DriverSelection.CUSTOM: request = pkg == null ? "imported driver (missing)" : pkg.name + " " + pkg.version; break;
            case DriverSelection.EXTRA: request = extra == null ? "bundled driver (missing)" : "bundled " + extra.name + " " + extra.version; break;
            default: request = "Auto (the bundled driver recommended for this device, bundled Turnip on supported Adreno, otherwise the system driver)";
        }
        StringBuilder bundled = new StringBuilder();
        for (DriverPackage.Pin pin : pins) {
            bundled.append("\n  ").append(pin.name).append(' ').append(pin.version).append(pin.experimental ? " (experimental)" : "")
                    .append(": Android API ").append(pin.minApi).append(" or newer, ").append(pin.gpus);
        }
        if (pins.isEmpty()) bundled.append(" none in this build");
        StringBuilder failed = new StringBuilder();
        for (DriverHealth.Failure failure : DriverHealth.record(root(context)).failures) {
            failed.append("\nFailed at an earlier start: ").append(failure.reason);
        }
        if (!selected.memory.isEmpty()) request += " (GPU memory mode " + selected.memory + ")";
        return "Vulkan driver: " + request + "\nBundled drivers:" + bundled + "\nImported drivers: "
                + installed(context).size() + failed;
    }

    /**
     * {directory, library, name, error, id, family, generations, minimum API, version, library SHA-256, page size, models,
     * memory modes, SYSMEM GPUs, experimental GPUs, automatic GPUs} for NativeBridge.nativeVulkanDriver.
     */
    static String[] fields(DriverPackage.Installed pkg, String error, DriverPackage.Pin pin) {
        String generations = pin == null ? "" : pin.generations;
        String pageSize = pin == null ? "0" : Long.toString(pin.pageSize);
        String models = pin == null ? "" : pin.models;
        String memoryModes = pin == null ? "" : pin.memoryModes;
        String sysmemGpus = pin == null ? "" : pin.sysmemGpus;
        String experimentalGpus = pin == null ? "" : pin.experimentalGpus;
        String autoGpus = pin == null ? "" : pin.autoGpus;
        if (pkg == null) {
            return new String[] {"", "", pin == null ? "" : pin.name + " " + pin.version, error, "",
                    pin == null ? "" : pin.family.key, generations, pin == null ? "0" : Integer.toString(pin.minApi),
                    pin == null ? "" : pin.version, pin == null ? "" : pin.librarySha256, pageSize, models, memoryModes,
                    sysmemGpus, experimentalGpus, autoGpus};
        }
        String name = pin == null ? pkg.name : pin.name + " " + pin.version;
        return new String[] {pkg.dir.getAbsolutePath(), pkg.library, name, error, pkg.id(), pkg.family().key,
                generations, Integer.toString(pin != null ? pin.minApi : pkg.minApi()), pin != null ? pin.version : pkg.version,
                pkg.sha256, pageSize, models, memoryModes, sysmemGpus, experimentalGpus, autoGpus};
    }

    /** The GPU's Vulkan identity the game process kept at its last start (vulkan_driver.cpp); empty before one. */
    static String[] gpuIdentity(File root) {
        String vendor = "", device = "", name = "";
        File file = new File(root, "gpu-identity");
        if (file.length() > 0 && file.length() < 4096) {
            try {
                for (String line : new String(java.nio.file.Files.readAllBytes(file.toPath()),
                        java.nio.charset.StandardCharsets.UTF_8).split("\n")) {
                    int eq = line.indexOf('=');
                    if (eq < 0) continue;
                    String key = line.substring(0, eq), value = line.substring(eq + 1).trim();
                    if (key.equals("vendor_id")) vendor = value;
                    else if (key.equals("device_id")) device = value;
                    else if (key.equals("name")) name = value;
                }
            } catch (IOException ignored) {
                // An unreadable record is the same as none: the GPU model stays unknown.
            }
        }
        return new String[] {vendor, device, name};
    }

    private static DriverCatalog.Bundled bundled(Context context, DriverPackage.Pin pin, DriverPackage.Device device,
                                                 boolean needed) {
        if (pin == null) return new DriverCatalog.Bundled("", null, null, "");
        String assets = DRIVERS + "/" + pin.id;
        String[] carried;
        try {
            carried = context.getAssets().list(assets);
        } catch (IOException e) {
            carried = null;
        }
        return DriverCatalog.bundled(pin, device, dirOf(context, pin),
                carried == null ? Collections.emptyList() : Arrays.asList(carried),
                () -> context.getAssets().open(assets + "/" + pin.packageName), needed);
    }

    /** Applies the current choice in this process; what the native policy chose, for the log. */
    static String apply(Context context) {
        return applied(context).result;
    }

    static final class Applied {
        final String result;
        final String catalog;

        Applied(String result, String catalog) {
            this.result = result;
            this.catalog = catalog;
        }
    }

    /**
     * Before any Vulkan use: installs the bundled packages this device can run, hands the choice and the recovery
     * record to the native policy, and lists everything for the launcher. libadrenotools requires its hooks in the
     * app's native library directory.
     */
    static Applied applied(Context context) {
        File root = root(context);
        List<DriverPackage.Installed> packages = installed(context);
        List<DriverPackage.Pin> pins = pins(context);
        DriverSelection selected = selection(context, packages, pins);
        DriverPackage.Device device = device();
        String blocked = DriverHealth.blocked(root);
        DriverHealth.Record health = DriverHealth.record(root);
        DriverRecommendation.Rule recommended = AUTO.equals(selected.request) ? DriverRecommendation.find(
                new DriverRecommendation.Device(Build.MANUFACTURER, Build.MODEL, socModel(), Build.VERSION.SDK_INT,
                        gpuIdentity(root), NativeBridge.nativeAdrenoModel(root.getAbsolutePath())), pins) : null;
        String recommendation = "";
        DriverRecommendation.Rule offered = null;
        DriverCatalog.Bundled turnip = bundled(context, pinOf(pins, "bundled", null), device, true);
        boolean turnipUsable = turnip.installed != null && !blockedKey(blocked, "bundled:" + turnip.installed.id());
        DriverCatalog.Bundled legacy = bundled(context, pinOf(pins, "legacy", null), device,
                DriverSelection.TURNIP_LEGACY.equals(selected.request) || !turnipUsable);
        List<DriverCatalog.Bundled> bundled = new ArrayList<>();
        bundled.add(turnip);
        bundled.add(legacy);
        String[] extra = fields(null, "", null);
        for (DriverPackage.Pin pin : pins) {
            if (!pin.role.equals("extra")) continue;
            boolean chosen = EXTRA.equals(selected.request) && pin.id.equals(selected.packageId);
            boolean preferred = recommended != null && pin.id.equals(recommended.pinId);
            DriverCatalog.Bundled entry = bundled(context, pin, device, chosen || preferred);
            bundled.add(entry);
            if (chosen) extra = fields(entry.installed, entry.error, pin);
            boolean ratedBad = entry.installed != null
                    && DriverHealth.BAD.equals(health.rating("extra:" + entry.installed.id()));
            if (preferred && !ratedBad) {
                extra = fields(entry.installed, entry.error, pin);
                recommendation = recommended.evidence;
                if (entry.installed == null || !blockedKey(blocked, "extra:" + entry.installed.id())) offered = recommended;
            }
        }
        String[] custom = fields(null, "", null);
        Map<String, String> integrity = new HashMap<>();
        for (DriverPackage.Installed pkg : packages) {
            String error = DriverPackage.integrityError(pkg);
            if (error != null) integrity.put(pkg.id(), error);
            if (DriverSelection.CUSTOM.equals(selected.request) && pkg.id().equals(selected.packageId)) {
                custom = fields(pkg, error == null ? "" : error, null);
            }
        }
        String result = NativeBridge.nativeVulkanDriver(selected.request, context.getApplicationInfo().nativeLibraryDir,
                root.getAbsolutePath(), blocked, fields(turnip.installed, turnip.error, turnip.pin),
                fields(legacy.installed, legacy.error, legacy.pin), custom, extra, recommendation, selected.memory);
        String catalog = DriverCatalog.format(selected, socName(), gpuIdentity(root), bundled, packages, integrity,
                health, offered);
        return new Applied(result, catalog);
    }

    private static boolean blockedKey(String blocked, String key) {
        for (String line : blocked.split("\n")) if (line.trim().equals(key)) return true;
        return false;
    }

    private static String socModel() {
        return Build.VERSION.SDK_INT >= 31 ? Build.SOC_MODEL : Build.HARDWARE;
    }

    static String socName() {
        if (Build.VERSION.SDK_INT >= 31) {
            String soc = (Build.SOC_MANUFACTURER + " " + Build.SOC_MODEL).trim();
            if (!soc.isEmpty() && !soc.contains("unknown")) return soc;
        }
        return Build.HARDWARE;
    }
}
