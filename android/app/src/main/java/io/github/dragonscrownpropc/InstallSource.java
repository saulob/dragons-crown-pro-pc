// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import java.io.File;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/**
 * A folder chosen through the Storage Access Framework, as a listed tree, and the rules for importing it: which names
 * may be written into the app's storage, where the game is inside the selection and how much space the copy needs.
 * Plain Java, so the rules are tested on a desktop JDK.
 */
final class InstallSource {
    /** Free space kept beyond the copied data, as the desktop installer keeps (launcher/game_install.cpp). */
    static final long MARGIN_BYTES = 256L << 20;
    static final int MAX_DEPTH = 32;
    static final int MAX_ENTRIES = 500_000;
    static final String PREPARED_MARKER = ".dcp_view.json";

    static final class Node {
        final String id, name;
        final boolean directory;
        final long size;
        final List<Node> children = new ArrayList<>();

        Node(String id, String name, boolean directory, long size) {
            this.id = id;
            this.name = name;
            this.directory = directory;
            this.size = Math.max(0, size);
        }

        Node child(String childName) {
            for (Node node : children) if (node.name.equals(childName)) return node;
            return null;
        }

        long totalBytes() {
            long sum = directory ? 0 : size;
            for (Node node : children) sum += node.totalBytes();
            return sum;
        }

        int fileCount() {
            int count = directory ? 0 : 1;
            for (Node node : children) count += node.fileCount();
            return count;
        }
    }

    private InstallSource() {}

    /** A single path component that cannot leave its folder or name a hidden control entry. */
    static boolean validName(String name) {
        if (name == null || name.isEmpty() || name.length() > 255) return false;
        if (name.equals(".") || name.equals("..")) return false;
        for (int i = 0; i < name.length(); ++i) {
            char c = name.charAt(i);
            if (c == '/' || c == '\\' || c == 0 || c < 0x20) return false;
        }
        return true;
    }

    static long requiredBytes(long payload) {
        return payload + MARGIN_BYTES;
    }

    static boolean enoughSpace(long payload, long available) {
        return available >= requiredBytes(payload);
    }

    /**
     * Whether the app's game folder holds a finished installation: a build's prepared folder with its marker and that
     * build's boot.bin. Cheap, for enabling buttons; the native checks judge the files.
     */
    static boolean hasInstalledBuild(File gameDir) {
        File[] builds = new File(gameDir, "prepared").listFiles();
        if (builds == null) return false;
        for (File build : builds) {
            File image = new File(new File(gameDir, "image"), build.getName());
            if (new File(build, PREPARED_MARKER).isFile() && new File(image, "boot.bin").isFile()) {
                return true;
            }
        }
        return false;
    }

    /** An extracted PS4 game folder: eboot.bin and sce_sys/param.sfo. */
    static boolean isGameFolder(Node node) {
        if (node == null || !node.directory) return false;
        Node eboot = node.child("eboot.bin");
        Node sys = node.child("sce_sys");
        Node sfo = sys != null && sys.directory ? sys.child("param.sfo") : null;
        return eboot != null && !eboot.directory && sfo != null && !sfo.directory;
    }

    /** The selected folder when it is a game folder, else its only child that is one; null otherwise. */
    static Node findGameFolder(Node root) {
        if (isGameFolder(root)) return root;
        Node found = null;
        for (Node node : root.children) {
            if (!isGameFolder(node)) continue;
            if (found != null) return null;
            found = node;
        }
        return found;
    }

    /**
     * A build's prepared folder in a desktop launcher's game folder: the selection itself, or one folder under
     * "prepared" (or directly under the selection) holding the game and its preparation marker. More than one is
     * ambiguous: their names go to {@code candidates} and the result is null.
     */
    static Node findPreparedBuild(Node root, List<String> candidates) {
        if (isGameFolder(root) && root.child(PREPARED_MARKER) != null) return root;
        Node prepared = root.child("prepared");
        Node parent = prepared != null && prepared.directory ? prepared : root;
        List<Node> builds = new ArrayList<>();
        for (Node node : parent.children) {
            if (isGameFolder(node) && node.child(PREPARED_MARKER) != null) builds.add(node);
        }
        if (builds.size() == 1) return builds.get(0);
        for (Node node : builds) candidates.add(node.name);
        Collections.sort(candidates);
        return null;
    }
}
