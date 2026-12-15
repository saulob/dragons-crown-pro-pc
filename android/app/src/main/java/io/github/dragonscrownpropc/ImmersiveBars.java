// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

/**
 * When the game screen hides the system bars again, without Android types. A hide request is ignored by the system
 * while the window has no focus, so it is made when the focus arrives and again at every event that can bring a bar
 * back; a swipe from the edge still shows the bars for a moment.
 */
final class ImmersiveBars {
    enum Event { CREATE, FOCUS_GAINED, FOCUS_LOST, RESUME, SURFACE, ORIENTATION, CONTROLLER }

    /** Longer than the system's own reveal after a swipe, which hides the bars again by itself. */
    static final long REVEAL_LIMIT_MS = 4_000;

    private boolean focused;
    private boolean recheckPending;
    private int stayedVisible;

    /** True when the bars are to be hidden now. */
    boolean hide(Event event) {
        switch (event) {
            case CREATE:
                return true;
            case FOCUS_GAINED:
                focused = true;
                return true;
            case FOCUS_LOST:
                focused = false;
                return false;
            default:
                return focused;
        }
    }

    /**
     * The window insets arrived with the bars visible or not. Returns the delay after which to look again, or 0 when
     * nothing is to be done: no bar, no focus (a dialog or another app), or a look already waiting.
     */
    long insets(boolean barsVisible) {
        if (!barsVisible || !focused || recheckPending) return 0;
        recheckPending = true;
        return REVEAL_LIMIT_MS;
    }

    /** The look after that delay; true when a bar is still visible, which must be hidden and is counted. */
    boolean recheck(boolean barsVisible) {
        recheckPending = false;
        if (!barsVisible || !focused) return false;
        ++stayedVisible;
        return true;
    }

    int stayedVisible() {
        return stayedVisible;
    }
}
