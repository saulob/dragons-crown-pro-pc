// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import android.content.ContentResolver;
import android.database.Cursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.provider.DocumentsContract;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InterruptedIOException;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;

/**
 * Installs the game in the ":native" worker process with the desktop installer (android/native/install_session.cpp):
 * a PKG document is read through its descriptor, never copied; a game folder, or a build's prepared folder from a
 * desktop installation, is first copied into the active Game Storage folder (files/game, or a folder on the storage
 * the player chose; android/native/game_storage.h), installed from there with hard links on the same volume and the
 * copy removed. The source is only read. The installation goes to that folder in the desktop layout.
 */
final class GameImporter {
    interface Publisher {
        void send(InstallProgress progress);
    }

    static final String INSTALLED = NativeOperation.RESULT_INSTALLED;
    static final String CANCELLED = NativeOperation.RESULT_CANCELLED;
    static final String FAILED = NativeOperation.RESULT_FAILED;

    private static final String SOURCE_COPY = "install-source";
    /** The recovery tools' own copy folder: the launcher may clean its install-source while the tools run. */
    static final String TOOLS_SOURCE_COPY = "install-source-tools";
    private static final String EARLIER_STAGING = "game.importing";
    private static final int BUFFER_BYTES = 1 << 20;
    private static final long MOST_SFO_BYTES = 1 << 20;

    private final ContentResolver resolver;
    private final File filesDir;
    private final InstallProgress progress = new InstallProgress();
    private final Publisher publisher;
    private final InstallCancel cancel = new InstallCancel(NativeBridge::nativeBeginInstall, NativeBridge::nativeCancelInstall);
    private long copied, copyTotal;

    GameImporter(ContentResolver resolver, File filesDir, Publisher publisher) {
        this.resolver = resolver;
        this.filesDir = filesDir;
        this.publisher = publisher;
    }

    /** The installation, private to the app: prepared/<build> and image/<build>, as the desktop game folder. */
    static File gameDir(File filesDir) {
        return new File(filesDir, "game");
    }

    /** From any thread: the copy stops at its next buffer, the installer at its next block; staging is removed. */
    void cancel() {
        cancel.cancel();
    }

    /** {@code reinstall}: a full installation even when the package's build is the active, ready one. */
    String installPackage(Uri uri, boolean reinstall) {
        removeEarlierStaging();
        removeToolsCopy();
        ParcelFileDescriptor document;
        try {
            document = resolver.openFileDescriptor(uri, "r");
        } catch (IOException | SecurityException e) {
            return result(FAILED, "cannot open the selected package (" + e.getClass().getSimpleName() + ")");
        }
        if (document == null) return result(FAILED, "the selected package cannot be opened");
        try (ParcelFileDescriptor open = document) {
            long size = open.getStatSize();
            if (size < 0) {
                return result(FAILED, "the selected document is not a seekable file: its provider only streams it."
                        + " Copy the package to the device's storage and select it there.");
            }
            NativeBridge.nativeLog("install source: package document, " + size + " bytes, seekable");
            return nativeInstall(open.getFd(), "selected package", "", false, reinstall);
        } catch (IOException e) {
            return result(FAILED, "cannot close the selected package (" + e.getClass().getSimpleName() + ")");
        }
    }

