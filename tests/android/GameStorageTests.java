// SPDX-License-Identifier: GPL-2.0-or-later
// Headless tests of the Game Storage volume listing (StorageVolumes): which of the system's volumes are offered, how
// they are named, the text the native launcher parses, and the folders a folder copy may write to. Run by
// AndroidDiagnosticsTests.
package io.github.dragonscrownpropc;

import java.io.File;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;

final class GameStorageTests {
    private GameStorageTests() {}

    private static void check(boolean ok, String what) {
        AndroidDiagnosticsTests.check(ok, "game storage: " + what);
    }

    static void run() {
        offered();
        identity();
        listing();
        roots();
    }

    private static void offered() {
        String app = "/storage/ABCD-1234/Android/data/io.github.dragonscrownpropc/files";
        StorageVolumes.Entry sd = StorageVolumes.external("ABCD-1234", false, false, true, StorageVolumes.MEDIA_MOUNTED,
                true, 64L << 30, 10L << 30, app, "SanDisk SD card");
        check(sd != null && sd.id.equals("abcd-1234") && sd.kind.equals("sd") && sd.removable && sd.writable,
                "a mounted SD card is offered by its UUID");
        check(StorageVolumes.external(null, true, true, false, StorageVolumes.MEDIA_MOUNTED, true, 1, 1,
                "/storage/emulated/0/Android/data/x/files", "Internal shared storage") == null,
                "the primary emulated storage, the same partition as internal storage, is not a second location");
        check(StorageVolumes.external("ABCD-1234", false, true, false, StorageVolumes.MEDIA_MOUNTED, true, 1, 1, app,
                "") == null, "an emulated volume is not offered");
        check(StorageVolumes.external("ABCD-1234", false, false, true, "unmounted", true, 1, 1, app, "") == null,
                "an unmounted card is not offered");
        check(StorageVolumes.external("ABCD-1234", false, false, true, "removed", true, 1, 1, app, "") == null,
                "a removed card is not offered");
        check(StorageVolumes.external(null, false, false, true, StorageVolumes.MEDIA_MOUNTED, true, 1, 1, app, "") == null,
                "a volume without a UUID cannot be recognized again and is not offered");
        check(StorageVolumes.external("ABCD-1234", false, false, true, StorageVolumes.MEDIA_MOUNTED, true, 1, 1, "", "")
                == null, "a volume without an app folder is not offered");
        StorageVolumes.Entry readOnly = StorageVolumes.external("ABCD-1234", false, false, true,
                StorageVolumes.MEDIA_MOUNTED_READ_ONLY, true, 1, 1, app, "");
        check(readOnly != null && !readOnly.writable, "a read-only card is listed as read-only");
        StorageVolumes.Entry locked = StorageVolumes.external("ABCD-1234", false, false, true,
                StorageVolumes.MEDIA_MOUNTED, false, 1, 1, app, "");
        check(locked != null && !locked.writable, "an app folder that cannot be written is read-only");
        StorageVolumes.Entry usb = StorageVolumes.external("0123-4567", false, false, true, StorageVolumes.MEDIA_MOUNTED,
                true, 1, 1, "/storage/0123-4567/Android/data/x/files", "Kingston USB drive");
        check(usb != null && usb.kind.equals("usb"), "a USB drive is named as one");
        StorageVolumes.Entry adopted = StorageVolumes.external("0123-4567", false, false, false,
                StorageVolumes.MEDIA_MOUNTED, true, 1, 1, "/mnt/expand/x/files", "Phone storage");
        check(adopted != null && adopted.kind.equals("other") && !adopted.removable, "a fixed secondary volume is other");
        StorageVolumes.Entry full = StorageVolumes.external("ABCD-1234", false, false, true, StorageVolumes.MEDIA_MOUNTED,
                true, 100, 500, app, "");
        check(full != null && full.free == 100, "free space never exceeds the total");
    }

