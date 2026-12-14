// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import java.io.File;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.regex.Pattern;

/**
 * The storage the game can be installed on, as the launcher's native side reads it (android/native/game_storage.h
 * ParseVolumes): internal storage, then each mounted removable or secondary volume's app-specific folder. A volume is
 * named by its filesystem UUID, never by its place in the list. Plain Java: LauncherActivity reads the system's
 * StorageVolume and StatFs values and passes them here.
 */
final class StorageVolumes {
    static final String INTERNAL = "internal";
    static final String MEDIA_MOUNTED = "mounted";
    static final String MEDIA_MOUNTED_READ_ONLY = "mounted_ro";

    private static final Pattern UUID = Pattern.compile("[0-9a-f][0-9a-f-]{3,63}");
    private static final Pattern MANAGED_ROOT = Pattern.compile("game-[0-9a-f]{12}");

    private StorageVolumes() {}

    static final class Entry {
        final String id, kind, path, label;
        final boolean removable, writable;
        final long total, free;

        Entry(String id, String kind, boolean removable, boolean writable, long total, long free, String path,
              String label) {
            this.id = id;
            this.kind = kind;
            this.removable = removable;
            this.writable = writable;
            this.total = Math.max(0, total);
            this.free = Math.max(0, Math.min(free, total > 0 ? total : free));
            this.path = path;
            this.label = label;
        }
    }

    static Entry internal(long total, long free, String path) {
        return new Entry(INTERNAL, "internal", false, true, total, free, path, "");
    }

    /**
     * One of getExternalFilesDirs' folders, or null when it is not offered: not mounted, the primary emulated storage
     * (the same partition as internal storage), or without a UUID that would recognize it again.
     */
    static Entry external(String uuid, boolean primary, boolean emulated, boolean removable, String state,
                          boolean canWrite, long total, long free, String path, String description) {
        if (path == null || path.isEmpty() || primary || emulated) return null;
        boolean mounted = MEDIA_MOUNTED.equals(state);
        if (!mounted && !MEDIA_MOUNTED_READ_ONLY.equals(state)) return null;
        String id = idOf(uuid);
        if (id == null) return null;
        return new Entry(id, kindOf(removable, description), removable, mounted && canWrite, total, free, path,
                clean(description));
    }

    /** The UUID in lower case, or null when it is missing or not a filesystem UUID. */
    static String idOf(String uuid) {
        if (uuid == null) return null;
        String id = uuid.trim().toLowerCase(Locale.ROOT);
        return UUID.matcher(id).matches() && !id.equals(INTERNAL) ? id : null;
    }

    /** The system names a USB drive in its description; every other removable volume is an SD card. */
    static String kindOf(boolean removable, String description) {
        if (!removable) return "other";
        String text = description == null ? "" : description.toLowerCase(Locale.ROOT);
        return text.contains("usb") ? "usb" : "sd";
    }

    /** Internal storage first, then each volume once; a later entry with an id or folder already listed is dropped. */
    static List<Entry> unique(List<Entry> entries) {
        List<Entry> kept = new ArrayList<>();
        for (Entry entry : entries) {
            if (entry == null) continue;
            boolean seen = false;
            for (Entry other : kept) seen = seen || other.id.equals(entry.id) || other.path.equals(entry.path);
            if (!seen) kept.add(entry);
        }
        kept.sort((a, b) -> Boolean.compare(!INTERNAL.equals(a.id), !INTERNAL.equals(b.id)));
        return kept;
    }

    static String format(List<Entry> entries) {
        StringBuilder text = new StringBuilder();
        for (Entry e : unique(entries)) {
            text.append("volume\t").append(e.id).append('\t').append(e.kind).append('\t').append(e.removable ? 1 : 0)
                    .append('\t').append(e.writable ? 1 : 0).append('\t').append(e.total).append('\t').append(e.free)
                    .append('\t').append(clean(e.path)).append('\t').append(clean(e.label)).append('\n');
        }
        return text.toString();
    }

    private static String clean(String text) {
        return text == null ? "" : text.replace('\t', ' ').replace('\n', ' ').replace('\r', ' ').trim();
    }

    /** Whether {@code path} lies on the volume mounted at {@code mount}. */
    static boolean within(String path, String mount) {
        if (path == null || mount == null || mount.isEmpty() || path.isEmpty()) return false;
        String base = mount.endsWith("/") ? mount.substring(0, mount.length() - 1) : mount;
        return !base.isEmpty() && (path.equals(base) || path.startsWith(base + "/"));
    }

    /**
     * Whether the launcher may copy a folder into {@code root}: the game folder itself, or a folder named game-<12 hex>
     * directly inside it or inside one of the listed app folders. All paths canonical.
     */
    static boolean managedRoot(File root, File gameDir, List<File> appDirs) {
        if (root == null || gameDir == null) return false;
        if (root.equals(gameDir)) return true;
        File parent = root.getParentFile();
        if (parent == null || !MANAGED_ROOT.matcher(root.getName()).matches()) return false;
        if (parent.equals(gameDir)) return true;
        for (File dir : appDirs) if (parent.equals(dir)) return true;
        return false;
    }
}
