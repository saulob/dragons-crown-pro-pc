// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

/** Which addresses the launcher's external links may open on Android: https pages only, as plain ASCII. */
final class LinkTarget {
    static final int MAX_LENGTH = 2048;
    private static final String SCHEME = "https://";

    private LinkTarget() {}

    static boolean isWebLink(String target) {
        if (target == null || target.length() > MAX_LENGTH || !target.startsWith(SCHEME)) return false;
        int authorityEnd = target.length();
        for (int i = 0; i < target.length(); i++) {
            char c = target.charAt(i);
            if (c <= ' ' || c >= 0x7f) return false;
            if (i >= SCHEME.length() && authorityEnd == target.length() && (c == '/' || c == '?' || c == '#')) authorityEnd = i;
        }
        String authority = target.substring(SCHEME.length(), authorityEnd);
        return !authority.isEmpty() && authority.indexOf('@') < 0;
    }
}