    String installFolder(Uri tree, boolean prepared) {
        removeEarlierStaging();
        stage(1, "Reading game metadata - listing the selected folder");
        InstallSource.Node sourceRoot;
        try {
            sourceRoot = scan(tree);
        } catch (InterruptedIOException e) {
            return result(CANCELLED, "install cancelled while listing the folder; nothing was changed");
        } catch (IOException e) {
            return result(FAILED, e.getMessage());
        } catch (SecurityException e) {
            return result(FAILED, "the selected folder cannot be read (" + e.getClass().getSimpleName() + ")");
        }
        stage(2, "Validating source");
        List<String> candidates = new ArrayList<>();
        InstallSource.Node game = prepared ? InstallSource.findPreparedBuild(sourceRoot, candidates)
                                           : InstallSource.findGameFolder(sourceRoot);
        if (game == null) {
            if (!candidates.isEmpty()) {
                return result(FAILED, "the folder holds more than one prepared build (" + String.join(", ", candidates)
                        + "); select the one build's folder under prepared");
            }
            return result(FAILED, prepared
                    ? "no prepared build found: select a desktop installation's game folder, its prepared folder or one"
                            + " build's folder in it (eboot.bin, sce_sys/param.sfo and the preparation marker)"
                    : "no game found: select an extracted PS4 game folder (eboot.bin and sce_sys/param.sfo)");
        }
        long payload = game.totalBytes();
        File storageDir = storageRoot();
        if (storageDir == null) {
            return result(FAILED, "the game storage is not available: reconnect the storage that holds the installation,"
                    + " or install again from the launcher's Play page; nothing was written");
        }
        long available = storageDir.getUsableSpace();
        NativeBridge.nativeLog("install source: " + (prepared ? "prepared build folder" : "game folder") + ", "
                + game.fileCount() + " files, " + InstallProgress.bytes(payload) + "; game storage "
                + InstallProgress.bytes(available) + " free");
        if (!InstallSource.enoughSpace(payload, available)) {
            return result(FAILED, "not enough free space: " + InstallProgress.bytes(InstallSource.requiredBytes(payload))
                    + " needed on the game storage (the folder is copied there first), " + InstallProgress.bytes(available)
                    + " free; nothing was written");
        }

        File staging;
        try {
            staging = privateChild(storageDir, TOOLS_SOURCE_COPY);
            deleteTree(staging);
        } catch (IOException e) {
            return result(FAILED, e.getMessage());
        }
        File copy = new File(staging, "game");
        try {
            stage(3, "Extracting or importing files - copying the folder into the game storage");
            copyTotal = payload;
            copied = 0;
            copyTree(tree, game, copy, "");
            NativeBridge.nativeLog("install source: copied " + InstallProgress.bytes(copied) + " into the game storage");
            return nativeInstall(-1, prepared ? "selected prepared build" : "selected folder", copy.getAbsolutePath(),
                    prepared, false);
        } catch (InterruptedIOException e) {
            return result(CANCELLED, "install cancelled while copying the folder; the previous installation is unchanged");
        } catch (IOException e) {
            return result(FAILED, "copying the folder failed: " + e.getMessage() + "; the previous installation is unchanged");
        } finally {
            try {
                deleteTree(staging);
            } catch (IOException e) {
                NativeBridge.nativeLog("install source: the app's copy could not be removed: " + e.getMessage());
            }
        }
    }

    /** The active Game Storage folder, where prepared/ and image/ are; null while its storage is absent. */
    private File storageRoot() {
        String root;
        try {
            root = NativeBridge.nativeGameStorageRoot(gameDir(filesDir).getAbsolutePath());
        } catch (UnsatisfiedLinkError e) {
            return null;
        }
        return root == null || root.isEmpty() ? null : new File(root);
    }

    /** A chosen game folder, listed but not copied: what the launcher's Install Game confirmation reads. */
    static final class Scanned {
        final Uri tree;
        final InstallSource.Node game;
        final byte[] sfo;
        final long payload, largest;

        Scanned(Uri tree, InstallSource.Node game, byte[] sfo, long payload, long largest) {
            this.tree = tree;
            this.game = game;
            this.sfo = sfo;
            this.payload = payload;
            this.largest = largest;
        }
    }

