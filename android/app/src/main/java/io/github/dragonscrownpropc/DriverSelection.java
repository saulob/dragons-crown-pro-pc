// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Collection;

/**
 * The player's GPU driver choice, the "selection" file: the request on the first line and, for an imported driver,
 * its package id on the second (the format of 2.0.0), or for a bundled driver chosen by hand ("extra") its descriptor
 * id. Plain Java, testable on a desktop JDK.
 */
final class DriverSelection {
    static final String AUTO = "auto";
    static final String SYSTEM = "system";
    static final String TURNIP = "turnip";
    static final String TURNIP_LEGACY = "turnip-legacy";
    static final String CUSTOM = "custom";
    static final String EXTRA = "extra";
    static final String FILE = "selection";

    final String request;
    final String packageId;

    DriverSelection(String request, String packageId) {
        this.request = request;
        this.packageId = packageId == null ? "" : packageId;
    }

    static boolean known(String request) {
        return AUTO.equals(request) || SYSTEM.equals(request) || TURNIP.equals(request) || TURNIP_LEGACY.equals(request)
                || CUSTOM.equals(request) || EXTRA.equals(request);
    }

    /** The requests that name a driver by id. */
    static boolean named(String request) {
        return CUSTOM.equals(request) || EXTRA.equals(request);
    }

    /**
     * Reads the file. 2.0.0 wrote "turnip" with the most recent import, which then meant that package when it was
     * installed: it becomes the imported driver, otherwise the bundled Turnip. A custom choice whose package is gone
     * and anything unknown are Auto.
     */
    static DriverSelection parse(String text, Collection<String> installedIds) {
        String[] lines = text == null ? new String[0] : text.split("\n");
        String request = lines.length > 0 ? lines[0].trim() : AUTO;
        String id = lines.length > 1 ? lines[1].trim() : "";
        if ("vendor".equals(request)) request = SYSTEM;
        if (!known(request)) return new DriverSelection(AUTO, id);
        boolean installed = !id.isEmpty() && installedIds.contains(id);
        if (TURNIP.equals(request) && installed && !text.contains("\nv2\n")) return new DriverSelection(CUSTOM, id);
        if (CUSTOM.equals(request) && !installed) return new DriverSelection(AUTO, "");
        if (EXTRA.equals(request) && id.isEmpty()) return new DriverSelection(AUTO, "");
        return new DriverSelection(request, named(request) ? id : "");
    }

    /** The third line marks the 2.1.0 format, so a bundled Turnip choice is not read as 2.0.0's imported one. */
    String format() {
        return request + "\n" + packageId + "\nv2\n";
    }

    static DriverSelection read(File root, Collection<String> installedIds) {
        try {
            return parse(new String(Files.readAllBytes(new File(root, FILE).toPath()), StandardCharsets.UTF_8), installedIds);
        } catch (IOException e) {
            return new DriverSelection(AUTO, "");
        }
    }

    void write(File root) throws IOException {
        if (!root.isDirectory() && !root.mkdirs()) throw new IOException("cannot create " + root);
        File temp = new File(root, FILE + ".tmp");
        try (OutputStream out = new FileOutputStream(temp)) {
            out.write(format().getBytes(StandardCharsets.UTF_8));
        }
        DriverHealth.replaceWith(temp, new File(root, FILE));
    }

    @Override
    public boolean equals(Object other) {
        return other instanceof DriverSelection && ((DriverSelection) other).request.equals(request)
                && ((DriverSelection) other).packageId.equals(packageId);
    }

    @Override
    public int hashCode() {
        return request.hashCode() * 31 + packageId.hashCode();
    }
}