    private static void identity() {
        check("abcd-1234".equals(StorageVolumes.idOf(" ABCD-1234 ")), "a FAT/exFAT UUID is kept in lower case");
        check("5c1e8f3a-2b4d-4e6f-8a9b-0c1d2e3f4a5b".equals(StorageVolumes.idOf("5C1E8F3A-2B4D-4E6F-8A9B-0C1D2E3F4A5B")),
                "an ext4 UUID is kept");
        check(StorageVolumes.idOf("internal") == null, "a volume cannot take internal storage's name");
        check(StorageVolumes.idOf("../x") == null && StorageVolumes.idOf("ab\tcd") == null
                && StorageVolumes.idOf("") == null, "an id that is no UUID is refused");
    }

    private static void listing() {
        StorageVolumes.Entry internal = StorageVolumes.internal(128L << 30, 40L << 30, "/data/user/0/app/files");
        StorageVolumes.Entry sd = StorageVolumes.external("ABCD-1234", false, false, true, StorageVolumes.MEDIA_MOUNTED,
                true, 64L << 30, 10L << 30, "/storage/ABCD-1234/Android/data/app/files", "SD\tcard\nname");
        StorageVolumes.Entry twice = StorageVolumes.external("abcd-1234", false, false, true,
                StorageVolumes.MEDIA_MOUNTED, true, 1, 1, "/storage/elsewhere", "");
        List<StorageVolumes.Entry> entries = new ArrayList<>(Arrays.asList(sd, null, internal, twice));
        List<StorageVolumes.Entry> unique = StorageVolumes.unique(entries);
        check(unique.size() == 2 && unique.get(0) == internal && unique.get(1) == sd,
                "internal storage comes first and each volume is listed once");
        String text = StorageVolumes.format(entries);
        String[] lines = text.split("\n");
        check(lines.length == 2, "one line per volume");
        check(lines[0].equals("volume\tinternal\tinternal\t0\t1\t" + (128L << 30) + "\t" + (40L << 30)
                + "\t/data/user/0/app/files\t"), "internal storage's line");
        String[] fields = lines[1].split("\t", -1);
        check(fields.length == 9 && fields[1].equals("abcd-1234") && fields[2].equals("sd") && fields[3].equals("1")
                && fields[4].equals("1") && fields[8].equals("SD card name"),
                "the card's line, its description without tabs or line breaks");
        check(StorageVolumes.format(Collections.emptyList()).isEmpty(), "no volumes, no lines");
    }

    private static void roots() {
        File game = new File("/data/user/0/app/files/game");
        File sdApp = new File("/storage/ABCD-1234/Android/data/app/files");
        List<File> appDirs = Collections.singletonList(sdApp);
        check(StorageVolumes.managedRoot(game, game, appDirs), "the game folder itself");
        check(StorageVolumes.managedRoot(new File(game, "game-0123456789ab"), game, appDirs), "a moved internal root");
        check(StorageVolumes.managedRoot(new File(sdApp, "game-0123456789ab"), game, appDirs), "a root on the card");
        check(!StorageVolumes.managedRoot(new File(sdApp, "game-notahexname"), game, appDirs), "a name that is no root");
        check(!StorageVolumes.managedRoot(new File(sdApp, "user"), game, appDirs), "another folder of the app");
        check(!StorageVolumes.managedRoot(sdApp, game, appDirs), "the app folder itself");
        check(!StorageVolumes.managedRoot(new File("/storage/ABCD-1234/DCIM/game-0123456789ab"), game, appDirs),
                "a folder outside the app's folders");
        check(!StorageVolumes.managedRoot(new File(new File(sdApp, "x"), "game-0123456789ab"), game, appDirs),
                "a root nested deeper");
        check(!StorageVolumes.managedRoot(null, game, appDirs), "no folder");

        String root = "/storage/ABCD-1234/Android/data/app/files/game-0123456789ab";
        check(StorageVolumes.within(root, "/storage/ABCD-1234"), "the installation is on the ejected card");
        check(StorageVolumes.within(root, "/storage/ABCD-1234/"), "a mount path with a trailing slash");
        check(!StorageVolumes.within(root, "/storage/ABCD-12"), "a mount path that only shares a prefix");
        check(!StorageVolumes.within(root, "/storage/0123-4567"), "another card");
        check(!StorageVolumes.within(root, "") && !StorageVolumes.within(root, "/") && !StorageVolumes.within(null, "/x"),
                "no mount path");
    }
}
