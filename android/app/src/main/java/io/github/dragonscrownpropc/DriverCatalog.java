// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import java.io.File;
import java.util.List;
import java.util.Map;

/**
 * What the launcher's GPU Driver section lists (launcher/android_driver_catalog.h): the selection, the bundled drivers,
 * every imported package and the recovery record, one tab-separated line each. The launcher decides compatibility with
 * the native policy; this only lists. Plain Java, testable on a desktop JDK.
 */
final class DriverCatalog {

    /**
     * A bundled driver of this build (from its descriptor) and whether it is extracted and intact. {@code kind} is the
     * descriptor's role: "bundled" and "legacy" serve Automatic, "extra" ones only a choice by hand; a driver is
     * extracted when a start needs it, so one not yet extracted with no error is still available. One with an error is
     * not.
     */
    static final class Bundled {
        final String kind;
        final DriverPackage.Pin pin;
        final DriverPackage.Installed installed;
        final String error;

        Bundled(String kind, DriverPackage.Pin pin, DriverPackage.Installed installed, String error) {
            this.kind = kind;
            this.pin = pin;
            this.installed = installed;
            this.error = error == null ? "" : error;
        }
    }

    private DriverCatalog() {}

    /** Null when the device can run a bundled driver, else why not. */
    static String bundledError(DriverPackage.Pin pin, DriverPackage.Device device) {
        String gpu = DriverPackage.gpuError(pin.family, device);
        return gpu != null ? gpu : pin.deviceError(device.apiLevel, device.pageSize);
    }

    /**
     * A bundled driver in {@code dir}, extracted from {@code asset} only when {@code needed} and the device can run it;
     * an intact extracted copy is reused, and one of another version replaced. {@code carried} names the files the APK
     * holds for it.
     */
    static Bundled bundled(DriverPackage.Pin pin, DriverPackage.Device device, File dir, List<String> carried,
                           DriverPackage.Source asset, boolean needed) {
        String unsupported = bundledError(pin, device);
        // The native policy words the missing Android API itself.
        if (unsupported != null) return new Bundled(pin.role, pin, null, pin.minApi > device.apiLevel ? "" : unsupported);
        if (!carried.contains(pin.packageName)) {
            return new Bundled(pin.role, pin, null, "this build does not carry " + pin.packageName);
        }
        // A copy of an earlier start keeps its id, which its recovery record is keyed on.
        if (!needed) return new Bundled(pin.role, pin, DriverPackage.installedPin(dir, pin), "");
        try {
            return new Bundled(pin.role, pin, DriverPackage.installPinned(asset, dir, pin, device.apiLevel, device.pageSize), "");
        } catch (DriverPackage.Rejected e) {
            return new Bundled(pin.role, pin, null, e.getMessage());
        }
    }

    static String format(DriverSelection selection, String soc, String[] gpu, List<Bundled> bundled,
                         List<DriverPackage.Installed> packages, Map<String, String> integrity, DriverHealth.Record health,
                         DriverRecommendation.Rule recommended) {
        StringBuilder out = new StringBuilder();
        line(out, "selected", selection.request, selection.packageId);
        if (!selection.memory.isEmpty()) line(out, "memory", selection.memory);
        line(out, "soc", soc);
        if (gpu != null && gpu.length == 3 && !gpu[2].isEmpty()) line(out, "gpu", gpu[0], gpu[1], gpu[2]);
        for (Bundled b : bundled) {
            if (b.pin == null) continue;
            String id = b.installed != null ? b.installed.id() : "";
            String sha = b.installed != null ? b.installed.packageSha() : b.pin.sha256;
            line(out, b.kind, b.installed != null ? "1" : "0", id, b.pin.name + " " + b.pin.version, b.pin.version,
                    Integer.toString(b.pin.minApi), b.pin.generations, sha, b.error, b.pin.id, b.pin.family.key,
                    b.pin.experimental ? "1" : "0", b.pin.gpus, b.pin.models, Long.toString(b.pin.pageSize));
            DriverPackage.Pin p = b.pin;
            if (!(p.memoryModes + p.sysmemGpus + p.experimentalGpus + p.suggestGpus + p.author).isEmpty()) {
                line(out, "traits", p.id, p.memoryModes, p.sysmemGpus, p.experimentalGpus, p.suggestGpus, p.author);
            }
        }
        for (DriverPackage.Installed p : packages) {
            String error = integrity.get(p.id());
            line(out, "package", p.id(), p.name, p.version, p.get("vendor"), p.family().key, Integer.toString(p.minApi()),
                    p.packageSha(), p.library, p.get("description"), error == null ? "" : error, p.get("author"));
        }
        if (!health.lastPresented.isEmpty()) line(out, "last_presented", health.lastPresented, health.lastPresentedName);
        for (DriverHealth.Failure failure : health.failures) line(out, "failed", failure.key, failure.reason);
        for (Map.Entry<String, String[]> seen : health.seen.entrySet()) {
            line(out, "seen", seen.getKey(), seen.getValue()[0], seen.getValue()[1]);
        }
        for (Map.Entry<String, String> rated : health.ratings.entrySet()) line(out, "rated", rated.getKey(), rated.getValue());
        if (recommended != null) line(out, "recommended", recommended.pinId, recommended.evidence);
        return out.toString();
    }

    /** The catalog that answers an import also names the new package, so the launcher can offer to select it. */
    static String withImport(String catalog, String importedId) {
        if (importedId == null) return catalog;
        StringBuilder out = new StringBuilder(catalog);
        line(out, "imported", importedId);
        return out.toString();
    }

    private static void line(StringBuilder out, String... fields) {
        for (int i = 0; i < fields.length; i++) {
            if (i > 0) out.append('\t');
            out.append(DriverHealth.clean(fields[i]));
        }
        out.append('\n');
    }
}
