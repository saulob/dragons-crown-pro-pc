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
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;

/**
 * The Vulkan driver selection (Auto, Turnip or the system driver), the Turnip package bundled with the app and the
 * imported ones, in app-private storage. Each ":native" process applies them once, before its first Vulkan use.
 */
final class VulkanDriverStore {
    static final String AUTO = "auto";
    static final String TURNIP = "turnip";
    static final String SYSTEM = "system";
    private static final String DESCRIPTOR = "turnip/turnip-driver.txt";

    private VulkanDriverStore() {}

    private static File root(Context context) {
        return new File(context.getFilesDir(), "vulkan-driver");
    }

    static File packagesDir(Context context) {
        return new File(root(context), "packages");
    }

    private static File bundledDir(Context context) {
        return new File(root(context), "default");
    }

    private static long pageSize() {
        return Os.sysconf(OsConstants._SC_PAGESIZE);
    }

    /** Null when this build bundles no driver (x86-64 or a build without -Gpu). */
    private static DriverPackage.Pin pin(Context context) throws DriverPackage.Rejected {
        try (InputStream in = context.getAssets().open(DESCRIPTOR)) {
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

    private static File selectionFile(Context context) {
        return new File(root(context), "selection");
    }

    /** {request, package id}; Auto and no package when nothing was chosen. */
    static String[] selection(Context context) {
        try {
            String[] lines = new String(Files.readAllBytes(selectionFile(context).toPath()), StandardCharsets.UTF_8).split("\n");
            String request = lines.length > 0 ? lines[0].trim() : AUTO;
            if (!TURNIP.equals(request) && !SYSTEM.equals(request)) request = AUTO;
            return new String[] {request, lines.length > 1 ? lines[1].trim() : ""};
        } catch (IOException e) {
            return new String[] {AUTO, ""};
        }
    }

    static void select(Context context, String request, String packageId) throws IOException {
        File dir = root(context);
        if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("cannot create " + dir);
        File temp = new File(dir, "selection.tmp");
        try (OutputStream out = new FileOutputStream(temp)) {
            out.write((request + "\n" + (packageId == null ? "" : packageId) + "\n").getBytes(StandardCharsets.UTF_8));
        }
        if (!temp.renameTo(selectionFile(context))) throw new IOException("cannot write the driver selection");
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

    /** The selected package when it is installed, otherwise the most recently imported one; null without any. */
    static DriverPackage.Installed active(Context context) {
        List<DriverPackage.Installed> all = installed(context);
        String wanted = selection(context)[1];
        for (DriverPackage.Installed pkg : all) if (pkg.id().equals(wanted)) return pkg;
        return all.isEmpty() ? null : all.get(0);
    }

    static DriverPackage.Installed importPackage(Context context, Uri uri) throws DriverPackage.Rejected {
        try (InputStream in = context.getContentResolver().openInputStream(uri)) {
            if (in == null) throw new DriverPackage.Rejected(DriverPackage.Failure.IO, "the selected file cannot be opened");
            DriverPackage.Installed pkg = DriverPackage.install(in, packagesDir(context), Build.VERSION.SDK_INT, pageSize());
            select(context, selection(context)[0], pkg.id());
            return pkg;
        } catch (IOException e) {
            throw new DriverPackage.Rejected(DriverPackage.Failure.IO, "cannot read the selected file: " + e.getMessage());
        }
    }

    /**
     * Packages with the video core choose the driver automatically: a Turnip or system choice saved by an earlier build
     * is reset to Auto (an imported package stays). Null when nothing changed, else what was reset.
     */
    static String resetManualSelection(Context context) {
        if (!BuildConfig.DCP_ANDROID_GPU) return null;
        String[] selected = selection(context);
        if (AUTO.equals(selected[0])) return null;
        try {
            select(context, AUTO, selected[1]);
            return "the saved " + selected[0] + " selection was reset to Auto";
        } catch (IOException e) {
            return "the saved " + selected[0] + " selection is ignored (not rewritten: " + e.getMessage() + ")";
        }
    }

    /** The request this process applies: always Auto with the video core, the development screen's choice without. */
    static String effectiveRequest(Context context) {
        return BuildConfig.DCP_ANDROID_GPU ? AUTO : selection(context)[0];
    }

    /** For the launcher. */
    static String summary(Context context) {
        String[] selected = selection(context);
        DriverPackage.Installed pkg = active(context);
        String request = TURNIP.equals(selected[0]) ? "Turnip" : SYSTEM.equals(selected[0]) ? "system (vendor) driver"
                : "Auto (bundled Turnip on supported Adreno, otherwise the system driver)";
        String bundled;
        try {
            DriverPackage.Pin pin = pin(context);
            bundled = pin == null ? "none in this build" : "Mesa " + pin.version + " (Android API " + pin.minApi
                    + " or newer, Adreno " + String.join("xx/", pin.generations.split("")) + "xx)";
        } catch (DriverPackage.Rejected e) {
            bundled = e.getMessage();
        }
        return "Vulkan driver: " + request + "\nBundled Turnip: " + bundled + "\nImported package (used by Turnip): "
                + (pkg == null ? "none" : pkg.name + " " + pkg.version + " (" + pkg.library + ", sha256 "
                        + pkg.sha256.substring(0, 16) + ")");
    }

    /** {directory, library, name, error} for NativeBridge.nativeVulkanDriver. */
    private static String[] fields(DriverPackage.Installed pkg, String error) {
        if (pkg == null) return new String[] {"", "", "", error};
        return new String[] {pkg.dir.getAbsolutePath(), pkg.library, pkg.name, error};
    }

    /**
     * In the ":native" process, before any Vulkan use: installs the bundled package when needed and hands the
     * selection to the native side. libadrenotools requires its hooks in the app's native library directory.
     */
    static String apply(Context context) {
        String reset = resetManualSelection(context);
        String request = effectiveRequest(context);
        String[] bundled = fields(null, "");
        String generations = "";
        String[] imported = fields(null, "");
        if (!SYSTEM.equals(request) && new File("/dev/kgsl-3d0").exists()) {
            try {
                DriverPackage.Pin pin = pin(context);
                if (pin != null) {
                    generations = pin.generations;
                    DriverPackage.Installed pkg = DriverPackage.installPinned(
                            () -> context.getAssets().open("turnip/" + pin.packageName), bundledDir(context), pin,
                            Build.VERSION.SDK_INT, pageSize());
                    bundled = fields(pkg, "");
                }
            } catch (DriverPackage.Rejected e) {
                bundled = fields(null, e.getMessage());
            }
        }
        if (TURNIP.equals(request)) {
            DriverPackage.Installed pkg = active(context);
            if (pkg != null) {
                String error = DriverPackage.integrityError(pkg);
                imported = fields(pkg, error == null ? "" : error);
            }
        }
        String result = NativeBridge.nativeVulkanDriver(request, context.getApplicationInfo().nativeLibraryDir, bundled,
                generations, imported);
        return reset == null ? result : result + " (" + reset + ")";
    }
}
