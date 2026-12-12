// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

/**
 * One installation's cancellation and the native installer's flag. The flag is cleared for a new installation only
 * under the same lock a cancellation takes, so a cancellation between the check and the native call is never lost.
 */
final class InstallCancel {
    private final Runnable clearNative;
    private final Runnable raiseNative;
    private volatile boolean cancelled;

    InstallCancel(Runnable clearNative, Runnable raiseNative) {
        this.clearNative = clearNative;
        this.raiseNative = raiseNative;
    }

    /** From any thread. */
    synchronized void cancel() {
        cancelled = true;
        raiseNative.run();
    }

    boolean cancelled() {
        return cancelled;
    }

    /** Just before the native installer: false when this installation is already cancelled (nothing was cleared). */
    synchronized boolean begin() {
        if (cancelled) return false;
        clearNative.run();
        return true;
    }
}