    /** Lists a chosen game or update folder and reads its param.sfo; nothing is written. Null with {@code failure[0]}. */
    Scanned scanFolder(Uri tree, String[] failure) {
        removeEarlierStaging();
        InstallSource.Node root;
        try {
            root = scan(tree);
        } catch (InterruptedIOException e) {
            return null;
        } catch (IOException e) {
            failure[0] = "The selected folder cannot be read: " + e.getMessage();
            return null;
        } catch (SecurityException e) {
            failure[0] = "The selected folder cannot be read.";
            return null;
        }
        InstallSource.Node game = InstallSource.findGameFolder(root);
        if (game == null) {
            failure[0] = "No game found: select an extracted PS4 game or update folder (eboot.bin and sce_sys/param.sfo).";
            return null;
        }
        InstallSource.Node sfo = game.child("sce_sys").child("param.sfo");
        if (sfo.size <= 0 || sfo.size > MOST_SFO_BYTES) {
            failure[0] = "The game's param.sfo cannot be read.";
            return null;
        }
        byte[] bytes = new byte[(int) sfo.size];
        try (InputStream in = resolver.openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, sfo.id))) {
            int read = 0;
            for (int n; in != null && read < bytes.length && (n = in.read(bytes, read, bytes.length - read)) > 0; ) read += n;
            if (read != bytes.length) throw new IOException("short read");
        } catch (IOException | SecurityException e) {
            failure[0] = "The game's param.sfo cannot be read.";
            return null;
        }
        return new Scanned(tree, game, bytes, game.totalBytes(), largest(game));
    }

    private static long largest(InstallSource.Node node) {
        long most = node.directory ? 0 : node.size;
        for (InstallSource.Node child : node.children) most = Math.max(most, largest(child));
        return most;
    }

    /**
     * Copies a scanned folder into {@code root}/install-source, on the storage the player chose, so the installer links
     * its files from the same volume. Null when nothing was copied: {@code failure[0]} says why, or is empty when the
     * copy was cancelled.
     */
    File copyScanned(Scanned scanned, File root, String[] failure) {
        long available = root.getUsableSpace();
        if (!InstallSource.enoughSpace(scanned.payload, available)) {
            failure[0] = "Not enough free space: " + InstallProgress.bytes(InstallSource.requiredBytes(scanned.payload))
                    + " needed, " + InstallProgress.bytes(available) + " free. Nothing was written.";
            return null;
        }
        File staging;
        try {
            staging = privateChild(root, SOURCE_COPY);
            deleteTree(staging);
        } catch (IOException e) {
            failure[0] = e.getMessage();
            return null;
        }
        File copy = new File(staging, "game");
        copyTotal = scanned.payload;
        copied = 0;
        try {
            copyTree(scanned.tree, scanned.game, copy, "");
            NativeBridge.nativeLog("install source: copied " + InstallProgress.bytes(copied) + " into the game storage");
            return copy;
        } catch (IOException | SecurityException e) {
            if (!(e instanceof InterruptedIOException)) failure[0] = "Copying the folder failed: " + e.getMessage();
            removeSourceCopy(root);
            return null;
        }
    }

    /**
     * The launcher's folder copy in {@code dir} (the files directory, or a game storage folder); the installed game links
     * its files, so removing it frees no installed file.
     */
    static void removeSourceCopy(File dir) {
        try {
            deleteTree(privateChild(dir, SOURCE_COPY));
        } catch (IOException e) {
            NativeBridge.nativeLog("install source: the app's copy could not be removed: " + e.getMessage());
        }
    }

    private String nativeInstall(int fd, String name, String source, boolean prepared, boolean reinstall) {
        if (!cancel.begin()) return result(CANCELLED, "install cancelled before it started; nothing was changed");
        String[] outcome = NativeBridge.nativeInstallGame(fd, name, source, gameDir(filesDir).getAbsolutePath(), prepared,
                reinstall, listener);
        return outcome[0] + "\n" + outcome[1];
    }

    private final NativeBridge.InstallListener listener = new NativeBridge.InstallListener() {
        @Override
        public void stage(int number, String text) {
            progress.stage(number, text);
            publish();
        }

        @Override
        public void source(String text) {
            progress.source(text);
            publish();
        }

        @Override
        public void file(String path) {
            progress.file(path);
        }

        @Override
        public void progress(long done, long total) {
            progress.progress(done, total);
            publish();
        }
    };

    private void stage(int number, String text) {
        progress.stage(number, text);
        publish();
    }

    private void publish() {
        if (progress.shouldSend(SystemClock.elapsedRealtime())) publisher.send(progress);
    }

    private static String result(String outcome, String text) {
        return outcome + "\n" + text;
    }

    /** Leftovers of the installer's own folders only; anything else in the app's storage is never touched. */
    private void removeEarlierStaging() {
        try {
            deleteTree(privateChild(EARLIER_STAGING));
            deleteTree(privateChild(SOURCE_COPY));
        } catch (IOException e) {
            NativeBridge.nativeLog("install: an earlier staging folder could not be removed: " + e.getMessage());
        }
    }

    /** A copy an interrupted recovery-tools import left in the game storage; the worker runs one operation at a time. */
    private void removeToolsCopy() {
        File root = storageRoot();
        if (root == null) return;
        try {
            deleteTree(privateChild(root, TOOLS_SOURCE_COPY));
        } catch (IOException e) {
            NativeBridge.nativeLog("install: an earlier copy in the game storage could not be removed: " + e.getMessage());
        }
    }

    /** A direct child of the app's files directory, by a fixed name: the only places this class deletes. */
    private File privateChild(String name) throws IOException {
        return privateChild(filesDir, name);
    }

    private static File privateChild(File filesDir, String name) throws IOException {
        File base = filesDir.getCanonicalFile();
        File child = new File(base, name).getCanonicalFile();
        if (!base.equals(child.getParentFile()) || name.isEmpty() || name.contains("/") || name.startsWith(".")) {
            throw new IOException("refusing path " + child);
        }
        return child;
    }

    private static void deleteTree(File dir) throws IOException {
        if (!dir.exists()) return;
        File canonical = dir.getCanonicalFile();
        File[] children = canonical.listFiles();
        if (children != null) {
            for (File child : children) {
                // Symlinks are removed, never followed.
                if (child.isDirectory() && child.getCanonicalFile().getParentFile().equals(canonical)) deleteTree(child);
                else if (!child.delete()) throw new IOException("cannot delete " + child.getName());
            }
        }
        if (!canonical.delete()) throw new IOException("cannot delete " + canonical.getName());
    }

    private InstallSource.Node scan(Uri tree) throws IOException {
        String rootId = DocumentsContract.getTreeDocumentId(tree);
        InstallSource.Node root = new InstallSource.Node(rootId, "", true, 0);
        int[] entries = {0};
        list(tree, root, 0, entries);
        return root;
    }

    private void list(Uri tree, InstallSource.Node dir, int depth, int[] entries) throws IOException {
        if (cancel.cancelled()) throw new InterruptedIOException("install cancelled by the user");
        if (depth > InstallSource.MAX_DEPTH) throw new IOException("the folder is nested too deeply to be a game folder");
        Uri uri = DocumentsContract.buildChildDocumentsUriUsingTree(tree, dir.id);
        String[] columns = {DocumentsContract.Document.COLUMN_DOCUMENT_ID, DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE, DocumentsContract.Document.COLUMN_SIZE};
        try (Cursor c = resolver.query(uri, columns, null, null, null)) {
            if (c == null) throw new IOException("the selected folder cannot be listed");
            while (c.moveToNext()) {
                if (++entries[0] > InstallSource.MAX_ENTRIES) {
                    throw new IOException("the folder holds too many files to be a game folder");
                }
                String name = c.getString(1);
                if (!InstallSource.validName(name)) {
                    throw new IOException("the folder holds a name that cannot be copied safely; nothing was written");
                }
                boolean directory = DocumentsContract.Document.MIME_TYPE_DIR.equals(c.getString(2));
                dir.children.add(new InstallSource.Node(c.getString(0), name, directory, c.isNull(3) ? 0 : c.getLong(3)));
            }
        }
        for (InstallSource.Node child : dir.children) {
            if (child.directory) list(tree, child, depth + 1, entries);
        }
    }

    private void copyTree(Uri tree, InstallSource.Node dir, File into, String relative) throws IOException {
        if (!into.isDirectory() && !into.mkdirs()) throw new IOException("cannot create a folder in the app's storage");
        for (InstallSource.Node node : dir.children) {
            File target = new File(into, node.name);
            String path = relative.isEmpty() ? node.name : relative + "/" + node.name;
            if (node.directory) {
                copyTree(tree, node, target, path);
                continue;
            }
            progress.file(path);
            long written = 0;
            Uri uri = DocumentsContract.buildDocumentUriUsingTree(tree, node.id);
            try (InputStream in = resolver.openInputStream(uri); OutputStream out = new FileOutputStream(target)) {
                if (in == null) throw new IOException("cannot open " + path);
                byte[] buffer = new byte[BUFFER_BYTES];
                for (int n; (n = in.read(buffer)) > 0; ) {
                    if (cancel.cancelled()) throw new InterruptedIOException("install cancelled by the user");
                    out.write(buffer, 0, n);
                    written += n;
                    copied += n;
                    progress.progress(copied, copyTotal, SystemClock.elapsedRealtime());
                    publish();
                }
            }
            if (node.size > 0 && written != node.size) {
                throw new IOException(path + " changed size while it was copied");
            }
        }
    }
}
